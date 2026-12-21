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

/* Declared here so the warm and bind prototypes below name the same type as
 * the definition further down; a struct first named inside a prototype has
 * prototype scope and is a different, incomplete type. */
struct d3d11_draw;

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
int         d3d11_has_bc(void);          /* BC1/BC3/BC5; BC7 is asked separately */
int         d3d11_has_anisotropy(void);
const char *d3d11_device_name(void);

/* What this backend can do, asked rather than assumed, so the engine side
 * can take the other path instead of the backend quietly drawing something
 * else.  The counters below are then assertions: they are meant to read 0,
 * because the engine side was told and did not ask.
 *
 * d3d11_shadows_available: shadow volumes built on the GPU.  This backend
 * does not build them, so the engine builds them on the CPU as it does
 * where Vulkan cannot either.
 * d3d11_depth_read_ready: whether the open target's depth can be sampled
 * in place, which the soft particles need. */
int d3d11_shadows_available(void);
int d3d11_depth_read_ready(void);

unsigned d3d11_depth_bounds_dropped(void);
unsigned d3d11_gpu_shadows_dropped(void);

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

/* The frame's render target, chosen at begin: the frontend's image itself
 * (zero copies) or the scene image the composite reads. */
enum dx11_target
{
   DX11_TARGET_FRAME = 0,    /* the image handed to the frontend */
   DX11_TARGET_SCENE         /* the scene image: HDR or supersampled */
};

/* The pass a draw runs in, for warming its state. */
enum dx11_pass
{
   DX11_PASS_SCENE = 0,  /* the scene or frame image, depth attached */
   DX11_PASS_POST,       /* a colour-only post pass (d3d11_post_begin) */
   DX11_PASS_INPLACE     /* the frame image read and written in place */
};

/* --- the frame ----------------------------------------------------------- */

/* Waits for the frontend to be done with this frame's texture, takes the
 * device context and opens the pass on the target of the given size: the
 * frontend's image itself, or a scene image the composite reads.  0 when
 * the frame cannot be started, in which case nothing was taken. */
int  d3d11_begin_frame(enum dx11_target target, unsigned width, unsigned height,
      enum dx11_format sceneFormat);
/* Hands the texture to the frontend and gives the context back.  The
 * caller then calls video_refresh; the lock may not be held across it. */
int  d3d11_end_frame(void);

/* The frame image's format.  The frontend reads it as it is, so a PQ frame
 * is 10-bit.  A change remakes the images, so it is refused during a
 * frame. */
int  d3d11_frame_format(enum dx11_format format);

/* submits what the frame has recorded so far, and records on */
void d3d11_flush(void);
/* after the frontend was given the frame */
void d3d11_presented(void);

/* The post chain, after the scene and before the frame image: passes on
 * target images, or on the frame image itself (target 0), each drawn with
 * fullscreen triangles.  Beginning a pass ends the one before it, so its
 * image can be sampled. */
int  d3d11_post_begin(unsigned target, unsigned width, unsigned height);
void d3d11_post_end(void);
/* The frame image read and written in one pass.  D3D11 has no input
 * attachment, so this takes a copy of the frame image and the pass samples
 * that; d3d11_inplace_copies counts them. */
int  d3d11_post_begin_inplace(void);
unsigned d3d11_inplace_copies(void);
/* whether this frame's scene was drawn into the frame image itself */
int  d3d11_scene_in_frame(void);

/* the scene image as something to sample; 0 when the frame drew straight
 * into the frontend's image */
unsigned d3d11_image_scene_ref(void);
/* The open target's depth, sampled in place: begin rebinds the pass with the
 * depth read-only, and the reference samples it there. */
int      d3d11_depth_read_begin(void);
unsigned d3d11_image_target_depth_ref(void);
void     d3d11_target_extent(unsigned *width, unsigned *height);
/* the scene's depth while a side target draws */
unsigned d3d11_image_scene_depth_ref(void);

/* A side target: a colour image and a depth image of one size, drawn with
 * the scene's state.  End reopens the frame's own target. */
int  d3d11_side_begin(unsigned color, unsigned depth);
void d3d11_side_end(void);

/* the frame's scene copies for the stages that read them; the engine's
 * rectangle is measured from the bottom and is flipped by the backend */
void d3d11_copy_color(unsigned image, int x, int y, int w, int h);
void d3d11_copy_depth(unsigned image, int x, int y, int w, int h);
void d3d11_copy_color_part(unsigned image, int x, int y, int w, int h,
      int px, int py, int pw, int ph);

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

