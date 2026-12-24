/*
 * deko3d_device: the device the frontend lends, and what the backend makes
 * on it for itself.
 *
 * libretro_deko3d.h hands over a DkDevice and nothing else: the queue is
 * the core's own, and so is every block of memory.  This file makes the
 * queue, the frame's command buffer and the descriptor sets, and answers
 * what the engine asks of the device.
 *
 * The device's conventions are the frontend's, fixed when it made the
 * device, and deko3d has no call that reads them back: depth from zero to
 * one, clip space's Y pointing up, and the image's origin at the lower left
 * on the Switch, at the upper left on the Switch 2.  The backend draws as
 * the Direct3D ones do, the top row first: what the lower left takes for
 * that is in deko3d_state.c.
 */
#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#include "deko3d_internal.h"
#include "../vk/vk_thread.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_deko3d.h"

dko_state_t dko;

/* every block there can be: the image pools and the static buffers take
 * most of them */
#define DKO_MAX_BLOCKS 256

static struct
{
   DkMemBlock block;
   void      *storage;
} dko_blocks[DKO_MAX_BLOCKS];

/*
================
The image formats

A8, I16 and LA16 are stored as narrow as the engine hands them over and
read through the view's swizzle, as the Vulkan backend reads them:
(1, 1, 1, a), (i, i, i, i) and (l, l, l, a).
================
*/
#define DKO_RGBA { DkImageSwizzle_Red, DkImageSwizzle_Green, DkImageSwizzle_Blue, DkImageSwizzle_Alpha }

static const dko_format_t dko_formats[VKB_FORMAT_COUNT] =
{
   /* RGBA8    */ { DkImageFormat_RGBA8_Unorm,     DKO_RGBA,  4, 0 },
   /* BGRA8    */ { DkImageFormat_BGRA8_Unorm,     DKO_RGBA,  4, 0 },
   /* A8       */ { DkImageFormat_R8_Unorm,
                    { DkImageSwizzle_One, DkImageSwizzle_One, DkImageSwizzle_One, DkImageSwizzle_Red }, 1, 0 },
   /* I16      */ { DkImageFormat_R16_Unorm,
                    { DkImageSwizzle_Red, DkImageSwizzle_Red, DkImageSwizzle_Red, DkImageSwizzle_Red }, 2, 0 },
   /* LA16     */ { DkImageFormat_RG16_Unorm,
                    { DkImageSwizzle_Red, DkImageSwizzle_Red, DkImageSwizzle_Red, DkImageSwizzle_Green }, 4, 0 },
   /* BC1      */ { DkImageFormat_RGBA_BC1,        DKO_RGBA,  8, 1 },
   /* BC2      */ { DkImageFormat_RGBA_BC2,        DKO_RGBA, 16, 1 },
   /* BC3      */ { DkImageFormat_RGBA_BC3,        DKO_RGBA, 16, 1 },
   /* BC7      */ { DkImageFormat_RGBA_BC7_Unorm,  DKO_RGBA, 16, 1 },
   /* RGBA16F  */ { DkImageFormat_RGBA16_Float,    DKO_RGBA,  8, 0 },
   /* RGB10A2  */ { DkImageFormat_RGB10A2_Unorm,   DKO_RGBA,  4, 0 },
   /* RGBA32F  */ { DkImageFormat_RGBA32_Float,    DKO_RGBA, 16, 0 },
   /* RGBA16   */ { DkImageFormat_RGBA16_Unorm,    DKO_RGBA,  8, 0 },
   /* DEPTH    */ { DkImageFormat_Z24S8,           DKO_RGBA,  4, 0 },
   /* RG32F    */ { DkImageFormat_RG32_Float,      DKO_RGBA,  8, 0 }
};

const dko_format_t *deko3d_format(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return &dko_formats[VKB_FORMAT_RGBA8];
   return &dko_formats[format];
}

