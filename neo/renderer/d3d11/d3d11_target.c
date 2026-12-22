/*
 * d3d11_target: what the frame draws into, and the passes after it.
 *
 * The frame draws either straight into the image the frontend will read, or
 * into a scene image the display transform reads afterwards - the HDR and
 * supersampled paths.  The post chain then runs on target images, and the
 * composite puts the result into the frame image.
 *
 * Switching targets is what a Vulkan render pass does and what D3D11 does
 * with OMSetRenderTargets; the difference that matters is the in-place pass.
 * Vulkan reads the frame image through an input attachment while writing it,
 * which D3D11 has no equivalent for below feature level 12.0's rasterizer
 * ordered views, so this takes a copy and samples that instead.  The copy is
 * counted, because it is a full-resolution copy a frame that the Vulkan path
 * does not make.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d11_internal.h"

typedef struct dx11_targets
{
   /* the scene image and its reference, when the frame does not draw
    * straight into the frontend's image */
   unsigned      scene;
   unsigned      sceneWidth;
   unsigned      sceneHeight;
   unsigned      inplaceWidth;
   unsigned      inplaceHeight;
   unsigned char inplaceFormat;  /* enum vkb_format */
   unsigned char sceneFormat;
   unsigned char sceneInFrame;   /* the scene was drawn into the frame image */
   unsigned char composited;     /* a pass onto the frame image has been opened this frame */
   unsigned char inplaceOpen;    /* the open pass is the in-place one: it reads inplaceCopy */

   /* the image the in-place pass samples: a copy of the frame image */
   unsigned      inplaceCopy;
   unsigned      inplaceCopies;  /* how many were taken, reported at unload */

   /* the open pass */
   unsigned      openColor;      /* 0: the frame image */
   unsigned      openDepth;
   unsigned      openWidth;
   unsigned      openHeight;
   unsigned char depthReadOnly;  /* the depth is bound read-only and sampled */

   /* what the scene's depth was, while a side target draws */
   unsigned      sceneDepth;
   unsigned      ownDepth;       /* the scene image's own depth, when it is not the frame's size */

   /* the composite the frame ends with */
   unsigned char compositeProgram;
   float         compositeParms[4][4];
   unsigned      compositeLut;

   /* the capture the game asks for, delivered once the frame is off the GPU */
   vkb_capture_sink_t sink;
} dx11_targets_t;

static dx11_targets_t dx11_targets;

/*
================
dx11_bind_target

Binds a colour image and a depth image as the pass's targets, and puts the
viewport and scissor on all of them.  A colour image of 0 is the frame
image, which the frame module owns.
================
*/
/* The views alone: what a pass's switch between writing its depth and
 * sampling it changes.  The viewport and the scissor are the engine's and
 * stay as it set them. */
static void dx11_bind_views(unsigned color, unsigned depth, int depthReadOnly)
{
   ID3D11RenderTargetView *rtv = NULL;
   ID3D11DepthStencilView *dsv = NULL;
   d3d11_image_t *im;

   if (color)
   {
      im = d3d11_image_get(color);
      if (im)
         rtv = im->rtv;
   }
   else
      rtv = d3d11_frame_rtv();

   if (depth)
   {
      im = d3d11_image_get(depth);
      if (im)
         dsv = depthReadOnly && im->dsvRead ? im->dsvRead : im->dsv;
   }

   ID3D11DeviceContext_OMSetRenderTargets(d3d11.context, 1, &rtv, dsv);
   /* Direct3D takes an image off the units it is sampled on when it
    * becomes the render target; a depth bound read-only stays where it is */
   d3d11_draw_image_targeted(color ? color : d3d11_frame_sample_id());
   if (depth && !(depthReadOnly && dsv))
      d3d11_draw_image_targeted(depth);

   dx11_targets.openColor     = color;
   dx11_targets.openDepth     = depth;
   dx11_targets.depthReadOnly = (unsigned char)(depthReadOnly != 0);
}

