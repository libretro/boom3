/*
 * d3d9_frame: the frame's own images, and the handover to the frontend.
 *
 * The frontend does not copy the frame anywhere.  The backend keeps one
 * texture per sync index the frontend can hand out, draws into the one for
 * this frame, and gives it over with set_texture; from then until
 * wait_sync_index returns for that index again the texture is the
 * frontend's, so it is neither drawn into nor freed.
 *
 * Two things about the interface shape the code here:
 *
 *   - There is one device and the frontend shares it, so it is taken and
 *     given back around the work that uses it.  lock_context says whether
 *     the frontend has used it since the core last let go; when it has,
 *     every state and every binding is whatever the frontend left, and all
 *     of it has to be set again.  That is what d3d9_frame_state_lost()
 *     reports to the modules that set things.
 *
 *   - The lock must not be held across video_refresh or across a return
 *     from retro_run, so the frame takes it at begin and gives it back at
 *     end, and wait_sync_index is called before the lock is taken.  The
 *     frame's draws are inside one BeginScene and EndScene, which closes
 *     before the texture is handed over.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include <retro_atomic.h>

#include "d3d9_internal.h"
/* the render thread is the engine side's, not Vulkan's: who is asking */
#include "../vk/vk_thread.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_d3d9.h"

typedef struct dx9_frame_image
{
   IDirect3DTexture9 *texture;
   IDirect3DSurface9 *surface;
   unsigned           image;    /* the same texture as an image id */
} dx9_frame_image_t;

typedef struct dx9_frames
{
   dx9_frame_image_t images[DX9_FRAMES];
   unsigned            mask;          /* the sync indices the frontend hands out */
   unsigned            count;         /* images made, one per set bit */
   unsigned            index;         /* the index this frame belongs to */
   unsigned            depth;         /* the scene's depth target, an image id */
   unsigned char       stateLost;     /* the frontend used the device: set everything again */
   unsigned char       open;          /* between begin and end */
   unsigned            width;
   unsigned            height;
   unsigned char       engineFormat;  /* enum vkb_format */

   /* What the engine last asked for.  Direct3D carries the depth range in
    * the viewport, so setting a viewport would otherwise throw away the
    * weapon's range the way GL never does; and both are issued again after
    * the frontend has used the device, and after a target is bound, which
    * puts the viewport and the scissor on the whole of it. */
   int                 viewportRect[4];
   int                 scissorRect[4];
   float               depthRange[2];
   unsigned            targetHeight;  /* the open target's, which the flip uses */
} dx9_frames_t;

static dx9_frames_t dx9_frames;

/* issued together from several places: frame begin, a change, and after the
 * frontend has used the context */
static void dx9_viewport_issue(void);
static void dx9_scissor_issue(void);
static void dx9_frame_release_to_frontend(void);

/*
================
dx9_frame_images_free
================
*/
static void dx9_frame_images_free(void)
{
   unsigned i;

   d3d9_context_enter();
   for (i = 0; i < DX9_FRAMES; i++)
   {
      if (dx9_frames.images[i].image)
         d3d9_image_destroy(dx9_frames.images[i].image);
      if (dx9_frames.images[i].surface)
         IDirect3DSurface9_Release(dx9_frames.images[i].surface);
      if (dx9_frames.images[i].texture)
         IDirect3DTexture9_Release(dx9_frames.images[i].texture);
      memset(&dx9_frames.images[i], 0, sizeof(dx9_frames.images[i]));
   }
   d3d9_context_leave();
   dx9_frames.count = 0;
}

/*
================
dx9_frame_release_to_frontend

Tells the frontend there is no texture of the core's and waits for it to be
done with the one it had.  Used before any image it might hold is freed:
before a remake, and at teardown.
================
*/
static void dx9_frame_release_to_frontend(void)
{
   if (!d3d9.iface)
      return;
   /* set_texture is called with the lock held, withdrawing included;
    * wait_sync_index without it, because the frontend's own thread needs
    * the lock to finish with what it has */
   d3d9_context_enter();
   d3d9.iface->set_texture(d3d9.iface->handle, NULL);
   d3d9_context_leave();
   d3d9.iface->wait_sync_index(d3d9.iface->handle);
}

