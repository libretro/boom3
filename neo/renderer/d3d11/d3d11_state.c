/*
 * dx11_state: the state objects and shaders a draw binds, all of them
 * made before any draw asks for one.
 *
 * AGENTS.md's rule for the Vulkan backend holds here for the same reason:
 * nothing is created on the draw path.  D3D11 state objects are cheaper to
 * make than a Vulkan pipeline and the runtime dedupes them, but creating
 * one is still a driver call that can allocate, and the first frame after
 * a level load is the frame the player watches.  So this keeps the same
 * discipline: a key is derived in one place, every key a frame will bind
 * is warmed at init or as a material is parsed, and a key that was not
 * warmed is still served - the draw renders - and counted.
 *
 * The key is the Vulkan backend's, masked the same way, because the two
 * renderers are driven by the same engine side and have to agree on which
 * draws share state.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d11_internal.h"
#include "dxbc/dxbc_index.h"

/* the engine's state bits (tr_local.h), mirrored as vk_pipeline.c mirrors
 * them: the C backends cannot include the engine's C++ headers */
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

/* The blend factors the engine's low nibbles name.  tr_local.h's order. */
#define GLS_SRCBLEND_ZERO                 0x00000001
#define GLS_SRCBLEND_ONE                  0x00000000
#define GLS_SRCBLEND_DST_COLOR            0x00000003
#define GLS_SRCBLEND_ONE_MINUS_DST_COLOR  0x00000004
#define GLS_SRCBLEND_SRC_ALPHA            0x00000005
#define GLS_SRCBLEND_ONE_MINUS_SRC_ALPHA  0x00000006
#define GLS_SRCBLEND_DST_ALPHA            0x00000007
#define GLS_SRCBLEND_ONE_MINUS_DST_ALPHA  0x00000008
#define GLS_SRCBLEND_ALPHA_SATURATE       0x00000009

#define GLS_DSTBLEND_ZERO                 0x00000000
#define GLS_DSTBLEND_ONE                  0x00000020
#define GLS_DSTBLEND_SRC_COLOR            0x00000030
#define GLS_DSTBLEND_ONE_MINUS_SRC_COLOR  0x00000040
#define GLS_DSTBLEND_SRC_ALPHA            0x00000050
#define GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA  0x00000060
#define GLS_DSTBLEND_DST_ALPHA            0x00000070
#define GLS_DSTBLEND_ONE_MINUS_DST_ALPHA  0x00000080

/* What the key carries, which is what a state object reads: the blend
 * factors, the write masks, the line fill mode and the depth function.
 * The alpha test bits are the shader's, through its block, so two stages
 * apart only in those share state. */
#define DX11_STATE_BITS (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_DEPTHMASK \
      | GLS_REDMASK | GLS_GREENMASK | GLS_BLUEMASK | GLS_ALPHAMASK | GLS_POLYMODE_LINE \
      | GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHFUNC_EQUAL)

#define DX11_STATE_SLOTS 512

typedef struct dx11_state_key
{
   unsigned      stateBits;
   /* Vulkan sets these per draw; D3D11 carries them in state objects, so
    * they are part of what a state object is and have to be warmed with
    * it. */
   unsigned      stencilMask;
   float         depthBias[2];     /* polygon offset: units, slope factor */
   unsigned char cull;
   unsigned char stencil;
   unsigned char lineMode;
   unsigned char mirror;
   unsigned char transmit;
   unsigned char pad[3];           /* the key is compared with memcmp */
} dx11_state_key_t;

typedef struct dx11_state_entry
{
   dx11_state_key_t         key;
   ID3D11BlendState         *blend;
   ID3D11DepthStencilState  *depth;
   ID3D11RasterizerState    *raster;
} dx11_state_entry_t;

static dx11_state_entry_t dx11_states[DX11_STATE_SLOTS];
static unsigned            dx11_states_made;
static unsigned            dx11_states_missed;

