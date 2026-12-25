/*
 * deko3d_draw: one draw onto the frame's command buffer.
 *
 * A draw is its state, two constant blocks, its textures and its geometry.
 * The blocks are addresses in the frame's ring; a texture is two numbers,
 * the image's place in the image set and its sampler's in the sampler set,
 * so the six of them are one small command and nothing is written
 * anywhere for them.  Each is set only when it is not what the command
 * buffer already has.
 */
#include <string.h>

#include "deko3d_internal.h"

#define GLS_DEPTHMASK 0x00000100

#define DKO_NOTHING 0xffffffffu

typedef struct dko_draw_state
{
   /* what the frame's command buffer has, so a draw sets only what differs */
   DkResHandle   textures[DKO_TEXTURE_UNITS];
   unsigned char haveTextures;
   unsigned      vertexBuffer;
   unsigned      indexBuffer;
   unsigned char indexShort;
} dko_draw_state_t;

static dko_draw_state_t dko_draws;

/*
================
deko3d_draw_reset

A frame's command buffer starts with nothing of the last one's assumed:
every binding is set again by the first draw that wants it.
================
*/
void deko3d_draw_reset(void)
{
   dko_draws.haveTextures = 0;
   dko_draws.vertexBuffer = DKO_NOTHING;
   dko_draws.indexBuffer  = DKO_NOTHING;
   dko_draws.indexShort   = 0xff;
}

/* a block for both stages: the shaders of either may read it */
static void dko_block_bind(unsigned binding, DkGpuAddr addr, unsigned bytes)
{
   bytes = (bytes + (DKO_BLOCK_ALIGN - 1u)) & ~(DKO_BLOCK_ALIGN - 1u);
   dkCmdBufBindUniformBuffer(dko.cmd, DkStage_Vertex, binding, addr, bytes);
   dkCmdBufBindUniformBuffer(dko.cmd, DkStage_Fragment, binding, addr, bytes);
}

/*
================
deko3d_set_view

The view block, written into the frame's ring once a view and bound at
binding 0 for every draw in it.
================
*/
void deko3d_set_view(const vkb_view_block_t *view)
{
   DkGpuAddr addr = 0;
   void *dst;

   if (!view || !dko.frameOpen)
      return;
   dst = deko3d_block_alloc(sizeof(*view), &addr);
   if (!dst)
      return;
   memcpy(dst, view, sizeof(*view));
   dko_block_bind(0, addr, (unsigned)sizeof(*view));
}

/*
================
deko3d_draw
================
*/
void deko3d_draw(const vkb_draw_t *draw)
{
   DkResHandle handles[DKO_TEXTURE_UNITS];
   DkGpuAddr addr = 0;
   unsigned blockBytes;
   unsigned i;
   void *dst;

   if (!draw || !dko.ready || !dko.frameOpen || !draw->block
         || draw->program >= VKB_PROGRAM_COUNT)
      return;

   /* a draw that writes depth or stencil ends any sampling of them */
   if (     !(draw->stateBits & GLS_DEPTHMASK)
         || draw->stencil == VKB_STENCIL_SHADOW_PASS
         || draw->stencil == VKB_STENCIL_SHADOW_FAIL
         || draw->stencil == VKB_STENCIL_MARK)
      deko3d_target_depth_writable();

   deko3d_copies_wait();
   dko.drawn = 1;
   if (!deko3d_state_apply(draw, deko3d_target_has_depth()))
      return;

   /* the block goes into the frame's ring and is read from there */
   blockBytes = draw->blockBytes ? draw->blockBytes : (unsigned)sizeof(vkb_draw_block_t);
   dst = deko3d_block_alloc(blockBytes, &addr);
   if (!dst)
      return;
   memcpy(dst, draw->block, blockBytes);
   dko_block_bind(1, addr, blockBytes);

   /* the textures: each an image's number and its sampler's */
   for (i = 0; i < DKO_TEXTURE_UNITS; i++)
   {
      const unsigned id = i < DKO_MAX_TEXTURES ? draw->image[i] : deko3d_inplace_source();
      const dko_image_t *im = deko3d_image_get(id);

      handles[i] = im ? dkMakeTextureHandle(id, im->sampler) : dkMakeTextureHandle(0, 0);
   }
   if (!dko_draws.haveTextures || memcmp(handles, dko_draws.textures, sizeof(handles)))
   {
      dkCmdBufBindTextures(dko.cmd, DkStage_Fragment, DKO_BINDING0, handles, DKO_TEXTURE_UNITS);
      memcpy(dko_draws.textures, handles, sizeof(handles));
      dko_draws.haveTextures = 1;
   }

   if (deko3d_program_fullscreen(draw->program))
   {
      /* the triangle comes from the vertex index */
      dkCmdBufDraw(dko.cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
      return;
   }

   {
      const unsigned stride = (draw->layout == VKB_VERTEX_SHADOW) ? 16u : 60u;
      unsigned vbBytes = 0, ibBytes = 0;
      const DkGpuAddr vb = deko3d_buffer_addr(draw->vertexBuffer, &vbBytes);
      /* a volume built on the GPU has its indexes in the ring */
      const unsigned indexBuffer = draw->shadowVolume ? 0 : draw->indexBuffer;
      const unsigned char indexShort = draw->shadowVolume ? 0 : draw->shortIndexes;
      const DkGpuAddr ib = deko3d_buffer_addr(indexBuffer, &ibBytes);

      if (vb == DK_GPU_ADDR_INVALID || ib == DK_GPU_ADDR_INVALID
            || (!draw->indexCount && !draw->shadowVolume))
         return;

      /* the stride is the layout's, set with it (deko3d_state_apply) */
      if (draw->vertexBuffer != dko_draws.vertexBuffer)
      {
         dkCmdBufBindVtxBuffer(dko.cmd, 0, vb, vbBytes);
         dko_draws.vertexBuffer = draw->vertexBuffer;
      }
      if (     indexBuffer != dko_draws.indexBuffer
            || indexShort != dko_draws.indexShort)
      {
         dkCmdBufBindIdxBuffer(dko.cmd,
               indexShort ? DkIdxFormat_Uint16 : DkIdxFormat_Uint32, ib);
         dko_draws.indexBuffer = indexBuffer;
         dko_draws.indexShort  = indexShort;
      }
      if (draw->shadowVolume)
      {
         deko3d_shadows_draw(draw);
         return;
      }

      /* the base vertex comes out of the offset, as on the Vulkan path */
      dkCmdBufDrawIndexed(dko.cmd, DkPrimitive_Triangles, draw->indexCount, 1,
            draw->indexOffset / (draw->shortIndexes ? 2u : 4u),
            (int32_t)(draw->vertexOffset / stride), 0);
   }
}

/*
================
deko3d_draw_fullscreen
================
*/
void deko3d_draw_fullscreen(const vkb_draw_t *draw)
{
   if (draw)
      deko3d_draw(draw);
}

/*
================
deko3d_draws_init
deko3d_draws_shutdown
================
*/
int deko3d_draws_init(void)
{
   memset(&dko_draws, 0, sizeof(dko_draws));
   deko3d_draw_reset();
   return 1;
}

void deko3d_draws_shutdown(void)
{
   memset(&dko_draws, 0, sizeof(dko_draws));
}
