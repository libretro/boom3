/*
 * deko3d_state: the shaders, and the state a draw asks for.
 *
 * deko3d has no pipeline objects.  A shader is loaded once, from the DKSH
 * the tree carries, and everything else a Vulkan pipeline would bake in -
 * blending, the depth and stencil tests, culling, the vertex layout - is a
 * handful of small state blocks set on the command buffer.  So there is
 * nothing to compile, at a draw or ahead of one, and warming is a no-op:
 * a draw sets the blocks that differ from what the command buffer has.
 */
#include <string.h>

#include "deko3d_internal.h"

#include "dksh/dksh_index.h"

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

/* a DKSH module's header, read a field at a time: the arrays the tree
 * carries are bytes, with no alignment promised */
#define DKO_DKSH_CONTROL_SZ 8
#define DKO_DKSH_CODE_SZ    12
/* the control section, copied where deko3d can read it as words */
#define DKO_CONTROL_WORDS   1024

#define DKO_LAYOUT_NONE       0xff
#define DKO_LAYOUT_FULLSCREEN 2

typedef struct dko_shader
{
   const unsigned char *blob;
   DkShader             shader;
} dko_shader_t;

/* what the frame's command buffer has set, so a draw sets what differs */
typedef struct dko_bound
{
   DkRasterizerState   raster;
   DkColorState        color;
   DkColorWriteState   write;
   DkBlendState        blend;
   DkDepthStencilState depthStencil;
   float               bias[2];
   float               depthMin;
   unsigned            stencilRef;
   unsigned            stencilMask;
   unsigned char       program;
   unsigned char       layout;
   unsigned char       valid;      /* the blocks above are what is set */
   unsigned char       boundsOn;
} dko_bound_t;

static dko_shader_t    dko_shaders[VKB_PROGRAM_COUNT * 2 + 2];
static unsigned        dko_shader_count;
static const DkShader *dko_program_shaders[VKB_PROGRAM_COUNT][2];
static const DkShader *dko_shadow_shaders[2];
static DkMemBlock      dko_code;
static dko_bound_t     dko_bound;