/*
================
dx11_state_key_normalize

One place derives the key, as vkb_pipeline_key_normalize does, so a warm
and the draw it was warmed for cannot disagree.  Anything the state
objects do not read is cleared here.
================
*/
static void dx11_state_key_normalize(dx11_state_key_t *key)
{
   key->stateBits &= DX11_STATE_BITS;

   /* line mode is one thing whichever way it is asked for */
   if (key->stateBits & GLS_POLYMODE_LINE)
   {
      key->stateBits &= ~(unsigned)GLS_POLYMODE_LINE;
      key->lineMode = 1;
   }

   /* a mirror view swaps the stencil's faces; with the stencil off, or a
    * face-symmetric test, the state is the same one */
   if (key->stencil == VKB_STENCIL_OFF || key->stencil == VKB_STENCIL_TEST)
      key->mirror = 0;

   /* with the stencil off the masks are not read */
   if (key->stencil == VKB_STENCIL_OFF)
      key->stencilMask = 0;
   else if (!key->stencilMask)
      key->stencilMask = 0xff;

   /* the key is compared with memcmp, so the padding has to be known */
   memset(key->pad, 0, sizeof(key->pad));
}

/*
================
d3d11_blend_factor

The engine's blend nibble as a D3D11 factor.  The colour and alpha
factors are the same in the engine, which is what GL's glBlendFunc gave
it, so one translation serves both.
================
*/
static D3D11_BLEND dx11_blend_src(unsigned bits)
{
   switch (bits & GLS_SRCBLEND_BITS)
   {
      case GLS_SRCBLEND_ZERO:                return D3D11_BLEND_ZERO;
      case GLS_SRCBLEND_DST_COLOR:           return D3D11_BLEND_DEST_COLOR;
      case GLS_SRCBLEND_ONE_MINUS_DST_COLOR: return D3D11_BLEND_INV_DEST_COLOR;
      case GLS_SRCBLEND_SRC_ALPHA:           return D3D11_BLEND_SRC_ALPHA;
      case GLS_SRCBLEND_ONE_MINUS_SRC_ALPHA: return D3D11_BLEND_INV_SRC_ALPHA;
      case GLS_SRCBLEND_DST_ALPHA:           return D3D11_BLEND_DEST_ALPHA;
      case GLS_SRCBLEND_ONE_MINUS_DST_ALPHA: return D3D11_BLEND_INV_DEST_ALPHA;
      case GLS_SRCBLEND_ALPHA_SATURATE:      return D3D11_BLEND_SRC_ALPHA_SAT;
      case GLS_SRCBLEND_ONE:
      default:                               return D3D11_BLEND_ONE;
   }
}

static D3D11_BLEND dx11_blend_dst(unsigned bits)
{
   switch (bits & GLS_DSTBLEND_BITS)
   {
      case GLS_DSTBLEND_ONE:                 return D3D11_BLEND_ONE;
      case GLS_DSTBLEND_SRC_COLOR:           return D3D11_BLEND_SRC_COLOR;
      case GLS_DSTBLEND_ONE_MINUS_SRC_COLOR: return D3D11_BLEND_INV_SRC_COLOR;
      case GLS_DSTBLEND_SRC_ALPHA:           return D3D11_BLEND_SRC_ALPHA;
      case GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA: return D3D11_BLEND_INV_SRC_ALPHA;
      case GLS_DSTBLEND_DST_ALPHA:           return D3D11_BLEND_DEST_ALPHA;
      case GLS_DSTBLEND_ONE_MINUS_DST_ALPHA: return D3D11_BLEND_INV_DEST_ALPHA;
      case GLS_DSTBLEND_ZERO:
      default:                               return D3D11_BLEND_ZERO;
   }
}