/*
================
dx9_frame_images_make

One texture per sync index the frontend can hand out.  They are sampled as
well as drawn into: the bloom's bright pass reads the frame image when the
scene was drawn straight into it.
================
*/
static int dx9_frame_images_make(unsigned width, unsigned height, enum vkb_format engineFormat)
{
   const D3DFORMAT format = d3d9_target_format(engineFormat);
   unsigned i;
   unsigned needed = 0;
   unsigned mask = dx9_frames.mask;

   if (format == D3DFMT_UNKNOWN)
      return 0;

   /* the frontend may still be reading a texture handed over earlier */
   dx9_frame_release_to_frontend();
   dx9_frame_images_free();

   /* an index is a bit of the mask: images up to the highest one set */
   for (i = 0; i < 32; i++)
   {
      if (mask & (1u << i))
         needed = i + 1;
   }
   if (!needed || needed > DX9_FRAMES)
      return 0;

   d3d9_context_enter();
   for (i = 0; i < needed; i++)
   {
      dx9_frame_image_t *fi = &dx9_frames.images[i];

      if (     FAILED(IDirect3DDevice9_CreateTexture(d3d9.device, width, height, 1,
                  D3DUSAGE_RENDERTARGET, format, D3DPOOL_DEFAULT, &fi->texture, NULL))
            || !fi->texture
            || FAILED(IDirect3DTexture9_GetSurfaceLevel(fi->texture, 0, &fi->surface))
            || !fi->surface)
         break;
      fi->image = d3d9_image_wrap(fi->texture, fi->surface, width, height, engineFormat, format);
      if (!fi->image)
         break;
   }
   d3d9_context_leave();
   if (i < needed)
   {
      dx9_frame_images_free();
      return 0;
   }

   dx9_frames.count        = needed;
   dx9_frames.width        = width;
   dx9_frames.height       = height;
   dx9_frames.engineFormat = (unsigned char)engineFormat;
   return 1;
}

/*
================
dx9_context_side
d3d9_context_enter
d3d9_context_leave

The device context is the frontend's and is shared: libretro_d3d9.h says
the core may use it only between lock_context and unlock_context.  A frame
holds it from begin to end; the uploads do not run in a frame - images and
static geometry load between them, and the front end maps its ring while
the frame is being built - so those take it themselves, around the one
call.

Two of the core's threads use it, in turn: the one that runs the core, and
the render thread while it records a frame.  Which of them holds it is an
atomic the two read; the depth belongs to whoever that is.  Taking it again
on the side that holds it costs a load and an increment and never reaches
the frontend's lock, which is what a draw inside a frame does several
times over.

The side that runs the core asking while the render thread has a frame in
hand is counted: it is safe - the frontend's lock keeps the two apart - but
it is that thread waiting for the frame to finish, which it is not meant
to do.
================
*/
#define DX9_SIDE_NONE   0
#define DX9_SIDE_MAIN   1
#define DX9_SIDE_RENDER 2

static retro_atomic_int_t dx9_context_holder;   /* DX9_SIDE_ */
static unsigned           dx9_context_depth;    /* the holder's */
static retro_atomic_int_t dx9_context_waits;

static int dx9_context_side(void)
{
   return vkt_on_render_thread() ? DX9_SIDE_RENDER : DX9_SIDE_MAIN;
}

void d3d9_context_enter(void)
{
   const int side = dx9_context_side();

   if (retro_atomic_load_acquire_int(&dx9_context_holder) == side)
   {
      dx9_context_depth++;
      return;
   }

   if (side == DX9_SIDE_MAIN && vkt_busy())
      retro_atomic_fetch_add_int(&dx9_context_waits, 1);

   /* Whether the frontend has used the context since the core let go:
    * when it has, nothing the core bound is still bound. */
   if (d3d9.iface->lock_context && d3d9.iface->lock_context(d3d9.iface->handle))
      dx9_frames.stateLost = 1;

   dx9_context_depth = 1;
   retro_atomic_store_release_int(&dx9_context_holder, side);
}

void d3d9_context_leave(void)
{
   if (retro_atomic_load_acquire_int(&dx9_context_holder) != dx9_context_side())
      return;
   if (--dx9_context_depth)
      return;
   retro_atomic_store_release_int(&dx9_context_holder, DX9_SIDE_NONE);
   if (d3d9.iface->unlock_context)
      d3d9.iface->unlock_context(d3d9.iface->handle);
}

unsigned d3d9_context_waits(void)
{
   return (unsigned)retro_atomic_load_acquire_int(&dx9_context_waits);
}

/*
================
d3d9_frame_state_lost

Whether everything has to be bound again.  Cleared by the caller once it
has done so.
================
*/
int d3d9_frame_state_lost(void)
{
   return dx9_frames.stateLost;
}

void d3d9_frame_state_bound(void)
{
   if (dx9_frames.stateLost && dx9_frames.open)
   {
      /* the frontend left its own viewport and scissor behind */
      dx9_viewport_issue();
      dx9_scissor_issue();
   }
   dx9_frames.stateLost = 0;
}

