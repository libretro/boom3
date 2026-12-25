/*
 * metal_frame: a frame, from the frontend's sync index to the texture
 * handed back, and the passes it is made of.
 *
 * libretro_metal.h: the core keeps a texture per sync index, draws the
 * frame into the current index's on the frontend's own queue, and hands it
 * over before video_refresh.  Work on a queue runs in the order it was
 * committed, so the frontend's reading comes after the core's drawing with
 * no fence between them, and nothing is copied.
 *
 * The render interface may be called from the thread that calls retro_run
 * alone, and a frame may be recorded on the render thread.  So the two
 * calls a frame makes are not made where it is recorded: the sync index is
 * read at the handoff (metal_frame_handoff) and the texture is handed over
 * by metal_present, both on that thread.
 *
 * A pass is where Metal differs most from the other backends.  It names
 * what it draws into when it begins, with what is to become of the
 * content - loaded, cleared, or of no interest - and nothing can be read
 * back or cleared in the middle of it.  On a tile GPU a load and a store
 * are each a copy of the whole image, so a pass here begins as late as
 * its first draw: a clear of the whole target that comes before that is
 * the pass's own clear and costs nothing, and a draw that covers the
 * target makes the load unnecessary.  A clear inside a scissor, or after
 * a draw, is drawn.
 *
 * C89.
 */
#ifdef HAVE_METAL_RENDERER

#include <string.h>

#include "metal_internal.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_metal.h"

typedef struct mtl_frames
{
   /* image ids, per sync index: the frame image, and the one the display
    * transform writes when it reads the first in place */
   unsigned      images[MTL_MAX_SYNC][2];
   unsigned      mask;            /* the sync indices the frontend hands out */
   unsigned      depth;           /* the scene's depth target */
   unsigned      width;
   unsigned      height;
   unsigned char engineFormat;    /* enum vkb_format */
   unsigned char second;          /* the second images are made */
   unsigned char current;         /* which of the two is the frame image now */
   /* the frame metal_end_frame finished, for metal_present */
   unsigned char pending;
   unsigned      pendingImage;
} mtl_frames_t;

typedef struct mtl_pass
{
   unsigned      color;           /* image ids */
   unsigned      depth;
   unsigned      width;
   unsigned      height;
   unsigned char set;             /* there is a target */
   /* clears of the whole target that came before the first draw */
   unsigned char clearColor;
   unsigned char clearDepth;
   unsigned char clearStencil;
   float         clearRgba[4];
   unsigned      clearStencilValue;
   /* What the engine last asked for, in its own coordinates.  An encoder
    * begins with Metal's defaults, so these are issued again on each. */
   int           viewport[4];
   int           scissor[4];
   float         depthRange[2];
   unsigned char scissorEmpty;
} mtl_pass_t;

static mtl_frames_t mtl_frames;
static mtl_pass_t   mtl_pass;

/*
================
mtl_frame_images_make
mtl_frame_images_free

A frame image per sync index, in the frame's format.  The frontend keeps a
reference to a texture for as long as it reads it, so one that is replaced
is let go of at once.
================
*/
static void mtl_frame_images_free(void)
{
   unsigned i, j;

   for (i = 0; i < MTL_MAX_SYNC; i++)
   {
      for (j = 0; j < 2; j++)
      {
         if (mtl_frames.images[i][j])
            metal_image_destroy(mtl_frames.images[i][j]);
         mtl_frames.images[i][j] = 0;
      }
   }
   mtl_frames.second = 0;
}

static int mtl_frame_images_make(int which, enum vkb_format format)
{
   unsigned i;

   for (i = 0; i < MTL_MAX_SYNC; i++)
   {
      if (!(mtl_frames.mask & (1u << i)) || mtl_frames.images[i][which])
         continue;
      mtl_frames.images[i][which] = metal_image_create_target(mtl_frames.width,
            mtl_frames.height, format);
      if (!mtl_frames.images[i][which])
         return 0;
   }
   return 1;
}

unsigned metal_frame_image_id(void)
{
   return mtl_frames.images[mtl.syncIndex & (MTL_MAX_SYNC - 1u)][mtl_frames.current];
}

unsigned metal_frame_depth_id(void)
{
   return mtl_frames.depth;
}

