/*
 * d3d12_draw: one draw onto the frame's list.
 *
 * A draw is a pipeline state, two constant blocks, a table of textures, a
 * table of samplers and its geometry.  The blocks are addresses in the
 * frame's ring; the textures' views are copied into the slot's run of the
 * shader-visible heap the first time they are drawn with together, and a
 * set of samplers into the sampler heap the first time it is seen, and
 * both are found there after.  Each is put on the list only when it is not what the
 * list already has.
 *
 * C89, and MSVC builds it.
 */
#include <string.h>

#include "d3d12_internal.h"

#define GLS_DEPTHMASK 0x00000100

#define DX12_NOTHING 0xffffffffu

typedef struct dx12_draw_state
{
   /* what the open list has, so a draw sets only what differs */
   ID3D12PipelineState      *pipeline;
   unsigned                  stencilRef;
   unsigned                  views[DX12_TABLE_SRVS];
   unsigned char             haveTable;
   unsigned                  samplerTable;
   unsigned                  vertexBuffer;
   unsigned                  vertexStride;
   unsigned                  indexBuffer;
   float                     depthMin;
   unsigned char             indexShort;

   /* the sampler tables written so far: each a run of DX12_MAX_TEXTURES in
    * the sampler heap, found again by the samplers it holds */
   unsigned char             samplerKeys[DX12_SAMPLER_TABLES][DX12_MAX_TEXTURES];
   unsigned                  samplerTables;
} dx12_draw_state_t;

static dx12_draw_state_t dx12_draws;

/*
================
d3d12_draw_list_reset

A list that was just reset has nothing of the last one's: every binding is
set again by the first draw that wants it.
================
*/
void d3d12_draw_list_reset(void)
{
   dx12_draws.pipeline     = NULL;
   dx12_draws.stencilRef   = DX12_NOTHING;
   dx12_draws.haveTable    = 0;
   dx12_draws.samplerTable = DX12_NOTHING;
   dx12_draws.vertexBuffer = DX12_NOTHING;
   dx12_draws.vertexStride = 0;
   dx12_draws.indexBuffer  = DX12_NOTHING;
   dx12_draws.indexShort   = 0xff;
   dx12_draws.depthMin     = 0.0f;   /* a new list's bounds are 0 to 1 */
}

/*
================
d3d12_set_view

The view block, written into the frame's ring once a view and bound at b0
for every draw in it.
================
*/
void d3d12_set_view(const vkb_view_block_t *view)
{
   D3D12_GPU_VIRTUAL_ADDRESS va = 0;
   void *dst;

   if (!view || !dx12.frameOpen)
      return;
   dst = d3d12_block_alloc(sizeof(*view), &va);
   if (!dst)
      return;
   memcpy(dst, view, sizeof(*view));
   ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(dx12.list, 0, va);
}

/*
================
dx12_table_find

Where the views' table is among the slot's, or would go.
================
*/
static dx12_table_entry_t *dx12_table_find(dx12_frame_slot_t *slot, const unsigned *views)
{
   unsigned i, h = 2166136261u;

   for (i = 0; i < DX12_TABLE_SRVS; i++)
      h = (h ^ views[i]) * 16777619u;
   h ^= h >> 15;
   for (h &= DX12_TABLE_SLOTS - 1; slot->tables[h].table; h = (h + 1) & (DX12_TABLE_SLOTS - 1))
   {
      if (!memcmp(slot->tables[h].key, views, sizeof(slot->tables[h].key)))
         break;
   }
   return &slot->tables[h];
}