/*
================
dx11_blend_alpha_of

A colour factor as the alpha channel's.  D3D11 refuses the _COLOR factors
in SrcBlendAlpha and DestBlendAlpha - the blend state fails to create -
where GL and Vulkan read them as the alpha of the same colour; and
saturate's alpha factor is one.
================
*/
static D3D11_BLEND dx11_blend_alpha_of(D3D11_BLEND factor)
{
   switch (factor)
   {
      case D3D11_BLEND_SRC_COLOR:      return D3D11_BLEND_SRC_ALPHA;
      case D3D11_BLEND_INV_SRC_COLOR:  return D3D11_BLEND_INV_SRC_ALPHA;
      case D3D11_BLEND_DEST_COLOR:     return D3D11_BLEND_DEST_ALPHA;
      case D3D11_BLEND_INV_DEST_COLOR: return D3D11_BLEND_INV_DEST_ALPHA;
      case D3D11_BLEND_SRC_ALPHA_SAT:  return D3D11_BLEND_ONE;
      default:                         return factor;
   }
}

/*
================
dx11_blend_make

A draw blends when its factors are not one-and-zero.  The alpha channel
takes the same factors as the colour, except for a transmit draw: there
the alpha keeps what is left of the destination, the colour's destination
factor applied to it alone and written whatever the alpha mask says, which
is what the half resolution particle target wants.
================
*/
static ID3D11BlendState *dx11_blend_make(const dx11_state_key_t *key)
{
   D3D11_BLEND_DESC desc;
   ID3D11BlendState *state = NULL;
   D3D11_BLEND src = dx11_blend_src(key->stateBits);
   D3D11_BLEND dst = dx11_blend_dst(key->stateBits);
   UINT8 mask = 0;

   memset(&desc, 0, sizeof(desc));

   if (!(key->stateBits & GLS_REDMASK))
      mask |= D3D11_COLOR_WRITE_ENABLE_RED;
   if (!(key->stateBits & GLS_GREENMASK))
      mask |= D3D11_COLOR_WRITE_ENABLE_GREEN;
   if (!(key->stateBits & GLS_BLUEMASK))
      mask |= D3D11_COLOR_WRITE_ENABLE_BLUE;
   if (!(key->stateBits & GLS_ALPHAMASK) || key->transmit)
      mask |= D3D11_COLOR_WRITE_ENABLE_ALPHA;

   desc.RenderTarget[0].BlendEnable = (src != D3D11_BLEND_ONE || dst != D3D11_BLEND_ZERO)
         ? TRUE : FALSE;
   desc.RenderTarget[0].SrcBlend       = src;
   desc.RenderTarget[0].DestBlend      = dst;
   desc.RenderTarget[0].BlendOp        = D3D11_BLEND_OP_ADD;
   if (key->transmit)
   {
      desc.RenderTarget[0].SrcBlendAlpha  = D3D11_BLEND_ZERO;
      desc.RenderTarget[0].DestBlendAlpha = dx11_blend_alpha_of(dst);
   }
   else
   {
      desc.RenderTarget[0].SrcBlendAlpha  = dx11_blend_alpha_of(src);
      desc.RenderTarget[0].DestBlendAlpha = dx11_blend_alpha_of(dst);
   }
   desc.RenderTarget[0].BlendOpAlpha             = D3D11_BLEND_OP_ADD;
   desc.RenderTarget[0].RenderTargetWriteMask    = mask;

   if (FAILED(ID3D11Device_CreateBlendState(d3d11.device, &desc, &state)))
      return NULL;
   return state;
}

