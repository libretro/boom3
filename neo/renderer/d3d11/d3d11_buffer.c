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
 * The ring is a buffer per frame in flight rather than one buffer in
 * segments, which is what D3D11's map modes want: DISCARD renames a whole
 * buffer, so a segmented ring could not be discarded without clobbering the
 * segments the GPU is still reading.  Each frame's buffer is discarded once
 * when the frame takes it and written with NO_OVERWRITE after, which is the
 * promise the Vulkan backend's host-visible ring makes by construction.
 *
 * Geometry and constants are separate buffers because D3D11 refuses
 * D3D11_BIND_CONSTANT_BUFFER combined with any other bind flag.  Geometry is
 * written by the front end and unmapped at the handover; constants are
 * written while the frame records, so each write maps and unmaps - a draw
 * may not read a buffer that is currently mapped.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d11_internal.h"

#define DX11_MAX_STATIC_BUFFERS 64
#define DX11_STATIC_BUFFER_BYTES (16u * 1024u * 1024u)

/* What one frame's own data is written into.  The Vulkan backend's figure,
 * which is what a heavy frame of this game asks for. */
#define DX11_RING_BYTES (8738u * 3840u)

/* A block's constant range is bound a multiple of 16 constants from its
 * offset, so that much is kept in hand at the end of a buffer.  The Vulkan
 * ring keeps VKB_BLOCK_RANGE for the same reason. */
#define DX11_BLOCK_RANGE 1024u

typedef struct d3d11_static_buffer
{
   ID3D11Buffer *buffer;
   unsigned      used;        /* bytes handed out from the front */
   unsigned      freed;       /* bytes handed back, for the report alone */
   unsigned char indexes;     /* an index buffer, else a vertex buffer */
   unsigned char live;
} d3d11_static_buffer_t;

typedef struct d3d11_ring_buffer
{
   ID3D11Buffer  *buffer;
   unsigned char *mapped;         /* while open for writing */
   unsigned       used;
   unsigned char  discarded;      /* DISCARD taken for this frame */
} d3d11_ring_buffer_t;

typedef struct d3d11_buffers
{
   d3d11_static_buffer_t statics[DX11_MAX_STATIC_BUFFERS];

   /* geometry the front end streams, one buffer per frame in flight */
   d3d11_ring_buffer_t geom[DX11_FRAMES];
   /* the constant blocks a draw reads, likewise */
   d3d11_ring_buffer_t blocks[DX11_FRAMES];

   unsigned       writeIndex;     /* the buffer the front end is writing */
   unsigned       frameIndex;     /* the buffer the frame is recording from */
   unsigned       overflows;      /* a buffer that could not take an allocation */
} d3d11_buffers_t;

static d3d11_buffers_t d3d11_buf;

