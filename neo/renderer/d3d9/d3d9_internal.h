/*
 * d3d9_internal: what the Direct3D 9 backend's own modules share.
 *
 * Nothing outside neo/renderer/d3d9 includes this; the engine side sees
 * d3d9_backend.h alone.
 *
 * C89, and MSVC builds it: declarations at the top of a block, no // and
 * no long long.
 */
#ifndef D3D9_INTERNAL_H
#define D3D9_INTERNAL_H

#include <stddef.h>

#define COBJMACROS
#include <d3d9.h>

#include "d3d9_backend.h"

/* The frame images: one per sync index the frontend can hand out. */
#define DX9_FRAMES 3

/* The frame's own geometry is written by the front end into one set of
 * buffers while the frame before it is drawn from the other. */
#define DX9_RINGS 2

/* The sampled images a program can take: the Vulkan backend's image[6]. */
#define DX9_MAX_IMAGES 6

/* The sampler registers of a shader model 3 pixel shader. */
#define DX9_MAX_STAGES 16

/* FOURCC formats Direct3D 9 has no enumerator for */
#define DX9_FOURCC(a, b, c, d) \
   ((D3DFORMAT)((DWORD)(a) | ((DWORD)(b) << 8) | ((DWORD)(c) << 16) | ((DWORD)(d) << 24)))
/* a depth-stencil texture a shader can sample: 24 bits of depth, 8 of stencil */
#define DX9_FORMAT_INTZ DX9_FOURCC('I', 'N', 'T', 'Z')

typedef struct d3d9_image
{
   IDirect3DBaseTexture9 *texture;   /* what a shader samples; NULL for a depth surface that cannot be */
   IDirect3DSurface9     *surface;   /* a target's level 0, to draw into or copy */
   unsigned               width;
   unsigned               height;
   int                    levels;
   D3DFORMAT              stored;
   unsigned char          cube;
   unsigned char          format;    /* enum vkb_format */
   unsigned char          target;    /* made by d3d9_image_create_target */
   unsigned char          depth;     /* a depth-stencil target */
   unsigned char          swapRB;    /* RGBA8 stored as A8R8G8B8: red and blue change places on upload */
   unsigned char          filter;    /* enum vkb_filter */
   unsigned char          wrap;      /* enum vkb_wrap */
   unsigned char          anisotropy;
   unsigned char          used;
} d3d9_image_t;

typedef struct d3d9_state
{
   IDirect3DDevice9        *device;
   const struct retro_hw_render_interface_d3d9 *iface;

   char                     deviceName[128];
   unsigned                 maxTextureSize;
   unsigned                 maxAnisotropy;
   unsigned char            hasBC;
   unsigned char            hasAnisotropy;
   unsigned char            hasRGBA8;        /* D3DFMT_A8B8G8R8 textures: no swap on upload */
   unsigned char            hasDepthTexture; /* INTZ: the depth a pass tests against can be sampled */
   unsigned char            hasSeparateAlpha;
   unsigned char            hasTwoSidedStencil;
   /* a draw that asked for the depth bounds test, which Direct3D 9 does
    * not have, and was drawn without it */
   unsigned                 depthBoundsDropped;
   /* a draw that wanted a shadow volume built on the GPU */
   unsigned                 gpuShadowsDropped;
   /* a copy of the depth a stage wanted to read: Direct3D 9 copies no
    * depth, so the stage read what the image held */
   unsigned                 depthCopiesDropped;

   unsigned                 frameWidth;
   unsigned                 frameHeight;
   unsigned char            ready;
} d3d9_state_t;

extern d3d9_state_t d3d9;

/* --- the modules' init and teardown, in the order d3d9_start runs them -- */
int  d3d9_images_init(void);
void d3d9_images_shutdown(void);
int  d3d9_buffers_init(void);
void d3d9_buffers_shutdown(void);
int  d3d9_states_init(void);
void d3d9_states_shutdown(void);
int  d3d9_targets_init(void);
void d3d9_targets_shutdown(void);
int  d3d9_frames_init(void);
void d3d9_frames_shutdown(void);
int  d3d9_draws_init(void);
void d3d9_draws_shutdown(void);

