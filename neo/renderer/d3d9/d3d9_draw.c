/*
 * d3d9_draw: the shaders, the vertex declarations, and making a draw.
 *
 * Everything a draw binds exists before any draw asks for it: the shader
 * objects are made from the vendored bytecode when the backend comes up,
 * the three vertex declarations with them, and Direct3D 9 has no state
 * objects to make at all (d3d9_state.c).  Nothing here creates a device
 * object once the backend is up.
 *
 * Shader model 3 has no constant buffers.  A shader reads numbered
 * registers, and the table beside its bytecode (d3dbc_index.h) says where
 * in the engine's two blocks each register's value lies; a draw sets them
 * from there.  The view block's go again only when the view or the program
 * changed.
 *
 * It has no sampler objects either, and its sampler registers are the
 * compiler's choice: the same table says which of the draw's texture units
 * each register reads.  What is on each of the device's stages is
 * remembered here, with how it is being read, so a draw sets only what
 * differs.
 *
 * The vertex semantics are the cross-compiler's: a Vulkan location N
 * arrives as TEXCOORD{N}, so the declarations mirror the Vulkan attribute
 * list element for element.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d9_internal.h"
#include "d3dbc/d3dbc_index.h"

typedef struct dx9_program_obj
{
   IDirect3DVertexShader9 *vs;
   IDirect3DPixelShader9  *ps;
} dx9_program_obj_t;

typedef struct dx9_stage
{
   unsigned image;         /* what is set on the stage; DX9_NO_IMAGE when not known */
   unsigned reading;       /* how the stage is set to read: filter, wrap, anisotropy, mips */
} dx9_stage_t;

typedef struct dx9_draw_state
{
   dx9_program_obj_t programs[VKB_PROGRAM_COUNT];
   IDirect3DVertexDeclaration9 *declDrawVert;
   IDirect3DVertexDeclaration9 *declShadow;
   IDirect3DVertexDeclaration9 *declCorners;

   /* the view block, copied once a view and read by every draw in it */
   vkb_view_block_t view;
   unsigned         viewGen;
   unsigned         boundViewGen;

   /* what the device has, so a draw sets only what changed */
   unsigned char    boundProgram;
   IDirect3DVertexDeclaration9 *boundDecl;
   IDirect3DVertexBuffer9      *boundVertexBuffer;
   unsigned                     boundStride;
   IDirect3DIndexBuffer9       *boundIndexBuffer;
   dx9_stage_t      stages[DX9_MAX_STAGES];
} dx9_draw_state_t;

static dx9_draw_state_t dx9_draw_state;

#define DX9_NO_IMAGE   0xffffffffu
#define DX9_NO_PROGRAM 0xff

/*
================
d3d9_draw_image_targeted
d3d9_draw_image_gone

An image is about to be drawn into, copied into, or destroyed.  Direct3D 9
does not take it off the stages it is sampled on, and reading a texture
that is being drawn into is undefined; so it is taken off here, and the
record of what each stage holds goes with it.
================
*/
void d3d9_draw_image_targeted(unsigned image)
{
   unsigned i;

   if (!image)
      return;
   for (i = 0; i < DX9_MAX_STAGES; i++)
   {
      if (dx9_draw_state.stages[i].image == image)
      {
         IDirect3DDevice9_SetTexture(d3d9.device, i, NULL);
         dx9_draw_state.stages[i].image = 0;
      }
   }
}

void d3d9_draw_image_gone(unsigned image)
{
   d3d9_draw_image_targeted(image);
}

/*
================
dx9_bind_reset

Nothing of the core's is set: after the frontend has used the device, and
at init.  The next draw sets everything again.
================
*/
static void dx9_bind_reset(void)
{
   unsigned i;

   d3d9_state_unbound();
   dx9_draw_state.boundViewGen      = 0;
   dx9_draw_state.boundProgram      = DX9_NO_PROGRAM;
   dx9_draw_state.boundDecl         = NULL;
   dx9_draw_state.boundVertexBuffer = NULL;
   dx9_draw_state.boundStride       = 0;
   dx9_draw_state.boundIndexBuffer  = NULL;
   for (i = 0; i < DX9_MAX_STAGES; i++)
   {
      dx9_draw_state.stages[i].image      = DX9_NO_IMAGE;
      dx9_draw_state.stages[i].reading = 0;
   }
}