static unsigned dko_word(const unsigned char *p)
{
   return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

/*
================
dko_shader_find
================
*/
static const DkShader *dko_shader_find(const unsigned char *blob)
{
   unsigned i;

   for (i = 0; i < dko_shader_count; i++)
   {
      if (dko_shaders[i].blob == blob)
         return &dko_shaders[i].shader;
   }
   return NULL;
}

/*
================
dko_shaders_load

Each module's code section goes into one block of code memory, where the
GPU runs it from; its control section is read once, here, and not kept.
A vertex shader several programs share is loaded once.
================
*/
static int dko_shaders_load(void)
{
#if DKO_DKSH_PRESENT
   static uint32_t control[DKO_CONTROL_WORDS];
   unsigned char *map = NULL;
   unsigned total = 0, at = 0;
   unsigned p, s, i;

   /* how much code there is */
   for (p = 0; p < VKB_PROGRAM_COUNT; p++)
   {
      for (s = 0; s < 2; s++)
      {
         const unsigned char *blob = s ? dko_program_sources[p].ps : dko_program_sources[p].vs;
         int seen = 0;

         for (i = 0; i < dko_shader_count; i++)
            seen |= dko_shaders[i].blob == blob;
         if (seen || !blob)
            continue;
         dko_shaders[dko_shader_count++].blob = blob;
         total += (dko_word(blob + DKO_DKSH_CODE_SZ) + (DK_SHADER_CODE_ALIGNMENT - 1u))
               & ~(DK_SHADER_CODE_ALIGNMENT - 1u);
      }
   }

   dko_shaders[dko_shader_count++].blob = dksh_shadow_caps_comp;
   dko_shaders[dko_shader_count++].blob = dksh_shadow_sil_comp;
   for (i = dko_shader_count - 2; i < dko_shader_count; i++)
      total += (dko_word(dko_shaders[i].blob + DKO_DKSH_CODE_SZ) + (DK_SHADER_CODE_ALIGNMENT - 1u))
            & ~(DK_SHADER_CODE_ALIGNMENT - 1u);

   /* the last DK_SHADER_CODE_UNUSABLE_SIZE bytes of a code block are not
    * for code */
   dko_code = deko3d_memory(total + DK_SHADER_CODE_UNUSABLE_SIZE,
         DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code, &map, NULL);
   if (!dko_code || !map)
      return 0;

   for (i = 0; i < dko_shader_count; i++)
   {
      const unsigned char *blob = dko_shaders[i].blob;
      const unsigned controlBytes = dko_word(blob + DKO_DKSH_CONTROL_SZ);
      const unsigned codeBytes    = dko_word(blob + DKO_DKSH_CODE_SZ);
      DkShaderMaker maker;

      if (!controlBytes || controlBytes > sizeof(control) || !codeBytes)
         return 0;
      memcpy(control, blob, controlBytes);
      memcpy(map + at, blob + controlBytes, codeBytes);

      dkShaderMakerDefaults(&maker, dko_code, at);
      maker.control = control;
      dkShaderInitialize(&dko_shaders[i].shader, &maker);
      if (!dkShaderIsValid(&dko_shaders[i].shader))
         return 0;
      at += (codeBytes + (DK_SHADER_CODE_ALIGNMENT - 1u)) & ~(DK_SHADER_CODE_ALIGNMENT - 1u);
   }

   for (p = 0; p < VKB_PROGRAM_COUNT; p++)
   {
      dko_program_shaders[p][0] = dko_shader_find(dko_program_sources[p].vs);
      dko_program_shaders[p][1] = dko_shader_find(dko_program_sources[p].ps);
      if (!dko_program_shaders[p][0] || !dko_program_shaders[p][1])
         return 0;
   }
   dko_shadow_shaders[0] = dko_shader_find(dksh_shadow_caps_comp);
   dko_shadow_shaders[1] = dko_shader_find(dksh_shadow_sil_comp);
   return 1;
#else
   /* tools/d3d_shaders/compile.sh has not been run on a host with uam */
   return 0;
#endif
}

/*
================
The engine's blend nibbles as deko3d factors.  A colour factor on the
alpha channel is that colour's alpha here, as under GL and Vulkan, so the
alpha channel takes the same factors.
================
*/
static DkBlendFactor dko_blend_src(unsigned bits)
{
   switch (bits & GLS_SRCBLEND_BITS)
   {
      case 0x1: return DkBlendFactor_Zero;
      case 0x3: return DkBlendFactor_DstColor;
      case 0x4: return DkBlendFactor_InvDstColor;
      case 0x5: return DkBlendFactor_SrcAlpha;
      case 0x6: return DkBlendFactor_InvSrcAlpha;
      case 0x7: return DkBlendFactor_DstAlpha;
      case 0x8: return DkBlendFactor_InvDstAlpha;
      case 0x9: return DkBlendFactor_SrcAlphaSaturate;
      default:  return DkBlendFactor_One;
   }
}

static DkBlendFactor dko_blend_dst(unsigned bits)
{
   switch (bits & GLS_DSTBLEND_BITS)
   {
      case 0x20: return DkBlendFactor_One;
      case 0x30: return DkBlendFactor_SrcColor;
      case 0x40: return DkBlendFactor_InvSrcColor;
      case 0x50: return DkBlendFactor_SrcAlpha;
      case 0x60: return DkBlendFactor_InvSrcAlpha;
      case 0x70: return DkBlendFactor_DstAlpha;
      case 0x80: return DkBlendFactor_InvDstAlpha;
      default:   return DkBlendFactor_Zero;
   }
}

/*
================
dko_stencil_ops

The engine's faces against deko3d's.  The rasterizer decides a triangle's
winding in the image's own coordinates, Y down, and the viewport is
flipped for clip space's Y up - the Direct3D arrangement - so a triangle
the Vulkan pipeline calls front facing is the back face here: what
vk_pipeline.c puts on its front goes on the back, and the cull mode is the
other one.  The three move together.

On a device whose origin is the lower left deko3d leaves the viewport as it
is and takes the winding the other way round.  Clip space's Y is turned
over there instead (deko3d_state_reset), which gives the same picture, and
the front face with it.
================
*/
static void dko_stencil_ops(unsigned char stencil, int back, DkStencilOp *pass,
      DkStencilOp *depthFail, DkCompareOp *compare)
{
   *pass      = DkStencilOp_Keep;
   *depthFail = DkStencilOp_Keep;
   *compare   = DkCompareOp_Always;

   switch (stencil)
   {
      case VKB_STENCIL_TEST:
         *compare = DkCompareOp_Gequal;
         break;
      case VKB_STENCIL_SHADOW_PASS:
         *pass = back ? DkStencilOp_Incr : DkStencilOp_Decr;
         break;
      case VKB_STENCIL_SHADOW_FAIL:
         *depthFail = back ? DkStencilOp_Decr : DkStencilOp_Incr;
         break;
      case VKB_STENCIL_MARK:
         *pass = DkStencilOp_Replace;
         break;
      case VKB_STENCIL_MARKED:
         *compare = DkCompareOp_Equal;
         break;
      case VKB_STENCIL_UNMARKED:
         *compare = DkCompareOp_NotEqual;
         break;
      default:
         break;
   }
}

/*
================
dko_layout_bind

What the vertex shaders read: idDrawVert, the shadow volume's vec4, or
nothing at all for the programs that make their triangle from the vertex
index.
================
*/
static void dko_layout_bind(unsigned char layout)
{
   /* idDrawVert: xyz 0, st 12, normal 20, tangents 32 and 44, color 56 */
   static const DkVtxAttribState drawvert[6] =
   {
      { 0, 0,  0, DkVtxAttribSize_3x32, DkVtxAttribType_Float, 0 },
      { 0, 0, 56, DkVtxAttribSize_4x8,  DkVtxAttribType_Unorm, 0 },
      { 0, 0, 12, DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0 },
      { 0, 0, 20, DkVtxAttribSize_3x32, DkVtxAttribType_Float, 0 },
      { 0, 0, 32, DkVtxAttribSize_3x32, DkVtxAttribType_Float, 0 },
      { 0, 0, 44, DkVtxAttribSize_3x32, DkVtxAttribType_Float, 0 }
   };
   static const DkVtxAttribState shadow[1] =
   {
      { 0, 0, 0, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0 }
   };
   static const DkVtxBufferState drawvertBuffer = { 60, 0 };
   static const DkVtxBufferState shadowBuffer   = { 16, 0 };

   switch (layout)
   {
      case VKB_VERTEX_SHADOW:
         dkCmdBufBindVtxAttribState(dko.cmd, shadow, 1);
         dkCmdBufBindVtxBufferState(dko.cmd, &shadowBuffer, 1);
         break;
      case DKO_LAYOUT_FULLSCREEN:
         dkCmdBufBindVtxAttribState(dko.cmd, shadow, 0);
         dkCmdBufBindVtxBufferState(dko.cmd, &shadowBuffer, 0);
         break;
      default:
         dkCmdBufBindVtxAttribState(dko.cmd, drawvert, 6);
         dkCmdBufBindVtxBufferState(dko.cmd, &drawvertBuffer, 1);
         break;
   }
}

/*
================
deko3d_state_reset
================
*/
void deko3d_state_reset(void)
{
   memset(&dko_bound, 0, sizeof(dko_bound));
   dko_bound.program  = 0xff;
   dko_bound.layout   = DKO_LAYOUT_NONE;
   dko_bound.boundsOn = 0xff;
#if DKO_ORIGIN_LOWER_LEFT
   {
      static const DkViewportSwizzle topFirst =
      {
         DkSwizzle_PositiveX, DkSwizzle_NegativeY, DkSwizzle_PositiveZ, DkSwizzle_PositiveW
      };
      dkCmdBufSetViewportSwizzles(dko.cmd, 0, &topFirst, 1);
   }
#endif
}

/*
================
deko3d_state_apply

One place derives the state from a draw.  Anything a pass without depth
cannot use is cleared here, as the other backends clear it from their
pipeline keys.
================
*/
int deko3d_state_apply(const vkb_draw_t *draw, int haveDepth)
{
   DkRasterizerState raster;
   DkColorState color;
   DkColorWriteState write;
   DkBlendState blend;
   DkDepthStencilState ds;
   DkStencilOp pass, depthFail;
   DkCompareOp compare;
   DkBlendFactor from, to;
   unsigned bits, mask = 0, stencilMask;
   unsigned char stencil, layout;
   float bias[2];
   float depthMin;
   int line, blending, first, swap;

   if (draw->program >= VKB_PROGRAM_COUNT || !dko_program_shaders[draw->program][0])
      return 0;

   bits     = draw->stateBits;
   line     = draw->lineMode || (bits & GLS_POLYMODE_LINE);
   stencil  = haveDepth ? draw->stencil : (unsigned char)VKB_STENCIL_OFF;
   bias[0]  = haveDepth ? draw->depthBias[0] : 0.0f;
   bias[1]  = haveDepth ? draw->depthBias[1] : 0.0f;
   depthMin = haveDepth ? draw->depthMin : 0.0f;
   first    = !dko_bound.valid;

   /* the shaders */
   if (draw->program != dko_bound.program)
   {
      dkCmdBufBindShaders(dko.cmd, DkStageFlag_Vertex | DkStageFlag_Fragment,
            dko_program_shaders[draw->program], 2);
      dko_bound.program = draw->program;
   }

   /* the vertex layout */
#if DKO_DKSH_PRESENT
   layout = dko_program_sources[draw->program].fullscreen
         ? (unsigned char)DKO_LAYOUT_FULLSCREEN : draw->layout;
#else
   layout = draw->layout;
#endif
   if (layout != dko_bound.layout)
   {
      dko_layout_bind(layout);
      dko_bound.layout = layout;
   }

   /* rasterizer */
   memset(&raster, 0, sizeof(raster));
   dkRasterizerStateDefaults(&raster);
   raster.polygonModeFront = line ? DkPolygonMode_Line : DkPolygonMode_Fill;
   raster.polygonModeBack  = raster.polygonModeFront;
   raster.cullMode  = draw->cull == VKB_CULL_BACK  ? DkFace_Front
                    : draw->cull == VKB_CULL_FRONT ? DkFace_Back : DkFace_None;
   raster.frontFace = DKO_ORIGIN_LOWER_LEFT ? DkFrontFace_CW : DkFrontFace_CCW;
   raster.depthBiasEnableMask = (bias[0] != 0.0f || bias[1] != 0.0f) ? DkPolygonFlag_All : 0;
   if (first || memcmp(&raster, &dko_bound.raster, sizeof(raster)))
   {
      dkCmdBufBindRasterizerState(dko.cmd, &raster);
      dko_bound.raster = raster;
   }
   if (raster.depthBiasEnableMask
         && (first || bias[0] != dko_bound.bias[0] || bias[1] != dko_bound.bias[1]))
   {
      dkCmdBufSetDepthBias(dko.cmd, bias[0], 0.0f, bias[1]);
      dko_bound.bias[0] = bias[0];
      dko_bound.bias[1] = bias[1];
   }

   /* colour: the write mask and the blend */
   if (!(bits & GLS_REDMASK))
      mask |= DkColorMask_R;
   if (!(bits & GLS_GREENMASK))
      mask |= DkColorMask_G;
   if (!(bits & GLS_BLUEMASK))
      mask |= DkColorMask_B;
   if (!(bits & GLS_ALPHAMASK) || draw->transmit)
      mask |= DkColorMask_A;
   memset(&write, 0, sizeof(write));
   write.masks = mask;
   if (first || write.masks != dko_bound.write.masks)
   {
      dkCmdBufBindColorWriteState(dko.cmd, &write);
      dko_bound.write = write;
   }

   blending = (bits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS)) != 0 || draw->transmit;
   memset(&color, 0, sizeof(color));
   dkColorStateDefaults(&color);
   color.blendEnableMask = blending ? 1u : 0u;
   if (first || memcmp(&color, &dko_bound.color, sizeof(color)))
   {
      dkCmdBufBindColorState(dko.cmd, &color);
      dko_bound.color = color;
   }
   if (blending)
   {
      from = dko_blend_src(bits);
      to   = dko_blend_dst(bits);
      memset(&blend, 0, sizeof(blend));
      dkBlendStateSetOps(&blend, DkBlendOp_Add, DkBlendOp_Add);
      /* a transmit draw's alpha keeps what is left of the destination */
      dkBlendStateSetFactors(&blend, from, to, draw->transmit ? DkBlendFactor_Zero : from, to);
      if (first || memcmp(&blend, &dko_bound.blend, sizeof(blend)))
      {
         dkCmdBufBindBlendStates(dko.cmd, 0, &blend, 1);
         dko_bound.blend = blend;
      }
   }

   /* depth and stencil */
   swap = draw->mirror ? 1 : 0;
   /* a mirror view swaps the stencil's faces; a face-symmetric test is
    * the same either way */
   memset(&ds, 0, sizeof(ds));
   ds.depthTestEnable   = haveDepth ? 1u : 0u;
   ds.depthWriteEnable  = (haveDepth && !(bits & GLS_DEPTHMASK)) ? 1u : 0u;
   ds.depthCompareOp    = !haveDepth ? DkCompareOp_Always
                        : (bits & GLS_DEPTHFUNC_ALWAYS) ? DkCompareOp_Always
                        : (bits & GLS_DEPTHFUNC_EQUAL)  ? DkCompareOp_Equal
                        : DkCompareOp_Lequal;
   ds.stencilTestEnable = stencil != VKB_STENCIL_OFF ? 1u : 0u;
   dko_stencil_ops(stencil, swap ? 1 : 0, &pass, &depthFail, &compare);
   ds.stencilFrontFailOp      = DkStencilOp_Keep;
   ds.stencilFrontPassOp      = pass;
   ds.stencilFrontDepthFailOp = depthFail;
   ds.stencilFrontCompareOp   = compare;
   dko_stencil_ops(stencil, swap ? 0 : 1, &pass, &depthFail, &compare);
   ds.stencilBackFailOp       = DkStencilOp_Keep;
   ds.stencilBackPassOp       = pass;
   ds.stencilBackDepthFailOp  = depthFail;
   ds.stencilBackCompareOp    = compare;
   if (first || memcmp(&ds, &dko_bound.depthStencil, sizeof(ds)))
   {
      dkCmdBufBindDepthStencilState(dko.cmd, &ds);
      dko_bound.depthStencil = ds;
   }
   if (stencil != VKB_STENCIL_OFF)
   {
      stencilMask = draw->stencilMask ? draw->stencilMask : 0xffu;
      if (first || draw->stencilRef != dko_bound.stencilRef || stencilMask != dko_bound.stencilMask)
      {
         /* every bit is written; the mask is the comparison's */
         dkCmdBufSetStencil(dko.cmd, DkFace_FrontAndBack, 0xff,
               (uint8_t)draw->stencilRef, (uint8_t)stencilMask);
         dko_bound.stencilRef  = draw->stencilRef;
         dko_bound.stencilMask = stencilMask;
      }
   }

   /* The depth bounds test: a light's early-out on the depth already
    * stored.  The GPU has it, so it is used here as under Vulkan. */
   if (depthMin > 0.0f)
   {
      if (dko_bound.boundsOn != 1 || depthMin != dko_bound.depthMin)
      {
         dkCmdBufSetDepthBounds(dko.cmd, 1, depthMin, 1.0f);
         dko_bound.boundsOn = 1;
         dko_bound.depthMin = depthMin;
      }
   }
   else if (dko_bound.boundsOn != 0)
   {
      dkCmdBufSetDepthBounds(dko.cmd, 0, 0.0f, 1.0f);
      dko_bound.boundsOn = 0;
   }

   dko_bound.valid = 1;
   return 1;
}

