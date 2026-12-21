/*
 * d3d11_draw: the shaders, the input layouts, and recording a draw.
 *
 * Everything a draw binds exists before any draw asks for it.  The shader
 * objects are made from the vendored DXBC when the backend comes up, the
 * two input layouts with them, and the state objects come from
 * d3d11_state.c, which keeps its own warm/miss count.  Nothing here creates
 * a device object once the backend is up.
 *
 * The constant blocks are read straight out of the frame ring rather than
 * copied into constant buffers of their own: ID3D11DeviceContext1 can bind
 * a range of a buffer as a constant buffer, so the block the engine side
 * wrote into the ring is what the shader reads.  The range has to start on
 * a multiple of 16 constants, which is why the blocks are allocated 256
 * byte aligned.
 *
 * The vertex semantics are the cross-compiler's: a Vulkan location N
 * arrives as TEXCOORD{N}, so the layout here mirrors the Vulkan attribute
 * list element for element.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d11_internal.h"
#include "dxbc/dxbc_index.h"

/* the alignment ID3D11DeviceContext1 wants of a constant buffer range:
 * 16 constants of 16 bytes */
#define DX11_CBUFFER_ALIGN 256

typedef struct dx11_program_obj
{
   ID3D11VertexShader *vs;
   ID3D11PixelShader  *ps;
   unsigned char       layout;      /* enum dx11_vertex_layout */
   unsigned char       fullscreen;  /* takes its triangle from the vertex index */
} dx11_program_obj_t;

typedef struct dx11_draw_state
{
   ID3D11DeviceContext1 *context1;      /* for the constant buffer ranges */
   dx11_program_obj_t        programs[DX11_PROGRAM_COUNT];
   ID3D11InputLayout    *layouts[2];

   /* the view block, written once a view and read by every draw in it */
   unsigned              viewBuffer;
   unsigned              viewOffset;

   /* what is currently bound, so a draw binds only what changed */
   unsigned char         boundProgram;
   unsigned char         boundLayout;
   unsigned              boundVertexBuffer;
   unsigned              boundIndexBuffer;
   unsigned char         boundIndexShort;
   unsigned              boundImage[DX11_MAX_IMAGES];
   unsigned              boundSamplerGen[DX11_MAX_IMAGES];
   unsigned char         haveBound;
} dx11_draw_state_t;

static dx11_draw_state_t dx11_draw_state;

/*
================
dx11_bind_reset

Nothing of the core's is bound: after the frontend has used the context, and
at init.  The next draw binds everything again.
================
*/
static void dx11_bind_reset(void)
{
   dx11_draw_state.haveBound          = 0;
   dx11_draw_state.boundProgram       = 0xff;
   dx11_draw_state.boundLayout        = 0xff;
   dx11_draw_state.boundVertexBuffer  = 0;
   dx11_draw_state.boundIndexBuffer   = 0;
   dx11_draw_state.boundIndexShort    = 0xff;
   memset(dx11_draw_state.boundImage, 0, sizeof(dx11_draw_state.boundImage));
   memset(dx11_draw_state.boundSamplerGen, 0, sizeof(dx11_draw_state.boundSamplerGen));
}

#if DX11_DXBC_PRESENT

/*
================
dx11_programs_make

The shader objects, from the bytecode the build carries.  The table is the
Vulkan backend's program list in the same order, because the engine side
names a program by that enumeration whichever backend is up.
================
*/
static int dx11_programs_make(void)
{
   unsigned i;

   for (i = 0; i < DX11_PROGRAM_COUNT; i++)
   {
      const dx11_program_source_t *src = &dx11_program_sources[i];

      if (!src->vs || !src->vsBytes || !src->ps || !src->psBytes)
         return 0;

      if (FAILED(ID3D11Device_CreateVertexShader(d3d11.device, src->vs, src->vsBytes,
            NULL, &dx11_draw_state.programs[i].vs)))
         return 0;
      if (FAILED(ID3D11Device_CreatePixelShader(d3d11.device, src->ps, src->psBytes,
            NULL, &dx11_draw_state.programs[i].ps)))
         return 0;

      dx11_draw_state.programs[i].layout     = src->layout;
      dx11_draw_state.programs[i].fullscreen = src->fullscreen;
   }
   return 1;
}

