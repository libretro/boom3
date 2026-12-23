/*
 * d3d9_state: a draw's render state.
 *
 * Direct3D 9 has no state objects and no pipelines: a state is a number
 * set on the device and it stays set.  So there is nothing to make ahead of
 * a draw and nothing a draw can miss - d3d9_warm does nothing and
 * d3d9_pipeline_misses is 0 by construction - and what this module does is
 * turn a draw's description into the states it means and set the ones that
 * differ from what the device has.
 *
 * What the device has is remembered here, one value per state.  It is
 * forgotten whenever the frontend has had the device (d3d9_state_unbound),
 * after which every state a draw relies on is set again by the first draw
 * that needs it.
 *
 * The conventions are the D3D11 backend's, since the clip space is the
 * same one: a triangle the engine calls front facing is counter-clockwise
 * to Direct3D, so culling the engine's back face is D3DCULL_CW's opposite,
 * and the stencil's two faces follow the same rule.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d9_internal.h"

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

/* every render state Direct3D 9 numbers is below this */
#define DX9_RENDER_STATES 256

static DWORD         dx9_rs_value[DX9_RENDER_STATES];
static unsigned char dx9_rs_known[DX9_RENDER_STATES];

static void dx9_rs(D3DRENDERSTATETYPE state, DWORD value)
{
   if (dx9_rs_known[state] && dx9_rs_value[state] == value)
      return;
   IDirect3DDevice9_SetRenderState(d3d9.device, state, value);
   dx9_rs_value[state] = value;
   dx9_rs_known[state] = 1;
}

static DWORD dx9_float_bits(float f)
{
   DWORD d;

   memcpy(&d, &f, sizeof(d));
   return d;
}

/*
================
dx9_blend_src
dx9_blend_dst

The engine's blend nibble as a Direct3D 9 factor.
================
*/
static DWORD dx9_blend_src(unsigned bits)
{
   switch (bits & GLS_SRCBLEND_BITS)
   {
      case GLS_SRCBLEND_ZERO:                return D3DBLEND_ZERO;
      case GLS_SRCBLEND_DST_COLOR:           return D3DBLEND_DESTCOLOR;
      case GLS_SRCBLEND_ONE_MINUS_DST_COLOR: return D3DBLEND_INVDESTCOLOR;
      case GLS_SRCBLEND_SRC_ALPHA:           return D3DBLEND_SRCALPHA;
      case GLS_SRCBLEND_ONE_MINUS_SRC_ALPHA: return D3DBLEND_INVSRCALPHA;
      case GLS_SRCBLEND_DST_ALPHA:           return D3DBLEND_DESTALPHA;
      case GLS_SRCBLEND_ONE_MINUS_DST_ALPHA: return D3DBLEND_INVDESTALPHA;
      case GLS_SRCBLEND_ALPHA_SATURATE:      return D3DBLEND_SRCALPHASAT;
      case GLS_SRCBLEND_ONE:
      default:                               return D3DBLEND_ONE;
   }
}

static DWORD dx9_blend_dst(unsigned bits)
{
   switch (bits & GLS_DSTBLEND_BITS)
   {
      case GLS_DSTBLEND_ONE:                 return D3DBLEND_ONE;
      case GLS_DSTBLEND_SRC_COLOR:           return D3DBLEND_SRCCOLOR;
      case GLS_DSTBLEND_ONE_MINUS_SRC_COLOR: return D3DBLEND_INVSRCCOLOR;
      case GLS_DSTBLEND_SRC_ALPHA:           return D3DBLEND_SRCALPHA;
      case GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA: return D3DBLEND_INVSRCALPHA;
      case GLS_DSTBLEND_DST_ALPHA:           return D3DBLEND_DESTALPHA;
      case GLS_DSTBLEND_ONE_MINUS_DST_ALPHA: return D3DBLEND_INVDESTALPHA;
      case GLS_DSTBLEND_ZERO:
      default:                               return D3DBLEND_ZERO;
   }
}

