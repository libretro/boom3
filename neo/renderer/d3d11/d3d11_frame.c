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

#include "d3d11_internal.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_d3d11.h"

typedef struct dx11_frame_image
{
   ID3D11Texture2D        *texture;
   ID3D11RenderTargetView *rtv;
} dx11_frame_image_t;

typedef struct dx11_frames
{
   dx11_frame_image_t images[DX11_FRAMES];
   unsigned            mask;          /* the sync indices the frontend hands out */
   unsigned            count;         /* images made, one per set bit */
   unsigned            index;         /* the index this frame belongs to */
   unsigned            depth;         /* the scene's depth target, an image id */
   unsigned char       locked;        /* the context is held */
   unsigned char       stateLost;     /* the frontend used the context: rebind everything */
   unsigned char       open;          /* between begin and end */
   unsigned            width;
   unsigned            height;
   DXGI_FORMAT         format;
} dx11_frames_t;

static dx11_frames_t dx11_frames;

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
dx11_frame_images_make

One texture per sync index the frontend can hand out.  They are sampled as
well as drawn into, because the display transform reads the frame image
where it has to take a copy of it.
================
*/
static int dx11_frame_images_make(unsigned width, unsigned height, DXGI_FORMAT format)
{
   D3D11_TEXTURE2D_DESC desc;
   D3D11_RENDER_TARGET_VIEW_DESC rtv;
   unsigned i;
   unsigned needed = 0;
   unsigned mask = dx11_frames.mask;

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
   }

   dx11_frames.count  = needed;
   dx11_frames.width  = width;
   dx11_frames.height = height;
   dx11_frames.format = format;
   return 1;
}

/*
================
dx11_frame_lock

Takes the context, and remembers whether the frontend has used it since the
core last let go: when it has, nothing the core bound is still bound.
================
*/
static void dx11_frame_lock(void)
{
   if (dx11_frames.locked)
      return;
   if (d3d11.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2
         && d3d11.iface->lock_context)
   {
      if (d3d11.iface->lock_context(d3d11.iface->handle))
         dx11_frames.stateLost = 1;
   }
   dx11_frames.locked = 1;
}

