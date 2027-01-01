/*
 * d3d12_buffer: the geometry and constants a draw reads.
 *
 * The frame ring is one upload buffer per frame in flight, mapped for good:
 * the front end writes its streamed vertexes into it as it builds a frame,
 * the frame adds the indexes it makes and each draw's constant block, and
 * the GPU reads all of it where it lies.  Nothing is copied and nothing is
 * mapped or unmapped at a draw; a block is an address handed to the root
 * signature.
 *
 * Static geometry is in upload buffers as well, written straight from the
 * engine's own memory when a surface loads.  That is one copy fewer than a
 * buffer in a default heap takes and no commands to record, at the price
 * of the GPU reading it from memory the CPU also maps.
 *
 * C89, and MSVC builds it.
 */
#include <string.h>

#include "d3d12_internal.h"

typedef struct dx12_static_buffer
{
   ID3D12Resource *resource;
   unsigned char  *map;
   D3D12_GPU_VIRTUAL_ADDRESS va;
   unsigned        used;        /* bytes handed out from the front */
   unsigned        freed;       /* bytes handed back, for the report alone */
   unsigned char   indexes;
   unsigned char   live;
} dx12_static_buffer_t;

static dx12_static_buffer_t dx12_statics[DX12_MAX_STATIC_BUFFERS];
static unsigned dx12_ring_overflows;

/*
================
dx12_upload_buffer

A buffer in an upload heap, mapped once and left mapped: D3D12 lets an
upload resource stay mapped for its life, and the GPU reads it meanwhile.
================
*/
static int dx12_upload_buffer(unsigned bytes, ID3D12Resource **resource, unsigned char **map,
      D3D12_GPU_VIRTUAL_ADDRESS *va)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   D3D12_RANGE none;
   void *p = NULL;

   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_UPLOAD;

   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = bytes;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

   *resource = NULL;
   if (FAILED(ID3D12Device_CreateCommittedResource(dx12.device, &heap, D3D12_HEAP_FLAG_NONE,
         &desc, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &dx12_iid_resource, (void **)resource))
         || !*resource)
      return 0;

   /* nothing is read back through the mapping */
   none.Begin = 0;
   none.End   = 0;
   if (FAILED(ID3D12Resource_Map(*resource, 0, &none, &p)) || !p)
   {
      ID3D12Resource_Release(*resource);
      *resource = NULL;
      return 0;
   }
   *map = (unsigned char *)p;
   *va  = ID3D12Resource_GetGPUVirtualAddress(*resource);
   return 1;
}

/*
================
d3d12_static_alloc
d3d12_static_upload
d3d12_static_free

Blocks are handed out from the front of a buffer and never moved, which is
what lets a surface keep a base vertex for as long as it is loaded.
Nothing is reclaimed; the bytes given back are counted so a leak shows.
================
*/
int d3d12_static_alloc(size_t bytes, int indexes, unsigned *buffer, unsigned *offset)
{
   unsigned i;
   unsigned need;
   unsigned at;

   if (!dx12.device || !bytes || !buffer || !offset || bytes > DX12_STATIC_BUFFER_BYTES)
      return 0;

   /* a vertex block starts at a multiple of every stride drawn: 240 is
    * a multiple of the draw vertex's 60 and the shadow vertex's 16, so
    * its offset is a whole base vertex whatever was put before it */
   need = indexes ? 4u : 240u;

   for (i = 0; i < DX12_MAX_STATIC_BUFFERS; i++)
   {
      dx12_static_buffer_t *sb = &dx12_statics[i];

      if (!sb->live)
      {
         if (!dx12_upload_buffer(DX12_STATIC_BUFFER_BYTES, &sb->resource, &sb->map, &sb->va))
            return 0;
         sb->used    = 0;
         sb->freed   = 0;
         sb->indexes = (unsigned char)(indexes != 0);
         sb->live    = 1;
      }
      else if (sb->indexes != (unsigned char)(indexes != 0))
         continue;

      at = (sb->used + need - 1u) / need * need;
      if (at > DX12_STATIC_BUFFER_BYTES || DX12_STATIC_BUFFER_BYTES - at < (unsigned)bytes)
         continue;

      *buffer = i + 1;          /* 0 is the frame's ring */
      *offset = at;
      sb->used = at + (unsigned)bytes;
      return 1;
   }
   return 0;
}

void d3d12_static_upload(unsigned buffer, unsigned offset, const void *data, size_t bytes)
{
   dx12_static_buffer_t *sb;

   if (!buffer || buffer > DX12_MAX_STATIC_BUFFERS || !data || !bytes)
      return;
   sb = &dx12_statics[buffer - 1];
   if (!sb->live || !sb->map || (size_t)offset + bytes > DX12_STATIC_BUFFER_BYTES)
      return;
   memcpy(sb->map + offset, data, bytes);
}

void d3d12_static_free(unsigned buffer, unsigned offset, size_t bytes)
{
   (void)offset;
   if (!buffer || buffer > DX12_MAX_STATIC_BUFFERS || !dx12_statics[buffer - 1].live)
      return;
   dx12_statics[buffer - 1].freed += (unsigned)bytes;
}

