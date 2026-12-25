/*
 * deko3d_shadow: turbo shadow volumes built by compute at the start of the
 * frame that draws them, as the Vulkan backend builds them (vk_shadow.c).
 *
 * Per volume, one pass over its triangles finds each one's facing from the
 * CPU's face planes and writes the caps of the ones facing away; after a
 * barrier, one pass over its sil edges writes the quads between a facing
 * and a back-facing triangle.  The indexes are
 * R_CreateVertexProgramTurboShadowVolume's, appended by atomic counters in
 * the volume's two indexed indirect draws, so their order varies but not
 * the set: the stencil counts it the same.  Nothing is read back.
 *
 * There is no buffer here and no copy.  What the shaders read - the shadow
 * cache, the surface's indexes, its sil edges and face planes - they read
 * where it lies, and what they write is three runs of the frame's own
 * ring, which the GPU may write as well as read: the facings, the indexes,
 * and the volumes' parameters with the draws in them, which the CPU fills
 * in and compute counts in.  The three are one binding each of the whole
 * ring, and each volume's nine numbers, push constants under Vulkan, say
 * where in it its own begin.
 */
#include <stdlib.h>
#include <string.h>

#include "deko3d_internal.h"

#define DKO_SHADOW_PARM_UINTS 50      /* shadow_build.glsl: floats 0-37, draws at 40 and 45 */
#define DKO_SHADOW_SIL_DRAW   40
#define DKO_SHADOW_CAP_DRAW   45
#define DKO_SHADOW_GROUP      64

/* shadow_build.glsl's bindings */
enum
{
   DKO_SHADOW_CACHE = 0,
   DKO_SHADOW_INDEXES,
   DKO_SHADOW_SIL,
   DKO_SHADOW_FACING,
   DKO_SHADOW_OUT,
   DKO_SHADOW_PARMS,
   DKO_SHADOW_PLANES
};

typedef struct dko_shadow_volume_block
{
   unsigned vertexBase;
   unsigned indexBase;
   unsigned shortIndexes;
   unsigned numFaces;
   unsigned numEdges;
   unsigned silBase;
   unsigned facingBase;
   unsigned parmBase;
   unsigned planeBase;
} dko_shadow_volume_block_t;

typedef struct dko_shadow_job
{
   vkb_shadow_volume_t volume;
   const void         *key;
   DkGpuAddr           parms;       /* its parameters, the draws in them */
} dko_shadow_job_t;

/* the volumes of one frame: the front end fills one set while the frame
 * records from the other */
typedef struct dko_shadow_set
{
   dko_shadow_job_t *jobs;
   unsigned         *slots;         /* key to job number + 1, open addressed */
   unsigned          slotCount;
   unsigned          count;
   unsigned          capacity;
} dko_shadow_set_t;

static struct
{
   dko_shadow_set_t sets[2];
   unsigned         writing;        /* the set the front end queues into */
   unsigned char    built;          /* the frame's set is in its commands */
} dko_shadows;

/*
================
deko3d_shadows_shutdown
================
*/
void deko3d_shadows_shutdown(void)
{
   unsigned i;

   for (i = 0; i < 2; i++)
   {
      free(dko_shadows.sets[i].jobs);
      free(dko_shadows.sets[i].slots);
   }
   memset(&dko_shadows, 0, sizeof(dko_shadows));
}

int deko3d_shadows_available(void)
{
   return dko.ready && DKO_HAVE_COMPUTE;
}

/*
================
dko_shadow_slot
dko_shadow_grow
================
*/
/* the slot holding key, or the empty one it goes in */
static unsigned dko_shadow_slot(const dko_shadow_set_t *set, const void *key)
{
   unsigned i = (unsigned)(((size_t)key >> 4) * 2654435761u) & (set->slotCount - 1);

   while (set->slots[i] && set->jobs[set->slots[i] - 1].key != key)
      i = (i + 1) & (set->slotCount - 1);
   return i;
}