/*
================
dx9_stencil_face

The stencil ops a draw names, for one face.  `back` is the face the engine
calls back, which is Direct3D's clockwise one; a mirror view swaps them.
ccw picks which face's states are set: Direct3D 9 numbers the
counter-clockwise face's separately.
================
*/
static void dx9_stencil_face(int ccw, unsigned char stencil, int back)
{
   DWORD fail = D3DSTENCILOP_KEEP, zfail = D3DSTENCILOP_KEEP, pass = D3DSTENCILOP_KEEP;
   DWORD func = D3DCMP_ALWAYS;

   switch (stencil)
   {
      case VKB_STENCIL_TEST:
         /* passes where the stencil is at most the reference */
         func = D3DCMP_GREATEREQUAL;
         break;
      case VKB_STENCIL_SHADOW_PASS:
         /* depth-pass volumes: the back faces increment, the front
          * decrement, both on the test passing */
         pass = back ? D3DSTENCILOP_INCRSAT : D3DSTENCILOP_DECRSAT;
         break;
      case VKB_STENCIL_SHADOW_FAIL:
         /* depth-fail volumes: the back faces decrement, the front
          * increment, both where the depth test fails */
         zfail = back ? D3DSTENCILOP_DECRSAT : D3DSTENCILOP_INCRSAT;
         break;
      case VKB_STENCIL_MARK:
         /* the reference written wherever the draw passes */
         pass = D3DSTENCILOP_REPLACE;
         break;
      case VKB_STENCIL_MARKED:
         func = D3DCMP_EQUAL;
         break;
      case VKB_STENCIL_UNMARKED:
         func = D3DCMP_NOTEQUAL;
         break;
      default:
         break;
   }
   dx9_rs(ccw ? D3DRS_CCW_STENCILFAIL  : D3DRS_STENCILFAIL,  fail);
   dx9_rs(ccw ? D3DRS_CCW_STENCILZFAIL : D3DRS_STENCILZFAIL, zfail);
   dx9_rs(ccw ? D3DRS_CCW_STENCILPASS  : D3DRS_STENCILPASS,  pass);
   dx9_rs(ccw ? D3DRS_CCW_STENCILFUNC  : D3DRS_STENCILFUNC,  func);
}

