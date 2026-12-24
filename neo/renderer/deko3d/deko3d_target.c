/*
 * deko3d_target: what a pass draws into.
 *
 * The frame image, the scene image the display transform reads, the post
 * passes' own images and the side targets: each is bound as the pass's
 * render target here, with the depth it draws against.  deko3d tracks no
 * state for an image, but it does not order a pass's drawing against the
 * next pass's reading of it either: that is a barrier, recorded wherever
 * a pass ends on an image something later samples or copies.
 *
 * The in-place pass - the display transform reading and writing the frame
 * image at once, which Vulkan does through an input attachment - takes a
 * copy of the frame image and reads that, as the Direct3D backends do.
 * The copy is counted.
 */
#include <string.h>

#include "deko3d_internal.h"

typedef struct dko_targets
{
   unsigned      scene;          /* the scene image, an image id */
   unsigned      sceneWidth;
   unsigned      sceneHeight;
   unsigned char sceneFormat;    /* enum vkb_format */
   unsigned char sceneInFrame;   /* the scene was drawn into the frame image */
   unsigned char composited;     /* a pass onto the frame image has been opened this frame */
   unsigned char inplaceOpen;    /* the open pass is the in-place one: it reads inplaceCopy */
   unsigned      inplaceCopy;
   unsigned      inplaceWidth;
   unsigned      inplaceHeight;
   unsigned char inplaceFormat;
   unsigned      inplaceCopies;

   /* the pass that is open */
   unsigned      openColor;      /* 0: the frame image */
   unsigned      openDepth;
   unsigned      openWidth;
   unsigned      openHeight;
   unsigned char depthReadOnly;  /* the pass's depth is being sampled, and is not written */

   unsigned      sceneDepth;     /* the scene's depth while a side target draws */
   unsigned      ownDepth;       /* the scene image's own depth, when it is not the frame's size */

   unsigned char compositeProgram;
   float         compositeParms[4][4];
   unsigned      compositeLut;

   vkb_capture_sink_t sink;
} dko_targets_t;

static dko_targets_t dko_targets;

/* what was drawn so far is finished before anything reads it, and what
 * the GPU has cached of the images is dropped */
static void dko_pass_barrier(void)
{
   dkCmdBufBarrier(dko.cmd, DkBarrier_Fragments,
         DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
}

/* the open pass's colour image: an id whichever it is */
static unsigned dko_open_color(void)
{
   return dko_targets.openColor ? dko_targets.openColor : deko3d_frame_image_id();
}

/*
================
dko_bind_views

The open pass's images as the render targets.  The viewport and scissor
are left alone.
================
*/
static void dko_bind_views(void)
{
   dko_image_t *color = deko3d_image_get(dko_open_color());
   dko_image_t *depth = deko3d_image_get(dko_targets.openDepth);
   DkImageView colorView, depthView;
   const DkImageView *colorViews[1];

   if (!color)
      return;
   deko3d_image_view(&colorView, color);
   colorViews[0] = &colorView;
   if (depth)
      deko3d_image_view(&depthView, depth);
   dkCmdBufBindRenderTargets(dko.cmd, colorViews, 1, depth ? &depthView : NULL);
}

/*
================
dko_bind_target

Opens a pass on a colour image and a depth image, with the viewport and
scissor on the whole of them.  A colour image of 0 is the frame image.
================
*/
static void dko_bind_target(unsigned color, unsigned depth, unsigned width, unsigned height)
{
   /* the pass before this one ends here, and this one may sample it */
   dko_pass_barrier();

   dko_targets.openColor     = color;
   dko_targets.openDepth     = depth;
   dko_targets.openWidth     = width;
   dko_targets.openHeight    = height;
   dko_targets.depthReadOnly = 0;
   dko_bind_views();

   deko3d_frame_target_extent(width, height);
   deko3d_viewport(0, 0, (int)width, (int)height);
   deko3d_scissor(0, 0, (int)width, (int)height);
}

int deko3d_target_has_depth(void)
{
   return deko3d_image_get(dko_targets.openDepth) != NULL;
}

void deko3d_target_depth_writable(void)
{
   dko_targets.depthReadOnly = 0;
}

/*
================
dko_scene_ensure

The scene image, remade when its size or format changes: a resolution or
an option change, never something a frame does.
================
*/
static int dko_scene_ensure(unsigned width, unsigned height, enum vkb_format format)
{
   unsigned fw = 0, fh = 0;

   if (     dko_targets.scene
         && dko_targets.sceneWidth  == width
         && dko_targets.sceneHeight == height
         && dko_targets.sceneFormat == (unsigned char)format)
      return 1;

   if (dko_targets.scene)
      deko3d_image_destroy(dko_targets.scene);
   dko_targets.scene = deko3d_image_create_target(width, height, format);
   if (!dko_targets.scene)
      return 0;
   dko_targets.sceneWidth  = width;
   dko_targets.sceneHeight = height;
   dko_targets.sceneFormat = (unsigned char)format;

   /* A scene the size of the frame draws against the frame's depth.  One
    * of another size - the supersampled scene - needs a depth of its own
    * size, made with it. */
   if (dko_targets.ownDepth)
      deko3d_image_destroy(dko_targets.ownDepth);
   dko_targets.ownDepth = 0;
   deko3d_frame_extent(&fw, &fh);
   if (width != fw || height != fh)
   {
      dko_targets.ownDepth = deko3d_image_create_target(width, height, VKB_FORMAT_DEPTH);
      if (!dko_targets.ownDepth)
         return 0;
   }
   return 1;
}

/* the depth the frame's scene is drawn against */
static unsigned dko_scene_depth(void)
{
   if (!dko_targets.sceneInFrame && dko_targets.ownDepth)
      return dko_targets.ownDepth;
   return deko3d_frame_depth_id();
}

/*
================
deko3d_target_begin_frame
================
*/
int deko3d_target_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat)
{
   unsigned depth = deko3d_frame_depth_id();

   /* each frame starts with the plain copy as its composite, as the Vulkan
    * backend's does; the display transform replaces it when it runs */
   dko_targets.composited       = 0;
   dko_targets.inplaceOpen      = 0;
   dko_targets.sceneDepth       = 0;
   dko_targets.compositeProgram = VKB_PROGRAM_BLIT;
   dko_targets.compositeLut     = 0;
   memset(dko_targets.compositeParms, 0, sizeof(dko_targets.compositeParms));

   if (target == VKB_TARGET_SCENE)
   {
      if (!dko_scene_ensure(width, height, sceneFormat))
         return 0;
      dko_targets.sceneInFrame = 0;
      dko_bind_target(dko_targets.scene, dko_scene_depth(), width, height);
      return 1;
   }

   /* the frame image is the size the backend was started with */
   deko3d_frame_extent(&width, &height);
   dko_targets.sceneInFrame = 1;
   dko_bind_target(0, depth, width, height);
   return 1;
}