/* A pass opening on a target: the views, and the whole of it to draw in. */
static void dx11_bind_target(unsigned color, unsigned depth, unsigned width, unsigned height,
      int depthReadOnly)
{
   dx11_bind_views(color, depth, depthReadOnly);
   dx11_targets.openWidth  = width;
   dx11_targets.openHeight = height;

   d3d11_frame_target_extent(width, height);
   d3d11_viewport(0, 0, (int)width, (int)height);
   d3d11_scissor(0, 0, (int)width, (int)height);
}

/*
================
dx11_scene_ensure

The scene image, remade when its size or format changes.  That is an event -
a resolution or an option change - and never something a frame does.
================
*/
static int dx11_scene_ensure(unsigned width, unsigned height, enum vkb_format format)
{
   unsigned fw = 0, fh = 0;

   if (     dx11_targets.scene
         && dx11_targets.sceneWidth  == width
         && dx11_targets.sceneHeight == height
         && dx11_targets.sceneFormat == (unsigned char)format)
      return 1;

   if (dx11_targets.scene)
      d3d11_image_destroy(dx11_targets.scene);

   dx11_targets.scene = d3d11_image_create_target(width, height, format);
   if (!dx11_targets.scene)
      return 0;

   dx11_targets.sceneWidth  = width;
   dx11_targets.sceneHeight = height;
   dx11_targets.sceneFormat = (unsigned char)format;

   /* A scene the size of the frame draws against the frame's depth.  One
    * of another size - the supersampled scene - needs a depth of its own
    * size, made with it. */
   if (dx11_targets.ownDepth)
      d3d11_image_destroy(dx11_targets.ownDepth);
   dx11_targets.ownDepth = 0;
   d3d11_frame_extent(&fw, &fh);
   if (width != fw || height != fh)
   {
      dx11_targets.ownDepth = d3d11_image_create_target(width, height, VKB_FORMAT_DEPTH);
      if (!dx11_targets.ownDepth)
         return 0;
   }
   return 1;
}

/* the depth the frame's scene is drawn against */
static unsigned dx11_scene_depth(void)
{
   if (!dx11_targets.sceneInFrame && dx11_targets.ownDepth)
      return dx11_targets.ownDepth;
   return d3d11_frame_depth_id();
}

/*
================
d3d11_target_begin_frame

Called by the frame module once it has the context and its own image: binds
whichever target the frame draws into.
================
*/
int d3d11_target_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat)
{
   unsigned depth = d3d11_frame_depth_id();

   /* each frame starts with the plain copy as its composite, as the Vulkan
    * backend's does; the display transform replaces it when it runs */
   dx11_targets.composited       = 0;
   dx11_targets.compositeProgram = VKB_PROGRAM_BLIT;
   dx11_targets.compositeLut     = 0;
   memset(dx11_targets.compositeParms, 0, sizeof(dx11_targets.compositeParms));

   if (target == VKB_TARGET_SCENE)
   {
      if (!dx11_scene_ensure(width, height, sceneFormat))
         return 0;
      dx11_targets.sceneInFrame = 0;
      dx11_bind_target(dx11_targets.scene, dx11_scene_depth(), width, height, 0);
      return 1;
   }

   dx11_targets.sceneInFrame = 1;
   dx11_bind_target(0, depth, width, height, 0);
   return 1;
}

/*
================
d3d11_image_scene_ref

The scene as something to sample: the scene image, or the frame image when
the frame drew straight into it - which the bloom's bright pass reads, on a
target of its own, before the display transform runs in place.
================
*/
unsigned d3d11_image_scene_ref(void)
{
   return dx11_targets.sceneInFrame ? d3d11_frame_sample_id() : dx11_targets.scene;
}

int d3d11_scene_in_frame(void)
{
   return dx11_targets.sceneInFrame;
}

void d3d11_target_extent(unsigned *width, unsigned *height)
{
   if (width)
      *width = dx11_targets.openWidth;
   if (height)
      *height = dx11_targets.openHeight;
}