/*
================
d3d9_state_bind

The states a draw means, each set only where the device has another value.
================
*/
int d3d9_state_bind(const struct vkb_draw *draw)
{
   unsigned bits;
   DWORD src, dst, mask = 0;
   int lineMode;

   if (!draw)
      return 0;
   bits     = draw->stateBits;
   lineMode = draw->lineMode || (bits & GLS_POLYMODE_LINE);

   /* what no draw of the core's changes, after the frontend had the device */
   dx9_rs(D3DRS_ZENABLE, D3DZB_TRUE);
   dx9_rs(D3DRS_ALPHATESTENABLE, FALSE);
   dx9_rs(D3DRS_SCISSORTESTENABLE, TRUE);
   dx9_rs(D3DRS_LIGHTING, FALSE);
   dx9_rs(D3DRS_FOGENABLE, FALSE);
   dx9_rs(D3DRS_CLIPPLANEENABLE, 0);
   dx9_rs(D3DRS_SRGBWRITEENABLE, FALSE);
   dx9_rs(D3DRS_MULTISAMPLEANTIALIAS, FALSE);
   dx9_rs(D3DRS_BLENDOP, D3DBLENDOP_ADD);
   dx9_rs(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
   dx9_rs(D3DRS_STENCILWRITEMASK, 0xff);

   /* blend: on when the factors are not one-and-zero.  The alpha channel
    * takes the colour's factors, which Direct3D 9 reads as the alpha's own
    * where they name a colour - except for a transmit draw, whose alpha
    * keeps what is left of the destination: the colour's destination
    * factor applied to it alone, written whatever the alpha mask says. */
   src = dx9_blend_src(bits);
   dst = dx9_blend_dst(bits);
   dx9_rs(D3DRS_ALPHABLENDENABLE, (src != D3DBLEND_ONE || dst != D3DBLEND_ZERO || draw->transmit) ? TRUE : FALSE);
   dx9_rs(D3DRS_SRCBLEND, src);
   dx9_rs(D3DRS_DESTBLEND, dst);
   if (draw->transmit)
   {
      DWORD adst = dst;

      if (adst == D3DBLEND_SRCCOLOR)
         adst = D3DBLEND_SRCALPHA;
      else if (adst == D3DBLEND_INVSRCCOLOR)
         adst = D3DBLEND_INVSRCALPHA;
      dx9_rs(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
      dx9_rs(D3DRS_SRCBLENDALPHA, D3DBLEND_ZERO);
      dx9_rs(D3DRS_DESTBLENDALPHA, adst);
   }
   else
      dx9_rs(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);

   if (!(bits & GLS_REDMASK))
      mask |= D3DCOLORWRITEENABLE_RED;
   if (!(bits & GLS_GREENMASK))
      mask |= D3DCOLORWRITEENABLE_GREEN;
   if (!(bits & GLS_BLUEMASK))
      mask |= D3DCOLORWRITEENABLE_BLUE;
   if (!(bits & GLS_ALPHAMASK) || draw->transmit)
      mask |= D3DCOLORWRITEENABLE_ALPHA;
   dx9_rs(D3DRS_COLORWRITEENABLE, mask);

   /* depth */
   dx9_rs(D3DRS_ZWRITEENABLE, (bits & GLS_DEPTHMASK) ? FALSE : TRUE);
   dx9_rs(D3DRS_ZFUNC, (bits & GLS_DEPTHFUNC_ALWAYS) ? D3DCMP_ALWAYS
         : (bits & GLS_DEPTHFUNC_EQUAL) ? D3DCMP_EQUAL : D3DCMP_LESSEQUAL);

   /* stencil: both faces in one draw, which the shadow volumes need */
   if (draw->stencil == VKB_STENCIL_OFF)
      dx9_rs(D3DRS_STENCILENABLE, FALSE);
   else
   {
      const int swap = draw->mirror ? 1 : 0;

      dx9_rs(D3DRS_STENCILENABLE, TRUE);
      dx9_rs(D3DRS_TWOSIDEDSTENCILMODE, TRUE);
      dx9_rs(D3DRS_STENCILREF, draw->stencilRef);
      dx9_rs(D3DRS_STENCILMASK, draw->stencilMask ? draw->stencilMask : 0xff);
      dx9_stencil_face(1, draw->stencil, swap ? 1 : 0);
      dx9_stencil_face(0, draw->stencil, swap ? 0 : 1);
   }

   /* rasterizer.  The cull mode reads inverted and is not: see the head
    * of the file. */
   dx9_rs(D3DRS_FILLMODE, lineMode ? D3DFILL_WIREFRAME : D3DFILL_SOLID);
   dx9_rs(D3DRS_CULLMODE, draw->cull == VKB_CULL_BACK ? D3DCULL_CCW
         : draw->cull == VKB_CULL_FRONT ? D3DCULL_CW : D3DCULL_NONE);
   /* The engine's offset is in GL's terms: units of the depth buffer's
    * smallest step, which for 24 bits is 2^-24, and a slope factor. */
   dx9_rs(D3DRS_DEPTHBIAS, dx9_float_bits(draw->depthBias[0] * (1.0f / 16777216.0f)));
   dx9_rs(D3DRS_SLOPESCALEDEPTHBIAS, dx9_float_bits(draw->depthBias[1]));
   return 1;
}

/*
================
d3d9_state_unbound

What d3d9_state_bind believes is set no longer is: the frontend has had the
device.
================
*/
void d3d9_state_unbound(void)
{
   memset(dx9_rs_known, 0, sizeof(dx9_rs_known));
}

/*
================
d3d9_warm
d3d9_pipeline_misses
d3d9_pipeline_count

Nothing is made for a draw, so there is nothing to warm and nothing a draw
can find missing.  The count is of the programs, which is what there is.
================
*/
void d3d9_warm(const struct vkb_draw *draw, enum vkb_format format, enum vkb_pass pass)
{
   (void)draw;
   (void)format;
   (void)pass;
}

unsigned d3d9_pipeline_misses(void)
{
   return 0;
}

unsigned d3d9_pipeline_count(void)
{
   return VKB_PROGRAM_COUNT;
}

/* warming makes its state objects there and then, and the driver keeps
 * what it compiled itself */
int d3d9_warm_ahead(int on)
{
   (void)on;
   return 0;
}

void d3d9_cache_file(const char *path)
{
   (void)path;
}

int d3d9_states_init(void)
{
   d3d9_state_unbound();
   return 1;
}

void d3d9_states_shutdown(void)
{
   d3d9_state_unbound();
}