/*
================
d3d9_frame_depth_id
d3d9_frame_image_id
d3d9_frame_extent
d3d9_frame_target_extent
d3d9_frame_viewport_size
d3d9_frame_depth

What the other modules need of the frame's own image.  The flip the
viewport and scissor make is against the open target's height, not the
frame's, so the target module tells the frame module which that is.
================
*/
unsigned d3d9_frame_depth_id(void)
{
   return dx9_frames.depth;
}

unsigned d3d9_frame_image_id(void)
{
   if (dx9_frames.index >= dx9_frames.count)
      return 0;
   return dx9_frames.images[dx9_frames.index].image;
}

void d3d9_frame_extent(unsigned *width, unsigned *height)
{
   if (width)
      *width = dx9_frames.width;
   if (height)
      *height = dx9_frames.height;
}

void d3d9_frame_target_extent(unsigned width, unsigned height)
{
   dx9_frames.targetHeight = height;
   (void)width;
}

void d3d9_frame_viewport_size(float *width, float *height)
{
   *width  = (float)(dx9_frames.viewportRect[2] > 0 ? dx9_frames.viewportRect[2] : 1);
   *height = (float)(dx9_frames.viewportRect[3] > 0 ? dx9_frames.viewportRect[3] : 1);
}

d3d9_image_t *d3d9_frame_depth(void)
{
   return d3d9_image_get(dx9_frames.depth);
}

/*
================
d3d9_frame_format

The frame image's format.  The frontend reads it as it is, so a PQ frame is
10-bit; a change remakes the images, which is an event and not something a
frame does.
================
*/
int d3d9_frame_format(enum vkb_format format)
{
   if (d3d9_target_format(format) == D3DFMT_UNKNOWN || format == VKB_FORMAT_DEPTH)
      return 0;
   if ((unsigned char)format == dx9_frames.engineFormat && dx9_frames.count)
      return 1;
   if (dx9_frames.open)
      return 0;
   return dx9_frame_images_make(dx9_frames.width, dx9_frames.height, format);
}

enum vkb_format d3d9_frame_engine_format(void)
{
   return (enum vkb_format)dx9_frames.engineFormat;
}

/*
================
d3d9_begin_frame

Waits for the frontend to be done with the texture for this frame's sync
index - which must happen before the lock is taken, because the frontend's
own thread needs the lock to finish - then takes the device, opens the
scene and binds the frame's target.
================
*/
int d3d9_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat)
{
   if (!d3d9.ready || dx9_frames.open)
      return 0;

   dx9_frames.index = d3d9.iface->get_sync_index(d3d9.iface->handle);
   /* not with the lock held: the frontend's own thread needs it to finish */
   d3d9.iface->wait_sync_index(d3d9.iface->handle);

   /* The size given is the target's: the frame image's when the frame
    * draws into it, the scene image's when it draws there first - a
    * supersampled scene is larger than the frame it resolves into, and the
    * frame images stay the size the frontend shows. */
   if (target == VKB_TARGET_FRAME && (width != dx9_frames.width || height != dx9_frames.height))
   {
      if (!dx9_frame_images_make(width, height, (enum vkb_format)dx9_frames.engineFormat))
         return 0;
   }
   if (dx9_frames.index >= dx9_frames.count || !dx9_frames.images[dx9_frames.index].image)
      return 0;

   d3d9_context_enter();
   if (FAILED(IDirect3DDevice9_BeginScene(d3d9.device)))
   {
      d3d9_context_leave();
      return 0;
   }

   /* Nothing set for the last frame is taken as set for this one, whether
    * or not the frontend used the device in between: the geometry is in
    * this frame's buffers, which are other buffers than the last frame's
    * under the same numbers. */
   dx9_frames.stateLost = 1;
   dx9_frames.open = 1;

   dx9_frames.depthRange[0] = 0.0f;
   dx9_frames.depthRange[1] = 1.0f;
   if (!d3d9_target_begin_frame(target, width, height, sceneFormat))
   {
      dx9_frames.open = 0;
      IDirect3DDevice9_EndScene(d3d9.device);
      d3d9_context_leave();
      return 0;
   }
   return 1;
}

/*
================
d3d9_end_frame

Closes the scene, hands the frame's texture to the frontend and gives the
device back.  From here until wait_sync_index returns for this index again
the texture is the frontend's.
================
*/
int d3d9_end_frame(void)
{
   if (!dx9_frames.open)
      return 0;

   /* a scene nothing has composited yet goes onto the frame image now */
   d3d9_target_end_frame();
   IDirect3DDevice9_EndScene(d3d9.device);

   d3d9.iface->set_texture(d3d9.iface->handle, dx9_frames.images[dx9_frames.index].texture);

   /* the lock may not be held across video_refresh */
   dx9_frames.open = 0;
   d3d9_context_leave();
   return 1;
}