/*
================
d3d11_depth_read_begin

Rebinds the open target with its depth read-only, so a pass may sample the
depth it is testing against - which is what the soft particles do.  D3D11
refuses to have the same resource bound for writing and reading at once, so
this is the switch that makes it legal, and it holds until the pass writes
depth or stencil again.
================
*/
int d3d11_depth_read_begin(void)
{
   d3d11_image_t *depth = d3d11_image_get(dx11_targets.openDepth);

   if (!depth || !depth->dsvRead)
      return 0;
   if (dx11_targets.depthReadOnly)
      return 1;

   dx11_bind_views(dx11_targets.openColor, dx11_targets.openDepth, 1);
   return 1;
}

/*
================
d3d11_target_open

The views of the pass that is open, for the clears, with the depth writable:
a clear writes it, so a pass that had it read-only has it bound for writing
again from here, as the Vulkan backend's vkb_depth_writable does.
================
*/
void d3d11_target_open(ID3D11RenderTargetView **rtv, ID3D11DepthStencilView **dsv,
      unsigned *width, int writeDepth)
{
   d3d11_image_t *depth = d3d11_image_get(dx11_targets.openDepth);
   d3d11_image_t *color = dx11_targets.openColor ? d3d11_image_get(dx11_targets.openColor) : NULL;

   *rtv   = dx11_targets.openColor ? (color ? color->rtv : NULL) : d3d11_frame_rtv();
   *dsv   = depth ? depth->dsv : NULL;
   *width = dx11_targets.openWidth;

   if (writeDepth && dx11_targets.depthReadOnly && *dsv)
   {
      /* the viewport and scissor stay as they are: only the binding changes */
      ID3D11DeviceContext_OMSetRenderTargets(d3d11.context, 1, rtv, *dsv);
      dx11_targets.depthReadOnly = 0;
   }
}

unsigned d3d11_image_target_depth_ref(void)
{
   return dx11_targets.depthReadOnly ? dx11_targets.openDepth : 0;
}

unsigned d3d11_image_scene_depth_ref(void)
{
   return dx11_targets.sceneDepth;
}

/*
================
d3d11_post_begin

A colour-only pass on a target image, drawn with fullscreen triangles.
Beginning a pass ends the one before it, so its image can be sampled - which
on D3D11 means unbinding it as a target, because a resource cannot be a
render target and a shader resource at once.
================
*/
int d3d11_post_begin(unsigned target, unsigned width, unsigned height)
{
   if (target && !d3d11_image_get(target))
      return 0;

   /* nothing samples depth in a post pass */
   dx11_bind_target(target, 0, width, height, 0);
   if (!target)
      dx11_targets.composited = 1;
   return 1;
}

void d3d11_post_end(void)
{
   ID3D11RenderTargetView *none = NULL;

   /* let go of the target so the next pass may sample it */
   ID3D11DeviceContext_OMSetRenderTargets(d3d11.context, 1, &none, NULL);
   dx11_targets.openColor   = 0;
   dx11_targets.inplaceOpen = 0;
}

