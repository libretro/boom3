/*
 * d3d12_image: textures, their samplers, and how texels reach them.
 *
 * A texture lives in a default heap; its texels are written into upload
 * memory and copied across by a command.  Between frames that memory is a
 * staging buffer and the copies are recorded on a list of their own, which
 * goes onto the queue ahead of the next frame; inside a frame - an image
 * the engine loads at the draw that first needs it - the memory is the
 * frame's ring and the copy is recorded on the frame's own list.  Either
 * way the engine's texels are copied once, into memory the GPU reads.
 *
 * Nothing waits for the queue here.  A staging buffer that is full is put
 * aside with the fence value that covers its copies, and another is taken:
 * one whose value the queue has reached, or a new one.  That happens while
 * a level loads, not in play.
 *
 * C89, and MSVC builds it.
 */
#include <string.h>

#include "d3d12_internal.h"

#define DX12_STAGING_BUFFERS 16
#define DX12_STAGING_BYTES   (68u * 1024u * 1024u)
#define DX12_GRAVEYARD       2048

typedef struct dx12_sampler
{
   unsigned char filter;
   unsigned char wrap;
   unsigned char anisotropy;
   unsigned char mips;
   unsigned char used;
} dx12_sampler_t;

typedef struct dx12_staging
{
   ID3D12CommandAllocator *allocator;
   ID3D12Resource         *resource;
   unsigned char          *map;
   unsigned                used;
   UINT64                  fenceValue;   /* its copies are done past this; 0 free */
} dx12_staging_t;

typedef struct dx12_dead
{
   ID3D12Resource *resource;
   UINT64          fenceValue;
} dx12_dead_t;

static dx12_image_t   dx12_images[DX12_MAX_IMAGES];
static dx12_sampler_t dx12_samplers[DX12_MAX_SAMPLERS];
static dx12_staging_t dx12_staging[DX12_STAGING_BUFFERS];
static unsigned       dx12_staging_cur;
static ID3D12GraphicsCommandList *dx12_xfer;   /* the uploads' own list */
static unsigned char  dx12_xfer_open;
static dx12_dead_t    dx12_dead[DX12_GRAVEYARD];
static unsigned       dx12_dead_count;
static unsigned char  dx12_rtv_used[256];
static unsigned char  dx12_dsv_used[32];       /* pairs: writable and read-only */

dx12_image_t *d3d12_image_get(unsigned id)
{
   if (!id || id >= DX12_MAX_IMAGES || !dx12_images[id].used)
      return NULL;
   return &dx12_images[id];
}

D3D12_CPU_DESCRIPTOR_HANDLE d3d12_image_srv(unsigned id)
{
   /* slot 0 holds a null view: an unbound unit reads zeroes */
   if (!d3d12_image_get(id))
      id = 0;
   return d3d12_heap_cpu(dx12.imageHeap, id, dx12.srvSize);
}

D3D12_CPU_DESCRIPTOR_HANDLE d3d12_sampler_cpu(unsigned sampler)
{
   if (sampler >= DX12_MAX_SAMPLERS || !dx12_samplers[sampler].used)
      sampler = 0;
   return d3d12_heap_cpu(dx12.samplerCache, sampler, dx12.samplerSize);
}

/*
================
d3d12_resource_state
d3d12_image_state

A transition, recorded when the state an image is needed in is not the one
the commands so far leave it in.  The state kept is the recorded one, which
is the right one for whatever is recorded next: lists reach the queue in
the order they were recorded.
================
*/
void d3d12_resource_state(ID3D12GraphicsCommandList *list, ID3D12Resource *resource,
      D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
   D3D12_RESOURCE_BARRIER barrier;

   if (from == to || !resource)
      return;
   memset(&barrier, 0, sizeof(barrier));
   barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   barrier.Transition.pResource   = resource;
   barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
   barrier.Transition.StateBefore = from;
   barrier.Transition.StateAfter  = to;
   ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
}

void d3d12_image_state(ID3D12GraphicsCommandList *list, dx12_image_t *im,
      D3D12_RESOURCE_STATES state)
{
   if (!im || im->state == state)
      return;
   d3d12_resource_state(list, im->resource, im->state, state);
   im->state = state;
}