/* Builds the state a draw would bind, ahead of the draw: the draw filled as
 * for d3d11_draw, on a colour target of the given format, in the given
 * pass.  Nothing is drawn.  The key is derived from the draw in one place,
 * so a warm and the draw it was warmed for cannot disagree - which is why
 * this takes the draw and not its parts, as vkb_warm does.
 *
 * Every state a frame binds is meant to have been warmed at init or as its
 * material loaded; d3d11_pipeline_misses counts the ones that were not, and
 * is meant to read 0. */
void d3d11_warm(const struct d3d11_draw *draw, enum dx11_format format, enum dx11_pass pass);
unsigned d3d11_pipeline_misses(void);
unsigned d3d11_pipeline_count(void);

/* --- programs and draws -------------------------------------------------- */

/* The Vulkan backend's program list, in the same order: the engine side
 * names a program by this enumeration whichever backend is up. */
enum dx11_program
{
   DX11_PROGRAM_ZFILL_OPAQUE = 0, /* depth fill, the colour alone */
   DX11_PROGRAM_ZFILL,            /* with the stage's alpha test */
   DX11_PROGRAM_ZFILL_CLIP,       /* and the subview clip texture */
   DX11_PROGRAM_DIFFUSE,          /* a map, modulated: the old-style stages and the GUI */
   DX11_PROGRAM_DIFFUSE_GUI,      /* with the GUI's output-transform inverse */
   DX11_PROGRAM_SKYBOX,           /* a cube map by the view direction */
   DX11_PROGRAM_REFLECT,          /* a cube map by the reflection vector */
   DX11_PROGRAM_DIFFUSE_CUBE,     /* a cube map by the normal */
   DX11_PROGRAM_BLIT,             /* the composite's plain copy, scaled */
   DX11_PROGRAM_INTERACTION,      /* a light on a surface, Blinn-Phong */
   DX11_PROGRAM_INTERACTION_PHONG,/* with the Phong specular, exponent in vertexParms[0].x */
   DX11_PROGRAM_SHADOW,           /* a shadow volume into the stencil */
   DX11_PROGRAM_FOG,              /* a fog light */
   DX11_PROGRAM_BLEND_LIGHT,      /* a blend light */
   DX11_PROGRAM_SOFT_PARTICLE,    /* a particle faded against _currentDepth */
   DX11_PROGRAM_HEAT_HAZE,        /* heatHaze.vfp */
   DX11_PROGRAM_HEAT_HAZE_MASK,
   DX11_PROGRAM_HEAT_HAZE_MASK_VERTEX,
   DX11_PROGRAM_COLOR_PROCESS,    /* colorProcess.vfp */
   DX11_PROGRAM_BUMPY_ENVIRONMENT,/* bumpyEnvironment.vfp */
   DX11_PROGRAM_HDR_BRIGHT,       /* the bloom's bright pass */
   DX11_PROGRAM_HDR_DOWN,         /* the convolution pyramid down, plain and Karis-weighted */
   DX11_PROGRAM_HDR_DOWN_KARIS,
   DX11_PROGRAM_HDR_UP,           /* the pyramid up, additive */
   DX11_PROGRAM_HDR_BLUR,         /* the two-band blur */
   DX11_PROGRAM_HDR_COMPOSITE,    /* the display transform */
   DX11_PROGRAM_HDR_COMPOSITE_INPLACE, /* the same on the frame image itself */
   DX11_PROGRAM_LOWRES_DOWN,      /* half resolution particles: a 2x2's farthest depth */
   DX11_PROGRAM_LOWRES_MARK,      /* where the range breaks, into the stencil */
   DX11_PROGRAM_LOWRES_COMPOSITE, /* colour plus the scene times alpha */
   DX11_PROGRAM_SOFT_PARTICLE_KEEP,/* DX11_PROGRAM_SOFT_PARTICLE dropping no fragment */
   DX11_PROGRAM_COUNT
};

/* what the vertex shaders read: idDrawVert, or the shadow volume's vec4 */
enum dx11_vertex_layout
{
   DX11_VERTEX_DRAWVERT = 0,
   DX11_VERTEX_SHADOW
};

/* The per-draw constants every program reads.  The layout is the shaders',
 * and it is the Vulkan backend's block: the same GLSL generated both. */