/*
================
dx11_stencil_face

The stencil ops a key names, for one face.  `back` is the face the engine
calls back; under FrontCounterClockwise that is D3D11's BackFace, which is
why the two calls below pass it that way round.  A mirror view swaps them,
which the key carries.
================
*/
static void dx11_stencil_face(D3D11_DEPTH_STENCILOP_DESC *face, unsigned char stencil, int back)
{
   face->StencilFailOp      = D3D11_STENCIL_OP_KEEP;
   face->StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
   face->StencilPassOp      = D3D11_STENCIL_OP_KEEP;
   face->StencilFunc        = D3D11_COMPARISON_ALWAYS;

   switch (stencil)
   {
      case VKB_STENCIL_TEST:
         /* passes where the stencil is at most the reference */
         face->StencilFunc = D3D11_COMPARISON_GREATER_EQUAL;
         break;
      case VKB_STENCIL_SHADOW_PASS:
         /* depth-pass volumes: the back faces increment, the front
          * decrement, both on the test passing */
         face->StencilPassOp = back ? D3D11_STENCIL_OP_INCR_SAT : D3D11_STENCIL_OP_DECR_SAT;
         break;
      case VKB_STENCIL_SHADOW_FAIL:
         /* depth-fail volumes: the back faces decrement, the front
          * increment, both where the depth test fails */
         face->StencilDepthFailOp = back ? D3D11_STENCIL_OP_DECR_SAT : D3D11_STENCIL_OP_INCR_SAT;
         break;
      case VKB_STENCIL_MARK:
         /* the reference written wherever the draw passes */
         face->StencilPassOp = D3D11_STENCIL_OP_REPLACE;
         break;
      case VKB_STENCIL_MARKED:
         face->StencilFunc = D3D11_COMPARISON_EQUAL;
         break;
      case VKB_STENCIL_UNMARKED:
         face->StencilFunc = D3D11_COMPARISON_NOT_EQUAL;
         break;
      case VKB_STENCIL_OFF:
      default:
         break;
   }
}

/*
================
dx11_depth_make
================
*/
static ID3D11DepthStencilState *dx11_depth_make(const dx11_state_key_t *key)
{
   D3D11_DEPTH_STENCIL_DESC desc;
   ID3D11DepthStencilState *state = NULL;
   int swap = key->mirror ? 1 : 0;

   memset(&desc, 0, sizeof(desc));

   desc.DepthEnable    = TRUE;
   desc.DepthWriteMask = (key->stateBits & GLS_DEPTHMASK)
         ? D3D11_DEPTH_WRITE_MASK_ZERO : D3D11_DEPTH_WRITE_MASK_ALL;

   if (key->stateBits & GLS_DEPTHFUNC_ALWAYS)
      desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
   else if (key->stateBits & GLS_DEPTHFUNC_EQUAL)
      desc.DepthFunc = D3D11_COMPARISON_EQUAL;
   else
      desc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;

   desc.StencilEnable    = (key->stencil != VKB_STENCIL_OFF) ? TRUE : FALSE;
   desc.StencilReadMask  = (UINT8)(key->stencilMask ? key->stencilMask : 0xff);
   desc.StencilWriteMask = (UINT8)(key->stencilMask ? key->stencilMask : 0xff);

   dx11_stencil_face(&desc.FrontFace, key->stencil, swap ? 1 : 0);
   dx11_stencil_face(&desc.BackFace,  key->stencil, swap ? 0 : 1);

   if (FAILED(ID3D11Device_CreateDepthStencilState(d3d11.device, &desc, &state)))
      return NULL;
   return state;
}

/*
================
dx11_raster_make

The depth bias is dynamic in the engine - the polygon offset changes per
draw - and D3D11 carries it in the rasterizer state, which a draw cannot
change.  The engine uses one offset throughout (r_offsetFactor and
r_offsetUnits), so the state carries that and a draw that asks for a
different one is drawn with it; the alternative is a rasterizer state per
offset, made on the draw path, which the rule above forbids.
================
*/
static ID3D11RasterizerState *dx11_raster_make(const dx11_state_key_t *key)
{
   D3D11_RASTERIZER_DESC desc;
   ID3D11RasterizerState *state = NULL;

   memset(&desc, 0, sizeof(desc));

   desc.FillMode = key->lineMode ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;

   /* The cull mode is inverted on purpose.  The Vulkan backend declares
    * VK_FRONT_FACE_CLOCKWISE with a negative-height viewport, under which a
    * triangle the engine calls front facing has positive signed area;
    * D3D11 needs no flip, because its NDC y already points the way GL's
    * does, so under FrontCounterClockwise the positive-area triangle is
    * D3D11's FRONT.  Culling what the engine calls the back face therefore
    * means culling D3D11's front.  The stencil faces below are assigned to
    * match this same convention: all three move together or none do. */
   switch (key->cull)
   {
      case VKB_CULL_BACK:   desc.CullMode = D3D11_CULL_FRONT; break;
      case VKB_CULL_FRONT:  desc.CullMode = D3D11_CULL_BACK;  break;
      case VKB_CULL_NONE:
      default:               desc.CullMode = D3D11_CULL_NONE;  break;
   }

   desc.FrontCounterClockwise = TRUE;
   desc.DepthClipEnable       = TRUE;
   desc.ScissorEnable         = TRUE;

   /* The engine's offset is in GL's terms: units scaled by the depth
    * buffer's smallest resolvable difference, which is what D3D11's integer
    * DepthBias means on a unorm depth buffer, and a slope factor. */
   desc.DepthBias            = (INT)key->depthBias[0];
   desc.SlopeScaledDepthBias = key->depthBias[1];

   if (FAILED(ID3D11Device_CreateRasterizerState(d3d11.device, &desc, &state)))
      return NULL;
   return state;
}

