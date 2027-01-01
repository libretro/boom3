/*
 * deko3d_buffer: the memory draws read their geometry and constants from.
 *
 * Every block of deko3d's is mapped for the CPU for as long as it exists
 * and read by the GPU where it lies, so there is no upload step at all:
 * static geometry is written once into blocks kept for the level, and
 * each frame's own data - the vertexes and indexes the front end streams,
 * the constant blocks, and the frame's command memory - into the ring of
 * the frame slot it belongs to.
 */
#include <string.h>

#include "deko3d_internal.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_deko3d.h"

typedef struct dko_static_buffer
{
   DkMemBlock     block;
   unsigned char *map;
   DkGpuAddr      addr;
   unsigned       used;        /* bytes handed out from the front */
   unsigned       freed;       /* bytes handed back, for the report alone */
   unsigned char  indexes;
   unsigned char  live;
} dko_static_buffer_t;

static dko_static_buffer_t dko_statics[DKO_MAX_STATIC_BUFFERS];

/*
================
deko3d_static_alloc
deko3d_static_upload
deko3d_static_free

Blocks are handed out from the front of a buffer and never moved, which is
what lets a surface keep a base vertex for as long as it is loaded.
Nothing is reclaimed; the bytes given back are counted so a leak shows.
A buffer is made when the one before it is full, which is a level's load
and not a frame.
================
*/
int deko3d_static_alloc(size_t bytes, int indexes, unsigned *buffer, unsigned *offset)
{
   unsigned i;
   unsigned need;
   unsigned at;

   if (!dko.device || !bytes || !buffer || !offset || bytes > DKO_STATIC_BUFFER_BYTES)
      return 0;
   /* a vertex block starts at a multiple of every stride drawn: 240 is
    * a multiple of the draw vertex's 60 and the shadow vertex's 16, so
    * its offset is a whole base vertex whatever was put before it */
   need = indexes ? 4u : 240u;

   for (i = 0; i < DKO_MAX_STATIC_BUFFERS; i++)
   {
      dko_static_buffer_t *sb = &dko_statics[i];

      if (!sb->live)
      {
         sb->block = deko3d_memory(DKO_STATIC_BUFFER_BYTES, 0, &sb->map, &sb->addr);
         if (!sb->block || !sb->map)
            return 0;
         sb->used    = 0;
         sb->freed   = 0;
         sb->indexes = (unsigned char)(indexes != 0);
         sb->live    = 1;
      }
      else if (sb->indexes != (unsigned char)(indexes != 0))
         continue;

      at = (sb->used + need - 1u) / need * need;
      if (at > DKO_STATIC_BUFFER_BYTES || DKO_STATIC_BUFFER_BYTES - at < (unsigned)bytes)
         continue;
      *buffer = i + 1;          /* 0 is the frame's ring */
      *offset = at;
      sb->used = at + (unsigned)bytes;
      return 1;
   }
   return 0;
}

void deko3d_static_upload(unsigned buffer, unsigned offset, const void *data, size_t bytes)
{
   dko_static_buffer_t *sb;

   if (!buffer || buffer > DKO_MAX_STATIC_BUFFERS || !data || !bytes)
      return;
   sb = &dko_statics[buffer - 1];
   if (!sb->live || !sb->map || (size_t)offset + bytes > DKO_STATIC_BUFFER_BYTES)
      return;
   memcpy(sb->map + offset, data, bytes);
}

void deko3d_static_free(unsigned buffer, unsigned offset, size_t bytes)
{
   (void)offset;
   if (!buffer || buffer > DKO_MAX_STATIC_BUFFERS || !dko_statics[buffer - 1].live)
      return;
   dko_statics[buffer - 1].freed += (unsigned)bytes;
}

