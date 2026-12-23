/*
 * d3d12_state: pipeline states.
 *
 * A D3D12 pipeline state is a Vulkan pipeline in all but name: the two
 * shaders, the input layout, the blend, depth-stencil and rasterizer
 * state and the formats of the pass it draws in, made once and bound
 * whole.  So the key is the Vulkan backend's key - what a draw asks for,
 * and the colour format and depth of the pass - with one thing more: the
 * depth bias, which is the pipeline's here and not the draw's.
 *
 * Every one is meant to be made ahead of the draw that needs it
 * (d3d12_warm, which the engine side calls at init, as a material is
 * parsed, and when the scene format changes).  One that was not is made at
 * the draw so the frame is still right, and counted.
 *
 * The shaders are DXIL (dxil/dxil_index.h).  DX12_SHADERS_DXBC swaps in
 * the D3D11 renderer's DXBC, which D3D12 also takes and which declares the
 * same registers: it is how the backend is run where nothing reads DXIL of
 * this make, and is not for a shipped build.
 *
 * C89, and MSVC builds it.
 */
#include <string.h>

#include "d3d12_internal.h"

#ifdef DX12_SHADERS_DXBC
#include "../d3d11/dxbc/dxbc_index.h"
#define DX12_SHADERS_PRESENT DX11_DXBC_PRESENT
typedef dx11_program_source_t dx12_program_source_t;
#define dx12_program_sources dx11_program_sources
#else
#include "dxil/dxil_index.h"
#define DX12_SHADERS_PRESENT DX12_DXIL_PRESENT
#endif

/* the engine's GLS_ bits, as vk_pipeline.c has them */
#define GLS_SRCBLEND_BITS      0x0000000f
#define GLS_DSTBLEND_BITS      0x000000f0
#define GLS_DEPTHMASK          0x00000100
#define GLS_REDMASK            0x00000200
#define GLS_GREENMASK          0x00000400
#define GLS_BLUEMASK           0x00000800
#define GLS_ALPHAMASK          0x00001000
#define GLS_POLYMODE_LINE      0x00002000
#define GLS_DEPTHFUNC_ALWAYS   0x00010000
#define GLS_DEPTHFUNC_EQUAL    0x00020000

#define DX12_STATE_BITS (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_DEPTHMASK \
      | GLS_REDMASK | GLS_GREENMASK | GLS_BLUEMASK | GLS_ALPHAMASK | GLS_POLYMODE_LINE \
      | GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHFUNC_EQUAL)

#define DX12_PIPELINE_SLOTS 2048
#define DX12_PIPELINE_HASH  4096     /* a power of two, twice the slots */

typedef struct dx12_pipeline_key
{
   unsigned      stateBits;
   unsigned      stencilMask;
   float         depthBias[2];
   unsigned      colorFormat;      /* DXGI_FORMAT */
   unsigned char program;
   unsigned char cull;
   unsigned char stencil;
   unsigned char lineMode;
   unsigned char mirror;
   unsigned char transmit;
   unsigned char depth;            /* the pass has a depth-stencil target */
   unsigned char depthBounds;      /* made with the depth bounds test on */
} dx12_pipeline_key_t;

/* A pipeline state with the depth bounds test is described as a stream of
 * tagged parts and made by ID3D12Device2.  Neither is in every SDK this
 * builds with, so what is used of them is declared here: a part is its
 * tag and its value, aligned as a pointer is. */
#define DX12_STREAM_PART(type, name) \
   union { struct { int tag; type value; } part; void *align; } name

enum
{
   DX12_STREAM_ROOT_SIGNATURE = 0,
   DX12_STREAM_VS             = 1,
   DX12_STREAM_PS             = 2,
   DX12_STREAM_BLEND          = 8,
   DX12_STREAM_SAMPLE_MASK    = 9,
   DX12_STREAM_RASTERIZER     = 10,
   DX12_STREAM_INPUT_LAYOUT   = 12,
   DX12_STREAM_TOPOLOGY       = 14,
   DX12_STREAM_TARGET_FORMATS = 15,
   DX12_STREAM_DEPTH_FORMAT   = 16,
   DX12_STREAM_SAMPLE_DESC    = 17,
   DX12_STREAM_DEPTH_STENCIL1 = 21
};

