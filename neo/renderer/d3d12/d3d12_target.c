/*
 * d3d12_target: what a pass draws into.
 *
 * The frame image, the scene image the display transform reads, the post
 * passes' own images and the side targets: each is bound as the pass's
 * render target here, with the depth it draws against, and each image is
 * left in whatever state its next use asks for - a transition is recorded
 * where a use finds it in another (d3d12_image_state).
 *
 * The in-place pass - the display transform reading and writing the frame
 * image at once, which Vulkan does through an input attachment - takes a
 * copy of the frame image and reads that, as the D3D11 backend does.  The
 * copy is counted.
 *
 * C89, and MSVC builds it.
 */
#include <string.h>

#include "d3d12_internal.h"

typedef struct dx12_targets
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
   unsigned char depthReadOnly;  /* the depth is bound read-only and may be sampled */

   unsigned      sceneDepth;     /* the scene's depth while a side target draws */
   unsigned      ownDepth;       /* the scene image's own depth, when it is not the frame's size */

   unsigned char compositeProgram;
   float         compositeParms[4][4];
   unsigned      compositeLut;

   vkb_capture_sink_t sink;
} dx12_targets_t;

static dx12_targets_t dx12_targets;

#define DX12_DEPTH_READ_STATE \
   (D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)

/*
================
dx12_bind_views

The open pass's views on the list, with the images in the states the pass
needs them in.  The viewport and scissor are left alone.
================
*/
static void dx12_bind_views(void)
{
   D3D12_CPU_DESCRIPTOR_HANDLE rtv, dsv;
   dx12_image_t *depth = d3d12_image_get(dx12_targets.openDepth);

   if (dx12_targets.openColor)
   {
      dx12_image_t *color = d3d12_image_get(dx12_targets.openColor);

      if (!color)
         return;
      d3d12_image_state(dx12.list, color, D3D12_RESOURCE_STATE_RENDER_TARGET);
      rtv = d3d12_heap_cpu(dx12.targetHeap, color->rtv, dx12.rtvSize);
   }
   else
   {
      D3D12_RESOURCE_STATES *state = d3d12_frame_resource_state();

      if (!state)
         return;
      d3d12_resource_state(dx12.list, d3d12_frame_resource(), *state,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
      *state = D3D12_RESOURCE_STATE_RENDER_TARGET;
      rtv = d3d12_heap_cpu(dx12.targetHeap, d3d12_frame_rtv(), dx12.rtvSize);
   }

   if (depth)
   {
      d3d12_image_state(dx12.list, depth, dx12_targets.depthReadOnly
            ? DX12_DEPTH_READ_STATE : D3D12_RESOURCE_STATE_DEPTH_WRITE);
      dsv = d3d12_heap_cpu(dx12.depthHeap, depth->dsv + (dx12_targets.depthReadOnly ? 1 : 0),
            dx12.dsvSize);
      ID3D12GraphicsCommandList_OMSetRenderTargets(dx12.list, 1, &rtv, FALSE, &dsv);
   }
   else
      ID3D12GraphicsCommandList_OMSetRenderTargets(dx12.list, 1, &rtv, FALSE, NULL);
}

/*
================
dx12_bind_target

Opens a pass on a colour image and a depth image, with the viewport and
scissor on the whole of them.  A colour image of 0 is the frame image.
================
*/
static void dx12_bind_target(unsigned color, unsigned depth, unsigned width, unsigned height)
{
   dx12_targets.openColor     = color;
   dx12_targets.openDepth     = depth;
   dx12_targets.openWidth     = width;
   dx12_targets.openHeight    = height;
   dx12_targets.depthReadOnly = 0;

   dx12_bind_views();

   d3d12_frame_target_extent(width, height);
   d3d12_viewport(0, 0, (int)width, (int)height);
   d3d12_scissor(0, 0, (int)width, (int)height);
}

/*
================
d3d12_target_open
d3d12_target_depth_writable
================
*/
void d3d12_target_open(D3D12_CPU_DESCRIPTOR_HANDLE *rtv, D3D12_CPU_DESCRIPTOR_HANDLE *dsv,
      int *haveDepth, DXGI_FORMAT *color)
{
   dx12_image_t *depth = d3d12_image_get(dx12_targets.openDepth);
   dx12_image_t *image = dx12_targets.openColor ? d3d12_image_get(dx12_targets.openColor) : NULL;

   if (rtv)
      *rtv = d3d12_heap_cpu(dx12.targetHeap, image ? image->rtv : d3d12_frame_rtv(), dx12.rtvSize);
   if (dsv)
      *dsv = d3d12_heap_cpu(dx12.depthHeap, depth ? depth->dsv : 0, dx12.dsvSize);
   if (haveDepth)
      *haveDepth = depth != NULL;
   if (color)
      *color = d3d12_format(image ? (enum vkb_format)image->format
                                  : d3d12_frame_engine_format())->stored;
}

void d3d12_target_depth_writable(void)
{
   if (!dx12_targets.depthReadOnly)
      return;
   dx12_targets.depthReadOnly = 0;
   dx12_bind_views();
}

/*
================
dx12_scene_ensure

The scene image, remade when its size or format changes: a resolution or
an option change, never something a frame does.
================
*/
static int dx12_scene_ensure(unsigned width, unsigned height, enum vkb_format format)
{
   unsigned fw = 0, fh = 0;

   if (     dx12_targets.scene
         && dx12_targets.sceneWidth  == width
         && dx12_targets.sceneHeight == height
         && dx12_targets.sceneFormat == (unsigned char)format)
      return 1;

   if (dx12_targets.scene)
      d3d12_image_destroy(dx12_targets.scene);
   dx12_targets.scene = d3d12_image_create_target(width, height, format);
   if (!dx12_targets.scene)
      return 0;
   dx12_targets.sceneWidth  = width;
   dx12_targets.sceneHeight = height;
   dx12_targets.sceneFormat = (unsigned char)format;

   /* A scene the size of the frame draws against the frame's depth.  One
    * of another size - the supersampled scene - needs a depth of its own
    * size, made with it. */
   if (dx12_targets.ownDepth)
      d3d12_image_destroy(dx12_targets.ownDepth);
   dx12_targets.ownDepth = 0;
   d3d12_frame_extent(&fw, &fh);
   if (width != fw || height != fh)
   {
      dx12_targets.ownDepth = d3d12_image_create_target(width, height, VKB_FORMAT_DEPTH);
      if (!dx12_targets.ownDepth)
         return 0;
   }
   return 1;
}

/* the depth the frame's scene is drawn against */
static unsigned dx12_scene_depth(void)
{
   if (!dx12_targets.sceneInFrame && dx12_targets.ownDepth)
      return dx12_targets.ownDepth;
   return d3d12_frame_depth_id();
}

/*
================
d3d12_target_begin_frame
================
*/
int d3d12_target_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat)
{
   unsigned depth = d3d12_frame_depth_id();

   /* each frame starts with the plain copy as its composite, as the Vulkan
    * backend's does; the display transform replaces it when it runs */
   dx12_targets.composited       = 0;
   dx12_targets.inplaceOpen      = 0;
   dx12_targets.sceneDepth       = 0;
   dx12_targets.compositeProgram = VKB_PROGRAM_BLIT;
   dx12_targets.compositeLut     = 0;
   memset(dx12_targets.compositeParms, 0, sizeof(dx12_targets.compositeParms));

   if (target == VKB_TARGET_SCENE)
   {
      if (!dx12_scene_ensure(width, height, sceneFormat))
         return 0;
      dx12_targets.sceneInFrame = 0;
      dx12_bind_target(dx12_targets.scene, dx12_scene_depth(), width, height);
      return 1;
   }

   dx12_targets.sceneInFrame = 1;
   dx12_bind_target(0, depth, width, height);
   return 1;
}

