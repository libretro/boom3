/*
 * deko3d_frame: a frame, from the frontend's sync index to the image
 * handed back.
 *
 * libretro_deko3d.h: the core keeps one present image per sync index,
 * draws the frame into the current index's on a queue of its own, and
 * hands the image over with a fence that queue has signalled; the frontend
 * waits on the fence before it reads.  Nothing is copied.
 *
 * The render interface may be called from the thread that calls retro_run
 * alone, and a frame may be recorded on the render thread.  So the two
 * calls a frame makes are not made where it is recorded: the sync index is
 * read at the handoff (deko3d_frame_handoff) and the image is handed over
 * by deko3d_present, both on that thread.
 */
#include <string.h>

#include "deko3d_internal.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_deko3d.h"

/* present images replaced by a format change, kept until the frontend
 * cannot still be reading them */
#define DKO_RETIRED 32

typedef struct dko_frames
{
   unsigned      images[DKO_MAX_SYNC];   /* image ids, one per sync index */
   unsigned      mask;                   /* the sync indices the frontend hands out */
   unsigned      depth;                  /* the scene's depth target */
   unsigned      width;
   unsigned      height;
   unsigned char engineFormat;           /* enum vkb_format */

   /* What the engine last asked for: the depth range is the viewport's
    * here, so the two are kept and issued together. */
   int           viewportRect[4];
   int           scissorRect[4];
   float         depthRange[2];
   unsigned      targetWidth;            /* the open target's, which the flip uses */
   unsigned      targetHeight;

   /* the frame deko3d_end_frame finished, for deko3d_present */
   unsigned char pending;
   unsigned      pendingImage;
   DkFence       pendingFence;

   unsigned      retired[DKO_RETIRED];
   unsigned      retiredPresents[DKO_RETIRED];  /* presents still to pass before it may go */
   unsigned      syncCount;                     /* bits set in mask */
} dko_frames_t;

static dko_frames_t dko_frames;

/*
================
dko_frame_images_make

One present image per sync index, in the frame's format.  The frontend
reads them through the 2D engine, which the interface asks they be made
for.
================
*/
static int dko_frame_images_make(enum vkb_format format)
{
   unsigned i;

   for (i = 0; i < DKO_MAX_SYNC; i++)
   {
      if (!(dko_frames.mask & (1u << i)))
         continue;
      dko_frames.images[i] = deko3d_image_create_target_flags(dko_frames.width,
            dko_frames.height, format, DkImageFlags_Usage2DEngine);
      if (!dko_frames.images[i])
         return 0;
   }
   dko_frames.engineFormat = (unsigned char)format;
   return 1;
}

/*
================
dko_frame_images_retire
dko_retired_poll

An image the frontend was handed may still be read by it after the core
has moved on: until that sync index has been given another image and come
round again.  Two turns of every index after the change covers each of
them, so the old images are kept that many presents and then destroyed,
at a handoff.  Should the list ever be full - more format changes than
that inside a handful of frames - the oldest goes early.
================
*/
static void dko_frame_images_retire(void)
{
   unsigned i, j;

   for (i = 0; i < DKO_MAX_SYNC; i++)
   {
      if (!dko_frames.images[i])
         continue;
      for (j = 0; j < DKO_RETIRED; j++)
      {
         if (!dko_frames.retired[j])
            break;
      }
      if (j == DKO_RETIRED)
      {
         j = 0;
         deko3d_image_destroy(dko_frames.retired[0]);
      }
      dko_frames.retired[j]         = dko_frames.images[i];
      dko_frames.retiredPresents[j] = dko_frames.syncCount * 2u + 1u;
      dko_frames.images[i]          = 0;
   }
}

static void dko_retired_poll(void)
{
   unsigned j;

   for (j = 0; j < DKO_RETIRED; j++)
   {
      if (dko_frames.retired[j] && !dko_frames.retiredPresents[j])
      {
         deko3d_image_destroy(dko_frames.retired[j]);
         dko_frames.retired[j] = 0;
      }
   }
}

/*
================
What the target module needs of the frame's own image
================
*/
unsigned deko3d_frame_image_id(void)
{
   return dko_frames.images[dko.syncIndex & (DKO_MAX_SYNC - 1u)];
}

