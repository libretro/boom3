/*
 * d3d9_target: what the frame draws into, and the passes after it.
 *
 * The frame draws either straight into the image the frontend will read, or
 * into a scene image the display transform reads afterwards - the HDR and
 * supersampled paths.  The post chain then runs on target images, and the
 * composite puts the result into the frame image.
 *
 * Switching targets is what a Vulkan render pass does and what Direct3D 9
 * does with SetRenderTarget and SetDepthStencilSurface.  Three things are
 * Direct3D 9's own:
 *
 *   - There is always a render target: one cannot be taken away, only
 *     replaced.  So a pass that ends leaves its target where it is, and
 *     the image comes off the stages it is sampled on when it is bound to
 *     draw into, not when it stops being drawn into.
 *   - The in-place pass.  Vulkan reads the frame image through an input
 *     attachment while writing it; here a copy is taken and sampled, as on
 *     D3D11, and counted.
 *   - Depth.  The depth a pass tests against is sampled where it lies when
 *     it is a depth texture and the pass does not write it.  It cannot be
 *     copied: a stage that wanted a copy of the scene's depth is counted
 *     and reads what its image held.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <string.h>

#include "d3d9_internal.h"

typedef struct dx9_targets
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
} dx9_targets_t;

static dx9_targets_t dx9_targets;

/*
================
dx9_bind_views
dx9_bind_target

Binds a colour image and a depth image as the pass's targets.  A colour
image of 0 is the frame image, which the frame module owns.  Direct3D 9
puts the viewport on the whole of a target when it is bound, so the
engine's is issued again by whoever binds one.
================
*/
static void dx9_bind_views(unsigned color, unsigned depth)
{
   const unsigned colorId = color ? color : d3d9_frame_image_id();
   d3d9_image_t *cim = d3d9_image_get(colorId);
   d3d9_image_t *dim = d3d9_image_get(depth);

   /* an image being drawn into is on no stage */
   d3d9_draw_image_targeted(colorId);
   if (depth)
      d3d9_draw_image_targeted(depth);

   if (cim && cim->surface)
      IDirect3DDevice9_SetRenderTarget(d3d9.device, 0, cim->surface);
   IDirect3DDevice9_SetDepthStencilSurface(d3d9.device, dim ? dim->surface : NULL);

   dx9_targets.openColor     = color;
   dx9_targets.openDepth     = depth;
   dx9_targets.depthReadOnly = 0;
}

/* A pass opening on a target: the views, and the whole of it to draw in. */
static void dx9_bind_target(unsigned color, unsigned depth, unsigned width, unsigned height)
{
   dx9_bind_views(color, depth);
   dx9_targets.openWidth  = width;
   dx9_targets.openHeight = height;
   d3d9_frame_target_extent(width, height);
   d3d9_viewport(0, 0, (int)width, (int)height);
   d3d9_scissor(0, 0, (int)width, (int)height);
}

/*
================
dx9_scene_ensure

The scene image, remade when its size or format changes.  That is an event -
a resolution or an option change - and never something a frame does.
================
*/
static int dx9_scene_ensure(unsigned width, unsigned height, enum vkb_format format)
{
   unsigned fw = 0, fh = 0;

   if (     dx9_targets.scene
         && dx9_targets.sceneWidth  == width
         && dx9_targets.sceneHeight == height
         && dx9_targets.sceneFormat == (unsigned char)format)
      return 1;

   if (dx9_targets.scene)
      d3d9_image_destroy(dx9_targets.scene);

   dx9_targets.scene = d3d9_image_create_target(width, height, format);
   if (!dx9_targets.scene)
      return 0;

   dx9_targets.sceneWidth  = width;
   dx9_targets.sceneHeight = height;
   dx9_targets.sceneFormat = (unsigned char)format;

   /* A scene the size of the frame draws against the frame's depth.  One
    * of another size - the supersampled scene - needs a depth of its own
    * size, made with it. */
   if (dx9_targets.ownDepth)
      d3d9_image_destroy(dx9_targets.ownDepth);
   dx9_targets.ownDepth = 0;
   d3d9_frame_extent(&fw, &fh);
   if (width != fw || height != fh)
   {
      dx9_targets.ownDepth = d3d9_image_create_target(width, height, VKB_FORMAT_DEPTH);
      if (!dx9_targets.ownDepth)
         return 0;
   }
   return 1;
}