/*
================
dko_ring_alloc_in

A run of bytes in one frame's ring.  The alignment is by division: the
engine aligns its vertexes to their stride, 60 bytes, so that an offset is
a whole base vertex.

When the queue is frames behind, the front end carries on in the ring the
frame being recorded is also taking from (deko3d_frame_handoff), so the
cursor moves in one step: the run and the most its alignment can cost are
taken together, and the run placed inside what came back.
================
*/
static void *dko_ring_alloc_in(dko_frame_slot_t *slot, size_t bytes, size_t align,
      unsigned *buffer, unsigned *offset)
{
   unsigned at;

   if (!bytes || bytes > DKO_RING_BYTES || !slot->ringMap)
      return NULL;
   if (!align)
      align = 16;

   /* a cursor already past the end stays there: nothing is added to it */
   if ((unsigned)retro_atomic_load_acquire_int(&slot->ringUsed) > DKO_RING_BYTES)
   {
      dko.ringOverflows++;
      return NULL;
   }
   at = (unsigned)retro_atomic_fetch_add_int(&slot->ringUsed, (int)(bytes + align));
   if (at + (unsigned)(bytes + align) + DKO_BLOCK_RANGE > DKO_RING_BYTES)
   {
      dko.ringOverflows++;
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
deko3d_ring_alloc
deko3d_ring_alloc_frame
deko3d_block_alloc

The front end's geometry goes into the ring of the frame it is building;
what the frame adds while it records - indexes, the blocks, its commands -
goes into the ring of the frame being recorded.
================
*/
void *deko3d_ring_alloc(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return dko_ring_alloc_in(&dko.frames[dko.allocIndex], bytes, align, buffer, offset);
}

void *deko3d_ring_alloc_frame(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return dko_ring_alloc_in(&dko.frames[dko.frameIndex], bytes, align, buffer, offset);
}

void *deko3d_block_alloc(size_t bytes, DkGpuAddr *addr)
{
   dko_frame_slot_t *slot = &dko.frames[dko.frameIndex];
   unsigned offset = 0;
   void *p = dko_ring_alloc_in(slot, bytes, DKO_BLOCK_ALIGN, NULL, &offset);

   if (p && addr)
      *addr = slot->ringAddr + offset;
   return p;
}

/*
================
deko3d_cmd_more

deko3d records commands into memory the application gives it and asks for
more through this when a run is used up.  The memory is the GPU's to read
until the frame is off the queue, which is exactly the life of the frame's
ring, so that is where it comes from.
================
*/
void deko3d_cmd_more(void *userData, DkCmdBuf cmdbuf, size_t minReqSize)
{
   dko_frame_slot_t *slot = &dko.frames[dko.frameIndex];
   unsigned bytes = DKO_CMD_CHUNK;
   unsigned offset = 0;

   (void)userData;
   if (minReqSize > bytes)
      bytes = ((unsigned)minReqSize + 3u) & ~3u;
   /* an offset that is a multiple of DK_CMDMEM_ALIGNMENT */
   if (!dko_ring_alloc_in(slot, bytes, DK_CMDMEM_ALIGNMENT, NULL, &offset))
      return;
   dkCmdBufAddMemory(cmdbuf, slot->ring, offset, bytes);
   dko.pieces++;
}

/*
================
deko3d_frame_handoff

The frame takes the ring the front end has been writing, and the front end
moves on to a slot whose last frame is off the queue: its ring is about to
be written from the start again.

When every other slot is still in flight - the queue is that many frames
behind, which a load's texture copies ahead of the loading screen's frames
can do - nothing waits.  The front end carries on in the ring it was in,
after what is already there: the GPU reads only what was written before
its frame was submitted, and the ring holds many frames of a loading
screen.  Counted, so a run says how often it came to that.

This is also the one point of a frame that is always on the thread that
calls retro_run, with the render thread idle: the frontend's sync index is
read here, since the render interface may be called from that thread
alone.
================
*/
void deko3d_frame_handoff(void)
{
   unsigned i;

   if (!dko.ready)
      return;

   deko3d_shadows_handoff();
   dko.frameIndex = dko.allocIndex;
   dko.syncIndex  = dko.iface->get_sync_index(dko.iface->handle) & (DKO_MAX_SYNC - 1u);

   deko3d_frames_poll();
   /* what was read back in the frames the queue is now past */
   deko3d_captures_deliver();
   for (i = 1; i < DKO_FRAMES; i++)
   {
      unsigned n = (dko.frameIndex + i) % DKO_FRAMES;

      if (!dko.frames[n].inFlight)
      {
         dko.allocIndex = n;
         retro_atomic_store_release_int(&dko.frames[n].ringUsed, 0);
         return;
      }
   }
   dko.slotsShared++;
}

/* A frame that is not recorded: its segment is written from the start again,
 * unless the last one is still drawn from it for want of a free slot. */
void deko3d_frame_unseen(void)
{
   if (dko.ready && dko.allocIndex != dko.frameIndex)
      retro_atomic_store_release_int(&dko.frames[dko.allocIndex].ringUsed, 0);
}

/*
================
deko3d_buffer_addr
================
*/
DkGpuAddr deko3d_buffer_addr(unsigned buffer, unsigned *bytes)
{
   if (buffer == 0)
   {
      if (bytes)
         *bytes = DKO_RING_BYTES;
      return dko.frames[dko.frameIndex].ringAddr;
   }
   if (buffer > DKO_MAX_STATIC_BUFFERS || !dko_statics[buffer - 1].live)
      return DK_GPU_ADDR_INVALID;
   if (bytes)
      *bytes = DKO_STATIC_BUFFER_BYTES;
   return dko_statics[buffer - 1].addr;
}

/*
================
deko3d_buffers_init
deko3d_buffers_shutdown
================
*/
int deko3d_buffers_init(void)
{
   unsigned i;

   memset(dko_statics, 0, sizeof(dko_statics));
   for (i = 0; i < DKO_FRAMES; i++)
   {
      dko_frame_slot_t *slot = &dko.frames[i];

      slot->ring = deko3d_memory(DKO_RING_BYTES, 0, &slot->ringMap, &slot->ringAddr);
      if (!slot->ring || !slot->ringMap)
         return 0;
      retro_atomic_store_release_int(&slot->ringUsed, 0);
   }
   dko.allocIndex = 0;
   dko.frameIndex = 0;
   return 1;
}

void deko3d_buffers_shutdown(void)
{
   unsigned i;

   for (i = 0; i < DKO_MAX_STATIC_BUFFERS; i++)
   {
      if (dko_statics[i].block)
         deko3d_memory_free(dko_statics[i].block);
   }
   memset(dko_statics, 0, sizeof(dko_statics));

   for (i = 0; i < DKO_FRAMES; i++)
   {
      if (dko.frames[i].ring)
         deko3d_memory_free(dko.frames[i].ring);
      dko.frames[i].ring    = NULL;
      dko.frames[i].ringMap = NULL;
   }
}