enum vkb_format metal_frame_engine_format(void)
{
   return (enum vkb_format)mtl_frames.engineFormat;
}

void metal_frame_extent(unsigned *width, unsigned *height)
{
   if (width)
      *width = mtl_frames.width;
   if (height)
      *height = mtl_frames.height;
}

/*
================
metal_frame_image_swap

The display transform in place: Vulkan reads the frame image through an
input attachment while it writes it, and the Direct3D backends take a copy
to read.  Here the frame is read where it is and written into a second
texture of the same sync index, which is then the frame image: nothing is
copied.  The second textures are made at the first frame that asks, which
is a change of options and not a frame.
================
*/
unsigned metal_frame_image_swap(void)
{
   const unsigned was = metal_frame_image_id();

   if (!mtl_frames.second)
   {
      if (!mtl_frame_images_make(1, (enum vkb_format)mtl_frames.engineFormat))
         return 0;
      mtl_frames.second = 1;
   }
   mtl_frames.current ^= 1;
   if (!metal_frame_image_id())
   {
      mtl_frames.current ^= 1;
      return 0;
   }
   return was;
}

/*
================
metal_frame_format

The frame image's format.  The frontend reads it as it is, so a PQ frame is
10-bit; a change remakes the images, which is an event and not something a
frame does.
================
*/
int metal_frame_format(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT || metal_format(format)->block
         || format == VKB_FORMAT_DEPTH)
      return 0;
   if (format == (enum vkb_format)mtl_frames.engineFormat && metal_frame_image_id())
      return 1;
   if (mtl.frameOpen)
      return 0;
   mtl_frame_images_free();
   mtl_frames.engineFormat = (unsigned char)format;
   return mtl_frame_images_make(0, format);
}

/*
================
Viewport, scissor and depth range

In window pixels with the origin at the bottom left, as the engine has
them; a texture's first row is its top, so the flip happens here.
================
*/
static void mtl_viewport_issue(void)
{
   mtl_viewport_t vp;

   if (!mtl.enc)
      return;
   vp.x      = (double)mtl_pass.viewport[0];
   vp.y      = (double)((int)mtl_pass.height - (mtl_pass.viewport[1] + mtl_pass.viewport[3]));
   vp.width  = (double)mtl_pass.viewport[2];
   vp.height = (double)mtl_pass.viewport[3];
   vp.znear  = (double)mtl_pass.depthRange[0];
   vp.zfar   = mtl_pass.depthRange[1] > mtl_pass.depthRange[0]
         ? (double)mtl_pass.depthRange[1] : 1.0;
   MTL_CALL(void, (id, SEL, mtl_viewport_t))(mtl.enc, mtl.sel.setViewport, vp);
}

/* The scissor inside the target, as Metal wants it; 0 when nothing of it
 * is: Metal takes no empty rectangle, and nothing is drawn through one. */
static int mtl_scissor_rect(mtl_rect_t *rect)
{
   int left   = mtl_pass.scissor[0];
   int right  = mtl_pass.scissor[0] + mtl_pass.scissor[2];
   int top    = (int)mtl_pass.height - (mtl_pass.scissor[1] + mtl_pass.scissor[3]);
   int bottom = (int)mtl_pass.height - mtl_pass.scissor[1];

   if (left < 0)
      left = 0;
   if (top < 0)
      top = 0;
   if (right > (int)mtl_pass.width)
      right = (int)mtl_pass.width;
   if (bottom > (int)mtl_pass.height)
      bottom = (int)mtl_pass.height;
   if (right <= left || bottom <= top)
      return 0;
   rect->x      = (mtl_uint)left;
   rect->y      = (mtl_uint)top;
   rect->width  = (mtl_uint)(right - left);
   rect->height = (mtl_uint)(bottom - top);
   return 1;
}

static void mtl_scissor_issue(void)
{
   mtl_rect_t rect;

   mtl_pass.scissorEmpty = (unsigned char)!mtl_scissor_rect(&rect);
   if (mtl.enc && !mtl_pass.scissorEmpty)
      MTL_CALL(void, (id, SEL, mtl_rect_t))(mtl.enc, mtl.sel.setScissor, rect);
}

