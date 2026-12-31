/*
 * vk_internal: what the vk_backend units share - the device, its entry
 * points, memory, and the per-frame state.  Nothing outside vk/ includes
 * this.
 */
#ifndef VK_INTERNAL_H
#define VK_INTERNAL_H

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_vulkan.h"
#include "vk_thread.h"
#include "../../sys/libretro-common/include/retro_atomic.h"
#include "../range_alloc.h"
#include "../../framework/workpool.h"
/* In a build with more than one native renderer the vkb_ names belong to
 * the dispatcher (native_dispatch.c), which forwards to whichever backend
 * is up, and this backend's definitions step aside as vk_impl_.  It is done
 * here, by name, so that not one line of the backend differs between the
 * two kinds of build; where Vulkan is the only native renderer nothing is
 * renamed and the engine side calls these functions directly, as it always
 * has. */
#ifdef BOOM3_NATIVE_DISPATCH
#include "vk_impl_names.h"
#endif
#include "vk_backend.h"

/* --- the entry points, loaded through the frontend's proc addresses -------- */

#define VKB_INSTANCE_PROCS(X) \
   X(vkGetDeviceProcAddr) \
   X(vkGetPhysicalDeviceProperties) \
   X(vkGetPhysicalDeviceFeatures) \
   X(vkGetPhysicalDeviceMemoryProperties) \
   X(vkGetPhysicalDeviceQueueFamilyProperties) \
   X(vkGetPhysicalDeviceFormatProperties) \
   X(vkEnumerateDeviceExtensionProperties) \
   X(vkCreateDevice)

#define VKB_DEVICE_PROCS(X) \
   X(vkGetDeviceQueue) \
   X(vkDeviceWaitIdle) \
   X(vkQueueSubmit) \
   X(vkQueueWaitIdle) \
   X(vkAllocateMemory) \
   X(vkFreeMemory) \
   X(vkMapMemory) \
   X(vkUnmapMemory) \
   X(vkFlushMappedMemoryRanges) \
   X(vkCreateBuffer) \
   X(vkDestroyBuffer) \
   X(vkGetBufferMemoryRequirements) \
   X(vkBindBufferMemory) \
   X(vkCreateImage) \
   X(vkDestroyImage) \
   X(vkGetImageMemoryRequirements) \
   X(vkBindImageMemory) \
   X(vkCreateImageView) \
   X(vkDestroyImageView) \
   X(vkCreateSampler) \
   X(vkDestroySampler) \
   X(vkCreateShaderModule) \
   X(vkDestroyShaderModule) \
   X(vkCreatePipelineLayout) \
   X(vkDestroyPipelineLayout) \
   X(vkCreateGraphicsPipelines) \
   X(vkDestroyPipeline) \
   X(vkCreatePipelineCache) \
   X(vkDestroyPipelineCache) \
   X(vkGetPipelineCacheData) \
   X(vkMergePipelineCaches) \
   X(vkCreateRenderPass) \
   X(vkDestroyRenderPass) \
   X(vkCreateFramebuffer) \
   X(vkDestroyFramebuffer) \
   X(vkCreateDescriptorSetLayout) \
   X(vkDestroyDescriptorSetLayout) \
   X(vkCreateDescriptorPool) \
   X(vkDestroyDescriptorPool) \
   X(vkResetDescriptorPool) \
   X(vkAllocateDescriptorSets) \
   X(vkUpdateDescriptorSets) \
   X(vkCreateCommandPool) \
   X(vkDestroyCommandPool) \
   X(vkResetCommandPool) \
   X(vkAllocateCommandBuffers) \
   X(vkFreeCommandBuffers) \
   X(vkBeginCommandBuffer) \
   X(vkEndCommandBuffer) \
   X(vkCreateFence) \
   X(vkDestroyFence) \
   X(vkWaitForFences) \
   X(vkResetFences) \
   X(vkGetFenceStatus) \
   X(vkCreateSemaphore) \
   X(vkDestroySemaphore) \
   X(vkCmdPipelineBarrier) \
   X(vkCmdCopyBufferToImage) \
   X(vkCmdCopyImageToBuffer) \
   X(vkCmdCopyImage) \
   X(vkCmdCopyBuffer) \
   X(vkCmdBlitImage) \
   X(vkCmdBeginRenderPass) \
   X(vkCmdEndRenderPass) \
   X(vkCmdNextSubpass) \
   X(vkCmdBindPipeline) \
   X(vkCmdBindDescriptorSets) \
   X(vkCmdBindVertexBuffers) \
   X(vkCmdBindIndexBuffer) \
   X(vkCmdDrawIndexed) \
   X(vkCmdDraw) \
   X(vkCmdSetViewport) \
   X(vkCmdSetScissor) \
   X(vkCmdSetDepthBias) \
   X(vkCmdSetDepthBounds) \
   X(vkCmdSetStencilReference) \
   X(vkCmdSetStencilCompareMask) \
   X(vkCmdSetStencilWriteMask) \
   X(vkCmdClearAttachments) \
   X(vkCmdPushConstants) \
   X(vkCmdExecuteCommands) \
   X(vkCreateComputePipelines) \
   X(vkCmdDispatch) \
   X(vkCmdDrawIndexedIndirect)

