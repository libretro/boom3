/*
 * metal_target: what the frame draws into, and the passes after it.
 *
 * The frame draws either straight into the frame image the frontend will
 * read, or into a scene image the display transform reads afterwards - the
 * HDR and supersampled paths.  The post chain then runs on target images,
 * and the composite puts the result into the frame image.
 *
 * A copy of what is being drawn - _currentRender, _currentDepth, a
 * screenshot - cannot be taken inside a Metal pass: the pass is ended with
 * its images stored, the copy made by a blit, and the pass taken up again
 * with them loaded.  That is two copies of the image through a tile GPU's
 * memory for each, which the engine's use of them (a handful of heat haze
 * and soft particle surfaces in a frame) is paid for with; nothing here
 * adds one of its own.
 *
 * C89.
 */
#ifdef HAVE_METAL_RENDERER

#include <string.h>

#include "metal_internal.h"

typedef struct mtl_targets
{
   unsigned      scene;          /* the scene image, an image id */
   unsigned      sceneWidth;
   unsigned      sceneHeight;
   unsigned char sceneFormat;    /* enum vkb_format */
   unsigned char sceneInFrame;   /* the scene was drawn into the frame image */
   unsigned char composited;     /* a pass onto the frame image has been opened this frame */
   unsigned      inplaceSource;  /* what the open in-place pass reads, or 0 */

   /* the pass that is open */
   unsigned      openColor;      /* 0: the frame image */
   unsigned      openDepth;
   unsigned      openWidth;
   unsigned      openHeight;

   unsigned      sceneDepth;     /* the scene's depth while a side target draws */
   unsigned      ownDepth;       /* the scene image's own depth, when it is not the frame's size */

   unsigned char compositeProgram;
   float         compositeParms[4][4];
   unsigned      compositeLut;

   vkb_capture_sink_t sink;
} mtl_targets_t;

static mtl_targets_t mtl_targets;

/* the open pass's colour image: an id whichever it is */
unsigned metal_target_color(void)
{
   return mtl_targets.openColor ? mtl_targets.openColor : metal_frame_image_id();
}

unsigned metal_target_depth(void)
{
   return mtl_targets.openDepth;
}

/*
================
mtl_bind_target

Opens a pass on a colour image and a depth image, with the viewport and
scissor on the whole of them.  A colour image of 0 is the frame image.
================
*/
static void mtl_bind_target(unsigned color, unsigned depth, unsigned width, unsigned height)
{
   mtl_targets.openColor  = color;
   mtl_targets.openDepth  = depth;
   mtl_targets.openWidth  = width;
   mtl_targets.openHeight = height;
   metal_pass_target(metal_target_color(), depth, width, height);
}

/*
================
mtl_scene_ensure

The scene image, remade when its size or format changes: a resolution or
an option change, never something a frame does.
================
*/
static int mtl_scene_ensure(unsigned width, unsigned height, enum vkb_format format)
{
   unsigned fw = 0, fh = 0;

   if (     mtl_targets.scene
         && mtl_targets.sceneWidth  == width
         && mtl_targets.sceneHeight == height
         && mtl_targets.sceneFormat == (unsigned char)format)
      return 1;

   if (mtl_targets.scene)
      metal_image_destroy(mtl_targets.scene);
   mtl_targets.scene = metal_image_create_target(width, height, format);
   if (!mtl_targets.scene)
      return 0;
   mtl_targets.sceneWidth  = width;
   mtl_targets.sceneHeight = height;
   mtl_targets.sceneFormat = (unsigned char)format;

   /* A scene the size of the frame draws against the frame's depth.  One
    * of another size - the supersampled scene - needs a depth of its own
    * size, made with it. */
   if (mtl_targets.ownDepth)
      metal_image_destroy(mtl_targets.ownDepth);
   mtl_targets.ownDepth = 0;
   metal_frame_extent(&fw, &fh);
   if (width != fw || height != fh)
   {
      mtl_targets.ownDepth = metal_image_create_target(width, height, VKB_FORMAT_DEPTH);
      if (!mtl_targets.ownDepth)
         return 0;
   }
   return 1;
}