/*
================
dx12_sampler_get

The sampler for a filter, wrap and anisotropy, made once and shared: an
image names one by its index.
================
*/
static unsigned dx12_sampler_get(enum vkb_filter filter, enum vkb_wrap wrap, int anisotropy, int mips)
{
   D3D12_SAMPLER_DESC desc;
   unsigned i;
   unsigned slot = DX12_MAX_SAMPLERS;

   if (anisotropy < 1 || !mips)
      anisotropy = 1;
   if (anisotropy > 16)
      anisotropy = 16;

   for (i = 0; i < DX12_MAX_SAMPLERS; i++)
   {
      if (!dx12_samplers[i].used)
      {
         if (slot == DX12_MAX_SAMPLERS)
            slot = i;
         continue;
      }
      if (     dx12_samplers[i].filter     == (unsigned char)filter
            && dx12_samplers[i].wrap       == (unsigned char)wrap
            && dx12_samplers[i].anisotropy == (unsigned char)anisotropy
            && dx12_samplers[i].mips       == (unsigned char)(mips != 0))
         return i;
   }
   if (slot == DX12_MAX_SAMPLERS)
      return 0;

   memset(&desc, 0, sizeof(desc));
   if (anisotropy > 1)
      desc.Filter = D3D12_FILTER_ANISOTROPIC;
   else
   {
      switch (filter)
      {
         case VKB_FILTER_NEAREST:
            desc.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
            break;
         case VKB_FILTER_LINEAR_NOMIP:
         case VKB_FILTER_LINEAR_MIP_NEAREST:
            desc.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            break;
         case VKB_FILTER_LINEAR:
         default:
            desc.Filter = mips ? D3D12_FILTER_MIN_MAG_MIP_LINEAR
                               : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            break;
      }
   }

   switch (wrap)
   {
      case VKB_WRAP_CLAMP:
         desc.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
         break;
      case VKB_WRAP_CLAMP_TO_ZERO:
      case VKB_WRAP_CLAMP_TO_ZERO_ALPHA:
         desc.AddressU = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
         break;
      case VKB_WRAP_REPEAT:
      default:
         desc.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
         break;
   }
   desc.AddressV = desc.AddressU;
   desc.AddressW = desc.AddressU;
   /* CLAMP_TO_ZERO is a black border with opaque alpha; the alpha variant
    * is black all through */
   desc.BorderColor[3] = (wrap == VKB_WRAP_CLAMP_TO_ZERO) ? 1.0f : 0.0f;
   desc.MaxAnisotropy  = (UINT)anisotropy;
   desc.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
   /* LINEAR_NOMIP reads mip 0 alone; everything else reads the chain */
   desc.MaxLOD = (filter == VKB_FILTER_LINEAR_NOMIP) ? 0.0f : D3D12_FLOAT32_MAX;

   ID3D12Device_CreateSampler(dx12.device, &desc,
         d3d12_heap_cpu(dx12.samplerCache, slot, dx12.samplerSize));

   dx12_samplers[slot].filter     = (unsigned char)filter;
   dx12_samplers[slot].wrap       = (unsigned char)wrap;
   dx12_samplers[slot].anisotropy = (unsigned char)anisotropy;
   dx12_samplers[slot].mips       = (unsigned char)(mips != 0);
   dx12_samplers[slot].used       = 1;
   return slot;
}

/*
================
dx12_bury
dx12_graveyard_poll

A resource the queue may still be reading cannot be released: it is put
aside with the fence value that covers every list recorded so far, and
released once the queue is past it.  Polled as a frame begins.
================
*/
static void dx12_graveyard_poll(void)
{
   unsigned i, kept = 0;

   for (i = 0; i < dx12_dead_count; i++)
   {
      if (d3d12_fence_reached(dx12_dead[i].fenceValue))
         ID3D12Resource_Release(dx12_dead[i].resource);
      else
         dx12_dead[kept++] = dx12_dead[i];
   }
   dx12_dead_count = kept;
}

static void dx12_bury(ID3D12Resource *resource)
{
   if (!resource)
      return;
   if (dx12_dead_count == DX12_GRAVEYARD)
   {
      dx12_graveyard_poll();
      if (dx12_dead_count == DX12_GRAVEYARD)
      {
         /* never seen: images go a level at a time, and frames pass between */
         dx12.stagingSpills++;
         d3d12_fence_wait(dx12_dead[0].fenceValue);
         dx12_graveyard_poll();
      }
   }
   dx12_dead[dx12_dead_count].resource   = resource;
   /* the open uploads and the open frame are the two lists not yet signalled */
   dx12_dead[dx12_dead_count].fenceValue = dx12.fenceNext + 1;
   dx12_dead_count++;
}