typedef struct vkb_procs
{
#define VKB_DECLARE(name) PFN_##name name;
   VKB_INSTANCE_PROCS(VKB_DECLARE)
   VKB_DEVICE_PROCS(VKB_DECLARE)
#undef VKB_DECLARE
} vkb_procs_t;

extern vkb_procs_t vk;

/* --- the device ---------------------------------------------------------- */

#define VKB_FRAMES 3          /* frames in flight, the ring's segments */
#define VKB_MAX_IMAGES 4096
/* a sampler's anisotropy: none, 2, 4, 8, 16 */
#define VKB_ANISOTROPY_STEPS 5
#define VKB_MAX_STATIC_BUFFERS 64
#define VKB_STATIC_BUFFER_BYTES (16u * 1024u * 1024u)
/* a segment starts at a multiple of every vertex stride (base-vertex
 * draws) and of the block alignment: just under 32 MiB */
#define VKB_RING_SEGMENT_BYTES (8738u * 3840u)
#define VKB_STAGING_BYTES (32u * 1024u * 1024u)
#define VKB_DRAW_BLOCK_ALIGN 256
#define VKB_BLOCK_RANGE 1024          /* the largest block a program reads */
#define VKB_TARGET_POST 0x40          /* a pipeline key's target: a colour-only pass */
#define VKB_TARGET_INPLACE 0x80       /* a pipeline key's target: the frame image read and written in place */
#define VKB_TARGET_SIDE 0x20          /* targetKind: a side target (vkb_side_begin), drawn with the scene's passes */
#define VKB_BINDING_INPUT (2 + VKB_MAX_TEXTURE_UNITS)   /* the input attachment's descriptor binding */
#define VKB_MAX_TEXTURE_UNITS 6
#define VKB_PIPELINE_SLOTS 1024

/* The two threads that touch the backend, and what each owns.  The
 * main thread builds the frame and hands it to the render thread
 * (vk_thread.c); from then to the join the render thread owns the
 * frame's state and the tables it reads, and what the main thread does
 * meanwhile - a load's uploads, a destroy, a free - goes into the main
 * side's queues, handed over at the next frame (vkb_frame_handoff).
 * What the render thread queues or frees during its frame (a
 * cinematic's upload, an old target's memory) goes into the render
 * side's, drained by the main thread when the frame is joined.  Nothing
 * is shared while both run, so nothing is locked. */
enum vkb_side
{
   VKB_SIDE_MAIN = 0,
   VKB_SIDE_RENDER,
   VKB_SIDE_COUNT
};
enum vkb_side vkb_side(void);   /* the caller's */

/* a resource's piece of a memory block (vk_memory.c) */
typedef struct vkb_mem
{
   VkDeviceMemory memory;
   VkDeviceSize offset;
   VkDeviceSize size;
   unsigned short block;
   unsigned char valid;
} vkb_mem_t;

typedef struct vkb_image
{
   VkImage image;
   VkImageView view;
   vkb_mem_t mem;
   VkSampler sampler;
   unsigned width;
   unsigned height;
   unsigned char levels;
   unsigned char cube;
   unsigned char format;
   unsigned char target;       /* a render target: colour attachment, transfer dst */
   unsigned char layoutReady;  /* transitioned to shader read once */
   unsigned char used;
   VkFramebuffer framebuffer;  /* a target's, for the post passes or as a side target */
   unsigned sideDepth;         /* the depth image framebuffer has as a side target */
   unsigned char inTransfer;   /* during a flush: already moved to transfer */
   retro_atomic_int_t uploadPending; /* an upload queued for the next flush; both threads set and clear it */
   retro_atomic_int_t viewSerial;    /* names the view and its sampler: no other, before or after, has it */
} vkb_image_t;