/*
================
dx12_bind_textures

The images a draw samples, as a descriptor table at t2, and their samplers
as one at s2.  An image a pass drew into is put in the state a shader
reads it in; the pass's own depth, bound read-only, is in that state
already and is left there.
================
*/
static int dx12_bind_textures(const vkb_draw_t *draw)
{
   unsigned views[DX12_TABLE_SRVS];
   dx12_frame_slot_t *slot = &dx12.frames[dx12.frameIndex];
   unsigned ids[DX12_TABLE_SRVS];
   unsigned char samplers[DX12_MAX_TEXTURES];
   unsigned i, table;

   for (i = 0; i < DX12_MAX_TEXTURES; i++)
      ids[i] = draw->image[i];
   ids[DX12_MAX_TEXTURES] = d3d12_inplace_source();

   for (i = 0; i < DX12_TABLE_SRVS; i++)
   {
      dx12_image_t *im = d3d12_image_get(ids[i]);

      if (!im)
         ids[i] = 0;
      else if (!(im->state & D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
            || (im->state & ~(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_DEPTH_READ)))
         d3d12_image_state(dx12.list, im, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      views[i] = im ? im->viewSerial : 0;
      if (i < DX12_MAX_TEXTURES)
         samplers[i] = im ? im->sampler : 0;
   }

   if (!dx12_draws.haveTable || memcmp(views, dx12_draws.views, sizeof(views)))
   {
      dx12_table_entry_t *kept = dx12_table_find(slot, views);
      UINT base;

      if (!kept->table)
      {
         if (slot->tablesUsed >= DX12_FRAME_TABLES)
            return 0;
         base = (UINT)(dx12.frameIndex * DX12_FRAME_TABLES + slot->tablesUsed) * DX12_TABLE_SRVS;
         for (i = 0; i < DX12_TABLE_SRVS; i++)
            ID3D12Device_CopyDescriptorsSimple(dx12.device, 1,
                  d3d12_heap_cpu(dx12.tableHeap, base + i, dx12.srvSize),
                  d3d12_image_srv(ids[i]), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
         memcpy(kept->key, views, sizeof(kept->key));
         kept->table = ++slot->tablesUsed;
      }
      base = (UINT)(dx12.frameIndex * DX12_FRAME_TABLES + kept->table - 1) * DX12_TABLE_SRVS;
      ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(dx12.list, 2,
            d3d12_heap_gpu(dx12.tableHeap, base, dx12.srvSize));
      memcpy(dx12_draws.views, views, sizeof(views));
      dx12_draws.haveTable = 1;
   }

   /* the sampler set: the last draw's, found, or written once */
   table = dx12_draws.samplerTable;
   if (table != DX12_NOTHING && !memcmp(dx12_draws.samplerKeys[table], samplers, sizeof(samplers)))
      return 1;
   for (table = 0; table < dx12_draws.samplerTables; table++)
   {
      if (!memcmp(dx12_draws.samplerKeys[table], samplers, sizeof(samplers)))
         break;
   }
   if (table == dx12_draws.samplerTables)
   {
      if (table == DX12_SAMPLER_TABLES)
         table = 0;      /* more sets than the heap holds: the first one's samplers */
      else
      {
         for (i = 0; i < DX12_MAX_TEXTURES; i++)
            ID3D12Device_CopyDescriptorsSimple(dx12.device, 1,
                  d3d12_heap_cpu(dx12.samplerHeap, table * DX12_MAX_TEXTURES + i, dx12.samplerSize),
                  d3d12_sampler_cpu(samplers[i]), D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
         memcpy(dx12_draws.samplerKeys[table], samplers, sizeof(samplers));
         dx12_draws.samplerTables++;
      }
   }
   if (table != dx12_draws.samplerTable)
   {
      ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(dx12.list, 3,
            d3d12_heap_gpu(dx12.samplerHeap, table * DX12_MAX_TEXTURES, dx12.samplerSize));
      dx12_draws.samplerTable = table;
   }
   return 1;
}

/*
================
d3d12_draw
================
*/
void d3d12_draw(const vkb_draw_t *draw)
{
   ID3D12PipelineState *pipeline;
   D3D12_GPU_VIRTUAL_ADDRESS va = 0;
   DXGI_FORMAT color = DXGI_FORMAT_UNKNOWN;
   int haveDepth = 0;
   unsigned blockBytes;
   void *dst;

   if (!draw || !dx12.ready || !dx12.frameOpen || !draw->block
         || draw->program >= VKB_PROGRAM_COUNT)
      return;

   /* On a device without the depth bounds test the draw is made without
    * the early-out, which changes no pixel, and counted. */
   if (draw->depthMin > 0.0f && !dx12.depthBounds)
      dx12.depthBoundsDropped++;

   /* a draw that writes depth or stencil needs them bound for writing */
   if (     !(draw->stateBits & GLS_DEPTHMASK)
         || draw->stencil == VKB_STENCIL_SHADOW_PASS
         || draw->stencil == VKB_STENCIL_SHADOW_FAIL
         || draw->stencil == VKB_STENCIL_MARK)
      d3d12_target_depth_writable();

   d3d12_target_open(NULL, NULL, &haveDepth, &color);
   pipeline = d3d12_pipeline(draw, color, haveDepth);
   if (!pipeline)
      return;
   if (pipeline != dx12_draws.pipeline)
   {
      ID3D12GraphicsCommandList_SetPipelineState(dx12.list, pipeline);
      dx12_draws.pipeline = pipeline;
   }
   /* the scene nearer than this hides every fragment of the draw: they
    * are dropped before they shade.  A pipeline made without the test
    * does not read the bounds, so they are set only when one made with it
    * is bound. */
   if (draw->depthMin > 0.0f && haveDepth && dx12.depthBounds
         && draw->depthMin != dx12_draws.depthMin)
   {
      ID3D12GraphicsCommandList1_OMSetDepthBounds(dx12.list1, draw->depthMin, 1.0f);
      dx12_draws.depthMin = draw->depthMin;
   }
   if (draw->stencilRef != dx12_draws.stencilRef)
   {
      ID3D12GraphicsCommandList_OMSetStencilRef(dx12.list, draw->stencilRef);
      dx12_draws.stencilRef = draw->stencilRef;
   }

   /* the block goes into the frame's ring and is read from there */
   blockBytes = draw->blockBytes ? draw->blockBytes : (unsigned)sizeof(vkb_draw_block_t);
   dst = d3d12_block_alloc(blockBytes, &va);
   if (!dst)
      return;
   memcpy(dst, draw->block, blockBytes);
   ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(dx12.list, 1, va);

   if (!dx12_bind_textures(draw))
      return;

   if (d3d12_program_fullscreen(draw->program))
   {
      /* the triangle comes from the vertex index */
      ID3D12GraphicsCommandList_DrawInstanced(dx12.list, 3, 1, 0, 0);
      return;
   }

   {
      const unsigned stride = (draw->layout == VKB_VERTEX_SHADOW) ? 16u : 60u;
      unsigned vbBytes = 0, ibBytes = 0;
      D3D12_GPU_VIRTUAL_ADDRESS vb = d3d12_buffer_va(draw->vertexBuffer, &vbBytes);
      D3D12_GPU_VIRTUAL_ADDRESS ib = d3d12_buffer_va(draw->indexBuffer, &ibBytes);

      if (!vb || (!draw->shadowVolume && (!ib || !draw->indexCount)))
         return;

      /* the stride is the view's, so it is part of what is bound */
      if (draw->vertexBuffer != dx12_draws.vertexBuffer || stride != dx12_draws.vertexStride)
      {
         D3D12_VERTEX_BUFFER_VIEW view;

         view.BufferLocation = vb;
         view.SizeInBytes    = vbBytes;
         view.StrideInBytes  = stride;
         ID3D12GraphicsCommandList_IASetVertexBuffers(dx12.list, 0, 1, &view);
         dx12_draws.vertexBuffer = draw->vertexBuffer;
         dx12_draws.vertexStride = stride;
      }
      if (draw->shadowVolume)
      {
         /* a volume built this frame: its indexes and counts are the build's */
         dx12_draws.indexBuffer = DX12_NOTHING;
         d3d12_shadows_draw(draw);
         return;
      }
      if (     draw->indexBuffer != dx12_draws.indexBuffer
            || draw->shortIndexes != dx12_draws.indexShort)
      {
         D3D12_INDEX_BUFFER_VIEW view;

         view.BufferLocation = ib;
         view.SizeInBytes    = ibBytes;
         view.Format         = draw->shortIndexes ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
         ID3D12GraphicsCommandList_IASetIndexBuffer(dx12.list, &view);
         dx12_draws.indexBuffer = draw->indexBuffer;
         dx12_draws.indexShort  = draw->shortIndexes;
      }

      /* the base vertex comes out of the offset, as on the Vulkan path */
      ID3D12GraphicsCommandList_DrawIndexedInstanced(dx12.list, draw->indexCount, 1,
            draw->indexOffset / (draw->shortIndexes ? 2u : 4u),
            (INT)(draw->vertexOffset / stride), 0);
   }
}

/*
================
d3d12_draw_fullscreen
================
*/
void d3d12_draw_fullscreen(const vkb_draw_t *draw)
{
   if (draw)
      d3d12_draw(draw);
}

/*
================
d3d12_draws_init
d3d12_draws_shutdown
================
*/
int d3d12_draws_init(void)
{
   memset(&dx12_draws, 0, sizeof(dx12_draws));
   d3d12_draw_list_reset();
   return 1;
}

void d3d12_draws_shutdown(void)
{
   memset(&dx12_draws, 0, sizeof(dx12_draws));
}
