/*
 * deko3d_image: textures, their samplers and their uploads.
 *
 * An image is a DkImage on a run of a pooled memory block, and a
 * descriptor in the image set at the image's own id; a sampler is a
 * descriptor in the sampler set.  A shader is handed a texture as those
 * two numbers, so a draw's textures are six handles and no table is ever
 * written at a draw.
 *
 * Texels reach an image through staging memory: written there once, as
 * the engine has them - deko3d reads a copy's source tightly packed - and
 * copied by a command.  Between frames the copies are recorded on a
 * command buffer of their own and go to the queue ahead of the next
 * frame; inside a frame they go on the frame's.
 */
#include <string.h>

#include "deko3d_internal.h"
#include "../range_alloc.h"
#include "../vk/vk_thread.h"

/* image memory comes in blocks this long, each shared by many images */
#define DKO_IMAGE_POOLS      64
#define DKO_IMAGE_POOL_BYTES (64u * 1024u * 1024u)

/* texels between frames: enough for the largest level the engine uploads */
#define DKO_STAGING_BUFFERS  3
#define DKO_STAGING_BYTES    (68u * 1024u * 1024u)
/* The commands that copy out of a staging buffer are recorded in a run of
 * the same buffer, taken like the texels: the two are done with at the
 * same moment.  A run holds this many copies and no more. */
#define DKO_XFER_CMD_BYTES   (64u * 1024u)
#define DKO_XFER_COPIES      256u

typedef struct dko_pool
{
   DkMemBlock    block;
   range_alloc_t ranges;
   unsigned char live;
} dko_pool_t;

typedef struct dko_sampler
{
   unsigned char filter;
   unsigned char wrap;
   unsigned char anisotropy;
   unsigned char mips;
   unsigned char used;
} dko_sampler_t;

/* memory given back while a frame that may still read it is on the queue */
typedef struct dko_grave
{
   unsigned pool;
   unsigned offset;
   unsigned bytes;
   unsigned serial;        /* the last frame that could have used it */
} dko_grave_t;

typedef struct dko_staging
{
   DkMemBlock     block;
   unsigned char *map;
   DkGpuAddr      addr;
   unsigned       used;
   unsigned       copies;
   DkFence        fence;
   unsigned char  inFlight;
} dko_staging_t;

static dko_image_t   dko_images[DKO_MAX_IMAGES];
static dko_pool_t    dko_pools[DKO_IMAGE_POOLS];
static dko_sampler_t dko_samplers[DKO_MAX_SAMPLERS];
static dko_grave_t   dko_graves[DKO_MAX_IMAGES];
static unsigned      dko_grave_count;
static unsigned      dko_graves_dropped;
static dko_staging_t dko_staging[DKO_STAGING_BUFFERS];
static unsigned      dko_staging_cur;
static DkCmdBuf      dko_xfer;
static int           dko_xfer_open;
/* what an unbound unit reads: one zeroed texel */
static DkMemBlock    dko_null_block;
static DkImage       dko_null_image;

dko_image_t *deko3d_image_get(unsigned id)
{
   if (!id || id >= DKO_MAX_IMAGES || !dko_images[id].used)
      return NULL;
   return &dko_images[id];
}

void deko3d_image_view(DkImageView *view, const dko_image_t *im)
{
   dkImageViewDefaults(view, &im->image);
}