/* an upload waiting for a command buffer: its bytes sit in the staging
 * arena */
typedef struct vkb_upload
{
   VkBuffer staging;
   VkDeviceSize stagingOffset;
   unsigned image;
   unsigned bytes;
   unsigned char level;
   unsigned char face;
} vkb_upload_t;

/* a side's queued image uploads */
typedef struct vkb_upload_set
{
   vkb_upload_t *uploads;
   unsigned count;
   unsigned capacity;
} vkb_upload_set_t;

typedef struct vkb_static_buffer
{
   VkBuffer buffer;
   vkb_mem_t mem;
   unsigned char *mapped;      /* when the device lets the CPU at it */
   range_alloc_t ranges;
   unsigned char indexes;
   unsigned char used;
} vkb_static_buffer_t;

/* a block freed while the GPU may still read it: given back after the
 * frames in flight */
typedef struct vkb_deferred_free
{
   unsigned buffer;
   unsigned offset;
   unsigned size;
   unsigned frame;
} vkb_deferred_free_t;

#define VKB_FRAME_CMDS 8          /* command buffers a frame may submit in turn */

/* a volume queued for the frame's build */
typedef struct vkb_shadow_job
{
   const void *key;
   vkb_shadow_volume_t volume;
   unsigned parmOffset;        /* in the ring: its parameters, then its two draws */
   unsigned silFirst;          /* in the slot's index buffer */
   unsigned capFirst;
   unsigned facingFirst;
} vkb_shadow_job_t;

/* a rectangle of the target copied into the frame's readback buffer,
 * read by the main thread when the frame is off the GPU */
#define VKB_MAX_CAPTURES 4
typedef struct vkb_capture
{
   VkBuffer buffer;             /* its own, host visible; freed once delivered */
   vkb_mem_t mem;
   unsigned char *mapped;
   unsigned width, height;
   unsigned char format;        /* enum vkb_format of the target */
   char name[256];
} vkb_capture_t;

/* The sets a slot has made for draws, found again by what they hold: a
 * scene samples the same textures frame after frame, and a set made once
 * is bound until the table is emptied.  A key is the images' serials, so
 * a set whose image has gone is never found; it stays in the pool until
 * then.  Open addressing; a set past VKB_SETS_KEPT_MAX is the frame's
 * own. */
#define VKB_SETS_MAX 16384        /* a slot's pool: kept, and a frame's own */
#define VKB_SETS_SLOTS 16384      /* a power of two */
#define VKB_SETS_KEPT_MAX 12288
#define VKB_SETS_KEPT_CLEAR 8192  /* more than this at a frame's start: emptied */
typedef struct vkb_set_entry
{
   VkDescriptorSet set;           /* null: the slot is empty */
   unsigned key[VKB_MAX_TEXTURE_UNITS + 1];   /* the units' serials, the input attachment's */
} vkb_set_entry_t;

typedef struct vkb_frame
{
   VkCommandPool pool;
   VkCommandBuffer cmds[VKB_FRAME_CMDS];
   unsigned numCmds;           /* allocated */
   unsigned cmdUsed;           /* taken this frame */
   VkFence fence;
   VkSemaphore done;           /* signalled when the frame's rendering is done */
   VkDescriptorPool descriptors;       /* the draws' sets */
   VkDescriptorPool shadowDescriptors; /* the shadow build's, made anew each frame */
   vkb_set_entry_t *sets;              /* VKB_SETS_SLOTS of them */
   unsigned setsMade;                  /* out of descriptors since it was reset */
   unsigned setsKept;
   unsigned shadowSetsMade;
   unsigned ringUsed;
   unsigned char submitted;
   /* the shadow volumes the frame builds, and where */
   /* what this frame copied out for the main thread */
   vkb_capture_t captures[VKB_MAX_CAPTURES];
   unsigned captureCount;
   vkb_shadow_job_t *shadowJobs;
   VkDescriptorSet *shadowSets; /* shadowCapacity of them, for the record */
   unsigned shadowCount;
   unsigned shadowCapacity;
   unsigned *shadowSlots;      /* open addressing on the key: a job number + 1, 0 empty */
   unsigned shadowSlotCount;   /* a power of two, at least twice the capacity */
   VkBuffer shadowIndexes;
   vkb_mem_t shadowIndexMem;
   VkDeviceSize shadowIndexBytes;
   VkBuffer shadowFacing;
   vkb_mem_t shadowFacingMem;
   VkDeviceSize shadowFacingBytes;
} vkb_frame_t;

