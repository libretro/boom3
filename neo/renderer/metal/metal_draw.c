/*
 * metal_draw: recording a draw.
 *
 * Everything a draw binds exists before any draw asks for it: the
 * functions and the vertex layouts from when the backend came up, the
 * state objects from metal_state.c, which keeps its own count of what was
 * not warmed.  Nothing here makes an object of Metal's.
 *
 * The constant blocks are read where the engine side's copy was written,
 * in the frame's ring: a block is bound by its offset in the ring, for
 * both functions, and the ring is the buffer the frame's own geometry is
 * in as well.  A vertex buffer is bound at the block's own offset, so a
 * draw needs no base vertex, which the oldest iOS devices have not got.
 *
 * C89.
 */
#ifdef HAVE_METAL_RENDERER

#include <string.h>

#include "metal_internal.h"

#define GLS_BLEND_BITS   0x000000ffu
#define GLS_DEPTHMASK    0x00000100u
#define GLS_COLOR_MASKS  0x00001e00u

/* the buffers a function can be handed: the vertexes, the view's block,
 * the draw's */
#define MTL_BUFFERS 3

typedef struct mtl_draw_state
{
   /* what the open encoder has, so a draw binds only what changed */
   id       vertexBuffers[MTL_BUFFERS];
   unsigned vertexOffsets[MTL_BUFFERS];
   id       fragmentBuffers[MTL_BUFFERS];
   unsigned fragmentOffsets[MTL_BUFFERS];
   id       textures[MTL_TEXTURE_UNITS];
   id       samplers[MTL_MAX_TEXTURES];
} mtl_draw_state_t;

static mtl_draw_state_t mtl_draws;

/*
================
metal_draw_reset

A new encoder has nothing bound: every binding is made again by the first
draw that wants it.
================
*/
void metal_draw_reset(void)
{
   memset((void *)mtl_draws.vertexBuffers, 0, sizeof(mtl_draws.vertexBuffers));
   memset((void *)mtl_draws.fragmentBuffers, 0, sizeof(mtl_draws.fragmentBuffers));
   memset((void *)mtl_draws.textures, 0, sizeof(mtl_draws.textures));
   memset((void *)mtl_draws.samplers, 0, sizeof(mtl_draws.samplers));
}

/* a buffer for the vertex function, at an offset: the offset alone where
 * the buffer is the one already there */
static void mtl_vertex_buffer(unsigned index, id buffer, unsigned offset)
{
   if (buffer != mtl_draws.vertexBuffers[index])
   {
      MTL_CALL(void, (id, SEL, id, mtl_uint, mtl_uint))(mtl.enc, mtl.sel.setVertexBuffer,
            buffer, (mtl_uint)offset, (mtl_uint)index);
      mtl_draws.vertexBuffers[index] = buffer;
   }
   else if (offset != mtl_draws.vertexOffsets[index])
      MTL_CALL(void, (id, SEL, mtl_uint, mtl_uint))(mtl.enc, mtl.sel.setVertexOffset,
            (mtl_uint)offset, (mtl_uint)index);
   mtl_draws.vertexOffsets[index] = offset;
}

static void mtl_fragment_buffer(unsigned index, id buffer, unsigned offset)
{
   if (buffer != mtl_draws.fragmentBuffers[index])
   {
      MTL_CALL(void, (id, SEL, id, mtl_uint, mtl_uint))(mtl.enc, mtl.sel.setFragmentBuffer,
            buffer, (mtl_uint)offset, (mtl_uint)index);
      mtl_draws.fragmentBuffers[index] = buffer;
   }
   else if (offset != mtl_draws.fragmentOffsets[index])
      MTL_CALL(void, (id, SEL, mtl_uint, mtl_uint))(mtl.enc, mtl.sel.setFragmentOffset,
            (mtl_uint)offset, (mtl_uint)index);
   mtl_draws.fragmentOffsets[index] = offset;
}

/*
================
metal_set_view

The view block, written into the frame's ring once a view.  Every draw in
the view reads it from there.
================
*/
void metal_set_view(const vkb_view_block_t *view)
{
   unsigned offset = 0;
   void *dst;

   if (!view || !mtl.frameOpen || !metal_owner())
      return;
   dst = metal_block_alloc(sizeof(*view), &offset);
   if (!dst)
      return;
   memcpy(dst, view, sizeof(*view));
   mtl.viewOffset = offset;
   mtl.haveView   = 1;
}

