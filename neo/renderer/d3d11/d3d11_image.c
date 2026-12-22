/*
 * d3d11_image: textures, the targets a frame draws into, and the samplers
 * they are read through.
 *
 * An image is named to the engine by a small integer, as it is on the
 * Vulkan backend, so the engine side keeps one id whichever backend is up.
 * Id 0 is no image.
 *
 * Uploads go through UpdateSubresource, which needs no staging buffer of the
 * backend's own because D3D11 owns the copy.  Three of the engine's formats
 * are read on Vulkan through a view swizzle that D3D11 has no equivalent
 * for, so they are widened a row at a time on the way in; see the format
 * table in d3d11_device.c.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d11_internal.h"

#define DX11_MAX_IMAGE_SLOTS 4096

/* A sampler is decided by filter, wrap and anisotropy, of which the engine
 * uses a handful of combinations; they are made once and shared, so an
 * image holds a pointer it does not own. */
#define DX11_MAX_SAMPLERS 64

typedef struct d3d11_sampler_entry
{
   ID3D11SamplerState *state;
   unsigned char       filter;
   unsigned char       wrap;
   unsigned char       anisotropy;
   unsigned char       mips;
   unsigned char       used;
} d3d11_sampler_entry_t;

static d3d11_image_t         d3d11_images[DX11_MAX_IMAGE_SLOTS];
static d3d11_sampler_entry_t d3d11_samplers[DX11_MAX_SAMPLERS];

d3d11_image_t *d3d11_image_get(unsigned id)
{
   if (!id || id >= DX11_MAX_IMAGE_SLOTS || !d3d11_images[id].used)
      return NULL;
   return &d3d11_images[id];
}

/*
================
d3d11_image_resource

An image's resource, for the copies the target module makes.
================
*/
ID3D11Resource *d3d11_image_resource(unsigned image)
{
   d3d11_image_t *im = d3d11_image_get(image);

   return im ? im->resource : NULL;
}

/*
================
d3d11_image_slot

The lowest free slot.  Slot 0 is never handed out, so an id of 0 is always
"no image" and a zeroed structure names nothing.
================
*/
static unsigned d3d11_image_slot(void)
{
   unsigned i;

   for (i = 1; i < DX11_MAX_IMAGE_SLOTS; i++)
   {
      if (!d3d11_images[i].used)
         return i;
   }
   return 0;
}

/*
================
d3d11_image_levels

How many mip levels an image of this size has, when the caller did not say.
================
*/
static int d3d11_image_levels(unsigned width, unsigned height, int levels)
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
dx11_expand_row

One row of a format D3D11 stores wider than the engine hands it over, as
the Vulkan backend's view swizzle shows the same texels to a shader:
A8 as (1, 1, 1, a), I16 as (i, i, i, i), LA16 as (l, l, l, a).
================
*/
static void dx11_expand_row(unsigned char *dst, const unsigned char *src, unsigned width, int expand)
{
   unsigned x;

   switch (expand)
   {
      case DX11_EXPAND_A8:
         for (x = 0; x < width; x++, dst += 4)
         {
            dst[0] = dst[1] = dst[2] = 255;
            dst[3] = src[x];
         }
         break;
      case DX11_EXPAND_I16:
         for (x = 0; x < width; x++, dst += 8, src += 2)
         {
            dst[0] = dst[2] = dst[4] = dst[6] = src[0];
            dst[1] = dst[3] = dst[5] = dst[7] = src[1];
         }
         break;
      case DX11_EXPAND_LA16:
         for (x = 0; x < width; x++, dst += 8, src += 4)
         {
            dst[0] = dst[2] = dst[4] = src[0];
            dst[1] = dst[3] = dst[5] = src[1];
            dst[6] = src[2];
            dst[7] = src[3];
         }
         break;
      default:
         break;
   }
}

/*
================
dx11_level_pitch

The bytes a level's row takes, which is what UpdateSubresource and the
initial data want.  A block format's "row" is a row of 4x4 blocks, so the
height is in blocks too.
================
*/
static unsigned dx11_level_pitch(enum vkb_format format, unsigned width)
{
   unsigned bytes = d3d11_format_block_bytes(format);

   if (d3d11_format_is_block(format))
   {
      unsigned blocks = (width + 3) / 4;
      if (blocks < 1)
         blocks = 1;
      return blocks * bytes;
   }
   return width * bytes;
}