/*
================
dx9_shader_words

Direct3D 9 reads a shader as 32-bit words, and the bytecode is carried as
bytes, which the compiler may put anywhere.  It is copied into words for
the call that makes the shader - at start-up, into storage that is as large
as the largest shader and is not kept in use after.
================
*/
#define DX9_SHADER_WORDS 32768

static const DWORD *dx9_shader_words(const dx9_shader_source_t *shader)
{
   static DWORD words[DX9_SHADER_WORDS];

   if (shader->bytes > sizeof(words) || (shader->bytes & 3u))
      return NULL;
   memcpy(words, shader->code, shader->bytes);
   return words;
}

/*
================
dx9_programs_make

The shader objects, from the bytecode the build carries.  The table is the
Vulkan backend's program list in the same order, because the engine side
names a program by that enumeration whichever backend is up.
================
*/
static int dx9_programs_make(void)
{
   /* idDrawVert: xyz 0, st 12, normal 20, tangents 32 and 44, color 56 */
   static const D3DVERTEXELEMENT9 drawvert[] =
   {
      { 0,  0, D3DDECLTYPE_FLOAT3,  D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
      { 0, 56, D3DDECLTYPE_UBYTE4N, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1 },
      { 0, 12, D3DDECLTYPE_FLOAT2,  D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 2 },
      { 0, 20, D3DDECLTYPE_FLOAT3,  D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 3 },
      { 0, 32, D3DDECLTYPE_FLOAT3,  D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 4 },
      { 0, 44, D3DDECLTYPE_FLOAT3,  D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 5 },
      D3DDECL_END()
   };
   /* the shadow volume's vec4 */
   static const D3DVERTEXELEMENT9 shadow[] =
   {
      { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
      D3DDECL_END()
   };
   /* a fullscreen pass's three corners */
   static const D3DVERTEXELEMENT9 corners[] =
   {
      { 0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
      D3DDECL_END()
   };
   unsigned i, j;

   if (     FAILED(IDirect3DDevice9_CreateVertexDeclaration(d3d9.device, drawvert, &dx9_draw_state.declDrawVert))
         || FAILED(IDirect3DDevice9_CreateVertexDeclaration(d3d9.device, shadow, &dx9_draw_state.declShadow))
         || FAILED(IDirect3DDevice9_CreateVertexDeclaration(d3d9.device, corners, &dx9_draw_state.declCorners)))
      return 0;

   for (i = 0; i < VKB_PROGRAM_COUNT; i++)
   {
      const dx9_program_source_t *src = &dx9_program_sources[i];
      dx9_program_obj_t *prog = &dx9_draw_state.programs[i];

      if (!src->vs || !src->ps)
         return 0;

      /* Several programs share a vertex shader, and a few a pixel shader:
       * one object for each piece of bytecode. */
      for (j = 0; j < i; j++)
      {
         if (dx9_program_sources[j].vs == src->vs)
         {
            prog->vs = dx9_draw_state.programs[j].vs;
            IDirect3DVertexShader9_AddRef(prog->vs);
            break;
         }
      }
      if (!prog->vs && (FAILED(IDirect3DDevice9_CreateVertexShader(d3d9.device,
            dx9_shader_words(src->vs), &prog->vs)) || !prog->vs))
         return 0;

      for (j = 0; j < i; j++)
      {
         if (dx9_program_sources[j].ps == src->ps)
         {
            prog->ps = dx9_draw_state.programs[j].ps;
            IDirect3DPixelShader9_AddRef(prog->ps);
            break;
         }
      }
      if (!prog->ps && (FAILED(IDirect3DDevice9_CreatePixelShader(d3d9.device,
            dx9_shader_words(src->ps), &prog->ps)) || !prog->ps))
         return 0;
   }
   return 1;
}

/*
================
dx9_set_constants

One shader's registers, from the blocks.  The view block's rows are left
alone when the view and the program are the ones they were set for.
================
*/
static void dx9_set_constants(const dx9_shader_source_t *shader, int pixel, const float *block,
      unsigned blockBytes, int viewToo)
{
   float halfPixel[4];
   unsigned i;

   for (i = 0; i < shader->numConstants; i++)
   {
      const dx9_shader_constant_t *c = &shader->constants[i];
      const float *from;
      unsigned count = c->count;

      switch (c->block)
      {
         case DX9_BLOCK_VIEW:
            if (!viewToo)
               continue;
            if (((unsigned)c->first + count) * 16u > sizeof(dx9_draw_state.view))
               continue;
            from = (const float *)(const void *)&dx9_draw_state.view + (unsigned)c->first * 4u;
            break;
         case DX9_BLOCK_DRAW:
            if ((unsigned)c->first * 16u >= blockBytes)
               continue;
            /* a register past the block's end reads nothing of it */
            if (((unsigned)c->first + count) * 16u > blockBytes)
               count = blockBytes / 16u - (unsigned)c->first;
            from = block + (unsigned)c->first * 4u;
            break;
         default:
            /* What the vertex shaders move the position by so that a pixel's
             * centre falls where Direct3D 9 samples it: half a pixel of
             * the viewport, in clip space one over its size. */
            d3d9_frame_viewport_size(&halfPixel[0], &halfPixel[1]);
            halfPixel[0] = 1.0f / halfPixel[0];
            halfPixel[1] = 1.0f / halfPixel[1];
            halfPixel[2] = 0.0f;
            halfPixel[3] = 0.0f;
            from = halfPixel;
            break;
      }
      if (pixel)
         IDirect3DDevice9_SetPixelShaderConstantF(d3d9.device, c->reg, from, count);
      else
         IDirect3DDevice9_SetVertexShaderConstantF(d3d9.device, c->reg, from, count);
   }
}

/*
================
d3d9_set_view

The view block, kept for every draw in the view.
================
*/
void d3d9_set_view(const vkb_view_block_t *view)
{
   if (!view)
      return;
   dx9_draw_state.view = *view;
   dx9_draw_state.viewGen++;
   if (!dx9_draw_state.viewGen)
      dx9_draw_state.viewGen = 1;
}

/*
================
dx9_stage_sampler

How an image is read, as the stage's sampler states.
================
*/
static void dx9_stage_sampler(unsigned stage, const d3d9_image_t *im)
{
   const int mips = im->levels > 1;
   DWORD minFilter = D3DTEXF_LINEAR, magFilter = D3DTEXF_LINEAR, mipFilter = D3DTEXF_NONE;
   DWORD address;
   unsigned anisotropy = (mips && d3d9.hasAnisotropy) ? im->anisotropy : 1;

   if (anisotropy > d3d9.maxAnisotropy)
      anisotropy = d3d9.maxAnisotropy;

   switch (im->filter)
   {
      case VKB_FILTER_NEAREST:
         minFilter = magFilter = D3DTEXF_POINT;
         mipFilter = mips ? D3DTEXF_POINT : D3DTEXF_NONE;
         anisotropy = 1;
         break;
      case VKB_FILTER_LINEAR_NOMIP:
         /* mip 0 alone */
         anisotropy = 1;
         break;
      case VKB_FILTER_LINEAR_MIP_NEAREST:
         mipFilter = mips ? D3DTEXF_POINT : D3DTEXF_NONE;
         break;
      case VKB_FILTER_LINEAR:
      default:
         mipFilter = mips ? D3DTEXF_LINEAR : D3DTEXF_NONE;
         break;
   }
   if (anisotropy > 1)
   {
      minFilter = D3DTEXF_ANISOTROPIC;
      mipFilter = D3DTEXF_LINEAR;
   }

   switch (im->wrap)
   {
      case VKB_WRAP_CLAMP:
         address = D3DTADDRESS_CLAMP;
         break;
      case VKB_WRAP_CLAMP_TO_ZERO:
      case VKB_WRAP_CLAMP_TO_ZERO_ALPHA:
         address = D3DTADDRESS_BORDER;
         break;
      case VKB_WRAP_REPEAT:
      default:
         address = D3DTADDRESS_WRAP;
         break;
   }

   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_MINFILTER, minFilter);
   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_MAGFILTER, magFilter);
   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_MIPFILTER, mipFilter);
   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_MAXANISOTROPY, anisotropy);
   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_ADDRESSU, address);
   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_ADDRESSV, address);
   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_ADDRESSW, address);
   /* CLAMP_TO_ZERO is a black border with opaque alpha; the alpha variant
    * is black all through, which is what the engine's light projection
    * and falloff images are read with */
   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_BORDERCOLOR,
         im->wrap == VKB_WRAP_CLAMP_TO_ZERO ? 0xff000000u : 0x00000000u);
   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_MIPMAPLODBIAS, 0);
   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_MAXMIPLEVEL, 0);
   IDirect3DDevice9_SetSamplerState(d3d9.device, stage, D3DSAMP_SRGBTEXTURE, FALSE);
}

