/*
 * d3d11_internal: what the D3D11 backend's own modules share.
 *
 * Nothing outside neo/renderer/d3d11 includes this; the engine side sees
 * d3d11_backend.h alone.
 *
 * C89, and MSVC builds it: declarations at the top of a block, no // and
 * no long long.
 */
#ifndef D3D11_INTERNAL_H
#define D3D11_INTERNAL_H

#include <stddef.h>

#define COBJMACROS
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>

#include "d3d11_backend.h"

/* The D3D11 renderer draws into images it hands the frontend, which keeps
 * as many in flight as its sync index mask says.  Three is what the
 * Vulkan backend keeps and what the interface's mask allows for. */
#define DX11_FRAMES 3

/* The sampled images a program can take, which is the Vulkan backend's
 * image[6] and the t2..t7 registers the cross-compiled HLSL asks for. */
#define DX11_MAX_IMAGES 6

/* the register the first sampled image lands on; b0 is the view block and
 * b1 the draw block, so the images start at t2 to match the HLSL that
 * spirv-cross generates from the Vulkan bindings */
#define DX11_IMAGE_REGISTER0 2

typedef struct d3d11_image
{
   ID3D11Resource          *resource;
   ID3D11ShaderResourceView *srv;
   ID3D11RenderTargetView  *rtv;      /* a target image only */
   ID3D11DepthStencilView  *dsv;      /* a depth target only */
   ID3D11DepthStencilView  *dsvRead;  /* the same depth, read-only */
   ID3D11SamplerState      *sampler;  /* owned by the sampler cache, not freed here */
   unsigned                 samplerGen; /* bumped when the sampler changes */
   unsigned                 width;
   unsigned                 height;
   int                      levels;
   unsigned char            cube;
   unsigned char            format;   /* enum vkb_format */
   unsigned char            target;   /* made by d3d11_image_create_target */
   unsigned char            used;
} d3d11_image_t;

typedef struct d3d11_state
{
   ID3D11Device            *device;
   ID3D11DeviceContext     *context;
   const struct retro_hw_render_interface_d3d11 *iface;

   D3D_FEATURE_LEVEL        featureLevel;
   char                     deviceName[128];
   unsigned                 maxTextureSize;
   unsigned char            hasBC;
   unsigned char            hasBC7;
   unsigned char            hasAnisotropy;
   /* Rasterizer ordered views, feature level 12.0 and up: what lets the
    * display transform read and write the frame image in one pass the way
    * the Vulkan backend's input attachment does.  Without them that pass
    * takes a copy. */
   unsigned char            hasROV;
   /* The depth bounds test has no D3D11 equivalent outside vendor
    * extensions, so a draw that asks for one is drawn without it.  Counted
    * rather than silently dropped. */
   unsigned                 depthBoundsDropped;
   /* A draw that wanted a shadow volume built on the GPU, which this
    * backend does not build. */
   unsigned                 gpuShadowsDropped;

   unsigned                 frameWidth;
   unsigned                 frameHeight;
   unsigned char            ready;
} d3d11_state_t;

extern d3d11_state_t d3d11;

/* --- the modules' init and teardown, in the order d3d11_init runs them -- */
int  d3d11_images_init(void);
void d3d11_images_shutdown(void);
int  d3d11_buffers_init(void);
void d3d11_buffers_shutdown(void);
int  d3d11_states_init(void);
void d3d11_states_shutdown(void);
int  d3d11_frames_init(void);
int  d3d11_frames_restarted(void);
void d3d11_frames_shutdown(void);
int  d3d11_draws_init(void);
void d3d11_draws_shutdown(void);

/* the buffers a draw names, resolved to the objects they are */
ID3D11Buffer *d3d11_ring_buffer(void);
ID3D11Buffer *d3d11_static_buffer(unsigned buffer);

/* Not part of the shared ABI: the engine side has no business knowing that
 * this backend shares a device context with the frontend, or binding state
 * itself. */
/* The shared context, taken around any use of it outside a frame. */
void d3d11_context_enter(void);
void d3d11_context_leave(void);
/* captures the GPU has filled go to the sink: at the handoff */
void d3d11_captures_deliver(void);
/* a texture of another module's as an image a draw can sample */
unsigned d3d11_image_wrap(ID3D11Texture2D *texture, unsigned width, unsigned height,
      enum vkb_format format);
