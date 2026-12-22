/*
 * d3d12_shadow: turbo shadow volumes built by compute at the start of the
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
 * The shaders are the Vulkan backend's, as DXIL.  What they read - the
 * shadow cache, the surface's indexes, its sil edges and face planes - is
 * in upload buffers already and is bound where it lies, as root
 * descriptors: t0, t1, t2 and t6.  What they write is three buffers of
 * this module's: the facings at u3, the indexes at u4, and at u5 the
 * volumes' parameters and draws, which the frame copies in from its ring
 * because compute cannot write an upload buffer.  The volume's nine
 * numbers are root constants, where Vulkan has push constants.
 *
 * The queue runs its lists in the order they were submitted, so the three
 * buffers are one set for every frame in flight: a frame's builds and its
 * draws are done before the next frame's builds write over them.
 *
 * C89, and MSVC builds it.
 */
#include <stdlib.h>
#include <string.h>

#include "d3d12_internal.h"

/* The DXBC the backend is tried with where nothing reads DXIL of this make
 * has no compute shaders in the tree: a run that wants these gives the
 * header that holds them. */
#ifdef DX12_SHADERS_DXBC
#ifdef DX12_SHADOW_TEST_HEADER
#include DX12_SHADOW_TEST_HEADER
#define DX12_SHADOW_CAPS   dxbc_shadow_caps_comp
#define DX12_SHADOW_SIL    dxbc_shadow_sil_comp
#define DX12_SHADOW_SPACE  0
#endif
#else
#include "dxil/shadow_caps_comp.h"
#include "dxil/shadow_sil_comp.h"
#define DX12_SHADOW_CAPS   dxil_shadow_caps_comp
#define DX12_SHADOW_SIL    dxil_shadow_sil_comp
/* where Mesa's translator puts a SPIR-V push constant block */
#define DX12_SHADOW_SPACE  30
#endif

#define DX12_SHADOW_PARM_UINTS 50      /* shadow_build.glsl: floats 0-37, draws at 40 and 45 */
#define DX12_SHADOW_SIL_DRAW   40
#define DX12_SHADOW_CAP_DRAW   45
#define DX12_SHADOW_GROUP      64
#define DX12_SHADOW_MAX_BYTES  0x20000000u

/* the root signature's parameters */
enum
{
   DX12_SHADOW_ROOT_VOLUME = 0,
   DX12_SHADOW_ROOT_CACHE,
   DX12_SHADOW_ROOT_INDEXES,
   DX12_SHADOW_ROOT_SIL,
   DX12_SHADOW_ROOT_PLANES,
   DX12_SHADOW_ROOT_FACING,
   DX12_SHADOW_ROOT_OUT,
   DX12_SHADOW_ROOT_PARMS,
   DX12_SHADOW_ROOT_COUNT
};

typedef struct dx12_shadow_volume_block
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
} dx12_shadow_volume_block_t;

typedef struct dx12_shadow_job
{
   const void         *key;
   vkb_shadow_volume_t volume;
   unsigned            facingFirst;
   unsigned            parmOffset;   /* bytes into the parameter buffer */
} dx12_shadow_job_t;

/* the volumes of one frame: the front end fills one set while the frame
 * records from the other */
typedef struct dx12_shadow_set
{
   dx12_shadow_job_t *jobs;
   unsigned          *slots;       /* key to job number + 1, open addressed */
   unsigned           slotCount;
   unsigned           count;
   unsigned           capacity;
} dx12_shadow_set_t;

typedef struct dx12_shadow_buffer
{
   ID3D12Resource       *resource;
   D3D12_GPU_VIRTUAL_ADDRESS va;
   unsigned              bytes;
   D3D12_RESOURCE_STATES state;
} dx12_shadow_buffer_t;

