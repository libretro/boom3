/*
 * d3d9_buffer: where the geometry lives.
 *
 * Two kinds, as on the other native backends:
 *
 *   static   a few large buffers the GPU reads from, carved into blocks
 *            the engine's vertex cache names by buffer and offset and
 *            uploads once.  Static geometry is drawn with a base vertex
 *            out of a shared buffer rather than bound per surface, so a
 *            level's surfaces cost a handful of bindings between them.
 *
 *   ring     the frame's own data, written by the front end while the
 *            frame before it is drawn.  Two sets of dynamic buffers taken
 *            in turn: a set is locked with DISCARD when the front end
 *            moves to it - which hands it fresh memory whatever the GPU
 *            is still reading - and stays locked until the handoff, so an
 *            allocation is a pointer and an add and nothing is copied.
 *
 * Direct3D 9 has no buffer that is both: a vertex buffer and an index
 * buffer are different objects, and an index buffer holds one width of
 * index.  So where the other backends have one kind of static index buffer
 * and one ring, this one has static index buffers of each width and a ring
 * of three - vertexes, 16-bit indexes, 32-bit indexes.  The engine side
 * says which a block is for when it asks: vkb_static_alloc's indexes
 * argument is 2 for 16-bit indexes, and a ring allocation aligned to 2 or
 * to 4 bytes is one of indexes of that width (vk_backend.h).
 *
 * Constants need no buffer at all: shader model 3 reads registers, which
 * d3d9_draw.c sets from the engine's blocks.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d9_internal.h"

#define DX9_MAX_STATIC_BUFFERS 64
#define DX9_STATIC_BUFFER_BYTES (16u * 1024u * 1024u)

/* What one frame's own vertexes are written into: the other backends'
 * figure, which is what a heavy frame of this game asks for.  The indexes
 * that go through the ring are the GUI's and other per-frame geometry's,
 * a small part of that. */
#define DX9_RING_VERTEX_BYTES (8738u * 3840u)
#define DX9_RING_INDEX_BYTES  (4u * 1024u * 1024u)

enum
{
   DX9_KIND_VERTEX = 0,
   DX9_KIND_INDEX32,     /* vkb_static_alloc's indexes == 1 */
   DX9_KIND_INDEX16,     /* and == 2 */
   DX9_KIND_COUNT
};

typedef struct dx9_static_buffer
{
   IDirect3DVertexBuffer9 *vb;
   IDirect3DIndexBuffer9  *ib;
   unsigned      used;        /* bytes handed out from the front */
   unsigned      freed;       /* bytes handed back, for the report alone */
   unsigned char kind;
   unsigned char live;
} dx9_static_buffer_t;

typedef struct dx9_ring_buffer
{
   IDirect3DVertexBuffer9 *vb;
   IDirect3DIndexBuffer9  *ib;
   unsigned char *mapped;         /* while open for writing */
   unsigned       bytes;
   unsigned       used;
   unsigned char  discarded;      /* DISCARD taken since the set was last drawn from */
} dx9_ring_buffer_t;

typedef struct dx9_buffers
{
   dx9_static_buffer_t statics[DX9_MAX_STATIC_BUFFERS];
   dx9_ring_buffer_t   ring[DX9_RINGS][DX9_KIND_COUNT];
   IDirect3DVertexBuffer9 *fullscreen;
   unsigned       writeIndex;     /* the set the front end is writing */
   unsigned       frameIndex;     /* the set the frame is drawn from */
   unsigned       overflows;      /* a buffer that could not take an allocation */
} dx9_buffers_t;

static dx9_buffers_t dx9_buf;

static int dx9_static_kind(int indexes)
{
   return indexes == 2 ? DX9_KIND_INDEX16 : indexes ? DX9_KIND_INDEX32 : DX9_KIND_VERTEX;
}