/* the depth the frame's scene is drawn against */
static unsigned dx9_scene_depth(void)
{
   if (!dx9_targets.sceneInFrame && dx9_targets.ownDepth)
      return dx9_targets.ownDepth;
   return d3d9_frame_depth_id();
}

/*
================
d3d9_target_begin_frame

Called by the frame module once it has the context and its own image: binds
whichever target the frame draws into.
================
*/
int d3d9_target_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat)
{
   unsigned depth = d3d9_frame_depth_id();

   /* each frame starts with the plain copy as its composite, as the Vulkan
    * backend's does; the display transform replaces it when it runs */
   dx9_targets.composited       = 0;
   dx9_targets.compositeProgram = VKB_PROGRAM_BLIT;
   dx9_targets.compositeLut     = 0;
   memset(dx9_targets.compositeParms, 0, sizeof(dx9_targets.compositeParms));

   if (target == VKB_TARGET_SCENE)
   {
      if (!dx9_scene_ensure(width, height, sceneFormat))
         return 0;
      dx9_targets.sceneInFrame = 0;
      dx9_bind_target(dx9_targets.scene, dx9_scene_depth(), width, height);
      return 1;
   }

   dx9_targets.sceneInFrame = 1;
   dx9_bind_target(0, depth, width, height);
   return 1;
}

/*
================
d3d9_image_scene_ref

The scene as something to sample: the scene image, or the frame image when
the frame drew straight into it - which the bloom's bright pass reads, on a
target of its own, before the display transform runs in place.
================
*/
unsigned d3d9_image_scene_ref(void)
{
   return dx9_targets.sceneInFrame ? d3d9_frame_image_id() : dx9_targets.scene;
}

int d3d9_scene_in_frame(void)
{
   return dx9_targets.sceneInFrame;
}

void d3d9_target_extent(unsigned *width, unsigned *height)
{
   if (width)
      *width = dx9_targets.openWidth;
   if (height)
      *height = dx9_targets.openHeight;
}

/*
================
d3d9_depth_read_begin
d3d9_target_depth_writable
d3d9_target_has_depth

A pass may sample the depth it is testing against while it does not write
it, which is what the soft particles do.  Nothing is rebound for it: the
depth texture is put on a stage like any other image.  What has to happen
is the other half - before a draw writes depth or stencil again, or a
clear does, the texture comes off the stages, which is what
d3d9_target_depth_writable does.
================
*/
int d3d9_depth_read_begin(void)
{
   d3d9_image_t *depth = d3d9_image_get(dx9_targets.openDepth);

   if (!depth || !depth->texture)
      return 0;
   dx9_targets.depthReadOnly = 1;
   return 1;
}

void d3d9_target_depth_writable(void)
{
   if (!dx9_targets.depthReadOnly)
      return;
   d3d9_draw_image_targeted(dx9_targets.openDepth);
   dx9_targets.depthReadOnly = 0;
}

int d3d9_target_has_depth(void)
{
   d3d9_image_t *depth = d3d9_image_get(dx9_targets.openDepth);

   return depth && depth->surface;
}

unsigned d3d9_image_target_depth_ref(void)
{
   return dx9_targets.depthReadOnly ? dx9_targets.openDepth : 0;
}

unsigned d3d9_image_scene_depth_ref(void)
{
   return dx9_targets.sceneDepth;
}