/* the depth the frame's scene is drawn against */
static unsigned mtl_scene_depth(void)
{
   if (!mtl_targets.sceneInFrame && mtl_targets.ownDepth)
      return mtl_targets.ownDepth;
   return metal_frame_depth_id();
}

int metal_target_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat)
{
   /* each frame starts with the plain copy as its composite, as the Vulkan
    * backend's does; the display transform replaces it when it runs */
   mtl_targets.composited       = 0;
   mtl_targets.inplaceSource    = 0;
   mtl_targets.sceneDepth       = 0;
   mtl_targets.compositeProgram = VKB_PROGRAM_BLIT;
   mtl_targets.compositeLut     = 0;
   memset(mtl_targets.compositeParms, 0, sizeof(mtl_targets.compositeParms));

   if (target == VKB_TARGET_SCENE)
   {
      if (!mtl_scene_ensure(width, height, sceneFormat))
         return 0;
      mtl_targets.sceneInFrame = 0;
      mtl_bind_target(mtl_targets.scene, mtl_scene_depth(), width, height);
      return 1;
   }

   metal_frame_extent(&width, &height);
   mtl_targets.sceneInFrame = 1;
   mtl_bind_target(0, metal_frame_depth_id(), width, height);
   return 1;
}

/* The scene as something to sample: the scene image, or the frame image
 * when the frame drew straight into it - which the bloom's bright pass
 * reads, on a target of its own, before the display transform runs. */
unsigned metal_image_scene_ref(void)
{
   return mtl_targets.sceneInFrame ? metal_frame_image_id() : mtl_targets.scene;
}

int metal_scene_in_frame(void)
{
   return mtl_targets.sceneInFrame;
}

void metal_target_extent(unsigned *width, unsigned *height)
{
   if (width)
      *width = mtl_targets.openWidth;
   if (height)
      *height = mtl_targets.openHeight;
}

/* The scene's depth while a side target draws: it is no pass's depth
 * then, and sampled as any texture is. */
unsigned metal_image_scene_depth_ref(void)
{
   return mtl_targets.sceneDepth;
}

/*
================
metal_post_begin
metal_post_end

A colour-only pass on a target image, or on the frame image when the
target is 0, drawn with fullscreen triangles.  Beginning a pass ends the
one before it, so its image can be sampled.
================
*/
int metal_post_begin(unsigned target, unsigned width, unsigned height)
{
   mtl_image_t *im = metal_image_get(target);
   unsigned tw = 0, th = 0;

   if (!mtl.frameOpen || !metal_owner() || (target && !im))
      return 0;
   /* the pass is on all of the image; what is drawn into is the part
    * that was asked for */
   if (im)
   {
      tw = im->width;
      th = im->height;
   }
   else
      metal_frame_extent(&tw, &th);
   mtl_bind_target(target, 0, tw, th);
   if (width && height)
   {
      metal_viewport(0, 0, (int)width, (int)height);
      metal_scissor(0, 0, (int)width, (int)height);
   }
   if (!target)
      mtl_targets.composited = 1;
   return 1;
}

void metal_post_end(void)
{
   if (!mtl.frameOpen || !metal_owner())
      return;
   /* the pass ends here, so that its image may be sampled by what is
    * drawn next, into whatever that is */
   metal_pass_end(1);
   mtl_targets.inplaceSource = 0;
}

/*
================
metal_post_begin_inplace

The frame image read and written in one pass: the display transform
without a scene image.  Nothing is copied for it: the pass reads the frame
image where it is and writes the sync index's second texture, which is the
frame image from there on (metal_frame_image_swap).
================
*/
int metal_post_begin_inplace(void)
{
   unsigned w = 0, h = 0, source;

   if (!mtl.frameOpen || !metal_owner())
      return 0;
   metal_frame_extent(&w, &h);
   if (!w || !h)
      return 0;
   /* what was drawn into the frame image is finished first */
   metal_pass_end(1);
   source = metal_frame_image_swap();
   if (!source)
      return 0;
   mtl_bind_target(0, 0, w, h);
   mtl_targets.composited    = 1;
   mtl_targets.inplaceSource = source;
   return 1;
}

unsigned metal_inplace_source(void)
{
   return mtl_targets.inplaceSource;
}