/* The scene as something to sample: the scene image, or the frame image
 * when the frame drew straight into it - which the bloom's bright pass
 * reads, on a target of its own, before the display transform runs in
 * place. */
unsigned deko3d_image_scene_ref(void)
{
   return dko_targets.sceneInFrame ? deko3d_frame_image_id() : dko_targets.scene;
}

int deko3d_scene_in_frame(void)
{
   return dko_targets.sceneInFrame;
}

void deko3d_target_extent(unsigned *width, unsigned *height)
{
   if (width)
      *width = dko_targets.openWidth;
   if (height)
      *height = dko_targets.openHeight;
}

/*
================
deko3d_depth_read_ready
deko3d_depth_read_begin
deko3d_image_target_depth_ref
deko3d_image_scene_depth_ref

The open pass's depth sampled by a draw that tests against it - the soft
particles.  Nothing is rebound for it: the draws that sample it do not
write it, which is the engine's rule, and what was drawn into it so far is
finished first.  It holds until something writes depth or stencil again
(deko3d_target_depth_writable).
================
*/
int deko3d_depth_read_ready(void)
{
   return 1;
}

int deko3d_depth_read_begin(void)
{
   if (!deko3d_image_get(dko_targets.openDepth))
      return 0;
   if (dko_targets.depthReadOnly)
      return 1;
   dko_pass_barrier();
   dko_targets.depthReadOnly = 1;
   return 1;
}

unsigned deko3d_image_target_depth_ref(void)
{
   return dko_targets.depthReadOnly ? dko_targets.openDepth : 0;
}

unsigned deko3d_image_scene_depth_ref(void)
{
   return dko_targets.sceneDepth;
}

/*
================
deko3d_post_begin
deko3d_post_end

A colour-only pass on a target image, or on the frame image when the
target is 0, drawn with fullscreen triangles.
================
*/
int deko3d_post_begin(unsigned target, unsigned width, unsigned height)
{
   dko_image_t *im = deko3d_image_get(target);

   if (target && !im)
      return 0;
   if (!width || !height)
   {
      if (im)
      {
         width  = im->width;
         height = im->height;
      }
      else
         deko3d_frame_extent(&width, &height);
   }

   dko_bind_target(target, 0, width, height);
   if (!target)
      dko_targets.composited = 1;
   return 1;
}