/*
================
dko_sampler_get

The sampler for a filter, wrap and anisotropy, made once and shared: an
image names one by its index in the sampler set.
================
*/
static unsigned dko_sampler_get(enum vkb_filter filter, enum vkb_wrap wrap, int anisotropy, int mips)
{
   DkSampler desc;
   unsigned i;
   unsigned slot = DKO_MAX_SAMPLERS;

   if (anisotropy < 1 || !mips)
      anisotropy = 1;
   if (anisotropy > 16)
      anisotropy = 16;

   for (i = 0; i < DKO_MAX_SAMPLERS; i++)
   {
      if (!dko_samplers[i].used)
      {
         if (slot == DKO_MAX_SAMPLERS)
            slot = i;
         continue;
      }
      if (     dko_samplers[i].filter     == (unsigned char)filter
            && dko_samplers[i].wrap       == (unsigned char)wrap
            && dko_samplers[i].anisotropy == (unsigned char)anisotropy
            && dko_samplers[i].mips       == (unsigned char)(mips != 0))
         return i;
   }
   if (slot == DKO_MAX_SAMPLERS)
      return 0;

   dkSamplerDefaults(&desc);
   switch (filter)
   {
      case VKB_FILTER_NEAREST:
         desc.minFilter = DkFilter_Nearest;
         desc.magFilter = DkFilter_Nearest;
         desc.mipFilter = mips ? DkMipFilter_Nearest : DkMipFilter_None;
         break;
      case VKB_FILTER_LINEAR_NOMIP:
         desc.minFilter = DkFilter_Linear;
         desc.magFilter = DkFilter_Linear;
         desc.mipFilter = DkMipFilter_None;
         break;
      case VKB_FILTER_LINEAR_MIP_NEAREST:
         desc.minFilter = DkFilter_Linear;
         desc.magFilter = DkFilter_Linear;
         desc.mipFilter = mips ? DkMipFilter_Nearest : DkMipFilter_None;
         break;
      case VKB_FILTER_LINEAR:
      default:
         desc.minFilter = DkFilter_Linear;
         desc.magFilter = DkFilter_Linear;
         desc.mipFilter = mips ? DkMipFilter_Linear : DkMipFilter_None;
         break;
   }

   switch (wrap)
   {
      case VKB_WRAP_CLAMP:
         desc.wrapMode[0] = DkWrapMode_ClampToEdge;
         break;
      case VKB_WRAP_CLAMP_TO_ZERO:
      case VKB_WRAP_CLAMP_TO_ZERO_ALPHA:
         desc.wrapMode[0] = DkWrapMode_ClampToBorder;
         break;
      case VKB_WRAP_REPEAT:
      default:
         desc.wrapMode[0] = DkWrapMode_Repeat;
         break;
   }
   desc.wrapMode[1] = desc.wrapMode[0];
   desc.wrapMode[2] = desc.wrapMode[0];
   /* CLAMP_TO_ZERO is a black border with opaque alpha; the alpha variant
    * is black all through */
   desc.borderColor[0].value_f = 0.0f;
   desc.borderColor[1].value_f = 0.0f;
   desc.borderColor[2].value_f = 0.0f;
   desc.borderColor[3].value_f = (wrap == VKB_WRAP_CLAMP_TO_ZERO) ? 1.0f : 0.0f;
   desc.maxAnisotropy = (float)anisotropy;
   /* LINEAR_NOMIP reads mip 0 alone; everything else reads the chain */
   if (filter == VKB_FILTER_LINEAR_NOMIP)
      desc.lodClampMax = 0.0f;

   dkSamplerDescriptorInitialize(&dko.samplerSet[slot], &desc);

   dko_samplers[slot].filter     = (unsigned char)filter;
   dko_samplers[slot].wrap       = (unsigned char)wrap;
   dko_samplers[slot].anisotropy = (unsigned char)anisotropy;
   dko_samplers[slot].mips       = (unsigned char)(mips != 0);
   dko_samplers[slot].used       = 1;
   return slot;
}

/*
================
dko_pool_alloc
dko_pool_free

A run of image memory.  A pool is made when the ones before it cannot take
the image: a level's load.  An image larger than a pool gets one its own
size.
================
*/
static int dko_pool_alloc(unsigned bytes, unsigned align, unsigned *pool, unsigned *offset)
{
   unsigned i;

   for (i = 0; i < DKO_IMAGE_POOLS; i++)
   {
      dko_pool_t *p = &dko_pools[i];

      if (!p->live)
      {
         unsigned capacity = bytes > DKO_IMAGE_POOL_BYTES ? bytes : DKO_IMAGE_POOL_BYTES;

         capacity = (capacity + (DK_MEMBLOCK_ALIGNMENT - 1u)) & ~(DK_MEMBLOCK_ALIGNMENT - 1u);
         if (!range_alloc_init(&p->ranges, capacity))
            return 0;
         /* the GPU's alone: nothing of an image is read or written through
          * the CPU's mapping */
         p->block = deko3d_memory(capacity, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image,
               NULL, NULL);
         if (!p->block)
         {
            range_alloc_deinit(&p->ranges);
            return 0;
         }
         p->live = 1;
      }
      if (range_alloc_alloc(&p->ranges, bytes, align ? align : 1u, offset))
      {
         *pool = i;
         return 1;
      }
   }
   return 0;
}

