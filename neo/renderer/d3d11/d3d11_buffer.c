/*
 * d3d11_buffer: where the geometry lives.
 *
 * Two kinds, as on the Vulkan backend:
 *
 *   static   a few large buffers the GPU reads from, carved into blocks
 *            the engine's vertex cache names by buffer and offset and
 *            uploads once.  Static geometry is drawn with a base vertex
 *            out of a shared buffer rather than bound per surface, so a
 *            level's surfaces cost a handful of bindings between them.
 *
 *   ring     one buffer the frame's own data is written into, in as many
 *            segments as there are frames in flight.  The front end writes
 *            into the segment of the frame it is building while the GPU
 *            reads the one behind it, so nothing waits and nothing is
 *            allocated during a frame.
 *
 * A ring segment is mapped with NO_OVERWRITE, which promises D3D11 that
 * nothing already read is being written, and discarded once per segment at
 * the point the frame takes it - which is the same promise the Vulkan
 * backend's host-visible ring makes by construction.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d11_internal.h"

#define DX11_MAX_STATIC_BUFFERS 64
#define DX11_STATIC_BUFFER_BYTES (16u * 1024u * 1024u)

/* The segment a frame's own data is written into.  The Vulkan backend's
 * figure, which is what a heavy frame of this game asks for. */
#define DX11_RING_SEGMENT_BYTES (8738u * 3840u)

typedef struct d3d11_static_buffer
{
   ID3D11Buffer *buffer;
   unsigned      used;        /* bytes handed out from the front */
   unsigned      freed;       /* bytes handed back, for the report alone */
   unsigned char indexes;     /* an index buffer, else a vertex buffer */
   unsigned char live;
} d3d11_static_buffer_t;

typedef struct d3d11_buffers
{
   d3d11_static_buffer_t statics[DX11_MAX_STATIC_BUFFERS];

   ID3D11Buffer  *ring;
   unsigned char *ringMapped;     /* the whole ring while a segment is open */
   unsigned       ringSegment;    /* the segment the front end is writing */
   unsigned       ringUsed;       /* bytes used in that segment */
   unsigned       ringFrame;      /* the segment the frame is recording from */
   unsigned       ringFrameUsed;
   unsigned       ringOverflows;  /* a segment that could not take an allocation */
} d3d11_buffers_t;

static d3d11_buffers_t d3d11_buf;

/*
================
d3d11_align_up
================
*/
static unsigned d3d11_align_up(unsigned value, unsigned align)
{
   if (align < 1)
      align = 1;
   return (value + align - 1) & ~(align - 1);
}

/*
================
d3d11_static_make

A new shared buffer.  Vertex and index data are kept in separate buffers
because D3D11 binds them through different slots and a buffer declares
which it is at creation.
================
*/
static int d3d11_static_make(d3d11_static_buffer_t *sb, int indexes)
{
   D3D11_BUFFER_DESC desc;

   memset(&desc, 0, sizeof(desc));
   desc.ByteWidth = DX11_STATIC_BUFFER_BYTES;
   desc.Usage     = D3D11_USAGE_DEFAULT;
   desc.BindFlags = indexes ? D3D11_BIND_INDEX_BUFFER : D3D11_BIND_VERTEX_BUFFER;

   if (FAILED(ID3D11Device_CreateBuffer(d3d11.device, &desc, NULL, &sb->buffer)) || !sb->buffer)
      return 0;

   sb->used    = 0;
   sb->freed   = 0;
   sb->indexes = (unsigned char)(indexes != 0);
   sb->live    = 1;
   return 1;
}

