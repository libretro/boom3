/*
 * deko3d_internal: what the deko3d backend's own modules share.
 *
 * Nothing outside neo/renderer/deko3d includes this; the engine side sees
 * deko3d_backend.h alone.
 *
 * Written as C89 - declarations at the top of a block, no // - though
 * deko3d.h itself needs a C99 compiler, which devkitA64's is.  The
 * backend's own names are deko3d_ for its functions and dko_ / DKO_ for
 * everything else: dk, Dk and DK_ are deko3d's.
 */
#ifndef DEKO3D_INTERNAL_H
#define DEKO3D_INTERNAL_H

#include <stddef.h>

/* The Switch 2's drako3d keeps deko3d's API and names */
#ifdef __SWITCH2__
#include <drako3d.h>
#else
#include <deko3d.h>
#endif

#include <retro_atomic.h>

#include "deko3d_backend.h"

/* The library is the frontend's to link, and one built without its deko3d
 * driver has none: the core links all the same, and deko3d_start says no.
 * Every function of deko3d's that the backend calls is in this list, but
 * for DKO_HAVE_COMPUTE's. */
#define DKO_LIBRARY(F) \
   F(dkCmdBufAddMemory) \
   F(dkCmdBufBarrier) \
   F(dkCmdBufBindBlendStates) \
   F(dkCmdBufBindColorState) \
   F(dkCmdBufBindColorWriteState) \
   F(dkCmdBufBindDepthStencilState) \
   F(dkCmdBufBindIdxBuffer) \
   F(dkCmdBufBindImageDescriptorSet) \
   F(dkCmdBufBindRasterizerState) \
   F(dkCmdBufBindRenderTargets) \
   F(dkCmdBufBindSamplerDescriptorSet) \
   F(dkCmdBufBindShaders) \
   F(dkCmdBufBindStorageBuffers) \
   F(dkCmdBufBindTextures) \
   F(dkCmdBufBindUniformBuffers) \
   F(dkCmdBufBindVtxAttribState) \
   F(dkCmdBufBindVtxBufferState) \
   F(dkCmdBufBindVtxBuffers) \
   F(dkCmdBufClear) \
   F(dkCmdBufClearColor) \
   F(dkCmdBufClearDepthStencil) \
   F(dkCmdBufCopyBufferToImage) \
   F(dkCmdBufCopyImage) \
   F(dkCmdBufCopyImageToBuffer) \
   F(dkCmdBufCreate) \
   F(dkCmdBufDestroy) \
   F(dkCmdBufDraw) \
   F(dkCmdBufDrawIndexed) \
   F(dkCmdBufDrawIndexedIndirect) \
   F(dkCmdBufFinishList) \
   F(dkCmdBufSetDepthBias) \
   F(dkCmdBufSetDepthBounds) \
   F(dkCmdBufSetScissors) \
   F(dkCmdBufSetStencil) \
   F(dkCmdBufSetViewports) \
   F(dkFenceWait) \
   F(dkImageDescriptorInitialize) \
   F(dkImageInitialize) \
   F(dkImageLayoutGetAlignment) \
   F(dkImageLayoutGetSize) \
   F(dkImageLayoutInitialize) \
   F(dkMemBlockCreate) \
   F(dkMemBlockDestroy) \
   F(dkMemBlockGetCpuAddr) \
   F(dkMemBlockGetGpuAddr) \
   F(dkQueueCreate) \
   F(dkQueueDestroy) \
   F(dkQueueFlush) \
   F(dkQueueSignalFence) \
   F(dkQueueSubmitCommands) \
   F(dkQueueWaitIdle) \
   F(dkSamplerDescriptorInitialize) \
   F(dkShaderInitialize) \
   F(dkShaderIsValid)