/*
================
metal_target_end_frame

A frame drawn into the scene image that nothing has put onto the frame
image yet gets there here, through the composite program the engine set or
the plain copy: what the Vulkan backend's vkb_composite does.
================
*/
void metal_target_end_frame(void)
{
   vkb_draw_block_t block;
   vkb_draw_t d;
   unsigned fw = 0, fh = 0;

   metal_frame_extent(&fw, &fh);
   if (     mtl_targets.sceneInFrame || mtl_targets.composited || !mtl_targets.scene
         || !fw || !fh || !mtl_targets.sceneWidth || !mtl_targets.sceneHeight)
      return;

   mtl_bind_target(0, 0, fw, fh);
   mtl_targets.composited = 1;

   memset(&block, 0, sizeof(block));
   memcpy(block.vertexParms, mtl_targets.compositeParms, sizeof(block.vertexParms));
   block.screenParms[0] = 1.0f / (float)mtl_targets.sceneWidth;
   block.screenParms[1] = 1.0f / (float)mtl_targets.sceneHeight;
   block.screenParms[2] = (float)mtl_targets.sceneWidth / (float)fw;
   block.screenParms[3] = (float)mtl_targets.sceneHeight / (float)fh;
   block.glColor[0] = block.glColor[1] = block.glColor[2] = block.glColor[3] = 1.0f;

   memset(&d, 0, sizeof(d));
   d.block     = &block;
   d.image[0]  = mtl_targets.scene;
   d.image[1]  = mtl_targets.compositeLut;
   d.program   = mtl_targets.compositeProgram;
   d.layout    = VKB_VERTEX_DRAWVERT;
   d.cull      = VKB_CULL_NONE;
   d.stateBits = 0x00010000u /* GLS_DEPTHFUNC_ALWAYS */ | 0x00000100u /* GLS_DEPTHMASK */;
   metal_draw_fullscreen(&d);
}

/*
================
metal_side_begin
metal_side_end

A side target: a colour image and a depth image of one size, drawn with
the scene's programs while the scene's own depth is sampled.
================
*/
int metal_side_begin(unsigned color, unsigned depth)
{
   mtl_image_t *im = metal_image_get(color);

   if (!mtl.frameOpen || !metal_owner() || !im || !metal_image_get(depth))
      return 0;
   mtl_targets.sceneDepth = mtl_scene_depth();
   mtl_bind_target(color, depth, im->width, im->height);
   return 1;
}

void metal_side_end(void)
{
   unsigned w = 0, h = 0;

   if (!mtl.frameOpen || !metal_owner())
      return;
   mtl_targets.sceneDepth = 0;
   metal_frame_extent(&w, &h);
   if (!mtl_targets.sceneInFrame)
   {
      w = mtl_targets.sceneWidth;
      h = mtl_targets.sceneHeight;
   }
   /* back to what the frame was drawing into, depth writable again */
   mtl_bind_target(mtl_targets.sceneInFrame ? 0 : mtl_targets.scene, mtl_scene_depth(), w, h);
}

/*
================
mtl_copy

A rectangle of one image into another of the same format, between the
pass's draws: the pass is ended with what it drew stored, and goes on
after with it loaded.
================
*/
static void mtl_copy(mtl_image_t *from, unsigned sx, unsigned sy,
      mtl_image_t *to, unsigned dx, unsigned dy, unsigned w, unsigned h)
{
   mtl_origin_t src, dst;
   mtl_size_t size;
   id pool, blit;

   if (     !from || !to || from == to || !mtl.cmd
         || metal_format((enum vkb_format)from->format)->format
            != metal_format((enum vkb_format)to->format)->format
         || sx >= from->width || sy >= from->height || dx >= to->width || dy >= to->height)
      return;
   /* inside both */
   if (w > from->width - sx)
      w = from->width - sx;
   if (h > from->height - sy)
      h = from->height - sy;
   if (w > to->width - dx)
      w = to->width - dx;
   if (h > to->height - dy)
      h = to->height - dy;
   if (!w || !h)
      return;

   src.x = sx;  src.y = sy;  src.z = 0;
   dst.x = dx;  dst.y = dy;  dst.z = 0;
   size.width  = w;
   size.height = h;
   size.depth  = 1;

   metal_pass_break();
   pool = metal_pool_new();
   blit = metal_send(mtl.cmd, "blitCommandEncoder");
   if (blit)
   {
      MTL_CALL(void, (id, SEL, id, mtl_uint, mtl_uint, mtl_origin_t, mtl_size_t, id,
            mtl_uint, mtl_uint, mtl_origin_t))(blit,
            MTL_SEL("copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
               "toTexture:destinationSlice:destinationLevel:destinationOrigin:"),
            from->tex, (mtl_uint)0, (mtl_uint)0, src, size, to->tex, (mtl_uint)0, (mtl_uint)0, dst);
      metal_send(blit, "endEncoding");
   }
   metal_pool_drain(pool);
}