/*
================
dx11_state_find
================
*/
static dx11_state_entry_t *dx11_state_find(const dx11_state_key_t *key)
{
   unsigned i;

   for (i = 0; i < dx11_states_made; i++)
   {
      if (memcmp(&dx11_states[i].key, key, sizeof(*key)) == 0)
         return &dx11_states[i];
   }
   return NULL;
}

/*
================
dx11_state_add
================
*/
static dx11_state_entry_t *dx11_state_add(const dx11_state_key_t *key)
{
   dx11_state_entry_t *entry;

   if (dx11_states_made == DX11_STATE_SLOTS)
      return NULL;

   entry = &dx11_states[dx11_states_made];
   memset(entry, 0, sizeof(*entry));
   entry->key    = *key;
   entry->blend  = dx11_blend_make(key);
   entry->depth  = dx11_depth_make(key);
   entry->raster = dx11_raster_make(key);

   if (!entry->blend || !entry->depth || !entry->raster)
   {
      if (entry->blend)
         ID3D11BlendState_Release(entry->blend);
      if (entry->depth)
         ID3D11DepthStencilState_Release(entry->depth);
      if (entry->raster)
         ID3D11RasterizerState_Release(entry->raster);
      memset(entry, 0, sizeof(*entry));
      return NULL;
   }

   dx11_states_made++;
   return entry;
}

/*
================
d3d11_state_warm

Built ahead of any draw: at init for the passes whose state is fixed, as a
material is parsed for its stages.  Idempotent.
================
*/
/*
================
dx11_state_key_from_draw

One place derives the key, so a warm and the draw it was warmed for cannot
disagree: d3d11_warm and the bind both come through here.
================
*/
static void dx11_state_key_from_draw(dx11_state_key_t *key, const struct vkb_draw *draw)
{
   memset(key, 0, sizeof(*key));
   key->stateBits    = draw->stateBits;
   key->stencilMask  = draw->stencilMask;
   key->depthBias[0] = draw->depthBias[0];
   key->depthBias[1] = draw->depthBias[1];
   key->cull         = draw->cull;
   key->stencil      = draw->stencil;
   key->lineMode     = draw->lineMode;
   key->mirror       = draw->mirror;
   key->transmit     = draw->transmit;
   dx11_state_key_normalize(key);
}

/*
================
d3d11_warm

Built ahead of any draw: at init for the passes whose state is fixed, as a
material is parsed for its stages.  Idempotent.
================
*/
void d3d11_warm(const struct vkb_draw *draw, enum vkb_format format, enum vkb_pass pass)
{
   dx11_state_key_t key;

   /* The format and the pass are what a Vulkan pipeline needs and a D3D11
    * state object does not - state objects do not carry the render target's
    * format - so they are taken and not used, which keeps the engine side
    * one call for every backend. */
   (void)format;
   (void)pass;

   if (!draw)
      return;
   dx11_state_key_from_draw(&key, draw);

   if (dx11_state_find(&key))
      return;
   dx11_state_add(&key);
}