unsigned deko3d_frame_depth_id(void)
{
   return dko_frames.depth;
}

enum vkb_format deko3d_frame_engine_format(void)
{
   return (enum vkb_format)dko_frames.engineFormat;
}

void deko3d_frame_extent(unsigned *width, unsigned *height)
{
   if (width)
      *width = dko_frames.width;
   if (height)
      *height = dko_frames.height;
}

void deko3d_frame_target_extent(unsigned width, unsigned height)
{
   dko_frames.targetWidth  = width;
   dko_frames.targetHeight = height;
}

/*
================
deko3d_frame_format

The frame image's format, changed between frames when the output changes:
an HDR toggle.  The old images are retired, not destroyed.
================
*/
int deko3d_frame_format(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   if (format == (enum vkb_format)dko_frames.engineFormat && deko3d_frame_image_id())
      return 1;
   if (dko.frameOpen)
      return 0;
   dko_frame_images_retire();
   return dko_frame_images_make(format);
}

/*
================
deko3d_begin_frame

The uploads recorded since the last frame go to the queue first, so the
frame's own commands find the textures written.  Then the frame's command
buffer starts again, on memory from the frame's ring.
================
*/
int deko3d_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat)
{
   if (!dko.ready || dko.frameOpen || !deko3d_owner())
      return 0;
   if (!deko3d_image_get(deko3d_frame_image_id()))
      return 0;

   dko_retired_poll();
   deko3d_uploads_flush();

   /* the last frame's lists are on the queue: their bookkeeping goes, and
    * the first run of command memory is taken */
   dkCmdBufClear(dko.cmd);
   dko.pieces = 1;
   dko.drawn  = 1;
   dko.copied = 0;
   {
      unsigned offset = 0;
      unsigned buffer = 0;

      if (!deko3d_ring_alloc_frame(DKO_CMD_CHUNK, DK_CMDMEM_ALIGNMENT, &buffer, &offset))
         return 0;
      dkCmdBufAddMemory(dko.cmd, dko.frames[dko.frameIndex].ring, offset, DKO_CMD_CHUNK);
   }
   dko.frameOpen = 1;

   /* every texture is named by its place in these two */
   dkCmdBufBindImageDescriptorSet(dko.cmd, dko.imageSetAddr, DKO_MAX_IMAGES);
   dkCmdBufBindSamplerDescriptorSet(dko.cmd, dko.samplerSetAddr, DKO_MAX_SAMPLERS);
   deko3d_state_reset();
   deko3d_draw_reset();

   dko_frames.depthRange[0] = 0.0f;
   dko_frames.depthRange[1] = 1.0f;
   if (!deko3d_target_begin_frame(target, width, height, sceneFormat))
   {
      /* nothing of it goes to the queue */
      dkCmdBufClear(dko.cmd);
      dko.frameOpen = 0;
      return 0;
   }
   /* the frame's shadow volumes, ahead of everything that draws them */
   deko3d_shadows_record();
   return 1;
}

/*
================
deko3d_end_frame

The frame's commands onto the queue, with a fence behind them: the slot's,
which is what says its ring may be written again, and a copy of it for the
frontend, which waits on it before reading the image.
================
*/
int deko3d_end_frame(void)
{
   dko_frame_slot_t *slot;
   DkCmdList list;

   if (!dko.frameOpen)
      return 0;

   /* a scene nothing has composited yet goes onto the frame image now */
   deko3d_target_end_frame();

   /* the fence is the 3D engine's */
   deko3d_copies_wait();
   list = dkCmdBufFinishList(dko.cmd);
   if (list)
      dkQueueSubmitCommands(dko.queue, list);

   slot = &dko.frames[dko.frameIndex];
   dkQueueSignalFence(dko.queue, &slot->fence, 1);
   dkQueueFlush(dko.queue);
   slot->serial   = dko.serialNext++;
   slot->inFlight = 1;
   dko.frameOpen  = 0;

   dko_frames.pendingImage = deko3d_frame_image_id();
   dko_frames.pendingFence = slot->fence;
   dko_frames.pending      = 1;
   return 1;
}

