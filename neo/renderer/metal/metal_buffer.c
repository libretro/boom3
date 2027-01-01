/*
 * metal_buffer: the memory draws read their geometry and constants from.
 *
 * Every buffer here is shared memory: the CPU writes it where the GPU
 * reads it, so there is no upload step and no copy of the backend's own.
 * Static geometry is written once into buffers kept for the level, and
 * each frame's own data - the vertexes and indexes the front end streams,
 * and the constant blocks - into the ring of the frame slot it belongs to.
 *
 * What is written for a frame is the GPU's to read until the frame's last
 * command buffer has completed, which is asked (metal_frames_poll) and
 * never waited for.  A ring is written from its start again only after
 * that; while every other slot is still in flight, the front end carries
 * on in the ring it was in, behind what is already there.
 *
 * C89.
 */
#ifdef HAVE_METAL_RENDERER

#include <string.h>

#include "metal_internal.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_metal.h"

typedef struct mtl_static_buffer
{
   id             buffer;
   unsigned char *map;
   unsigned       used;        /* bytes handed out from the front */
   unsigned       freed;       /* bytes handed back, for the report alone */
   unsigned char  indexes;
   unsigned char  live;
} mtl_static_buffer_t;

static mtl_static_buffer_t mtl_statics[MTL_MAX_STATIC_BUFFERS];

/*
================
metal_static_alloc
metal_static_upload
metal_static_free

Blocks are handed out from the front of a buffer and never moved, which is
what lets a surface keep its place for as long as it is loaded.  Nothing is
reclaimed; the bytes given back are counted so a leak shows.  A buffer is
made when the one before it is full, which is a level's load and not a
frame.  Vertexes and indexes are kept apart as the other backends keep
them, though Metal would take them from one buffer.
================
*/
int metal_static_alloc(size_t bytes, int indexes, unsigned *buffer, unsigned *offset)
{
   unsigned i;
   unsigned need;
   unsigned at;

   if (!mtl.device || !bytes || !buffer || !offset || bytes > MTL_STATIC_BUFFER_BYTES)
      return 0;

   /* a vertex block starts at a multiple of every stride drawn: 240 is
    * a multiple of the draw vertex's 60 and the shadow vertex's 16 */
   need = indexes ? 4u : 240u;

   for (i = 0; i < MTL_MAX_STATIC_BUFFERS; i++)
   {
      mtl_static_buffer_t *sb = &mtl_statics[i];

      if (!sb->live)
      {
         sb->buffer = metal_buffer_new(MTL_STATIC_BUFFER_BYTES, MTL_STORAGE_SHARED);
         sb->map    = sb->buffer ? (unsigned char *)metal_send(sb->buffer, "contents") : NULL;
         if (!sb->buffer || !sb->map)
         {
            metal_release(&sb->buffer);
            return 0;
         }
         sb->used    = 0;
         sb->freed   = 0;
         sb->indexes = (unsigned char)(indexes != 0);
         sb->live    = 1;
      }
      else if (sb->indexes != (unsigned char)(indexes != 0))
         continue;

      at = (sb->used + need - 1u) / need * need;
      if (at > MTL_STATIC_BUFFER_BYTES || MTL_STATIC_BUFFER_BYTES - at < (unsigned)bytes)
         continue;

      *buffer = i + 1;          /* 0 is the frame's ring */
      *offset = at;
      sb->used = at + (unsigned)bytes;
      return 1;
   }
   return 0;
}

void metal_static_upload(unsigned buffer, unsigned offset, const void *data, size_t bytes)
{
   mtl_static_buffer_t *sb;

   if (!buffer || buffer > MTL_MAX_STATIC_BUFFERS || !data || !bytes)
      return;
   sb = &mtl_statics[buffer - 1];
   if (!sb->live || !sb->map || (size_t)offset + bytes > MTL_STATIC_BUFFER_BYTES)
      return;
   memcpy(sb->map + offset, data, bytes);
}

void metal_static_free(unsigned buffer, unsigned offset, size_t bytes)
{
   (void)offset;
   if (!buffer || buffer > MTL_MAX_STATIC_BUFFERS || !mtl_statics[buffer - 1].live)
      return;
   mtl_statics[buffer - 1].freed += (unsigned)bytes;
}

/*
================
mtl_ring_alloc_in

A run of bytes in one frame's ring.  The alignment is by division: the
engine aligns its vertexes to their stride, 60 bytes.

When the GPU is frames behind, the front end carries on in the ring the
frame being recorded is also taking from (metal_frame_handoff), so the
cursor moves in one step: the run and the most its alignment can cost are
taken together, and the run placed inside what came back.
================
*/
static void *mtl_ring_alloc_in(mtl_frame_slot_t *slot, size_t bytes, size_t align,
      unsigned *buffer, unsigned *offset)
{
   unsigned at;

   if (!bytes || bytes > MTL_RING_BYTES || !slot->ringMap)
      return NULL;
   if (!align)
      align = 16;
   /* a cursor already past the end stays there: nothing is added to it */
   if ((unsigned)retro_atomic_load_acquire_int(&slot->ringUsed) > MTL_RING_BYTES)
   {
      mtl.ringOverflows++;
      return NULL;
   }
   at = (unsigned)retro_atomic_fetch_add_int(&slot->ringUsed, (int)(bytes + align));
   if (at + (unsigned)(bytes + align) + MTL_BLOCK_RANGE > MTL_RING_BYTES)
   {
      mtl.ringOverflows++;
      return NULL;
   }
   at = (unsigned)((at + align - 1) / align * align);
   if (buffer)
      *buffer = 0;
   if (offset)
      *offset = at;
   return slot->ringMap + at;
}