/*
================
d3d11_post_begin_inplace

The frame image read and written in one pass: the display transform without
a second image.  Vulkan does it through an input attachment, which D3D11 has
no equivalent for below feature level 12.0's rasterizer ordered views, so a
copy of the frame image is made and the pass samples that.

The copy is what the Vulkan path does not do, so it is counted; where the
device has ROVs the pass could read the target itself, and the engine side
is told by what this returns rather than being left to assume.
================
*/
int d3d11_post_begin_inplace(void)
{
   unsigned w = 0, h = 0;

   d3d11_frame_extent(&w, &h);
   if (!w || !h)
      return 0;

   /* the image the pass samples: the frame image as it stands */
   if (     !dx11_targets.inplaceCopy
         || dx11_targets.inplaceWidth != w
         || dx11_targets.inplaceHeight != h
         || dx11_targets.inplaceFormat != (unsigned char)d3d11_frame_engine_format())
   {
      /* its own size, not the scene's: compared against the scene's this
       * was remade every frame the two differed */
      if (dx11_targets.inplaceCopy)
         d3d11_image_destroy(dx11_targets.inplaceCopy);
      /* in the frame image's format: CopyResource copies between like
       * formats and nothing else, and in this mode the frame image is the
       * scene's, not RGBA8 */
      dx11_targets.inplaceCopy = d3d11_image_create_target(w, h, d3d11_frame_engine_format());
      if (!dx11_targets.inplaceCopy)
         return 0;
      dx11_targets.inplaceFormat = (unsigned char)d3d11_frame_engine_format();
      dx11_targets.inplaceWidth  = w;
      dx11_targets.inplaceHeight = h;
   }

   {
      d3d11_image_t *copy = d3d11_image_get(dx11_targets.inplaceCopy);
      ID3D11Resource *frame = d3d11_frame_resource();

      if (!copy || !frame)
         return 0;
      ID3D11DeviceContext_CopyResource(d3d11.context, copy->resource, frame);
      dx11_targets.inplaceCopies++;
   }

   dx11_bind_target(0, 0, w, h, 0);
   dx11_targets.composited  = 1;
   dx11_targets.inplaceOpen = 1;
   return 1;
}

/*
================
d3d11_inplace_source

The image an in-place pass reads where the Vulkan one reads its input
attachment: the copy of the frame image, while such a pass is open.
================
*/
unsigned d3d11_inplace_source(void)
{
   return dx11_targets.inplaceOpen ? dx11_targets.inplaceCopy : 0;
}

/*
================
d3d11_target_end_frame

A frame drawn into the scene image that nothing has put onto the frame
image yet - no display transform ran - gets there here, through the
composite program the engine set or the plain copy: what the Vulkan
backend's vkb_composite does at the same point.
================
*/
void d3d11_target_end_frame(void)
{
   vkb_draw_block_t block;
   vkb_draw_t d;
   unsigned fw = 0, fh = 0;

   if (dx11_targets.sceneInFrame || dx11_targets.composited || !dx11_targets.scene)
      return;

   d3d11_frame_extent(&fw, &fh);
   if (!fw || !fh || !dx11_targets.sceneWidth || !dx11_targets.sceneHeight)
      return;

   dx11_bind_target(0, 0, fw, fh, 0);
   dx11_targets.composited = 1;

   memset(&block, 0, sizeof(block));
   memcpy(block.vertexParms, dx11_targets.compositeParms, sizeof(block.vertexParms));
   block.screenParms[0] = 1.0f / (float)dx11_targets.sceneWidth;
   block.screenParms[1] = 1.0f / (float)dx11_targets.sceneHeight;
   block.screenParms[2] = (float)dx11_targets.sceneWidth / (float)fw;
   block.screenParms[3] = (float)dx11_targets.sceneHeight / (float)fh;
   block.glColor[0] = block.glColor[1] = block.glColor[2] = block.glColor[3] = 1.0f;

   memset(&d, 0, sizeof(d));
   d.block     = &block;
   d.image[0]  = dx11_targets.scene;
   d.image[1]  = dx11_targets.compositeLut;
   d.program   = dx11_targets.compositeProgram;
   d.layout    = VKB_VERTEX_DRAWVERT;
   d.cull      = VKB_CULL_NONE;
   d.stateBits = 0x00010000u /* GLS_DEPTHFUNC_ALWAYS */ | 0x00000100u /* GLS_DEPTHMASK */;
   d3d11_draw_fullscreen(&d);
}

unsigned d3d11_inplace_copies(void)
{
   return dx11_targets.inplaceCopies;
}

/*
================
d3d11_side_begin

A side target: a colour image and a depth image of one size, drawn with the
scene's state.  The scene's depth becomes something to sample while this
runs, which is what d3d11_image_scene_depth_ref answers.
================
*/
int d3d11_side_begin(unsigned color, unsigned depth)
{
   d3d11_image_t *im = d3d11_image_get(color);

   if (!im || !d3d11_image_get(depth))
      return 0;

   dx11_targets.sceneDepth = dx11_scene_depth();
   dx11_bind_target(color, depth, im->width, im->height, 0);
   return 1;
}

