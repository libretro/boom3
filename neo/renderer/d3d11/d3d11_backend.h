/*
 * d3d11_backend: the Direct3D 11 renderer's device side, in C.
 *
 * It answers the same description of a frame the Vulkan backend answers -
 * images, vertex blocks, a program and the state bits of each draw - and
 * owns everything D3D11: the device the frontend already holds, textures
 * and their uploads, the buffers the vertex cache streams through, the
 * state objects and shader bytecode, and the frame's handover to the
 * frontend through the libretro D3D11 interface.
 *
 * The shader bytecode is DXBC built ahead of the build by
 * tools/d3d_shaders/compile.sh from the same GLSL the Vulkan renderer
 * draws with, so nothing here compiles a shader and the two renderers
 * cannot drift apart.
 *
 * Threads: every call is made from the thread that owns the frame.
 * Nothing here reads the engine's globals.
 *
 * C89, and MSVC builds it.
 */
#ifndef D3D11_BACKEND_H
#define D3D11_BACKEND_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct retro_hw_render_interface_d3d11;

/* --- the device ---------------------------------------------------------- */

/* Up with the frontend's interface (context_reset), down before the
 * device goes (context_destroy).  width/height are the frame image's.
 * Fails, leaving nothing behind, where the interface is older than the
 * version the renderer needs or the device cannot do feature level 11. */
int  d3d11_init(const struct retro_hw_render_interface_d3d11 *iface,
      unsigned width, unsigned height);
void d3d11_shutdown(void);
int  d3d11_ready(void);

/* the device's limits, for the engine's glConfig */
unsigned    d3d11_max_texture_size(void);
int         d3d11_has_bc(void);          /* BC1/BC3/BC5 textures */
int         d3d11_has_bc7(void);
int         d3d11_has_anisotropy(void);
const char *d3d11_device_name(void);

/* Whether the device can read and write the frame image in one pass
 * (rasterizer ordered views, feature level 12.0 and up).  Where it cannot,
 * the display transform's in-place pass takes a copy instead, which is a
 * full-resolution copy a frame; the engine side asks so it can say so. */
int d3d11_has_inplace(void);

/* A draw that asked for the depth bounds test and was drawn without one:
 * D3D11 has no depth bounds outside vendor extensions, so the early-out
 * is lost but no pixel changes.  Reported at unload. */
unsigned d3d11_depth_bounds_dropped(void);

/* --- images -------------------------------------------------------------- */

/* The same set the Vulkan backend carries, in the same order, because the
 * engine side names a format by this enum for whichever backend is up. */
enum dx11_format
{
   DX11_FORMAT_RGBA8 = 0,
   DX11_FORMAT_BGRA8,        /* a DDS's 32-bit texels as they are */
   DX11_FORMAT_A8,           /* one byte, read as alpha with white colour */
   DX11_FORMAT_I16,          /* 16-bit intensity: read on every channel */
   DX11_FORMAT_LA16,         /* 16-bit luminance and alpha */
   DX11_FORMAT_BC1,
   DX11_FORMAT_BC2,
   DX11_FORMAT_BC3,
   DX11_FORMAT_BC7,
   DX11_FORMAT_RGBA16F,
   DX11_FORMAT_RGB10A2,
   DX11_FORMAT_RGBA32F,
   DX11_FORMAT_RGBA16,       /* 16-bit normalised: the tone curves' tables */
   DX11_FORMAT_DEPTH,        /* the scene's depth-stencil format */
   DX11_FORMAT_RG32F,        /* two floats: the half resolution particles' depth range */
   DX11_FORMAT_COUNT
};

enum dx11_filter
{
   DX11_FILTER_LINEAR = 0,   /* trilinear with mips, else linear */
   DX11_FILTER_NEAREST,
   DX11_FILTER_LINEAR_NOMIP, /* linear, mip 0 only */
   DX11_FILTER_LINEAR_MIP_NEAREST,  /* bilinear in the nearest mip */
   DX11_FILTER_COUNT
};

enum dx11_wrap
{
   DX11_WRAP_REPEAT = 0,
   DX11_WRAP_CLAMP,
   DX11_WRAP_CLAMP_TO_ZERO,  /* a black border */
   DX11_WRAP_CLAMP_TO_ZERO_ALPHA
};

/* A texture: 2D or cube, with its mip chain.  An id of 0 is no image.
 * The data is copied here, so the caller keeps nothing. */
unsigned d3d11_image_create(unsigned width, unsigned height, int levels, int cube,
      enum dx11_format format, enum dx11_filter filter, enum dx11_wrap wrap, int anisotropy);