/*
================
dx9_static_make

A new shared buffer.  Write-only and in the default pool: nothing reads
geometry back, and the device may be a Direct3D9Ex one, which has no
managed pool.
================
*/
static int dx9_static_make(dx9_static_buffer_t *sb, int kind)
{
   HRESULT hr;

   if (kind == DX9_KIND_VERTEX)
      hr = IDirect3DDevice9_CreateVertexBuffer(d3d9.device, DX9_STATIC_BUFFER_BYTES,
            D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &sb->vb, NULL);
   else
      hr = IDirect3DDevice9_CreateIndexBuffer(d3d9.device, DX9_STATIC_BUFFER_BYTES,
            D3DUSAGE_WRITEONLY, kind == DX9_KIND_INDEX16 ? D3DFMT_INDEX16 : D3DFMT_INDEX32,
            D3DPOOL_DEFAULT, &sb->ib, NULL);
   if (FAILED(hr) || (!sb->vb && !sb->ib))
      return 0;
   sb->used  = 0;
   sb->freed = 0;
   sb->kind  = (unsigned char)kind;
   sb->live  = 1;
   return 1;
}

/*
================
d3d9_static_alloc

A block for static geometry.  Blocks are handed out from the front of a
buffer and never moved, which is what lets a surface keep a base vertex for
as long as it is loaded; a level's worth fits in a few buffers.
================
*/
int d3d9_static_alloc(size_t bytes, int indexes, unsigned *buffer, unsigned *offset)
{
   const int kind = dx9_static_kind(indexes);
   unsigned i;
   unsigned align;
   unsigned at;

   if (!d3d9.device || !bytes || !buffer || !offset || bytes > DX9_STATIC_BUFFER_BYTES)
      return 0;

   /* a vertex block starts at a multiple of every stride drawn: 240 is
    * a multiple of the draw vertex's 60 and the shadow vertex's 16, so
    * its offset is a whole base vertex whatever was put before it */
   align = kind == DX9_KIND_VERTEX ? 240u : kind == DX9_KIND_INDEX16 ? 2u : 4u;

   for (i = 0; i < DX9_MAX_STATIC_BUFFERS; i++)
   {
      dx9_static_buffer_t *sb = &dx9_buf.statics[i];

      if (!sb->live)
      {
         int made;

         d3d9_context_enter();
         made = dx9_static_make(sb, kind);
         d3d9_context_leave();
         if (!made)
            return 0;
      }
      else if (sb->kind != (unsigned char)kind)
         continue;

      at = (sb->used + align - 1u) / align * align;
      if (at > DX9_STATIC_BUFFER_BYTES || DX9_STATIC_BUFFER_BYTES - at < (unsigned)bytes)
         continue;

      *buffer = i + 1;          /* 0 is the frame's ring */
      *offset = at;
      sb->used = at + (unsigned)bytes;
      return 1;
   }
   return 0;
}

/*
================
d3d9_static_upload

The block's bytes, locked and written where they lie.
================
*/
void d3d9_static_upload(unsigned buffer, unsigned offset, const void *data, size_t bytes)
{
   dx9_static_buffer_t *sb;
   void *p = NULL;

   if (!buffer || buffer > DX9_MAX_STATIC_BUFFERS || !data || !bytes)
      return;
   sb = &dx9_buf.statics[buffer - 1];
   if (!sb->live || (size_t)offset + bytes > DX9_STATIC_BUFFER_BYTES)
      return;

   /* static geometry loads between frames */
   d3d9_context_enter();
   if (sb->vb)
   {
      if (SUCCEEDED(IDirect3DVertexBuffer9_Lock(sb->vb, offset, (UINT)bytes, &p, 0)) && p)
      {
         memcpy(p, data, bytes);
         IDirect3DVertexBuffer9_Unlock(sb->vb);
      }
   }
   else if (sb->ib)
   {
      if (SUCCEEDED(IDirect3DIndexBuffer9_Lock(sb->ib, offset, (UINT)bytes, &p, 0)) && p)
      {
         memcpy(p, data, bytes);
         IDirect3DIndexBuffer9_Unlock(sb->ib);
      }
   }
   d3d9_context_leave();
}