void d3d11_side_end(void)
{
   unsigned w = 0, h = 0;

   dx11_targets.sceneDepth = 0;
   d3d11_frame_extent(&w, &h);
   if (!dx11_targets.sceneInFrame)
   {
      w = dx11_targets.sceneWidth;
      h = dx11_targets.sceneHeight;
   }

   /* back to whatever the frame was drawing into, depth writable again */
   dx11_bind_target(dx11_targets.sceneInFrame ? 0 : dx11_targets.scene,
         dx11_scene_depth(), w, h, 0);
}

/*
================
d3d11_copy_color
d3d11_copy_depth
d3d11_copy_color_part

The frame's scene copies, for the stages that read them: _currentRender and
_currentDepth.  The engine's rectangle is measured from the bottom, as GL
has it, so it is flipped here.
================
*/
static void dx11_copy_region(unsigned image, ID3D11Resource *src, int x, int y, int w, int h,
      int dstX, int dstY)
{
   d3d11_image_t *im = d3d11_image_get(image);
   D3D11_BOX box;
   unsigned th = 0, tw = 0;

   if (!im || !src || w <= 0 || h <= 0)
      return;
   d3d11_target_extent(&tw, &th);
   if (!th)
      return;

   memset(&box, 0, sizeof(box));
   box.left   = (UINT)x;
   box.right  = (UINT)(x + w);
   box.top    = (UINT)((int)th - (y + h));
   box.bottom = (UINT)((int)th - y);
   box.front  = 0;
   box.back   = 1;

   /* dstY is from the image's bottom, as y is from the target's: the
    * rectangle's rows end at the image's last row less that, which is where
    * the stages that read the copy look for them */
   if ((int)im->height < dstY + h)
      return;
   ID3D11DeviceContext_CopySubresourceRegion(d3d11.context, im->resource, 0,
         (UINT)dstX, (UINT)((int)im->height - (dstY + h)), 0, src, 0, &box);
}

void d3d11_copy_color(unsigned image, int x, int y, int w, int h)
{
   ID3D11Resource *src = dx11_targets.openColor
         ? d3d11_image_resource(dx11_targets.openColor) : d3d11_frame_resource();

   dx11_copy_region(image, src, x, y, w, h, 0, 0);
}

void d3d11_copy_color_part(unsigned image, int x, int y, int w, int h,
      int px, int py, int pw, int ph)
{
   ID3D11Resource *src = dx11_targets.openColor
         ? d3d11_image_resource(dx11_targets.openColor) : d3d11_frame_resource();

   /* the part px, py, pw, ph of that rectangle, from its corner */
   dx11_copy_region(image, src, x + px, y + py, pw, ph, (unsigned)px, (unsigned)py);
}

void d3d11_copy_depth(unsigned image, int x, int y, int w, int h)
{
   dx11_copy_region(image, d3d11_image_resource(dx11_targets.openDepth), x, y, w, h, 0, 0);
}

/*
================
d3d11_set_composite

The composite the frame ends with: the scene image into the frame image with
the given program, its parameters, and a lookup image where the program
takes one.  The frame module runs it at end_frame.
================
*/
void d3d11_set_composite(enum vkb_program program, const float parms[4][4], unsigned lut)
{
   dx11_targets.compositeProgram = (unsigned char)program;
   if (parms)
      memcpy(dx11_targets.compositeParms, parms, sizeof(dx11_targets.compositeParms));
   else
      memset(dx11_targets.compositeParms, 0, sizeof(dx11_targets.compositeParms));
   dx11_targets.compositeLut = lut;
}

void d3d11_composite_get(unsigned char *program, float parms[4][4], unsigned *lut)
{
   if (program)
      *program = dx11_targets.compositeProgram;
   if (parms)
      memcpy(parms, dx11_targets.compositeParms, sizeof(dx11_targets.compositeParms));
   if (lut)
      *lut = dx11_targets.compositeLut;
}