/*
================
dx11_state_get

The state a draw binds.  A linear table: a frame reuses a few dozen
combinations and the lookup is a memcmp each.  Every key is meant to have
been warmed; one that was not is made here so the draw still renders, and
counted, because that is state created on the draw path.
================
*/
static dx11_state_entry_t *dx11_state_get(const struct vkb_draw *draw)
{
   dx11_state_key_t key;
   dx11_state_entry_t *entry;

   dx11_state_key_from_draw(&key, draw);

   entry = dx11_state_find(&key);
   if (entry)
      return entry;

   dx11_states_missed++;
   return dx11_state_add(&key);
}

/* the state objects the context has, so a draw sets only what differs */
static struct
{
   ID3D11BlendState        *blend;
   ID3D11DepthStencilState *depth;
   ID3D11RasterizerState   *raster;
   unsigned                 stencilRef;
} dx11_bound;

/*
================
d3d11_state_bind
================
*/
int d3d11_state_bind(const struct vkb_draw *draw)
{
   static const float blendFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   dx11_state_entry_t *entry;

   if (!draw)
      return 0;
   entry = dx11_state_get(draw);
   if (!entry)
      return 0;

   /* Each of the three only when it is not the one bound: consecutive
    * draws mostly share them - a light's interactions differ in none, a
    * surface's stages often only in the blend. */
   if (entry->blend != dx11_bound.blend)
   {
      ID3D11DeviceContext_OMSetBlendState(d3d11.context, entry->blend, blendFactor, 0xffffffffu);
      dx11_bound.blend = entry->blend;
   }
   if (entry->depth != dx11_bound.depth || draw->stencilRef != dx11_bound.stencilRef)
   {
      ID3D11DeviceContext_OMSetDepthStencilState(d3d11.context, entry->depth, draw->stencilRef);
      dx11_bound.depth      = entry->depth;
      dx11_bound.stencilRef = draw->stencilRef;
   }
   if (entry->raster != dx11_bound.raster)
   {
      ID3D11DeviceContext_RSSetState(d3d11.context, entry->raster);
      dx11_bound.raster = entry->raster;
   }
   return 1;
}

/*
================
d3d11_state_unbound

What d3d11_state_bind believes is bound no longer is: the frontend has had
the context, or a clear bound its own state.
================
*/
void d3d11_state_unbound(void)
{
   memset(&dx11_bound, 0, sizeof(dx11_bound));
   dx11_bound.stencilRef = 0xffffffffu;
}

unsigned d3d11_pipeline_misses(void)
{
   return dx11_states_missed;
}

unsigned d3d11_pipeline_count(void)
{
   return dx11_states_made;
}

/* warming makes its state objects there and then, and the driver keeps
 * what it compiled itself */
int d3d11_warm_ahead(int on)
{
   (void)on;
   return 0;
}

void d3d11_cache_file(const char *path)
{
   (void)path;
}

/*
================
dx11_clear_states_make
d3d11_clear_state_bind

A clear inside a scissor is drawn: D3D11's ClearDepthStencilView takes no
rectangle.  Its state is fixed - no colour written, the depth test always
passing, the stencil replaced - and made here once, in the three forms a
clear comes in: depth, stencil, both.
================
*/
static ID3D11BlendState        *dx11_clear_blend;
static ID3D11RasterizerState   *dx11_clear_raster;
static ID3D11DepthStencilState *dx11_clear_depth[3];  /* depth, stencil, both */

