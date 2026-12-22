/*
 * d3d12_frame: a frame, from the frontend's sync index to the texture
 * handed back.
 *
 * libretro_d3d12.h, version 2: the core keeps one present texture per sync
 * index, the frontend says which the next frame belongs to and when it is
 * done with it, and the frame is handed over with the fence value its
 * commands finish at.  Nothing is copied and nothing waits on the frame's
 * own commands.
 *
 * C89, and MSVC builds it.
 */
#include <string.h>

#include "d3d12_internal.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_d3d12.h"

typedef struct dx12_frame_image
{
   ID3D12Resource       *resource;
   unsigned              rtv;
   /* The same resource as an image id, which is what a draw samples it by
    * and where its state is kept: one record for the pass that draws into
    * it and the draw that reads it. */
   unsigned              sample;
} dx12_frame_image_t;

typedef struct dx12_frames
{
   dx12_frame_image_t images[DX12_MAX_SYNC];
   unsigned           mask;          /* the sync indices the frontend hands out */
   unsigned           count;         /* images made: one up to the highest index */
   unsigned           index;         /* the index this frame belongs to */
   unsigned           depth;         /* the scene's depth target, an image id */
   unsigned           width;
   unsigned           height;
   unsigned char      engineFormat;  /* enum vkb_format */
   /* What the engine last asked for: the depth range is the viewport's
    * here, so the two are kept and issued together. */
   int                viewportRect[4];
   int                scissorRect[4];
   float              depthRange[2];
   unsigned           targetWidth;   /* the open target's, which the flip uses */
   unsigned           targetHeight;
} dx12_frames_t;

static dx12_frames_t dx12_frames;

/*
================
dx12_frame_images_free
dx12_frame_images_make

The frontend may still be reading a texture, and the queue may still be
writing one: the last signalled value is waited for before any goes.  This
is a resolution or a format change, not a frame.
================
*/
static void dx12_frame_images_free(void)
{
   unsigned i;

   if (dx12.fence && dx12.fenceNext > 1)
      d3d12_fence_wait(dx12.fenceNext - 1);
   for (i = 0; i < DX12_MAX_SYNC; i++)
   {
      if (dx12_frames.images[i].sample)
         d3d12_image_destroy(dx12_frames.images[i].sample);
      dx12_frames.images[i].sample = 0;
      if (dx12_frames.images[i].resource)
         ID3D12Resource_Release(dx12_frames.images[i].resource);
      dx12_frames.images[i].resource = NULL;
   }
   dx12_frames.count = 0;
}

static int dx12_frame_images_make(unsigned width, unsigned height, enum vkb_format format)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   unsigned i, needed = 0;

   /* nothing of the frontend's may still name one of them */
   if (dx12_frames.count && dx12.iface->wait_sync_index)
      dx12.iface->wait_sync_index(dx12.iface->handle);
   dx12_frame_images_free();

   for (i = 0; i < DX12_MAX_SYNC; i++)
   {
      if (dx12_frames.mask & (1u << i))
         needed = i + 1;
   }
   if (!needed)
      return 0;

   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width            = width;
   desc.Height           = height;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.Format           = d3d12_format(format)->stored;
   desc.SampleDesc.Count = 1;
   desc.Flags            = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

   for (i = 0; i < needed; i++)
   {
      dx12_frame_image_t *im = &dx12_frames.images[i];

      if (!(dx12_frames.mask & (1u << i)))
         continue;
      if (!im->rtv)
         im->rtv = d3d12_target_view_slot();
      if (!im->rtv)
         return 0;
      /* in the state the frontend reads it in, which is the one it is
       * handed back in and found in at the next frame */
      if (FAILED(ID3D12Device_CreateCommittedResource(dx12.device, &heap, D3D12_HEAP_FLAG_NONE,
            &desc, dx12.iface->required_state, NULL, &dx12_iid_resource, (void **)&im->resource))
            || !im->resource)
      {
         dx12_frame_images_free();
         return 0;
      }
      ID3D12Device_CreateRenderTargetView(dx12.device, im->resource, NULL,
            d3d12_heap_cpu(dx12.targetHeap, im->rtv, dx12.rtvSize));
      im->sample = d3d12_image_wrap(im->resource, width, height, format,
            dx12.iface->required_state);
      if (!im->sample)
      {
         dx12_frame_images_free();
         return 0;
      }
   }

   dx12_frames.count        = needed;
   dx12_frames.width        = width;
   dx12_frames.height       = height;
   dx12_frames.engineFormat = (unsigned char)format;
   return 1;
}