/* face is 0 for a 2D image, 0..5 for a cube */
int      d3d11_image_upload(unsigned image, int level, int face, const void *data, size_t bytes);
/* a texture the frame renders into or copies from: _currentRender, _currentDepth */
unsigned d3d11_image_create_target(unsigned width, unsigned height, enum dx11_format format);
void     d3d11_image_destroy(unsigned image);
void     d3d11_image_filter(unsigned image, enum dx11_filter filter, enum dx11_wrap wrap, int anisotropy);

/* --- the frame ----------------------------------------------------------- */

/* Waits for the frontend to be done with this frame's texture, takes the
 * device context and binds the frame's target.  0 when the frame cannot be
 * started, in which case nothing was taken. */
int  d3d11_begin_frame(unsigned width, unsigned height);
/* Hands the texture to the frontend and gives the context back.  The
 * caller then calls video_refresh; the lock may not be held across it. */
int  d3d11_end_frame(void);

/* The frame image's format.  The frontend reads it as it is, so a PQ frame
 * is 10-bit.  A change remakes the images, so it is refused during a
 * frame. */
int  d3d11_frame_format(enum dx11_format format);

/* Whether the frontend has used the shared device context since the core
 * last let go, in which case nothing the core bound is still bound and all
 * of it has to be set again.  The caller clears it once it has. */
int  d3d11_frame_state_lost(void);
void d3d11_frame_state_bound(void);

/* viewport and scissor in window pixels, origin bottom-left as the engine
 * has them; the backend flips */
void d3d11_viewport(int x, int y, int w, int h);
void d3d11_scissor(int x, int y, int w, int h);
/* the weapon's halved depth range */
void d3d11_depth_range(float near_, float far_);
/* colour, depth and stencil to the given value */
void d3d11_clear(int color, int depth, int stencil, const float rgba[4], unsigned stencilValue);

/* --- the state a draw binds ---------------------------------------------- *
 *
 * The backend's own enumerations are DX11_, not D3D11_: that prefix is
 * Microsoft's, and D3D11_CULL_NONE, D3D11_CULL_BACK and D3D11_CULL_FRONT
 * are already D3D11_CULL_MODE's.
 */

enum dx11_cull
{
   DX11_CULL_NONE = 0,
   DX11_CULL_BACK,      /* CT_FRONT_SIDED */
   DX11_CULL_FRONT      /* CT_BACK_SIDED */
};

/* the stencil ops a state object carries; the reference is set per draw */
enum dx11_stencil
{
   DX11_STENCIL_OFF = 0,
   DX11_STENCIL_TEST,          /* keep; passes where the stencil is at most the reference */
   DX11_STENCIL_SHADOW_PASS,   /* depth-pass volumes: GL's back faces incr, front decr on pass */
   DX11_STENCIL_SHADOW_FAIL,   /* depth-fail volumes: GL's back faces decr, front incr on depth fail */
   DX11_STENCIL_MARK,          /* the reference written wherever the draw passes */
   DX11_STENCIL_MARKED,        /* passes where the stencil is the reference */
   DX11_STENCIL_UNMARKED,      /* passes where it is not */
   DX11_STENCIL_COUNT
};

/* Built ahead of any draw: at init for the passes whose state is fixed, as
 * a material is parsed for its stages.  Idempotent. */
void d3d11_state_warm(unsigned stateBits, unsigned char cull, unsigned char stencil,
      unsigned char lineMode, unsigned char mirror, unsigned char transmit);
/* Binds the state a draw asks for.  A key that was not warmed is still
 * served, so the draw renders, and counted. */
int  d3d11_state_bind(unsigned stateBits, unsigned char cull, unsigned char stencil,
      unsigned char lineMode, unsigned char mirror, unsigned char transmit,
      unsigned stencilRef);
/* meant to read 0: state created on the draw path */
unsigned d3d11_state_misses(void);
unsigned d3d11_state_count_made(void);

/* --- buffers ------------------------------------------------------------- */

/* Static vertex and index data lives in a few large buffers the GPU reads
 * from; a block is named by buffer and offset, uploaded once.  Free
 * returns it once the frames in flight are done with it. */
int  d3d11_static_alloc(size_t bytes, int indexes, unsigned *buffer, unsigned *offset);
void d3d11_static_upload(unsigned buffer, unsigned offset, const void *data, size_t bytes);
void d3d11_static_free(unsigned buffer, unsigned offset, size_t bytes);

/* The frame's ring: memory the GPU reads as written.  The front end's
 * allocations go to the segment of the frame it is building; the
 * buffer/offset name it for a draw.  NULL when the segment is full. */
void *d3d11_ring_alloc(size_t bytes, size_t align, unsigned *buffer, unsigned *offset);
void *d3d11_ring_alloc_frame(size_t bytes, size_t align, unsigned *buffer, unsigned *offset);

/* Before a frame's commands run: the frame takes the segment the front end
 * wrote into and the front end moves on to the next. */
void d3d11_frame_handoff(void);

#ifdef __cplusplus
}
#endif

#endif