static struct
{
   ID3D12RootSignature    *root;
   ID3D12PipelineState    *caps;
   ID3D12PipelineState    *sil;
   ID3D12CommandSignature *signature;
   dx12_shadow_set_t       sets[2];
   unsigned                writing;     /* the set the front end queues into */
   unsigned char           built;       /* the frame's set is on its list */
   dx12_shadow_buffer_t    facing;
   dx12_shadow_buffer_t    indexes;
   dx12_shadow_buffer_t    parms;
} dx12_shadows;

#ifdef DX12_SHADOW_CAPS

static ID3D12PipelineState *dx12_shadow_pipeline(const unsigned char *code, size_t bytes)
{
   D3D12_COMPUTE_PIPELINE_STATE_DESC desc;
   ID3D12PipelineState *state = NULL;

   memset(&desc, 0, sizeof(desc));
   desc.pRootSignature     = dx12_shadows.root;
   desc.CS.pShaderBytecode = code;
   desc.CS.BytecodeLength  = bytes;
   if (FAILED(ID3D12Device_CreateComputePipelineState(dx12.device, &desc, &dx12_iid_pipeline,
         (void **)&state)))
      return NULL;
   return state;
}

static int dx12_shadow_objects(void)
{
   static const unsigned char srvRegister[4] = { 0, 1, 2, 6 };
   static const unsigned char uavRegister[3] = { 3, 4, 5 };
   D3D12_ROOT_PARAMETER params[DX12_SHADOW_ROOT_COUNT];
   D3D12_ROOT_SIGNATURE_DESC desc;
   D3D12_INDIRECT_ARGUMENT_DESC argument;
   D3D12_COMMAND_SIGNATURE_DESC signature;
   unsigned i;

   memset(params, 0, sizeof(params));
   params[DX12_SHADOW_ROOT_VOLUME].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
   params[DX12_SHADOW_ROOT_VOLUME].Constants.ShaderRegister = 0;
   params[DX12_SHADOW_ROOT_VOLUME].Constants.RegisterSpace  = DX12_SHADOW_SPACE;
   params[DX12_SHADOW_ROOT_VOLUME].Constants.Num32BitValues =
         (UINT)(sizeof(dx12_shadow_volume_block_t) / sizeof(unsigned));
   for (i = 0; i < 4; i++)
   {
      params[DX12_SHADOW_ROOT_CACHE + i].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_SRV;
      params[DX12_SHADOW_ROOT_CACHE + i].Descriptor.ShaderRegister = srvRegister[i];
   }
   for (i = 0; i < 3; i++)
   {
      params[DX12_SHADOW_ROOT_FACING + i].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_UAV;
      params[DX12_SHADOW_ROOT_FACING + i].Descriptor.ShaderRegister = uavRegister[i];
   }
   memset(&desc, 0, sizeof(desc));
   desc.NumParameters = DX12_SHADOW_ROOT_COUNT;
   desc.pParameters   = params;
   dx12_shadows.root  = d3d12_root_create(&desc);
   if (!dx12_shadows.root)
      return 0;

   dx12_shadows.caps = dx12_shadow_pipeline(DX12_SHADOW_CAPS, sizeof(DX12_SHADOW_CAPS));
   dx12_shadows.sil  = dx12_shadow_pipeline(DX12_SHADOW_SIL, sizeof(DX12_SHADOW_SIL));
   if (!dx12_shadows.caps || !dx12_shadows.sil)
      return 0;

   /* a draw's five numbers, as the build leaves them in the parameters */
   memset(&argument, 0, sizeof(argument));
   argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
   memset(&signature, 0, sizeof(signature));
   signature.ByteStride       = 20;
   signature.NumArgumentDescs = 1;
   signature.pArgumentDescs   = &argument;
   if (FAILED(ID3D12Device_CreateCommandSignature(dx12.device, &signature, NULL,
         &dx12_iid_signature, (void **)&dx12_shadows.signature)))
      return 0;
   return dx12_shadows.signature != NULL;
}

#endif

