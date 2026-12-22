/*
 * d3d9_device: the device the frontend hands over, and what it can do.
 *
 * The device is the frontend's own (libretro_d3d9.h): the backend makes
 * none, and uses that one only while it holds the frontend's lock.  What
 * is asked of it here is asked once, when the backend comes up: shader
 * model 3, the formats the renderer draws into and samples, and the few
 * things later Direct3D versions made unconditional.
 *
 * Formats.  The engine names a format by what a shader reads from it
 * (vk_backend.h).  Direct3D 9 names its formats by the bytes, most
 * significant channel first, and has no view swizzle, so:
 *
 *   - RGBA8 is D3DFMT_A8B8G8R8 where the device samples it, and
 *     D3DFMT_A8R8G8B8 with red and blue changing places on upload where it
 *     does not.  A target is never uploaded to, so it is A8R8G8B8 always:
 *     the names of a target's channels are the same either way.
 *   - A8, I16 and LA16 are widened to four channels on upload, as the
 *     D3D11 backend widens them.
 *   - the depth-stencil is INTZ where the device has it - a depth texture
 *     a shader can sample, which is what the soft particles read - and
 *     D24S8 otherwise, with nothing reading the depth.
 *   - BC1, BC2 and BC3 are DXT1, DXT3 and DXT5.  There is no BC7.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d9_internal.h"
#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_d3d9.h"

d3d9_state_t d3d9;

typedef struct dx9_format_info
{
   D3DFORMAT     texture;      /* what a texture is created as */
   D3DFORMAT     target;       /* what a target is created as */
   unsigned char srcBytes;     /* bytes a texel takes in the engine's data */
   unsigned char blockBytes;   /* bytes per block, or per texel, as stored */
   unsigned char block;        /* 4x4 block compressed */
   unsigned char expand;       /* enum dx9_expand */
} dx9_format_info_t;

/* RGBA8's texture format and the depth-stencil's are settled by
 * dx9_query_caps; the rest are as written. */
static dx9_format_info_t dx9_format_table[VKB_FORMAT_COUNT] =
{
   /*                 texture                  target                  src st bl expand */
   /* RGBA8    */ { D3DFMT_A8B8G8R8,        D3DFMT_A8R8G8B8,        4,  4, 0, DX9_EXPAND_NONE },
   /* BGRA8    */ { D3DFMT_A8R8G8B8,        D3DFMT_A8R8G8B8,        4,  4, 0, DX9_EXPAND_NONE },
   /* A8       */ { D3DFMT_A8R8G8B8,        D3DFMT_A8R8G8B8,        1,  4, 0, DX9_EXPAND_A8 },
   /* I16      */ { D3DFMT_A16B16G16R16,    D3DFMT_A16B16G16R16,    2,  8, 0, DX9_EXPAND_I16 },
   /* LA16     */ { D3DFMT_A16B16G16R16,    D3DFMT_A16B16G16R16,    4,  8, 0, DX9_EXPAND_LA16 },
   /* BC1      */ { D3DFMT_DXT1,            D3DFMT_UNKNOWN,         8,  8, 1, DX9_EXPAND_NONE },
   /* BC2      */ { D3DFMT_DXT3,            D3DFMT_UNKNOWN,        16, 16, 1, DX9_EXPAND_NONE },
   /* BC3      */ { D3DFMT_DXT5,            D3DFMT_UNKNOWN,        16, 16, 1, DX9_EXPAND_NONE },
   /* BC7      */ { D3DFMT_UNKNOWN,         D3DFMT_UNKNOWN,        16, 16, 1, DX9_EXPAND_NONE },
   /* RGBA16F  */ { D3DFMT_A16B16G16R16F,   D3DFMT_A16B16G16R16F,   8,  8, 0, DX9_EXPAND_NONE },
   /* RGB10A2  */ { D3DFMT_A2B10G10R10,     D3DFMT_A2R10G10B10,     4,  4, 0, DX9_EXPAND_NONE },
   /* RGBA32F  */ { D3DFMT_A32B32G32R32F,   D3DFMT_A32B32G32R32F,  16, 16, 0, DX9_EXPAND_NONE },
   /* RGBA16   */ { D3DFMT_A16B16G16R16,    D3DFMT_A16B16G16R16,    8,  8, 0, DX9_EXPAND_NONE },
   /* DEPTH    */ { D3DFMT_UNKNOWN,         D3DFMT_D24S8,           4,  4, 0, DX9_EXPAND_NONE },
   /* RG32F    */ { D3DFMT_G32R32F,         D3DFMT_G32R32F,         8,  8, 0, DX9_EXPAND_NONE }
};

