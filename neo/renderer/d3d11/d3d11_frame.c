/*
 * d3d11_frame: the frame's own images, and the handover to the frontend.
 *
 * The frontend does not copy the frame anywhere.  The backend keeps one
 * texture per sync index the frontend can hand out, draws into the one for
 * this frame, and gives it over with set_texture; from then until
 * wait_sync_index returns for that index again the texture is the
 * frontend's, so it is neither drawn into nor freed.  That is the same
 * shape the Vulkan backend's frame images have.
 *
 * Two things about D3D11's interface shape the code here:
 *
 *   - There is one device context and the frontend shares it, so it is
 *     taken and given back around the work that uses it.  lock_context
 *     says whether the frontend has used it since the core last let go;
 *     when it has, every binding and every piece of state is whatever the
 *     frontend left, and all of it has to be set again.  That is what
 *     d3d11_frame_state_lost() reports to the modules that bind things.
 *
 *   - The lock must not be held across video_refresh or across a return
 *     from retro_run, so the frame takes it at begin and gives it back at
 *     end, and wait_sync_index is called before the lock is taken.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include <retro_atomic.h>

#include "d3d11_internal.h"
/* the render thread is the engine side's, not Vulkan's: who is asking */
#include "../vk/vk_thread.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_d3d11.h"

typedef struct dx11_frame_image
{
   ID3D11Texture2D        *texture;
   ID3D11RenderTargetView *rtv;
   unsigned                sample;   /* the same texture as an image id, to sample */
} dx11_frame_image_t;

typedef struct dx11_frames
{
   dx11_frame_image_t images[DX11_FRAMES];
   unsigned            mask;          /* the sync indices the frontend hands out */
   unsigned            count;         /* images made, one per set bit */
   unsigned            index;         /* the index this frame belongs to */
   unsigned            depth;         /* the scene's depth target, an image id */
   unsigned char       stateLost;     /* the frontend used the context: rebind everything */
   unsigned char       open;          /* between begin and end */
   unsigned            width;
   unsigned            height;
   DXGI_FORMAT         format;
   unsigned char       engineFormat;  /* the same, as enum vkb_format */
   /* What the engine last asked for.  D3D11 carries the depth range in the
    * viewport, so setting a viewport would otherwise throw away the
    * weapon's range the way GL never does; and the scissor has to be
    * re-issued after the frontend has used the context, because every
    * rasterizer state has ScissorEnable set. */
   int                 viewportRect[4];
   int                 scissorRect[4];
   float               depthRange[2];
   unsigned            targetHeight;  /* the open target's, which the flip uses */
} dx11_frames_t;

static dx11_frames_t dx11_frames;

/* issued together from several places: frame begin, a change, and after the
 * frontend has used the context */
static void dx11_viewport_issue(void);
static void dx11_scissor_issue(void);
static void dx11_frame_release_to_frontend(void);

/*
================
dx11_frame_images_free
================
*/
static void dx11_frame_images_free(void)
{
   unsigned i;

   for (i = 0; i < DX11_FRAMES; i++)
   {
      if (dx11_frames.images[i].sample)
      {
         d3d11_image_destroy(dx11_frames.images[i].sample);
         dx11_frames.images[i].sample = 0;
      }
      if (dx11_frames.images[i].rtv)
      {
         ID3D11RenderTargetView_Release(dx11_frames.images[i].rtv);
         dx11_frames.images[i].rtv = NULL;
      }
      if (dx11_frames.images[i].texture)
      {
         ID3D11Texture2D_Release(dx11_frames.images[i].texture);
         dx11_frames.images[i].texture = NULL;
      }
   }
   dx11_frames.count = 0;
}

/*
================
dx11_frame_release_to_frontend

Tells the frontend there is no texture of the core's and waits for it to be
done with the one it had.  Used before any image it might hold is freed:
before a remake, and at teardown.
================
*/
static void dx11_frame_release_to_frontend(void)
{
   if (!d3d11.iface)
      return;
   /* set_texture is called with the lock held, withdrawing included;
    * wait_sync_index without it, because the frontend's own thread needs
    * the lock to finish with what it has */
   d3d11_context_enter();
   if (d3d11.iface->set_texture)
      d3d11.iface->set_texture(d3d11.iface->handle, NULL);
   d3d11_context_leave();
   if (d3d11.iface->wait_sync_index)
      d3d11.iface->wait_sync_index(d3d11.iface->handle);
}