void d3d12_resource_bury(ID3D12Resource *resource)
{
   dx12_bury(resource);
}

/*
================
dx12_image_slot
dx12_image_levels
================
*/
static unsigned dx12_image_slot(void)
{
   unsigned i;

   for (i = 1; i < DX12_MAX_IMAGES; i++)
   {
      if (!dx12_images[i].used)
         return i;
   }
   return 0;
}

static int dx12_image_levels(unsigned width, unsigned height, int levels)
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

/* the last serial given to a view; it goes on over a device's end */
static retro_atomic_int_t dx12_view_serials;

static void dx12_image_make_srv(unsigned id)
{
   dx12_image_t *im = &dx12_images[id];
   const dx12_format_t *fmt = d3d12_format((enum vkb_format)im->format);
   D3D12_SHADER_RESOURCE_VIEW_DESC desc;

   memset(&desc, 0, sizeof(desc));
   desc.Format                  = fmt->view;
   desc.Shader4ComponentMapping = fmt->mapping;
   if (im->cube)
   {
      desc.ViewDimension         = D3D12_SRV_DIMENSION_TEXTURECUBE;
      desc.TextureCube.MipLevels = (UINT)im->levels;
   }
   else
   {
      desc.ViewDimension       = D3D12_SRV_DIMENSION_TEXTURE2D;
      desc.Texture2D.MipLevels = (UINT)im->levels;
   }
   ID3D12Device_CreateShaderResourceView(dx12.device, im->resource, &desc,
         d3d12_heap_cpu(dx12.imageHeap, id, dx12.srvSize));
   im->viewSerial = (unsigned)retro_atomic_fetch_add_int(&dx12_view_serials, 1) + 1;
}

/*
================
dx12_texture_make
================
*/
static ID3D12Resource *dx12_texture_make(unsigned width, unsigned height, int levels, int cube,
      DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *resource = NULL;

   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;

   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width            = width;
   desc.Height           = height;
   desc.DepthOrArraySize = (UINT16)(cube ? 6 : 1);
   desc.MipLevels        = (UINT16)levels;
   desc.Format           = format;
   desc.SampleDesc.Count = 1;
   desc.Flags            = flags;

   if (FAILED(ID3D12Device_CreateCommittedResource(dx12.device, &heap, D3D12_HEAP_FLAG_NONE,
         &desc, state, NULL, &dx12_iid_resource, (void **)&resource)))
      return NULL;
   return resource;
}

/*
================
d3d12_image_create
================
*/
unsigned d3d12_image_create(unsigned width, unsigned height, int levels, int cube,
      enum vkb_format format, enum vkb_filter filter, enum vkb_wrap wrap, int anisotropy)
{
   const dx12_format_t *fmt;
   dx12_image_t *im;
   unsigned id;