/*
================
dx12_ring_alloc_in

A run of bytes in one frame's ring.  The alignment is by division: the
engine aligns its vertexes to their stride, 60 bytes, so that an offset is
a whole base vertex.

When the queue is frames behind, the front end carries on in the ring the
frame being recorded is also taking from (d3d12_frame_handoff), so the
cursor moves in one step: the run and the most its alignment can cost are
taken together, and the run placed inside what came back.
================
*/
static void *dx12_ring_alloc_in(dx12_frame_slot_t *slot, size_t bytes, size_t align,
      unsigned *buffer, unsigned *offset)
{
   unsigned at;

   if (!bytes || bytes > DX12_RING_BYTES || !slot->ringMap)
      return NULL;
   if (!align)
      align = 16;

   /* a cursor already past the end stays there: nothing is added to it */
   if ((unsigned)retro_atomic_load_acquire_int(&slot->ringUsed) > DX12_RING_BYTES)
   {
      dx12_ring_overflows++;
      return NULL;
   }
   at = (unsigned)retro_atomic_fetch_add_int(&slot->ringUsed, (int)(bytes + align));
   if (at + (unsigned)(bytes + align) + DX12_BLOCK_RANGE > DX12_RING_BYTES)
   {
      dx12_ring_overflows++;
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
d3d12_ring_alloc
d3d12_ring_alloc_frame
d3d12_block_alloc

The front end's geometry goes into the ring of the frame it is building;
what the frame adds while it records - indexes, and the blocks - goes into
the ring of the frame being recorded, which after the handoff is the same
buffer.
================
*/
void *d3d12_ring_alloc(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return dx12_ring_alloc_in(&dx12.frames[dx12.allocIndex], bytes, align, buffer, offset);
}

void *d3d12_ring_alloc_frame(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return dx12_ring_alloc_in(&dx12.frames[dx12.frameIndex], bytes, align, buffer, offset);
}

void *d3d12_block_alloc(size_t bytes, D3D12_GPU_VIRTUAL_ADDRESS *va)
{
   dx12_frame_slot_t *slot = &dx12.frames[dx12.frameIndex];
   unsigned offset = 0;
   void *p = dx12_ring_alloc_in(slot, bytes, DX12_BLOCK_ALIGN, NULL, &offset);

   if (p && va)
      *va = slot->ringVA + offset;
   return p;
}

/*
================
d3d12_frame_handoff

The frame takes the ring the front end has been writing, and the front end
moves on to a slot whose last frame is off the queue: its ring is about to
be written from the start again.

When every other slot is still in flight - the queue is that many frames
behind, which a load's texture copies ahead of the loading screen's frames
can do - nothing waits.  The front end carries on in the ring it was in,
after what is already there: the GPU reads only what was written before
its frame was submitted, and the ring holds many frames of a loading
screen.  Counted, so a run says how often it came to that.
================
*/
void d3d12_frame_handoff(void)
{
   unsigned i;

   /* what was read back in the frames before, if the queue is past it */
   d3d12_captures_deliver();

   dx12.frameIndex = dx12.allocIndex;
   for (i = 1; i < DX12_FRAMES; i++)
   {
      unsigned n = (dx12.frameIndex + i) % DX12_FRAMES;

      if (d3d12_fence_reached(dx12.frames[n].fenceValue))
      {
         dx12.allocIndex = n;
         retro_atomic_store_release_int(&dx12.frames[n].ringUsed, 0);
         if (dx12.frames[n].tablesUsed > DX12_TABLES_CLEAR)
         {
            memset(dx12.frames[n].tables, 0, DX12_TABLE_SLOTS * sizeof(*dx12.frames[n].tables));
            dx12.frames[n].tablesUsed = 0;
         }
         d3d12_shadows_handoff();
         return;
      }
   }
   dx12.slotsShared++;
   d3d12_shadows_handoff();
}

/* A frame that is not recorded: its segment is written from the start again,
 * unless the last one is still drawn from it for want of a free slot. */
void d3d12_frame_unseen(void)
{
   if (dx12.allocIndex != dx12.frameIndex)
      retro_atomic_store_release_int(&dx12.frames[dx12.allocIndex].ringUsed, 0);
}

unsigned d3d12_slots_shared(void)
{
   return dx12.slotsShared;
}

/*
================
d3d12_buffer_va
================
*/
D3D12_GPU_VIRTUAL_ADDRESS d3d12_buffer_va(unsigned buffer, unsigned *bytes)
{
   if (buffer == 0)
   {
      if (bytes)
         *bytes = DX12_RING_BYTES;
      return dx12.frames[dx12.frameIndex].ringVA;
   }
   if (buffer > DX12_MAX_STATIC_BUFFERS || !dx12_statics[buffer - 1].live)
      return 0;
   if (bytes)
      *bytes = DX12_STATIC_BUFFER_BYTES;
   return dx12_statics[buffer - 1].va;
}

/*
================
d3d12_buffers_init
d3d12_buffers_shutdown
================
*/
int d3d12_buffers_init(void)
{
   unsigned i;

   memset(dx12_statics, 0, sizeof(dx12_statics));
   dx12_ring_overflows = 0;
   for (i = 0; i < DX12_FRAMES; i++)
   {
      dx12_frame_slot_t *slot = &dx12.frames[i];

      if (!dx12_upload_buffer(DX12_RING_BYTES, &slot->ring, &slot->ringMap, &slot->ringVA))
         return 0;
      retro_atomic_store_release_int(&slot->ringUsed, 0);
   }
   dx12.allocIndex = 0;
   dx12.frameIndex = 0;
   return 1;
}

void d3d12_buffers_shutdown(void)
{
   unsigned i;

   for (i = 0; i < DX12_FRAMES; i++)
   {
      if (dx12.frames[i].ring)
         ID3D12Resource_Release(dx12.frames[i].ring);
      dx12.frames[i].ring    = NULL;
      dx12.frames[i].ringMap = NULL;
   }
   for (i = 0; i < DX12_MAX_STATIC_BUFFERS; i++)
   {
      if (dx12_statics[i].resource)
         ID3D12Resource_Release(dx12_statics[i].resource);
   }
   memset(dx12_statics, 0, sizeof(dx12_statics));
}