typedef struct dx12_depth_stencil1
{
   D3D12_DEPTH_STENCIL_DESC base;
   BOOL                     DepthBoundsTestEnable;
} dx12_depth_stencil1_t;

typedef struct dx12_target_formats
{
   DXGI_FORMAT formats[8];
   UINT        count;
} dx12_target_formats_t;

typedef struct dx12_pipeline_stream
{
   DX12_STREAM_PART(ID3D12RootSignature *, root);
   DX12_STREAM_PART(D3D12_SHADER_BYTECODE, vs);
   DX12_STREAM_PART(D3D12_SHADER_BYTECODE, ps);
   DX12_STREAM_PART(D3D12_BLEND_DESC, blend);
   DX12_STREAM_PART(UINT, sampleMask);
   DX12_STREAM_PART(D3D12_RASTERIZER_DESC, rasterizer);
   DX12_STREAM_PART(dx12_depth_stencil1_t, depth);
   DX12_STREAM_PART(D3D12_INPUT_LAYOUT_DESC, layout);
   DX12_STREAM_PART(D3D12_PRIMITIVE_TOPOLOGY_TYPE, topology);
   DX12_STREAM_PART(dx12_target_formats_t, targets);
   DX12_STREAM_PART(DXGI_FORMAT, depthFormat);
   DX12_STREAM_PART(DXGI_SAMPLE_DESC, samples);
} dx12_pipeline_stream_t;

typedef struct dx12_stream_desc
{
   SIZE_T bytes;
   void  *stream;
} dx12_stream_desc_t;

/* ID3D12Device2: CreatePipelineState follows the 44 entries of
 * ID3D12Device and the 3 ID3D12Device1 adds */
typedef struct dx12_device2_vtbl
{
   void *before[47];
   HRESULT (STDMETHODCALLTYPE *CreatePipelineState)(void *self, const dx12_stream_desc_t *desc,
         REFIID riid, void **state);
} dx12_device2_vtbl_t;

typedef struct dx12_device2
{
   const dx12_device2_vtbl_t *lpVtbl;
} dx12_device2_t;

typedef struct dx12_pipeline_entry
{
   dx12_pipeline_key_t  key;
   ID3D12PipelineState *state;
} dx12_pipeline_entry_t;

static dx12_pipeline_entry_t dx12_pipelines[DX12_PIPELINE_SLOTS];
static unsigned short        dx12_pipeline_hash[DX12_PIPELINE_HASH];   /* slot + 1, 0 empty */
static unsigned              dx12_pipelines_made;
static unsigned              dx12_pipelines_missed;
static unsigned dx12_pipelines_refused;

/*
================
dx12_key_make

One place derives the key, so a warm and the draw it was warmed for cannot
disagree.  Anything a pipeline does not read is cleared here.
================
*/
static void dx12_key_make(dx12_pipeline_key_t *key, const vkb_draw_t *draw,
      DXGI_FORMAT color, int depth)
{
   memset(key, 0, sizeof(*key));
   key->stateBits    = draw->stateBits & DX12_STATE_BITS;
   key->stencilMask  = draw->stencilMask;
   key->depthBias[0] = draw->depthBias[0];
   key->depthBias[1] = draw->depthBias[1];
   key->colorFormat  = (unsigned)color;
   key->program      = draw->program;
   key->cull         = draw->cull;
   key->stencil      = draw->stencil;
   key->lineMode     = draw->lineMode;
   key->mirror       = draw->mirror;
   key->transmit     = draw->transmit;
   key->depth        = (unsigned char)(depth != 0);
   key->depthBounds  = (unsigned char)(draw->depthMin > 0.0f && depth && dx12.depthBounds);

   if (key->stateBits & GLS_POLYMODE_LINE)
   {
      key->stateBits &= ~(unsigned)GLS_POLYMODE_LINE;
      key->lineMode = 1;
   }
   /* a pass without depth has no stencil either, and tests nothing */
   if (!key->depth)
   {
      key->stencil      = VKB_STENCIL_OFF;
      key->depthBias[0] = 0.0f;
      key->depthBias[1] = 0.0f;
      key->stateBits   &= ~(unsigned)(GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHFUNC_EQUAL | GLS_DEPTHMASK);
   }
   /* a mirror view swaps the stencil's faces; with the stencil off, or a
    * face-symmetric test, the pipeline is the same one */
   if (key->stencil == VKB_STENCIL_OFF || key->stencil == VKB_STENCIL_TEST)
      key->mirror = 0;
   if (key->stencil == VKB_STENCIL_OFF)
      key->stencilMask = 0;
   else if (!key->stencilMask)
      key->stencilMask = 0xff;
}