static unsigned dx11_level_rows(enum vkb_format format, unsigned height)
{
   if (d3d11_format_is_block(format))
   {
      unsigned blocks = (height + 3) / 4;
      if (blocks < 1)
         blocks = 1;
      return blocks;
   }
   return height;
}

/*
================
d3d11_sampler

The sampler for a filter, wrap and anisotropy, made once and shared.
Returns NULL only when the cache is full or the device refuses, which the
caller treats as an image it could not make.
================
*/
static ID3D11SamplerState *d3d11_sampler(enum vkb_filter filter, enum vkb_wrap wrap,
      int anisotropy, int mips)
{
   D3D11_SAMPLER_DESC desc;
   ID3D11SamplerState *state = NULL;
   unsigned i;
   unsigned free_slot = DX11_MAX_SAMPLERS;

   if (anisotropy < 1 || !d3d11.hasAnisotropy)
      anisotropy = 1;
   if (anisotropy > 16)
      anisotropy = 16;
   /* anisotropy only means anything with a mip chain to choose between */
   if (!mips)
      anisotropy = 1;

   for (i = 0; i < DX11_MAX_SAMPLERS; i++)
   {
      if (!d3d11_samplers[i].used)
      {
         if (free_slot == DX11_MAX_SAMPLERS)
            free_slot = i;
         continue;
      }
      if (     d3d11_samplers[i].filter     == (unsigned char)filter
            && d3d11_samplers[i].wrap       == (unsigned char)wrap
            && d3d11_samplers[i].anisotropy == (unsigned char)anisotropy
            && d3d11_samplers[i].mips       == (unsigned char)(mips != 0))
         return d3d11_samplers[i].state;
   }

   if (free_slot == DX11_MAX_SAMPLERS)
      return NULL;

   memset(&desc, 0, sizeof(desc));

   if (anisotropy > 1)
      desc.Filter = D3D11_FILTER_ANISOTROPIC;
   else
   {
      switch (filter)
      {
         case VKB_FILTER_NEAREST:
            desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            break;
         case VKB_FILTER_LINEAR_NOMIP:
            desc.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            break;
         case VKB_FILTER_LINEAR_MIP_NEAREST:
            desc.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            break;
         case VKB_FILTER_LINEAR:
         default:
            desc.Filter = mips ? D3D11_FILTER_MIN_MAG_MIP_LINEAR
                               : D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            break;
      }
   }

   switch (wrap)
   {
      case VKB_WRAP_CLAMP:
         desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
         break;
      case VKB_WRAP_CLAMP_TO_ZERO:
      case VKB_WRAP_CLAMP_TO_ZERO_ALPHA:
         desc.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
         break;
      case VKB_WRAP_REPEAT:
      default:
         desc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
         break;
   }
   desc.AddressV = desc.AddressU;
   desc.AddressW = desc.AddressU;

   /* CLAMP_TO_ZERO is a black border with opaque alpha; the alpha variant
    * is black all through, which is what the engine's light projection and
    * falloff images are read with. */
   desc.BorderColor[0] = 0.0f;
   desc.BorderColor[1] = 0.0f;
   desc.BorderColor[2] = 0.0f;
   desc.BorderColor[3] = (wrap == VKB_WRAP_CLAMP_TO_ZERO) ? 1.0f : 0.0f;

   desc.MaxAnisotropy = (UINT)anisotropy;
   desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
   desc.MinLOD = 0.0f;
   /* LINEAR_NOMIP reads mip 0 alone; everything else reads the chain */
   desc.MaxLOD = (filter == VKB_FILTER_LINEAR_NOMIP) ? 0.0f : D3D11_FLOAT32_MAX;

   if (FAILED(ID3D11Device_CreateSamplerState(d3d11.device, &desc, &state)) || !state)
      return NULL;

   d3d11_samplers[free_slot].state      = state;
   d3d11_samplers[free_slot].filter     = (unsigned char)filter;
   d3d11_samplers[free_slot].wrap       = (unsigned char)wrap;
   d3d11_samplers[free_slot].anisotropy = (unsigned char)anisotropy;
   d3d11_samplers[free_slot].mips       = (unsigned char)(mips != 0);
   d3d11_samplers[free_slot].used       = 1;
   return state;
}