typedef struct d3d11_draw_block
{
   float modelMatrix[16];
   float modelViewMatrix[16];
   float textureMatrix[16];
   float lightProjection[16];
   float glColor[4];
   float colorModulateAdd[4];   /* x modulate, y add, z depth hack, w alpha test */
   float hdrParms[4];
   float localViewOrigin[4];
   float localLightOrigin[4];
   float bumpMatrixS[4];
   float bumpMatrixT[4];
   float diffuseMatrixS[4];
   float diffuseMatrixT[4];
   float specularMatrixS[4];
   float specularMatrixT[4];
   float diffuseColor[4];
   float specularColor[4];
   float fogColor[4];
   float clipPlane[4];
   float screenParms[4];
   float vertexParms[4][4];
} d3d11_draw_block_t;

/* per view */
typedef struct d3d11_view_block
{
   float viewProjection[16];
   float projection[16];
   float view[16];
   float viewport[4];           /* x, y, 1/w, 1/h */
} d3d11_view_block_t;

/* A draw's whole description: which program, its constants where they lie
 * in the ring, its textures and its geometry. */
typedef struct d3d11_draw
{
   const void *block;           /* d3d11_draw_block_t, or a program's own block */
   unsigned blockBytes;         /* 0: sizeof(d3d11_draw_block_t) */
   unsigned image[6];           /* the units the program samples; 0 unbound */
   unsigned inputImage;         /* the image read as the in-place pass's own target */
   unsigned vertexBuffer;
   unsigned vertexOffset;       /* bytes; the base vertex is derived from the stride */
   unsigned indexBuffer;
   unsigned indexOffset;        /* bytes */
   unsigned indexCount;
   unsigned stateBits;          /* the engine's GLS_ bits */
   unsigned stencilRef;
   unsigned stencilMask;
   float depthBias[2];          /* polygon offset: units, slope factor */
   float depthMin;              /* the depth bounds test's lower bound; 0 off */
   unsigned char program;       /* enum dx11_program */
   unsigned char layout;        /* enum dx11_vertex_layout */
   unsigned char cull;          /* enum dx11_cull */
   unsigned char stencil;       /* enum dx11_stencil */
   unsigned char shortIndexes;  /* 16-bit indexes, else 32 */
   unsigned char lineMode;
   unsigned char mirror;        /* the view is mirrored: the shadow ops swap faces */
   unsigned char shadowCaps;    /* with shadowVolume: the caps as well as the sil planes */
   unsigned char transmit;      /* alpha keeps what is left of the destination */
   unsigned shadowVolume;       /* a volume built on the GPU: its indexes replace the draw's */
} d3d11_draw_t;

/* The engine's rectangle of the current target, into a staging buffer the
 * GPU fills; the sink gets the pixels once the frame is off the GPU, on the
 * main thread, never waited for. */
typedef void (*d3d11_capture_sink_t)(const unsigned char *pixels, unsigned width,
      unsigned height, enum dx11_format format, const char *name);
void d3d11_set_capture_sink(d3d11_capture_sink_t sink);
int  d3d11_capture(int x, int y, int w, int h, const char *name);

/* What R_CreateVertexProgramTurboShadowVolume would build from a surface,
 * built by compute instead.  This backend does not build them, which
 * d3d11_shadows_available() says; the shape is here because the engine side
 * names it. */
typedef struct d3d11_shadow_volume
{
   unsigned vertexBuffer;       /* the shadow cache: per vertex w 1, then w 0 */
   unsigned vertexOffset;       /* bytes */
   unsigned indexBuffer;        /* the surface's triangles */
   unsigned indexOffset;        /* bytes */
   unsigned numIndexes;
   unsigned silBuffer;          /* per sil edge v1 v2 p1 p2 */
   unsigned silOffset;          /* bytes */
   unsigned numSilEdges;
   unsigned planeBuffer;        /* the CPU's face planes, an idPlane per triangle */
   unsigned planeOffset;        /* bytes */
   unsigned cullPlanes;         /* bit i: cull against clipPlanes[i] */
   float lightOrigin[3];        /* facing's, in surface space */
   float clipPlanes[6][4];      /* the light frustum, in surface space */
   unsigned char shortIndexes;
   unsigned char dotOrder;      /* R_ShadowDotOrder */
} d3d11_shadow_volume_t;

unsigned d3d11_shadow_queue(const void *key, const d3d11_shadow_volume_t *volume);
unsigned d3d11_shadow_find(const void *key);

/* the composite: the scene image into the frame image with the given
 * program, its parms, and a LUT image when the program takes one */
void d3d11_set_composite(enum dx11_program program, const float parms[4][4], unsigned lut);

void d3d11_set_view(const d3d11_view_block_t *view);
void d3d11_draw(const d3d11_draw_t *draw);
/* a post pass's fullscreen triangle: no geometry, the block and the textures */
void d3d11_draw_fullscreen(const d3d11_draw_t *draw);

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