/*
================
d3d9_viewport
d3d9_scissor
d3d9_depth_range

In window pixels with the origin at the bottom left, as the engine has
them; Direct3D counts from the top, so the flip happens here.
================
*/
static void dx9_viewport_issue(void)
{
   D3DVIEWPORT9 vp;
   int y = (int)dx9_frames.targetHeight - (dx9_frames.viewportRect[1] + dx9_frames.viewportRect[3]);

   vp.X      = (DWORD)(dx9_frames.viewportRect[0] > 0 ? dx9_frames.viewportRect[0] : 0);
   vp.Y      = (DWORD)(y > 0 ? y : 0);
   vp.Width  = (DWORD)(dx9_frames.viewportRect[2] > 0 ? dx9_frames.viewportRect[2] : 1);
   vp.Height = (DWORD)(dx9_frames.viewportRect[3] > 0 ? dx9_frames.viewportRect[3] : 1);
   vp.MinZ   = dx9_frames.depthRange[0];
   vp.MaxZ   = dx9_frames.depthRange[1] > dx9_frames.depthRange[0] ? dx9_frames.depthRange[1] : 1.0f;
   IDirect3DDevice9_SetViewport(d3d9.device, &vp);
}

void d3d9_frame_scissor(RECT *rect)
{
   rect->left   = dx9_frames.scissorRect[0];
   rect->right  = dx9_frames.scissorRect[0] + dx9_frames.scissorRect[2];
   rect->top    = (int)dx9_frames.targetHeight - (dx9_frames.scissorRect[1] + dx9_frames.scissorRect[3]);
   rect->bottom = (int)dx9_frames.targetHeight - dx9_frames.scissorRect[1];
   if (rect->left < 0)
      rect->left = 0;
   if (rect->top < 0)
      rect->top = 0;
   if (rect->right < rect->left)
      rect->right = rect->left;
   if (rect->bottom < rect->top)
      rect->bottom = rect->top;
}

static void dx9_scissor_issue(void)
{
   RECT rect;

   d3d9_frame_scissor(&rect);
   IDirect3DDevice9_SetScissorRect(d3d9.device, &rect);
}

void d3d9_viewport(int x, int y, int w, int h)
{
   dx9_frames.viewportRect[0] = x;
   dx9_frames.viewportRect[1] = y;
   dx9_frames.viewportRect[2] = w;
   dx9_frames.viewportRect[3] = h;
   dx9_viewport_issue();
}

void d3d9_scissor(int x, int y, int w, int h)
{
   dx9_frames.scissorRect[0] = x;
   dx9_frames.scissorRect[1] = y;
   dx9_frames.scissorRect[2] = w;
   dx9_frames.scissorRect[3] = h;
   dx9_scissor_issue();
}

void d3d9_depth_range(float near_, float far_)
{
   /* kept and issued with the viewport rather than read back */
   dx9_frames.depthRange[0] = near_;
   dx9_frames.depthRange[1] = far_;
   dx9_viewport_issue();
}

/*
================
d3d9_frames_init

The frame images and the scene's depth.  The sync index mask is asked for
once: it says how many images the frontend can have in flight, and a core
that made fewer would hand back a texture the frontend is still reading.
================
*/
int d3d9_frames_init(void)
{
   memset(&dx9_frames, 0, sizeof(dx9_frames));

   dx9_frames.mask = d3d9.iface->get_sync_index_mask(d3d9.iface->handle);
   if (!dx9_frames.mask)
      return 0;

   if (!dx9_frame_images_make(d3d9.frameWidth, d3d9.frameHeight, VKB_FORMAT_RGBA8))
      return 0;

   dx9_frames.depth = d3d9_image_create_target(d3d9.frameWidth, d3d9.frameHeight, VKB_FORMAT_DEPTH);
   if (!dx9_frames.depth)
   {
      dx9_frame_images_free();
      return 0;
   }

   /* nothing of the core's is set yet */
   dx9_frames.stateLost = 1;
   return 1;
}

/*
================
d3d9_frames_shutdown

The frontend may still be reading the texture it was last given, so it is
told there is none before anything is freed.
================
*/
void d3d9_frames_shutdown(void)
{
   dx9_frame_release_to_frontend();
   if (dx9_frames.depth)
      d3d9_image_destroy(dx9_frames.depth);
   dx9_frame_images_free();
   memset(&dx9_frames, 0, sizeof(dx9_frames));
}
