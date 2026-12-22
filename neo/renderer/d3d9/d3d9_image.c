/*
 * d3d9_image: textures, and the targets a frame draws into.
 *
 * An image is named to the engine by a small integer, as it is on the
 * other native backends, so the engine side keeps one id whichever is up.
 * Id 0 is no image.
 *
 * A texture is a dynamic one in the default pool.  Direct3D 9 locks no
 * other kind there, and the default pool is the only one a Direct3D9Ex
 * device - which is what a frontend makes where it can - has for
 * textures; so a level is locked and written where it lies, with no copy
 * of the texels kept in system memory and no staging surface.
 *
 * Direct3D 9 has no sampler objects.  How an image is to be read - filter,
 * wrap, anisotropy - is kept with it and set as sampler states on the
 * stage it is bound to (d3d9_draw.c), again when the stage was last set
 * to read another way.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d9_internal.h"

#define DX9_MAX_IMAGE_SLOTS 4096

static d3d9_image_t dx9_images[DX9_MAX_IMAGE_SLOTS];

d3d9_image_t *d3d9_image_get(unsigned id)
{
   if (!id || id >= DX9_MAX_IMAGE_SLOTS || !dx9_images[id].used)
      return NULL;
   return &dx9_images[id];
}

/*
================
dx9_image_slot

The lowest free slot.  Slot 0 is never handed out, so an id of 0 is always
"no image" and a zeroed structure names nothing.
================
*/
static unsigned dx9_image_slot(void)
{
   unsigned i;

   for (i = 1; i < DX9_MAX_IMAGE_SLOTS; i++)
   {
      if (!dx9_images[i].used)
         return i;
   }
   return 0;
}

static int dx9_image_levels(unsigned width, unsigned height, int levels)
{
   int n;

   if (levels > 0)
      return levels;
   n = 1;
   while (width > 1 || height > 1)
   {
      if (width > 1)
         width >>= 1;
      if (height > 1)
         height >>= 1;
      n++;
   }
   return n;
}

/*
================
dx9_write_rows

A level's rows into the locked level, in the shape the texture stores:
as they are, widened as the Vulkan backend's view swizzle shows them to a
shader - A8 as (1, 1, 1, a), I16 as (i, i, i, i), LA16 as (l, l, l, a) -
or with red and blue changing places where RGBA8 is stored as A8R8G8B8.
================
*/
static void dx9_write_rows(unsigned char *dst, int dstPitch, const unsigned char *src,
      unsigned srcPitch, unsigned width, unsigned rows, int expand, int swapRB)
{
   unsigned x, y;

   for (y = 0; y < rows; y++, dst += dstPitch, src += srcPitch)
   {
      unsigned char *d       = dst;
      const unsigned char *s = src;

      switch (expand)
      {
         case DX9_EXPAND_A8:
            for (x = 0; x < width; x++, d += 4)
            {
               d[0] = d[1] = d[2] = 255;
               d[3] = s[x];
            }
            break;
         case DX9_EXPAND_I16:
            for (x = 0; x < width; x++, d += 8, s += 2)
            {
               d[0] = d[2] = d[4] = d[6] = s[0];
               d[1] = d[3] = d[5] = d[7] = s[1];
            }
            break;
         case DX9_EXPAND_LA16:
            for (x = 0; x < width; x++, d += 8, s += 4)
            {
               d[0] = d[2] = d[4] = s[0];
               d[1] = d[3] = d[5] = s[1];
               d[6] = s[2];
               d[7] = s[3];
            }
            break;
         default:
            if (swapRB)
            {
               for (x = 0; x < width; x++, d += 4, s += 4)
               {
                  d[0] = s[2];
                  d[1] = s[1];
                  d[2] = s[0];
                  d[3] = s[3];
               }
            }
            else
               memcpy(d, s, srcPitch);
            break;
      }
   }
}

/*
================
dx9_image_release
================
*/
static void dx9_image_release(d3d9_image_t *im)
{
   if (im->surface)
      IDirect3DSurface9_Release(im->surface);
   if (im->texture)
      IDirect3DBaseTexture9_Release(im->texture);
   memset(im, 0, sizeof(*im));
}

/*
================
d3d9_image_create
================
*/
unsigned d3d9_image_create(unsigned width, unsigned height, int levels, int cube,
      enum vkb_format format, enum vkb_filter filter, enum vkb_wrap wrap, int anisotropy)
{
   const D3DFORMAT stored = d3d9_texture_format(format);
   d3d9_image_t *im;
   unsigned id;
   HRESULT hr;

   if (     !d3d9.device || !width || !height || (unsigned)format >= VKB_FORMAT_COUNT
         || format == VKB_FORMAT_DEPTH || stored == D3DFMT_UNKNOWN)
      return 0;

   id = dx9_image_slot();
   if (!id)
      return 0;
   im = &dx9_images[id];
   memset(im, 0, sizeof(*im));
   levels = dx9_image_levels(width, height, levels);