/*
================
metal_copy_color
metal_copy_color_part
metal_copy_depth

The frame's scene copies, for the stages that read them: _currentRender and
_currentDepth.  The engine's rectangle is measured from the bottom, as GL
has it, so it is flipped here.
================
*/
static void mtl_copy_region(unsigned source, unsigned image, int x, int y, int w, int h,
      int dstX, int dstY)
{
   const int th = (int)mtl_targets.openHeight;
   mtl_image_t *to = metal_image_get(image);
   int top;

   if (!mtl.frameOpen || !metal_owner() || !to || w <= 0 || h <= 0 || th <= 0
         || dstX < 0 || dstY < 0)
      return;
   /* the part of it that is on the target */
   if (x < 0)
   {
      w += x;
      x  = 0;
   }
   if (y < 0)
   {
      h += y;
      y  = 0;
   }
   top = th - (y + h);
   if (top < 0)
   {
      h  += top;
      top = 0;
   }
   /* dstY is from the image's bottom, as y is from the target's: the
    * rectangle's rows end at the image's last row less that, which is where
    * the stages that read the copy look for them */
   if (w <= 0 || h <= 0 || (int)to->height < dstY + h)
      return;
   mtl_copy(metal_image_get(source), (unsigned)x, (unsigned)top,
         to, (unsigned)dstX, (unsigned)((int)to->height - (dstY + h)), (unsigned)w, (unsigned)h);
}

void metal_copy_color(unsigned image, int x, int y, int w, int h)
{
   mtl_copy_region(metal_target_color(), image, x, y, w, h, 0, 0);
}

void metal_copy_color_part(unsigned image, int x, int y, int w, int h,
      int px, int py, int pw, int ph)
{
   (void)w;
   (void)h;
   /* the part px, py, pw, ph of that rectangle, from its corner */
   mtl_copy_region(metal_target_color(), image, x + px, y + py, pw, ph, px, py);
}

void metal_copy_depth(unsigned image, int x, int y, int w, int h)
{
   mtl_copy_region(mtl_targets.openDepth, image, x, y, w, h, 0, 0);
}

void metal_set_composite(enum vkb_program program, const float parms[4][4], unsigned lut)
{
   mtl_targets.compositeProgram = (unsigned char)program;
   if (parms)
      memcpy(mtl_targets.compositeParms, parms, sizeof(mtl_targets.compositeParms));
   else
      memset(mtl_targets.compositeParms, 0, sizeof(mtl_targets.compositeParms));
   mtl_targets.compositeLut = lut;
}

/*
================
metal_set_capture_sink
metal_capture
metal_captures_deliver

The screenshots the game asks for in play: a save's preview, an objective.
A read back is the one thing that leaves the GPU, and never with a wait:
the rectangle is copied into a buffer by the frame's own commands, and at
a handoff after the GPU is past that frame - one or a few later - the rows
go to the sink, on the main thread.

A buffer is made at a capture and kept for the next one it is large enough
for: a capture is a save or an objective, not a frame.
================
*/
#define MTL_MAX_CAPTURES 4

typedef struct mtl_capture
{
   id             buffer;
   unsigned char *map;
   unsigned       bufferBytes;
   unsigned       serial;      /* the frame whose commands fill it */
   unsigned       width;
   unsigned       height;
   unsigned char  format;      /* enum vkb_format, what the sink is told */
   unsigned char  pending;
   char           name[256];
} mtl_capture_t;

static mtl_capture_t mtl_captures[MTL_MAX_CAPTURES];