/*
================
deko3d_present

On the thread that calls retro_run, after the render thread is joined and
before video_refresh: the image and its fence to the frontend.  The
frontend copies both inside the call.
================
*/
void deko3d_present(void)
{
   struct retro_deko3d_image image;
   dko_image_t *im;
   unsigned j;

   if (!dko.ready || !dko_frames.pending)
      return;
   dko_frames.pending = 0;

   im = deko3d_image_get(dko_frames.pendingImage);
   if (!im)
      return;
   image.image        = &im->image;
   image.x            = 0;
   image.y            = 0;
   image.width        = dko_frames.width;
   image.height       = dko_frames.height;
   image.image_width  = im->width;
   image.image_height = im->height;
   dko.iface->set_image(dko.iface->handle, &image, &dko_frames.pendingFence);

   for (j = 0; j < DKO_RETIRED; j++)
   {
      if (dko_frames.retired[j] && dko_frames.retiredPresents[j])
         dko_frames.retiredPresents[j]--;
   }
}

/*
================
deko3d_flush

What the frame has recorded so far goes to the queue, and recording goes
on: after the 3D views, so the GPU draws them while the 2D ones are
recorded.  The queue keeps what was bound, so nothing is set again.
================
*/
void deko3d_flush(void)
{
   DkCmdList list;

   if (!dko.frameOpen || !deko3d_owner())
      return;
   list = dkCmdBufFinishList(dko.cmd);
   if (!list)
      return;
   dkQueueSubmitCommands(dko.queue, list);
   dkQueueFlush(dko.queue);
   dko.pieces += 3;
}

/*
================
deko3d_pieces
deko3d_copy_begin
deko3d_copies_wait

A list with no room left goes to the queue, which has read all of it when
the call returns, and the command buffer starts again on memory of its
own: what it had until now is the GPU's to read.  What was bound stays.
================
*/
void deko3d_pieces(unsigned count)
{
   if (dko.pieces + count > DKO_LIST_PIECES)
   {
      unsigned offset = 0, buffer = 0;

      if (deko3d_ring_alloc_frame(DKO_LIST_CHUNK, DK_CMDMEM_ALIGNMENT, &buffer, &offset))
      {
         DkCmdList list = dkCmdBufFinishList(dko.cmd);

         if (list)
            dkQueueSubmitCommands(dko.queue, list);
         dkCmdBufClear(dko.cmd);
         dkCmdBufAddMemory(dko.cmd, dko.frames[dko.frameIndex].ring, offset, DKO_LIST_CHUNK);
         dko.pieces = 1;
      }
   }
   dko.pieces += count;
}