D3DFORMAT d3d9_texture_format(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return D3DFMT_UNKNOWN;
   return dx9_format_table[format].texture;
}

D3DFORMAT d3d9_target_format(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return D3DFMT_UNKNOWN;
   return dx9_format_table[format].target;
}

unsigned d3d9_format_block_bytes(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   return dx9_format_table[format].blockBytes;
}

int d3d9_format_is_block(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   return dx9_format_table[format].block;
}

unsigned d3d9_format_src_bytes(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   return dx9_format_table[format].srcBytes;
}

int d3d9_format_expand(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   return dx9_format_table[format].expand;
}

/*
================
dx9_query_caps

What the device is asked, once.  A format is asked of the Direct3D object
the device came from, for the adapter and the display format the device was
made on.  Returns 0 where the renderer cannot run at all.
================
*/
static int dx9_format_ok(IDirect3D9 *d3d, const D3DDEVICE_CREATION_PARAMETERS *cp,
      D3DFORMAT adapterFormat, DWORD usage, D3DRESOURCETYPE type, D3DFORMAT format)
{
   return SUCCEEDED(IDirect3D9_CheckDeviceFormat(d3d, cp->AdapterOrdinal, cp->DeviceType,
         adapterFormat, usage, type, format));
}

static int dx9_query_caps(void)
{
   D3DCAPS9 caps;
   D3DDEVICE_CREATION_PARAMETERS cp;
   D3DDISPLAYMODE mode;
   D3DADAPTER_IDENTIFIER9 ident;
   IDirect3D9 *d3d = NULL;
   int ok;

   strcpy(d3d9.deviceName, "Direct3D 9");

   memset(&caps, 0, sizeof(caps));
   if (FAILED(IDirect3DDevice9_GetDeviceCaps(d3d9.device, &caps)))
      return 0;
   /* the shaders are shader model 3 and nothing else */
   if (     caps.VertexShaderVersion < D3DVS_VERSION(3, 0)
         || caps.PixelShaderVersion < D3DPS_VERSION(3, 0))
      return 0;
   /* idDrawVert's colour is four bytes read as four fractions */
   if (!(caps.DeclTypes & D3DDTCAPS_UBYTE4N))
      return 0;

   d3d9.maxTextureSize = caps.MaxTextureWidth < caps.MaxTextureHeight
         ? caps.MaxTextureWidth : caps.MaxTextureHeight;
   d3d9.maxAnisotropy  = caps.MaxAnisotropy;
   d3d9.hasAnisotropy  = (unsigned char)((caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC)
         && caps.MaxAnisotropy > 1);
   d3d9.hasSeparateAlpha   = (unsigned char)((caps.PrimitiveMiscCaps & D3DPMISCCAPS_SEPARATEALPHABLEND) != 0);
   d3d9.hasTwoSidedStencil = (unsigned char)((caps.StencilCaps & D3DSTENCILCAPS_TWOSIDED) != 0);
   /* The shadow volumes count both faces in one draw, and the half
    * resolution particles keep the scene's share in alpha: the engine side
    * has no other way to draw either. */
   if (!d3d9.hasTwoSidedStencil || !d3d9.hasSeparateAlpha)
      return 0;

   memset(&cp, 0, sizeof(cp));
   memset(&mode, 0, sizeof(mode));
   if (     FAILED(IDirect3DDevice9_GetCreationParameters(d3d9.device, &cp))
         || FAILED(IDirect3DDevice9_GetDirect3D(d3d9.device, &d3d))
         || !d3d)
      return 0;
   if (FAILED(IDirect3D9_GetAdapterDisplayMode(d3d, cp.AdapterOrdinal, &mode)))
   {
      IDirect3D9_Release(d3d);
      return 0;
   }

   memset(&ident, 0, sizeof(ident));
   if (SUCCEEDED(IDirect3D9_GetAdapterIdentifier(d3d, cp.AdapterOrdinal, 0, &ident))
         && ident.Description[0])
   {
      strncpy(d3d9.deviceName, ident.Description, sizeof(d3d9.deviceName) - 1);
      d3d9.deviceName[sizeof(d3d9.deviceName) - 1] = '\0';
   }

   d3d9.hasBC = (unsigned char)(
            dx9_format_ok(d3d, &cp, mode.Format, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT1)
         && dx9_format_ok(d3d, &cp, mode.Format, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT3)
         && dx9_format_ok(d3d, &cp, mode.Format, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT5));

   d3d9.hasRGBA8 = (unsigned char)dx9_format_ok(d3d, &cp, mode.Format, 0,
         D3DRTYPE_TEXTURE, D3DFMT_A8B8G8R8);
   dx9_format_table[VKB_FORMAT_RGBA8].texture = d3d9.hasRGBA8 ? D3DFMT_A8B8G8R8 : D3DFMT_A8R8G8B8;

   d3d9.hasDepthTexture = (unsigned char)dx9_format_ok(d3d, &cp, mode.Format,
         D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, DX9_FORMAT_INTZ);
   dx9_format_table[VKB_FORMAT_DEPTH].texture = d3d9.hasDepthTexture ? DX9_FORMAT_INTZ : D3DFMT_UNKNOWN;
   dx9_format_table[VKB_FORMAT_DEPTH].target  = d3d9.hasDepthTexture ? DX9_FORMAT_INTZ : D3DFMT_D24S8;

   /* What the renderer cannot do without: the frame image, the scene the
    * display transform reads, the wide textures the tone curves and the
    * 16-bit maps are stored in, and a depth-stencil with eight bits of
    * stencil. */
   ok =     dx9_format_ok(d3d, &cp, mode.Format, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, D3DFMT_A8R8G8B8)
         && dx9_format_ok(d3d, &cp, mode.Format, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, D3DFMT_A16B16G16R16F)
         && dx9_format_ok(d3d, &cp, mode.Format, D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING,
               D3DRTYPE_TEXTURE, D3DFMT_A16B16G16R16F)
         && dx9_format_ok(d3d, &cp, mode.Format, D3DUSAGE_QUERY_FILTER, D3DRTYPE_TEXTURE, D3DFMT_A16B16G16R16F)
         && dx9_format_ok(d3d, &cp, mode.Format, 0, D3DRTYPE_TEXTURE, D3DFMT_A16B16G16R16)
         && dx9_format_ok(d3d, &cp, mode.Format, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, D3DFMT_G32R32F)
         && (d3d9.hasDepthTexture
            || dx9_format_ok(d3d, &cp, mode.Format, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D24S8));

   IDirect3D9_Release(d3d);
   return ok;
}