static int dko_shadow_grow(dko_shadow_set_t *set)
{
   unsigned cap = set->capacity ? set->capacity * 2 : 64;
   dko_shadow_job_t *jobs = (dko_shadow_job_t *)realloc(set->jobs, cap * sizeof(*jobs));
   unsigned *slots;
   unsigned i;

   if (!jobs)
      return 0;
   set->jobs = jobs;
   slots = (unsigned *)calloc(cap * 2, sizeof(*slots));
   if (!slots)
      return 0;
   free(set->slots);
   set->slots     = slots;
   set->slotCount = cap * 2;
   set->capacity  = cap;
   for (i = 0; i < set->count; i++)
      set->slots[dko_shadow_slot(set, set->jobs[i].key)] = i + 1;
   return 1;
}

/*
================
deko3d_shadow_queue
deko3d_shadow_find

The front end queues into one set until the handoff; the frame finds its
volumes in the other, once their builds are in its commands.
================
*/
unsigned deko3d_shadow_queue(const void *key, const vkb_shadow_volume_t *volume)
{
   dko_shadow_set_t *set = &dko_shadows.sets[dko_shadows.writing];
   unsigned slot;

   if (!deko3d_shadows_available() || !volume || !volume->numSilEdges || volume->numIndexes < 3)
      return 0;
   if (set->count == set->capacity && !dko_shadow_grow(set))
      return 0;
   slot = dko_shadow_slot(set, key);
   if (set->slots[slot])
      return set->slots[slot];
   set->jobs[set->count].key    = key;
   set->jobs[set->count].volume = *volume;
   set->slots[slot] = ++set->count;
   return set->count;
}

unsigned deko3d_shadow_find(const void *key)
{
   const dko_shadow_set_t *set = &dko_shadows.sets[dko_shadows.writing ^ 1];

   if (!dko_shadows.built || !set->count)
      return 0;
   return set->slots[dko_shadow_slot(set, key)];
}

/*
================
deko3d_shadows_handoff

On the thread that calls retro_run, the render thread joined: the set the
front end filled is the frame's now.
================
*/
void deko3d_shadows_handoff(void)
{
   dko_shadow_set_t *next;

   dko_shadows.writing ^= 1;
   dko_shadows.built    = 0;
   next = &dko_shadows.sets[dko_shadows.writing];
   if (next->slots)
      memset(next->slots, 0, next->slotCount * sizeof(*next->slots));
   next->count = 0;
}

/*
================
dko_shadow_dispatch

One round over the frame's volumes: each one's buffers and its nine
numbers, then a thread per triangle or per sil edge, in groups.
================
*/
static void dko_shadow_dispatch(const dko_shadow_set_t *set, DkGpuAddr blocks, int sil)
{
   const DkShader *shader = deko3d_shadow_shader(sil);
   unsigned i;

   deko3d_pieces(4);
   dkCmdBufBindShaders(dko.cmd, DkStageFlag_Compute, &shader, 1);
   for (i = 0; i < set->count; i++)
   {
      const vkb_shadow_volume_t *v = &set->jobs[i].volume;
      const unsigned threads       = sil ? v->numSilEdges : v->numIndexes / 3;
      DkBufExtents in[3], planes;

      in[DKO_SHADOW_CACHE].addr   = deko3d_buffer_addr(v->vertexBuffer, &in[DKO_SHADOW_CACHE].size);
      in[DKO_SHADOW_INDEXES].addr = deko3d_buffer_addr(v->indexBuffer, &in[DKO_SHADOW_INDEXES].size);
      in[DKO_SHADOW_SIL].addr     = deko3d_buffer_addr(v->silBuffer, &in[DKO_SHADOW_SIL].size);
      planes.addr                 = deko3d_buffer_addr(v->planeBuffer, &planes.size);
      deko3d_pieces(6);
      dkCmdBufBindStorageBuffers(dko.cmd, DkStage_Compute, DKO_SHADOW_CACHE, in, 3);
      dkCmdBufBindStorageBuffers(dko.cmd, DkStage_Compute, DKO_SHADOW_PLANES, &planes, 1);
      dkCmdBufBindUniformBuffer(dko.cmd, DkStage_Compute, 0, blocks + (DkGpuAddr)i * DKO_BLOCK_ALIGN,
            DKO_BLOCK_ALIGN);
      dkCmdBufDispatchCompute(dko.cmd, (threads + DKO_SHADOW_GROUP - 1) / DKO_SHADOW_GROUP, 1, 1);
   }
}