/*
================
dx11_frame_images_make

One texture per sync index the frontend can hand out.  They are sampled as
well as drawn into, because the display transform reads the frame image
where it has to take a copy of it.
================
*/
static int dx11_frame_images_make(unsigned width, unsigned height, DXGI_FORMAT format,
      enum vkb_format engineFormat)
{
   D3D11_TEXTURE2D_DESC desc;
   D3D11_RENDER_TARGET_VIEW_DESC rtv;
   unsigned i;
   unsigned needed = 0;
   unsigned mask = dx11_frames.mask;

   /* The frontend may still be reading a texture handed over under another
    * sync index: wait_sync_index covers the current one alone, so the
    * texture is withdrawn first, which is what makes the rest safe to drop.
    * libretro_d3d11.h: "the core must not draw into it, and must keep it
    * alive". */
   dx11_frame_release_to_frontend();

   dx11_frame_images_free();

   while (mask)
   {
      needed += (mask & 1u);
      mask >>= 1;
   }
   if (!needed || needed > DX11_FRAMES)
      return 0;

   memset(&desc, 0, sizeof(desc));
   desc.Width            = width;
   desc.Height           = height;
   desc.MipLevels        = 1;
   desc.ArraySize        = 1;
   desc.Format           = format;
   desc.SampleDesc.Count = 1;
   desc.Usage            = D3D11_USAGE_DEFAULT;
   desc.BindFlags        = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

   memset(&rtv, 0, sizeof(rtv));
   rtv.Format        = format;
   rtv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;

   for (i = 0; i < needed; i++)
   {
      if (FAILED(ID3D11Device_CreateTexture2D(d3d11.device, &desc, NULL,
            &dx11_frames.images[i].texture)) || !dx11_frames.images[i].texture)
      {
         dx11_frame_images_free();
         return 0;
      }
      if (FAILED(ID3D11Device_CreateRenderTargetView(d3d11.device,
            (ID3D11Resource *)dx11_frames.images[i].texture, &rtv,
            &dx11_frames.images[i].rtv)) || !dx11_frames.images[i].rtv)
      {
         dx11_frame_images_free();
         return 0;
      }
      /* and as something a draw samples by number: the bright pass reads
       * the frame image when the scene was drawn into it */
      dx11_frames.images[i].sample = d3d11_image_wrap(dx11_frames.images[i].texture,
            width, height, engineFormat);
      if (!dx11_frames.images[i].sample)
      {
         dx11_frame_images_free();
         return 0;
      }
   }

   dx11_frames.count  = needed;
   dx11_frames.width  = width;
   dx11_frames.height = height;
   dx11_frames.format = format;
   return 1;
}

/*
================
dx11_context_side
d3d11_context_enter
d3d11_context_leave

The device context is the frontend's and is shared: libretro_d3d11.h says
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
#define DX11_SIDE_NONE   0
#define DX11_SIDE_MAIN   1
#define DX11_SIDE_RENDER 2

static retro_atomic_int_t dx11_context_holder;   /* DX11_SIDE_ */
static unsigned           dx11_context_depth;    /* the holder's */
static retro_atomic_int_t dx11_context_waits;

static int dx11_context_side(void)
{
   return vkt_on_render_thread() ? DX11_SIDE_RENDER : DX11_SIDE_MAIN;
}

void d3d11_context_enter(void)
{
   const int side = dx11_context_side();

   if (retro_atomic_load_acquire_int(&dx11_context_holder) == side)
   {
      dx11_context_depth++;
      return;
   }

   if (side == DX11_SIDE_MAIN && vkt_busy())
      retro_atomic_fetch_add_int(&dx11_context_waits, 1);

   /* Whether the frontend has used the context since the core let go:
    * when it has, nothing the core bound is still bound. */
   if (d3d11.iface->lock_context && d3d11.iface->lock_context(d3d11.iface->handle))
      dx11_frames.stateLost = 1;

   dx11_context_depth = 1;
   retro_atomic_store_release_int(&dx11_context_holder, side);
}

void d3d11_context_leave(void)
{
   if (retro_atomic_load_acquire_int(&dx11_context_holder) != dx11_context_side())
      return;
   if (--dx11_context_depth)
      return;
   retro_atomic_store_release_int(&dx11_context_holder, DX11_SIDE_NONE);
   if (d3d11.iface->unlock_context)
      d3d11.iface->unlock_context(d3d11.iface->handle);
}