static void dx12_shadow_objects_free(void)
{
   if (dx12_shadows.signature)
      ID3D12CommandSignature_Release(dx12_shadows.signature);
   if (dx12_shadows.caps)
      ID3D12PipelineState_Release(dx12_shadows.caps);
   if (dx12_shadows.sil)
      ID3D12PipelineState_Release(dx12_shadows.sil);
   if (dx12_shadows.root)
      ID3D12RootSignature_Release(dx12_shadows.root);
   dx12_shadows.signature = NULL;
   dx12_shadows.caps      = NULL;
   dx12_shadows.sil       = NULL;
   dx12_shadows.root      = NULL;
}

/*
================
d3d12_shadows_init
d3d12_shadows_shutdown

A device that will not make the two pipelines draws the CPU's volumes, as
before: the backend still comes up.
================
*/
int d3d12_shadows_init(void)
{
   memset(&dx12_shadows, 0, sizeof(dx12_shadows));
#ifdef DX12_SHADOW_CAPS
   if (!dx12_shadow_objects())
      dx12_shadow_objects_free();
#endif
   return 1;
}

void d3d12_shadows_shutdown(void)
{
   unsigned i;

   dx12_shadow_objects_free();
   if (dx12_shadows.facing.resource)
      ID3D12Resource_Release(dx12_shadows.facing.resource);
   if (dx12_shadows.indexes.resource)
      ID3D12Resource_Release(dx12_shadows.indexes.resource);
   if (dx12_shadows.parms.resource)
      ID3D12Resource_Release(dx12_shadows.parms.resource);
   for (i = 0; i < 2; i++)
   {
      free(dx12_shadows.sets[i].jobs);
      free(dx12_shadows.sets[i].slots);
   }
   memset(&dx12_shadows, 0, sizeof(dx12_shadows));
}

int d3d12_shadows_available(void)
{
   return dx12.ready && dx12_shadows.caps && dx12_shadows.sil && dx12_shadows.signature;
}

/*
================
dx12_shadow_slot
dx12_shadow_grow
================
*/
static unsigned dx12_shadow_home(const dx12_shadow_set_t *set, const void *key)
{
   return (unsigned)(((size_t)key >> 4) * 2654435761u) & (set->slotCount - 1);
}

/* the slot holding key, or the empty one it goes in */
static unsigned dx12_shadow_slot(const dx12_shadow_set_t *set, const void *key)
{
   unsigned i = dx12_shadow_home(set, key);

   while (set->slots[i] && set->jobs[set->slots[i] - 1].key != key)
      i = (i + 1) & (set->slotCount - 1);
   return i;
}

static int dx12_shadow_grow(dx12_shadow_set_t *set)
{
   unsigned cap = set->capacity ? set->capacity * 2 : 64;
   dx12_shadow_job_t *jobs = (dx12_shadow_job_t *)realloc(set->jobs, cap * sizeof(*jobs));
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
      set->slots[dx12_shadow_slot(set, set->jobs[i].key)] = i + 1;
   return 1;
}

/*
================
d3d12_shadow_queue
d3d12_shadow_find

The front end queues into one set until the handoff; the frame finds its
volumes in the other, once its builds are on the list.
================
*/
unsigned d3d12_shadow_queue(const void *key, const vkb_shadow_volume_t *volume)
{
   dx12_shadow_set_t *set = &dx12_shadows.sets[dx12_shadows.writing];
   dx12_shadow_job_t *job;
   unsigned slot;

   if (!d3d12_shadows_available() || !volume || !volume->numSilEdges || volume->numIndexes < 3)
      return 0;
   if (set->count == set->capacity && !dx12_shadow_grow(set))
      return 0;
   slot = dx12_shadow_slot(set, key);
   if (set->slots[slot])
      return set->slots[slot];
   job = &set->jobs[set->count];
   memset(job, 0, sizeof(*job));
   job->key    = key;
   job->volume = *volume;
   set->slots[slot] = ++set->count;
   return set->count;
}

unsigned d3d12_shadow_find(const void *key)
{
   const dx12_shadow_set_t *set = &dx12_shadows.sets[dx12_shadows.writing ^ 1];
   unsigned slot;

   if (!dx12_shadows.built || !set->count)
      return 0;
   slot = dx12_shadow_slot(set, key);
   /* a volume the frame's build could not fit has a handle past the built ones */
   return set->slots[slot] <= set->count ? set->slots[slot] : 0;
}