int metal_scissor_whole(void)
{
   mtl_rect_t rect;

   return mtl_scissor_rect(&rect) && rect.x == 0 && rect.y == 0
      && rect.width == mtl_pass.width && rect.height == mtl_pass.height;
}

int metal_scissor_empty(void)
{
   return mtl_pass.scissorEmpty;
}

/* whether the viewport is all of the target too: a draw that fills it
 * fills the image */
static int mtl_viewport_whole(void)
{
   return mtl_pass.viewport[0] <= 0 && mtl_pass.viewport[1] <= 0
      && mtl_pass.viewport[0] + mtl_pass.viewport[2] >= (int)mtl_pass.width
      && mtl_pass.viewport[1] + mtl_pass.viewport[3] >= (int)mtl_pass.height;
}

void metal_viewport(int x, int y, int w, int h)
{
   mtl_pass.viewport[0] = x;
   mtl_pass.viewport[1] = y;
   mtl_pass.viewport[2] = w;
   mtl_pass.viewport[3] = h;
   mtl_viewport_issue();
}

void metal_scissor(int x, int y, int w, int h)
{
   mtl_pass.scissor[0] = x;
   mtl_pass.scissor[1] = y;
   mtl_pass.scissor[2] = w < 0 ? 0 : w;
   mtl_pass.scissor[3] = h < 0 ? 0 : h;
   mtl_scissor_issue();
}

void metal_depth_range(float near_, float far_)
{
   mtl_pass.depthRange[0] = near_;
   mtl_pass.depthRange[1] = far_;
   mtl_viewport_issue();
}

/*
================
metal_pass_target
metal_pass_encoder
metal_pass_break
metal_pass_end
================
*/
static void mtl_pass_close(int keepDepth)
{
   /* a clear that no draw came after is still a clear */
   if (!mtl.enc && mtl_pass.set
         && (mtl_pass.clearColor || mtl_pass.clearDepth || mtl_pass.clearStencil))
      metal_pass_encoder(0);
   if (!mtl.enc)
      return;
   if (mtl.lateStore && mtl_pass.depth)
   {
      metal_set_uint(mtl.enc, "setDepthStoreAction:",
            keepDepth ? MTL_STORE_STORE : MTL_STORE_DONT_CARE);
      metal_set_uint(mtl.enc, "setStencilStoreAction:",
            keepDepth ? MTL_STORE_STORE : MTL_STORE_DONT_CARE);
   }
   metal_send(mtl.enc, "endEncoding");
   metal_release(&mtl.enc);
}

void metal_pass_break(void)
{
   mtl_pass_close(1);
}

void metal_pass_end(int keepDepth)
{
   mtl_pass_close(keepDepth);
   mtl_pass.set = 0;
}

void metal_pass_target(unsigned color, unsigned depth, unsigned width, unsigned height)
{
   /* what the pass before drew stays: its depth is the scene's, which a
    * later pass of this frame goes back to */
   mtl_pass_close(1);
   mtl_pass.color        = color;
   mtl_pass.depth        = depth;
   mtl_pass.width        = width;
   mtl_pass.height       = height;
   mtl_pass.set          = (unsigned char)(metal_image_get(color) != NULL);
   mtl_pass.clearColor   = 0;
   mtl_pass.clearDepth   = 0;
   mtl_pass.clearStencil = 0;
   metal_viewport(0, 0, (int)width, (int)height);
   metal_scissor(0, 0, (int)width, (int)height);
}