/*
================
d3d9_post_begin
d3d9_post_end

A colour-only pass on a target image, drawn with fullscreen triangles.
Beginning a pass ends the one before it, and binding the new target is what
lets the old one be sampled.
================
*/
int d3d9_post_begin(unsigned target, unsigned width, unsigned height)
{
   if (target && !d3d9_image_get(target))
      return 0;

   /* nothing samples depth in a post pass */
   dx9_bind_target(target, 0, width, height);
   if (!target)
      dx9_targets.composited = 1;
   return 1;
}

void d3d9_post_end(void)
{
   /* the target stays bound: Direct3D 9 has no way to have none.  The pass
    * that follows binds its own before it samples this one. */
   dx9_targets.inplaceOpen = 0;
}

/*
================
d3d9_post_begin_inplace

The frame image read and written in one pass: the display transform without
a scene image.  Vulkan does it through an input attachment, which
Direct3D 9 has nothing like, so a copy of the frame image is made and the
pass samples that.  The copy is what the Vulkan path does not do, so it is
counted.
================
*/
int d3d9_post_begin_inplace(void)
{
   d3d9_image_t *copy, *frame;
   unsigned w = 0, h = 0;

   d3d9_frame_extent(&w, &h);
   if (!w || !h)
      return 0;

   if (     !dx9_targets.inplaceCopy
         || dx9_targets.inplaceWidth != w
         || dx9_targets.inplaceHeight != h
         || dx9_targets.inplaceFormat != (unsigned char)d3d9_frame_engine_format())
   {
      if (dx9_targets.inplaceCopy)
         d3d9_image_destroy(dx9_targets.inplaceCopy);
      /* in the frame image's format: a copy is between like formats */
      dx9_targets.inplaceCopy = d3d9_image_create_target(w, h, d3d9_frame_engine_format());
      if (!dx9_targets.inplaceCopy)
         return 0;
      dx9_targets.inplaceFormat = (unsigned char)d3d9_frame_engine_format();
      dx9_targets.inplaceWidth  = w;
      dx9_targets.inplaceHeight = h;
   }

   copy  = d3d9_image_get(dx9_targets.inplaceCopy);
   frame = d3d9_image_get(d3d9_frame_image_id());
   if (!copy || !frame)
      return 0;
   d3d9_draw_image_targeted(dx9_targets.inplaceCopy);
   if (FAILED(IDirect3DDevice9_StretchRect(d3d9.device, frame->surface, NULL, copy->surface,
         NULL, D3DTEXF_NONE)))
      return 0;
   dx9_targets.inplaceCopies++;

   dx9_bind_target(0, 0, w, h);
   dx9_targets.composited  = 1;
   dx9_targets.inplaceOpen = 1;
   return 1;
}

/*
================
d3d9_inplace_source

The image an in-place pass reads where the Vulkan one reads its input
attachment: the copy of the frame image, while such a pass is open.
================
*/
unsigned d3d9_inplace_source(void)
{
   return dx9_targets.inplaceOpen ? dx9_targets.inplaceCopy : 0;
}

