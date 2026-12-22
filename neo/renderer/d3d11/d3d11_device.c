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

How each of the engine's formats is stored, and what has to happen to the
data on the way in.

Three of them are read on Vulkan through a view swizzle: A8 is one byte read
as alpha with a white colour, I16 one channel read on all four, LA16 two
read as luminance and alpha.  D3D11 has no swizzle on a view, and the HLSL
cannot compensate because it is cross-compiled from the same GLSL as the
SPIR-V - a plain texture() that relies on the view.  So those three are
widened as they are uploaded into a format whose channels already sit where
the shader reads them, which costs memory on a small number of small images
and is the only way to get the same pixels.
================
*/
/* How a format's texels are rearranged on upload, to stand in for the view
 * swizzle Vulkan reads them through. */
const GUID dx11_iid_dxgi_device =
   { 0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c } };
const GUID dx11_iid_context1 =
   { 0xbb2c6faa, 0xb5fb, 0x4082, { 0x8e, 0x6b, 0x38, 0x8b, 0x8c, 0xfa, 0x90, 0xe1 } };

/* enum dx11_expand is d3d11_internal.h's: the upload path reads it too */

typedef struct d3d11_format_info
{
   DXGI_FORMAT   stored;       /* what the texture is created as */
   DXGI_FORMAT   view;         /* what it is read as; differs only for depth */
   unsigned char srcBytes;     /* bytes a texel takes in the engine's data */
   unsigned char blockBytes;   /* bytes per block, or per texel, as stored */
   unsigned char block;        /* 4x4 block compressed */
   unsigned char expand;       /* enum dx11_expand */
} d3d11_format_info_t;

static const d3d11_format_info_t d3d11_format_table[VKB_FORMAT_COUNT] =
{
   /*                 stored                          view                               src st bl expand */
   /* RGBA8    */ { DXGI_FORMAT_R8G8B8A8_UNORM,     DXGI_FORMAT_R8G8B8A8_UNORM,       4,  4, 0, DX11_EXPAND_NONE },
   /* BGRA8    */ { DXGI_FORMAT_B8G8R8A8_UNORM,     DXGI_FORMAT_B8G8R8A8_UNORM,       4,  4, 0, DX11_EXPAND_NONE },
   /* A8       */ { DXGI_FORMAT_R8G8B8A8_UNORM,     DXGI_FORMAT_R8G8B8A8_UNORM,       1,  4, 0, DX11_EXPAND_A8 },
   /* I16      */ { DXGI_FORMAT_R16G16B16A16_UNORM, DXGI_FORMAT_R16G16B16A16_UNORM,   2,  8, 0, DX11_EXPAND_I16 },
   /* LA16     */ { DXGI_FORMAT_R16G16B16A16_UNORM, DXGI_FORMAT_R16G16B16A16_UNORM,   4,  8, 0, DX11_EXPAND_LA16 },
   /* BC1      */ { DXGI_FORMAT_BC1_UNORM,          DXGI_FORMAT_BC1_UNORM,            8,  8, 1, DX11_EXPAND_NONE },
   /* BC2      */ { DXGI_FORMAT_BC2_UNORM,          DXGI_FORMAT_BC2_UNORM,           16, 16, 1, DX11_EXPAND_NONE },
   /* BC3      */ { DXGI_FORMAT_BC3_UNORM,          DXGI_FORMAT_BC3_UNORM,           16, 16, 1, DX11_EXPAND_NONE },
   /* BC7      */ { DXGI_FORMAT_BC7_UNORM,          DXGI_FORMAT_BC7_UNORM,           16, 16, 1, DX11_EXPAND_NONE },
   /* RGBA16F  */ { DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT,   8,  8, 0, DX11_EXPAND_NONE },
   /* RGB10A2  */ { DXGI_FORMAT_R10G10B10A2_UNORM,  DXGI_FORMAT_R10G10B10A2_UNORM,    4,  4, 0, DX11_EXPAND_NONE },
   /* RGBA32F  */ { DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT,  16, 16, 0, DX11_EXPAND_NONE },
   /* RGBA16   */ { DXGI_FORMAT_R16G16B16A16_UNORM, DXGI_FORMAT_R16G16B16A16_UNORM,   8,  8, 0, DX11_EXPAND_NONE },
   /* DEPTH    */ { DXGI_FORMAT_R24G8_TYPELESS,     DXGI_FORMAT_R24_UNORM_X8_TYPELESS, 4, 4, 0, DX11_EXPAND_NONE },
   /* RG32F    */ { DXGI_FORMAT_R32G32_FLOAT,       DXGI_FORMAT_R32G32_FLOAT,         8,  8, 0, DX11_EXPAND_NONE }
};