/*
================
What the target module needs of the frame's own image
================
*/
ID3D12Resource *d3d12_frame_resource(void)
{
   if (dx12_frames.index >= dx12_frames.count)
      return NULL;
   return dx12_frames.images[dx12_frames.index].resource;
}

D3D12_RESOURCE_STATES *d3d12_frame_resource_state(void)
{
   dx12_image_t *image;

   if (dx12_frames.index >= dx12_frames.count || !dx12_frames.images[dx12_frames.index].resource)
      return NULL;
   image = d3d12_image_get(dx12_frames.images[dx12_frames.index].sample);
   return image ? &image->state : NULL;
}

unsigned d3d12_frame_sample_id(void)
{
   if (dx12_frames.index >= dx12_frames.count)
      return 0;
   return dx12_frames.images[dx12_frames.index].sample;
}

unsigned d3d12_frame_rtv(void)
{
   if (dx12_frames.index >= dx12_frames.count)
      return 0;
   return dx12_frames.images[dx12_frames.index].rtv;
}

unsigned d3d12_frame_depth_id(void)
{
   return dx12_frames.depth;
}

enum vkb_format d3d12_frame_engine_format(void)
{
   return (enum vkb_format)dx12_frames.engineFormat;
}

void d3d12_frame_extent(unsigned *width, unsigned *height)
{
   if (width)
      *width = dx12_frames.width;
   if (height)
      *height = dx12_frames.height;
}

void d3d12_frame_target_extent(unsigned width, unsigned height)
{
   dx12_frames.targetWidth  = width;
   dx12_frames.targetHeight = height;
}

/*
================
d3d12_frame_format

The frame image's format, changed between frames when the output changes:
an HDR toggle.
================
*/
int d3d12_frame_format(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   if (dx12_frames.count && format == (enum vkb_format)dx12_frames.engineFormat)
      return 1;
   if (dx12.frameOpen)
      return 0;
   return dx12_frame_images_make(dx12_frames.width, dx12_frames.height, format);
}