/*
================
d3d9_static_free

The engine gives a block back when a surface is freed.  Nothing is
reclaimed: blocks are handed out from the front and the buffers are sized
for a level, so reclaiming would mean moving blocks a surface still names
by base vertex.  The bytes are counted so a leak is visible.
================
*/
void d3d9_static_free(unsigned buffer, unsigned offset, size_t bytes)
{
   (void)offset;
   if (!buffer || buffer > DX9_MAX_STATIC_BUFFERS || !dx9_buf.statics[buffer - 1].live)
      return;
   dx9_buf.statics[buffer - 1].freed += (unsigned)bytes;
}

/*
================
dx9_ring_open
dx9_ring_close

Opens one of the ring's buffers for writing.  The first lock since the set
was last drawn from takes DISCARD, which hands back fresh memory whatever
the GPU is still reading of the old; every lock after it takes NOOVERWRITE,
which promises that nothing already handed to the GPU is being written.

The device is taken for the lock and given straight back: writing locked
memory needs no device, and holding it for as long as the buffer stays open
would keep the frontend's own thread out for the whole of the front end.
================
*/
static int dx9_ring_open(dx9_ring_buffer_t *rb)
{
   const DWORD flags = rb->discarded ? D3DLOCK_NOOVERWRITE : D3DLOCK_DISCARD;
   void *p = NULL;
   HRESULT hr;

   if (rb->mapped)
      return 1;
   if (!rb->vb && !rb->ib)
      return 0;

   d3d9_context_enter();
   if (rb->vb)
      hr = IDirect3DVertexBuffer9_Lock(rb->vb, 0, 0, &p, flags);
   else
      hr = IDirect3DIndexBuffer9_Lock(rb->ib, 0, 0, &p, flags);
   d3d9_context_leave();
   if (FAILED(hr) || !p)
      return 0;

   rb->mapped    = (unsigned char *)p;
   rb->discarded = 1;
   return 1;
}

static void dx9_ring_close(dx9_ring_buffer_t *rb)
{
   if (!rb->mapped)
      return;
   d3d9_context_enter();
   if (rb->vb)
      IDirect3DVertexBuffer9_Unlock(rb->vb);
   else
      IDirect3DIndexBuffer9_Unlock(rb->ib);
   d3d9_context_leave();
   rb->mapped = NULL;
}