static unsigned dx12_key_hash(const dx12_pipeline_key_t *key)
{
   const unsigned char *p = (const unsigned char *)key;
   unsigned h = 2166136261u;
   unsigned i;

   for (i = 0; i < sizeof(*key); i++)
      h = (h ^ p[i]) * 16777619u;
   return h;
}

/*
================
The engine's blend nibbles as D3D12 factors
================
*/
static D3D12_BLEND dx12_blend_src(unsigned bits)
{
   switch (bits & GLS_SRCBLEND_BITS)
   {
      case 0x1: return D3D12_BLEND_ZERO;
      case 0x3: return D3D12_BLEND_DEST_COLOR;
      case 0x4: return D3D12_BLEND_INV_DEST_COLOR;
      case 0x5: return D3D12_BLEND_SRC_ALPHA;
      case 0x6: return D3D12_BLEND_INV_SRC_ALPHA;
      case 0x7: return D3D12_BLEND_DEST_ALPHA;
      case 0x8: return D3D12_BLEND_INV_DEST_ALPHA;
      case 0x9: return D3D12_BLEND_SRC_ALPHA_SAT;
      default:  return D3D12_BLEND_ONE;
   }
}

static D3D12_BLEND dx12_blend_dst(unsigned bits)
{
   switch (bits & GLS_DSTBLEND_BITS)
   {
      case 0x20: return D3D12_BLEND_ONE;
      case 0x30: return D3D12_BLEND_SRC_COLOR;
      case 0x40: return D3D12_BLEND_INV_SRC_COLOR;
      case 0x50: return D3D12_BLEND_SRC_ALPHA;
      case 0x60: return D3D12_BLEND_INV_SRC_ALPHA;
      case 0x70: return D3D12_BLEND_DEST_ALPHA;
      case 0x80: return D3D12_BLEND_INV_DEST_ALPHA;
      default:   return D3D12_BLEND_ZERO;
   }
}

/* A colour factor as the alpha channel's: Direct3D refuses the _COLOR
 * factors there, where GL and Vulkan read them as the alpha of the same
 * colour; and saturate's alpha factor is one. */
static D3D12_BLEND dx12_blend_alpha_of(D3D12_BLEND factor)
{
   switch (factor)
   {
      case D3D12_BLEND_SRC_COLOR:      return D3D12_BLEND_SRC_ALPHA;
      case D3D12_BLEND_INV_SRC_COLOR:  return D3D12_BLEND_INV_SRC_ALPHA;
      case D3D12_BLEND_DEST_COLOR:     return D3D12_BLEND_DEST_ALPHA;
      case D3D12_BLEND_INV_DEST_COLOR: return D3D12_BLEND_INV_DEST_ALPHA;
      case D3D12_BLEND_SRC_ALPHA_SAT:  return D3D12_BLEND_ONE;
      default:                         return factor;
   }
}

