/*
 * metal_internal: what the Metal backend's own modules share.
 *
 * Nothing outside neo/renderer/metal includes this; the engine side sees
 * metal_backend.h alone.
 *
 * Metal is reached through the Objective-C runtime: objc_msgSend goes on
 * to the method with the arguments as they are, so it is always called as
 * what the method is (MTL_CALL), never as what it is declared.  No message
 * here returns a structure, which is what would make the call differ from
 * one machine to the next.  What a message hands out without a reference
 * is autoreleased, so every entry that can meet such an object has a pool
 * around it, and what has to outlive the entry is retained.
 *
 * The backend's own names are metal_ for its functions and mtl_ / MTL_ for
 * everything else.
 *
 * C89: declarations at the top of a block, no // and no long long.
 */
#ifndef METAL_INTERNAL_H
#define METAL_INTERNAL_H

#include <stddef.h>

#include <TargetConditionals.h>
#include <objc/message.h>
#include <objc/runtime.h>

#include <retro_atomic.h>

#include "metal_backend.h"

typedef unsigned long mtl_uint;   /* NSUInteger */

/* --- messages ----------------------------------------------------------- */

/* objc_msgSend, through a pointer: a compiler that knows the function by
 * its declaration takes a call of it as anything else for a mistake */
extern void (*metal_message)(void);
#define MTL_CALL(ret, params)  ((ret (*) params)metal_message)
#define MTL_SEL(name)          sel_registerName(name)

id   metal_send(id object, const char *name);
id   metal_send_id(id object, const char *name, id value);
id   metal_send_uint(id object, const char *name, mtl_uint value);
mtl_uint metal_get_uint(id object, const char *name);
void metal_set_uint(id object, const char *name, mtl_uint value);
void metal_set_bool(id object, const char *name, int value);
void metal_set_id(id object, const char *name, id value);
int  metal_responds(id object, const char *name);
/* the caller's to release */
id   metal_new(const char *className);
id   metal_retain(id object);
void metal_release(id *object);
id   metal_pool_new(void);
void metal_pool_drain(id pool);
void metal_log_error(const char *what, id error);
/* to the log the core set (metal_set_log) */
void metal_log(const char *fmt, ...);

/* --- from Metal's headers ------------------------------------------------ */

#define MTL_FORMAT_INVALID        0
#define MTL_FORMAT_RGBA8          70
#define MTL_FORMAT_BGRA8          80
#define MTL_FORMAT_RGB10A2        90
#define MTL_FORMAT_RG32F          105
#define MTL_FORMAT_RGBA16         110
#define MTL_FORMAT_RGBA16F        115
#define MTL_FORMAT_RGBA32F        125
#define MTL_FORMAT_BC1            130
#define MTL_FORMAT_BC2            132
#define MTL_FORMAT_BC3            134
#define MTL_FORMAT_BC7            152
#define MTL_FORMAT_DEPTH_STENCIL  260    /* Depth32Float_Stencil8 */

#define MTL_TEXTURE_2D            2
#define MTL_TEXTURE_CUBE          5
#define MTL_STORAGE_SHARED        0
#define MTL_STORAGE_PRIVATE       2
#define MTL_RESOURCE_STORAGE(m)   ((mtl_uint)(m) << 4)
#define MTL_USAGE_SHADER_READ     1
#define MTL_USAGE_RENDER_TARGET   4

#define MTL_VERTEX_UCHAR4_NORM    9
#define MTL_VERTEX_FLOAT2         29
#define MTL_VERTEX_FLOAT3         30
#define MTL_VERTEX_FLOAT4         31

#define MTL_BLEND_ZERO            0
#define MTL_BLEND_ONE             1
#define MTL_BLEND_SRC_COLOR       2
#define MTL_BLEND_INV_SRC_COLOR   3
#define MTL_BLEND_SRC_ALPHA       4
#define MTL_BLEND_INV_SRC_ALPHA   5
#define MTL_BLEND_DST_COLOR       6
#define MTL_BLEND_INV_DST_COLOR   7
#define MTL_BLEND_DST_ALPHA       8
#define MTL_BLEND_INV_DST_ALPHA   9
#define MTL_BLEND_SRC_ALPHA_SAT   10