/*
================
dx9_bind_images

The images a program samples, each on the sampler register the pixel
shader reads its unit through.  Only what changed is set.
================
*/
static void dx9_bind_images(const vkb_draw_t *draw, const dx9_program_source_t *src)
{
   const dx9_shader_source_t *ps = src->ps;
   unsigned stage;

   for (stage = 0; stage < ps->numSamplers && stage < DX9_MAX_STAGES; stage++)
   {
      const unsigned unit = ps->units[stage];
      dx9_stage_t *st = &dx9_draw_state.stages[stage];
      d3d9_image_t *im;
      unsigned image;

      if (unit >= DX9_MAX_IMAGES)
         continue;
      image = draw->image[unit];
      /* The in-place pass's own target, which Vulkan reads as an input
       * attachment: here the copy the target module made, on the unit the
       * plain transform reads the scene from. */
      if (src->inplace && unit == 0)
         image = d3d9_inplace_source();
      im = d3d9_image_get(image);
      if (!im || !im->texture)
         image = 0;

      if (image != st->image)
      {
         IDirect3DDevice9_SetTexture(d3d9.device, stage, image ? im->texture : NULL);
         st->image = image;
      }
      /* How an image is read changes when r_textureFilter or the
       * anisotropy does, so one that stays where it is still picks it up;
       * and images read alike share the stage's states, so the comparison
       * is of how, not of which. */
      if (image)
      {
         const unsigned reading = ((unsigned)im->filter << 24) | ((unsigned)im->wrap << 16)
               | ((unsigned)im->anisotropy << 8) | (im->levels > 1 ? 2u : 1u);

         if (st->reading != reading)
         {
            dx9_stage_sampler(stage, im);
            st->reading = reading;
         }
      }
   }
}