/* --- the device, which is the frontend's and is shared ------------------ */
/* taken around any use of it outside a frame; a frame holds it throughout */
void d3d9_context_enter(void);
void d3d9_context_leave(void);
/* times the core's thread asked for it while the render thread had a frame */
unsigned d3d9_context_waits(void);
/* the frontend has used the device: nothing the core set is still set */
int  d3d9_frame_state_lost(void);
void d3d9_frame_state_bound(void);

/* --- formats ------------------------------------------------------------- */
/* How the texels are rearranged on upload: Direct3D 9 has no view swizzle,
 * so the formats the Vulkan backend stores narrow and reads through one are
 * stored as the four channels the shaders see. */
enum dx9_expand
{
   DX9_EXPAND_NONE = 0,
   DX9_EXPAND_A8,     /* a -> (1, 1, 1, a), one byte to four */
   DX9_EXPAND_I16,    /* i -> (i, i, i, i), one 16-bit channel to four */
   DX9_EXPAND_LA16    /* (l, a) -> (l, l, l, a), two 16-bit channels to four */
};
/* what a texture of the format is created as, and a target of it */
D3DFORMAT d3d9_texture_format(enum vkb_format format);
D3DFORMAT d3d9_target_format(enum vkb_format format);
unsigned  d3d9_format_block_bytes(enum vkb_format format);
int       d3d9_format_is_block(enum vkb_format format);
unsigned  d3d9_format_src_bytes(enum vkb_format format);
int       d3d9_format_expand(enum vkb_format format);

/* --- images -------------------------------------------------------------- */
d3d9_image_t *d3d9_image_get(unsigned id);
/* a texture of another module's as an image a draw can sample */
unsigned d3d9_image_wrap(IDirect3DTexture9 *texture, IDirect3DSurface9 *surface,
      unsigned width, unsigned height, enum vkb_format format, D3DFORMAT stored);

/* --- buffers ------------------------------------------------------------- */
/* What a draw's buffer numbers name: 0 is the frame's ring, whose index
 * buffer is one of two by the width of the indexes. */
IDirect3DVertexBuffer9 *d3d9_vertex_buffer(unsigned buffer, unsigned *bytes);
IDirect3DIndexBuffer9  *d3d9_index_buffer(unsigned buffer, int shortIndexes);
/* the frame's buffers closed, so the draw that follows may read them */
void d3d9_ring_commit(void);
/* the three corners of a fullscreen pass */
IDirect3DVertexBuffer9 *d3d9_fullscreen_buffer(void);

/* --- render state -------------------------------------------------------- */
int  d3d9_state_bind(const struct vkb_draw *draw);
/* what the state module believes is set no longer is */
void d3d9_state_unbound(void);

/* --- the frame ----------------------------------------------------------- */
unsigned           d3d9_frame_depth_id(void);
d3d9_image_t      *d3d9_frame_depth(void);
/* the frame image as an image id: to draw into, to copy, to sample */
unsigned           d3d9_frame_image_id(void);
enum vkb_format    d3d9_frame_engine_format(void);
void               d3d9_frame_extent(unsigned *width, unsigned *height);
/* the open target's size, which the viewport and scissor flip against */
void               d3d9_frame_target_extent(unsigned width, unsigned height);
/* the viewport's size, for the half pixel the vertex shaders move by */
void               d3d9_frame_viewport_size(float *width, float *height);
/* the scissor as Direct3D has it */
void               d3d9_frame_scissor(RECT *rect);

/* --- targets ------------------------------------------------------------- */
int  d3d9_target_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat);
void d3d9_target_end_frame(void);
/* the open pass's depth made writable again, if a pass was sampling it */
void d3d9_target_depth_writable(void);
/* whether the open pass has a depth image at all */
int  d3d9_target_has_depth(void);
/* what an in-place pass reads in place of an input attachment, or 0 */
unsigned d3d9_inplace_source(void);
/* captures the GPU has filled go to the sink: at the handoff */
void d3d9_captures_deliver(void);

/* --- draws --------------------------------------------------------------- */
/* an image was bound as a render target: it comes off every stage it was
 * sampled on */
void d3d9_draw_image_targeted(unsigned image);
/* an image is being destroyed: likewise */
void d3d9_draw_image_gone(unsigned image);

#endif