void deko3d_post_end(void)
{
   dko_targets.inplaceOpen = 0;
}

/*
================
dko_copy

A rectangle of one image into another of the same format, between passes:
what was drawn is finished first, and what the copy wrote is not read from
a stale cache after.
================
*/
static void dko_copy(dko_image_t *from, unsigned sx, unsigned sy,
      dko_image_t *to, unsigned dx, unsigned dy, unsigned w, unsigned h)
{
   DkImageView src, dst;
   DkImageRect srcRect, dstRect;

   if (!from || !to || sx >= from->width || sy >= from->height || dx >= to->width || dy >= to->height)
      return;
   /* inside both */
   if (w > from->width - sx)
      w = from->width - sx;
   if (h > from->height - sy)
      h = from->height - sy;
   if (w > to->width - dx)
      w = to->width - dx;
   if (h > to->height - dy)
      h = to->height - dy;
   if (!w || !h)
      return;

   deko3d_image_view(&src, from);
   deko3d_image_view(&dst, to);
   srcRect.x = sx;  srcRect.y = sy;  srcRect.z = 0;
   srcRect.width = w;  srcRect.height = h;  srcRect.depth = 1;
   dstRect.x = dx;  dstRect.y = dy;  dstRect.z = 0;
   dstRect.width = w;  dstRect.height = h;  dstRect.depth = 1;

   dko_pass_barrier();
   dkCmdBufCopyImage(dko.cmd, &src, &srcRect, &dst, &dstRect, 0);
   dko_pass_barrier();
}

/*
================
deko3d_post_begin_inplace
================
*/
int deko3d_post_begin_inplace(void)
{
   unsigned w = 0, h = 0;

   deko3d_frame_extent(&w, &h);
   if (!w || !h)
      return 0;

   if (     !dko_targets.inplaceCopy
         || dko_targets.inplaceWidth != w
         || dko_targets.inplaceHeight != h
         || dko_targets.inplaceFormat != (unsigned char)deko3d_frame_engine_format())
   {
      if (dko_targets.inplaceCopy)
         deko3d_image_destroy(dko_targets.inplaceCopy);
      dko_targets.inplaceCopy = deko3d_image_create_target(w, h, deko3d_frame_engine_format());
      if (!dko_targets.inplaceCopy)
         return 0;
      dko_targets.inplaceWidth  = w;
      dko_targets.inplaceHeight = h;
      dko_targets.inplaceFormat = (unsigned char)deko3d_frame_engine_format();
   }

   dko_copy(deko3d_image_get(deko3d_frame_image_id()), 0, 0,
         deko3d_image_get(dko_targets.inplaceCopy), 0, 0, w, h);
   dko_targets.inplaceCopies++;

   dko_bind_target(0, 0, w, h);
   dko_targets.composited  = 1;
   dko_targets.inplaceOpen = 1;
   return 1;
}

unsigned deko3d_inplace_source(void)
{
   return dko_targets.inplaceOpen ? dko_targets.inplaceCopy : 0;
}

unsigned deko3d_inplace_copies(void)
{
   return dko_targets.inplaceCopies;
}

/*
================
deko3d_target_end_frame

A frame drawn into the scene image that nothing has put onto the frame
image yet gets there here, through the composite program the engine set or
the plain copy: what the Vulkan backend's vkb_composite does.  And the
frame image's last pass is finished before the frontend reads it.
================
*/
void deko3d_target_end_frame(void)
{
   vkb_draw_block_t block;
   vkb_draw_t d;
   unsigned fw = 0, fh = 0;

   deko3d_frame_extent(&fw, &fh);
   if (     !dko_targets.sceneInFrame && !dko_targets.composited && dko_targets.scene
         && fw && fh && dko_targets.sceneWidth && dko_targets.sceneHeight)
   {
      dko_bind_target(0, 0, fw, fh);
      dko_targets.composited = 1;

      memset(&block, 0, sizeof(block));
      memcpy(block.vertexParms, dko_targets.compositeParms, sizeof(block.vertexParms));
      block.screenParms[0] = 1.0f / (float)dko_targets.sceneWidth;
      block.screenParms[1] = 1.0f / (float)dko_targets.sceneHeight;
      block.screenParms[2] = (float)dko_targets.sceneWidth / (float)fw;
      block.screenParms[3] = (float)dko_targets.sceneHeight / (float)fh;
      block.glColor[0] = block.glColor[1] = block.glColor[2] = block.glColor[3] = 1.0f;

      memset(&d, 0, sizeof(d));
      d.block     = &block;
      d.image[0]  = dko_targets.scene;
      d.image[1]  = dko_targets.compositeLut;
      d.program   = dko_targets.compositeProgram;
      d.layout    = VKB_VERTEX_DRAWVERT;
      d.cull      = VKB_CULL_NONE;
      d.stateBits = 0x00010000u /* GLS_DEPTHFUNC_ALWAYS */ | 0x00000100u /* GLS_DEPTHMASK */;
      deko3d_draw_fullscreen(&d);
   }

   dko_pass_barrier();
}