unsigned d3d12_image_scene_ref(void)
{
   return dx12_targets.sceneInFrame ? 0 : dx12_targets.scene;
}

int d3d12_scene_in_frame(void)
{
   return dx12_targets.sceneInFrame;
}

void d3d12_target_extent(unsigned *width, unsigned *height)
{
   if (width)
      *width = dx12_targets.openWidth;
   if (height)
      *height = dx12_targets.openHeight;
}

/*
================
d3d12_depth_read_ready
d3d12_depth_read_begin
d3d12_image_target_depth_ref
d3d12_image_scene_depth_ref

The open pass's depth read-only, so a draw may sample the depth it tests
against - the soft particles.  It holds until something writes depth or
stencil again (d3d12_target_depth_writable).  The viewport and scissor
are the draw's and are not touched.
================
*/
int d3d12_depth_read_ready(void)
{
   return 1;
}

int d3d12_depth_read_begin(void)
{
   if (!d3d12_image_get(dx12_targets.openDepth))
      return 0;
   if (dx12_targets.depthReadOnly)
      return 1;
   dx12_targets.depthReadOnly = 1;
   dx12_bind_views();
   return 1;
}

unsigned d3d12_image_target_depth_ref(void)
{
   return dx12_targets.depthReadOnly ? dx12_targets.openDepth : 0;
}