void metal_set_capture_sink(vkb_capture_sink_t sink)
{
   mtl_targets.sink = sink;
}

int metal_capture(int x, int y, int w, int h, const char *name)
{
   mtl_image_t *color = metal_image_get(metal_target_color());
   const mtl_format_t *fmt;
   mtl_capture_t *c = NULL;
   mtl_origin_t at;
   mtl_size_t size;
   id pool, blit;
   unsigned i, bytes;
   const int tw = (int)mtl_targets.openWidth;
   const int th = (int)mtl_targets.openHeight;

   if (!mtl.frameOpen || !metal_owner() || !color || !name || w <= 0 || h <= 0)
      return 0;
   if (x < 0 || y < 0 || x + w > tw || y + h > th)
      return 0;
   for (i = 0; i < MTL_MAX_CAPTURES; i++)
   {
      if (!mtl_captures[i].pending)
      {
         c = &mtl_captures[i];
         break;
      }
   }
   if (!c)
      return 0;
   fmt   = metal_format((enum vkb_format)color->format);
   bytes = (unsigned)w * (unsigned)h * fmt->texelBytes;
   if (!c->buffer || c->bufferBytes < bytes)
   {
      /* a capture that is not pending has a buffer the GPU is done with */
      metal_release(&c->buffer);
      c->buffer = metal_buffer_new(bytes, MTL_STORAGE_SHARED);
      c->map    = c->buffer ? (unsigned char *)metal_send(c->buffer, "contents") : NULL;
      if (!c->map)
      {
         metal_release(&c->buffer);
         return 0;
      }
      c->bufferBytes = bytes;
   }

   /* the engine's rectangle is from the bottom; the image's rows from the top */
   at.x = (mtl_uint)x;
   at.y = (mtl_uint)(th - (y + h));
   at.z = 0;
   size.width  = (mtl_uint)w;
   size.height = (mtl_uint)h;
   size.depth  = 1;

   /* what was drawn so far is what is read */
   metal_pass_break();
   pool = metal_pool_new();
   blit = metal_send(mtl.cmd, "blitCommandEncoder");
   if (blit)
   {
      MTL_CALL(void, (id, SEL, id, mtl_uint, mtl_uint, mtl_origin_t, mtl_size_t, id,
            mtl_uint, mtl_uint, mtl_uint))(blit,
            MTL_SEL("copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
               "toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:"),
            color->tex, (mtl_uint)0, (mtl_uint)0, at, size, c->buffer, (mtl_uint)0,
            (mtl_uint)w * fmt->texelBytes, (mtl_uint)bytes);
      metal_send(blit, "endEncoding");
   }
   metal_pool_drain(pool);
   if (!blit)
      return 0;

   c->serial = mtl.serialNext;
   c->width  = (unsigned)w;
   c->height = (unsigned)h;
   c->format = color->format;
   strncpy(c->name, name, sizeof(c->name) - 1);
   c->name[sizeof(c->name) - 1] = 0;
   c->pending = 1;
   return 1;
}

/* At the handoff, on the main thread with the render thread idle, after
 * metal_frames_poll has looked at the frames' command buffers. */
void metal_captures_deliver(void)
{
   unsigned i;

   for (i = 0; i < MTL_MAX_CAPTURES; i++)
   {
      mtl_capture_t *c = &mtl_captures[i];

      if (!c->pending || c->serial > mtl.serialDone)
         continue;
      c->pending = 0;
      if (mtl_targets.sink && c->map)
         mtl_targets.sink(c->map, c->width, c->height, (enum vkb_format)c->format, c->name);
   }
}

int metal_targets_init(void)
{
   memset(&mtl_targets, 0, sizeof(mtl_targets));
   memset(mtl_captures, 0, sizeof(mtl_captures));
   return 1;
}

void metal_targets_shutdown(void)
{
   unsigned i;

   for (i = 0; i < MTL_MAX_CAPTURES; i++)
      metal_release(&mtl_captures[i].buffer);
   memset(mtl_captures, 0, sizeof(mtl_captures));
   memset(&mtl_targets, 0, sizeof(mtl_targets));
}

#endif /* HAVE_METAL_RENDERER */