/*
================
dx11_align_up
================
*/
static unsigned dx11_align_up(unsigned value, unsigned align)
{
   /* by division: the engine aligns its vertices to their stride, which is
    * 60 bytes and no power of two, so that an offset is a whole base vertex */
   if (align < 1)
      align = 1;
   return (value + align - 1) / align * align;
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
   unsigned at;

   if (!d3d11.device || !bytes || !buffer || !offset)
      return 0;
   if (bytes > DX11_STATIC_BUFFER_BYTES)
      return 0;

   /* a vertex block starts at a multiple of every stride drawn: 240 is
    * a multiple of the draw vertex's 60 and the shadow vertex's 16, so
    * its offset is a whole base vertex whatever was put before it */
   need = indexes ? 4u : 240u;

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

      at = (sb->used + need - 1u) / need * need;
      if (at > DX11_STATIC_BUFFER_BYTES || DX11_STATIC_BUFFER_BYTES - at < (unsigned)bytes)
         continue;

      *buffer = i + 1;          /* 0 is no buffer */
      *offset = at;
      sb->used = at + (unsigned)bytes;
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

   /* static geometry loads between frames */
   d3d11_context_enter();
   ID3D11DeviceContext_UpdateSubresource(d3d11.context, (ID3D11Resource *)sb->buffer,
         0, &box, data, 0, 0);
   d3d11_context_leave();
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
dx11_ring_open

Opens one of the ring buffers for writing.  The first write of a frame takes
DISCARD, which renames the buffer and is why each frame has its own rather
than a segment of a shared one; every write after it takes NO_OVERWRITE,
which promises D3D11 that nothing already handed to the GPU is being
written.
================
*/
static int dx11_ring_open(d3d11_ring_buffer_t *rb)
{
   D3D11_MAPPED_SUBRESOURCE mapped;
   D3D11_MAP mode;

   if (rb->mapped)
      return 1;
   if (!rb->buffer)
      return 0;

   mode = rb->discarded ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD;

   /* The front end writes its ring while the frame is being built, which is
    * outside the frame's own hold on the context.  The context is taken for
    * the Map and given straight back: writing mapped memory needs no
    * context, and holding it for as long as the buffer stays open would
    * keep the frontend's own thread out for the whole of the front end -
    * and across a return from retro_run when no frame follows. */
   d3d11_context_enter();
   memset(&mapped, 0, sizeof(mapped));
   if (FAILED(ID3D11DeviceContext_Map(d3d11.context, (ID3D11Resource *)rb->buffer, 0,
         mode, 0, &mapped)) || !mapped.pData)
   {
      d3d11_context_leave();
      return 0;
   }
   d3d11_context_leave();

   rb->mapped    = (unsigned char *)mapped.pData;
   rb->discarded = 1;
   return 1;
}

/*
================
dx11_ring_close
================
*/
static void dx11_ring_close(d3d11_ring_buffer_t *rb)
{
   if (!rb->mapped)
      return;
   d3d11_context_enter();
   ID3D11DeviceContext_Unmap(d3d11.context, (ID3D11Resource *)rb->buffer, 0);
   d3d11_context_leave();
   rb->mapped = NULL;
}

/*
================
dx11_ring_alloc_in

A run of bytes in one ring buffer.  Returns where to write it and names it
for a draw; NULL when the buffer is full, which the caller reports rather
than growing anything.

A block's constant range is bound DX11_BLOCK_RANGE from its offset, so that
much is kept in hand at the end, as the Vulkan ring keeps VKB_BLOCK_RANGE.
================
*/
static void *dx11_ring_alloc_in(d3d11_ring_buffer_t *rb, size_t bytes, size_t align,
      unsigned *buffer, unsigned *offset)
{
   unsigned at;

   if (!bytes || bytes > DX11_RING_BYTES)
      return NULL;
   if (!dx11_ring_open(rb))
      return NULL;

   at = dx11_align_up(rb->used, (unsigned)(align ? align : 16));

   if (at + (unsigned)bytes + DX11_BLOCK_RANGE > DX11_RING_BYTES)
   {
      d3d11_buf.overflows++;
      return NULL;
   }

   rb->used = at + (unsigned)bytes;
   if (buffer)
      *buffer = 0;              /* buffer 0 is the ring, as on the Vulkan path */
   if (offset)
      *offset = at;
   return rb->mapped + at;
}

/*
================
d3d11_ring_alloc

The front end's geometry, into the buffer of the frame it is building.  It
stays open until the handover, because nothing reads it until then.
================
*/
void *d3d11_ring_alloc(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return dx11_ring_alloc_in(&d3d11_buf.geom[d3d11_buf.writeIndex], bytes, align,
         buffer, offset);
}

/*
================
d3d11_ring_alloc_frame

The engine's writes while a frame is being recorded: the indexes of
geometry that has none in a static buffer.  A draw names them as buffer 0
like the rest of the frame's geometry, so they go into the geometry buffer
of the frame being drawn - not the one the front end has moved on to, and
not the block buffer, which D3D11 lets be bound as nothing but constants.
d3d11_ring_commit closes it again before a draw reads it.
================
*/
void *d3d11_ring_alloc_frame(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return dx11_ring_alloc_in(&d3d11_buf.geom[d3d11_buf.frameIndex], bytes, align,
         buffer, offset);
}

/*
================
d3d11_block_alloc

The backend's own writes during a frame's recording: the view block and
each draw's block, in the buffer the constant ranges are bound from.
================
*/
void *d3d11_block_alloc(size_t bytes, size_t align, unsigned *offset)
{
   return dx11_ring_alloc_in(&d3d11_buf.blocks[d3d11_buf.frameIndex], bytes, align,
         NULL, offset);
}

/*
================
d3d11_ring_commit

Closes the frame's two buffers so the draw that follows may read them: a
draw may not read a buffer that is mapped.  Called once a draw's writes are
done; closing one that is not open costs a test.
================
*/
void d3d11_ring_commit(void)
{
   dx11_ring_close(&d3d11_buf.blocks[d3d11_buf.frameIndex]);
   dx11_ring_close(&d3d11_buf.geom[d3d11_buf.frameIndex]);
}

/*
================
d3d11_frame_handoff

The frame takes the buffers the front end has been writing, and the front
end moves on to the next.  The geometry buffer is closed here: what the
front end wrote has to be readable before the frame's commands read it.
================
*/
void d3d11_frame_handoff(void)
{
   dx11_ring_close(&d3d11_buf.geom[d3d11_buf.writeIndex]);

   d3d11_buf.frameIndex = d3d11_buf.writeIndex;
   d3d11_buf.writeIndex = (d3d11_buf.writeIndex + 1) % DX11_FRAMES;

   /* the buffer the front end moves to is written from the start again, and
    * its first write takes DISCARD */
   d3d11_buf.geom[d3d11_buf.writeIndex].used        = 0;
   d3d11_buf.geom[d3d11_buf.writeIndex].discarded   = 0;
   d3d11_buf.blocks[d3d11_buf.frameIndex].used      = 0;
   d3d11_buf.blocks[d3d11_buf.frameIndex].discarded = 0;

   /* And it is mapped for the front end now, while this thread has the
    * context to itself: the handoff comes after the last frame's join and
    * before this one's submit.  The front end's next frame may be built
    * while the render thread records this one - a loading screen swaps more
    * than once in a retro_run - and mapping at its first allocation would
    * have this thread wait for the context until that frame is done.
    * Mapped here, an allocation is a pointer and an add, as it is on the
    * Vulkan ring, and nothing is copied. */
   dx11_ring_open(&d3d11_buf.geom[d3d11_buf.writeIndex]);

   /* and what was read back in the frames before is looked for */
   d3d11_captures_deliver();
}

/* A frame that is not recorded: its buffer is written from the start again. */
void d3d11_frame_unseen(void)
{
   d3d11_buf.geom[d3d11_buf.writeIndex].used = 0;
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
   return d3d11_buf.blocks[d3d11_buf.frameIndex].buffer;
}

ID3D11Buffer *d3d11_static_buffer(unsigned buffer)
{
   /* Buffer 0 is the ring, as it is on the Vulkan path: a draw whose
    * geometry the front end streamed names it that way. */
   if (buffer == 0)
      return d3d11_buf.geom[d3d11_buf.frameIndex].buffer;
   if (buffer > DX11_MAX_STATIC_BUFFERS)
      return NULL;
   if (!d3d11_buf.statics[buffer - 1].live)
      return NULL;
   return d3d11_buf.statics[buffer - 1].buffer;
}

/*
================
dx11_ring_make
================
*/
static int dx11_ring_make(d3d11_ring_buffer_t *rb, UINT bindFlags)
{
   D3D11_BUFFER_DESC desc;

   memset(&desc, 0, sizeof(desc));
   desc.ByteWidth      = DX11_RING_BYTES;
   desc.Usage          = D3D11_USAGE_DYNAMIC;
   desc.BindFlags      = bindFlags;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

   if (FAILED(ID3D11Device_CreateBuffer(d3d11.device, &desc, NULL, &rb->buffer))
         || !rb->buffer)
      return 0;
   return 1;
}

/*
================
d3d11_buffers_init

A geometry buffer and a block buffer per frame in flight.  They are separate
because D3D11 refuses D3D11_BIND_CONSTANT_BUFFER combined with any other
bind flag, and they are per frame because DISCARD renames a whole buffer.
================
*/
int d3d11_buffers_init(void)
{
   unsigned i;

   memset(&d3d11_buf, 0, sizeof(d3d11_buf));

   for (i = 0; i < DX11_FRAMES; i++)
   {
      if (!dx11_ring_make(&d3d11_buf.geom[i],
            D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER))
         return 0;
      if (!dx11_ring_make(&d3d11_buf.blocks[i], D3D11_BIND_CONSTANT_BUFFER))
         return 0;
   }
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

   for (i = 0; i < DX11_FRAMES; i++)
   {
      dx11_ring_close(&d3d11_buf.geom[i]);
      dx11_ring_close(&d3d11_buf.blocks[i]);
      if (d3d11_buf.geom[i].buffer)
         ID3D11Buffer_Release(d3d11_buf.geom[i].buffer);
      if (d3d11_buf.blocks[i].buffer)
         ID3D11Buffer_Release(d3d11_buf.blocks[i].buffer);
   }
   for (i = 0; i < DX11_MAX_STATIC_BUFFERS; i++)
   {
      if (d3d11_buf.statics[i].buffer)
         ID3D11Buffer_Release(d3d11_buf.statics[i].buffer);
   }
   memset(&d3d11_buf, 0, sizeof(d3d11_buf));
}