static void dko_pool_free(unsigned pool, unsigned offset, unsigned bytes)
{
   if (pool < DKO_IMAGE_POOLS && dko_pools[pool].live && bytes)
      range_alloc_free(&dko_pools[pool].ranges, offset, bytes);
}

/*
================
dko_graves_poll
dko_bury

An image's memory goes back to its pool once the queue is past every frame
that could have drawn with it.  The look at the queue is the handoff's
(deko3d_frames_poll); this only compares against what that found.
================
*/
static void dko_graves_poll(void)
{
   unsigned i, kept = 0;

   for (i = 0; i < dko_grave_count; i++)
   {
      if (dko_graves[i].serial <= dko.serialDone)
         dko_pool_free(dko_graves[i].pool, dko_graves[i].offset, dko_graves[i].bytes);
      else
         dko_graves[kept++] = dko_graves[i];
   }
   dko_grave_count = kept;
}

static void dko_bury(unsigned pool, unsigned offset, unsigned bytes)
{
   /* the frame being recorded, if there is one, is the last that could
    * use it; otherwise the last one submitted */
   const unsigned serial = (dko.frameOpen || vkt_busy()) ? dko.serialNext : dko.serialNext - 1u;

   if (serial <= dko.serialDone)
   {
      dko_pool_free(pool, offset, bytes);
      return;
   }
   if (dko_grave_count == DKO_MAX_IMAGES)
   {
      dko_graves_poll();
      if (dko_grave_count == DKO_MAX_IMAGES)
      {
         /* the memory stays out of the pool rather than be handed out
          * under a frame that may read it */
         dko_graves_dropped++;
         return;
      }
   }
   dko_graves[dko_grave_count].pool   = pool;
   dko_graves[dko_grave_count].offset = offset;
   dko_graves[dko_grave_count].bytes  = bytes;
   dko_graves[dko_grave_count].serial = serial;
   dko_grave_count++;
}

/*
================
dko_image_slot
dko_image_levels
================
*/
static unsigned dko_image_slot(void)
{
   unsigned i;

   for (i = 1; i < DKO_MAX_IMAGES; i++)
   {
      if (!dko_images[i].used)
         return i;
   }
   return 0;
}

static int dko_image_levels(unsigned width, unsigned height, int levels)
{
   int n = 1;

   if (levels > 0)
      return levels;
   while (width > 1 || height > 1)
   {
      if (width > 1)
         width >>= 1;
      if (height > 1)
         height >>= 1;
      n++;
   }
   return n;
}

/*
================
dko_image_make

The DkImage, its memory and its descriptor.  flags are the image's usage.
================
*/
static int dko_image_make(unsigned id, unsigned width, unsigned height, int levels, int cube,
      enum vkb_format format, unsigned flags)
{
   const dko_format_t *fmt = deko3d_format(format);
   dko_image_t *im = &dko_images[id];
   DkImageLayoutMaker maker;
   DkImageLayout layout;
   DkImageView view;
   unsigned bytes, align;

   dkImageLayoutMakerDefaults(&maker, dko.device);
   maker.type          = cube ? DkImageType_Cubemap : DkImageType_2D;
   maker.flags         = flags;
   maker.format        = fmt->format;
   maker.dimensions[0] = width;
   maker.dimensions[1] = height;
   maker.mipLevels     = (uint32_t)levels;
   dkImageLayoutInitialize(&layout, &maker);

   bytes = (unsigned)dkImageLayoutGetSize(&layout);
   align = dkImageLayoutGetAlignment(&layout);
   if (!bytes)
      return 0;

   memset(im, 0, sizeof(*im));
   if (!dko_pool_alloc(bytes, align, &im->pool, &im->offset))
      return 0;
   im->bytes = bytes;
   dkImageInitialize(&im->image, &layout, dko_pools[im->pool].block, im->offset);