/*
================
dx12_stencil_face

The engine's faces against Direct3D's: with FrontCounterClockwise set, a
triangle the Vulkan pipeline calls front facing (clockwise, under its
flipped viewport) is Direct3D's back face, so what vk_pipeline.c puts on
its front goes on the back here, and the cull mode is the other one.  The
three move together.
================
*/
static void dx12_stencil_face(D3D12_DEPTH_STENCILOP_DESC *face, unsigned char stencil, int back)
{
   face->StencilFailOp      = D3D12_STENCIL_OP_KEEP;
   face->StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
   face->StencilPassOp      = D3D12_STENCIL_OP_KEEP;
   face->StencilFunc        = D3D12_COMPARISON_FUNC_ALWAYS;

   switch (stencil)
   {
      case VKB_STENCIL_TEST:
         face->StencilFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
         break;
      case VKB_STENCIL_SHADOW_PASS:
         face->StencilPassOp = back ? D3D12_STENCIL_OP_INCR_SAT : D3D12_STENCIL_OP_DECR_SAT;
         break;
      case VKB_STENCIL_SHADOW_FAIL:
         face->StencilDepthFailOp = back ? D3D12_STENCIL_OP_DECR_SAT : D3D12_STENCIL_OP_INCR_SAT;
         break;
      case VKB_STENCIL_MARK:
         face->StencilPassOp = D3D12_STENCIL_OP_REPLACE;
         break;
      case VKB_STENCIL_MARKED:
         face->StencilFunc = D3D12_COMPARISON_FUNC_EQUAL;
         break;
      case VKB_STENCIL_UNMARKED:
         face->StencilFunc = D3D12_COMPARISON_FUNC_NOT_EQUAL;
         break;
      default:
         break;
   }
}

#if DX12_SHADERS_PRESENT