/*
================
d3d9_target_end_frame

A frame drawn into the scene image that nothing has put onto the frame
image yet - no display transform ran - gets there here, through the
composite program the engine set or the plain copy: what the Vulkan
backend's vkb_composite does at the same point.
================
*/
void d3d9_target_end_frame(void)
{
   vkb_draw_block_t block;
   vkb_draw_t d;
   unsigned fw = 0, fh = 0;

   if (dx9_targets.sceneInFrame || dx9_targets.composited || !dx9_targets.scene)
      return;

   d3d9_frame_extent(&fw, &fh);
   if (!fw || !fh || !dx9_targets.sceneWidth || !dx9_targets.sceneHeight)
      return;

   dx9_bind_target(0, 0, fw, fh);
   dx9_targets.composited = 1;

   memset(&block, 0, sizeof(block));
   memcpy(block.vertexParms, dx9_targets.compositeParms, sizeof(block.vertexParms));
   block.screenParms[0] = 1.0f / (float)dx9_targets.sceneWidth;
   block.screenParms[1] = 1.0f / (float)dx9_targets.sceneHeight;
   block.screenParms[2] = (float)dx9_targets.sceneWidth / (float)fw;
   block.screenParms[3] = (float)dx9_targets.sceneHeight / (float)fh;
   block.glColor[0] = block.glColor[1] = block.glColor[2] = block.glColor[3] = 1.0f;

   memset(&d, 0, sizeof(d));
   d.block     = &block;
   d.image[0]  = dx9_targets.scene;
   d.image[1]  = dx9_targets.compositeLut;
   d.program   = dx9_targets.compositeProgram;
   d.layout    = VKB_VERTEX_DRAWVERT;
   d.cull      = VKB_CULL_NONE;
   d.stateBits = 0x00010000u /* GLS_DEPTHFUNC_ALWAYS */ | 0x00000100u /* GLS_DEPTHMASK */;
   d3d9_draw_fullscreen(&d);
}

unsigned d3d9_inplace_copies(void)
{
   return dx9_targets.inplaceCopies;
}

/*
================
d3d9_side_begin

A side target: a colour image and a depth image of one size, drawn with the
scene's state.  The scene's depth becomes something to sample while this
runs, which is what d3d9_image_scene_depth_ref answers.
================
*/
int d3d9_side_begin(unsigned color, unsigned depth)
{
   d3d9_image_t *im = d3d9_image_get(color);

   if (!im || !d3d9_image_get(depth))
      return 0;

   dx9_targets.sceneDepth = dx9_scene_depth();
   dx9_bind_target(color, depth, im->width, im->height);
   return 1;
}

void d3d9_side_end(void)
{
   unsigned w = 0, h = 0;

   dx9_targets.sceneDepth = 0;
   d3d9_frame_extent(&w, &h);
   if (!dx9_targets.sceneInFrame)
   {
      w = dx9_targets.sceneWidth;
      h = dx9_targets.sceneHeight;
   }

   /* back to whatever the frame was drawing into, depth writable again */
   dx9_bind_target(dx9_targets.sceneInFrame ? 0 : dx9_targets.scene,
         dx9_scene_depth(), w, h);
}

/*
================
d3d9_copy_color
d3d9_copy_color_part
d3d9_copy_depth

The frame's scene copies, for the stages that read them: _currentRender,
and the part of it a stage will read.  The engine's rectangle is measured
from the bottom, as GL has it, so it is flipped here.

_currentDepth is not copied: Direct3D 9 copies no depth-stencil a scene is
drawn into.  The soft particles read the depth in place and never ask; a
stage that does ask is counted.
================
*/
static void dx9_copy_region(unsigned image, int x, int y, int w, int h, int dstX, int dstY)
{
   d3d9_image_t *im  = d3d9_image_get(image);
   d3d9_image_t *src = d3d9_image_get(dx9_targets.openColor ? dx9_targets.openColor : d3d9_frame_image_id());
   const int th = (int)dx9_targets.openHeight;
   RECT from, to;

   if (!im || !im->surface || !src || !src->surface || w <= 0 || h <= 0 || !th)
      return;

   from.left   = x;
   from.right  = x + w;
   from.top    = th - (y + h);
   from.bottom = th - y;
   /* dstY is from the image's bottom, as y is from the target's: the
    * rectangle's rows end at the image's last row less that, which is where
    * the stages that read the copy look for them */
   to.left     = dstX;
   to.right    = dstX + w;
   to.top      = (int)im->height - (dstY + h);
   to.bottom   = (int)im->height - dstY;
   if (     from.left < 0 || from.top < 0 || from.right > (int)src->width || from.bottom > (int)src->height
         || to.left < 0 || to.top < 0 || to.right > (int)im->width)
      return;

   /* it is about to be sampled, and may be on a stage from the last view */
   d3d9_draw_image_targeted(image);
   IDirect3DDevice9_StretchRect(d3d9.device, src->surface, &from, im->surface, &to, D3DTEXF_NONE);
}