/*
================
dx12_shadow_buffer

A buffer compute writes, of at least so many bytes.  The one it replaces
may still be read by a frame on the queue and goes when the queue is past
it.
================
*/
static int dx12_shadow_buffer(dx12_shadow_buffer_t *buffer, double bytes)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *resource = NULL;
   unsigned size = 0x40000;

   if (bytes <= (double)buffer->bytes)
      return 1;
   if (bytes > (double)DX12_SHADOW_MAX_BYTES)
      return 0;
   while ((double)size < bytes)
      size *= 2;

   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = size;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   desc.Flags            = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
   if (FAILED(ID3D12Device_CreateCommittedResource(dx12.device, &heap, D3D12_HEAP_FLAG_NONE,
         &desc, D3D12_RESOURCE_STATE_COMMON, NULL, &dx12_iid_resource, (void **)&resource))
         || !resource)
      return 0;

   d3d12_resource_bury(buffer->resource);
   buffer->resource = resource;
   buffer->va       = ID3D12Resource_GetGPUVirtualAddress(resource);
   buffer->bytes    = size;
   buffer->state    = D3D12_RESOURCE_STATE_COMMON;
   return 1;
}

static void dx12_shadow_buffer_state(dx12_shadow_buffer_t *buffer, D3D12_RESOURCE_STATES state)
{
   d3d12_resource_state(dx12.list, buffer->resource, buffer->state, state);
   buffer->state = state;
}

/*
================
d3d12_shadows_handoff

On the thread that runs the core, the render thread joined: the set the
front end filled is the frame's now, and the three buffers are made large
enough for it here, where making one is no part of a frame's recording.
A frame whose volumes cannot be held builds none, and none are drawn.
================
*/
void d3d12_shadows_handoff(void)
{
   dx12_shadow_set_t *set = &dx12_shadows.sets[dx12_shadows.writing];
   dx12_shadow_set_t *next;
   double indexes = 0.0, faces = 0.0;
   unsigned i;

   dx12_shadows.writing ^= 1;
   dx12_shadows.built    = 0;
   next = &dx12_shadows.sets[dx12_shadows.writing];
   if (next->slots)
      memset(next->slots, 0, next->slotCount * sizeof(*next->slots));
   next->count = 0;

   if (!set->count)
      return;
   for (i = 0; i < set->count; i++)
   {
      const vkb_shadow_volume_t *v = &set->jobs[i].volume;

      indexes += (double)(v->numIndexes / 3 + v->numSilEdges) * 6.0;
      faces   += (double)(v->numIndexes / 3);
   }
   if (     !dx12_shadow_buffer(&dx12_shadows.indexes, indexes * 4.0)
         || !dx12_shadow_buffer(&dx12_shadows.facing, faces * 4.0)
         || !dx12_shadow_buffer(&dx12_shadows.parms,
               (double)set->count * (double)(DX12_SHADOW_PARM_UINTS * 4)))
      set->count = 0;
}