/*
================
d3d9_start
================
*/
int d3d9_start(const struct retro_hw_render_interface_d3d9 *iface,
      unsigned width, unsigned height)
{
   int ok;

   memset(&d3d9, 0, sizeof(d3d9));

   if (     !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D9
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_D3D9_VERSION
         || !iface->device
         || !iface->lock_context || !iface->unlock_context || !iface->set_texture
         || !iface->get_sync_index || !iface->get_sync_index_mask || !iface->wait_sync_index)
      return 0;

   d3d9.iface  = iface;
   d3d9.device = iface->device;

   d3d9_context_enter();
   if (!dx9_query_caps())
   {
      d3d9_context_leave();
      memset(&d3d9, 0, sizeof(d3d9));
      return 0;
   }

   d3d9.frameWidth  = width;
   d3d9.frameHeight = height;

   ok = d3d9_images_init() && d3d9_buffers_init() && d3d9_states_init() && d3d9_targets_init()
         && d3d9_draws_init();
   d3d9_context_leave();
   /* the frame images last and without the device held: making them tells
    * the frontend it has none of the core's, which waits on the frontend */
   if (!ok || !d3d9_frames_init())
   {
      d3d9_shutdown();
      return 0;
   }

   d3d9.ready = 1;
   return 1;
}

