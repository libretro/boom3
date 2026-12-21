/*
 * d3d11_device: the device the frontend already holds, and what it can do.
 *
 * The core creates no device of its own.  libretro_d3d11.h hands it the
 * frontend's ID3D11Device and its immediate context, and from version 2 a
 * lock around that context and the sync indices that say which frame image
 * the frontend is done with.  Everything here is the device's properties
 * and the lifetime of the backend's own modules.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d11_internal.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_d3d11.h"

d3d11_state_t d3d11;

/*
================
d3d11_format_table

How each of the engine's formats is stored and read.  Where the two differ
the image is read through a swizzle the engine's shaders expect of it: A8
is one byte read as alpha with a white colour, I16 one channel read on all
of them, LA16 two read as luminance and alpha.  D3D11 has no swizzle on a
view, so those are stored in a format whose channels already sit where the
cross-compiled HLSL reads them.
================
*/
typedef struct d3d11_format_info
{
   DXGI_FORMAT   stored;
   DXGI_FORMAT   view;
   unsigned char blockBytes;   /* bytes per block for a block format, per texel otherwise */
   unsigned char block;        /* 4x4 block compressed */
} d3d11_format_info_t;

static const d3d11_format_info_t d3d11_format_table[DX11_FORMAT_COUNT] =
{
   /* RGBA8    */ { DXGI_FORMAT_R8G8B8A8_UNORM,     DXGI_FORMAT_R8G8B8A8_UNORM,      4,  0 },
   /* BGRA8    */ { DXGI_FORMAT_B8G8R8A8_UNORM,     DXGI_FORMAT_B8G8R8A8_UNORM,      4,  0 },
   /* A8       */ { DXGI_FORMAT_A8_UNORM,           DXGI_FORMAT_A8_UNORM,            1,  0 },
   /* I16      */ { DXGI_FORMAT_R16_UNORM,          DXGI_FORMAT_R16_UNORM,           2,  0 },
   /* LA16     */ { DXGI_FORMAT_R16G16_UNORM,       DXGI_FORMAT_R16G16_UNORM,        4,  0 },
   /* BC1      */ { DXGI_FORMAT_BC1_UNORM,          DXGI_FORMAT_BC1_UNORM,           8,  1 },
   /* BC2      */ { DXGI_FORMAT_BC2_UNORM,          DXGI_FORMAT_BC2_UNORM,          16,  1 },
   /* BC3      */ { DXGI_FORMAT_BC3_UNORM,          DXGI_FORMAT_BC3_UNORM,          16,  1 },
   /* BC7      */ { DXGI_FORMAT_BC7_UNORM,          DXGI_FORMAT_BC7_UNORM,          16,  1 },
   /* RGBA16F  */ { DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT,  8,  0 },
   /* RGB10A2  */ { DXGI_FORMAT_R10G10B10A2_UNORM,  DXGI_FORMAT_R10G10B10A2_UNORM,   4,  0 },
   /* RGBA32F  */ { DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT, 16,  0 },
   /* RGBA16   */ { DXGI_FORMAT_R16G16B16A16_UNORM, DXGI_FORMAT_R16G16B16A16_UNORM,  8,  0 },
   /* DEPTH    */ { DXGI_FORMAT_R24G8_TYPELESS,     DXGI_FORMAT_R24_UNORM_X8_TYPELESS, 4, 0 },
   /* RG32F    */ { DXGI_FORMAT_R32G32_FLOAT,       DXGI_FORMAT_R32G32_FLOAT,        8,  0 }
};

DXGI_FORMAT d3d11_dxgi_format(enum dx11_format format)
{
   if ((unsigned)format >= DX11_FORMAT_COUNT)
      return DXGI_FORMAT_UNKNOWN;
   return d3d11_format_table[format].stored;
}

DXGI_FORMAT d3d11_dxgi_view_format(enum dx11_format format)
{
   if ((unsigned)format >= DX11_FORMAT_COUNT)
      return DXGI_FORMAT_UNKNOWN;
   return d3d11_format_table[format].view;
}

unsigned d3d11_format_block_bytes(enum dx11_format format)
{
   if ((unsigned)format >= DX11_FORMAT_COUNT)
      return 0;
   return d3d11_format_table[format].blockBytes;
}

int d3d11_format_is_block(enum dx11_format format)
{
   if ((unsigned)format >= DX11_FORMAT_COUNT)
      return 0;
   return d3d11_format_table[format].block;
}

/*
================
d3d11_format_sampled

Whether the device samples a format at all.  A feature level 11 device is
required to support every format the renderer uses except BC7, so this is
asked of BC7 alone and of anything a later format addition brings.
================
*/
static int d3d11_format_sampled(DXGI_FORMAT format)
{
   UINT support = 0;

   if (FAILED(ID3D11Device_CheckFormatSupport(d3d11.device, format, &support)))
      return 0;
   return (support & D3D11_FORMAT_SUPPORT_TEXTURE2D) != 0
       && (support & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE) != 0;
}