/*
================
dx12_shadow_dispatch

One round over the frame's volumes: each one's buffers and its nine
numbers, then a thread per triangle or per sil edge, in groups.
================
*/
static void dx12_shadow_dispatch(const dx12_shadow_set_t *set, int sil)
{
   unsigned i;

   for (i = 0; i < set->count; i++)
   {
      const dx12_shadow_job_t *job = &set->jobs[i];
      const vkb_shadow_volume_t *v = &job->volume;
      const unsigned threads       = sil ? v->numSilEdges : v->numIndexes / 3;
      dx12_shadow_volume_block_t block;

      block.vertexBase   = v->vertexOffset / 16;
      block.indexBase    = v->indexOffset / (v->shortIndexes ? 2u : 4u);
      block.shortIndexes = v->shortIndexes;
      block.numFaces     = v->numIndexes / 3;
      block.numEdges     = v->numSilEdges;
      block.silBase      = v->silOffset / 16;
      block.facingBase   = job->facingFirst;
      block.parmBase     = job->parmOffset / 4;
      block.planeBase    = v->planeOffset / 16;

      ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(dx12.list,
            DX12_SHADOW_ROOT_CACHE, d3d12_buffer_va(v->vertexBuffer, NULL));
      ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(dx12.list,
            DX12_SHADOW_ROOT_INDEXES, d3d12_buffer_va(v->indexBuffer, NULL));
      ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(dx12.list,
            DX12_SHADOW_ROOT_SIL, d3d12_buffer_va(v->silBuffer, NULL));
      ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(dx12.list,
            DX12_SHADOW_ROOT_PLANES, d3d12_buffer_va(v->planeBuffer, NULL));
      ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(dx12.list, DX12_SHADOW_ROOT_VOLUME,
            (UINT)(sizeof(block) / sizeof(unsigned)), &block, 0);
      ID3D12GraphicsCommandList_Dispatch(dx12.list,
            (threads + DX12_SHADOW_GROUP - 1) / DX12_SHADOW_GROUP, 1, 1);
   }
}