/*
================
deko3d_side_begin
deko3d_side_end

A side target: a colour image and a depth image of one size, drawn with
the scene's programs while the scene's own depth is sampled.
================
*/
int deko3d_side_begin(unsigned color, unsigned depth)
{
   dko_image_t *im = deko3d_image_get(color);

   if (!im || !deko3d_image_get(depth))
      return 0;
   dko_targets.sceneDepth = dko_scene_depth();
   dko_bind_target(color, depth, im->width, im->height);
   return 1;
}

void deko3d_side_end(void)
{
   unsigned w = 0, h = 0;

   dko_targets.sceneDepth = 0;
   deko3d_frame_extent(&w, &h);
   if (!dko_targets.sceneInFrame)
   {
      w = dko_targets.sceneWidth;
      h = dko_targets.sceneHeight;
   }
   /* back to what the frame was drawing into, depth writable again */
   dko_bind_target(dko_targets.sceneInFrame ? 0 : dko_targets.scene,
         dko_scene_depth(), w, h);
}

/*
================
deko3d_copy_color
deko3d_copy_color_part
deko3d_copy_depth

The frame's scene copies, for the stages that read them: _currentRender and
_currentDepth.  The engine's rectangle is measured from the bottom, as GL
has it, so it is flipped here.  The pass goes on drawing afterwards.
================
*/
static void dko_copy_region(unsigned source, unsigned image, int x, int y, int w, int h,
      int dstX, int dstY)
{
   const int th = (int)dko_targets.openHeight;
   int top;

   if (w <= 0 || h <= 0 || th <= 0 || dstX < 0 || dstY < 0)
      return;
   /* the part of it that is on the target */
   if (x < 0)
   {
      w += x;
      x  = 0;
   }
   if (y < 0)
   {
      h += y;
      y  = 0;
   }
   top = th - (y + h);
   if (top < 0)
   {
      h  += top;
      top = 0;
   }
   if (w <= 0 || h <= 0)
      return;

   /* dstY is from the image's bottom, as y is from the target's: the
    * rectangle's rows end at the image's last row less that, which is where
    * the stages that read the copy look for them */
   {
      dko_image_t *to = deko3d_image_get(image);

      if (!to || (int)to->height < dstY + h)
         return;
      dko_copy(deko3d_image_get(source), (unsigned)x, (unsigned)top,
            to, (unsigned)dstX, (unsigned)((int)to->height - (dstY + h)), (unsigned)w, (unsigned)h);
   }
}

void deko3d_copy_color(unsigned image, int x, int y, int w, int h)
{
   dko_copy_region(dko_open_color(), image, x, y, w, h, 0, 0);
}

void deko3d_copy_color_part(unsigned image, int x, int y, int w, int h,
      int px, int py, int pw, int ph)
{
   (void)w;
   (void)h;
   /* the part px, py, pw, ph of that rectangle, from its corner */
   dko_copy_region(dko_open_color(), image, x + px, y + py, pw, ph, px, py);
}

void deko3d_copy_depth(unsigned image, int x, int y, int w, int h)
{
   dko_image_t *dst = deko3d_image_get(image);
   dko_image_t *src = deko3d_image_get(dko_targets.openDepth);

   if (!dst || !src || dst->format != src->format)
      return;
   dko_copy_region(dko_targets.openDepth, image, x, y, w, h, 0, 0);
}

/*
================
deko3d_set_composite
================
*/
void deko3d_set_composite(enum vkb_program program, const float parms[4][4], unsigned lut)
{
   dko_targets.compositeProgram = (unsigned char)program;
   if (parms)
      memcpy(dko_targets.compositeParms, parms, sizeof(dko_targets.compositeParms));
   else
      memset(dko_targets.compositeParms, 0, sizeof(dko_targets.compositeParms));
   dko_targets.compositeLut = lut;
}