#pragma weak dkCmdBufAddMemory
#pragma weak dkCmdBufBarrier
#pragma weak dkCmdBufBindBlendStates
#pragma weak dkCmdBufBindColorState
#pragma weak dkCmdBufBindColorWriteState
#pragma weak dkCmdBufBindDepthStencilState
#pragma weak dkCmdBufBindIdxBuffer
#pragma weak dkCmdBufBindImageDescriptorSet
#pragma weak dkCmdBufBindRasterizerState
#pragma weak dkCmdBufBindRenderTargets
#pragma weak dkCmdBufBindSamplerDescriptorSet
#pragma weak dkCmdBufBindShaders
#pragma weak dkCmdBufBindStorageBuffers
#pragma weak dkCmdBufBindTextures
#pragma weak dkCmdBufBindUniformBuffers
#pragma weak dkCmdBufBindVtxAttribState
#pragma weak dkCmdBufBindVtxBufferState
#pragma weak dkCmdBufBindVtxBuffers
#pragma weak dkCmdBufClear
#pragma weak dkCmdBufClearColor
#pragma weak dkCmdBufClearDepthStencil
#pragma weak dkCmdBufCopyBufferToImage
#pragma weak dkCmdBufCopyImage
#pragma weak dkCmdBufCopyImageToBuffer
#pragma weak dkCmdBufCreate
#pragma weak dkCmdBufDestroy
#pragma weak dkCmdBufDispatchCompute
#pragma weak dkCmdBufDraw
#pragma weak dkCmdBufDrawIndexed
#pragma weak dkCmdBufDrawIndexedIndirect
#pragma weak dkCmdBufFinishList
#pragma weak dkCmdBufSetDepthBias
#pragma weak dkCmdBufSetDepthBounds
#pragma weak dkCmdBufSetScissors
#pragma weak dkCmdBufSetStencil
#pragma weak dkCmdBufSetViewports
#pragma weak dkFenceWait
#pragma weak dkImageDescriptorInitialize
#pragma weak dkImageInitialize
#pragma weak dkImageLayoutGetAlignment
#pragma weak dkImageLayoutGetSize
#pragma weak dkImageLayoutInitialize
#pragma weak dkMemBlockCreate
#pragma weak dkMemBlockDestroy
#pragma weak dkMemBlockGetCpuAddr
#pragma weak dkMemBlockGetGpuAddr
#pragma weak dkQueueCreate
#pragma weak dkQueueDestroy
#pragma weak dkQueueFlush
#pragma weak dkQueueSignalFence
#pragma weak dkQueueSubmitCommands
#pragma weak dkQueueWaitIdle
#pragma weak dkSamplerDescriptorInitialize
#pragma weak dkShaderInitialize
#pragma weak dkShaderIsValid

/* A frontend that links deko3d as an archive has the parts of it that it
 * calls itself, and compute may not be among them: the engine builds the
 * shadow volumes on the CPU then. */
#define DKO_HAVE_COMPUTE (dkCmdBufDispatchCompute != NULL)

/* frames in flight: each has a ring its data and its commands are written
 * into */
#define DKO_FRAMES 3
/* the frontend's sync indices: one present image each */
#define DKO_MAX_SYNC 8

#define DKO_MAX_IMAGES 4096
#define DKO_MAX_SAMPLERS 64
#define DKO_MAX_STATIC_BUFFERS 64
#define DKO_STATIC_BUFFER_BYTES (16u * 1024u * 1024u)
/* What one frame is written into: the vertexes and indexes the front end
 * streams, the constant blocks, and the frame's command memory, which
 * deko3d takes from the application rather than keeping itself. */
#define DKO_RING_BYTES (40u * 1024u * 1024u)
/* the largest block a program reads; a block is bound this long at most,
 * so this much is kept in hand at the end of the ring */
#define DKO_BLOCK_RANGE 1024u
#define DKO_BLOCK_ALIGN 256u          /* DK_UNIFORM_BUF_ALIGNMENT */
/* the queue's own command memory, and the compute jobs it keeps */
#define DKO_QUEUE_CMD_BYTES (2u * 1024u * 1024u)
#define DKO_QUEUE_JOBS 1024u
/* command memory is handed to the command buffer a run at a time */
#define DKO_CMD_CHUNK (256u * 1024u)