id metal_pass_encoder(int covers)
{
   mtl_image_t *color, *depth;
   mtl_color_t clear;
   id pool, desc, a, enc;

   if (mtl.enc)
      return mtl.enc;
   if (!mtl.cmd || !mtl_pass.set)
      return NULL;
   color = metal_image_get(mtl_pass.color);
   depth = metal_image_get(mtl_pass.depth);
   if (!color)
      return NULL;

   pool = metal_pool_new();
   desc = metal_send((id)objc_getClass("MTLRenderPassDescriptor"), "renderPassDescriptor");
   a    = metal_send_uint(metal_send(desc, "colorAttachments"), "objectAtIndexedSubscript:", 0);
   metal_set_id(a, "setTexture:", color->tex);
   if (mtl_pass.clearColor)
   {
      clear.red   = mtl_pass.clearRgba[0];
      clear.green = mtl_pass.clearRgba[1];
      clear.blue  = mtl_pass.clearRgba[2];
      clear.alpha = mtl_pass.clearRgba[3];
      metal_set_uint(a, "setLoadAction:", MTL_LOAD_CLEAR);
      MTL_CALL(void, (id, SEL, mtl_color_t))(a, MTL_SEL("setClearColor:"), clear);
   }
   else if (covers && mtl_viewport_whole() && metal_scissor_whole())
      metal_set_uint(a, "setLoadAction:", MTL_LOAD_DONT_CARE);
   else
   {
      metal_set_uint(a, "setLoadAction:", MTL_LOAD_LOAD);
      mtl.passLoads++;
   }
   metal_set_uint(a, "setStoreAction:", MTL_STORE_STORE);
   if (depth)
   {
      /* decided when the pass ends, where the system lets it be */
      const mtl_uint store = mtl.lateStore ? MTL_STORE_UNKNOWN : MTL_STORE_STORE;

      a = metal_send(desc, "depthAttachment");
      metal_set_id(a, "setTexture:", depth->tex);
      metal_set_uint(a, "setLoadAction:", mtl_pass.clearDepth ? MTL_LOAD_CLEAR : MTL_LOAD_LOAD);
      metal_set_uint(a, "setStoreAction:", store);
      MTL_CALL(void, (id, SEL, double))(a, MTL_SEL("setClearDepth:"), 1.0);
      a = metal_send(desc, "stencilAttachment");
      metal_set_id(a, "setTexture:", depth->tex);
      metal_set_uint(a, "setLoadAction:", mtl_pass.clearStencil ? MTL_LOAD_CLEAR : MTL_LOAD_LOAD);
      metal_set_uint(a, "setStoreAction:", store);
      MTL_CALL(void, (id, SEL, unsigned))(a, MTL_SEL("setClearStencil:"),
            mtl_pass.clearStencilValue & 0xffu);
   }
   enc = metal_send_id(mtl.cmd, "renderCommandEncoderWithDescriptor:", desc);
   mtl.enc = metal_retain(enc);
   metal_pool_drain(pool);

   mtl_pass.clearColor   = 0;
   mtl_pass.clearDepth   = 0;
   mtl_pass.clearStencil = 0;
   if (!mtl.enc)
      return NULL;
   mtl.passes++;
   /* nothing of the last encoder's is this one's */
   metal_state_reset();
   metal_draw_reset();
   mtl_viewport_issue();
   mtl_scissor_issue();
   return mtl.enc;
}

/*
================
metal_clear

Within the scissor, as the engine's clears are.  Before the pass's first
draw and over the whole target it is the pass's own clear.  Otherwise it is
drawn: one triangle over the scissor, the colour written or not, the depth
test always passing with the viewport's depth pinned at the far plane, the
stencil replaced by the reference.
================
*/
void metal_clear(int color, int depth, int stencil, const float rgba[4], unsigned stencilValue)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
   vkb_draw_block_t block;
   mtl_image_t *target;
   mtl_viewport_t vp;
   unsigned offset = 0;
   void *dst;
   id ring;

   if (!mtl.frameOpen || !mtl_pass.set || !metal_owner())
      return;
   if (!metal_image_get(mtl_pass.depth))
      depth = stencil = 0;
   if (!color && !depth && !stencil)
      return;
   if (!rgba)
      rgba = black;

   if (!mtl.enc && metal_scissor_whole())
   {
      if (color)
      {
         mtl_pass.clearColor = 1;
         memcpy(mtl_pass.clearRgba, rgba, sizeof(mtl_pass.clearRgba));
      }
      if (depth)
         mtl_pass.clearDepth = 1;
      if (stencil)
      {
         mtl_pass.clearStencil      = 1;
         mtl_pass.clearStencilValue = stencilValue;
      }
      return;
   }
   if (metal_scissor_empty())
      return;

   target = metal_image_get(mtl_pass.color);
   if (!target || !metal_pass_encoder(0))
      return;
   if (!metal_state_clear(color, depth, stencil, mtl_pass.depth != 0,
         (enum vkb_format)target->format))
      return;
   if (stencil)
      MTL_CALL(void, (id, SEL, unsigned))(mtl.enc, mtl.sel.setStencilRef, stencilValue & 0xffu);

   /* the colour is the fragment function's, from its block */
   memset(&block, 0, sizeof(block));
   memcpy(block.glColor, rgba, sizeof(block.glColor));
   dst = metal_block_alloc(sizeof(block), &offset);
   if (!dst)
      return;
   memcpy(dst, &block, sizeof(block));
   ring = metal_buffer(0);
   MTL_CALL(void, (id, SEL, id, mtl_uint, mtl_uint))(mtl.enc, mtl.sel.setFragmentBuffer,
         ring, (mtl_uint)offset, (mtl_uint)MTL_BUFFER_DRAW);

   /* the whole target, at the far plane: the scissor bounds the clear */
   vp.x      = 0.0;
   vp.y      = 0.0;
   vp.width  = (double)mtl_pass.width;
   vp.height = (double)mtl_pass.height;
   vp.znear  = 1.0;
   vp.zfar   = 1.0;
   MTL_CALL(void, (id, SEL, mtl_viewport_t))(mtl.enc, mtl.sel.setViewport, vp);
   MTL_CALL(void, (id, SEL, mtl_uint, mtl_uint, mtl_uint))(mtl.enc, mtl.sel.draw,
         (mtl_uint)MTL_PRIMITIVE_TRIANGLE, (mtl_uint)0, (mtl_uint)3);

   /* the next draw's state, blocks and stencil reference are not what is
    * set, and the viewport is the engine's again */
   metal_state_reset();
   metal_draw_reset();
   mtl_viewport_issue();
}