typedef struct vkb_pipeline_key
{
   unsigned stateBits;
   unsigned char program;
   unsigned char layout;
   unsigned char cull;
   unsigned char stencil;
   unsigned char target;       /* the render pass's format set */
   unsigned char lineMode;
   unsigned char polygonOffset;
   unsigned char mirror;
   unsigned char depthBounds;  /* the depth bounds test, its bounds dynamic */
   unsigned char transmit;     /* vkb_draw_t's */
} vkb_pipeline_key_t;

/* Where a pipeline is.  Whoever moves a slot from WAITING to TAKEN makes
 * it: a thread of the work pool, the main thread, or the render side when
 * it comes to draw with one nobody has begun. */
#define VKB_PIPELINE_EMPTY   0
#define VKB_PIPELINE_WAITING 1
#define VKB_PIPELINE_TAKEN   2
#define VKB_PIPELINE_READY   3

typedef struct vkb_pipeline_slot
{
   workjob_t job;               /* first: a job's address is its slot's */
   retro_atomic_int_t state;
   vkb_pipeline_key_t key;
   VkPipeline pipeline;         /* once READY; null if the driver refused */
   VkPipeline drawn;            /* the render side's own, made when it had to
                                 * draw while a thread was making the other */
} vkb_pipeline_slot_t;

typedef struct vkb_render_target
{
   VkImage color;
   VkImageView colorView;
   vkb_mem_t colorMem;
   VkImage depth;
   VkImageView depthView;
   int colorSerial;            /* the views' viewSerial */
   int depthSerial;
   vkb_mem_t depthMem;
   VkFramebuffer framebuffer;
   VkRenderPass renderPass;
   VkFramebuffer inplaceFramebuffer;   /* a frame image's: the colour alone, read and written in place */
   unsigned width;
   unsigned height;
   unsigned char format;       /* enum vkb_format of the colour */
   unsigned char layoutReady;
   unsigned char depthReady;   /* the depth image left its undefined layout */
} vkb_target_t;