unsigned d3d12_image_scene_depth_ref(void)
{
   return dx12_targets.sceneDepth;
}

/*
================
d3d12_post_begin
d3d12_post_end

A colour-only pass on a target image, or on the frame image when the
target is 0, drawn with fullscreen triangles.
================
*/
int d3d12_post_begin(unsigned target, unsigned width, unsigned height)
{
   dx12_image_t *im = d3d12_image_get(target);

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
         d3d12_frame_extent(&width, &height);
   }
   dx12_bind_target(target, 0, width, height);
   if (!target)
      dx12_targets.composited = 1;
   return 1;
}

void d3d12_post_end(void)
{
   dx12_targets.inplaceOpen = 0;
}

/*
================
d3d12_post_begin_inplace
================
*/
int d3d12_post_begin_inplace(void)
{
   D3D12_RESOURCE_STATES *state = d3d12_frame_resource_state();
   dx12_image_t *copy;
   unsigned w = 0, h = 0;

   d3d12_frame_extent(&w, &h);
   if (!w || !h || !state)
      return 0;

   if (     !dx12_targets.inplaceCopy
         || dx12_targets.inplaceWidth != w
         || dx12_targets.inplaceHeight != h
         || dx12_targets.inplaceFormat != (unsigned char)d3d12_frame_engine_format())
   {
      if (dx12_targets.inplaceCopy)
         d3d12_image_destroy(dx12_targets.inplaceCopy);
      dx12_targets.inplaceCopy = d3d12_image_create_target(w, h, d3d12_frame_engine_format());
      if (!dx12_targets.inplaceCopy)
         return 0;
      dx12_targets.inplaceWidth  = w;
      dx12_targets.inplaceHeight = h;
      dx12_targets.inplaceFormat = (unsigned char)d3d12_frame_engine_format();
   }

   copy = d3d12_image_get(dx12_targets.inplaceCopy);
   if (!copy)
      return 0;

   d3d12_resource_state(dx12.list, d3d12_frame_resource(), *state, D3D12_RESOURCE_STATE_COPY_SOURCE);
   *state = D3D12_RESOURCE_STATE_COPY_SOURCE;
   d3d12_image_state(dx12.list, copy, D3D12_RESOURCE_STATE_COPY_DEST);
   ID3D12GraphicsCommandList_CopyResource(dx12.list, copy->resource, d3d12_frame_resource());
   dx12_targets.inplaceCopies++;

   dx12_bind_target(0, 0, w, h);
   dx12_targets.composited  = 1;
   dx12_targets.inplaceOpen = 1;
   return 1;
}

unsigned d3d12_inplace_source(void)
{
   return dx12_targets.inplaceOpen ? dx12_targets.inplaceCopy : 0;
}