unsigned d3d11_context_waits(void)
{
   return (unsigned)retro_atomic_load_acquire_int(&dx11_context_waits);
}

/*
================
d3d11_frame_state_lost

Whether everything has to be bound again.  Cleared by the caller once it
has done so.
================
*/
int d3d11_frame_state_lost(void)
{
   return dx11_frames.stateLost;
}

void d3d11_frame_state_bound(void)
{
   if (dx11_frames.stateLost && dx11_frames.open)
   {
      /* the frontend left its own viewport and scissor behind */
      dx11_viewport_issue();
      dx11_scissor_issue();
   }
   dx11_frames.stateLost = 0;
}

/*
================
d3d11_frame_depth_id
d3d11_frame_rtv
d3d11_frame_resource
d3d11_frame_extent
d3d11_frame_target_extent

What the target module needs of the frame's own image.  The flip the
viewport and scissor make is against the open target's height, not the
frame's, so the target module tells the frame module which that is.
================
*/
unsigned d3d11_frame_depth_id(void)
{
   return dx11_frames.depth;
}

ID3D11RenderTargetView *d3d11_frame_rtv(void)
{
   if (!dx11_frames.open || dx11_frames.index >= dx11_frames.count)
      return NULL;
   return dx11_frames.images[dx11_frames.index].rtv;
}

unsigned d3d11_frame_sample_id(void)
{
   if (dx11_frames.index >= dx11_frames.count)
      return 0;
   return dx11_frames.images[dx11_frames.index].sample;
}

ID3D11Resource *d3d11_frame_resource(void)
{
   if (dx11_frames.index >= dx11_frames.count)
      return NULL;
   return (ID3D11Resource *)dx11_frames.images[dx11_frames.index].texture;
}

void d3d11_frame_extent(unsigned *width, unsigned *height)
{
   if (width)
      *width = dx11_frames.width;
   if (height)
      *height = dx11_frames.height;
}

void d3d11_frame_target_extent(unsigned width, unsigned height)
{
   dx11_frames.targetHeight = height;
   (void)width;
}

/*
================
d3d11_frame_depth

The frame's depth target, which the capability queries ask about.
================
*/
d3d11_image_t *d3d11_frame_depth(void)
{
   return d3d11_image_get(dx11_frames.depth);
}

/*
================
d3d11_frame_format

The frame image's format.  The frontend reads it as it is, so a PQ frame is
10-bit; a change remakes the images, which is an event and not something a
frame does.
================
*/
int d3d11_frame_format(enum vkb_format format)
{
   DXGI_FORMAT dxgi = d3d11_dxgi_format(format);

   if (dxgi == DXGI_FORMAT_UNKNOWN)
      return 0;
   if (dxgi == dx11_frames.format)
   {
      dx11_frames.engineFormat = (unsigned char)format;
      return 1;
   }
   if (dx11_frames.open)
      return 0;
   if (!dx11_frame_images_make(dx11_frames.width, dx11_frames.height, dxgi, format))
      return 0;
   dx11_frames.engineFormat = (unsigned char)format;
   return 1;
}

/* the frame image's format as the engine names it, for an image that has
 * to match it: the in-place pass's copy */
enum vkb_format d3d11_frame_engine_format(void)
{
   return (enum vkb_format)dx11_frames.engineFormat;
}