typedef struct vkb_state
{
   const struct retro_hw_render_interface_vulkan *iface;
   VkInstance instance;
   VkPhysicalDevice gpu;
   VkDevice device;
   VkQueue queue;
   unsigned queueFamily;
   VkPhysicalDeviceProperties properties;
   VkPhysicalDeviceMemoryProperties memoryProperties;
   VkPhysicalDeviceFeatures features;
   VkPipelineCache pipelineCache;
   VkPipelineLayout pipelineLayout;
   VkDescriptorSetLayout setLayout;
   VkShaderModule modules[VKB_PROGRAM_COUNT][2];
   VkRenderPass renderPass[VKB_FORMAT_COUNT];   /* by colour format */
   VkRenderPass postPass[VKB_FORMAT_COUNT];        /* colour only, for the post chain */
   VkRenderPass inplacePass[VKB_FORMAT_COUNT];     /* the frame image as input and colour attachment at once */
   VkRenderPass readDepthPass[VKB_FORMAT_COUNT];   /* renderPass with the depth-stencil read-only, sampled as it is tested */
   vkb_target_t postTarget;                     /* the post pass's target image, as a target */
   vkb_target_t sideTarget;                     /* the side pass's images, as a target */
   vkb_target_t *sideScene;                     /* the target the side passes left */
   unsigned sideColor, sideDepth;               /* their image ids */
   unsigned char sideSceneKind;
   unsigned postImage;
   VkSampler samplers[VKB_FILTER_COUNT][4][VKB_ANISOTROPY_STEPS];   /* filter, wrap, anisotropy */

   /* the frame images handed to the frontend, one per sync index */
   vkb_target_t frameImage[8];
   struct retro_vulkan_image frameInfo[8];
   unsigned frameWidth;
   unsigned frameHeight;
   unsigned char frameFormat;

   /* the scene target for HDR or supersampled frames */
   vkb_target_t scene;

   vkb_frame_t frames[VKB_FRAMES];
   unsigned frameIndex;         /* the slot the frame records into */
   unsigned allocIndex;         /* the slot the engine's front end writes into: the next frame's */
   retro_atomic_int_t frameCount; /* advanced by the render thread at the frame's end, read by the main thread's deferrals */
   unsigned syncIndex;          /* the frontend's, this frame */
   VkSemaphore unpresented;     /* handed to set_image, not yet shown: the next submit waits it */

   /* the ring: one host-visible buffer, VKB_FRAMES segments */
   VkBuffer ring;
   VkDeviceMemory ringMemory;
   unsigned char *ringMapped;
   unsigned ringCoherent;

   vkb_static_buffer_t statics[VKB_MAX_STATIC_BUFFERS];
   vkb_deferred_free_t *deferred;
   unsigned deferredCount;
   unsigned deferredCapacity;

   vkb_image_t images[VKB_MAX_IMAGES];
   unsigned whiteImage;         /* what an unbound unit samples */
   retro_atomic_int_t viewSerials; /* the last one given out */

   vkb_upload_set_t uploads[VKB_SIDE_COUNT];   /* by side; the main side's move to the render side at the handoff */
   unsigned ownerViolations;    /* a side touched what the other owned; meant to stay 0 */
   unsigned uploadSpills;       /* render side uploads the reserved staging could not take */

   /* the transfer submit between frames */
   VkCommandPool uploadPool;
   VkCommandBuffer uploadCmd;
   VkFence uploadFence;

   vkb_pipeline_slot_t pipelines[VKB_PIPELINE_SLOTS];
   unsigned pipelineMisses;      /* pipelines made on the draw path; meant to stay 0 */
   retro_atomic_int_t pipelineCount; /* slots given out */
   int warmAhead;                /* warming leaves the making to the work pool */

   /* the frame being recorded */
   VkCommandBuffer cmd;
   vkb_target_t *target;
   unsigned char targetKind;    /* enum vkb_target, VKB_TARGET_POST or VKB_TARGET_INPLACE */
   unsigned char depthReadOnly; /* the open pass is the target's read-only-depth one */
   vkb_target_t *sceneTarget;   /* where the frame's scene was drawn: the scene image, or the frame image itself */
   unsigned char frameComposited; /* the post chain drew the frame image */
   unsigned char inRenderPass;
   retro_atomic_int_t frameOpen; /* set and cleared by the render thread, read by the main thread's upload paths */
   unsigned char drawn;
   VkPipeline boundPipeline;
   VkDescriptorSet boundSet;
   unsigned boundImages[VKB_MAX_TEXTURE_UNITS];
   unsigned boundInput;          /* the set's input attachment image, 0 none */
   unsigned boundSamplers[VKB_MAX_TEXTURE_UNITS];
   unsigned boundVertexBuffer;
   unsigned boundIndexBuffer;
   unsigned boundIndexShort;
   unsigned viewOffset;         /* the view block's offset in the ring */
   unsigned stencilRef;
   unsigned stencilMask;
   float depthBias[2];
   int viewport[4];
   int scissor[4];
   float depthRange[2];

   /* the composite */
   unsigned char compositeProgram;
   float compositeParms[4][4];
   unsigned compositeLut;

   char deviceName[256];
   uint32_t apiVersion;        /* what the instance and device both offer, patch level dropped */
   unsigned char denormMode;   /* the shadow build's: 0 the driver's, 1 flushed, 2 preserved */
   unsigned char storeOpNone;  /* VK_ATTACHMENT_STORE_OP_NONE is enabled */
   VkDescriptorSetLayout shadowSetLayout;
   VkPipelineLayout shadowLayout;
   VkPipeline shadowCaps;
   VkPipeline shadowSil;
   unsigned char ready;
   unsigned char hasBC;
} vkb_state_t;

extern vkb_state_t vkb;

/* vk_device.c */
int  vkb_memory_type(unsigned bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid);
int  vkb_alloc_memory(const VkMemoryRequirements *req, VkMemoryPropertyFlags want,
      VkDeviceMemory *memory, void **mapped);

/* vk_memory.c */
int  vkb_memory_init(void);
void vkb_memory_shutdown(void);
int  vkb_mem_alloc(const VkMemoryRequirements *req, VkMemoryPropertyFlags want, int linear,
      vkb_mem_t *out, void **mapped);
void vkb_mem_free(const vkb_mem_t *m);
int  vkb_mem_coherent(const vkb_mem_t *m);
void vkb_mem_flush(const vkb_mem_t *m, VkDeviceSize offset, VkDeviceSize bytes);
/* the render thread's frees of blocks the main thread's allocator owns,
 * kept until the join; and a frame's end, both on the main thread */