#define MTL_WRITE_ALPHA           1
#define MTL_WRITE_BLUE            2
#define MTL_WRITE_GREEN           4
#define MTL_WRITE_RED             8

#define MTL_COMPARE_EQUAL         2
#define MTL_COMPARE_LESS_EQUAL    3
#define MTL_COMPARE_NOT_EQUAL     5
#define MTL_COMPARE_GREATER_EQUAL 6
#define MTL_COMPARE_ALWAYS        7

#define MTL_STENCIL_KEEP          0
#define MTL_STENCIL_REPLACE       2
#define MTL_STENCIL_INCR_CLAMP    3
#define MTL_STENCIL_DECR_CLAMP    4

#define MTL_FILTER_NEAREST        0
#define MTL_FILTER_LINEAR         1
#define MTL_MIP_NONE              0
#define MTL_MIP_NEAREST           1
#define MTL_MIP_LINEAR            2
#define MTL_ADDRESS_CLAMP         0
#define MTL_ADDRESS_REPEAT        2
#define MTL_ADDRESS_CLAMP_ZERO    4
#define MTL_ADDRESS_CLAMP_BORDER  5
#define MTL_BORDER_TRANSPARENT    0
#define MTL_BORDER_OPAQUE_BLACK   1

#define MTL_PRIMITIVE_TRIANGLE    3
#define MTL_INDEX_UINT16          0
#define MTL_INDEX_UINT32          1
#define MTL_LOAD_DONT_CARE        0
#define MTL_LOAD_LOAD             1
#define MTL_LOAD_CLEAR            2
#define MTL_STORE_DONT_CARE       0
#define MTL_STORE_STORE           1
#define MTL_STORE_UNKNOWN         4
#define MTL_CULL_NONE             0
#define MTL_CULL_FRONT            1
#define MTL_CULL_BACK             2
#define MTL_WINDING_CCW           1
#define MTL_FILL_FILL             0
#define MTL_FILL_LINES            1
#define MTL_STATUS_COMPLETED      4

typedef struct { mtl_uint width, height, depth; } mtl_size_t;
typedef struct { mtl_uint x, y, z; } mtl_origin_t;
typedef struct { mtl_uint x, y, width, height; } mtl_rect_t;      /* MTLScissorRect */
typedef struct { double red, green, blue, alpha; } mtl_color_t;
typedef struct { double x, y, width, height, znear, zfar; } mtl_viewport_t;

/* --- sizes --------------------------------------------------------------- */

/* frames in flight: each has a ring its data is written into */
#define MTL_FRAMES 3
/* the frontend's sync indices: a frame image each, and a second one each
 * once the display transform has run in place */
#define MTL_MAX_SYNC 8
#define MTL_MAX_IMAGES 4096
#define MTL_MAX_SAMPLERS 64
#define MTL_MAX_STATIC_BUFFERS 64
#define MTL_STATIC_BUFFER_BYTES (16u * 1024u * 1024u)
/* What one frame is written into: the vertexes and indexes the front end
 * streams and the constant blocks.  The other backends' figure. */
#define MTL_RING_BYTES (40u * 1024u * 1024u)
/* the largest block a function reads; a block is bound that far at most,
 * so this much is kept in hand at the end of the ring */
#define MTL_BLOCK_RANGE 1024u
/* where a buffer may be bound from for a function's block, on every
 * system: a Mac's GPUs ask the most */
#define MTL_BLOCK_ALIGN 256u

/* where the shaders have their resources (tools/metal_shaders/gen_air.py) */
#define MTL_BUFFER_VERTEXES 0
#define MTL_BUFFER_VIEW     1
#define MTL_BUFFER_DRAW     2
#define MTL_TEXTURE0        2     /* draw->image[0..5] at 2..7 */
#define MTL_MAX_TEXTURES    6
#define MTL_TEXTURE_INPUT   8     /* what the in-place pass reads */
#define MTL_TEXTURE_UNITS   7

/* the two sides that may be at the backend at one time: the thread that
 * runs the core, and the render thread while it records a frame */
#define MTL_SIDE_MAIN   0
#define MTL_SIDE_RENDER 1
#define MTL_SIDES       2