/*
================
d3d11_flush

Submits what the frame has recorded so far and records on.  D3D11's
immediate context has nothing to submit - the driver is already taking the
commands - so this is where the Vulkan backend's mid-frame submit happens
and here it is nothing.  It stays in the ABI because the engine side calls
it and a backend that needs it has it.
================
*/
void d3d11_flush(void)
{
}

/*
================
d3d11_presented

After the frontend was given the frame.  The textures are per sync index and
the frontend says when it is done with one, so there is nothing to release
here either.
================
*/
void d3d11_presented(void)
{
}

/*
================
d3d11_set_capture_sink
d3d11_capture
d3d11_captures_deliver

The screenshots the game asks for in play: a save's preview, an objective.
A read back is the one thing AGENTS.md allows to leave the GPU, and never
with a wait.  The rectangle is copied into a staging texture, which the GPU
fills when it gets there; at each handoff after that the texture is asked
for without waiting, and the frame it comes back in - one or a few later -
its rows go to the sink, on the main thread.

A staging texture is made at a capture and kept for the next one of its
size and format: a capture is a save or an objective, not a frame.
================
*/
#define DX11_MAX_CAPTURES 4

typedef struct dx11_capture
{
   ID3D11Texture2D *staging;
   unsigned         width;
   unsigned         height;
   DXGI_FORMAT      stored;
   unsigned char    format;      /* enum vkb_format, what the sink is told */
   unsigned char    pending;     /* copied into, not yet delivered */
   char             name[256];
} dx11_capture_t;

static dx11_capture_t dx11_captures[DX11_MAX_CAPTURES];

static unsigned dx11_capture_texel_bytes(enum vkb_format format)
{
   switch (format)
   {
      case VKB_FORMAT_RGBA16F:
      case VKB_FORMAT_RGBA16:  return 8;
      case VKB_FORMAT_RGBA32F: return 16;
      default:                 return 4;
   }
}

void d3d11_set_capture_sink(vkb_capture_sink_t sink)
{
   dx11_targets.sink = sink;
}

int d3d11_capture(int x, int y, int w, int h, const char *name)
{
   d3d11_image_t *color = dx11_targets.openColor ? d3d11_image_get(dx11_targets.openColor) : NULL;
   ID3D11Resource *src = color ? color->resource : d3d11_frame_resource();
   D3D11_TEXTURE2D_DESC desc;
   dx11_capture_t *c = NULL;
   D3D11_BOX box;
   unsigned i;
   const int tw = (int)dx11_targets.openWidth;
   const int th = (int)dx11_targets.openHeight;

   if (!src || !name || w <= 0 || h <= 0 || (dx11_targets.openColor && !color))
      return 0;
   if (x < 0 || y < 0 || x + w > tw || y + h > th)
      return 0;
   for (i = 0; i < DX11_MAX_CAPTURES; i++)
   {
      if (!dx11_captures[i].pending)
      {
         c = &dx11_captures[i];
         break;
      }
   }
   if (!c)
      return 0;

   ID3D11Texture2D_GetDesc((ID3D11Texture2D *)src, &desc);
   if (!c->staging || c->width != (unsigned)w || c->height != (unsigned)h || c->stored != desc.Format)
   {
      D3D11_TEXTURE2D_DESC sd;

      if (c->staging)
         ID3D11Texture2D_Release(c->staging);
      c->staging = NULL;
      memset(&sd, 0, sizeof(sd));
      sd.Width            = (UINT)w;
      sd.Height           = (UINT)h;
      sd.MipLevels        = 1;
      sd.ArraySize        = 1;
      sd.Format           = desc.Format;
      sd.SampleDesc.Count = 1;
      sd.Usage            = D3D11_USAGE_STAGING;
      /* written too: the rows are closed up where they lie before the sink
       * is handed them */
      sd.CPUAccessFlags   = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
      if (FAILED(ID3D11Device_CreateTexture2D(d3d11.device, &sd, NULL, &c->staging)) || !c->staging)
         return 0;
      c->width  = (unsigned)w;
      c->height = (unsigned)h;
      c->stored = desc.Format;
   }

   /* the engine's rectangle is from the bottom; the image's rows from the top */
   memset(&box, 0, sizeof(box));
   box.left   = (UINT)x;
   box.right  = (UINT)(x + w);
   box.top    = (UINT)(th - (y + h));
   box.bottom = (UINT)(th - y);
   box.back   = 1;
   ID3D11DeviceContext_CopySubresourceRegion(d3d11.context, (ID3D11Resource *)c->staging, 0,
         0, 0, 0, src, 0, &box);

   c->format = color ? color->format : (unsigned char)d3d11_frame_engine_format();
   strncpy(c->name, name, sizeof(c->name) - 1);
   c->name[sizeof(c->name) - 1] = 0;
   c->pending = 1;
   return 1;
}