/*
================
dx11_frame_unlock
================
*/
static void dx11_frame_unlock(void)
{
   if (!dx11_frames.locked)
      return;
   if (d3d11.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2
         && d3d11.iface->unlock_context)
      d3d11.iface->unlock_context(d3d11.iface->handle);
   dx11_frames.locked = 0;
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
   dx11_frames.stateLost = 0;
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
int d3d11_frame_format(enum dx11_format format)
{
   DXGI_FORMAT dxgi = d3d11_dxgi_format(format);

   if (dxgi == DXGI_FORMAT_UNKNOWN)
      return 0;
   if (dxgi == dx11_frames.format)
      return 1;
   if (dx11_frames.open)
      return 0;
   return dx11_frame_images_make(dx11_frames.width, dx11_frames.height, dxgi);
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
int d3d11_begin_frame(unsigned width, unsigned height)
{
   D3D11_VIEWPORT vp;

   if (!d3d11.ready || dx11_frames.open)
      return 0;

   if (d3d11.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2)
   {
      if (d3d11.iface->get_sync_index)
         dx11_frames.index = d3d11.iface->get_sync_index(d3d11.iface->handle);
      /* not with the lock held */
      if (d3d11.iface->wait_sync_index)
         d3d11.iface->wait_sync_index(d3d11.iface->handle);
   }
   else
      dx11_frames.index = 0;

   if (dx11_frames.index >= dx11_frames.count)
      return 0;

   if (width != dx11_frames.width || height != dx11_frames.height)
   {
      if (!dx11_frame_images_make(width, height, dx11_frames.format))
         return 0;
      if (dx11_frames.index >= dx11_frames.count)
         return 0;
   }

   dx11_frame_lock();

   {
      d3d11_image_t *depth = d3d11_image_get(dx11_frames.depth);
      ID3D11RenderTargetView *rtv = dx11_frames.images[dx11_frames.index].rtv;

      ID3D11DeviceContext_OMSetRenderTargets(d3d11.context, 1, &rtv,
            depth ? depth->dsv : NULL);
   }

   memset(&vp, 0, sizeof(vp));
   vp.Width    = (FLOAT)width;
   vp.Height   = (FLOAT)height;
   vp.MinDepth = 0.0f;
   vp.MaxDepth = 1.0f;
   ID3D11DeviceContext_RSSetViewports(d3d11.context, 1, &vp);

   dx11_frames.open = 1;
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

   if (d3d11.iface->set_texture)
      d3d11.iface->set_texture(d3d11.iface->handle,
            dx11_frames.images[dx11_frames.index].texture);

   /* the lock may not be held across video_refresh */
   dx11_frame_unlock();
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
void d3d11_viewport(int x, int y, int w, int h)
{
   D3D11_VIEWPORT vp;

   memset(&vp, 0, sizeof(vp));
   vp.TopLeftX = (FLOAT)x;
   vp.TopLeftY = (FLOAT)((int)dx11_frames.height - (y + h));
   vp.Width    = (FLOAT)w;
   vp.Height   = (FLOAT)h;
   vp.MinDepth = 0.0f;
   vp.MaxDepth = 1.0f;
   ID3D11DeviceContext_RSSetViewports(d3d11.context, 1, &vp);
}

/*
================
d3d11_scissor
================
*/
void d3d11_scissor(int x, int y, int w, int h)
{
   D3D11_RECT rect;

   rect.left   = x;
   rect.right  = x + w;
   rect.top    = (int)dx11_frames.height - (y + h);
   rect.bottom = (int)dx11_frames.height - y;
   ID3D11DeviceContext_RSSetScissorRects(d3d11.context, 1, &rect);
}

/*
================
d3d11_depth_range

The weapon's halved depth range.
================
*/
void d3d11_depth_range(float near_, float far_)
{
   D3D11_VIEWPORT vp;
   UINT num = 1;

   ID3D11DeviceContext_RSGetViewports(d3d11.context, &num, &vp);
   if (!num)
      return;
   vp.MinDepth = near_;
   vp.MaxDepth = far_;
   ID3D11DeviceContext_RSSetViewports(d3d11.context, 1, &vp);
}

/*
================
d3d11_clear

Scissored, as the engine's clears are: D3D11's ClearRenderTargetView
ignores the scissor, so a scissored clear is drawn instead by the draw
module; this one is the whole-target case.
================
*/
void d3d11_clear(int color, int depth, int stencil, const float rgba[4], unsigned stencilValue)
{
   UINT flags = 0;

   if (color && dx11_frames.open)
   {
      static const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
      ID3D11DeviceContext_ClearRenderTargetView(d3d11.context,
            dx11_frames.images[dx11_frames.index].rtv, rgba ? rgba : black);
   }

   if (depth)
      flags |= D3D11_CLEAR_DEPTH;
   if (stencil)
      flags |= D3D11_CLEAR_STENCIL;

   if (flags)
   {
      d3d11_image_t *dt = d3d11_image_get(dx11_frames.depth);
      if (dt && dt->dsv)
         ID3D11DeviceContext_ClearDepthStencilView(d3d11.context, dt->dsv, flags,
               1.0f, (UINT8)stencilValue);
   }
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

   if (     d3d11.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2
         && d3d11.iface->get_sync_index_mask)
      dx11_frames.mask = d3d11.iface->get_sync_index_mask(d3d11.iface->handle);
   else
      dx11_frames.mask = 1;    /* version 1: one texture, handed over each frame */

   if (!dx11_frames.mask)
      return 0;

   if (!dx11_frame_images_make(d3d11.frameWidth, d3d11.frameHeight,
         DXGI_FORMAT_R8G8B8A8_UNORM))
      return 0;

   dx11_frames.depth = d3d11_image_create_target(d3d11.frameWidth, d3d11.frameHeight,
         DX11_FORMAT_DEPTH);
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
d3d11_frames_shutdown

The frontend may still be reading the texture it was last given, so it is
told there is none before anything is freed.
================
*/
void d3d11_frames_shutdown(void)
{
   if (d3d11.iface)
   {
      if (dx11_frames.locked)
         dx11_frame_unlock();
      if (d3d11.iface->set_texture)
         d3d11.iface->set_texture(d3d11.iface->handle, NULL);
      if (     d3d11.iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2
            && d3d11.iface->wait_sync_index)
         d3d11.iface->wait_sync_index(d3d11.iface->handle);
   }

   if (dx11_frames.depth)
      d3d11_image_destroy(dx11_frames.depth);
   dx11_frame_images_free();
   memset(&dx11_frames, 0, sizeof(dx11_frames));
}