/*
================
d3d12_begin_frame

The frontend's sync index, its wait, then the frame's list: the uploads
recorded since the last frame go to the queue first, so the frame's own
commands find the textures written.
================
*/
int d3d12_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat)
{
   static ID3D12DescriptorHeap *heaps[2];
   dx12_frame_slot_t *slot;

   if (!dx12.ready || dx12.frameOpen || !d3d12_owner())
      return 0;

   dx12_frames.index = dx12.iface->get_sync_index(dx12.iface->handle);
   dx12.iface->wait_sync_index(dx12.iface->handle);

   /* The size given is the target's: the frame image's when the frame
    * draws into it, the scene image's when it draws there first - a
    * supersampled scene is larger than the frame it resolves into, and the
    * frame images stay the size the frontend shows. */
   if (target == VKB_TARGET_FRAME && (width != dx12_frames.width || height != dx12_frames.height))
   {
      if (!dx12_frame_images_make(width, height, (enum vkb_format)dx12_frames.engineFormat))
         return 0;
   }
   if (dx12_frames.index >= dx12_frames.count || !dx12_frames.images[dx12_frames.index].resource)
      return 0;

   d3d12_uploads_flush();

   /* The slot's allocator is taken back when its last list is off the
    * queue, which it is unless the front end had to stay in this slot
    * (d3d12_frame_handoff): then the list records on after the others. */
   slot = &dx12.frames[dx12.frameIndex];
   if (     d3d12_fence_reached(slot->fenceValue)
         && FAILED(ID3D12CommandAllocator_Reset(slot->allocator)))
      return 0;
   if (FAILED(ID3D12GraphicsCommandList_Reset(dx12.list, slot->allocator, NULL)))
      return 0;
   dx12.frameOpen = 1;

   /* the frame's shadow volumes, ahead of everything that draws them */
   d3d12_shadows_record();

   heaps[0] = dx12.tableHeap;
   heaps[1] = dx12.samplerHeap;
   ID3D12GraphicsCommandList_SetDescriptorHeaps(dx12.list, 2, heaps);
   ID3D12GraphicsCommandList_SetGraphicsRootSignature(dx12.list, dx12.rootSignature);
   ID3D12GraphicsCommandList_IASetPrimitiveTopology(dx12.list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   d3d12_draw_list_reset();

   dx12_frames.depthRange[0] = 0.0f;
   dx12_frames.depthRange[1] = 1.0f;
   if (!d3d12_target_begin_frame(target, width, height, sceneFormat))
   {
      ID3D12GraphicsCommandList_Close(dx12.list);
      dx12.frameOpen = 0;
      return 0;
   }
   return 1;
}

/*
================
d3d12_end_frame

The frame image into the state the frontend reads it in, the list onto the
queue, and the texture handed over with the fence value that covers it:
the frontend does not read it before the queue is there.
================
*/
int d3d12_end_frame(void)
{
   dx12_frame_image_t *im;
   UINT64 value;

   if (!dx12.frameOpen)
      return 0;

   /* a scene nothing has composited yet goes onto the frame image now */
   d3d12_target_end_frame();

   im = &dx12_frames.images[dx12_frames.index];
   d3d12_image_state(dx12.list, d3d12_image_get(im->sample), dx12.iface->required_state);

   value = d3d12_submit(dx12.list);
   dx12.frames[dx12.frameIndex].fenceValue = value;
   d3d12_captures_submitted(value);
   dx12.frameOpen = 0;

   dx12.iface->set_texture_fenced(dx12.iface->handle, im->resource,
         d3d12_format((enum vkb_format)dx12_frames.engineFormat)->stored, dx12.fence, value);
   return 1;
}

/* The Vulkan backend submits mid-frame here so the GPU starts on the scene
 * early.  Not done yet on this one: the frame is one list. */
void d3d12_flush(void)
{
}

/* the textures are per sync index and the frontend says when it is done
 * with one, so there is nothing to release after a present */
void d3d12_presented(void)
{
}

/*
================
d3d12_viewport
d3d12_scissor
d3d12_depth_range

In window pixels with the origin at the bottom left, as the engine has
them; Direct3D counts from the top, so the flip happens here.
================
*/
static void dx12_viewport_issue(void)
{
   D3D12_VIEWPORT vp;

   if (!dx12.frameOpen)
      return;
   vp.TopLeftX = (FLOAT)dx12_frames.viewportRect[0];
   vp.TopLeftY = (FLOAT)((int)dx12_frames.targetHeight
         - (dx12_frames.viewportRect[1] + dx12_frames.viewportRect[3]));
   vp.Width    = (FLOAT)dx12_frames.viewportRect[2];
   vp.Height   = (FLOAT)dx12_frames.viewportRect[3];
   vp.MinDepth = dx12_frames.depthRange[0];
   vp.MaxDepth = dx12_frames.depthRange[1] > dx12_frames.depthRange[0]
         ? dx12_frames.depthRange[1] : 1.0f;
   ID3D12GraphicsCommandList_RSSetViewports(dx12.list, 1, &vp);
}

void d3d12_frame_scissor(D3D12_RECT *rect)
{
   rect->left   = dx12_frames.scissorRect[0];
   rect->right  = dx12_frames.scissorRect[0] + dx12_frames.scissorRect[2];
   rect->top    = (int)dx12_frames.targetHeight
         - (dx12_frames.scissorRect[1] + dx12_frames.scissorRect[3]);
   rect->bottom = (int)dx12_frames.targetHeight - dx12_frames.scissorRect[1];
   /* within the target: a clear's rectangle has to be */
   if (rect->left < 0)
      rect->left = 0;
   if (rect->top < 0)
      rect->top = 0;
   if (rect->right > (int)dx12_frames.targetWidth)
      rect->right = (int)dx12_frames.targetWidth;
   if (rect->bottom > (int)dx12_frames.targetHeight)
      rect->bottom = (int)dx12_frames.targetHeight;
   if (rect->right < rect->left)
      rect->right = rect->left;
   if (rect->bottom < rect->top)
      rect->bottom = rect->top;
}

void d3d12_viewport(int x, int y, int w, int h)
{
   dx12_frames.viewportRect[0] = x;
   dx12_frames.viewportRect[1] = y;
   dx12_frames.viewportRect[2] = w;
   dx12_frames.viewportRect[3] = h;
   dx12_viewport_issue();
}

void d3d12_scissor(int x, int y, int w, int h)
{
   D3D12_RECT rect;

   dx12_frames.scissorRect[0] = x;
   dx12_frames.scissorRect[1] = y;
   dx12_frames.scissorRect[2] = w < 0 ? 0 : w;
   dx12_frames.scissorRect[3] = h < 0 ? 0 : h;
   if (!dx12.frameOpen)
      return;
   d3d12_frame_scissor(&rect);
   ID3D12GraphicsCommandList_RSSetScissorRects(dx12.list, 1, &rect);
}

void d3d12_depth_range(float near_, float far_)
{
   dx12_frames.depthRange[0] = near_;
   dx12_frames.depthRange[1] = far_;
   dx12_viewport_issue();
}

/*
================
d3d12_clear

Within the scissor, as the engine's clears are and as the Vulkan backend's
are: D3D12's clears take a rectangle.
================
*/
void d3d12_clear(int color, int depth, int stencil, const float rgba[4], unsigned stencilValue)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
   D3D12_CPU_DESCRIPTOR_HANDLE rtv, dsv;
   D3D12_RECT rect;
   int haveDepth = 0;

   if (!dx12.frameOpen)
      return;
   d3d12_frame_scissor(&rect);
   if (rect.right <= rect.left || rect.bottom <= rect.top)
      return;

   if (depth || stencil)
      d3d12_target_depth_writable();
   d3d12_target_open(&rtv, &dsv, &haveDepth, NULL);

   if (color)
      ID3D12GraphicsCommandList_ClearRenderTargetView(dx12.list, rtv, rgba ? rgba : black, 1, &rect);
   if ((depth || stencil) && haveDepth)
      ID3D12GraphicsCommandList_ClearDepthStencilView(dx12.list, dsv,
            (D3D12_CLEAR_FLAGS)((depth ? D3D12_CLEAR_FLAG_DEPTH : 0) | (stencil ? D3D12_CLEAR_FLAG_STENCIL : 0)),
            1.0f, (UINT8)stencilValue, 1, &rect);
}