/*
================
dx12_pipeline_make
================
*/
static ID3D12PipelineState *dx12_pipeline_make(const dx12_pipeline_key_t *key)
{
   /* idDrawVert: xyz 0, st 12, normal 20, tangents 32 and 44, color 56 */
   static const D3D12_INPUT_ELEMENT_DESC drawvert[] =
   {
      { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 1, DXGI_FORMAT_R8G8B8A8_UNORM,  0, 56, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT,    0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 3, DXGI_FORMAT_R32G32B32_FLOAT, 0, 20, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 4, DXGI_FORMAT_R32G32B32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 5, DXGI_FORMAT_R32G32B32_FLOAT, 0, 44, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 }
   };
   static const D3D12_INPUT_ELEMENT_DESC shadow[] =
   {
      { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 }
   };
   const dx12_program_source_t *src = &dx12_program_sources[key->program];
   D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
   D3D12_RENDER_TARGET_BLEND_DESC *rt;
   ID3D12PipelineState *state = NULL;
   D3D12_BLEND from, to;
   UINT8 mask = 0;

   memset(&desc, 0, sizeof(desc));
   desc.pRootSignature     = dx12.rootSignature;
   desc.VS.pShaderBytecode = src->vs;
   desc.VS.BytecodeLength  = src->vsBytes;
   desc.PS.pShaderBytecode = src->ps;
   desc.PS.BytecodeLength  = src->psBytes;

   /* the fullscreen programs take their triangle from the vertex index */
   if (!src->fullscreen)
   {
      if (src->layout == VKB_VERTEX_SHADOW)
      {
         desc.InputLayout.pInputElementDescs = shadow;
         desc.InputLayout.NumElements        = (UINT)(sizeof(shadow) / sizeof(shadow[0]));
      }
      else
      {
         desc.InputLayout.pInputElementDescs = drawvert;
         desc.InputLayout.NumElements        = (UINT)(sizeof(drawvert) / sizeof(drawvert[0]));
      }
   }

   /* blend */
   from = dx12_blend_src(key->stateBits);
   to   = dx12_blend_dst(key->stateBits);
   if (!(key->stateBits & GLS_REDMASK))
      mask |= D3D12_COLOR_WRITE_ENABLE_RED;
   if (!(key->stateBits & GLS_GREENMASK))
      mask |= D3D12_COLOR_WRITE_ENABLE_GREEN;
   if (!(key->stateBits & GLS_BLUEMASK))
      mask |= D3D12_COLOR_WRITE_ENABLE_BLUE;
   if (!(key->stateBits & GLS_ALPHAMASK) || key->transmit)
      mask |= D3D12_COLOR_WRITE_ENABLE_ALPHA;

   rt = &desc.BlendState.RenderTarget[0];
   rt->BlendEnable    = ((key->stateBits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS)) != 0
                         || key->transmit) ? TRUE : FALSE;
   rt->SrcBlend       = from;
   rt->DestBlend      = to;
   rt->BlendOp        = D3D12_BLEND_OP_ADD;
   /* a transmit draw's alpha keeps what is left of the destination */
   rt->SrcBlendAlpha  = key->transmit ? D3D12_BLEND_ZERO : dx12_blend_alpha_of(from);
   rt->DestBlendAlpha = dx12_blend_alpha_of(to);
   rt->BlendOpAlpha   = D3D12_BLEND_OP_ADD;
   rt->LogicOp        = D3D12_LOGIC_OP_NOOP;
   rt->RenderTargetWriteMask = mask;
   desc.SampleMask = 0xffffffffu;

   /* rasterizer */
   desc.RasterizerState.FillMode = key->lineMode ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
   switch (key->cull)
   {
      case VKB_CULL_BACK:  desc.RasterizerState.CullMode = D3D12_CULL_MODE_FRONT; break;
      case VKB_CULL_FRONT: desc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;  break;
      default:             desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;  break;
   }
   desc.RasterizerState.FrontCounterClockwise = TRUE;
   desc.RasterizerState.DepthClipEnable       = TRUE;
   desc.RasterizerState.DepthBias             = (INT)key->depthBias[0];
   desc.RasterizerState.SlopeScaledDepthBias  = key->depthBias[1];

   /* depth and stencil */
   if (key->depth)
   {
      const int swap = key->mirror ? 1 : 0;

      desc.DepthStencilState.DepthEnable    = TRUE;
      desc.DepthStencilState.DepthWriteMask = (key->stateBits & GLS_DEPTHMASK)
            ? D3D12_DEPTH_WRITE_MASK_ZERO : D3D12_DEPTH_WRITE_MASK_ALL;
      desc.DepthStencilState.DepthFunc      = (key->stateBits & GLS_DEPTHFUNC_ALWAYS)
            ? D3D12_COMPARISON_FUNC_ALWAYS
            : (key->stateBits & GLS_DEPTHFUNC_EQUAL) ? D3D12_COMPARISON_FUNC_EQUAL
            : D3D12_COMPARISON_FUNC_LESS_EQUAL;
      desc.DepthStencilState.StencilEnable    = key->stencil != VKB_STENCIL_OFF ? TRUE : FALSE;
      desc.DepthStencilState.StencilReadMask  = (UINT8)(key->stencilMask ? key->stencilMask : 0xff);
      desc.DepthStencilState.StencilWriteMask = desc.DepthStencilState.StencilReadMask;
      dx12_stencil_face(&desc.DepthStencilState.FrontFace, key->stencil, swap ? 1 : 0);
      dx12_stencil_face(&desc.DepthStencilState.BackFace,  key->stencil, swap ? 0 : 1);
      desc.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
   }
   else
   {
      /* the stencil faces must still be valid descriptions */
      dx12_stencil_face(&desc.DepthStencilState.FrontFace, VKB_STENCIL_OFF, 0);
      dx12_stencil_face(&desc.DepthStencilState.BackFace,  VKB_STENCIL_OFF, 0);
      desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
   }

   desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
   desc.NumRenderTargets      = 1;
   desc.RTVFormats[0]         = (DXGI_FORMAT)key->colorFormat;
   desc.SampleDesc.Count      = 1;

   if (key->depthBounds)
   {
      dx12_device2_t *device2 = (dx12_device2_t *)dx12.device2;
      dx12_pipeline_stream_t stream;
      dx12_stream_desc_t sd;

      memset(&stream, 0, sizeof(stream));
      stream.root.part.tag          = DX12_STREAM_ROOT_SIGNATURE;
      stream.root.part.value        = desc.pRootSignature;
      stream.vs.part.tag            = DX12_STREAM_VS;
      stream.vs.part.value          = desc.VS;
      stream.ps.part.tag            = DX12_STREAM_PS;
      stream.ps.part.value          = desc.PS;
      stream.blend.part.tag         = DX12_STREAM_BLEND;
      stream.blend.part.value       = desc.BlendState;
      stream.sampleMask.part.tag    = DX12_STREAM_SAMPLE_MASK;
      stream.sampleMask.part.value  = desc.SampleMask;
      stream.rasterizer.part.tag    = DX12_STREAM_RASTERIZER;
      stream.rasterizer.part.value  = desc.RasterizerState;
      stream.depth.part.tag         = DX12_STREAM_DEPTH_STENCIL1;
      stream.depth.part.value.base  = desc.DepthStencilState;
      stream.depth.part.value.DepthBoundsTestEnable = TRUE;
      stream.layout.part.tag        = DX12_STREAM_INPUT_LAYOUT;
      stream.layout.part.value      = desc.InputLayout;
      stream.topology.part.tag      = DX12_STREAM_TOPOLOGY;
      stream.topology.part.value    = desc.PrimitiveTopologyType;
      stream.targets.part.tag       = DX12_STREAM_TARGET_FORMATS;
      stream.targets.part.value.formats[0] = desc.RTVFormats[0];
      stream.targets.part.value.count      = 1;
      stream.depthFormat.part.tag   = DX12_STREAM_DEPTH_FORMAT;
      stream.depthFormat.part.value = desc.DSVFormat;
      stream.samples.part.tag       = DX12_STREAM_SAMPLE_DESC;
      stream.samples.part.value     = desc.SampleDesc;

      sd.bytes  = sizeof(stream);
      sd.stream = &stream;
      if (SUCCEEDED(device2->lpVtbl->CreatePipelineState(device2, &sd, &dx12_iid_pipeline,
            (void **)&state)) && state)
         return state;
      /* a device that says it has the test and will not make the state:
       * the test is done without from here on, and this draw's pipeline
       * is the plain one */
      dx12.depthBounds = 0;
      state            = NULL;
   }

   if (FAILED(ID3D12Device_CreateGraphicsPipelineState(dx12.device, &desc, &dx12_iid_pipeline,
         (void **)&state)))
      return NULL;
   return state;
}