/*
================
metal_begin_frame

The frame's command buffer, on the frontend's queue.  Nothing is waited
for: the texture of the current sync index has been put behind the
frontend's last use of it on that queue, and the ring the frame reads was
picked at the handoff as one the GPU has finished with.
================
*/
int metal_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat)
{
   id pool;

   if (!mtl.ready || mtl.frameOpen || !metal_owner())
      return 0;

   /* The size given is the target's: the frame image's when the frame
    * draws into it, the scene image's when it draws there first.  A frame
    * image of another size is a resolution change. */
   if (target == VKB_TARGET_FRAME && width && height
         && (width != mtl_frames.width || height != mtl_frames.height))
   {
      mtl_frame_images_free();
      if (mtl_frames.depth)
         metal_image_destroy(mtl_frames.depth);
      mtl_frames.width  = width;
      mtl_frames.height = height;
      mtl_frames.depth  = metal_image_create_target(width, height, VKB_FORMAT_DEPTH);
      if (!mtl_frames.depth
            || !mtl_frame_images_make(0, (enum vkb_format)mtl_frames.engineFormat))
         return 0;
   }
   mtl_frames.current = 0;
   if (!metal_image_get(metal_frame_image_id()))
      return 0;

   pool    = metal_pool_new();
   mtl.cmd = metal_retain(metal_send(mtl.queue, "commandBuffer"));
   metal_pool_drain(pool);
   if (!mtl.cmd)
      return 0;

   mtl.frameOpen = 1;
   mtl.haveView  = 0;
   memset(&mtl_pass, 0, sizeof(mtl_pass));
   mtl_pass.depthRange[1] = 1.0f;
   if (!metal_target_begin_frame(target, width, height, sceneFormat))
   {
      /* nothing of it goes to the queue */
      metal_pass_end(1);
      metal_release(&mtl.cmd);
      mtl.frameOpen = 0;
      return 0;
   }
   return 1;
}

/*
================
metal_end_frame

The frame's commands onto the queue.  The command buffer is kept by the
frame's slot: it is what says, when asked, that the ring may be written
again.  The depth of the pass that is open at a frame's end is not kept: a
frame's depth does not outlive it.
================
*/
int metal_end_frame(void)
{
   mtl_frame_slot_t *slot;

   if (!mtl.frameOpen)
      return 0;

   /* a scene nothing has composited yet goes onto the frame image now */
   metal_target_end_frame();
   metal_pass_end(0);
   /* what the frame staged of its own: a cinematic's picture */
   metal_uploads_flush();

   metal_send(mtl.cmd, "commit");
   slot = &mtl.frames[mtl.frameIndex];
   metal_release(&slot->flown);
   slot->flown    = mtl.cmd;        /* the reference goes with it */
   mtl.cmd        = NULL;
   slot->serial   = mtl.serialNext++;
   slot->inFlight = 1;
   mtl.frameOpen  = 0;

   mtl_frames.pendingImage = metal_frame_image_id();
   mtl_frames.pending      = 1;
   return 1;
}