typedef struct mtl_format
{
   unsigned short format;       /* Metal's */
   unsigned char  srcBytes;     /* a texel, or a 4x4 block, as the engine hands it over */
   unsigned char  texelBytes;   /* as stored */
   unsigned char  block;        /* block compressed */
   unsigned char  expand;       /* enum mtl_expand */
} mtl_format_t;

/* How the texels are rearranged on upload.  The Vulkan backend stores
 * these three narrow and reads them through a view's swizzle, which Metal
 * has only from macOS 10.15 and iOS 13 on: so they are stored as the four
 * channels the shaders see, as the Direct3D 11 backend stores them. */
enum mtl_expand
{
   MTL_EXPAND_NONE = 0,
   MTL_EXPAND_A8,     /* a -> (1, 1, 1, a) */
   MTL_EXPAND_I16,    /* i -> (i, i, i, i) */
   MTL_EXPAND_LA16    /* (l, a) -> (l, l, l, a) */
};

typedef struct mtl_image
{
   id            tex;
   id            sampler;       /* the sampler cache's */
   unsigned      width;
   unsigned      height;
   int           levels;
   retro_atomic_int_t taken;    /* the slot is someone's: claimed with a fetch-or */
   unsigned char cube;
   unsigned char format;        /* enum vkb_format */
   unsigned char target;        /* made by metal_image_create_target */
   unsigned char live;          /* all of the above is there to be read */
} mtl_image_t;

/* One frame in flight. */
typedef struct mtl_frame_slot
{
   id                 ring;
   unsigned char     *ringMap;
   retro_atomic_int_t ringUsed;   /* both sides take from one ring when no other slot is free */
   id                 flown;      /* the last command buffer recorded from this slot, kept */
   unsigned           serial;     /* that frame's number */
   unsigned char      inFlight;   /* it was committed and has not been seen completed */
} mtl_frame_slot_t;

/* the messages every draw sends, looked up once */
typedef struct mtl_selectors
{
   SEL setPipeline, setDepthStencil, setViewport, setScissor;
   SEL setVertexBuffer, setVertexOffset, setFragmentBuffer, setFragmentOffset;
   SEL setFragmentTexture, setFragmentSampler;
   SEL setCull, setFill, setDepthBias, setStencilRef;
   SEL drawIndexed, draw, status;
} mtl_selectors_t;

typedef struct mtl_state
{
   const struct retro_hw_render_interface_metal *iface;
   id                 device;      /* the frontend's */
   id                 queue;       /* the frontend's: frames are drawn on it */
   mtl_selectors_t    sel;
   id                 cmd;         /* the frame's command buffer, kept */
   id                 enc;         /* the open pass's encoder, kept */
   mtl_frame_slot_t   frames[MTL_FRAMES];
   unsigned           allocIndex;  /* the slot the front end writes */
   unsigned           frameIndex;  /* the slot the frame records from */
   unsigned           serialNext;  /* the number of the next frame to be committed */
   unsigned           serialDone;  /* the newest frame the GPU is known to be past */
   unsigned           syncIndex;   /* read on the main thread at the handoff */
   unsigned           viewOffset;  /* the view's block in the frame's ring */
   unsigned char      haveView;    /* this frame has had one */
   char               deviceName[128];
   unsigned           frameWidth;
   unsigned           frameHeight;
   unsigned           depthBoundsDropped;
   unsigned           gpuShadowsDropped;
   unsigned           ownerViolations;
   unsigned           uploadSpills;
   unsigned           slotsShared;
   unsigned           ringOverflows;
   unsigned           passes;
   unsigned           passLoads;
   unsigned char      hasBC;
   unsigned char      hasBC7;
   unsigned char      hasBorder;   /* a sampler's border colour can be set */
   unsigned char      lateStore;   /* an encoder takes its store actions when it ends */
   unsigned char      frameOpen;   /* between begin and end */
   unsigned char      ready;
} mtl_state_t;

extern mtl_state_t mtl;

/* --- the modules' init and teardown, in the order metal_start runs them - */
int  metal_images_init(void);
void metal_images_shutdown(void);
int  metal_buffers_init(void);
void metal_buffers_shutdown(void);
int  metal_states_init(void);
void metal_states_shutdown(void);
int  metal_targets_init(void);
void metal_targets_shutdown(void);
int  metal_frames_init(void);
int  metal_frames_restarted(void);
void metal_frames_shutdown(void);
int  metal_draws_init(void);
void metal_draws_shutdown(void);