/*
================
dx11_layouts_make

Two layouts, as the Vulkan backend has two vertex bindings: idDrawVert, and
the shadow volume's vec4.  A layout is validated against one vertex
shader's signature and then used by every program of that layout; a shader
that reads fewer of the elements than the layout declares is fine, which is
why one six-element layout serves all the idDrawVert programs.
================
*/
static int dx11_layouts_make(void)
{
   /* idDrawVert: xyz 0, st 12, normal 20, tangents 32 and 44, color 56 */
   static const D3D11_INPUT_ELEMENT_DESC drawvert[] =
   {
      { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 1, DXGI_FORMAT_R8G8B8A8_UNORM,  0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT,    0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 3, DXGI_FORMAT_R32G32B32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 4, DXGI_FORMAT_R32G32B32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0 },
      { "TEXCOORD", 5, DXGI_FORMAT_R32G32B32_FLOAT, 0, 44, D3D11_INPUT_PER_VERTEX_DATA, 0 }
   };
   static const D3D11_INPUT_ELEMENT_DESC shadow[] =
   {
      { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }
   };

   const dx11_program_source_t *dv = &dx11_program_sources[DX11_PROGRAM_DIFFUSE];
   const dx11_program_source_t *sh = &dx11_program_sources[DX11_PROGRAM_SHADOW];

   if (FAILED(ID3D11Device_CreateInputLayout(d3d11.device, drawvert,
         (UINT)(sizeof(drawvert) / sizeof(drawvert[0])), dv->vs, dv->vsBytes,
         &dx11_draw_state.layouts[DX11_VERTEX_DRAWVERT])))
      return 0;

   if (FAILED(ID3D11Device_CreateInputLayout(d3d11.device, shadow,
         (UINT)(sizeof(shadow) / sizeof(shadow[0])), sh->vs, sh->vsBytes,
         &dx11_draw_state.layouts[DX11_VERTEX_SHADOW])))
      return 0;

   return 1;
}

#endif /* DX11_DXBC_PRESENT */

/*
================
dx11_bind_constants

Binds the view block and a draw's block as constant buffer ranges of the
ring.  b0 is the view block and b1 the draw block, which is where the
cross-compiled HLSL reads them.
================
*/
static int dx11_bind_constants(const void *block, unsigned blockBytes)
{
   ID3D11Buffer *ring = d3d11_ring_buffer();
   unsigned drawBuffer = 0;
   unsigned drawOffset = 0;
   void *dst;
   UINT first[1];
   UINT count[1];

   if (!ring || !dx11_draw_state.context1 || !block || !blockBytes)
      return 0;

   /* The block goes into the frame's ring and is read from there, as it is
    * on the Vulkan path: nothing is copied into a constant buffer of its
    * own.  The range has to start on a multiple of 16 constants. */
   dst = d3d11_ring_alloc_frame(blockBytes, DX11_CBUFFER_ALIGN, &drawBuffer, &drawOffset);
   if (!dst)
      return 0;
   memcpy(dst, block, blockBytes);
   /* a draw may not read a buffer that is currently mapped */
   d3d11_ring_commit();

   first[0] = dx11_draw_state.viewOffset / 16;
   count[0] = (UINT)((sizeof(d3d11_view_block_t) + 255) / 256) * 16;
   ID3D11DeviceContext1_VSSetConstantBuffers1(dx11_draw_state.context1, 0, 1, &ring,
         first, count);
   ID3D11DeviceContext1_PSSetConstantBuffers1(dx11_draw_state.context1, 0, 1, &ring,
         first, count);

   first[0] = drawOffset / 16;
   count[0] = (UINT)((blockBytes + 255) / 256) * 16;
   ID3D11DeviceContext1_VSSetConstantBuffers1(dx11_draw_state.context1, 1, 1, &ring,
         first, count);
   ID3D11DeviceContext1_PSSetConstantBuffers1(dx11_draw_state.context1, 1, 1, &ring,
         first, count);
   return 1;
}

/*
================
d3d11_set_view

The view block, written into the frame's ring once a view.  Every draw in
the view reads it from there.
================
*/
void d3d11_set_view(const d3d11_view_block_t *view)
{
   void *dst;

   if (!view)
      return;
   dst = d3d11_ring_alloc_frame(sizeof(*view), DX11_CBUFFER_ALIGN,
         &dx11_draw_state.viewBuffer, &dx11_draw_state.viewOffset);
   if (!dst)
      return;
   memcpy(dst, view, sizeof(*view));
}