/* the frame image as an image to sample, when it is not being drawn into */
unsigned d3d11_frame_sample_id(void);
/* an image was bound as a render target: Direct3D took it off every unit
 * it was sampled on, so the draws' record of those units is dropped */
void d3d11_draw_image_targeted(unsigned image);
/* times the core's thread asked for it while the render thread had a frame */
unsigned d3d11_context_waits(void);

int  d3d11_frame_state_lost(void);
void d3d11_frame_state_bound(void);
int  d3d11_state_bind(const struct vkb_draw *draw);
void d3d11_state_unbound(void);
int  d3d11_has_bc7(void);
int  d3d11_has_inplace(void);

/* the frame's depth target, for the capability queries */
d3d11_image_t *d3d11_frame_depth(void);
/* what the target module needs of the frame's own image */
unsigned                d3d11_frame_depth_id(void);
ID3D11RenderTargetView *d3d11_frame_rtv(void);
ID3D11Resource         *d3d11_frame_resource(void);
enum vkb_format         d3d11_frame_engine_format(void);
void                    d3d11_frame_extent(unsigned *width, unsigned *height);
/* the open target's size, which the viewport and scissor flip against */
void                    d3d11_frame_target_extent(unsigned width, unsigned height);
/* an image's resource, for the copies */
ID3D11Resource         *d3d11_image_resource(unsigned image);

/* for the clears: the open pass's views, the scissor, the clear's state */
void d3d11_target_open(ID3D11RenderTargetView **rtv, ID3D11DepthStencilView **dsv,
      unsigned *width, int writeDepth);
int  d3d11_frame_scissor(D3D11_RECT *rect, unsigned targetWidth);
void d3d11_frame_depth_pin(int pinned);
void d3d11_clear_state_bind(int depth, int stencil, unsigned stencilValue);

int  d3d11_targets_init(void);
void d3d11_targets_shutdown(void);
/* the frame module asks the target module to open the frame's pass */
int  d3d11_target_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat);
/* what an in-place pass reads in place of an input attachment, or 0 */
unsigned d3d11_inplace_source(void);
/* and to close it: the scene onto the frame image if nothing has yet */
void d3d11_target_end_frame(void);
/* the composite the frame ends with */
void d3d11_composite_get(unsigned char *program, float parms[4][4], unsigned *lut);

/* the image table, for the modules that bind and resolve images */
d3d11_image_t *d3d11_image_get(unsigned id);

/* The DXGI format an image format is stored as, and the one it is read
 * as; they differ where a format is sampled through a swizzle the engine
 * expects (A8, I16, LA16). */
DXGI_FORMAT d3d11_dxgi_format(enum vkb_format format);
DXGI_FORMAT d3d11_dxgi_view_format(enum vkb_format format);
unsigned    d3d11_format_block_bytes(enum vkb_format format);
int         d3d11_format_is_block(enum vkb_format format);
/* bytes a texel takes in the engine's own data, before any widening */
unsigned    d3d11_format_src_bytes(enum vkb_format format);
/* The two interface identifiers QueryInterface is handed.  They are the
 * backend's own copies so that nothing has to be linked for them: which
 * import library carries which IID differs between the Windows SDK and
 * mingw-w64, and mingw-w64's dxguid has no IID_ID3D11DeviceContext1 at all. */
extern const GUID dx11_iid_dxgi_device;     /* IDXGIDevice */
extern const GUID dx11_iid_context1;        /* ID3D11DeviceContext1 */

/* How the texels are rearranged on upload.  D3D11 has no view swizzle, so
 * the formats the Vulkan backend stores narrow and reads through one are
 * stored as the four channels the shaders see. */
enum dx11_expand
{
   DX11_EXPAND_NONE = 0,
   DX11_EXPAND_A8,     /* a -> (1, 1, 1, a), one byte to four */
   DX11_EXPAND_I16,    /* i -> (i, i, i, i), one 16-bit channel to four */
   DX11_EXPAND_LA16    /* (l, a) -> (l, l, l, a), two 16-bit channels to four */
};
void        d3d11_ring_commit(void);
void       *d3d11_block_alloc(size_t bytes, size_t align, unsigned *offset);
int         d3d11_format_expand(enum vkb_format format);

#endif