/*
================
d3d11_begin_frame

Waits for the frontend to be done with the texture for this frame's sync
index - which must happen before the lock is taken, because the frontend's
own thread needs the lock to finish - then takes the context and binds the
frame's target.
================
*/
int d3d11_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat)
{
   if (!d3d11.ready || dx11_frames.open)
      return 0;

   if (d3d11.iface->get_sync_index)
      dx11_frames.index = d3d11.iface->get_sync_index(d3d11.iface->handle);
   /* not with the lock held: the frontend's own thread needs it to finish */
   if (d3d11.iface->wait_sync_index)
      d3d11.iface->wait_sync_index(d3d11.iface->handle);

   if (dx11_frames.index >= dx11_frames.count)
      return 0;

   /* The size given is the target's: the frame image's when the frame
    * draws into it, the scene image's when it draws there first - a
    * supersampled scene is larger than the frame it resolves into, and the
    * frame images stay the size the frontend shows. */
   if (target == VKB_TARGET_FRAME && (width != dx11_frames.width || height != dx11_frames.height))
   {
      if (!dx11_frame_images_make(width, height, dx11_frames.format,
            (enum vkb_format)dx11_frames.engineFormat))
         return 0;
      if (dx11_frames.index >= dx11_frames.count)
         return 0;
   }

   d3d11_context_enter();

   /* Nothing bound for the last frame is taken as bound for this one,
    * whether or not the frontend used the context in between.  The
    * geometry and the constant blocks are in this frame's buffers, which
    * are other buffers than the last frame's under the same numbers; when
    * two frames are drawn in one retro_run - a loading screen, or the
    * first frame with the render thread off - the frontend has not had
    * the context, and the draws would go on reading the last frame's. */
   dx11_frames.stateLost = 1;

   /* The stages this renderer has no shader for are the frontend's to have
    * left one in: RetroArch draws its text and its menu with a geometry
    * shader, and with that still bound none of the draws below came out. */
   ID3D11DeviceContext_GSSetShader(d3d11.context, NULL, NULL, 0);
   ID3D11DeviceContext_HSSetShader(d3d11.context, NULL, NULL, 0);
   ID3D11DeviceContext_DSSetShader(d3d11.context, NULL, NULL, 0);
   ID3D11DeviceContext_SetPredication(d3d11.context, NULL, FALSE);

   dx11_frames.open = 1;

   /* The target module opens the pass, which also puts the viewport and the
    * scissor on the whole of it: every rasterizer state has ScissorEnable
    * set, so a frame that did not issue one would be clipped by whatever
    * rectangle the frontend left behind. */
   dx11_frames.depthRange[0] = 0.0f;
   dx11_frames.depthRange[1] = 1.0f;
   if (!d3d11_target_begin_frame(target, width, height, sceneFormat))
   {
      dx11_frames.open = 0;
      d3d11_context_leave();
      return 0;
   }
   return 1;
}

/*
================
d3d11_end_frame

Hands the frame's texture to the frontend and gives the context back.  From
here until wait_sync_index returns for this index again the texture is the
frontend's.
================
*/
int d3d11_end_frame(void)
{
   if (!dx11_frames.open)
      return 0;

   /* a scene nothing has composited yet goes onto the frame image now */
   d3d11_target_end_frame();

   if (d3d11.iface->set_texture)
      d3d11.iface->set_texture(d3d11.iface->handle,
            dx11_frames.images[dx11_frames.index].texture);

   /* the lock may not be held across video_refresh */
   d3d11_context_leave();
   dx11_frames.open = 0;
   return 1;
}

/*
================
d3d11_viewport

In window pixels with the origin at the bottom left, as the engine has
them; D3D11 counts from the top, so the flip happens here.
================
*/
static void dx11_viewport_issue(void)
{
   D3D11_VIEWPORT vp;

   memset(&vp, 0, sizeof(vp));
   vp.TopLeftX = (FLOAT)dx11_frames.viewportRect[0];
   vp.TopLeftY = (FLOAT)((int)dx11_frames.targetHeight
         - (dx11_frames.viewportRect[1] + dx11_frames.viewportRect[3]));
   vp.Width    = (FLOAT)dx11_frames.viewportRect[2];
   vp.Height   = (FLOAT)dx11_frames.viewportRect[3];
   vp.MinDepth = dx11_frames.depthRange[0];
   vp.MaxDepth = dx11_frames.depthRange[1] > dx11_frames.depthRange[0]
         ? dx11_frames.depthRange[1] : 1.0f;
   ID3D11DeviceContext_RSSetViewports(d3d11.context, 1, &vp);
}

static void dx11_scissor_issue(void)
{
   D3D11_RECT rect;

   rect.left   = dx11_frames.scissorRect[0];
   rect.right  = dx11_frames.scissorRect[0] + dx11_frames.scissorRect[2];
   rect.top    = (int)dx11_frames.targetHeight
         - (dx11_frames.scissorRect[1] + dx11_frames.scissorRect[3]);
   rect.bottom = (int)dx11_frames.targetHeight - dx11_frames.scissorRect[1];
   ID3D11DeviceContext_RSSetScissorRects(d3d11.context, 1, &rect);
}

void d3d11_viewport(int x, int y, int w, int h)
{
   dx11_frames.viewportRect[0] = x;
   dx11_frames.viewportRect[1] = y;
   dx11_frames.viewportRect[2] = w;
   dx11_frames.viewportRect[3] = h;
   dx11_viewport_issue();
}