   if (!dx12.device || !width || !height || (unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   id = dx12_image_slot();
   if (!id)
      return 0;

   fmt = d3d12_format(format);
   im  = &dx12_images[id];
   memset(im, 0, sizeof(*im));
   im->levels   = dx12_image_levels(width, height, levels);
   im->resource = dx12_texture_make(width, height, im->levels, cube, fmt->stored,
         D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
   if (!im->resource)
      return 0;

   im->state   = D3D12_RESOURCE_STATE_COPY_DEST;
   im->width   = width;
   im->height  = height;
   im->cube    = (unsigned char)(cube != 0);
   im->format  = (unsigned char)format;
   im->used    = 1;
   im->sampler = (unsigned char)dx12_sampler_get(filter, wrap, anisotropy, im->levels > 1);
   dx12_image_make_srv(id);
   return id;
}

/*
================
d3d12_target_view_slot
================
*/
unsigned d3d12_target_view_slot(void)
{
   unsigned i;

   /* slot 0 is "no view" */
   for (i = 1; i < sizeof(dx12_rtv_used); i++)
   {
      if (!dx12_rtv_used[i])
      {
         dx12_rtv_used[i] = 1;
         return i;
      }
   }
   return 0;
}

/*
================
d3d12_image_create_target

An image a pass draws into and a later pass samples.  A depth target gets
two views, the second read-only, which is what lets a pass sample the depth
it is testing against.
================
*/
unsigned d3d12_image_create_target(unsigned width, unsigned height, enum vkb_format format)
{
   const dx12_format_t *fmt;
   dx12_image_t *im;
   unsigned id;
   int depth = (format == VKB_FORMAT_DEPTH);

   if (!dx12.device || !width || !height || (unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   id = dx12_image_slot();
   if (!id)
      return 0;

   fmt = d3d12_format(format);
   im  = &dx12_images[id];
   memset(im, 0, sizeof(*im));

   if (depth)
   {
      unsigned i;

      for (i = 1; i < sizeof(dx12_dsv_used); i++)
      {
         if (!dx12_dsv_used[i])
            break;
      }
      if (i == sizeof(dx12_dsv_used))
         return 0;
      im->resource = dx12_texture_make(width, height, 1, 0, fmt->stored,
            D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE);
      if (!im->resource)
         return 0;
      im->state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
      im->dsv   = i * 2;
      dx12_dsv_used[i] = 1;
      {
         D3D12_DEPTH_STENCIL_VIEW_DESC dsv;

         memset(&dsv, 0, sizeof(dsv));
         dsv.Format        = DXGI_FORMAT_D24_UNORM_S8_UINT;
         dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
         ID3D12Device_CreateDepthStencilView(dx12.device, im->resource, &dsv,
               d3d12_heap_cpu(dx12.depthHeap, im->dsv, dx12.dsvSize));
         dsv.Flags = D3D12_DSV_FLAG_READ_ONLY_DEPTH | D3D12_DSV_FLAG_READ_ONLY_STENCIL;
         ID3D12Device_CreateDepthStencilView(dx12.device, im->resource, &dsv,
               d3d12_heap_cpu(dx12.depthHeap, im->dsv + 1, dx12.dsvSize));
      }
   }
   else
   {
      im->rtv = d3d12_target_view_slot();
      if (!im->rtv)
         return 0;
      im->resource = dx12_texture_make(width, height, 1, 0, fmt->stored,
            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      if (!im->resource)
      {
         dx12_rtv_used[im->rtv] = 0;
         return 0;
      }
      im->state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
      ID3D12Device_CreateRenderTargetView(dx12.device, im->resource, NULL,
            d3d12_heap_cpu(dx12.targetHeap, im->rtv, dx12.rtvSize));
   }

   im->width   = width;
   im->height  = height;
   im->levels  = 1;
   im->format  = (unsigned char)format;
   im->target  = 1;
   im->used    = 1;
   /* a target is sampled whole and clamped; there is no mip chain */
   im->sampler = (unsigned char)dx12_sampler_get(VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0, 0);
   dx12_image_make_srv(id);
   return id;
}

/*
================
d3d12_image_wrap

A resource another module owns, entered in the table so a draw can sample
it by number: the frame image, which the bloom's bright pass reads when the
scene was drawn straight into it.  The entry holds its own reference and
its own view, and it is where the resource's state is kept from then on, so
that a draw sampling it and a pass drawing into it read and write the one
record.
================
*/
unsigned d3d12_image_wrap(ID3D12Resource *resource, unsigned width, unsigned height,
      enum vkb_format format, D3D12_RESOURCE_STATES state)
{
   dx12_image_t *im;
   unsigned id;

   if (!resource || (unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   id = dx12_image_slot();
   if (!id)
      return 0;

   im = &dx12_images[id];
   memset(im, 0, sizeof(*im));
   ID3D12Resource_AddRef(resource);
   im->resource = resource;
   im->state    = state;
   im->width    = width;
   im->height   = height;
   im->levels   = 1;
   im->format   = (unsigned char)format;
   im->target   = 1;
   im->used     = 1;
   im->sampler  = (unsigned char)dx12_sampler_get(VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0, 0);
   dx12_image_make_srv(id);
   return id;
}

/*
================
d3d12_image_destroy
d3d12_image_filter
================
*/
void d3d12_image_destroy(unsigned image)
{
   dx12_image_t *im = d3d12_image_get(image);

   if (!im)
      return;
   if (im->rtv)
      dx12_rtv_used[im->rtv] = 0;
   if (im->dsv)
      dx12_dsv_used[im->dsv / 2] = 0;
   dx12_bury(im->resource);
   memset(im, 0, sizeof(*im));
}

void d3d12_image_filter(unsigned image, enum vkb_filter filter, enum vkb_wrap wrap,
      int anisotropy)
{
   dx12_image_t *im = d3d12_image_get(image);

   if (im)
      im->sampler = (unsigned char)dx12_sampler_get(filter, wrap, anisotropy, im->levels > 1);
}

/*
================
dx12_staging_take

Upload memory for texels between frames, and the list their copies are
recorded on.  A buffer that cannot take the bytes is put aside with the
fence value its copies finish at and another is taken: one the queue is
done with, or a new one.
================
*/
static int dx12_staging_usable(dx12_staging_t *st)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   D3D12_RANGE none;
   void *p = NULL;

   if (st->resource)
   {
      if (!d3d12_fence_reached(st->fenceValue))
         return 0;
      st->fenceValue = 0;
      st->used       = 0;
      ID3D12CommandAllocator_Reset(st->allocator);
      return 1;
   }

   if (FAILED(ID3D12Device_CreateCommandAllocator(dx12.device, D3D12_COMMAND_LIST_TYPE_DIRECT,
         &dx12_iid_allocator, (void **)&st->allocator)))
      return 0;

   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_UPLOAD;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = DX12_STAGING_BYTES;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   if (FAILED(ID3D12Device_CreateCommittedResource(dx12.device, &heap, D3D12_HEAP_FLAG_NONE,
         &desc, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &dx12_iid_resource,
         (void **)&st->resource)) || !st->resource)
      return 0;
   none.Begin = 0;
   none.End   = 0;
   if (FAILED(ID3D12Resource_Map(st->resource, 0, &none, &p)) || !p)
      return 0;
   st->map        = (unsigned char *)p;
   st->used       = 0;
   st->fenceValue = 0;
   return 1;
}

void d3d12_uploads_flush(void)
{
   dx12_graveyard_poll();
   if (!dx12_xfer_open)
      return;
   dx12_staging[dx12_staging_cur].fenceValue = d3d12_submit(dx12_xfer);
   dx12_xfer_open = 0;
}

static unsigned char *dx12_staging_take(unsigned bytes, unsigned *offset, ID3D12Resource **resource)
{
   dx12_staging_t *st = &dx12_staging[dx12_staging_cur];
   unsigned i;

   if (bytes > DX12_STAGING_BYTES)
      return NULL;

   if (!dx12_xfer_open || st->used + bytes > DX12_STAGING_BYTES)
   {
      /* this buffer's copies go to the queue; find one to carry on in */
      d3d12_uploads_flush();
      for (i = 0; i < DX12_STAGING_BUFFERS; i++)
      {
         unsigned n = (dx12_staging_cur + i) % DX12_STAGING_BUFFERS;

         if (dx12_staging_usable(&dx12_staging[n]))
         {
            dx12_staging_cur = n;
            break;
         }
      }
      if (i == DX12_STAGING_BUFFERS)
      {
         /* every one in flight: a load faster than the queue.  Counted. */
         st = &dx12_staging[dx12_staging_cur];
         dx12.stagingSpills++;
         d3d12_fence_wait(st->fenceValue);
         if (!dx12_staging_usable(st))
            return NULL;
      }
      st = &dx12_staging[dx12_staging_cur];
      if (FAILED(ID3D12GraphicsCommandList_Reset(dx12_xfer, st->allocator, NULL)))
         return NULL;
      dx12_xfer_open = 1;
   }

   *offset   = st->used;
   *resource = st->resource;
   st->used += bytes;
   return st->map + *offset;
}

/*
================
d3d12_image_upload

One level of one face.  The rows go into upload memory at the pitch D3D12
wants a copy's source in - a multiple of 256 bytes - and a command copies
them into the texture.
================
*/
int d3d12_image_upload(unsigned image, int level, int face, const void *data, size_t bytes)
{
   dx12_image_t *im = d3d12_image_get(image);
   const dx12_format_t *fmt;
   ID3D12GraphicsCommandList *list;
   ID3D12Resource *source = NULL;
   D3D12_TEXTURE_COPY_LOCATION dst, src;
   unsigned char *to;
   const unsigned char *from = (const unsigned char *)data;
   unsigned width, height, rows, rowBytes, pitch, need, offset = 0;
   unsigned y;
   int i;

   if (!im || !data || im->target || level < 0 || level >= im->levels
         || face < 0 || face >= (im->cube ? 6 : 1))
      return 0;
   if (!d3d12_owner())
      return 0;

   fmt    = d3d12_format((enum vkb_format)im->format);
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
   if ((size_t)rows * rowBytes > bytes)
      return 0;

   pitch = (rowBytes + 255u) & ~255u;
   need  = (pitch * rows + 511u) & ~511u;

   if (dx12.frameOpen)
   {
      /* loaded at the draw that needs it: the frame's ring and list */
      unsigned buffer = 0;

      to = (unsigned char *)d3d12_ring_alloc_frame(need, 512, &buffer, &offset);
      source = dx12.frames[dx12.frameIndex].ring;
      list   = dx12.list;
   }
   else
   {
      to   = dx12_staging_take(need, &offset, &source);
      list = dx12_xfer;
   }
   if (!to)
      return 0;

   for (y = 0; y < rows; y++)
      memcpy(to + (size_t)y * pitch, from + (size_t)y * rowBytes, rowBytes);

   d3d12_image_state(list, im, D3D12_RESOURCE_STATE_COPY_DEST);

   memset(&dst, 0, sizeof(dst));
   dst.pResource        = im->resource;
   dst.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dst.SubresourceIndex = (UINT)(level + face * im->levels);

   memset(&src, 0, sizeof(src));
   src.pResource                          = source;
   src.Type                               = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   src.PlacedFootprint.Offset             = offset;
   src.PlacedFootprint.Footprint.Format   = fmt->stored;
   /* a block format's footprint is in whole blocks */
   src.PlacedFootprint.Footprint.Width    = fmt->block ? ((width + 3) & ~3u) : width;
   src.PlacedFootprint.Footprint.Height   = fmt->block ? ((height + 3) & ~3u) : height;
   src.PlacedFootprint.Footprint.Depth    = 1;
   src.PlacedFootprint.Footprint.RowPitch = pitch;

   ID3D12GraphicsCommandList_CopyTextureRegion(list, &dst, 0, 0, 0, &src, NULL);
   return 1;
}

/*
================
d3d12_images_init
d3d12_images_shutdown
================
*/
int d3d12_images_init(void)
{
   D3D12_SHADER_RESOURCE_VIEW_DESC none;

   memset(dx12_images, 0, sizeof(dx12_images));
   memset(dx12_samplers, 0, sizeof(dx12_samplers));
   memset(dx12_staging, 0, sizeof(dx12_staging));
   memset(dx12_rtv_used, 0, sizeof(dx12_rtv_used));
   memset(dx12_dsv_used, 0, sizeof(dx12_dsv_used));
   dx12_staging_cur = 0;
   dx12_xfer_open   = 0;
   dx12_dead_count  = 0;

   /* the null view an unbound unit is given */
   memset(&none, 0, sizeof(none));
   none.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
   none.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
   none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
   none.Texture2D.MipLevels     = 1;
   ID3D12Device_CreateShaderResourceView(dx12.device, NULL, &none,
         d3d12_heap_cpu(dx12.imageHeap, 0, dx12.srvSize));

   /* sampler 0, what an unbound unit is given */
   dx12_sampler_get(VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0, 0);

   if (!dx12_staging_usable(&dx12_staging[0]))
      return 0;
   if (FAILED(ID3D12Device_CreateCommandList(dx12.device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT,
         dx12_staging[0].allocator, NULL, &dx12_iid_list, (void **)&dx12_xfer)))
      return 0;
   ID3D12GraphicsCommandList_Close(dx12_xfer);
   return 1;
}

void d3d12_images_shutdown(void)
{
   unsigned i;

   for (i = 1; i < DX12_MAX_IMAGES; i++)
   {
      if (dx12_images[i].used && dx12_images[i].resource)
         ID3D12Resource_Release(dx12_images[i].resource);
   }
   for (i = 0; i < dx12_dead_count; i++)
      ID3D12Resource_Release(dx12_dead[i].resource);
   if (dx12_xfer)
      ID3D12GraphicsCommandList_Release(dx12_xfer);
   dx12_xfer = NULL;
   for (i = 0; i < DX12_STAGING_BUFFERS; i++)
   {
      if (dx12_staging[i].resource)
         ID3D12Resource_Release(dx12_staging[i].resource);
      if (dx12_staging[i].allocator)
         ID3D12CommandAllocator_Release(dx12_staging[i].allocator);
   }
   memset(dx12_images, 0, sizeof(dx12_images));
   memset(dx12_samplers, 0, sizeof(dx12_samplers));
   memset(dx12_staging, 0, sizeof(dx12_staging));
   dx12_dead_count = 0;
}