/*
================
d3d11_image_release
================
*/
static void d3d11_image_release(d3d11_image_t *im)
{
   if (im->srv)
   {
      ID3D11ShaderResourceView_Release(im->srv);
      im->srv = NULL;
   }
   if (im->rtv)
   {
      ID3D11RenderTargetView_Release(im->rtv);
      im->rtv = NULL;
   }
   if (im->dsvRead)
   {
      ID3D11DepthStencilView_Release(im->dsvRead);
      im->dsvRead = NULL;
   }
   if (im->dsv)
   {
      ID3D11DepthStencilView_Release(im->dsv);
      im->dsv = NULL;
   }
   if (im->resource)
   {
      ID3D11Resource_Release(im->resource);
      im->resource = NULL;
   }
   memset(im, 0, sizeof(*im));
}

/*
================
d3d11_image_make_srv
================
*/
static int d3d11_image_make_srv(d3d11_image_t *im)
{
   D3D11_SHADER_RESOURCE_VIEW_DESC desc;

   memset(&desc, 0, sizeof(desc));
   desc.Format = d3d11_dxgi_view_format((enum vkb_format)im->format);

   if (im->cube)
   {
      desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
      desc.TextureCube.MipLevels = (UINT)im->levels;
   }
   else
   {
      desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
      desc.Texture2D.MipLevels = (UINT)im->levels;
   }

   return SUCCEEDED(ID3D11Device_CreateShaderResourceView(d3d11.device, im->resource,
         &desc, &im->srv)) && im->srv != NULL;
}

/*
================
d3d11_image_create
================
*/
unsigned d3d11_image_create(unsigned width, unsigned height, int levels, int cube,
      enum vkb_format format, enum vkb_filter filter, enum vkb_wrap wrap, int anisotropy)
{
   D3D11_TEXTURE2D_DESC desc;
   ID3D11Texture2D *texture = NULL;
   d3d11_image_t *im;
   unsigned id;

   if (!d3d11.device || !width || !height || (unsigned)format >= VKB_FORMAT_COUNT)
      return 0;

   id = d3d11_image_slot();
   if (!id)
      return 0;

   im = &d3d11_images[id];
   memset(im, 0, sizeof(*im));

   memset(&desc, 0, sizeof(desc));
   desc.Width            = width;
   desc.Height           = height;
   desc.MipLevels        = (UINT)d3d11_image_levels(width, height, levels);
   desc.ArraySize        = cube ? 6 : 1;
   desc.Format           = d3d11_dxgi_format(format);
   desc.SampleDesc.Count = 1;
   /* Default usage with UpdateSubresource: the engine uploads a level at a
    * time as it loads or scales an image, and a dynamic texture would have
    * to be mapped per level with no benefit here. */
   desc.Usage            = D3D11_USAGE_DEFAULT;
   desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
   desc.MiscFlags        = cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;

   if (FAILED(ID3D11Device_CreateTexture2D(d3d11.device, &desc, NULL, &texture)) || !texture)
      return 0;

   im->resource = (ID3D11Resource *)texture;
   im->width    = width;
   im->height   = height;
   im->levels   = (int)desc.MipLevels;
   im->cube     = (unsigned char)(cube != 0);
   im->format   = (unsigned char)format;
   im->used     = 1;

   if (!d3d11_image_make_srv(im))
   {
      d3d11_image_release(im);
      return 0;
   }

   im->sampler = d3d11_sampler(filter, wrap, anisotropy, im->levels > 1);
   if (!im->sampler)
   {
      d3d11_image_release(im);
      return 0;
   }
   return id;
}