/*
================
d3d12_frames_init
d3d12_frames_shutdown
================
*/
int d3d12_frames_init(void)
{
   memset(&dx12_frames, 0, sizeof(dx12_frames));
   dx12_frames.mask = dx12.iface->get_sync_index_mask(dx12.iface->handle);
   if (!dx12_frames.mask)
      return 0;
   if (!dx12_frame_images_make(dx12.frameWidth, dx12.frameHeight, VKB_FORMAT_RGBA8))
      return 0;
   dx12_frames.depth = d3d12_image_create_target(dx12.frameWidth, dx12.frameHeight, VKB_FORMAT_DEPTH);
   return dx12_frames.depth != 0;
}

/* the frontend's video driver is another one on the same device: its sync
 * indices may be others, and the state it reads the images in */
int d3d12_frames_restarted(int stateChanged)
{
   unsigned mask = dx12.iface->get_sync_index_mask(dx12.iface->handle);

   if (!mask)
      return 0;
   if (mask == dx12_frames.mask && !stateChanged)
      return 1;
   dx12_frames.mask = mask;
   return dx12_frame_images_make(dx12_frames.width, dx12_frames.height,
         (enum vkb_format)dx12_frames.engineFormat);
}

void d3d12_frames_shutdown(void)
{
   /* the frontend is told the texture is going before it goes */
   if (dx12.iface && dx12_frames.count)
   {
      if (dx12.iface->wait_sync_index)
         dx12.iface->wait_sync_index(dx12.iface->handle);
      dx12_frame_images_free();
   }
   memset(&dx12_frames, 0, sizeof(dx12_frames));
}