static int dx11_clear_states_make(void)
{
   D3D11_BLEND_DESC bd;
   D3D11_RASTERIZER_DESC rd;
   unsigned i;

   memset(&bd, 0, sizeof(bd));
   bd.RenderTarget[0].SrcBlend       = D3D11_BLEND_ONE;
   bd.RenderTarget[0].DestBlend      = D3D11_BLEND_ZERO;
   bd.RenderTarget[0].BlendOp        = D3D11_BLEND_OP_ADD;
   bd.RenderTarget[0].SrcBlendAlpha  = D3D11_BLEND_ONE;
   bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
   bd.RenderTarget[0].BlendOpAlpha   = D3D11_BLEND_OP_ADD;
   bd.RenderTarget[0].RenderTargetWriteMask = 0;
   if (FAILED(ID3D11Device_CreateBlendState(d3d11.device, &bd, &dx11_clear_blend)))
      return 0;

   memset(&rd, 0, sizeof(rd));
   rd.FillMode        = D3D11_FILL_SOLID;
   rd.CullMode        = D3D11_CULL_NONE;
   rd.DepthClipEnable = FALSE;      /* the depth is the viewport's, pinned to the far plane */
   rd.ScissorEnable   = TRUE;
   if (FAILED(ID3D11Device_CreateRasterizerState(d3d11.device, &rd, &dx11_clear_raster)))
      return 0;

   for (i = 0; i < 3; i++)
   {
      D3D11_DEPTH_STENCIL_DESC dd;
      const int depth   = i != 1;
      const int stencil = i != 0;

      memset(&dd, 0, sizeof(dd));
      dd.DepthEnable      = depth ? TRUE : FALSE;
      dd.DepthWriteMask   = depth ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
      dd.DepthFunc        = D3D11_COMPARISON_ALWAYS;
      dd.StencilEnable    = stencil ? TRUE : FALSE;
      dd.StencilReadMask  = 0xff;
      dd.StencilWriteMask = 0xff;
      dd.FrontFace.StencilFailOp      = D3D11_STENCIL_OP_REPLACE;
      dd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_REPLACE;
      dd.FrontFace.StencilPassOp      = D3D11_STENCIL_OP_REPLACE;
      dd.FrontFace.StencilFunc        = D3D11_COMPARISON_ALWAYS;
      dd.BackFace = dd.FrontFace;
      if (FAILED(ID3D11Device_CreateDepthStencilState(d3d11.device, &dd, &dx11_clear_depth[i])))
         return 0;
   }
   return 1;
}

static void dx11_clear_states_free(void)
{
   unsigned i;

   if (dx11_clear_blend)
      ID3D11BlendState_Release(dx11_clear_blend);
   if (dx11_clear_raster)
      ID3D11RasterizerState_Release(dx11_clear_raster);
   for (i = 0; i < 3; i++)
   {
      if (dx11_clear_depth[i])
         ID3D11DepthStencilState_Release(dx11_clear_depth[i]);
      dx11_clear_depth[i] = NULL;
   }
   dx11_clear_blend  = NULL;
   dx11_clear_raster = NULL;
}

void d3d11_clear_state_bind(int depth, int stencil, unsigned stencilValue)
{
   static const float blendFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

   ID3D11DeviceContext_OMSetBlendState(d3d11.context, dx11_clear_blend, blendFactor, 0xffffffffu);
   ID3D11DeviceContext_OMSetDepthStencilState(d3d11.context,
         dx11_clear_depth[depth && stencil ? 2 : stencil ? 1 : 0], stencilValue);
   ID3D11DeviceContext_RSSetState(d3d11.context, dx11_clear_raster);
   d3d11_state_unbound();
}

/*
================
d3d11_states_init

The shader bytecode has to be in the tree for the renderer to draw
anything.  A tree whose dxbc_index.h is still the placeholder has none,
and there the backend refuses to come up rather than coming up and drawing
nothing.
================
*/
int d3d11_states_init(void)
{
   memset(dx11_states, 0, sizeof(dx11_states));
   dx11_states_made  = 0;
   dx11_states_missed = 0;

#if !DX11_DXBC_PRESENT
   /* tools/d3d_shaders/compile.sh has not been run */
   return 0;
#else
   return dx11_clear_states_make();
#endif
}

/*
================
d3d11_states_shutdown
================
*/
void d3d11_states_shutdown(void)
{
   unsigned i;

   for (i = 0; i < dx11_states_made; i++)
   {
      if (dx11_states[i].blend)
         ID3D11BlendState_Release(dx11_states[i].blend);
      if (dx11_states[i].depth)
         ID3D11DepthStencilState_Release(dx11_states[i].depth);
      if (dx11_states[i].raster)
         ID3D11RasterizerState_Release(dx11_states[i].raster);
   }
   memset(dx11_states, 0, sizeof(dx11_states));
   dx11_states_made = 0;
   dx11_clear_states_free();
   d3d11_state_unbound();
}