/*
================
d3d11_image_upload
================
*/
int d3d11_image_upload(unsigned image, int level, int face, const void *data, size_t bytes)
{
   d3d11_image_t *im = d3d11_image_get(image);
   enum vkb_format format;
   unsigned subresource;
   unsigned width, height;
   unsigned srcPitch, dstPitch, rows;
   int expand;
   int i;

   if (!im || !data || !bytes || level < 0 || level >= im->levels)
      return 0;
   if (face < 0 || face >= (im->cube ? 6 : 1))
      return 0;

   format = (enum vkb_format)im->format;
   expand = d3d11_format_expand(format);

   width  = im->width;
   height = im->height;
   for (i = 0; i < level; i++)
   {
      if (width > 1)
         width >>= 1;
      if (height > 1)
         height >>= 1;
   }

   rows     = dx11_level_rows(format, height);
   dstPitch = dx11_level_pitch(format, width);
   srcPitch = expand ? width * d3d11_format_src_bytes(format) : dstPitch;

   if ((size_t)srcPitch * rows > bytes)
      return 0;

   /* D3D11 subresources of a cube run face-major: face * levels + level */
   subresource = (unsigned)(face * im->levels + level);

   d3d11_context_enter();
   if (!expand)
   {
      ID3D11DeviceContext_UpdateSubresource(d3d11.context, im->resource, subresource,
            NULL, data, dstPitch, dstPitch * rows);
   }
   else
   {
      /* A row at a time through a stack buffer: the engine's largest image
       * row is well inside it, and nothing is allocated. */
      unsigned char row[16384];
      const unsigned char *src = (const unsigned char *)data;
      unsigned y;

      if (dstPitch > sizeof(row))
      {
         d3d11_context_leave();
         return 0;
      }
      for (y = 0; y < rows; y++)
      {
         D3D11_BOX box;

         dx11_expand_row(row, src + (size_t)y * srcPitch, width, expand);

         memset(&box, 0, sizeof(box));
         box.left   = 0;
         box.right  = width;
         box.top    = y;
         box.bottom = y + 1;
         box.front  = 0;
         box.back   = 1;
         ID3D11DeviceContext_UpdateSubresource(d3d11.context, im->resource, subresource,
               &box, row, dstPitch, dstPitch);
      }
   }
   d3d11_context_leave();
   return 1;
}

/*
================
d3d11_image_create_target

A texture the frame draws into or copies into: _currentRender and
_currentDepth, the post chain's targets, and the scene image.  A depth
format gets a depth-stencil view and a second read-only one, which is what
lets a pass sample the depth it is testing against - the soft particles
read it that way, and it is how the Vulkan backend's read-only depth
layout is reproduced.
================
*/
unsigned d3d11_image_create_target(unsigned width, unsigned height, enum vkb_format format)
{
   D3D11_TEXTURE2D_DESC desc;
   ID3D11Texture2D *texture = NULL;
   d3d11_image_t *im;
   unsigned id;
   int depth;

   if (!d3d11.device || !width || !height || (unsigned)format >= VKB_FORMAT_COUNT)
      return 0;

   depth = (format == VKB_FORMAT_DEPTH);

   id = d3d11_image_slot();
   if (!id)
      return 0;

   im = &d3d11_images[id];
   memset(im, 0, sizeof(*im));

   memset(&desc, 0, sizeof(desc));
   desc.Width            = width;
   desc.Height           = height;
   desc.MipLevels        = 1;
   desc.ArraySize        = 1;
   desc.Format           = d3d11_dxgi_format(format);
   desc.SampleDesc.Count = 1;
   desc.Usage            = D3D11_USAGE_DEFAULT;
   desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE
                         | (depth ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET);

   if (FAILED(ID3D11Device_CreateTexture2D(d3d11.device, &desc, NULL, &texture)) || !texture)
      return 0;

   im->resource = (ID3D11Resource *)texture;
   im->width    = width;
   im->height   = height;
   im->levels   = 1;
   im->format   = (unsigned char)format;
   im->target   = 1;
   im->used     = 1;

   if (!d3d11_image_make_srv(im))
   {
      d3d11_image_release(im);
      return 0;
   }

   if (depth)
   {
      D3D11_DEPTH_STENCIL_VIEW_DESC dsv;

      memset(&dsv, 0, sizeof(dsv));
      dsv.Format        = DXGI_FORMAT_D24_UNORM_S8_UINT;
      dsv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;

      if (FAILED(ID3D11Device_CreateDepthStencilView(d3d11.device, im->resource, &dsv, &im->dsv))
            || !im->dsv)
      {
         d3d11_image_release(im);
         return 0;
      }

      dsv.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
      if (FAILED(ID3D11Device_CreateDepthStencilView(d3d11.device, im->resource, &dsv, &im->dsvRead)))
         im->dsvRead = NULL;   /* sampling the bound depth is then unavailable */
   }
   else
   {
      D3D11_RENDER_TARGET_VIEW_DESC rtv;

      memset(&rtv, 0, sizeof(rtv));
      rtv.Format        = d3d11_dxgi_format(format);
      rtv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;

      if (FAILED(ID3D11Device_CreateRenderTargetView(d3d11.device, im->resource, &rtv, &im->rtv))
            || !im->rtv)
      {
         d3d11_image_release(im);
         return 0;
      }
   }

   /* A target is sampled by the post passes, which read it whole and
    * clamped; there is no mip chain to choose between. */
   im->sampler = d3d11_sampler(VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0, 0);
   if (!im->sampler)
   {
      d3d11_image_release(im);
      return 0;
   }
   return id;
}