/*
================
d3d11_scissor
================
*/
void d3d11_scissor(int x, int y, int w, int h)
{
   dx11_frames.scissorRect[0] = x;
   dx11_frames.scissorRect[1] = y;
   dx11_frames.scissorRect[2] = w;
   dx11_frames.scissorRect[3] = h;
   dx11_scissor_issue();
}

/*
================
d3d11_depth_range

The weapon's halved depth range.
================
*/
void d3d11_depth_range(float near_, float far_)
{
   /* Kept and re-issued with the viewport rather than read back: AGENTS.md
    * allows no driver round trip on a frame path, and the weapon's range
    * changes every frame. */
   dx11_frames.depthRange[0] = near_;
   dx11_frames.depthRange[1] = far_;
   dx11_viewport_issue();
}

/*
================
d3d11_frame_scissor
d3d11_frame_depth_pin

For the clears.  The scissor as D3D11 has it, and whether it covers the
whole of the open target; and the viewport's depth range pinned to the far
plane and put back, which is how a drawn clear writes a depth of one
whatever the triangle's own depth.
================
*/
int d3d11_frame_scissor(D3D11_RECT *rect, unsigned targetWidth)
{
   rect->left   = dx11_frames.scissorRect[0];
   rect->right  = dx11_frames.scissorRect[0] + dx11_frames.scissorRect[2];
   rect->top    = (int)dx11_frames.targetHeight
         - (dx11_frames.scissorRect[1] + dx11_frames.scissorRect[3]);
   rect->bottom = (int)dx11_frames.targetHeight - dx11_frames.scissorRect[1];
   return rect->left <= 0 && rect->top <= 0
         && rect->right >= (int)targetWidth && rect->bottom >= (int)dx11_frames.targetHeight;
}

void d3d11_frame_depth_pin(int pinned)
{
   if (pinned)
   {
      D3D11_VIEWPORT vp;

      memset(&vp, 0, sizeof(vp));
      vp.Width    = 16384.0f;   /* the scissor bounds the clear, not the viewport */
      vp.Height   = 16384.0f;
      vp.MinDepth = 1.0f;
      vp.MaxDepth = 1.0f;
      ID3D11DeviceContext_RSSetViewports(d3d11.context, 1, &vp);
   }
   else
      dx11_viewport_issue();
}

/*
================
d3d11_frames_init

The frame images and the scene's depth.  The sync index mask is asked for
once: it says how many images the frontend can have in flight, and a core
that made fewer would hand back a texture the frontend is still reading.
================
*/
int d3d11_frames_init(void)
{
   memset(&dx11_frames, 0, sizeof(dx11_frames));

   dx11_frames.mask = d3d11.iface->get_sync_index_mask
         ? d3d11.iface->get_sync_index_mask(d3d11.iface->handle) : 0;

   if (!dx11_frames.mask)
      return 0;

   if (!dx11_frame_images_make(d3d11.frameWidth, d3d11.frameHeight,
         DXGI_FORMAT_R8G8B8A8_UNORM, VKB_FORMAT_RGBA8))
      return 0;

   dx11_frames.depth = d3d11_image_create_target(d3d11.frameWidth, d3d11.frameHeight,
         VKB_FORMAT_DEPTH);
   if (!dx11_frames.depth)
   {
      dx11_frame_images_free();
      return 0;
   }

   /* nothing of the core's is bound yet */
   dx11_frames.stateLost = 1;
   return 1;
}

/*
================
d3d11_frames_restarted

The frontend's video driver is another one on the same device: nothing the
core bound is bound any more, and the sync indices may be others - with
threaded video switched there are more, or fewer.
================
*/
int d3d11_frames_restarted(void)
{
   unsigned mask = d3d11.iface->get_sync_index_mask
         ? d3d11.iface->get_sync_index_mask(d3d11.iface->handle) : 0;

   dx11_frames.stateLost = 1;
   if (!mask)
      return 0;
   if (mask == dx11_frames.mask)
      return 1;
   dx11_frames.mask = mask;
   return dx11_frame_images_make(dx11_frames.width, dx11_frames.height,
         dx11_frames.format, (enum vkb_format)dx11_frames.engineFormat);
}

/*
================
d3d11_frames_shutdown

The frontend may still be reading the texture it was last given, so it is
told there is none before anything is freed.
================
*/
void d3d11_frames_shutdown(void)
{
   dx11_frame_release_to_frontend();

   if (dx11_frames.depth)
      d3d11_image_destroy(dx11_frames.depth);
   dx11_frame_images_free();
   memset(&dx11_frames, 0, sizeof(dx11_frames));
}