static void dko_engines_wait(void)
{
   deko3d_pieces(2);
   dkCmdBufBarrier(dko.cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
   dko.drawn  = 0;
   dko.copied = 0;
}

void deko3d_copy_begin(void)
{
   if (dko.drawn)
      dko_engines_wait();
   dko.copied = 1;
}

void deko3d_copies_wait(void)
{
   if (dko.copied)
      dko_engines_wait();
}

/* the images are per sync index and the frontend says when it is done
 * with one, so there is nothing to release after a present */
void deko3d_presented(void)
{
}

/*
================
deko3d_viewport
deko3d_scissor
deko3d_depth_range

In window pixels with the origin at the bottom left, as the engine has
them; the image's origin is at the top, so the flip happens here.
================
*/
static void dko_viewport_issue(void)
{
   DkViewport vp;

   if (!dko.frameOpen)
      return;
   vp.x      = (float)dko_frames.viewportRect[0];
   vp.y      = (float)((int)dko_frames.targetHeight
         - (dko_frames.viewportRect[1] + dko_frames.viewportRect[3]));
   vp.width  = (float)dko_frames.viewportRect[2];
   vp.height = (float)dko_frames.viewportRect[3];
   vp.near   = dko_frames.depthRange[0];
   vp.far    = dko_frames.depthRange[1] > dko_frames.depthRange[0]
         ? dko_frames.depthRange[1] : 1.0f;
   dkCmdBufSetViewports(dko.cmd, 0, &vp, 1);
}

void deko3d_viewport(int x, int y, int w, int h)
{
   dko_frames.viewportRect[0] = x;
   dko_frames.viewportRect[1] = y;
   dko_frames.viewportRect[2] = w;
   dko_frames.viewportRect[3] = h;
   dko_viewport_issue();
}

void deko3d_scissor(int x, int y, int w, int h)
{
   DkScissor sc;
   int left, top, right, bottom;

   dko_frames.scissorRect[0] = x;
   dko_frames.scissorRect[1] = y;
   dko_frames.scissorRect[2] = w < 0 ? 0 : w;
   dko_frames.scissorRect[3] = h < 0 ? 0 : h;
   if (!dko.frameOpen)
      return;

   left   = dko_frames.scissorRect[0];
   right  = dko_frames.scissorRect[0] + dko_frames.scissorRect[2];
   top    = (int)dko_frames.targetHeight - (dko_frames.scissorRect[1] + dko_frames.scissorRect[3]);
   bottom = (int)dko_frames.targetHeight - dko_frames.scissorRect[1];
   /* within the target: the rectangle is unsigned from here on */
   if (left < 0)
      left = 0;
   if (top < 0)
      top = 0;
   if (right > (int)dko_frames.targetWidth)
      right = (int)dko_frames.targetWidth;
   if (bottom > (int)dko_frames.targetHeight)
      bottom = (int)dko_frames.targetHeight;
   if (right < left)
      right = left;
   if (bottom < top)
      bottom = top;

   sc.x      = (uint32_t)left;
   sc.y      = (uint32_t)top;
   sc.width  = (uint32_t)(right - left);
   sc.height = (uint32_t)(bottom - top);
   dkCmdBufSetScissors(dko.cmd, 0, &sc, 1);
}

void deko3d_depth_range(float near_, float far_)
{
   dko_frames.depthRange[0] = near_;
   dko_frames.depthRange[1] = far_;
   dko_viewport_issue();
}

/*
================
deko3d_clear

Within the scissor, as the engine's clears are: deko3d's clears go by the
scissor that is set.
================
*/
void deko3d_clear(int color, int depth, int stencil, const float rgba[4], unsigned stencilValue)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

   if (!dko.frameOpen)
      return;

   if (color)
      dkCmdBufClearColor(dko.cmd, 0, DkColorMask_RGBA, rgba ? rgba : black);
   if ((depth || stencil) && deko3d_target_has_depth())
   {
      deko3d_target_depth_writable();
      /* every stencil bit: the clear takes its own mask and puts the
       * draws' back */
      dkCmdBufClearDepthStencil(dko.cmd, depth != 0, 1.0f, stencil ? 0xff : 0x00,
            (uint8_t)stencilValue);
   }
}

/*
================
deko3d_frames_init
deko3d_frames_shutdown
================
*/
int deko3d_frames_init(void)
{
   unsigned i;

   memset(&dko_frames, 0, sizeof(dko_frames));
   dko_frames.width  = dko.frameWidth;
   dko_frames.height = dko.frameHeight;
   dko_frames.mask   = dko.iface->get_sync_index_mask(dko.iface->handle) & ((1u << DKO_MAX_SYNC) - 1u);
   if (!dko_frames.mask || !dko_frames.width || !dko_frames.height)
      return 0;
   for (i = 0; i < DKO_MAX_SYNC; i++)
   {
      if (dko_frames.mask & (1u << i))
         dko_frames.syncCount++;
   }
   dko.syncIndex = dko.iface->get_sync_index(dko.iface->handle) & (DKO_MAX_SYNC - 1u);

   if (!dko_frame_images_make(VKB_FORMAT_RGBA8))
      return 0;
   dko_frames.depth = deko3d_image_create_target(dko_frames.width, dko_frames.height, VKB_FORMAT_DEPTH);
   return dko_frames.depth != 0;
}

void deko3d_frames_shutdown(void)
{
   /* The frontend is told the image is going before it goes, and is given
    * the time to be done with it.  context_destroy is on the thread that
    * calls retro_run. */
   if (dko.iface && dko_frames.mask)
   {
      dko.iface->set_image(dko.iface->handle, NULL, NULL);
      if (dko.iface->wait_sync_index)
         dko.iface->wait_sync_index(dko.iface->handle);
   }
   /* the images' memory goes with the pools (deko3d_images_shutdown) */
   memset(&dko_frames, 0, sizeof(dko_frames));
}