unsigned d3d12_inplace_copies(void)
{
   return dx12_targets.inplaceCopies;
}

/*
================
d3d12_target_end_frame

A frame drawn into the scene image that nothing has put onto the frame
image yet gets there here, through the composite program the engine set or
the plain copy: what the Vulkan backend's vkb_composite does.
================
*/
void d3d12_target_end_frame(void)
{
   vkb_draw_block_t block;
   vkb_draw_t d;
   unsigned fw = 0, fh = 0;

   if (dx12_targets.sceneInFrame || dx12_targets.composited || !dx12_targets.scene)
      return;
   d3d12_frame_extent(&fw, &fh);
   if (!fw || !fh || !dx12_targets.sceneWidth || !dx12_targets.sceneHeight)
      return;

   dx12_bind_target(0, 0, fw, fh);
   dx12_targets.composited = 1;

   memset(&block, 0, sizeof(block));
   memcpy(block.vertexParms, dx12_targets.compositeParms, sizeof(block.vertexParms));
   block.screenParms[0] = 1.0f / (float)dx12_targets.sceneWidth;
   block.screenParms[1] = 1.0f / (float)dx12_targets.sceneHeight;
   block.screenParms[2] = (float)dx12_targets.sceneWidth / (float)fw;
   block.screenParms[3] = (float)dx12_targets.sceneHeight / (float)fh;
   block.glColor[0] = block.glColor[1] = block.glColor[2] = block.glColor[3] = 1.0f;

   memset(&d, 0, sizeof(d));
   d.block     = &block;
   d.image[0]  = dx12_targets.scene;
   d.image[1]  = dx12_targets.compositeLut;
   d.program   = dx12_targets.compositeProgram;
   d.layout    = VKB_VERTEX_DRAWVERT;
   d.cull      = VKB_CULL_NONE;
   d.stateBits = 0x00010000u /* GLS_DEPTHFUNC_ALWAYS */ | 0x00000100u /* GLS_DEPTHMASK */;
   d3d12_draw_fullscreen(&d);
}

/*
================
d3d12_side_begin
d3d12_side_end

A side target: a colour image and a depth image of one size, drawn with
the scene's pipelines while the scene's own depth is sampled.
================
*/
int d3d12_side_begin(unsigned color, unsigned depth)
{
   dx12_image_t *im = d3d12_image_get(color);

   if (!im || !d3d12_image_get(depth))
      return 0;
   dx12_targets.sceneDepth = dx12_scene_depth();
   dx12_bind_target(color, depth, im->width, im->height);
   return 1;
}

void d3d12_side_end(void)
{
   unsigned w = 0, h = 0;

   dx12_targets.sceneDepth = 0;
   d3d12_frame_extent(&w, &h);
   if (!dx12_targets.sceneInFrame)
   {
      w = dx12_targets.sceneWidth;
      h = dx12_targets.sceneHeight;
   }
   /* back to what the frame was drawing into, depth writable again */
   dx12_bind_target(dx12_targets.sceneInFrame ? 0 : dx12_targets.scene,
         dx12_scene_depth(), w, h);
}