/*
================
metal_ring_alloc
metal_ring_alloc_frame
metal_block_alloc

The front end's geometry goes into the ring of the frame it is building;
what the frame adds while it records - indexes, the blocks - goes into the
ring of the frame being recorded.
================
*/
void *metal_ring_alloc(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return mtl_ring_alloc_in(&mtl.frames[mtl.allocIndex], bytes, align, buffer, offset);
}

void *metal_ring_alloc_frame(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return mtl_ring_alloc_in(&mtl.frames[mtl.frameIndex], bytes, align, buffer, offset);
}

void *metal_block_alloc(size_t bytes, unsigned *offset)
{
   return mtl_ring_alloc_in(&mtl.frames[mtl.frameIndex], bytes, MTL_BLOCK_ALIGN, NULL, offset);
}

/*
================
metal_frame_handoff

The frame takes the ring the front end has been writing, and the front end
moves on to a slot whose last frame the GPU has finished: its ring is about
to be written from the start again.

When every other slot is still in flight nothing waits.  The front end
carries on in the ring it was in, after what is already there: the GPU
reads only what was written before its frame was committed, and the ring
holds many frames of a loading screen.  Counted, so a run says how often
it came to that.

This is also the one point of a frame that is always on the thread that
calls retro_run, with the render thread idle: the frontend's sync index is
read here, since the render interface may be called from that thread
alone.
================
*/
void metal_frame_handoff(void)
{
   unsigned i;

   if (!mtl.ready)
      return;
   mtl.frameIndex = mtl.allocIndex;
   mtl.syncIndex  = mtl.iface->get_sync_index(mtl.iface->handle) & (MTL_MAX_SYNC - 1u);
   metal_frames_poll();
   /* what the main thread let go of while the last frame was recorded,
    * and its uploads, ahead of the frame's own commands */
   metal_images_handoff();
   /* what was read back in the frames the GPU is now past */
   metal_captures_deliver();
   for (i = 1; i < MTL_FRAMES; i++)
   {
      unsigned n = (mtl.frameIndex + i) % MTL_FRAMES;

      if (!mtl.frames[n].inFlight)
      {
         mtl.allocIndex = n;
         retro_atomic_store_release_int(&mtl.frames[n].ringUsed, 0);
         return;
      }
   }
   mtl.slotsShared++;
}

/* A frame that is not recorded: its segment is written from the start again,
 * unless the last one is still drawn from it for want of a free slot. */
void metal_frame_unseen(void)
{
   if (mtl.ready && mtl.allocIndex != mtl.frameIndex)
      retro_atomic_store_release_int(&mtl.frames[mtl.allocIndex].ringUsed, 0);
}

id metal_buffer(unsigned buffer)
{
   if (buffer == 0)
      return mtl.frames[mtl.frameIndex].ring;
   if (buffer > MTL_MAX_STATIC_BUFFERS || !mtl_statics[buffer - 1].live)
      return NULL;
   return mtl_statics[buffer - 1].buffer;
}

/*
================
metal_buffers_init
metal_buffers_shutdown
================
*/
int metal_buffers_init(void)
{
   unsigned i;

   memset(mtl_statics, 0, sizeof(mtl_statics));
   for (i = 0; i < MTL_FRAMES; i++)
   {
      mtl_frame_slot_t *slot = &mtl.frames[i];

      slot->ring    = metal_buffer_new(MTL_RING_BYTES, MTL_STORAGE_SHARED);
      slot->ringMap = slot->ring ? (unsigned char *)metal_send(slot->ring, "contents") : NULL;
      if (!slot->ring || !slot->ringMap)
         return 0;
      retro_atomic_store_release_int(&slot->ringUsed, 0);
   }
   mtl.allocIndex = 0;
   mtl.frameIndex = 0;
   return 1;
}

void metal_buffers_shutdown(void)
{
   unsigned i;

   for (i = 0; i < MTL_MAX_STATIC_BUFFERS; i++)
      metal_release(&mtl_statics[i].buffer);
   memset(mtl_statics, 0, sizeof(mtl_statics));
   for (i = 0; i < MTL_FRAMES; i++)
   {
      metal_release(&mtl.frames[i].ring);
      mtl.frames[i].ringMap = NULL;
   }
}

#endif /* HAVE_METAL_RENDERER */