/*
================
d3d11_query_device_name

The adapter's description, for the engine's renderer string.  It comes
from the device's own DXGI adapter rather than from an enumeration, so it
names the adapter the frontend actually chose.
================
*/
static void d3d11_query_device_name(void)
{
   IDXGIDevice *dxgiDevice = NULL;
   IDXGIAdapter *adapter   = NULL;
   DXGI_ADAPTER_DESC desc;

   strcpy(d3d11.deviceName, "Direct3D 11");

   if (FAILED(ID3D11Device_QueryInterface(d3d11.device, &IID_IDXGIDevice, (void **)&dxgiDevice))
         || !dxgiDevice)
      return;

   if (SUCCEEDED(IDXGIDevice_GetAdapter(dxgiDevice, &adapter)) && adapter)
   {
      memset(&desc, 0, sizeof(desc));
      if (SUCCEEDED(IDXGIAdapter_GetDesc(adapter, &desc)))
      {
         /* DXGI_ADAPTER_DESC.Description is UTF-16; the engine wants a
          * plain string and the name is ASCII in practice, so take the low
          * byte of each unit and stop at the first that is not. */
         unsigned i;
         for (i = 0; i + 1 < sizeof(d3d11.deviceName) && desc.Description[i]; i++)
         {
            if (desc.Description[i] > 0x7f)
               break;
            d3d11.deviceName[i] = (char)desc.Description[i];
         }
         d3d11.deviceName[i] = '\0';
      }
      IDXGIAdapter_Release(adapter);
   }
   IDXGIDevice_Release(dxgiDevice);
}

/*
================
d3d11_query_caps
================
*/
static void d3d11_query_caps(void)
{
   D3D11_FEATURE_DATA_D3D11_OPTIONS2 options2;

   d3d11.featureLevel = ID3D11Device_GetFeatureLevel(d3d11.device);

   /* Feature level 11 guarantees 16384, which is past anything the game
    * ships; the engine clamps its own image sizes to this. */
   d3d11.maxTextureSize = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;

   /* BC1-BC5 are required of a feature level 11 device; BC7 is too, but
    * ask rather than assume, because a WARP or a layered device need not
    * answer the way a hardware one does. */
   d3d11.hasBC  = (unsigned char)(d3d11_format_sampled(DXGI_FORMAT_BC1_UNORM)
                               && d3d11_format_sampled(DXGI_FORMAT_BC3_UNORM));
   d3d11.hasBC7 = (unsigned char)d3d11_format_sampled(DXGI_FORMAT_BC7_UNORM);

   /* Anisotropic filtering is required of feature level 11. */
   d3d11.hasAnisotropy = 1;

   /* Rasterizer ordered views: what lets the display transform read and
    * write the frame image in one pass, the way the Vulkan backend's input
    * attachment does.  Without them that pass takes a copy. */
   memset(&options2, 0, sizeof(options2));
   if (SUCCEEDED(ID3D11Device_CheckFeatureSupport(d3d11.device,
         D3D11_FEATURE_D3D11_OPTIONS2, &options2, sizeof(options2))))
      d3d11.hasROV = (unsigned char)(options2.ROVsSupported != 0);
   else
      d3d11.hasROV = 0;
}

/*
================
d3d11_init
================
*/
int d3d11_init(const struct retro_hw_render_interface_d3d11 *iface,
      unsigned width, unsigned height)
{
   memset(&d3d11, 0, sizeof(d3d11));

   if (     !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D11
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_D3D11_VERSION
         || !iface->device
         || !iface->context)
      return 0;

   d3d11.iface   = iface;
   d3d11.device  = iface->device;
   d3d11.context = iface->context;

   /* Feature level 11 is the floor: below it there is no structured
    * buffer for the interaction parameters and no BC7, and the renderer
    * would be a different one. */
   if (ID3D11Device_GetFeatureLevel(d3d11.device) < D3D_FEATURE_LEVEL_11_0)
      return 0;

   d3d11_query_device_name();
   d3d11_query_caps();

   d3d11.frameWidth  = width;
   d3d11.frameHeight = height;

   if (     !d3d11_images_init()
         || !d3d11_buffers_init()
         || !d3d11_states_init()
         || !d3d11_frames_init()
         || !d3d11_draws_init())
   {
      d3d11_shutdown();
      return 0;
   }

   d3d11.ready = 1;
   return 1;
}

/*
================
d3d11_shutdown

The device and its context belong to the frontend, so neither is released
here; everything the backend made is.  Safe to call on a half-built
backend, which is how d3d11_init gives up.
================
*/
void d3d11_shutdown(void)
{
   d3d11.ready = 0;
   d3d11_draws_shutdown();
   d3d11_frames_shutdown();
   d3d11_states_shutdown();
   d3d11_buffers_shutdown();
   d3d11_images_shutdown();
   memset(&d3d11, 0, sizeof(d3d11));
}

int d3d11_ready(void)
{
   return d3d11.ready;
}

unsigned d3d11_max_texture_size(void)
{
   return d3d11.maxTextureSize;
}

int d3d11_has_bc(void)
{
   return d3d11.hasBC;
}

int d3d11_has_bc7(void)
{
   return d3d11.hasBC7;
}

int d3d11_has_anisotropy(void)
{
   return d3d11.hasAnisotropy;
}

const char *d3d11_device_name(void)
{
   return d3d11.deviceName;
}

int d3d11_has_inplace(void)
{
   return d3d11.hasROV;
}

unsigned d3d11_depth_bounds_dropped(void)
{
   return d3d11.depthBoundsDropped;
}

unsigned d3d11_gpu_shadows_dropped(void)
{
   return d3d11.gpuShadowsDropped;
}

/*
================
d3d11_shadows_available
d3d11_depth_read_ready

What this backend can do, asked rather than assumed.  The engine side takes
the other path where the answer is no, which is why the dropped counters
above are assertions and not a fallback: they are meant to read 0.
================
*/
int d3d11_shadows_available(void)
{
   /* shadow volumes built on the GPU: not built by this backend, so the
    * engine builds them on the CPU, as it does where Vulkan cannot either */
   return 0;
}

int d3d11_depth_read_ready(void)
{
   /* The open target's depth is sampled through its read-only view, which
    * d3d11_image_create_target makes beside the writable one.  Where the
    * device would not make it there is nothing to sample. */
   d3d11_image_t *depth = d3d11_frame_depth();

   return (depth && depth->dsvRead) ? 1 : 0;
}