   d3d9_context_enter();
   if (cube)
   {
      IDirect3DCubeTexture9 *texture = NULL;

      hr = IDirect3DDevice9_CreateCubeTexture(d3d9.device, width, (UINT)levels,
            D3DUSAGE_DYNAMIC, stored, D3DPOOL_DEFAULT, &texture, NULL);
      im->texture = (IDirect3DBaseTexture9 *)texture;
   }
   else
   {
      IDirect3DTexture9 *texture = NULL;

      hr = IDirect3DDevice9_CreateTexture(d3d9.device, width, height, (UINT)levels,
            D3DUSAGE_DYNAMIC, stored, D3DPOOL_DEFAULT, &texture, NULL);
      im->texture = (IDirect3DBaseTexture9 *)texture;
   }
   d3d9_context_leave();
   if (FAILED(hr) || !im->texture)
   {
      memset(im, 0, sizeof(*im));
      return 0;
   }

   im->width      = width;
   im->height     = height;
   im->levels     = levels;
   im->stored     = stored;
   im->cube       = (unsigned char)(cube != 0);
   im->format     = (unsigned char)format;
   im->swapRB     = (unsigned char)(format == VKB_FORMAT_RGBA8 && stored == D3DFMT_A8R8G8B8);
   im->filter     = (unsigned char)filter;
   im->wrap       = (unsigned char)wrap;
   im->anisotropy = (unsigned char)(anisotropy > 1 ? (anisotropy > 16 ? 16 : anisotropy) : 1);
   im->used       = 1;
   return id;
}

/*
================
d3d9_image_upload

One level of one face, written into the level where it lies.
================
*/
int d3d9_image_upload(unsigned image, int level, int face, const void *data, size_t bytes)
{
   d3d9_image_t *im = d3d9_image_get(image);
   D3DLOCKED_RECT lr;
   enum vkb_format format;
   unsigned width, height, rows, srcPitch;
   int expand;
   int i;
   HRESULT hr;

   if (!im || im->target || !data || !bytes || level < 0 || level >= im->levels)
      return 0;
   if (face < 0 || face >= (im->cube ? 6 : 1))
      return 0;

   format = (enum vkb_format)im->format;
   expand = d3d9_format_expand(format);
   width  = im->width;
   height = im->height;
   for (i = 0; i < level; i++)
   {
      if (width > 1)
         width >>= 1;
      if (height > 1)
         height >>= 1;
   }

   if (d3d9_format_is_block(format))
   {
      rows     = (height + 3) / 4;
      srcPitch = ((width + 3) / 4) * d3d9_format_block_bytes(format);
   }
   else
   {
      rows     = height;
      srcPitch = width * d3d9_format_src_bytes(format);
   }
   if ((size_t)srcPitch * rows > bytes)
      return 0;

   memset(&lr, 0, sizeof(lr));
   d3d9_context_enter();
   /* Direct3D 9's cube faces are in the order the engine hands them over */
   if (im->cube)
      hr = IDirect3DCubeTexture9_LockRect((IDirect3DCubeTexture9 *)im->texture,
            (D3DCUBEMAP_FACES)face, (UINT)level, &lr, NULL, 0);
   else
      hr = IDirect3DTexture9_LockRect((IDirect3DTexture9 *)im->texture, (UINT)level, &lr, NULL, 0);
   if (FAILED(hr) || !lr.pBits)
   {
      d3d9_context_leave();
      return 0;
   }

   dx9_write_rows((unsigned char *)lr.pBits, lr.Pitch, (const unsigned char *)data, srcPitch,
         width, rows, expand, im->swapRB);

   if (im->cube)
      IDirect3DCubeTexture9_UnlockRect((IDirect3DCubeTexture9 *)im->texture,
            (D3DCUBEMAP_FACES)face, (UINT)level);
   else
      IDirect3DTexture9_UnlockRect((IDirect3DTexture9 *)im->texture, (UINT)level);
   d3d9_context_leave();
   return 1;
}