/*
================
d3d9_draw

One draw.  The order: the states, the shaders, their registers, the
textures, the geometry, the draw call.
================
*/
void d3d9_draw(const vkb_draw_t *draw)
{
   const dx9_program_source_t *src;
   const dx9_program_obj_t *program;
   IDirect3DVertexDeclaration9 *decl;
   unsigned blockBytes;
   int viewToo;

   if (!draw || !d3d9.ready || draw->program >= VKB_PROGRAM_COUNT || !draw->block)
      return;

   /* the frontend may have used the device since the last draw */
   if (d3d9_frame_state_lost())
   {
      dx9_bind_reset();
      d3d9_frame_state_bound();
   }

   /* Direct3D 9 has no depth bounds test: the draw is made without the
    * early-out, which changes no pixel, and counted. */
   if (draw->depthMin > 0.0f)
      d3d9.depthBoundsDropped++;
   /* A shadow volume the engine wanted built on the GPU: this backend does
    * not build one, so the draw is made from the indexes it already has. */
   if (draw->shadowVolume)
      d3d9.gpuShadowsDropped++;

   /* a draw that writes depth or stencil cannot have the depth on a stage */
   if (     !(draw->stateBits & 0x00000100u /* GLS_DEPTHMASK */)
         || draw->stencil == VKB_STENCIL_SHADOW_PASS
         || draw->stencil == VKB_STENCIL_SHADOW_FAIL
         || draw->stencil == VKB_STENCIL_MARK)
      d3d9_target_depth_writable();

   if (!d3d9_state_bind(draw))
      return;

   src     = &dx9_program_sources[draw->program];
   program = &dx9_draw_state.programs[draw->program];
   viewToo = dx9_draw_state.boundViewGen != dx9_draw_state.viewGen;
   if (draw->program != dx9_draw_state.boundProgram)
   {
      IDirect3DDevice9_SetVertexShader(d3d9.device, program->vs);
      IDirect3DDevice9_SetPixelShader(d3d9.device, program->ps);
      dx9_draw_state.boundProgram = (unsigned char)draw->program;
      /* another shader's registers are another shader's */
      viewToo = 1;
   }

   blockBytes = draw->blockBytes ? draw->blockBytes : (unsigned)sizeof(vkb_draw_block_t);
   dx9_set_constants(src->vs, 0, (const float *)draw->block, blockBytes, viewToo);
   dx9_set_constants(src->ps, 1, (const float *)draw->block, blockBytes, viewToo);
   dx9_draw_state.boundViewGen = dx9_draw_state.viewGen;

   dx9_bind_images(draw, src);

   if (src->fullscreen)
   {
      IDirect3DVertexBuffer9 *vb = d3d9_fullscreen_buffer();

      if (dx9_draw_state.boundDecl != dx9_draw_state.declCorners)
      {
         IDirect3DDevice9_SetVertexDeclaration(d3d9.device, dx9_draw_state.declCorners);
         dx9_draw_state.boundDecl = dx9_draw_state.declCorners;
      }
      if (dx9_draw_state.boundVertexBuffer != vb || dx9_draw_state.boundStride != 12)
      {
         IDirect3DDevice9_SetStreamSource(d3d9.device, 0, vb, 0, 12);
         dx9_draw_state.boundVertexBuffer = vb;
         dx9_draw_state.boundStride       = 12;
      }
      IDirect3DDevice9_DrawPrimitive(d3d9.device, D3DPT_TRIANGLELIST, 0, 1);
      return;
   }

   {
      const unsigned stride = (draw->layout == VKB_VERTEX_SHADOW) ? 16u : 60u;
      unsigned vbBytes = 0;
      unsigned baseVertex, numVertices;
      IDirect3DVertexBuffer9 *vb;
      IDirect3DIndexBuffer9 *ib;

      if (!draw->indexCount)
         return;
      /* what the engine side added to the frame's ring while it drew */
      d3d9_ring_commit();
      vb = d3d9_vertex_buffer(draw->vertexBuffer, &vbBytes);
      ib = d3d9_index_buffer(draw->indexBuffer, draw->shortIndexes);
      if (!vb || !ib)
         return;

      decl = draw->layout == VKB_VERTEX_SHADOW ? dx9_draw_state.declShadow : dx9_draw_state.declDrawVert;
      if (dx9_draw_state.boundDecl != decl)
      {
         IDirect3DDevice9_SetVertexDeclaration(d3d9.device, decl);
         dx9_draw_state.boundDecl = decl;
      }
      /* The buffer is bound at zero and the draw says which vertex it
       * starts at, so a level's surfaces share one binding; the stride is
       * part of the binding: a shadow volume's vec4s and a surface's
       * idDrawVerts come out of the same static buffer. */
      if (dx9_draw_state.boundVertexBuffer != vb || dx9_draw_state.boundStride != stride)
      {
         IDirect3DDevice9_SetStreamSource(d3d9.device, 0, vb, 0, stride);
         dx9_draw_state.boundVertexBuffer = vb;
         dx9_draw_state.boundStride       = stride;
      }
      if (dx9_draw_state.boundIndexBuffer != ib)
      {
         IDirect3DDevice9_SetIndices(d3d9.device, ib);
         dx9_draw_state.boundIndexBuffer = ib;
      }

      /* Direct3D 9 is told the run of vertexes a draw's indexes can reach.
       * The engine does not carry a surface's vertex count this far, so it
       * is what the indexes can name of what is left of the buffer. */
      baseVertex  = draw->vertexOffset / stride;
      numVertices = (vbBytes - draw->vertexOffset) / stride;
      if (draw->shortIndexes && numVertices > 65536u)
         numVertices = 65536u;
      IDirect3DDevice9_DrawIndexedPrimitive(d3d9.device, D3DPT_TRIANGLELIST, (INT)baseVertex,
            0, numVertices, draw->indexOffset / (draw->shortIndexes ? 2u : 4u),
            draw->indexCount / 3u);
   }
}