/* deko3d (0.5.0 and before) keeps what a command buffer's lists are made of
 * in runs of 1 KB with room for 62 pieces, and dkCmdBufClear loses all of
 * them but the last. A frame with more pieces than this goes on in a list of
 * its own (deko3d_pieces). */
#define DKO_LIST_PIECES 48u
#define DKO_LIST_CHUNK  (32u * 1024u)

/* The sampled images a program takes: image[6] at bindings 2..7, and the
 * in-place pass's own target at 8, where the shaders read what is an input
 * attachment under Vulkan. */
#define DKO_MAX_TEXTURES  6
#define DKO_TEXTURE_UNITS 7
#define DKO_BINDING0      2

/* How an engine format is stored and read: deko3d has a swizzle in the
 * view, as Vulkan has, so nothing is widened on upload. */
typedef struct dko_format
{
   DkImageFormat  format;
   unsigned char  swizzle[4];   /* DkImageSwizzle */
   unsigned char  texelBytes;   /* a texel, or a 4x4 block */
   unsigned char  block;        /* block compressed */
} dko_format_t;

typedef struct dko_image
{
   DkImage       image;
   unsigned      width;
   unsigned      height;
   int           levels;
   unsigned      pool;          /* where its memory is, for giving it back */
   unsigned      offset;
   unsigned      bytes;
   unsigned char cube;
   unsigned char format;        /* enum vkb_format */
   unsigned char target;        /* made by deko3d_image_create_target */
   unsigned char used;
   unsigned char sampler;       /* index into the sampler set */
} dko_image_t;

/* One frame in flight. */
typedef struct dko_frame_slot
{
   DkMemBlock         ring;
   unsigned char     *ringMap;
   DkGpuAddr          ringAddr;
   retro_atomic_int_t ringUsed;   /* both sides take from one ring when no other slot is free */
   DkFence            fence;      /* signalled after the last frame recorded from this slot */
   unsigned           serial;     /* that frame's number */
   unsigned char      inFlight;   /* the fence has been signalled on the queue and not yet seen passed */
} dko_frame_slot_t;

typedef struct dko_state
{
   DkDevice           device;
   DkQueue            queue;       /* the core's own */
   const struct retro_hw_render_interface_deko3d *iface;

   DkCmdBuf           cmd;         /* the frame's */

   dko_frame_slot_t   frames[DKO_FRAMES];
   unsigned           allocIndex;  /* the slot the front end writes */
   unsigned           frameIndex;  /* the slot the frame records from */
   unsigned           serialNext;  /* the number of the next frame to reach the queue */
   unsigned           serialDone;  /* the newest frame the queue is known to be past */

   /* one image descriptor per image id and one sampler descriptor per
    * cached sampler: a texture is named to a shader by the two numbers */
   DkMemBlock           descriptors;
   DkImageDescriptor   *imageSet;
   DkSamplerDescriptor *samplerSet;
   DkGpuAddr            imageSetAddr;
   DkGpuAddr            samplerSetAddr;

   char               deviceName[64];
   unsigned           ownerViolations;
   unsigned           stagingSpills;
   unsigned           slotsShared;   /* handoffs that found no free slot */
   unsigned           ringOverflows;

   unsigned           syncIndex;     /* read on the main thread at the handoff */
   unsigned           frameWidth;
   unsigned           frameHeight;
   unsigned           pieces;        /* of the command buffer's lists, since it was cleared */
   unsigned char      drawn;         /* draws or dispatches since the engines last waited for each other */
   unsigned char      copied;        /* copies since then */
   unsigned char      frameOpen;     /* between begin and end: the command buffer is recording */
   unsigned char      ready;
} dko_state_t;

extern dko_state_t dko;

/* --- the modules' init and teardown, in the order deko3d_start runs them - */
int  deko3d_images_init(void);
void deko3d_images_shutdown(void);
int  deko3d_buffers_init(void);
void deko3d_buffers_shutdown(void);
int  deko3d_states_init(void);
void deko3d_states_shutdown(void);
int  deko3d_targets_init(void);
void deko3d_targets_shutdown(void);
int  deko3d_frames_init(void);
void deko3d_frames_shutdown(void);
int  deko3d_draws_init(void);
void deko3d_draws_shutdown(void);