DXGI_FORMAT d3d11_dxgi_format(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return DXGI_FORMAT_UNKNOWN;
   return d3d11_format_table[format].stored;
}

DXGI_FORMAT d3d11_dxgi_view_format(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return DXGI_FORMAT_UNKNOWN;
   return d3d11_format_table[format].view;
}

unsigned d3d11_format_block_bytes(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   return d3d11_format_table[format].blockBytes;
}

int d3d11_format_is_block(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   return d3d11_format_table[format].block;
}

unsigned d3d11_format_src_bytes(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   return d3d11_format_table[format].srcBytes;
}

int d3d11_format_expand(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   return d3d11_format_table[format].expand;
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

   if (FAILED(ID3D11Device_QueryInterface(d3d11.device, &dx11_iid_dxgi_device, (void **)&dxgiDevice))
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
int d3d11_start(const struct retro_hw_render_interface_d3d11 *iface,
      unsigned width, unsigned height)
{
   memset(&d3d11, 0, sizeof(d3d11));

   if (     !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D11
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2
         || !iface->device
         || !iface->context)
      return 0;

   d3d11.iface   = iface;
   d3d11.device  = iface->device;
   d3d11.context = iface->context;

   /* Version 2 is the floor, which the test above enforces: this renderer
    * uses the shared context's lock and the sync indices throughout, and
    * version 1 hands a frame over by leaving a view in pixel shader slot 0,
    * which nothing here does - a version 1 frontend would show nothing even
    * if the members it reads existed.
    *
    * Feature level 11 is the other floor: below it there is no structured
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
         || !d3d11_targets_init()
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
int d3d11_restarted(const struct retro_hw_render_interface_d3d11 *iface)
{
   if (     !d3d11.ready
         || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D11
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2)
      return 0;

   d3d11.iface = iface;
   /* what the backend made keeps its device alive, so no other device can
    * be at that address */
   if (     iface->device  != d3d11.device
         || iface->context != d3d11.context
         || FAILED(ID3D11Device_GetDeviceRemovedReason(d3d11.device)))
      return 0;
   return d3d11_frames_restarted();
}

void d3d11_shutdown(void)
{
   d3d11.ready = 0;
   d3d11_draws_shutdown();
   d3d11_frames_shutdown();
   d3d11_targets_shutdown();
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

/*
================
d3d11_negotiation
d3d11_init
d3d11_owner_violations
d3d11_upload_spills

The four functions of the shared description that exist for the Vulkan
backend alone.  They are here because the dispatcher's table has a slot for
every function, and a slot that is empty is a crash where one that answers
"nothing" is not.
================
*/
const struct retro_hw_render_context_negotiation_interface_vulkan *d3d11_negotiation(void)
{
   /* Direct3D is handed a device; there is nothing to negotiate */
   return NULL;
}

int d3d11_init(const struct retro_hw_render_interface_vulkan *iface,
      unsigned width, unsigned height)
{
   /* this is the Vulkan interface; the backend comes up through d3d11_start */
   (void)iface;
   (void)width;
   (void)height;
   return 0;
}

unsigned d3d11_owner_violations(void)
{
   return 0;
}

unsigned d3d11_upload_spills(void)
{
   /* this backend stages nothing, so nothing spills; what it has in that
    * place is the core's thread waiting on the context while the render
    * thread records, which the gate wants at zero for the same reason */
   return d3d11_context_waits();
}