/* --- device ------------------------------------------------------------- */
const mtl_format_t *metal_format(enum vkb_format format);
/* which of the two sides the caller is */
int  metal_side(void);
/* whether the caller is the side that may record the frame now */
int  metal_owner(void);
/* whether a command buffer has run, asked and never waited for */
int  metal_completed(id commandBuffer);
/* looks at the frame slots' command buffers and moves serialDone on */
void metal_frames_poll(void);
id   metal_buffer_new(mtl_uint bytes, mtl_uint storage);

/* --- images ------------------------------------------------------------- */
mtl_image_t *metal_image_get(unsigned image);
/* The uploads the calling side has staged go to the queue in a command
 * buffer of their own, ahead of whatever is committed after. */
void metal_uploads_flush(void);
/* at the handoff, with the render thread idle: the images the main thread
 * let go of while a frame was recorded, and the staging that has been read */
void metal_images_handoff(void);
/* something to bind where a draw names no image, of the kind the function
 * asks for: Metal draws nothing with a texture missing */
id   metal_image_none(int cube);
id   metal_sampler_none(void);

/* --- buffers ------------------------------------------------------------ */
/* a draw's buffer number as the buffer it is; 0 is the frame's ring */
id    metal_buffer(unsigned buffer);
void *metal_block_alloc(size_t bytes, unsigned *offset);

/* --- state -------------------------------------------------------------- */
/* Everything a draw's state asks of the encoder, set where it differs
 * from what the encoder has.  format is the pass's colour image's. */
int  metal_state_apply(const vkb_draw_t *draw, int haveDepth, enum vkb_format format);
/* a new encoder: nothing is assumed set on it */
void metal_state_reset(void);
int  metal_program_fullscreen(unsigned program);
/* whether a program's function reads a cube at this unit */
int  metal_program_cube(unsigned program, unsigned unit);
/* whether one draw of the program, unblended, writes every pixel it covers */
int  metal_program_covers(unsigned program);
/* the state for a clear that is drawn: the colour written or not, the
 * depth, the stencil */
int  metal_state_clear(int color, int depth, int stencil, int haveDepth, enum vkb_format format);

/* --- the frame and its passes -------------------------------------------- */
unsigned        metal_frame_image_id(void);
unsigned        metal_frame_depth_id(void);
enum vkb_format metal_frame_engine_format(void);
void            metal_frame_extent(unsigned *width, unsigned *height);
/* The frame image is another one from here on: the one the in-place pass
 * writes while it reads what was the frame image until now, which is
 * returned.  0 when there is none to move to. */
unsigned        metal_frame_image_swap(void);

/* A pass on a colour image and a depth image (0 for none), with the
 * viewport and the scissor on all of them.  The pass before it ends; this
 * one opens when something is drawn into it. */
void metal_pass_target(unsigned color, unsigned depth, unsigned width, unsigned height);
/* The open pass's encoder, opened now if it was not.  covers: the draw
 * that asks writes every pixel of the target, so what the colour image
 * held need not be loaded. */
id   metal_pass_encoder(int covers);
/* Ends the encoder, if one is open, with everything stored: for a copy
 * between the pass's draws.  The pass goes on with what it had. */
void metal_pass_break(void);
/* the same and for good: nothing more is drawn into these images in this
 * frame's pass, and a depth image's content is not kept */
void metal_pass_end(int keepDepth);
/* whether the scissor is the whole of the open target, and has any size */
int  metal_scissor_whole(void);
int  metal_scissor_empty(void);

int  metal_target_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat);
void metal_target_end_frame(void);
/* the open pass's images */
unsigned metal_target_color(void);
unsigned metal_target_depth(void);
/* what an in-place pass reads in place of an input attachment, or 0 */
unsigned metal_inplace_source(void);
/* captures the GPU has filled go to the sink: at the handoff */
void metal_captures_deliver(void);

/* --- draw --------------------------------------------------------------- */
/* a new encoder: nothing is assumed bound on it */
void metal_draw_reset(void);

#endif