/*
================
dx11_bind_images

The images a program samples, at t2 and up with their samplers at the
matching s registers, which is where the Vulkan bindings land once
cross-compiled.  Only what changed is bound.
================
*/
static void dx11_bind_images(const d3d11_draw_t *draw)
{
   unsigned i;

   for (i = 0; i < DX11_MAX_IMAGES; i++)
   {
      d3d11_image_t *im;

      im = d3d11_image_get(draw->image[i]);

      /* The sampler generation changes when r_textureFilter or the
       * anisotropy does, so an image that stays bound still picks it up. */
      if (     draw->image[i] == dx11_draw_state.boundImage[i]
            && (!im || im->samplerGen == dx11_draw_state.boundSamplerGen[i])
            && dx11_draw_state.haveBound)
         continue;
      dx11_draw_state.boundImage[i]      = draw->image[i];
      dx11_draw_state.boundSamplerGen[i] = im ? im->samplerGen : 0;
      if (im)
      {
         ID3D11DeviceContext_PSSetShaderResources(d3d11.context,
               DX11_IMAGE_REGISTER0 + i, 1, &im->srv);
         ID3D11DeviceContext_PSSetSamplers(d3d11.context,
               DX11_IMAGE_REGISTER0 + i, 1, &im->sampler);
      }
      else
      {
         ID3D11ShaderResourceView *none = NULL;
         ID3D11SamplerState *nosampler  = NULL;
         ID3D11DeviceContext_PSSetShaderResources(d3d11.context,
               DX11_IMAGE_REGISTER0 + i, 1, &none);
         ID3D11DeviceContext_PSSetSamplers(d3d11.context,
               DX11_IMAGE_REGISTER0 + i, 1, &nosampler);
      }
   }
}