void d3d9_copy_color(unsigned image, int x, int y, int w, int h)
{
   dx9_copy_region(image, x, y, w, h, 0, 0);
}

void d3d9_copy_color_part(unsigned image, int x, int y, int w, int h,
      int px, int py, int pw, int ph)
{
   (void)w;
   (void)h;
   /* the part px, py, pw, ph of that rectangle, from its corner */
   dx9_copy_region(image, x + px, y + py, pw, ph, px, py);
}

void d3d9_copy_depth(unsigned image, int x, int y, int w, int h)
{
   (void)image;
   (void)x;
   (void)y;
   (void)w;
   (void)h;
   d3d9.depthCopiesDropped++;
}

/*
================
d3d9_set_composite

The composite the frame ends with: the scene image into the frame image with
the given program, its parameters, and a lookup image where the program
takes one.  The frame module runs it at end_frame.
================
*/
void d3d9_set_composite(enum vkb_program program, const float parms[4][4], unsigned lut)
{
   dx9_targets.compositeProgram = (unsigned char)program;
   if (parms)
      memcpy(dx9_targets.compositeParms, parms, sizeof(dx9_targets.compositeParms));
   else
      memset(dx9_targets.compositeParms, 0, sizeof(dx9_targets.compositeParms));
   dx9_targets.compositeLut = lut;
}

void d3d9_composite_get(unsigned char *program, float parms[4][4], unsigned *lut)
{
   if (program)
      *program = dx9_targets.compositeProgram;
   if (parms)
      memcpy(parms, dx9_targets.compositeParms, sizeof(dx9_targets.compositeParms));
   if (lut)
      *lut = dx9_targets.compositeLut;
}

/*
================
d3d9_flush
d3d9_presented

Direct3D 9 has one command stream and the driver is already taking it, so
there is nothing to submit mid-frame; and the frame textures are per sync
index, the frontend saying when it is done with one, so there is nothing to
release after it was shown.  Both stay because the engine side calls them.
================
*/
void d3d9_flush(void)
{
}

void d3d9_presented(void)
{
}

/*
================
d3d9_set_capture_sink
d3d9_capture
d3d9_captures_deliver

The screenshots the game asks for in play: a save's preview, an objective.
A read back is the one thing AGENTS.md allows to leave the GPU, and never
with a wait.  Direct3D 9 reads a render target back whole and waits for the
GPU to have drawn it, so the rectangle is first copied into a target of its
own size with an event query behind the copy; at each handoff after that
the query is asked, without flushing, whether the GPU has got there, and
the frame it has - one or a few later - the small target is read into
system memory, which by then waits for nothing, and its rows go to the
sink on the main thread.

The surfaces are made at a capture and kept for the next one of its size
and format: a capture is a save or an objective, not a frame.
================
*/
#define DX9_MAX_CAPTURES 4

typedef struct dx9_capture
{
   IDirect3DTexture9 *texture;     /* the rectangle, on the GPU */
   IDirect3DSurface9 *surface;
   IDirect3DSurface9 *memory;      /* and in system memory */
   IDirect3DQuery9   *done;        /* the GPU has made the copy */
   unsigned           width;
   unsigned           height;
   D3DFORMAT          stored;
   unsigned char      format;      /* enum vkb_format, what the sink is told */
   unsigned char      pending;     /* copied into, not yet delivered */
   unsigned char      waited;      /* handoffs since, where there is no query */
   char               name[256];
} dx9_capture_t;

static dx9_capture_t dx9_captures[DX9_MAX_CAPTURES];

static unsigned dx9_capture_texel_bytes(enum vkb_format format)
{
   switch (format)
   {
      case VKB_FORMAT_RGBA16F:
      case VKB_FORMAT_RGBA16:  return 8;
      case VKB_FORMAT_RGBA32F: return 16;
      default:                 return 4;
   }
}