/*
================
d3d11_static_alloc

A block for static geometry.  Blocks are handed out from the front of a
buffer and never moved, which is what lets a surface keep a base vertex
for as long as it is loaded; a level's worth fits in a few buffers.
================
*/
int d3d11_static_alloc(size_t bytes, int indexes, unsigned *buffer, unsigned *offset)
{
   unsigned i;
   unsigned need;

   if (!d3d11.device || !bytes || !buffer || !offset)
      return 0;
   if (bytes > DX11_STATIC_BUFFER_BYTES)
      return 0;

   /* 16 bytes keeps a vertex's float4s aligned and costs nothing */
   need = d3d11_align_up((unsigned)bytes, 16);

   for (i = 0; i < DX11_MAX_STATIC_BUFFERS; i++)
   {
      d3d11_static_buffer_t *sb = &d3d11_buf.statics[i];

      if (!sb->live)
      {
         if (!d3d11_static_make(sb, indexes))
            return 0;
      }
      else if (sb->indexes != (unsigned char)(indexes != 0))
         continue;

      if (DX11_STATIC_BUFFER_BYTES - sb->used < need)
         continue;

      *buffer = i + 1;          /* 0 is no buffer */
      *offset = sb->used;
      sb->used += need;
      return 1;
   }
   return 0;
}

/*
================
d3d11_static_upload
================
*/
void d3d11_static_upload(unsigned buffer, unsigned offset, const void *data, size_t bytes)
{
   D3D11_BOX box;
   d3d11_static_buffer_t *sb;

   if (!buffer || buffer > DX11_MAX_STATIC_BUFFERS || !data || !bytes)
      return;
   sb = &d3d11_buf.statics[buffer - 1];
   if (!sb->live || !sb->buffer)
      return;
   if ((size_t)offset + bytes > DX11_STATIC_BUFFER_BYTES)
      return;

   memset(&box, 0, sizeof(box));
   box.left   = offset;
   box.right  = offset + (UINT)bytes;
   box.top    = 0;
   box.bottom = 1;
   box.front  = 0;
   box.back   = 1;

   ID3D11DeviceContext_UpdateSubresource(d3d11.context, (ID3D11Resource *)sb->buffer,
         0, &box, data, 0, 0);
}

/*
================
d3d11_static_free

The engine gives a block back when a surface is freed.  Nothing is
reclaimed: blocks are handed out from the front and the buffers are sized
for a level, so reclaiming would mean moving blocks a surface still names
by base vertex.  The bytes are counted so a leak is visible.
================
*/
void d3d11_static_free(unsigned buffer, unsigned offset, size_t bytes)
{
   d3d11_static_buffer_t *sb;

   (void)offset;
   if (!buffer || buffer > DX11_MAX_STATIC_BUFFERS)
      return;
   sb = &d3d11_buf.statics[buffer - 1];
   if (!sb->live)
      return;
   sb->freed += (unsigned)bytes;
}

/*
================
d3d11_ring_map

Opens the ring for writing.  NO_OVERWRITE says nothing the GPU has already
been told to read is being written, which holds because the front end only
ever writes the segment of the frame it is building and the GPU is reading
the one behind it.
================
*/
static int d3d11_ring_map(void)
{
   D3D11_MAPPED_SUBRESOURCE mapped;

   if (d3d11_buf.ringMapped)
      return 1;
   if (!d3d11_buf.ring)
      return 0;

   memset(&mapped, 0, sizeof(mapped));
   if (FAILED(ID3D11DeviceContext_Map(d3d11.context, (ID3D11Resource *)d3d11_buf.ring, 0,
         D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped)) || !mapped.pData)
      return 0;

   d3d11_buf.ringMapped = (unsigned char *)mapped.pData;
   return 1;
}

/*
================
d3d11_ring_unmap
================
*/
static void d3d11_ring_unmap(void)
{
   if (!d3d11_buf.ringMapped)
      return;
   ID3D11DeviceContext_Unmap(d3d11.context, (ID3D11Resource *)d3d11_buf.ring, 0);
   d3d11_buf.ringMapped = NULL;
}