/*
================
mtl_bind_textures

The images a function samples, at 2 and up with their samplers at the same
numbers, and at 8 what the in-place pass reads.  Metal draws nothing with
a texture missing or of the wrong kind, so a unit the engine left empty
gets a black texture of the kind the function reads; and so does one
handed an image the pass is drawing into, which cannot be sampled.
================
*/
static void mtl_bind_textures(const vkb_draw_t *draw)
{
   const unsigned color = metal_target_color(), depth = metal_target_depth();
   unsigned i;

   for (i = 0; i < MTL_TEXTURE_UNITS; i++)
   {
      const unsigned image = i < MTL_MAX_TEXTURES ? draw->image[i] : metal_inplace_source();
      const int cube       = i < MTL_MAX_TEXTURES && metal_program_cube(draw->program, i);
      mtl_image_t *im      = metal_image_get(image);
      id tex, sampler;

      if (im && (im->cube != (unsigned char)cube || image == color || image == depth))
         im = NULL;
      tex = im ? im->tex : metal_image_none(cube);
      if (tex != mtl_draws.textures[i])
      {
         MTL_CALL(void, (id, SEL, id, mtl_uint))(mtl.enc, mtl.sel.setFragmentTexture, tex,
               (mtl_uint)(i < MTL_MAX_TEXTURES ? MTL_TEXTURE0 + i : MTL_TEXTURE_INPUT));
         mtl_draws.textures[i] = tex;
      }
      if (i >= MTL_MAX_TEXTURES)
         continue;
      sampler = im && im->sampler ? im->sampler : metal_sampler_none();
      if (sampler != mtl_draws.samplers[i])
      {
         MTL_CALL(void, (id, SEL, id, mtl_uint))(mtl.enc, mtl.sel.setFragmentSampler, sampler,
               (mtl_uint)(MTL_TEXTURE0 + i));
         mtl_draws.samplers[i] = sampler;
      }
   }
}

/*
================
metal_draw
================
*/
void metal_draw(const vkb_draw_t *draw)
{
   mtl_image_t *target;
   id ring, vb = NULL, ib = NULL;
   unsigned blockBytes, offset = 0;
   int fullscreen, covers, haveDepth;
   void *dst;

   if (!draw || !mtl.ready || !mtl.frameOpen || !draw->block
         || draw->program >= VKB_PROGRAM_COUNT || !metal_owner())
      return;

   /* Metal has no depth bounds test: the draw is made without the
    * early-out, which changes no pixel, and counted. */
   if (draw->depthMin > 0.0f)
      mtl.depthBoundsDropped++;
   /* A shadow volume the engine wanted built on the GPU: this backend
    * builds none, and says so (metal_shadows_available). */
   if (draw->shadowVolume)
      mtl.gpuShadowsDropped++;

   fullscreen = metal_program_fullscreen(draw->program);
   if (!fullscreen)
   {
      vb = metal_buffer(draw->vertexBuffer);
      ib = metal_buffer(draw->indexBuffer);
      if (!vb || !ib || !draw->indexCount)
         return;
   }
   /* nothing is drawn through a scissor with nothing in it */
   if (metal_scissor_empty())
      return;

   /* one unblended triangle over everything makes what was there of no use */
   covers = fullscreen && metal_program_covers(draw->program) && !draw->transmit
      && !(draw->stateBits & (GLS_BLEND_BITS | GLS_COLOR_MASKS));
   if (!metal_pass_encoder(covers))
      return;
   target    = metal_image_get(metal_target_color());
   haveDepth = metal_image_get(metal_target_depth()) != NULL;
   if (!target || !metal_state_apply(draw, haveDepth, (enum vkb_format)target->format))
      return;

   /* the block goes into the frame's ring and is read from there */
   blockBytes = draw->blockBytes ? draw->blockBytes : (unsigned)sizeof(vkb_draw_block_t);
   dst = metal_block_alloc(blockBytes, &offset);
   if (!dst)
      return;
   memcpy(dst, draw->block, blockBytes);
   ring = metal_buffer(0);
   mtl_vertex_buffer(MTL_BUFFER_DRAW, ring, offset);
   mtl_fragment_buffer(MTL_BUFFER_DRAW, ring, offset);
   /* The view's block: every draw in the view has the same.  Before a
    * frame's first view there is none, and the functions drawn with then
    * read none; the ring stands in, since Metal wants a buffer there. */
   mtl_vertex_buffer(MTL_BUFFER_VIEW, ring, mtl.haveView ? mtl.viewOffset : 0);
   mtl_fragment_buffer(MTL_BUFFER_VIEW, ring, mtl.haveView ? mtl.viewOffset : 0);

   mtl_bind_textures(draw);

   if (fullscreen)
   {
      /* the triangle comes from the vertex index */
      MTL_CALL(void, (id, SEL, mtl_uint, mtl_uint, mtl_uint))(mtl.enc, mtl.sel.draw,
            (mtl_uint)MTL_PRIMITIVE_TRIANGLE, (mtl_uint)0, (mtl_uint)3);
      return;
   }

   /* the vertexes from where the block starts: no base vertex */
   mtl_vertex_buffer(MTL_BUFFER_VERTEXES, vb, draw->vertexOffset);
   MTL_CALL(void, (id, SEL, mtl_uint, mtl_uint, mtl_uint, id, mtl_uint))(mtl.enc,
         mtl.sel.drawIndexed, (mtl_uint)MTL_PRIMITIVE_TRIANGLE, (mtl_uint)draw->indexCount,
         (mtl_uint)(draw->shortIndexes ? MTL_INDEX_UINT16 : MTL_INDEX_UINT32),
         ib, (mtl_uint)draw->indexOffset);
}

void metal_draw_fullscreen(const vkb_draw_t *draw)
{
   if (draw)
      metal_draw(draw);
}

/*
================
metal_draws_init
metal_draws_shutdown
================
*/
int metal_draws_init(void)
{
   memset(&mtl_draws, 0, sizeof(mtl_draws));
   return 1;
}

void metal_draws_shutdown(void)
{
   memset(&mtl_draws, 0, sizeof(mtl_draws));
}

#endif /* HAVE_METAL_RENDERER */