/*
================
d3d9_clear

The engine's clears are scissored, as GL's are.  Direct3D 9's clear takes
rectangles, so the scissor is handed to it and nothing is drawn.
================
*/
void d3d9_clear(int color, int depth, int stencil, const float rgba[4], unsigned stencilValue)
{
   D3DRECT rect;
   RECT scissor;
   DWORD flags = 0;
   D3DCOLOR value = 0xff000000u;

   if (!d3d9.ready)
      return;

   if (depth || stencil)
      d3d9_target_depth_writable();

   if (color)
      flags |= D3DCLEAR_TARGET;
   /* a clear that names a depth-stencil the pass does not have fails whole */
   if (d3d9_target_has_depth())
   {
      if (depth)
         flags |= D3DCLEAR_ZBUFFER;
      if (stencil)
         flags |= D3DCLEAR_STENCIL;
   }
   if (!flags)
      return;

   if (rgba)
   {
      unsigned c[4];
      unsigned i;

      for (i = 0; i < 4; i++)
      {
         const float f = rgba[i] < 0.0f ? 0.0f : rgba[i] > 1.0f ? 1.0f : rgba[i];

         c[i] = (unsigned)(f * 255.0f + 0.5f);
      }
      value = D3DCOLOR_ARGB(c[3], c[0], c[1], c[2]);
   }

   d3d9_frame_scissor(&scissor);
   rect.x1 = scissor.left;
   rect.y1 = scissor.top;
   rect.x2 = scissor.right;
   rect.y2 = scissor.bottom;
   IDirect3DDevice9_Clear(d3d9.device, 1, &rect, flags, value, 1.0f, (DWORD)stencilValue);
}