/*
================
d3d12_copy_color
d3d12_copy_color_part
d3d12_copy_depth

The frame's scene copies, for the stages that read them: _currentRender and
_currentDepth.  The engine's rectangle is measured from the bottom, as GL
has it, so it is flipped here.  The pass goes on drawing afterwards, so its
image is put back in the state the pass has it in.
================
*/
static void dx12_copy_color_region(unsigned image, int x, int y, int w, int h, int dstX, int dstY)
{
   dx12_image_t *dst = d3d12_image_get(image);
   dx12_image_t *src = dx12_targets.openColor ? d3d12_image_get(dx12_targets.openColor) : NULL;
   D3D12_RESOURCE_STATES *frameState = d3d12_frame_resource_state();
   D3D12_TEXTURE_COPY_LOCATION to, from;
   D3D12_BOX box;
   unsigned th = dx12_targets.openHeight;

   if (!dst || w <= 0 || h <= 0 || !th || (dx12_targets.openColor && !src) || !frameState)
      return;

   memset(&to, 0, sizeof(to));
   memset(&from, 0, sizeof(from));
   to.pResource = dst->resource;
   to.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   from.Type    = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;

   if (src)
   {
      d3d12_image_state(dx12.list, src, D3D12_RESOURCE_STATE_COPY_SOURCE);
      from.pResource = src->resource;
   }
   else
   {
      d3d12_resource_state(dx12.list, d3d12_frame_resource(), *frameState,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
      *frameState = D3D12_RESOURCE_STATE_COPY_SOURCE;
      from.pResource = d3d12_frame_resource();
   }
   d3d12_image_state(dx12.list, dst, D3D12_RESOURCE_STATE_COPY_DEST);

   box.left   = (UINT)x;
   box.right  = (UINT)(x + w);
   box.top    = (UINT)((int)th - (y + h));
   box.bottom = (UINT)((int)th - y);
   box.front  = 0;
   box.back   = 1;
   ID3D12GraphicsCommandList_CopyTextureRegion(dx12.list, &to, (UINT)dstX, (UINT)dstY, 0, &from, &box);

   /* the pass draws on */
   dx12_bind_views();
}

void d3d12_copy_color(unsigned image, int x, int y, int w, int h)
{
   dx12_copy_color_region(image, x, y, w, h, 0, 0);
}

void d3d12_copy_color_part(unsigned image, int x, int y, int w, int h,
      int px, int py, int pw, int ph)
{
   (void)w;
   (void)h;
   /* the part px, py, pw, ph of that rectangle, from its corner */
   dx12_copy_color_region(image, x + px, y + py, pw, ph, px, py);
}

void d3d12_copy_depth(unsigned image, int x, int y, int w, int h)
{
   dx12_image_t *dst = d3d12_image_get(image);
   dx12_image_t *src = d3d12_image_get(dx12_targets.openDepth);

   (void)x;
   (void)y;
   (void)w;
   (void)h;
   /* D3D12 copies a depth-stencil image whole or not at all */
   if (!dst || !src || dst->width != src->width || dst->height != src->height
         || dst->format != src->format)
      return;
   d3d12_image_state(dx12.list, src, D3D12_RESOURCE_STATE_COPY_SOURCE);
   d3d12_image_state(dx12.list, dst, D3D12_RESOURCE_STATE_COPY_DEST);
   ID3D12GraphicsCommandList_CopyResource(dx12.list, dst->resource, src->resource);
   dx12_bind_views();
}

/*
================
d3d12_set_composite
================
*/
void d3d12_set_composite(enum vkb_program program, const float parms[4][4], unsigned lut)
{
   dx12_targets.compositeProgram = (unsigned char)program;
   if (parms)
      memcpy(dx12_targets.compositeParms, parms, sizeof(dx12_targets.compositeParms));
   else
      memset(dx12_targets.compositeParms, 0, sizeof(dx12_targets.compositeParms));
   dx12_targets.compositeLut = lut;
}

/*
================
d3d12_set_capture_sink
d3d12_capture

The objective screenshots the game asks for in play.  Not written yet: a
capture is refused, and the engine side sees the refusal, rather than
handed back a black image.
================
*/
void d3d12_set_capture_sink(vkb_capture_sink_t sink)
{
   dx12_targets.sink = sink;
}

int d3d12_capture(int x, int y, int w, int h, const char *name)
{
   (void)x;
   (void)y;
   (void)w;
   (void)h;
   (void)name;
   return 0;
}

/*
================
d3d12_targets_init
d3d12_targets_shutdown
================
*/
int d3d12_targets_init(void)
{
   memset(&dx12_targets, 0, sizeof(dx12_targets));
   return 1;
}

void d3d12_targets_shutdown(void)
{
   memset(&dx12_targets, 0, sizeof(dx12_targets));
}