/*
================
deko3d_set_capture_sink
deko3d_capture
deko3d_captures_deliver

The screenshots the game asks for in play: a save's preview, an objective.
A read back is the one thing that leaves the GPU, and never with a wait:
the rectangle is copied into a block of memory by the frame's own
commands, and at a handoff after the queue is past that frame - one or a
few later - the rows go to the sink, on the main thread.  deko3d writes
them one after another with nothing between, which is how the sink takes
them.

A block is made at a capture and kept for the next one it is large enough
for: a capture is a save or an objective, not a frame.
================
*/
#define DKO_MAX_CAPTURES 4

typedef struct dko_capture
{
   DkMemBlock     block;
   unsigned char *map;
   DkGpuAddr      addr;
   unsigned       blockBytes;
   unsigned       serial;      /* the frame whose commands fill it */
   unsigned       width;
   unsigned       height;
   unsigned char  format;      /* enum vkb_format, what the sink is told */
   unsigned char  pending;
   char           name[256];
} dko_capture_t;

static dko_capture_t dko_captures[DKO_MAX_CAPTURES];

void deko3d_set_capture_sink(vkb_capture_sink_t sink)
{
   dko_targets.sink = sink;
}

int deko3d_capture(int x, int y, int w, int h, const char *name)
{
   dko_image_t *color = deko3d_image_get(dko_open_color());
   const dko_format_t *fmt;
   dko_capture_t *c = NULL;
   DkImageView view;
   DkImageRect rect;
   DkCopyBuf to;
   unsigned i, bytes;
   const int tw = (int)dko_targets.openWidth;
   const int th = (int)dko_targets.openHeight;

   if (!dko.frameOpen || !color || !name || w <= 0 || h <= 0)
      return 0;
   if (x < 0 || y < 0 || x + w > tw || y + h > th)
      return 0;
   for (i = 0; i < DKO_MAX_CAPTURES; i++)
   {
      if (!dko_captures[i].pending)
      {
         c = &dko_captures[i];
         break;
      }
   }
   if (!c)
      return 0;

   fmt = deko3d_format((enum vkb_format)color->format);
   if (fmt->block)
      return 0;
   bytes = (unsigned)w * (unsigned)h * fmt->texelBytes;
   if (!c->block || c->blockBytes < bytes)
   {
      /* a capture that is not pending has a block the queue is done with */
      if (c->block)
         deko3d_memory_free(c->block);
      c->block = deko3d_memory(bytes, 0, &c->map, &c->addr);
      if (!c->block || !c->map)
      {
         c->block = NULL;
         return 0;
      }
      c->blockBytes = bytes;
   }

   deko3d_image_view(&view, color);
   /* the engine's rectangle is from the bottom; the image's rows from the top */
   rect.x      = (uint32_t)x;
   rect.y      = (uint32_t)(th - (y + h));
   rect.z      = 0;
   rect.width  = (uint32_t)w;
   rect.height = (uint32_t)h;
   rect.depth  = 1;
   to.addr        = c->addr;
   to.rowLength   = 0;       /* the rows one after another */
   to.imageHeight = 0;

   /* what was drawn so far is what is read */
   dko_pass_barrier();
   dkCmdBufCopyImageToBuffer(dko.cmd, &view, &rect, &to, 0);

   c->serial = dko.serialNext;
   c->width  = (unsigned)w;
   c->height = (unsigned)h;
   c->format = color->format;
   strncpy(c->name, name, sizeof(c->name) - 1);
   c->name[sizeof(c->name) - 1] = 0;
   c->pending = 1;
   return 1;
}

/* At the handoff, on the main thread with the render thread idle, after
 * the look at the queue (deko3d_frames_poll). */
void deko3d_captures_deliver(void)
{
   unsigned i;

   for (i = 0; i < DKO_MAX_CAPTURES; i++)
   {
      dko_capture_t *c = &dko_captures[i];

      if (!c->pending || c->serial > dko.serialDone)
         continue;
      c->pending = 0;
      if (dko_targets.sink && c->map)
         dko_targets.sink(c->map, c->width, c->height, (enum vkb_format)c->format, c->name);
   }
}

static void dko_captures_release(void)
{
   unsigned i;

   for (i = 0; i < DKO_MAX_CAPTURES; i++)
   {
      if (dko_captures[i].block)
         deko3d_memory_free(dko_captures[i].block);
   }
   memset(dko_captures, 0, sizeof(dko_captures));
}

/*
================
deko3d_targets_init
deko3d_targets_shutdown
================
*/
int deko3d_targets_init(void)
{
   memset(&dko_targets, 0, sizeof(dko_targets));
   memset(dko_captures, 0, sizeof(dko_captures));
   return 1;
}

void deko3d_targets_shutdown(void)
{
   /* deko3d_shutdown ran the queue dry first */
   dko_captures_release();
   memset(&dko_targets, 0, sizeof(dko_targets));
}