/*
================
dx9_ring_alloc_in

A run of bytes in one set of the ring.  The alignment says what it is a run
of (see the head of the file).  Returns where to write it and names it for
a draw; NULL when the buffer is full, which the caller reports rather than
growing anything.
================
*/
static void *dx9_ring_alloc_in(unsigned set, size_t bytes, size_t align,
      unsigned *buffer, unsigned *offset)
{
   dx9_ring_buffer_t *rb;
   unsigned at;

   if (!align)
      align = 16;
   rb = &dx9_buf.ring[set][align == 2 ? DX9_KIND_INDEX16 : align == 4 ? DX9_KIND_INDEX32 : DX9_KIND_VERTEX];

   if (!bytes || bytes > rb->bytes)
      return NULL;
   if (!dx9_ring_open(rb))
      return NULL;

   /* by division: the engine aligns its vertexes to their stride, which is
    * 60 bytes and no power of two, so that an offset is a whole base vertex */
   at = (rb->used + (unsigned)align - 1u) / (unsigned)align * (unsigned)align;
   if (at > rb->bytes || rb->bytes - at < (unsigned)bytes)
   {
      dx9_buf.overflows++;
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
d3d9_ring_alloc
d3d9_ring_alloc_frame

The front end's geometry goes into the set of the frame it is building,
which stays open until the handoff because nothing reads it until then.
What the engine side adds while a frame is being drawn - the indexes of
geometry that has none in a static buffer - goes into the set being drawn
from, and d3d9_ring_commit closes it again before a draw reads it.
================
*/
void *d3d9_ring_alloc(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return dx9_ring_alloc_in(dx9_buf.writeIndex, bytes, align, buffer, offset);
}

void *d3d9_ring_alloc_frame(size_t bytes, size_t align, unsigned *buffer, unsigned *offset)
{
   return dx9_ring_alloc_in(dx9_buf.frameIndex, bytes, align, buffer, offset);
}

/*
================
d3d9_ring_commit

Closes the frame's buffers so the draw that follows may read them: a draw
may not read a buffer that is locked.  Closing one that is not open costs a
test.
================
*/
void d3d9_ring_commit(void)
{
   unsigned k;

   for (k = 0; k < DX9_KIND_COUNT; k++)
      dx9_ring_close(&dx9_buf.ring[dx9_buf.frameIndex][k]);
}

/*
================
d3d9_frame_handoff

The frame takes the set the front end has been writing, and the front end
moves on to the other.  The set is closed here: what the front end wrote
has to be readable before the frame's draws read it.
================
*/
void d3d9_frame_handoff(void)
{
   unsigned k;

   if (!d3d9.device)
      return;

   d3d9_context_enter();
   for (k = 0; k < DX9_KIND_COUNT; k++)
      dx9_ring_close(&dx9_buf.ring[dx9_buf.writeIndex][k]);
   dx9_buf.frameIndex = dx9_buf.writeIndex;
   dx9_buf.writeIndex = (dx9_buf.writeIndex + 1) % DX9_RINGS;

   /* the set the front end moves to is written from the start again, and
    * its first lock takes DISCARD */
   for (k = 0; k < DX9_KIND_COUNT; k++)
   {
      dx9_buf.ring[dx9_buf.writeIndex][k].used      = 0;
      dx9_buf.ring[dx9_buf.writeIndex][k].discarded = 0;
   }
   /* And its vertexes are locked for the front end now, while this thread
    * has the device to itself: the front end's next frame may be built
    * while the render thread draws this one, and locking at its first
    * allocation would have this thread wait for the device until that
    * frame is done. */
   dx9_ring_open(&dx9_buf.ring[dx9_buf.writeIndex][DX9_KIND_VERTEX]);
   d3d9_context_leave();

   /* and what was read back in the frames before is looked for */
   d3d9_captures_deliver();
}

/* A frame that is not recorded: its set is written from the start again. */
void d3d9_frame_unseen(void)
{
   unsigned k;

   for (k = 0; k < DX9_KIND_COUNT; k++)
      dx9_buf.ring[dx9_buf.writeIndex][k].used = 0;
}

/*
================
d3d9_vertex_buffer
d3d9_index_buffer
d3d9_fullscreen_buffer

The objects a draw's buffer numbers name.
================
*/
IDirect3DVertexBuffer9 *d3d9_vertex_buffer(unsigned buffer, unsigned *bytes)
{
   if (buffer == 0)
   {
      *bytes = DX9_RING_VERTEX_BYTES;
      return dx9_buf.ring[dx9_buf.frameIndex][DX9_KIND_VERTEX].vb;
   }
   if (buffer > DX9_MAX_STATIC_BUFFERS || !dx9_buf.statics[buffer - 1].live)
      return NULL;
   *bytes = DX9_STATIC_BUFFER_BYTES;
   return dx9_buf.statics[buffer - 1].vb;
}

IDirect3DIndexBuffer9 *d3d9_index_buffer(unsigned buffer, int shortIndexes)
{
   if (buffer == 0)
      return dx9_buf.ring[dx9_buf.frameIndex][shortIndexes ? DX9_KIND_INDEX16 : DX9_KIND_INDEX32].ib;
   if (buffer > DX9_MAX_STATIC_BUFFERS || !dx9_buf.statics[buffer - 1].live)
      return NULL;
   /* a block of the other width is not in this buffer */
   if (dx9_buf.statics[buffer - 1].kind != (shortIndexes ? DX9_KIND_INDEX16 : DX9_KIND_INDEX32))
      return NULL;
   return dx9_buf.statics[buffer - 1].ib;
}

IDirect3DVertexBuffer9 *d3d9_fullscreen_buffer(void)
{
   return dx9_buf.fullscreen;
}

/*
================
d3d9_buffers_init

The ring's two sets, and the three corners a fullscreen pass is drawn
from: shader model 3 has no vertex index to make them out of.
================
*/
int d3d9_buffers_init(void)
{
   static const float corners[9] = { 0.0f, 0.0f, 0.0f,  2.0f, 0.0f, 0.0f,  0.0f, 2.0f, 0.0f };
   unsigned i;
   void *p = NULL;

   memset(&dx9_buf, 0, sizeof(dx9_buf));

   for (i = 0; i < DX9_RINGS; i++)
   {
      dx9_ring_buffer_t *set = dx9_buf.ring[i];

      set[DX9_KIND_VERTEX].bytes  = DX9_RING_VERTEX_BYTES;
      set[DX9_KIND_INDEX32].bytes = DX9_RING_INDEX_BYTES;
      set[DX9_KIND_INDEX16].bytes = DX9_RING_INDEX_BYTES;
      if (     FAILED(IDirect3DDevice9_CreateVertexBuffer(d3d9.device, DX9_RING_VERTEX_BYTES,
                  D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT,
                  &set[DX9_KIND_VERTEX].vb, NULL))
            || FAILED(IDirect3DDevice9_CreateIndexBuffer(d3d9.device, DX9_RING_INDEX_BYTES,
                  D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFMT_INDEX32, D3DPOOL_DEFAULT,
                  &set[DX9_KIND_INDEX32].ib, NULL))
            || FAILED(IDirect3DDevice9_CreateIndexBuffer(d3d9.device, DX9_RING_INDEX_BYTES,
                  D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT,
                  &set[DX9_KIND_INDEX16].ib, NULL)))
         return 0;
   }

   if (     FAILED(IDirect3DDevice9_CreateVertexBuffer(d3d9.device, sizeof(corners),
               D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &dx9_buf.fullscreen, NULL))
         || !dx9_buf.fullscreen
         || FAILED(IDirect3DVertexBuffer9_Lock(dx9_buf.fullscreen, 0, sizeof(corners), &p, 0))
         || !p)
      return 0;
   memcpy(p, corners, sizeof(corners));
   IDirect3DVertexBuffer9_Unlock(dx9_buf.fullscreen);
   return 1;
}

/*
================
d3d9_buffers_shutdown
================
*/
void d3d9_buffers_shutdown(void)
{
   unsigned i, k;

   for (i = 0; i < DX9_RINGS; i++)
   {
      for (k = 0; k < DX9_KIND_COUNT; k++)
      {
         dx9_ring_buffer_t *rb = &dx9_buf.ring[i][k];

         dx9_ring_close(rb);
         if (rb->vb)
            IDirect3DVertexBuffer9_Release(rb->vb);
         if (rb->ib)
            IDirect3DIndexBuffer9_Release(rb->ib);
      }
   }
   for (i = 0; i < DX9_MAX_STATIC_BUFFERS; i++)
   {
      if (dx9_buf.statics[i].vb)
         IDirect3DVertexBuffer9_Release(dx9_buf.statics[i].vb);
      if (dx9_buf.statics[i].ib)
         IDirect3DIndexBuffer9_Release(dx9_buf.statics[i].ib);
   }
   if (dx9_buf.fullscreen)
      IDirect3DVertexBuffer9_Release(dx9_buf.fullscreen);
   memset(&dx9_buf, 0, sizeof(dx9_buf));
}