/*
================
d3d11_draw

Records one draw.  The order is the order D3D11 wants it: the state
objects, the shaders and layout, the constant ranges, the textures, the
geometry, then the draw call.
================
*/
void d3d11_draw(const d3d11_draw_t *draw)
{
   const dx11_program_obj_t *program;
   unsigned blockBytes;

   if (!draw || !d3d11.ready || draw->program >= DX11_PROGRAM_COUNT)
      return;

   /* the frontend may have used the context since the last draw */
   if (d3d11_frame_state_lost())
   {
      dx11_bind_reset();
      d3d11_frame_state_bound();
   }

   /* The depth bounds test has no D3D11 equivalent outside vendor
    * extensions: the draw is made without the early-out, which changes no
    * pixel, and counted so it is reported rather than hidden. */
   if (draw->depthMin > 0.0f)
      d3d11.depthBoundsDropped++;

   /* A shadow volume the engine wanted built on the GPU: this backend does
    * not build one, so the draw is made from the indexes it already has.
    * Counted rather than silently different. */
   if (draw->shadowVolume)
      d3d11.gpuShadowsDropped++;

   if (!d3d11_state_bind(draw))
      return;

   program = &dx11_draw_state.programs[draw->program];
   if (draw->program != dx11_draw_state.boundProgram || !dx11_draw_state.haveBound)
   {
      ID3D11DeviceContext_VSSetShader(d3d11.context, program->vs, NULL, 0);
      ID3D11DeviceContext_PSSetShader(d3d11.context, program->ps, NULL, 0);
      dx11_draw_state.boundProgram = (unsigned char)draw->program;
   }

   if (draw->layout != dx11_draw_state.boundLayout || !dx11_draw_state.haveBound)
   {
      ID3D11DeviceContext_IASetInputLayout(d3d11.context,
            dx11_draw_state.layouts[draw->layout & 1]);
      dx11_draw_state.boundLayout = draw->layout;
   }

   blockBytes = draw->blockBytes ? draw->blockBytes : (unsigned)sizeof(d3d11_draw_block_t);
   if (!dx11_bind_constants(draw->block, blockBytes))
      return;

   dx11_bind_images(draw);

   ID3D11DeviceContext_IASetPrimitiveTopology(d3d11.context,
         draw->lineMode ? D3D11_PRIMITIVE_TOPOLOGY_LINELIST
                        : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

   dx11_draw_state.haveBound = 1;

   if (program->fullscreen)
   {
      /* the triangle comes from the vertex index; nothing is bound */
      ID3D11Buffer *none = NULL;
      UINT stride = 0, offset = 0;
      ID3D11DeviceContext_IASetVertexBuffers(d3d11.context, 0, 1, &none, &stride, &offset);
      dx11_draw_state.boundVertexBuffer = 0;
      ID3D11DeviceContext_Draw(d3d11.context, 3, 0);
      return;
   }

   {
      ID3D11Buffer *vb = d3d11_static_buffer(draw->vertexBuffer);
      ID3D11Buffer *ib = d3d11_static_buffer(draw->indexBuffer);
      UINT stride = (draw->layout == DX11_VERTEX_SHADOW) ? 16u : 60u;
      UINT offset = 0;
      INT  baseVertex;

      if (!vb || !ib)
         return;

      /* The base vertex comes out of the block's offset, as it does on the
       * Vulkan path: the buffer is bound at zero and the draw says which
       * vertex it starts at, so a level's surfaces share one binding. */
      baseVertex = (INT)(draw->vertexOffset / stride);

      if (draw->vertexBuffer != dx11_draw_state.boundVertexBuffer || !dx11_draw_state.haveBound)
      {
         ID3D11DeviceContext_IASetVertexBuffers(d3d11.context, 0, 1, &vb, &stride, &offset);
         dx11_draw_state.boundVertexBuffer = draw->vertexBuffer;
      }
      /* The width is part of the binding: two draws out of the same buffer
       * with different index widths would otherwise read the second at the
       * first's stride. */
      if (     draw->indexBuffer != dx11_draw_state.boundIndexBuffer
            || draw->shortIndexes != dx11_draw_state.boundIndexShort
            || !dx11_draw_state.haveBound)
      {
         ID3D11DeviceContext_IASetIndexBuffer(d3d11.context, ib,
               draw->shortIndexes ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
         dx11_draw_state.boundIndexBuffer = draw->indexBuffer;
         dx11_draw_state.boundIndexShort  = draw->shortIndexes;
      }

      ID3D11DeviceContext_DrawIndexed(d3d11.context, draw->indexCount,
            draw->indexOffset / (draw->shortIndexes ? 2u : 4u), baseVertex);
   }
}

/*
================
d3d11_draw_fullscreen

A post pass's fullscreen triangle: no geometry, the block and the textures.
================
*/
void d3d11_draw_fullscreen(const d3d11_draw_t *draw)
{
   d3d11_draw_t local;

   if (!draw)
      return;
   local = *draw;
   local.indexCount = 0;
   d3d11_draw(&local);
}

/*
================
d3d11_draws_init
================
*/
int d3d11_draws_init(void)
{
   memset(&dx11_draw_state, 0, sizeof(dx11_draw_state));
   dx11_bind_reset();

#if !DX11_DXBC_PRESENT
   /* tools/d3d_shaders/compile.sh has not been run on a host with fxc */
   return 0;
#else
   /* Binding a range of a buffer as a constant buffer is
    * ID3D11DeviceContext1, which every feature level 11 device that can run
    * this has; without it each block would need a constant buffer of its
    * own, written per draw. */
   if (FAILED(ID3D11DeviceContext_QueryInterface(d3d11.context, &IID_ID3D11DeviceContext1,
         (void **)&dx11_draw_state.context1)) || !dx11_draw_state.context1)
      return 0;

   if (!dx11_programs_make() || !dx11_layouts_make())
      return 0;
   return 1;
#endif
}

/*
================
d3d11_draws_shutdown
================
*/
void d3d11_draws_shutdown(void)
{
   unsigned i;

   for (i = 0; i < DX11_PROGRAM_COUNT; i++)
   {
      if (dx11_draw_state.programs[i].vs)
         ID3D11VertexShader_Release(dx11_draw_state.programs[i].vs);
      if (dx11_draw_state.programs[i].ps)
         ID3D11PixelShader_Release(dx11_draw_state.programs[i].ps);
   }
   for (i = 0; i < 2; i++)
   {
      if (dx11_draw_state.layouts[i])
         ID3D11InputLayout_Release(dx11_draw_state.layouts[i]);
   }
   if (dx11_draw_state.context1)
      ID3D11DeviceContext1_Release(dx11_draw_state.context1);
   memset(&dx11_draw_state, 0, sizeof(dx11_draw_state));
}