/*
================
d3d11_image_wrap

A texture another module owns, entered in the table so a draw can sample it
by number: the frame image, which the bloom's bright pass reads when the
scene was drawn straight into it.  The entry holds its own reference and
its own view, and no render target view: drawing into the texture stays
its owner's business.
================
*/
unsigned d3d11_image_wrap(ID3D11Texture2D *texture, unsigned width, unsigned height,
      enum vkb_format format)
{
   d3d11_image_t *im;
   unsigned id;

   if (!texture || (unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   id = d3d11_image_slot();
   if (!id)
      return 0;

   im = &d3d11_images[id];
   memset(im, 0, sizeof(*im));
   ID3D11Texture2D_AddRef(texture);
   im->resource = (ID3D11Resource *)texture;
   im->width    = width;
   im->height   = height;
   im->levels   = 1;
   im->format   = (unsigned char)format;
   im->target   = 1;
   im->used     = 1;
   im->sampler  = d3d11_sampler(VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0, 0);
   if (!d3d11_image_make_srv(im) || !im->sampler)
   {
      d3d11_image_release(im);
      return 0;
   }
   return id;
}

/*
================
d3d11_image_destroy
================
*/
void d3d11_image_destroy(unsigned image)
{
   d3d11_image_t *im = d3d11_image_get(image);

   if (!im)
      return;
   d3d11_image_release(im);
}

/*
================
d3d11_image_filter

The engine changes an image's filter when r_textureFilter or the
anisotropy changes.  Only the sampler changes, and samplers are shared, so
this is a lookup.
================
*/
void d3d11_image_filter(unsigned image, enum vkb_filter filter, enum vkb_wrap wrap,
      int anisotropy)
{
   d3d11_image_t *im = d3d11_image_get(image);
   ID3D11SamplerState *sampler;

   if (!im)
      return;
   sampler = d3d11_sampler(filter, wrap, anisotropy, im->levels > 1);
   if (sampler)
      im->sampler = sampler;
}

/*
================
d3d11_images_init
================
*/
int d3d11_images_init(void)
{
   memset(d3d11_images, 0, sizeof(d3d11_images));
   memset(d3d11_samplers, 0, sizeof(d3d11_samplers));
   return 1;
}

/*
================
d3d11_images_shutdown
================
*/
void d3d11_images_shutdown(void)
{
   unsigned i;

   for (i = 1; i < DX11_MAX_IMAGE_SLOTS; i++)
   {
      if (d3d11_images[i].used)
         d3d11_image_release(&d3d11_images[i]);
   }
   for (i = 0; i < DX11_MAX_SAMPLERS; i++)
   {
      if (d3d11_samplers[i].used && d3d11_samplers[i].state)
         ID3D11SamplerState_Release(d3d11_samplers[i].state);
   }
   memset(d3d11_images, 0, sizeof(d3d11_images));
   memset(d3d11_samplers, 0, sizeof(d3d11_samplers));
}