/* At the handoff, on the main thread with the render thread idle.  A
 * texture the GPU has not filled yet says so and is asked for again at the
 * next one. */
void d3d11_captures_deliver(void)
{
   unsigned i, y;
   int entered = 0;

   for (i = 0; i < DX11_MAX_CAPTURES; i++)
   {
      dx11_capture_t *c = &dx11_captures[i];
      D3D11_MAPPED_SUBRESOURCE map;
      unsigned rowBytes;

      if (!c->pending || !c->staging)
         continue;
      if (!entered)
      {
         d3d11_context_enter();
         entered = 1;
      }
      if (FAILED(ID3D11DeviceContext_Map(d3d11.context, (ID3D11Resource *)c->staging, 0,
            D3D11_MAP_READ_WRITE, D3D11_MAP_FLAG_DO_NOT_WAIT, &map)))
         continue;

      /* the sink takes the rows one after another */
      rowBytes = c->width * dx11_capture_texel_bytes((enum vkb_format)c->format);
      if (map.RowPitch != rowBytes)
      {
         for (y = 1; y < c->height; y++)
            memmove((unsigned char *)map.pData + (size_t)y * rowBytes,
                  (unsigned char *)map.pData + (size_t)y * map.RowPitch, rowBytes);
      }
      if (dx11_targets.sink)
         dx11_targets.sink((const unsigned char *)map.pData, c->width, c->height,
               (enum vkb_format)c->format, c->name);
      ID3D11DeviceContext_Unmap(d3d11.context, (ID3D11Resource *)c->staging, 0);
      c->pending = 0;
   }
   if (entered)
      d3d11_context_leave();
}

static void dx11_captures_release(void)
{
   unsigned i;

   for (i = 0; i < DX11_MAX_CAPTURES; i++)
   {
      if (dx11_captures[i].staging)
         ID3D11Texture2D_Release(dx11_captures[i].staging);
   }
   memset(dx11_captures, 0, sizeof(dx11_captures));
}

/*
================
d3d11_shadow_queue
d3d11_shadow_find

Shadow volumes built on the GPU.  This backend does not build them, which
d3d11_shadows_available() says, so the engine builds them on the CPU and
never gets here; these answer 0 so that a caller which did get here draws
the triangles it already has rather than nothing.
================
*/
unsigned d3d11_shadow_queue(const void *key, const vkb_shadow_volume_t *volume)
{
   (void)key;
   (void)volume;
   return 0;
}

unsigned d3d11_shadow_find(const void *key)
{
   (void)key;
   return 0;
}

/*
================
d3d11_targets_init
================
*/
int d3d11_targets_init(void)
{
   memset(&dx11_targets, 0, sizeof(dx11_targets));
   memset(dx11_captures, 0, sizeof(dx11_captures));
   return 1;
}

/*
================
d3d11_targets_shutdown
================
*/
void d3d11_targets_shutdown(void)
{
   if (dx11_targets.scene)
      d3d11_image_destroy(dx11_targets.scene);
   if (dx11_targets.inplaceCopy)
      d3d11_image_destroy(dx11_targets.inplaceCopy);
   dx11_captures_release();
   memset(&dx11_targets, 0, sizeof(dx11_targets));
}