/*
================
d3d9_image_create_target

A texture the frame draws into or copies into: _currentRender, the post
chain's targets, the scene image, and the depth-stencil a pass tests
against.  The depth is a texture where the device has a depth format a
shader can sample - which is what lets the soft particles read the depth
they are tested against - and a plain depth-stencil surface otherwise.
================
*/
unsigned d3d9_image_create_target(unsigned width, unsigned height, enum vkb_format format)
{
   const D3DFORMAT stored = d3d9_target_format(format);
   const int depth        = (format == VKB_FORMAT_DEPTH);
   IDirect3DTexture9 *texture = NULL;
   d3d9_image_t *im;
   unsigned id;
   HRESULT hr;

   if (     !d3d9.device || !width || !height || (unsigned)format >= VKB_FORMAT_COUNT
         || stored == D3DFMT_UNKNOWN)
      return 0;

   id = dx9_image_slot();
   if (!id)
      return 0;
   im = &dx9_images[id];
   memset(im, 0, sizeof(*im));

   d3d9_context_enter();
   if (depth && !d3d9.hasDepthTexture)
   {
      hr = IDirect3DDevice9_CreateDepthStencilSurface(d3d9.device, width, height, stored,
            D3DMULTISAMPLE_NONE, 0, FALSE, &im->surface, NULL);
   }
   else
   {
      hr = IDirect3DDevice9_CreateTexture(d3d9.device, width, height, 1,
            depth ? D3DUSAGE_DEPTHSTENCIL : D3DUSAGE_RENDERTARGET, stored, D3DPOOL_DEFAULT,
            &texture, NULL);
      if (SUCCEEDED(hr) && texture)
      {
         im->texture = (IDirect3DBaseTexture9 *)texture;
         hr = IDirect3DTexture9_GetSurfaceLevel(texture, 0, &im->surface);
      }
   }
   if (FAILED(hr) || !im->surface)
   {
      dx9_image_release(im);
      d3d9_context_leave();
      return 0;
   }
   d3d9_context_leave();

   im->width      = width;
   im->height     = height;
   im->levels     = 1;
   im->stored     = stored;
   im->format     = (unsigned char)format;
   im->target     = 1;
   im->depth      = (unsigned char)depth;
   /* A target is sampled by the post passes, which read it whole and
    * clamped; a depth is read a texel at a time. */
   im->filter     = (unsigned char)(depth ? VKB_FILTER_NEAREST : VKB_FILTER_LINEAR_NOMIP);
   im->wrap       = VKB_WRAP_CLAMP;
   im->anisotropy = 1;
   im->used       = 1;
   return id;
}

/*
================
d3d9_image_wrap

A texture another module owns, entered in the table so that it can be
drawn into, copied and sampled by number: the frame images, which belong to
the frame module because the frontend is handed them.  The entry holds its
own references.
================
*/
unsigned d3d9_image_wrap(IDirect3DTexture9 *texture, IDirect3DSurface9 *surface,
      unsigned width, unsigned height, enum vkb_format format, D3DFORMAT stored)
{
   d3d9_image_t *im;
   unsigned id;

   if (!texture || !surface || (unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   id = dx9_image_slot();
   if (!id)
      return 0;
   im = &dx9_images[id];
   memset(im, 0, sizeof(*im));

   IDirect3DTexture9_AddRef(texture);
   IDirect3DSurface9_AddRef(surface);
   im->texture    = (IDirect3DBaseTexture9 *)texture;
   im->surface    = surface;
   im->width      = width;
   im->height     = height;
   im->levels     = 1;
   im->stored     = stored;
   im->format     = (unsigned char)format;
   im->target     = 1;
   im->filter     = VKB_FILTER_LINEAR_NOMIP;
   im->wrap       = VKB_WRAP_CLAMP;
   im->anisotropy = 1;
   im->used       = 1;
   return id;
}

/*
================
d3d9_image_destroy
================
*/
void d3d9_image_destroy(unsigned image)
{
   d3d9_image_t *im = d3d9_image_get(image);

   if (!im)
      return;
   d3d9_context_enter();
   /* a stage it is still set on would keep it alive, and be read as it */
   d3d9_draw_image_gone(image);
   dx9_image_release(im);
   d3d9_context_leave();
}

/*
================
d3d9_image_filter

The engine changes an image's filter when r_textureFilter or the anisotropy
changes.  Only how it is read changes, which the stage it is bound to
compares with how it was last set to read.
================
*/
void d3d9_image_filter(unsigned image, enum vkb_filter filter, enum vkb_wrap wrap,
      int anisotropy)
{
   d3d9_image_t *im = d3d9_image_get(image);
   const unsigned char level = (unsigned char)(anisotropy > 1 ? (anisotropy > 16 ? 16 : anisotropy) : 1);

   if (!im)
      return;
   im->filter     = (unsigned char)filter;
   im->wrap       = (unsigned char)wrap;
   im->anisotropy = level;
}

/*
================
d3d9_images_init
================
*/
int d3d9_images_init(void)
{
   D3DCAPS9 caps;

   memset(dx9_images, 0, sizeof(dx9_images));
   /* every texture is a dynamic one: see the head of the file */
   memset(&caps, 0, sizeof(caps));
   if (     FAILED(IDirect3DDevice9_GetDeviceCaps(d3d9.device, &caps))
         || !(caps.Caps2 & D3DCAPS2_DYNAMICTEXTURES))
      return 0;
   return 1;
}

/*
================
d3d9_images_shutdown
================
*/
void d3d9_images_shutdown(void)
{
   unsigned i;

   for (i = 1; i < DX9_MAX_IMAGE_SLOTS; i++)
   {
      if (dx9_images[i].used)
         dx9_image_release(&dx9_images[i]);
   }
   memset(dx9_images, 0, sizeof(dx9_images));
}
