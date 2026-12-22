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
   ID3D11InputLayout  *inputLayout; /* the vertex shader's own; NULL for a fullscreen one */
   unsigned char       layout;      /* enum vkb_vertex_layout */
   unsigned char       fullscreen;  /* takes its triangle from the vertex index */
} dx11_program_obj_t;

typedef struct dx11_draw_state
{
   ID3D11DeviceContext1 *context1;      /* for the constant buffer ranges */
   dx11_program_obj_t        programs[VKB_PROGRAM_COUNT];

   /* the view block, written once a view and read by every draw in it */
   unsigned              viewOffset;
   unsigned              boundViewOffset;   /* what b0 is bound at, in which buffer */
   ID3D11Buffer         *boundViewRing;

   /* what is currently bound, so a draw binds only what changed */
   unsigned char         boundProgram;
   unsigned              boundVertexBuffer;
   unsigned              boundStride;
   unsigned              boundInput;    /* the image at the input attachment's register */
   unsigned              boundIndexBuffer;
   unsigned char         boundIndexShort;
   unsigned              boundImage[DX11_MAX_IMAGES];
   unsigned              boundSamplerGen[DX11_MAX_IMAGES];
   unsigned char         haveBound;
} dx11_draw_state_t;

static dx11_draw_state_t dx11_draw_state;

/* no buffer number: 0 is the frame ring, so "nothing bound" needs its own */
#define DX11_NO_BUFFER 0xffffffffu

/* where the cross-compiled shaders read the input attachment (binding 8) */
#define DX11_INPUT_REGISTER 8


/*
================
d3d11_draw_image_targeted

An image has just been bound as a render target.  Direct3D unbinds it from
any unit it was being sampled on, without a word; the record of what is on
each unit has to forget it too, or the next draw that samples it there is
told it is already bound and reads nothing.
================
*/
void d3d11_draw_image_targeted(unsigned image)
{
   unsigned i;

   if (!image)
      return;
   for (i = 0; i < DX11_MAX_IMAGES; i++)
   {
      if (dx11_draw_state.boundImage[i] == image)
         dx11_draw_state.boundImage[i] = 0xffffffffu;
   }
   if (dx11_draw_state.boundInput == image)
      dx11_draw_state.boundInput = 0xffffffffu;
}