/*
================
dx12_pipeline_find
dx12_pipeline_add
================
*/
static dx12_pipeline_entry_t *dx12_pipeline_find(const dx12_pipeline_key_t *key, unsigned *bucket)
{
   unsigned at = dx12_key_hash(key) & (DX12_PIPELINE_HASH - 1);

   while (dx12_pipeline_hash[at])
   {
      dx12_pipeline_entry_t *entry = &dx12_pipelines[dx12_pipeline_hash[at] - 1];

      if (!memcmp(&entry->key, key, sizeof(*key)))
         return entry;
      at = (at + 1) & (DX12_PIPELINE_HASH - 1);
   }
   *bucket = at;
   return NULL;
}

static dx12_pipeline_entry_t *dx12_pipeline_add(const dx12_pipeline_key_t *key, unsigned bucket)
{
   dx12_pipeline_entry_t *entry;

   if (dx12_pipelines_made >= DX12_PIPELINE_SLOTS || key->program >= VKB_PROGRAM_COUNT)
      return NULL;
   /* One the device refuses is kept as refused: it is asked for once, not
    * at every draw that wants it. */
   entry        = &dx12_pipelines[dx12_pipelines_made];
   entry->key   = *key;
   entry->state = dx12_pipeline_make(key);
   if (!entry->state)
      dx12_pipelines_refused++;
   dx12_pipeline_hash[bucket] = (unsigned short)(dx12_pipelines_made + 1);
   dx12_pipelines_made++;
   return entry;
}

#endif /* DX12_SHADERS_PRESENT */