/*
================
d3d9_draw_fullscreen

A post pass's fullscreen triangle: no geometry, the block and the textures.
================
*/
void d3d9_draw_fullscreen(const vkb_draw_t *draw)
{
   if (draw)
      d3d9_draw(draw);
}

/*
================
d3d9_draws_init
================
*/
int d3d9_draws_init(void)
{
   memset(&dx9_draw_state, 0, sizeof(dx9_draw_state));
   dx9_bind_reset();
   dx9_draw_state.viewGen = 1;
   return dx9_programs_make();
}

/*
================
d3d9_draws_shutdown
================
*/
void d3d9_draws_shutdown(void)
{
   unsigned i;

   if (d3d9.device)
   {
      /* nothing of the core's stays set on the device it is leaving */
      IDirect3DDevice9_SetVertexShader(d3d9.device, NULL);
      IDirect3DDevice9_SetPixelShader(d3d9.device, NULL);
      IDirect3DDevice9_SetStreamSource(d3d9.device, 0, NULL, 0, 0);
      IDirect3DDevice9_SetIndices(d3d9.device, NULL);
      IDirect3DDevice9_SetVertexDeclaration(d3d9.device, NULL);
      for (i = 0; i < DX9_MAX_STAGES; i++)
         IDirect3DDevice9_SetTexture(d3d9.device, i, NULL);
   }
   for (i = 0; i < VKB_PROGRAM_COUNT; i++)
   {
      if (dx9_draw_state.programs[i].vs)
         IDirect3DVertexShader9_Release(dx9_draw_state.programs[i].vs);
      if (dx9_draw_state.programs[i].ps)
         IDirect3DPixelShader9_Release(dx9_draw_state.programs[i].ps);
   }
   if (dx9_draw_state.declDrawVert)
      IDirect3DVertexDeclaration9_Release(dx9_draw_state.declDrawVert);
   if (dx9_draw_state.declShadow)
      IDirect3DVertexDeclaration9_Release(dx9_draw_state.declShadow);
   if (dx9_draw_state.declCorners)
      IDirect3DVertexDeclaration9_Release(dx9_draw_state.declCorners);
   memset(&dx9_draw_state, 0, sizeof(dx9_draw_state));
}