/*
================
d3d9_shutdown

The device belongs to the frontend and is not released here; everything the
backend made is, which is what lets the frontend reset the device after
context_destroy.  Safe to call on a half-built backend, which is how
d3d9_start gives up.
================
*/
void d3d9_shutdown(void)
{
   d3d9.ready = 0;
   if (!d3d9.iface)
   {
      memset(&d3d9, 0, sizeof(d3d9));
      return;
   }
   /* told there is no texture of the core's, and waited for, without the
    * device held */
   d3d9_frames_shutdown();
   d3d9_context_enter();
   d3d9_draws_shutdown();
   d3d9_targets_shutdown();
   d3d9_states_shutdown();
   d3d9_buffers_shutdown();
   d3d9_images_shutdown();
   d3d9_context_leave();
   memset(&d3d9, 0, sizeof(d3d9));
}

int d3d9_ready(void)
{
   return d3d9.ready;
}

unsigned d3d9_max_texture_size(void)
{
   return d3d9.maxTextureSize;
}

int d3d9_has_bc(void)
{
   return d3d9.hasBC;
}

int d3d9_has_anisotropy(void)
{
   return d3d9.hasAnisotropy;
}

const char *d3d9_device_name(void)
{
   return d3d9.deviceName;
}

unsigned d3d9_depth_bounds_dropped(void)
{
   return d3d9.depthBoundsDropped;
}

unsigned d3d9_gpu_shadows_dropped(void)
{
   return d3d9.gpuShadowsDropped;
}

unsigned d3d9_depth_copies_dropped(void)
{
   return d3d9.depthCopiesDropped;
}

/*
================
d3d9_shadows_available
d3d9_depth_read_ready

What this backend can do, asked rather than assumed.  The engine side takes
the other path where the answer is no.
================
*/
int d3d9_shadows_available(void)
{
   /* shadow volumes built on the GPU want compute shaders */
   return 0;
}

int d3d9_depth_read_ready(void)
{
   /* The open target's depth is sampled where it lies, while the pass
    * tests against it and does not write it, which a depth texture allows.
    * Where the device has none there is nothing to sample. */
   return d3d9.hasDepthTexture && d3d9_target_has_depth();
}

/*
================
d3d9_negotiation
d3d9_init
d3d9_owner_violations
d3d9_upload_spills

The four functions of the shared description that exist for the Vulkan
backend alone.  They are here because the dispatcher's table has a slot for
every function, and a slot that is empty is a crash where one that answers
"nothing" is not.
================
*/
const struct retro_hw_render_context_negotiation_interface_vulkan *d3d9_negotiation(void)
{
   /* Direct3D is handed a device; there is nothing to negotiate */
   return NULL;
}

int d3d9_init(const struct retro_hw_render_interface_vulkan *iface,
      unsigned width, unsigned height)
{
   /* this is the Vulkan interface; the backend comes up through d3d9_start */
   (void)iface;
   (void)width;
   (void)height;
   return 0;
}

unsigned d3d9_owner_violations(void)
{
   return 0;
}

unsigned d3d9_upload_spills(void)
{
   /* this backend stages nothing, so nothing spills; what it has in that
    * place is the core's thread waiting on the device while the render
    * thread records, which the gate wants at zero for the same reason */
   return d3d9_context_waits();
}