/*
================
d3d12_warm

The colour format is the pass's and whether it has depth is the pass's
kind: the scene's passes have it, the post passes and the in-place pass do
not.
================
*/
void d3d12_warm(const vkb_draw_t *draw, enum vkb_format format, enum vkb_pass pass)
{
#if DX12_SHADERS_PRESENT
   dx12_pipeline_key_t key;
   unsigned bucket = 0;

   if (!draw || !dx12.device || draw->program >= VKB_PROGRAM_COUNT)
      return;
   dx12_key_make(&key, draw, d3d12_format(format)->stored, pass == VKB_PASS_SCENE);
   if (!dx12_pipeline_find(&key, &bucket))
      dx12_pipeline_add(&key, bucket);
   /* The scene pass is the one with depth behind it, and a pipeline state
    * names the depth format it is drawn with.  A fullscreen pass the
    * engine calls a scene pass - the display transform from the scene
    * image into the frame image - is drawn here with the frame image
    * alone, so it is made for that too. */
   if (pass == VKB_PASS_SCENE && dx12_program_sources[draw->program].fullscreen)
   {
      dx12_key_make(&key, draw, d3d12_format(format)->stored, 0);
      if (!dx12_pipeline_find(&key, &bucket))
         dx12_pipeline_add(&key, bucket);
   }
#else
   (void)draw;
   (void)format;
   (void)pass;
#endif
}

/*
================
d3d12_pipeline
================
*/
ID3D12PipelineState *d3d12_pipeline(const vkb_draw_t *draw, DXGI_FORMAT color, int depth)
{
#if DX12_SHADERS_PRESENT
   dx12_pipeline_key_t key;
   dx12_pipeline_entry_t *entry;
   unsigned bucket = 0;

   dx12_key_make(&key, draw, color, depth);
   entry = dx12_pipeline_find(&key, &bucket);
   if (!entry)
   {
      dx12_pipelines_missed++;
      entry = dx12_pipeline_add(&key, bucket);
   }
   return entry ? entry->state : NULL;
#else
   (void)draw;
   (void)color;
   (void)depth;
   return NULL;
#endif
}

unsigned d3d12_pipeline_misses(void)
{
   return dx12_pipelines_missed;
}

unsigned d3d12_pipeline_count(void)
{
   return dx12_pipelines_made - dx12_pipelines_refused;
}

/* warming makes its state objects there and then, and the driver keeps
 * what it compiled itself */
int d3d12_warm_ahead(int on)
{
   (void)on;
   return 0;
}

void d3d12_cache_file(const char *path)
{
   (void)path;
}

/*
================
d3d12_pipelines_probe

Whether the device takes the bytecode at all, asked with one pipeline
before the engine is told the renderer is up: a runtime that cannot read
DXIL says so here rather than as a black screen.
================
*/
int d3d12_pipelines_probe(void)
{
#if DX12_SHADERS_PRESENT
   vkb_draw_t draw;

   memset(&draw, 0, sizeof(draw));
   draw.program = VKB_PROGRAM_BLIT;
   d3d12_warm(&draw, VKB_FORMAT_RGBA8, VKB_PASS_POST);
   return dx12_pipelines_refused == 0;
#else
   return 0;
#endif
}

/* whether a program draws a fullscreen triangle, for the draw module */
int d3d12_program_fullscreen(unsigned program)
{
#if DX12_SHADERS_PRESENT
   return program < VKB_PROGRAM_COUNT && dx12_program_sources[program].fullscreen;
#else
   (void)program;
   return 0;
#endif
}

/*
================
d3d12_states_init
d3d12_states_shutdown
================
*/
int d3d12_states_init(void)
{
   memset(dx12_pipelines, 0, sizeof(dx12_pipelines));
   memset(dx12_pipeline_hash, 0, sizeof(dx12_pipeline_hash));
   dx12_pipelines_made   = 0;
   dx12_pipelines_missed = 0;
   dx12_pipelines_refused = 0;
   /* without bytecode in the tree the backend refuses to come up */
   return DX12_SHADERS_PRESENT;
}

void d3d12_states_shutdown(void)
{
   unsigned i;

   for (i = 0; i < dx12_pipelines_made; i++)
   {
      if (dx12_pipelines[i].state)
         ID3D12PipelineState_Release(dx12_pipelines[i].state);
   }
   memset(dx12_pipelines, 0, sizeof(dx12_pipelines));
   memset(dx12_pipeline_hash, 0, sizeof(dx12_pipeline_hash));
   dx12_pipelines_made = 0;
}