const DkShader *deko3d_shadow_shader(int sil)
{
   return dko_shadow_shaders[sil != 0];
}

int deko3d_program_fullscreen(unsigned program)
{
#if DKO_DKSH_PRESENT
   return program < VKB_PROGRAM_COUNT && dko_program_sources[program].fullscreen;
#else
   (void)program;
   return 0;
#endif
}

/*
================
deko3d_warm
deko3d_pipeline_misses
deko3d_pipeline_count

There are no pipelines to make: every shader is loaded before the first
frame and the rest is state.  What is counted is the programs, so the
core's report at unload reads the same way under every backend.
================
*/
void deko3d_warm(const vkb_draw_t *draw, enum vkb_format format, enum vkb_pass pass)
{
   (void)draw;
   (void)format;
   (void)pass;
}

unsigned deko3d_pipeline_misses(void)
{
   return 0;
}

unsigned deko3d_pipeline_count(void)
{
   return dko_shader_count ? (unsigned)VKB_PROGRAM_COUNT : 0u;
}

/* warming makes its state objects there and then, and the driver keeps
 * what it compiled itself */
int deko3d_warm_ahead(int on)
{
   (void)on;
   return 0;
}

void deko3d_cache_file(const char *path)
{
   (void)path;
}

/*
================
deko3d_states_init
deko3d_states_shutdown
================
*/
int deko3d_states_init(void)
{
   memset(dko_shaders, 0, sizeof(dko_shaders));
   memset((void *)dko_program_shaders, 0, sizeof(dko_program_shaders));
   dko_shader_count = 0;
   dko_code         = NULL;
   deko3d_state_reset();
   return dko_shaders_load();
}

void deko3d_states_shutdown(void)
{
   if (dko_code)
      deko3d_memory_free(dko_code);
   dko_code         = NULL;
   dko_shader_count = 0;
   memset((void *)dko_program_shaders, 0, sizeof(dko_program_shaders));
}