/*
================
metal_present

On the thread that calls retro_run, after the render thread is joined and
before video_refresh: the texture to the frontend, which draws from it
where it is.
================
*/
void metal_present(void)
{
   mtl_image_t *im;

   if (!mtl.ready || !mtl_frames.pending)
      return;
   mtl_frames.pending = 0;
   im = metal_image_get(mtl_frames.pendingImage);
   if (im)
      mtl.iface->set_texture(mtl.iface->handle, (void *)im->tex);
}

/* the textures are per sync index and the frontend keeps what it reads,
 * so there is nothing to release after a present */
void metal_presented(void)
{
}

/*
================
metal_flush

What the frame has recorded so far goes to the queue, and recording goes
on in another command buffer: after the 3D views, so the GPU draws them
while the 2D ones are recorded.  The pass is taken up where it was.
================
*/
void metal_flush(void)
{
   id pool, next;

   if (!mtl.frameOpen || !mtl.cmd || !metal_owner())
      return;
   pool = metal_pool_new();
   next = metal_retain(metal_send(mtl.queue, "commandBuffer"));
   if (next)
   {
      metal_pass_break();
      metal_uploads_flush();
      metal_send(mtl.cmd, "commit");
      /* the queue keeps it until it has run; the slot wants the last one */
      metal_release(&mtl.cmd);
      mtl.cmd = next;
   }
   metal_pool_drain(pool);
}

/*
================
metal_frames_init
metal_frames_restarted
metal_frames_shutdown
================
*/
static unsigned mtl_sync_mask(void)
{
   return mtl.iface->get_sync_index_mask(mtl.iface->handle) & ((1u << MTL_MAX_SYNC) - 1u);
}

int metal_frames_init(void)
{
   memset(&mtl_frames, 0, sizeof(mtl_frames));
   memset(&mtl_pass, 0, sizeof(mtl_pass));
   mtl_frames.width        = mtl.frameWidth;
   mtl_frames.height       = mtl.frameHeight;
   mtl_frames.mask         = mtl_sync_mask();
   mtl_frames.engineFormat = VKB_FORMAT_RGBA8;
   if (!mtl_frames.mask || !mtl_frames.width || !mtl_frames.height)
      return 0;
   mtl.syncIndex = mtl.iface->get_sync_index(mtl.iface->handle) & (MTL_MAX_SYNC - 1u);
   if (!mtl_frame_images_make(0, VKB_FORMAT_RGBA8))
      return 0;
   mtl_frames.depth = metal_image_create_target(mtl_frames.width, mtl_frames.height, VKB_FORMAT_DEPTH);
   return mtl_frames.depth != 0;
}

/* The frontend's video driver is another one on the same device: the sync
 * indices may be others - with threaded video switched there are more, or
 * fewer - and each of them wants its frame image. */
int metal_frames_restarted(void)
{
   const unsigned mask = mtl_sync_mask();

   if (!mask || mtl.frameOpen)
      return 0;
   mtl_frames.pending = 0;
   mtl_frames.mask    = mask;
   mtl.syncIndex      = mtl.iface->get_sync_index(mtl.iface->handle) & (MTL_MAX_SYNC - 1u);
   if (!mtl_frame_images_make(0, (enum vkb_format)mtl_frames.engineFormat))
      return 0;
   return !mtl_frames.second
      || mtl_frame_images_make(1, (enum vkb_format)mtl_frames.engineFormat);
}

void metal_frames_shutdown(void)
{
   /* The frontend is told the texture is going before it goes: the frames
    * after this have none.  context_destroy is on the thread that calls
    * retro_run.  What it still reads it keeps by its own reference. */
   if (mtl.iface && mtl_frames.mask)
      mtl.iface->set_texture(mtl.iface->handle, NULL);
   memset(&mtl_frames, 0, sizeof(mtl_frames));
   memset(&mtl_pass, 0, sizeof(mtl_pass));
}

#endif /* HAVE_METAL_RENDERER */