/*
================
deko3d_shadows_record

The frame's volumes, at the head of its commands: the caps round, a
barrier, the sil round, and a barrier the frame's draws are behind.  A
frame whose volumes its ring has no room for builds none, and none are
drawn.
================
*/
void deko3d_shadows_record(void)
{
   dko_shadow_set_t *set = &dko_shadows.sets[dko_shadows.writing ^ 1];
   unsigned buffer = 0, parmOffset = 0, indexOffset = 0, facingOffset = 0;
   unsigned indexes = 0, faces = 0;
   unsigned i, p;
   unsigned char *blocks;
   unsigned *parms;
   DkBufExtents ring[3];
   DkGpuAddr blockAddr = 0;

   if (dko_shadows.built || !set->count)
      return;

   for (i = 0; i < set->count; i++)
   {
      const vkb_shadow_volume_t *v = &set->jobs[i].volume;

      if (     deko3d_buffer_addr(v->vertexBuffer, NULL) == DK_GPU_ADDR_INVALID
            || deko3d_buffer_addr(v->indexBuffer, NULL)  == DK_GPU_ADDR_INVALID
            || deko3d_buffer_addr(v->silBuffer, NULL)    == DK_GPU_ADDR_INVALID
            || deko3d_buffer_addr(v->planeBuffer, NULL)  == DK_GPU_ADDR_INVALID)
         break;
      /* more than the ring holds in all, so the sums cannot wrap */
      if (v->numIndexes > DKO_RING_BYTES / 8 || v->numSilEdges > DKO_RING_BYTES / 24
            || indexes > DKO_RING_BYTES / 4)
         break;
      indexes += (v->numIndexes / 3 + v->numSilEdges) * 6;
      faces   += v->numIndexes / 3;
   }
   blocks = NULL;
   parms  = NULL;
   if (i == set->count)
   {
      blocks = (unsigned char *)deko3d_block_alloc((size_t)set->count * DKO_BLOCK_ALIGN, &blockAddr);
      parms  = (unsigned *)deko3d_ring_alloc_frame((size_t)set->count * DKO_SHADOW_PARM_UINTS * 4, 16,
            &buffer, &parmOffset);
   }
   if (     !blocks || !parms
         || !deko3d_ring_alloc_frame((size_t)indexes * 4, 16, &buffer, &indexOffset)
         || !deko3d_ring_alloc_frame((size_t)faces * 4, 16, &buffer, &facingOffset))
   {
      set->count = 0;
      return;
   }

   /* the ring's own numbers from here: an index, a facing, a parameter */
   indexes = indexOffset / 4;
   faces   = facingOffset / 4;
   ring[0].addr = deko3d_buffer_addr(0, &ring[0].size);
   ring[1]      = ring[2] = ring[0];

   for (i = 0; i < set->count; i++)
   {
      dko_shadow_job_t *job        = &set->jobs[i];
      const vkb_shadow_volume_t *v = &job->volume;
      const unsigned numFaces      = v->numIndexes / 3;
      const unsigned at            = parmOffset + i * DKO_SHADOW_PARM_UINTS * 4;
      dko_shadow_volume_block_t block;
      union { unsigned u[DKO_SHADOW_PARM_UINTS]; float f[DKO_SHADOW_PARM_UINTS]; } parm;

      memset(&parm, 0, sizeof(parm));
      parm.f[0] = v->lightOrigin[0];
      parm.f[1] = v->lightOrigin[1];
      parm.f[2] = v->lightOrigin[2];
      for (p = 0; p < 6; p++)
      {
         const unsigned base = (p < 4 ? 4u : 20u) + (p & 3u);

         parm.f[base]      = v->clipPlanes[p][0];
         parm.f[base + 4]  = v->clipPlanes[p][1];
         parm.f[base + 8]  = v->clipPlanes[p][2];
         parm.f[base + 12] = v->clipPlanes[p][3];
      }
      parm.u[36] = v->cullPlanes & 15u;
      parm.u[37] = (v->cullPlanes >> 4) & 3u;
      parm.u[38] = v->dotOrder;
      /* an indexed draw: count, instances, first index, base vertex, first instance */
      parm.u[DKO_SHADOW_SIL_DRAW + 1] = 1;
      parm.u[DKO_SHADOW_SIL_DRAW + 2] = indexes;
      parm.u[DKO_SHADOW_SIL_DRAW + 3] = v->vertexOffset / 16;
      parm.u[DKO_SHADOW_CAP_DRAW + 1] = 1;
      parm.u[DKO_SHADOW_CAP_DRAW + 2] = indexes + v->numSilEdges * 6;
      parm.u[DKO_SHADOW_CAP_DRAW + 3] = v->vertexOffset / 16;
      memcpy(parms + i * DKO_SHADOW_PARM_UINTS, &parm, sizeof(parm));
      job->parms = ring[0].addr + at;

      block.vertexBase   = v->vertexOffset / 16;
      block.indexBase    = v->indexOffset / (v->shortIndexes ? 2u : 4u);
      block.shortIndexes = v->shortIndexes;
      block.numFaces     = numFaces;
      block.numEdges     = v->numSilEdges;
      block.silBase      = v->silOffset / 16;
      block.facingBase   = faces;
      block.parmBase     = at / 4;
      block.planeBase    = v->planeOffset / 16;
      memcpy(blocks + (size_t)i * DKO_BLOCK_ALIGN, &block, sizeof(block));

      indexes += (numFaces + v->numSilEdges) * 6;
      faces   += numFaces;
   }

   deko3d_pieces(3);
   dko.drawn = 1;
   dkCmdBufBindStorageBuffers(dko.cmd, DkStage_Compute, DKO_SHADOW_FACING, ring, 3);
   dko_shadow_dispatch(set, blockAddr, 0);
   /* the sil round reads the facings the caps round wrote */
   dkCmdBufBarrier(dko.cmd, DkBarrier_Primitives, DkInvalidateFlags_Shader);
   dko_shadow_dispatch(set, blockAddr, 1);
   /* the draws' counts are read by the command processor, from memory and
    * ahead of the commands before them, unless it is held back */
   deko3d_pieces(2);
   dkCmdBufBarrier(dko.cmd, DkBarrier_Full, DkInvalidateFlags_Shader | DkInvalidateFlags_L2Cache);
   dko_shadows.built = 1;
}

/*
================
deko3d_shadows_draw

The volume's sil planes, and its caps when asked for.  The state, the
blocks, the shadow cache as the vertex buffer and the ring as the index
buffer are bound.
================
*/
void deko3d_shadows_draw(const vkb_draw_t *draw)
{
   const dko_shadow_set_t *set = &dko_shadows.sets[dko_shadows.writing ^ 1];
   DkGpuAddr parms;

   if (!dko_shadows.built || draw->shadowVolume > set->count)
      return;
   parms = set->jobs[draw->shadowVolume - 1].parms;
   deko3d_pieces(4);
   dkCmdBufDrawIndexedIndirect(dko.cmd, DkPrimitive_Triangles, parms + DKO_SHADOW_SIL_DRAW * 4);
   if (draw->shadowCaps)
      dkCmdBufDrawIndexedIndirect(dko.cmd, DkPrimitive_Triangles, parms + DKO_SHADOW_CAP_DRAW * 4);
}