/*
================
deko3d_memory

A block the CPU writes and the GPU reads.  deko3d maps a block for as long
as it exists, so what is written is what the GPU reads, with no copy and
nothing to unmap.  flags of 0 is the usual kind: uncached on the CPU's
side, so a write needs no flush.

deko3d ends the process where it cannot allocate.  So the memory is
allocated here, and a block there is no memory for is NULL.
================
*/
DkMemBlock deko3d_memory(unsigned bytes, unsigned flags, unsigned char **map, DkGpuAddr *addr)
{
   DkMemBlockMaker maker;
   DkMemBlock block;
   unsigned i;

   for (i = 0; i < DKO_MAX_BLOCKS && dko_blocks[i].block; i++)
      ;
   if (i == DKO_MAX_BLOCKS)
      return NULL;
   bytes = (bytes + (DK_MEMBLOCK_ALIGNMENT - 1u)) & ~(DK_MEMBLOCK_ALIGNMENT - 1u);
   dkMemBlockMakerDefaults(&maker, dko.device, bytes);
   if (flags)
      maker.flags = flags;
   maker.storage = memalign(DK_MEMBLOCK_ALIGNMENT, bytes);
   if (!maker.storage)
      return NULL;
   block = dkMemBlockCreate(&maker);
   if (!block)
   {
      free(maker.storage);
      return NULL;
   }
   dko_blocks[i].block   = block;
   dko_blocks[i].storage = maker.storage;
   if (map)
      *map = (unsigned char *)dkMemBlockGetCpuAddr(block);
   if (addr)
      *addr = dkMemBlockGetGpuAddr(block);
   return block;
}

void deko3d_memory_free(DkMemBlock block)
{
   unsigned i;

   if (!block)
      return;
   dkMemBlockDestroy(block);
   for (i = 0; i < DKO_MAX_BLOCKS; i++)
   {
      if (dko_blocks[i].block != block)
         continue;
      free(dko_blocks[i].storage);
      dko_blocks[i].block   = NULL;
      dko_blocks[i].storage = NULL;
      return;
   }
}

/*
================
deko3d_fence_passed
deko3d_frames_poll

A wait of no time is a look at the fence and nothing more: it returns at
once either way.  A fence nothing has signalled yet counts as passed.
================
*/
int deko3d_fence_passed(DkFence *fence)
{
   return dkFenceWait(fence, 0) == DkResult_Success;
}

void deko3d_frames_poll(void)
{
   unsigned i;

   for (i = 0; i < DKO_FRAMES; i++)
   {
      dko_frame_slot_t *slot = &dko.frames[i];

      if (!slot->inFlight || !deko3d_fence_passed(&slot->fence))
         continue;
      slot->inFlight = 0;
      /* the queue runs frames in the order they reached it */
      if (slot->serial > dko.serialDone)
         dko.serialDone = slot->serial;
   }
}

/*
================
deko3d_owner

The two threads of the core record and submit in turn: the one that runs
the core until a frame is handed over, the render thread until the join.
A deko3d queue is not to be used from two threads at once, so a call that
would is refused and counted.
================
*/
int deko3d_owner(void)
{
   if (vkt_busy() && !vkt_on_render_thread())
   {
      dko.ownerViolations++;
      return 0;
   }
   return 1;
}

/*
================
dko_device_objects
================
*/
static int dko_device_objects(void)
{
   DkQueueMaker queueMaker;
   DkCmdBufMaker cmdMaker;
   unsigned char *map = NULL;
   DkGpuAddr addr = 0;
   const unsigned imageBytes   = DKO_MAX_IMAGES * (unsigned)sizeof(DkImageDescriptor);
   const unsigned samplerBytes = DKO_MAX_SAMPLERS * (unsigned)sizeof(DkSamplerDescriptor);

   /* The shadow volumes are built by compute.  A dispatch takes most of a
    * kilobyte of the queue's own command memory and a job slot until it has
    * run, and out of either deko3d waits: there is enough of both for some
    * frames of a scene full of volumes. */
   dkQueueMakerDefaults(&queueMaker, dko.device);
   queueMaker.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute | DkQueueFlags_MediumPrio
      | DkQueueFlags_EnableZcull;
   queueMaker.commandMemorySize        = DKO_QUEUE_CMD_BYTES;
   queueMaker.flushThreshold           = DKO_QUEUE_CMD_BYTES / 8;
   queueMaker.maxConcurrentComputeJobs = DKO_QUEUE_JOBS;
   dko.queue = dkQueueCreate(&queueMaker);
   if (!dko.queue)
      return 0;

   /* the frame's command buffer asks for its memory as it goes */
   dkCmdBufMakerDefaults(&cmdMaker, dko.device);
   cmdMaker.cbAddMem = deko3d_cmd_more;
   dko.cmd = dkCmdBufCreate(&cmdMaker);
   if (!dko.cmd)
      return 0;

   dko.descriptors = deko3d_memory(imageBytes + samplerBytes, 0, &map, &addr);
   if (!dko.descriptors || !map)
      return 0;
   memset(map, 0, imageBytes + samplerBytes);
   dko.imageSet       = (DkImageDescriptor *)map;
   dko.imageSetAddr   = addr;
   dko.samplerSet     = (DkSamplerDescriptor *)(map + imageBytes);
   dko.samplerSetAddr = addr + imageBytes;
   return 1;
}