static void dx9_capture_free(dx9_capture_t *c)
{
   if (c->done)
      IDirect3DQuery9_Release(c->done);
   if (c->memory)
      IDirect3DSurface9_Release(c->memory);
   if (c->surface)
      IDirect3DSurface9_Release(c->surface);
   if (c->texture)
      IDirect3DTexture9_Release(c->texture);
   memset(c, 0, sizeof(*c));
}

void d3d9_set_capture_sink(vkb_capture_sink_t sink)
{
   dx9_targets.sink = sink;
}

int d3d9_capture(int x, int y, int w, int h, const char *name)
{
   d3d9_image_t *src = d3d9_image_get(dx9_targets.openColor ? dx9_targets.openColor : d3d9_frame_image_id());
   dx9_capture_t *c = NULL;
   const int tw = (int)dx9_targets.openWidth;
   const int th = (int)dx9_targets.openHeight;
   RECT from;
   unsigned i;

   if (!src || !src->surface || !name || w <= 0 || h <= 0)
      return 0;
   if (x < 0 || y < 0 || x + w > tw || y + h > th)
      return 0;

   for (i = 0; i < DX9_MAX_CAPTURES; i++)
   {
      if (!dx9_captures[i].pending)
      {
         c = &dx9_captures[i];
         break;
      }
   }
   if (!c)
      return 0;

   if (!c->surface || c->width != (unsigned)w || c->height != (unsigned)h || c->stored != src->stored)
   {
      dx9_capture_free(c);
      if (     FAILED(IDirect3DDevice9_CreateTexture(d3d9.device, (UINT)w, (UINT)h, 1,
                  D3DUSAGE_RENDERTARGET, src->stored, D3DPOOL_DEFAULT, &c->texture, NULL))
            || !c->texture
            || FAILED(IDirect3DTexture9_GetSurfaceLevel(c->texture, 0, &c->surface))
            || !c->surface
            || FAILED(IDirect3DDevice9_CreateOffscreenPlainSurface(d3d9.device, (UINT)w, (UINT)h,
                  src->stored, D3DPOOL_SYSTEMMEM, &c->memory, NULL))
            || !c->memory)
      {
         dx9_capture_free(c);
         return 0;
      }
      /* a device without event queries is asked two handoffs later instead */
      if (FAILED(IDirect3DDevice9_CreateQuery(d3d9.device, D3DQUERYTYPE_EVENT, &c->done)))
         c->done = NULL;
      c->width  = (unsigned)w;
      c->height = (unsigned)h;
      c->stored = src->stored;
   }

   /* the engine's rectangle is from the bottom; the image's rows from the top */
   from.left   = x;
   from.right  = x + w;
   from.top    = th - (y + h);
   from.bottom = th - y;
   if (FAILED(IDirect3DDevice9_StretchRect(d3d9.device, src->surface, &from, c->surface, NULL,
         D3DTEXF_NONE)))
      return 0;
   if (c->done)
      IDirect3DQuery9_Issue(c->done, D3DISSUE_END);

   c->format = src->format;
   strncpy(c->name, name, sizeof(c->name) - 1);
   c->name[sizeof(c->name) - 1] = 0;
   c->pending = 1;
   c->waited  = 0;
   return 1;
}

/* The rows as the engine names the format: a target's channels are stored
 * in Direct3D 9's order, red where the engine's bytes have blue. */
static void dx9_capture_reorder(unsigned char *row, unsigned width, D3DFORMAT stored,
      enum vkb_format format)
{
   unsigned x;