/*
================
dx11_bind_reset

Nothing of the core's is bound: after the frontend has used the context, and
at init.  The next draw binds everything again.
================
*/
static void dx11_bind_reset(void)
{
   d3d11_state_unbound();
   dx11_draw_state.boundViewOffset    = 0xffffffffu;
   dx11_draw_state.haveBound          = 0;
   dx11_draw_state.boundProgram       = 0xff;
   dx11_draw_state.boundVertexBuffer  = DX11_NO_BUFFER;
   dx11_draw_state.boundIndexBuffer   = DX11_NO_BUFFER;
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
   /* the shadow volume's vec4 */
   static const D3D11_INPUT_ELEMENT_DESC shadow[] =
   {
      { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }
   };
   unsigned i, j;

   for (i = 0; i < VKB_PROGRAM_COUNT; i++)
   {
      const dx11_program_source_t *src = &dx11_program_sources[i];
      dx11_program_obj_t *prog = &dx11_draw_state.programs[i];

      if (!src->vs || !src->vsBytes || !src->ps || !src->psBytes)
         return 0;

      prog->layout     = src->layout;
      prog->fullscreen = src->fullscreen;

      /* Several programs share a vertex shader, and a few a pixel shader:
       * one object for each piece of bytecode. */
      for (j = 0; j < i; j++)
      {
         if (dx11_program_sources[j].vs == src->vs)
         {
            prog->vs          = dx11_draw_state.programs[j].vs;
            prog->inputLayout = dx11_draw_state.programs[j].inputLayout;
            ID3D11VertexShader_AddRef(prog->vs);
            if (prog->inputLayout)
               ID3D11InputLayout_AddRef(prog->inputLayout);
            break;
         }
      }
      if (!prog->vs)
      {
         if (FAILED(ID3D11Device_CreateVertexShader(d3d11.device, src->vs, src->vsBytes,
               NULL, &prog->vs)))
            return 0;

         /* An input layout belongs to the input signature it was made
          * against: D3D11 matches the elements to that shader's registers,
          * and the elements it does not read are dropped from the layout.
          * One made for a shader that reads position, colour and texture
          * coordinate hands a shader that also reads the normal and the
          * tangents nothing for them.  So each vertex shader has its own,
          * made here; the fullscreen ones read no vertex at all. */
         if (!src->fullscreen)
         {
            const D3D11_INPUT_ELEMENT_DESC *elements = src->layout == VKB_VERTEX_SHADOW ? shadow : drawvert;
            UINT count = src->layout == VKB_VERTEX_SHADOW
               ? (UINT)(sizeof(shadow) / sizeof(shadow[0]))
               : (UINT)(sizeof(drawvert) / sizeof(drawvert[0]));

            if (FAILED(ID3D11Device_CreateInputLayout(d3d11.device, elements, count,
                  src->vs, src->vsBytes, &prog->inputLayout)))
               return 0;
         }
      }

      for (j = 0; j < i; j++)
      {
         if (dx11_program_sources[j].ps == src->ps)
         {
            prog->ps = dx11_draw_state.programs[j].ps;
            ID3D11PixelShader_AddRef(prog->ps);
            break;
         }
      }
      if (!prog->ps && FAILED(ID3D11Device_CreatePixelShader(d3d11.device, src->ps, src->psBytes,
            NULL, &prog->ps)))
         return 0;
   }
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
   unsigned drawOffset = 0;
   void *dst;
   UINT first[1];
   UINT count[1];

   if (!ring || !dx11_draw_state.context1 || !block || !blockBytes)
      return 0;

   /* The block goes into the frame's ring and is read from there, as it is
    * on the Vulkan path: nothing is copied into a constant buffer of its
    * own.  The range has to start on a multiple of 16 constants. */
   dst = d3d11_block_alloc(blockBytes, DX11_CBUFFER_ALIGN, &drawOffset);
   if (!dst)
      return 0;
   memcpy(dst, block, blockBytes);
   /* a draw may not read a buffer that is currently mapped */
   d3d11_ring_commit();

   /* the view block is every draw's in the view: bound when it moves */
   if (dx11_draw_state.viewOffset != dx11_draw_state.boundViewOffset || ring != dx11_draw_state.boundViewRing)
   {
      first[0] = dx11_draw_state.viewOffset / 16;
      count[0] = (UINT)((sizeof(vkb_view_block_t) + 255) / 256) * 16;
      ID3D11DeviceContext1_VSSetConstantBuffers1(dx11_draw_state.context1, 0, 1, &ring,
            first, count);
      ID3D11DeviceContext1_PSSetConstantBuffers1(dx11_draw_state.context1, 0, 1, &ring,
            first, count);
      dx11_draw_state.boundViewOffset = dx11_draw_state.viewOffset;
      dx11_draw_state.boundViewRing   = ring;
   }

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
void d3d11_set_view(const vkb_view_block_t *view)
{
   void *dst;

   if (!view)
      return;
   dst = d3d11_block_alloc(sizeof(*view), DX11_CBUFFER_ALIGN, &dx11_draw_state.viewOffset);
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
static void dx11_bind_images(const vkb_draw_t *draw)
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
void d3d11_draw(const vkb_draw_t *draw)
{
   const dx11_program_obj_t *program;
   unsigned blockBytes;

   if (!draw || !d3d11.ready || draw->program >= VKB_PROGRAM_COUNT)
      return;

   /* the frontend may have used the context since the last draw */
   if (d3d11_frame_state_lost())
   {
      dx11_bind_reset();
      d3d11_frame_state_bound();
      /* every draw of the core's is triangles: set once, not per draw */
      ID3D11DeviceContext_IASetPrimitiveTopology(d3d11.context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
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
      /* the layout goes with the vertex shader it was made for */
      ID3D11DeviceContext_IASetInputLayout(d3d11.context, program->inputLayout);
      dx11_draw_state.boundProgram = (unsigned char)draw->program;
   }

   blockBytes = draw->blockBytes ? draw->blockBytes : (unsigned)sizeof(vkb_draw_block_t);
   if (!dx11_bind_constants(draw->block, blockBytes))
      return;

   dx11_bind_images(draw);

   /* The in-place pass's own target, which Vulkan reads as an input
    * attachment at binding 8: here the copy the target module made, as a
    * texture the shader loads from at t8. */
   {
      unsigned input = d3d11_inplace_source();

      if (input != dx11_draw_state.boundInput || !dx11_draw_state.haveBound)
      {
         d3d11_image_t *im = d3d11_image_get(input);
         ID3D11ShaderResourceView *srv = im ? im->srv : NULL;

         ID3D11DeviceContext_PSSetShaderResources(d3d11.context, DX11_INPUT_REGISTER, 1, &srv);
         dx11_draw_state.boundInput = input;
      }
   }

   /* the indexes are triangles whatever the fill: a line mode draw is the
    * same triangles through a wireframe rasterizer state */

   if (program->fullscreen)
   {
      /* the triangle comes from the vertex index; nothing is bound, and
       * the next indexed draw binds its buffer whatever its number */
      ID3D11Buffer *none = NULL;
      UINT stride = 0, offset = 0;
      ID3D11DeviceContext_IASetVertexBuffers(d3d11.context, 0, 1, &none, &stride, &offset);
      dx11_draw_state.boundVertexBuffer = DX11_NO_BUFFER;
      dx11_draw_state.haveBound = 1;
      ID3D11DeviceContext_Draw(d3d11.context, 3, 0);
      return;
   }

   {
      ID3D11Buffer *vb = d3d11_static_buffer(draw->vertexBuffer);
      ID3D11Buffer *ib = d3d11_static_buffer(draw->indexBuffer);
      UINT stride = (draw->layout == VKB_VERTEX_SHADOW) ? 16u : 60u;
      UINT offset = 0;
      INT  baseVertex;

      if (!vb || !ib)
      {
         /* nothing was drawn, and nothing below was bound */
         dx11_draw_state.haveBound = 0;
         return;
      }

      /* The base vertex comes out of the block's offset, as it does on the
       * Vulkan path: the buffer is bound at zero and the draw says which
       * vertex it starts at, so a level's surfaces share one binding. */
      baseVertex = (INT)(draw->vertexOffset / stride);

      /* The stride is part of the binding in D3D11, where Vulkan keeps it
       * in the pipeline: a shadow volume's vec4s and a surface's idDrawVerts
       * come out of the same static buffer. */
      if (     draw->vertexBuffer != dx11_draw_state.boundVertexBuffer
            || stride != dx11_draw_state.boundStride
            || !dx11_draw_state.haveBound)
      {
         ID3D11DeviceContext_IASetVertexBuffers(d3d11.context, 0, 1, &vb, &stride, &offset);
         dx11_draw_state.boundVertexBuffer = draw->vertexBuffer;
         dx11_draw_state.boundStride       = stride;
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

      /* Only now: the geometry tests above read haveBound too, and buffer
       * 0 - the frame's ring - is what a cleared binding record holds. */
      dx11_draw_state.haveBound = 1;

      ID3D11DeviceContext_DrawIndexed(d3d11.context, draw->indexCount,
            draw->indexOffset / (draw->shortIndexes ? 2u : 4u), baseVertex);
   }
}

/*
================
d3d11_clear

The engine's clears are scissored, as GL's are and as the Vulkan backend's
vkCmdClearAttachments is: the view's depth and stencil within a subview's
rectangle, the stencil within each light's.  D3D11's own clears take the
whole view, so they serve only when the scissor is the whole target.
Inside a smaller one the colour goes through ClearView, which takes a
rectangle, and the depth and stencil are drawn: one triangle over the
scissor, writing no colour, with the viewport's depth pinned at the far
plane and the stencil replaced by the reference.
================
*/
void d3d11_clear(int color, int depth, int stencil, const float rgba[4], unsigned stencilValue)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
   ID3D11RenderTargetView *rtv = NULL;
   ID3D11DepthStencilView *dsv = NULL;
   D3D11_RECT rect;
   unsigned width = 0;
   int whole;

   if (!d3d11.ready)
      return;

   d3d11_target_open(&rtv, &dsv, &width, depth || stencil);
   whole = d3d11_frame_scissor(&rect, width);

   if (color && rtv)
   {
      if (whole)
         ID3D11DeviceContext_ClearRenderTargetView(d3d11.context, rtv, rgba ? rgba : black);
      else if (dx11_draw_state.context1)
         ID3D11DeviceContext1_ClearView(dx11_draw_state.context1, (ID3D11View *)rtv,
               rgba ? rgba : black, &rect, 1);
   }

   if (!(depth || stencil) || !dsv)
      return;

   if (whole)
   {
      ID3D11DeviceContext_ClearDepthStencilView(d3d11.context, dsv,
            (depth ? D3D11_CLEAR_DEPTH : 0) | (stencil ? D3D11_CLEAR_STENCIL : 0),
            1.0f, (UINT8)stencilValue);
      return;
   }

   {
      const dx11_program_obj_t *program = &dx11_draw_state.programs[VKB_PROGRAM_BLIT];
      ID3D11Buffer *none = NULL;
      UINT stride = 0, offset = 0;

      if (!program->vs || !program->ps)
         return;

      d3d11_clear_state_bind(depth, stencil, stencilValue);
      d3d11_frame_depth_pin(1);
      ID3D11DeviceContext_VSSetShader(d3d11.context, program->vs, NULL, 0);
      ID3D11DeviceContext_PSSetShader(d3d11.context, program->ps, NULL, 0);
      ID3D11DeviceContext_IASetInputLayout(d3d11.context, NULL);
      ID3D11DeviceContext_IASetVertexBuffers(d3d11.context, 0, 1, &none, &stride, &offset);
      ID3D11DeviceContext_IASetPrimitiveTopology(d3d11.context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      ID3D11DeviceContext_Draw(d3d11.context, 3, 0);
      d3d11_frame_depth_pin(0);

      /* the next draw's program and geometry are not what is bound */
      dx11_draw_state.boundProgram      = 0xff;
      dx11_draw_state.boundVertexBuffer = DX11_NO_BUFFER;
   }
}

/*
================
d3d11_draw_fullscreen

A post pass's fullscreen triangle: no geometry, the block and the textures.
================
*/
void d3d11_draw_fullscreen(const vkb_draw_t *draw)
{
   vkb_draw_t local;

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
   if (FAILED(ID3D11DeviceContext_QueryInterface(d3d11.context, &dx11_iid_context1,
         (void **)&dx11_draw_state.context1)) || !dx11_draw_state.context1)
      return 0;

   if (!dx11_programs_make())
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

   for (i = 0; i < VKB_PROGRAM_COUNT; i++)
   {
      if (dx11_draw_state.programs[i].vs)
         ID3D11VertexShader_Release(dx11_draw_state.programs[i].vs);
      if (dx11_draw_state.programs[i].ps)
         ID3D11PixelShader_Release(dx11_draw_state.programs[i].ps);
      if (dx11_draw_state.programs[i].inputLayout)
         ID3D11InputLayout_Release(dx11_draw_state.programs[i].inputLayout);
   }
   if (dx11_draw_state.context1)
      ID3D11DeviceContext1_Release(dx11_draw_state.context1);
   memset(&dx11_draw_state, 0, sizeof(dx11_draw_state));
}