/*
================
dko_linked

Whether the frontend has the library.
================
*/
static int dko_linked(void)
{
#define DKO_THERE(name) \
   if (!name) \
      return 0;
   DKO_LIBRARY(DKO_THERE)
#undef DKO_THERE
   return 1;
}

/*
================
deko3d_start
================
*/
int deko3d_start(const struct retro_hw_render_interface_deko3d *iface,
      unsigned width, unsigned height)
{
   memset(&dko, 0, sizeof(dko));

   if (     !dko_linked()
         || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_DEKO3D
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_DEKO3D_VERSION
         || !iface->device
         || !iface->set_image
         || !iface->get_sync_index
         || !iface->get_sync_index_mask)
      return 0;

   dko.iface       = iface;
   dko.device      = iface->device;
   dko.frameWidth  = width;
   dko.frameHeight = height;
   dko.serialNext  = 1;
   strcpy(dko.deviceName, "deko3d device");

   if (     !dko_device_objects()
         || !deko3d_images_init()
         || !deko3d_buffers_init()
         || !deko3d_states_init()
         || !deko3d_targets_init()
         || !deko3d_frames_init()
         || !deko3d_draws_init())
   {
      deko3d_shutdown();
      return 0;
   }

   dko.ready = 1;
   return 1;
}

/*
================
deko3d_shutdown

Nothing may be destroyed while the queue still reads it: the queue is run
dry first.  This is teardown, not a frame.
================
*/
void deko3d_shutdown(void)
{
   if (dko.queue)
      dkQueueWaitIdle(dko.queue);

   deko3d_draws_shutdown();
   deko3d_shadows_shutdown();
   deko3d_frames_shutdown();
   deko3d_targets_shutdown();
   deko3d_states_shutdown();
   deko3d_buffers_shutdown();
   deko3d_images_shutdown();

   if (dko.cmd)
      dkCmdBufDestroy(dko.cmd);
   if (dko.queue)
      dkQueueDestroy(dko.queue);
   if (dko.descriptors)
      deko3d_memory_free(dko.descriptors);

   memset(&dko, 0, sizeof(dko));
}

/*
================
What the engine asks of the device
================
*/
int deko3d_ready(void)
{
   return dko.ready;
}

unsigned deko3d_max_texture_size(void)
{
   return 16384;
}

int deko3d_has_bc(void)
{
   return dko.ready;
}

int deko3d_has_anisotropy(void)
{
   return 1;
}

const char *deko3d_device_name(void)
{
   return dko.deviceName;
}

unsigned deko3d_owner_violations(void)
{
   return dko.ownerViolations;
}

unsigned deko3d_upload_spills(void)
{
   return dko.stagingSpills;
}

unsigned deko3d_slots_shared(void)
{
   return dko.slotsShared;
}

/*
================
deko3d_negotiation
deko3d_init

The two entries of the shared list that are Vulkan's own: its context
negotiation and its render interface.  This backend comes up through
deko3d_start.
================
*/
const struct retro_hw_render_context_negotiation_interface_vulkan *deko3d_negotiation(void)
{
   return NULL;
}

int deko3d_init(const struct retro_hw_render_interface_vulkan *iface,
      unsigned width, unsigned height)
{
   (void)iface;
   (void)width;
   (void)height;
   return 0;
}