   if (format == VKB_FORMAT_RGBA8 && (stored == D3DFMT_A8R8G8B8 || stored == D3DFMT_X8R8G8B8))
   {
      for (x = 0; x < width; x++, row += 4)
      {
         const unsigned char b = row[0];

         row[0] = row[2];
         row[2] = b;
      }
   }
   else if (format == VKB_FORMAT_RGB10A2 && stored == D3DFMT_A2R10G10B10)
   {
      for (x = 0; x < width; x++, row += 4)
      {
         DWORD v;

         memcpy(&v, row, 4);
         v = (v & 0xc00ffc00u) | ((v & 0x3ffu) << 20) | ((v >> 20) & 0x3ffu);
         memcpy(row, &v, 4);
      }
   }
}

/* At the handoff, on the main thread with the render thread idle.  A copy
 * the GPU has not made yet says so and is asked for again at the next one. */
void d3d9_captures_deliver(void)
{
   unsigned i, y;
   int entered = 0;

   for (i = 0; i < DX9_MAX_CAPTURES; i++)
   {
      dx9_capture_t *c = &dx9_captures[i];
      D3DLOCKED_RECT lr;
      unsigned rowBytes;

      if (!c->pending || !c->surface)
         continue;
      if (!entered)
      {
         d3d9_context_enter();
         entered = 1;
      }

      if (c->done)
      {
         if (IDirect3DQuery9_GetData(c->done, NULL, 0, 0) != S_OK)
            continue;
      }
      else if (++c->waited < 2)
         continue;

      memset(&lr, 0, sizeof(lr));
      if (     FAILED(IDirect3DDevice9_GetRenderTargetData(d3d9.device, c->surface, c->memory))
            || FAILED(IDirect3DSurface9_LockRect(c->memory, &lr, NULL, 0))
            || !lr.pBits)
      {
         c->pending = 0;
         continue;
      }

      /* the sink takes the rows one after another, in the engine's order */
      rowBytes = c->width * dx9_capture_texel_bytes((enum vkb_format)c->format);
      for (y = 0; y < c->height; y++)
      {
         unsigned char *row = (unsigned char *)lr.pBits + (size_t)y * rowBytes;

         if ((unsigned)lr.Pitch != rowBytes && y)
            memmove(row, (unsigned char *)lr.pBits + (size_t)y * (size_t)lr.Pitch, rowBytes);
         dx9_capture_reorder(row, c->width, c->stored, (enum vkb_format)c->format);
      }

      if (dx9_targets.sink)
         dx9_targets.sink((const unsigned char *)lr.pBits, c->width, c->height,
               (enum vkb_format)c->format, c->name);
      IDirect3DSurface9_UnlockRect(c->memory);
      c->pending = 0;
   }

   if (entered)
      d3d9_context_leave();
}

static void dx9_captures_release(void)
{
   unsigned i;

   for (i = 0; i < DX9_MAX_CAPTURES; i++)
      dx9_capture_free(&dx9_captures[i]);
}

/*
================
d3d9_shadow_queue
d3d9_shadow_find

Shadow volumes built on the GPU.  This backend does not build them, which
d3d9_shadows_available() says, so the engine builds them on the CPU and
never gets here; these answer 0 so that a caller which did get here draws
the triangles it already has rather than nothing.
================
*/
unsigned d3d9_shadow_queue(const void *key, const vkb_shadow_volume_t *volume)
{
   (void)key;
   (void)volume;
   return 0;
}

unsigned d3d9_shadow_find(const void *key)
{
   (void)key;
   return 0;
}

/*
================
d3d9_targets_init
================
*/
int d3d9_targets_init(void)
{
   memset(&dx9_targets, 0, sizeof(dx9_targets));
   memset(dx9_captures, 0, sizeof(dx9_captures));
   return 1;
}

/*
================
d3d9_targets_shutdown
================
*/
void d3d9_targets_shutdown(void)
{
   if (dx9_targets.scene)
      d3d9_image_destroy(dx9_targets.scene);
   if (dx9_targets.inplaceCopy)
      d3d9_image_destroy(dx9_targets.inplaceCopy);
   dx9_captures_release();
   memset(&dx9_targets, 0, sizeof(dx9_targets));
}