void vkb_mem_drain(void);
/* the staging arenas, one a side; the main side's chunks handed over at
 * the handoff retire with that frame */
unsigned char *vkb_staging_alloc(enum vkb_side side, size_t bytes, VkBuffer *buffer, VkDeviceSize *offset);
void vkb_staging_flush_memory(enum vkb_side side);
void vkb_staging_retire(enum vkb_side side, int immediate);
void vkb_staging_frame_done(enum vkb_side side);
int  vkb_staging_should_flush(enum vkb_side side);
/* a chunk free for the render side's frame, made on the main thread */
void vkb_staging_reserve(void);
void vkb_transfer_now(void);

/* vk_image.c */
int vkb_view_serial(const vkb_image_t *im);
VkFormat vkb_vk_format(enum vkb_format format);
VkRenderPass vkb_post_render_pass(enum vkb_format colorFormat);
VkRenderPass vkb_inplace_render_pass(enum vkb_format colorFormat);
VkRenderPass vkb_read_depth_render_pass(enum vkb_format colorFormat);
int  vkb_image_post_framebuffer(unsigned image, VkFramebuffer *framebuffer, vkb_image_t **im);
/* the frame's captures handed to the sink; on the main thread, the
 * frame off the GPU */
void vkb_captures_deliver(vkb_frame_t *f);
void vkb_captures_release(vkb_frame_t *f);
int  vkb_image_side_framebuffer(unsigned color, unsigned depth, VkFramebuffer *framebuffer,
      vkb_image_t **colorOut, vkb_image_t **depthOut);
VkFormat vkb_depth_stencil_format(void);
int  vkb_images_init(void);
void vkb_images_shutdown(void);
void vkb_images_flush_uploads(VkCommandBuffer cmd, enum vkb_side side);
/* the main thread, between frames: the main side's uploads and graves to
 * the render side for the frame about to record, the graves of the frames
 * that are done released */
void vkb_images_handoff(void);
VkSampler vkb_sampler(enum vkb_filter filter, enum vkb_wrap wrap, int anisotropy, int mips);
int  vkb_target_create(vkb_target_t *t, unsigned width, unsigned height, enum vkb_format format,
      int frontend);
void vkb_target_destroy(vkb_target_t *t);
void vkb_target_view_info(const vkb_target_t *t, VkImageViewCreateInfo *info);
/* the image ids that wrap the scene target's colour and depth */
const vkb_image_t *vkb_image_get(unsigned image);

/* vk_buffer.c */
int  vkb_buffers_init(void);
void vkb_buffers_shutdown(void);
void vkb_buffers_handoff(void);
void vkb_buffers_flush(VkCommandBuffer cmd, enum vkb_side side);
int  vkb_buffers_pending(enum vkb_side side);
VkBuffer vkb_static_vk_buffer(unsigned buffer);

/* vk_device.c: the render pass on the current target */
void vkb_render_pass_begin(void);
void vkb_render_pass_end(void);
void vkb_depth_writable(void);

/* vk_draw.c */
/* around a copy out of the target: the pass closes and reopens with the
 * viewport and scissor kept */
void vkb_leave_render_pass(void);
void vkb_enter_render_pass(void);

/* vk_shadow.c */
int  vkb_shadows_init(void);
void vkb_shadows_shutdown(void);
void vkb_shadows_frame_reset(vkb_frame_t *f);
/* the frame's buffers sized for its volumes, on the main thread before the handoff */
void vkb_shadows_prepare(vkb_frame_t *f);
void vkb_shadows_record(VkCommandBuffer cmd);
void vkb_shadows_draw(const vkb_draw_t *draw);

/* vk_cache.c */
void vkb_cache_save(void);
void vkb_cache_quiet(void);

/* vk_pipeline.c */
int  vkb_pipelines_init(void);
/* no thread is making a pipeline, or will, once this returns */
void vkb_pipelines_quiet(void);
void vkb_pipelines_shutdown(void);
VkPipeline vkb_pipeline(const vkb_pipeline_key_t *key);
void vkb_pipeline_key_normalize(vkb_pipeline_key_t *key);
void vkb_pipeline_warm(const vkb_pipeline_key_t *key);
VkRenderPass vkb_render_pass(enum vkb_format colorFormat, int frontend);

#endif