/*
================
d3d11_ring_alloc_in

A run of bytes in one segment.  Returns where to write it and names it for
a draw; NULL when the segment is full, which the caller reports rather
than growing anything.
================
*/
static void *d3d11_ring_alloc_in(unsigned segment, unsigned *used, size_t bytes, size_t align,
      unsigned *buffer, unsigned *offset)
{
   unsigned base;
   unsigned at;

   if (!bytes || bytes > DX11_RING_SEGMENT_BYTES)
      return NULL;
   if (!d3d11_ring_map())
      return NULL;

   base = segment * DX11_RING_SEGMENT_BYTES;
   at   = d3d11_align_up(*used, (unsigned)(align ? align : 16));

   if (DX11_RING_SEGMENT_BYTES - at < (unsigned)bytes)
   {
      d3d11_buf.ringOverflows++;
      return NULL;
   }

   *used = at + (unsigned)bytes;
   if (buffer)
      *buffer = 1;                /* the ring is one buffer */
   if (offset)
      *offset = base + at;
   return d3d11_buf.ringMapped + base + at;
}

void *d3d11_ring_alloc(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return d3d11_ring_alloc_in(d3d11_buf.ringSegment, &d3d11_buf.ringUsed,
         bytes, align, buffer, offset);
}

void *d3d11_ring_alloc_frame(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return d3d11_ring_alloc_in(d3d11_buf.ringFrame, &d3d11_buf.ringFrameUsed,
         bytes, align, buffer, offset);
}

/*
================
d3d11_frame_handoff

The frame takes the segment the front end has been writing, and the front
end moves on to the next one.  The ring is closed here: what the front end
wrote has to be visible to the GPU before the frame's commands read it.
================
*/
void d3d11_frame_handoff(void)
{
   d3d11_ring_unmap();

   d3d11_buf.ringFrame     = d3d11_buf.ringSegment;
   d3d11_buf.ringFrameUsed = d3d11_buf.ringUsed;

   d3d11_buf.ringSegment   = (d3d11_buf.ringSegment + 1) % DX11_FRAMES;
   d3d11_buf.ringUsed      = 0;
}

/*
================
d3d11_ring_buffer
d3d11_static_buffer

The objects a draw's buffer numbers name.  A number of 0 is no buffer.
================
*/
ID3D11Buffer *d3d11_ring_buffer(void)
{
   return d3d11_buf.ring;
}

ID3D11Buffer *d3d11_static_buffer(unsigned buffer)
{
   if (!buffer || buffer > DX11_MAX_STATIC_BUFFERS)
      return NULL;
   if (!d3d11_buf.statics[buffer - 1].live)
      return NULL;
   return d3d11_buf.statics[buffer - 1].buffer;
}

/*
================
d3d11_buffers_init
================
*/
int d3d11_buffers_init(void)
{
   D3D11_BUFFER_DESC desc;

   memset(&d3d11_buf, 0, sizeof(d3d11_buf));

   memset(&desc, 0, sizeof(desc));
   desc.ByteWidth      = DX11_RING_SEGMENT_BYTES * DX11_FRAMES;
   desc.Usage          = D3D11_USAGE_DYNAMIC;
   desc.BindFlags      = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_CONSTANT_BUFFER;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

   if (FAILED(ID3D11Device_CreateBuffer(d3d11.device, &desc, NULL, &d3d11_buf.ring))
         || !d3d11_buf.ring)
      return 0;

   return 1;
}

/*
================
d3d11_buffers_shutdown
================
*/
void d3d11_buffers_shutdown(void)
{
   unsigned i;

   d3d11_ring_unmap();

   if (d3d11_buf.ring)
   {
      ID3D11Buffer_Release(d3d11_buf.ring);
      d3d11_buf.ring = NULL;
   }
   for (i = 0; i < DX11_MAX_STATIC_BUFFERS; i++)
   {
      if (d3d11_buf.statics[i].buffer)
         ID3D11Buffer_Release(d3d11_buf.statics[i].buffer);
   }
   memset(&d3d11_buf, 0, sizeof(d3d11_buf));
}