/*
================
d3d12_shadows_record

The frame's volumes, at the head of its list.  Their parameters and draws
are written into the frame's ring and copied to the buffer compute counts
in; the caps round, a barrier, the sil round, and the indexes and draws are
left in the states the frame draws from.
================
*/
void d3d12_shadows_record(void)
{
   dx12_shadow_set_t *set = &dx12_shadows.sets[dx12_shadows.writing ^ 1];
   D3D12_RESOURCE_BARRIER barrier;
   unsigned buffer = 0, offset = 0;
   unsigned indexes = 0, faces = 0;
   unsigned *parms;
   unsigned i, bytes;

   if (dx12_shadows.built || !set->count || !d3d12_shadows_available())
      return;

   bytes = set->count * DX12_SHADOW_PARM_UINTS * 4;
   parms = (unsigned *)d3d12_ring_alloc_frame(bytes, 16, &buffer, &offset);
   if (!parms)
   {
      set->count = 0;
      return;
   }
   memset(parms, 0, bytes);
   for (i = 0; i < set->count; i++)
   {
      dx12_shadow_job_t *job       = &set->jobs[i];
      const vkb_shadow_volume_t *v = &job->volume;
      const unsigned numFaces      = v->numIndexes / 3;
      unsigned *parm               = parms + i * DX12_SHADOW_PARM_UINTS;
      float *fl                    = (float *)parm;
      unsigned p;

      /* a volume whose data is in no buffer ends the frame's builds: it
       * and the ones after it are not drawn */
      if (     !d3d12_buffer_va(v->vertexBuffer, NULL) || !d3d12_buffer_va(v->indexBuffer, NULL)
            || !d3d12_buffer_va(v->silBuffer, NULL)    || !d3d12_buffer_va(v->planeBuffer, NULL))
         break;
      fl[0] = v->lightOrigin[0];
      fl[1] = v->lightOrigin[1];
      fl[2] = v->lightOrigin[2];
      for (p = 0; p < 6; p++)
      {
         const unsigned base = p < 4 ? 4 : 20;
         const unsigned lane = p < 4 ? p : p - 4;

         fl[base + lane]      = v->clipPlanes[p][0];
         fl[base + 4 + lane]  = v->clipPlanes[p][1];
         fl[base + 8 + lane]  = v->clipPlanes[p][2];
         fl[base + 12 + lane] = v->clipPlanes[p][3];
      }
      parm[36] = v->cullPlanes & 15u;
      parm[37] = (v->cullPlanes >> 4) & 3u;
      parm[38] = v->dotOrder;
      /* an indexed draw: count, instances, first index, base vertex, first instance */
      parm[DX12_SHADOW_SIL_DRAW + 1] = 1;
      parm[DX12_SHADOW_SIL_DRAW + 2] = indexes;
      parm[DX12_SHADOW_SIL_DRAW + 3] = v->vertexOffset / 16;
      parm[DX12_SHADOW_CAP_DRAW + 1] = 1;
      parm[DX12_SHADOW_CAP_DRAW + 2] = indexes + v->numSilEdges * 6;
      parm[DX12_SHADOW_CAP_DRAW + 3] = v->vertexOffset / 16;
      job->facingFirst = faces;
      job->parmOffset  = i * DX12_SHADOW_PARM_UINTS * 4;
      indexes += (numFaces + v->numSilEdges) * 6;
      faces   += numFaces;
   }
   set->count = i;
   if (!set->count)
      return;
   bytes = set->count * DX12_SHADOW_PARM_UINTS * 4;

   dx12_shadow_buffer_state(&dx12_shadows.parms, D3D12_RESOURCE_STATE_COPY_DEST);
   ID3D12GraphicsCommandList_CopyBufferRegion(dx12.list, dx12_shadows.parms.resource, 0,
         dx12.frames[dx12.frameIndex].ring, offset, bytes);
   dx12_shadow_buffer_state(&dx12_shadows.parms, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
   dx12_shadow_buffer_state(&dx12_shadows.facing, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
   dx12_shadow_buffer_state(&dx12_shadows.indexes, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

   ID3D12GraphicsCommandList_SetComputeRootSignature(dx12.list, dx12_shadows.root);
   ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(dx12.list,
         DX12_SHADOW_ROOT_FACING, dx12_shadows.facing.va);
   ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(dx12.list,
         DX12_SHADOW_ROOT_OUT, dx12_shadows.indexes.va);
   ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(dx12.list,
         DX12_SHADOW_ROOT_PARMS, dx12_shadows.parms.va);

   ID3D12GraphicsCommandList_SetPipelineState(dx12.list, dx12_shadows.caps);
   dx12_shadow_dispatch(set, 0);

   /* the sil round reads the facings the caps round wrote */
   memset(&barrier, 0, sizeof(barrier));
   barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
   ID3D12GraphicsCommandList_ResourceBarrier(dx12.list, 1, &barrier);

   ID3D12GraphicsCommandList_SetPipelineState(dx12.list, dx12_shadows.sil);
   dx12_shadow_dispatch(set, 1);

   dx12_shadow_buffer_state(&dx12_shadows.indexes, D3D12_RESOURCE_STATE_INDEX_BUFFER);
   dx12_shadow_buffer_state(&dx12_shadows.parms, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
   dx12_shadows.built = 1;
}

/*
================
d3d12_shadows_draw

The volume's sil planes, and its caps when asked for.  The pipeline, the
blocks and the shadow cache as the vertex buffer are bound.
================
*/
void d3d12_shadows_draw(const vkb_draw_t *draw)
{
   const dx12_shadow_set_t *set = &dx12_shadows.sets[dx12_shadows.writing ^ 1];
   const dx12_shadow_job_t *job;
   D3D12_INDEX_BUFFER_VIEW view;

   if (!dx12_shadows.built || !draw->shadowVolume || draw->shadowVolume > set->count)
      return;
   job = &set->jobs[draw->shadowVolume - 1];

   view.BufferLocation = dx12_shadows.indexes.va;
   view.SizeInBytes    = dx12_shadows.indexes.bytes;
   view.Format         = DXGI_FORMAT_R32_UINT;
   ID3D12GraphicsCommandList_IASetIndexBuffer(dx12.list, &view);

   ID3D12GraphicsCommandList_ExecuteIndirect(dx12.list, dx12_shadows.signature, 1,
         dx12_shadows.parms.resource, job->parmOffset + DX12_SHADOW_SIL_DRAW * 4, NULL, 0);
   if (draw->shadowCaps)
      ID3D12GraphicsCommandList_ExecuteIndirect(dx12.list, dx12_shadows.signature, 1,
            dx12_shadows.parms.resource, job->parmOffset + DX12_SHADOW_CAP_DRAW * 4, NULL, 0);
}