/* --- device ------------------------------------------------------------- */
const dko_format_t *deko3d_format(enum vkb_format format);
/* a block of memory the CPU writes and the GPU reads, mapped for its life */
DkMemBlock deko3d_memory(unsigned bytes, unsigned flags, unsigned char **map, DkGpuAddr *addr);
void deko3d_memory_free(DkMemBlock block);
/* whether the queue is past a fence, asked without waiting */
int  deko3d_fence_passed(DkFence *fence);
/* looks at the frame slots' fences and moves serialDone on */
void deko3d_frames_poll(void);
/* whether the caller is the side that may record and submit now */
int  deko3d_owner(void);

/* --- images ------------------------------------------------------------- */
dko_image_t *deko3d_image_get(unsigned id);
/* a target with usage flags beyond a render target's: the present images */
unsigned deko3d_image_create_target_flags(unsigned width, unsigned height,
      enum vkb_format format, unsigned flags);
/* the uploads recorded between frames go onto the queue; called as a
 * frame begins, ahead of its own commands */
void deko3d_uploads_flush(void);
/* a view of a whole image, as a render target or a copy's end takes it */
void deko3d_image_view(DkImageView *view, const dko_image_t *im);

/* --- buffers ------------------------------------------------------------ */
/* a draw's buffer number as a GPU address; 0 is the frame's ring */
DkGpuAddr deko3d_buffer_addr(unsigned buffer, unsigned *bytes);
void *deko3d_block_alloc(size_t bytes, DkGpuAddr *addr);
/* the command buffer's request for more command memory: a run of the
 * frame's ring */
void deko3d_cmd_more(void *userData, DkCmdBuf cmdbuf, size_t minReqSize);

/* --- state -------------------------------------------------------------- */
/* everything a draw's state bits ask of the pipeline, set where it differs
 * from what the command buffer already has */
int  deko3d_state_apply(const vkb_draw_t *draw, int haveDepth);
/* a new frame's command buffer: nothing is assumed set on it */
void deko3d_state_reset(void);
int  deko3d_program_fullscreen(unsigned program);
/* the shadow volume builds' two compute shaders: the caps', the sil's */
const DkShader *deko3d_shadow_shader(int sil);

/* --- frame and targets -------------------------------------------------- */
/* room for that many more pieces of the frame's list: a full barrier and an
 * indirect draw are two each, and so is every buffer bound for a dispatch
 * one, the dispatch another */
void            deko3d_pieces(unsigned count);
/* The copy and 2D engines run beside the 3D engine, and only a full barrier
 * has one wait for the other: before a copy, for the draws; before a draw or
 * a fence, for the copies. */
void            deko3d_copy_begin(void);
void            deko3d_copies_wait(void);
unsigned        deko3d_frame_image_id(void);
unsigned        deko3d_frame_depth_id(void);
enum vkb_format deko3d_frame_engine_format(void);
void            deko3d_frame_extent(unsigned *width, unsigned *height);
void            deko3d_frame_target_extent(unsigned width, unsigned height);
int  deko3d_target_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat);
void deko3d_target_end_frame(void);
/* whether the open pass has a depth image */
int  deko3d_target_has_depth(void);
/* what an in-place pass reads in place of an input attachment, or 0 */
unsigned deko3d_inplace_source(void);
/* a draw is about to write depth or stencil: the pass's depth is no longer
 * being sampled */
void deko3d_target_depth_writable(void);
/* captures the queue has filled go to the sink: at the handoff */
void deko3d_captures_deliver(void);

/* --- draw --------------------------------------------------------------- */
void deko3d_draw_reset(void);

/* --- shadow volumes ------------------------------------------------------ */
void deko3d_shadows_shutdown(void);
/* the volumes queued since the last one are the next frame's */
void deko3d_shadows_handoff(void);
/* the frame's volumes are built, at the head of its commands */
void deko3d_shadows_record(void);
void deko3d_shadows_draw(const vkb_draw_t *draw);

#endif