   im->width  = width;
   im->height = height;
   im->levels = levels;
   im->cube   = (unsigned char)(cube != 0);
   im->format = (unsigned char)format;

   dkImageViewDefaults(&view, &im->image);
   view.swizzle[0] = (DkImageSwizzle)fmt->swizzle[0];
   view.swizzle[1] = (DkImageSwizzle)fmt->swizzle[1];
   view.swizzle[2] = (DkImageSwizzle)fmt->swizzle[2];
   view.swizzle[3] = (DkImageSwizzle)fmt->swizzle[3];
   dkImageDescriptorInitialize(&dko.imageSet[id], &view, 0, 0);
   return 1;
}

/*
================
deko3d_image_create
================
*/
unsigned deko3d_image_create(unsigned width, unsigned height, int levels, int cube,
      enum vkb_format format, enum vkb_filter filter, enum vkb_wrap wrap, int anisotropy)
{
   dko_image_t *im;
   unsigned id;

   if (!dko.device || !width || !height || (unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   id = dko_image_slot();
   if (!id)
      return 0;

   if (!dko_image_make(id, width, height, dko_image_levels(width, height, levels), cube, format, 0))
      return 0;
   im = &dko_images[id];
   im->sampler = (unsigned char)dko_sampler_get(filter, wrap, anisotropy, im->levels > 1);
   im->used    = 1;
   return id;
}

/*
================
deko3d_image_create_target
deko3d_image_create_target_flags

An image a pass draws into and a later pass samples.
================
*/
unsigned deko3d_image_create_target_flags(unsigned width, unsigned height,
      enum vkb_format format, unsigned flags)
{
   dko_image_t *im;
   unsigned id;

   if (!dko.device || !width || !height || (unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   id = dko_image_slot();
   if (!id)
      return 0;

   if (!dko_image_make(id, width, height, 1, 0, format, DkImageFlags_UsageRender | flags))
      return 0;
   im = &dko_images[id];
   im->target  = 1;
   /* a target is sampled whole and clamped; there is no mip chain */
   im->sampler = (unsigned char)dko_sampler_get(VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0, 0);
   im->used    = 1;
   return id;
}

unsigned deko3d_image_create_target(unsigned width, unsigned height, enum vkb_format format)
{
   return deko3d_image_create_target_flags(width, height, format, 0);
}

/*
================
deko3d_image_destroy
deko3d_image_filter
================
*/
void deko3d_image_destroy(unsigned image)
{
   dko_image_t *im = deko3d_image_get(image);

   if (!im)
      return;
   /* the id reads as the null texel until it is an image again */
   dko.imageSet[image] = dko.imageSet[0];
   dko_bury(im->pool, im->offset, im->bytes);
   memset(im, 0, sizeof(*im));
}

void deko3d_image_filter(unsigned image, enum vkb_filter filter, enum vkb_wrap wrap,
      int anisotropy)
{
   dko_image_t *im = deko3d_image_get(image);

   if (im)
      im->sampler = (unsigned char)dko_sampler_get(filter, wrap, anisotropy, im->levels > 1);
}

/*
================
dko_staging_usable
dko_staging_take

Staging memory for texels between frames, and the command buffer their
copies are recorded on.  A buffer is filled from the front and nothing in
it is written twice until the queue is past everything that reads it, so
it goes on being filled across flushes; when it cannot take the bytes
another is taken - one the queue is done with, or a new one.
================
*/
static int dko_staging_usable(dko_staging_t *st)
{
   if (st->block)
   {
      if (st->inFlight && !deko3d_fence_passed(&st->fence))
         return 0;
      st->inFlight = 0;
      st->used     = 0;
      return 1;
   }
   st->block = deko3d_memory(DKO_STAGING_BYTES, 0, &st->map, &st->addr);
   st->used  = 0;
   return st->block != NULL && st->map != NULL;
}

void deko3d_uploads_flush(void)
{
   dko_staging_t *st = &dko_staging[dko_staging_cur];
   DkCmdList list;

   /* what the handoff found the queue past */
   dko_graves_poll();

   if (!dko_xfer_open)
      return;
   dko_xfer_open = 0;
   /* the fence below is the 3D engine's, and so are the draws to come */
   dkCmdBufBarrier(dko_xfer, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
   list = dkCmdBufFinishList(dko_xfer);
   if (!list)
      return;
   dkQueueSubmitCommands(dko.queue, list);
   /* the fence is the buffer's newest: it covers every copy out of it */
   dkQueueSignalFence(dko.queue, &st->fence, 0);
   dkQueueFlush(dko.queue);
   st->inFlight = 1;
}

static unsigned char *dko_staging_take(unsigned bytes, unsigned *offset, DkGpuAddr *addr)
{
   dko_staging_t *st = &dko_staging[dko_staging_cur];
   unsigned i;

   bytes = (bytes + 63u) & ~63u;
   if (bytes > DKO_STAGING_BYTES - DKO_XFER_CMD_BYTES)
      return NULL;

   if (dko_xfer_open && (st->used + bytes > DKO_STAGING_BYTES || st->copies >= DKO_XFER_COPIES))
      deko3d_uploads_flush();

   if (!dko_xfer_open)
   {
      /* room for a run of commands and these texels after what the buffer
       * already holds, or another buffer */
      if (!st->block || st->used + DKO_XFER_CMD_BYTES + bytes > DKO_STAGING_BYTES)
      {
         for (i = 0; i < DKO_STAGING_BUFFERS; i++)
         {
            unsigned n = (dko_staging_cur + 1u + i) % DKO_STAGING_BUFFERS;

            if (dko_staging_usable(&dko_staging[n]))
            {
               dko_staging_cur = n;
               break;
            }
         }
         if (i == DKO_STAGING_BUFFERS)
         {
            /* every one full and in flight: a load faster than the queue.
             * Counted. */
            dko.stagingSpills++;
            dkFenceWait(&st->fence, -1);
            if (!dko_staging_usable(st))
               return NULL;
         }
         st = &dko_staging[dko_staging_cur];
      }
      /* the lists recorded before are on the queue: their bookkeeping goes */
      dkCmdBufClear(dko_xfer);
      dkCmdBufAddMemory(dko_xfer, st->block, st->used, DKO_XFER_CMD_BYTES);
      /* the frames before may still sample what is written over */
      dkCmdBufBarrier(dko_xfer, DkBarrier_Full, 0);
      st->used     += DKO_XFER_CMD_BYTES;
      st->copies    = 0;
      dko_xfer_open = 1;
   }

   *offset = st->used;
   *addr   = st->addr + st->used;
   st->used += bytes;
   st->copies++;
   return st->map + *offset;
}

/*
================
deko3d_image_upload

One level of one face.  deko3d reads a copy's source as the rows lie, with
no padding between them, so the engine's bytes go into staging memory in
one piece and a command copies them into the image.
================
*/
int deko3d_image_upload(unsigned image, int level, int face, const void *data, size_t bytes)
{
   dko_image_t *im = deko3d_image_get(image);
   const dko_format_t *fmt;
   DkCmdBuf cmd;
   DkImageView view;
   DkImageRect rect;
   DkCopyBuf source;
   DkGpuAddr addr = 0;
   unsigned char *to;
   unsigned width, height, rows, rowBytes, need, offset = 0;
   int i;

   if (!im || !data || im->target || level < 0 || level >= im->levels
         || face < 0 || face >= (im->cube ? 6 : 1))
      return 0;
   if (!deko3d_owner())
      return 0;

   fmt    = deko3d_format((enum vkb_format)im->format);
   width  = im->width;
   height = im->height;
   for (i = 0; i < level; i++)
   {
      if (width > 1)
         width >>= 1;
      if (height > 1)
         height >>= 1;
   }
   if (fmt->block)
   {
      rows     = (height + 3) / 4;
      rowBytes = ((width + 3) / 4) * fmt->texelBytes;
   }
   else
   {
      rows     = height;
      rowBytes = width * fmt->texelBytes;
   }
   need = rows * rowBytes;
   if (!need || (size_t)need > bytes)
      return 0;

   if (dko.frameOpen)
   {
      /* loaded at the draw that needs it: the frame's ring and commands */
      unsigned buffer = 0;

      to   = (unsigned char *)deko3d_ring_alloc_frame(need, 64, &buffer, &offset);
      addr = dko.frames[dko.frameIndex].ringAddr + offset;
      cmd  = dko.cmd;
   }
   else
   {
      to  = dko_staging_take(need, &offset, &addr);
      cmd = dko_xfer;
   }
   if (!to)
      return 0;
   memcpy(to, data, need);

   dkImageViewDefaults(&view, &im->image);
   view.mipLevelOffset = (uint8_t)level;
   rect.x      = 0;
   rect.y      = 0;
   rect.z      = (uint32_t)face;
   rect.width  = width;
   rect.height = height;
   rect.depth  = 1;
   source.addr        = addr;
   source.rowLength   = 0;      /* the rows as they lie */
   source.imageHeight = 0;
   /* a draw later in this frame samples what the copy wrote, and may be
    * the first to name the image at all: it waits (deko3d_copies_wait) */
   if (dko.frameOpen)
      deko3d_copy_begin();
   dkCmdBufCopyBufferToImage(cmd, &source, &view, &rect, 0);
   return 1;
}

/*
================
deko3d_images_init
deko3d_images_shutdown
================
*/
int deko3d_images_init(void)
{
   DkImageLayoutMaker maker;
   DkImageLayout layout;
   DkImageView view;
   DkCmdBufMaker cmdMaker;
   unsigned i;

   memset(dko_images, 0, sizeof(dko_images));
   memset(dko_pools, 0, sizeof(dko_pools));
   memset(dko_samplers, 0, sizeof(dko_samplers));
   memset(dko_staging, 0, sizeof(dko_staging));
   dko_grave_count    = 0;
   dko_graves_dropped = 0;
   dko_staging_cur    = 0;
   dko_xfer_open      = 0;

   /* the null texel: a block that starts zeroed, and one image on it whose
    * descriptor every unused id carries */
   dkImageLayoutMakerDefaults(&maker, dko.device);
   maker.format        = DkImageFormat_RGBA8_Unorm;
   maker.dimensions[0] = 4;
   maker.dimensions[1] = 4;
   dkImageLayoutInitialize(&layout, &maker);
   dko_null_block = deko3d_memory((unsigned)dkImageLayoutGetSize(&layout),
         DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | DkMemBlockFlags_ZeroFillInit, NULL, NULL);
   if (!dko_null_block)
      return 0;
   dkImageInitialize(&dko_null_image, &layout, dko_null_block, 0);
   dkImageViewDefaults(&view, &dko_null_image);
   dkImageDescriptorInitialize(&dko.imageSet[0], &view, 0, 0);
   for (i = 1; i < DKO_MAX_IMAGES; i++)
      dko.imageSet[i] = dko.imageSet[0];

   /* sampler 0, what an unbound unit is given */
   dko_sampler_get(VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0, 0);
   for (i = 1; i < DKO_MAX_SAMPLERS; i++)
      dko.samplerSet[i] = dko.samplerSet[0];

   /* the uploads' command buffer: its memory is the head of whichever
    * staging buffer it is recording against, so it never asks for more */
   dkCmdBufMakerDefaults(&cmdMaker, dko.device);
   dko_xfer = dkCmdBufCreate(&cmdMaker);
   return dko_xfer != NULL;
}

void deko3d_images_shutdown(void)
{
   unsigned i;

   if (dko_xfer)
      dkCmdBufDestroy(dko_xfer);
   dko_xfer      = NULL;
   dko_xfer_open = 0;

   for (i = 0; i < DKO_STAGING_BUFFERS; i++)
   {
      if (dko_staging[i].block)
         deko3d_memory_free(dko_staging[i].block);
   }
   memset(dko_staging, 0, sizeof(dko_staging));

   for (i = 0; i < DKO_IMAGE_POOLS; i++)
   {
      if (!dko_pools[i].live)
         continue;
      deko3d_memory_free(dko_pools[i].block);
      range_alloc_deinit(&dko_pools[i].ranges);
   }
   memset(dko_pools, 0, sizeof(dko_pools));

   if (dko_null_block)
      deko3d_memory_free(dko_null_block);
   dko_null_block = NULL;

   memset(dko_images, 0, sizeof(dko_images));
   memset(dko_samplers, 0, sizeof(dko_samplers));
   dko_grave_count = 0;
}
