/*
 * metal_image: textures, the targets a frame draws into, the samplers they
 * are read through, and the way texels reach the GPU.
 *
 * An image is named to the engine by a small integer, as on every backend.
 * Id 0 is no image.
 *
 * A texture is the GPU's own memory.  Its texels are written into a
 * staging buffer the CPU and the GPU share - with the three formats Metal
 * cannot read as the engine means them widened on the way - and copied
 * from there by a command buffer of the uploads' own, committed on the
 * frontend's queue ahead of whatever draws with the texture.  Nothing
 * waits for it: a staging buffer is written again once the command buffer
 * that read it says it has completed, and until then another is taken.
 *
 * Two threads come here: the one that runs the core, and the render thread
 * while it records a frame (a cinematic's next picture).  Each stages and
 * commits its own uploads, and a slot of either table is claimed with an
 * atomic, so nothing is locked.  What the main thread lets go of while a
 * frame is being recorded is kept until the handoff, where the render
 * thread is idle.
 *
 * C89.
 */
#ifdef HAVE_METAL_RENDERER

#include <string.h>

#include "metal_internal.h"
#include "../vk/vk_thread.h"

#define MTL_ANISO_STEPS 5            /* 1, 2, 4, 8, 16 */
#define MTL_STAGE_BYTES (8u * 1024u * 1024u)
#define MTL_MAX_STAGES  64
#define MTL_UPLOADS     256          /* copies in one command buffer */
#define MTL_GRAVES      256

typedef struct mtl_stage
{
   id                 buffer;
   unsigned char     *map;
   unsigned           size;
   unsigned           used;
   id                 flown;      /* the command buffer that read it last, kept */
   retro_atomic_int_t taken;      /* a side is filling it */
} mtl_stage_t;

typedef struct mtl_upload
{
   id       tex;                  /* kept until the copy is committed */
   unsigned offset;
   unsigned pitch;
   unsigned rows;                 /* of texels, or of blocks */
   unsigned width;
   unsigned height;
   unsigned level;
   unsigned face;
} mtl_upload_t;

typedef struct mtl_upload_side
{
   mtl_upload_t uploads[MTL_UPLOADS];
   unsigned     count;
   int          stage;            /* the staging buffer being filled, or -1 */
} mtl_upload_side_t;

static mtl_image_t       mtl_images[MTL_MAX_IMAGES];
static id                mtl_samplers[VKB_FILTER_COUNT][4][MTL_ANISO_STEPS];
static mtl_stage_t       mtl_stages[MTL_MAX_STAGES];
static mtl_upload_side_t mtl_upload_sides[MTL_SIDES];
static unsigned          mtl_graves[MTL_GRAVES];
static unsigned          mtl_grave_count;
static id                mtl_none[2];            /* 2D, cube */

mtl_image_t *metal_image_get(unsigned image)
{
   if (!image || image >= MTL_MAX_IMAGES || !mtl_images[image].live)
      return NULL;
   return &mtl_images[image];
}

id metal_image_none(int cube)
{
   return mtl_none[cube != 0];
}

id metal_sampler_none(void)
{
   return mtl_samplers[VKB_FILTER_NEAREST][VKB_WRAP_CLAMP][0];
}

/*
================
mtl_image_slot

A free slot, claimed.  The two sides look from opposite ends of the table,
so they seldom meet; where they do, the atomic says whose it is.  Slot 0 is
never handed out.
================
*/
static unsigned mtl_image_slot(void)
{
   unsigned i;

   if (metal_side() == MTL_SIDE_RENDER)
   {
      for (i = MTL_MAX_IMAGES - 1; i >= 1; i--)
      {
         if (     !retro_atomic_load_relaxed_int(&mtl_images[i].taken)
               && !(retro_atomic_fetch_or_int(&mtl_images[i].taken, 1) & 1))
            return i;
      }
      return 0;
   }
   for (i = 1; i < MTL_MAX_IMAGES; i++)
   {
      if (     !retro_atomic_load_relaxed_int(&mtl_images[i].taken)
            && !(retro_atomic_fetch_or_int(&mtl_images[i].taken, 1) & 1))
         return i;
   }
   return 0;
}

static void mtl_image_slot_free(mtl_image_t *im)
{
   im->live    = 0;
   im->tex     = NULL;
   im->sampler = NULL;
   retro_atomic_store_release_int(&im->taken, 0);
}

static int mtl_image_levels(unsigned width, unsigned height, int levels)
{
   int n;

   if (levels > 0)
      return levels;
   n = 1;
   while (width > 1 || height > 1)
   {
      if (width > 1)
         width >>= 1;
      if (height > 1)
         height >>= 1;
      n++;
   }
   return n;
}

/*
================
mtl_sampler

The sampler for a filter, a wrap and an anisotropy.  All of them are made
when the backend comes up, so this is a look in a table from either
thread.
================
*/
static id mtl_sampler(enum vkb_filter filter, enum vkb_wrap wrap, int anisotropy, int mips)
{
   int f = (int)filter, a = 0;

   if ((unsigned)filter >= VKB_FILTER_COUNT || (unsigned)wrap > VKB_WRAP_CLAMP_TO_ZERO_ALPHA)
      return NULL;
   /* the level asked for, to the power of two below it; it means
    * something only with a mip chain to choose from */
   if (anisotropy > 1 && mips)
   {
      while (a < MTL_ANISO_STEPS - 1 && (2 << a) <= anisotropy)
         a++;
   }
   if (!mips && (filter == VKB_FILTER_LINEAR || filter == VKB_FILTER_LINEAR_MIP_NEAREST))
      f = VKB_FILTER_LINEAR_NOMIP;
   return mtl_samplers[f][wrap][a];
}

static int mtl_samplers_make(void)
{
   int f, w, a;

   for (f = 0; f < VKB_FILTER_COUNT; f++)
   {
      for (w = 0; w < 4; w++)
      {
         for (a = 0; a < MTL_ANISO_STEPS; a++)
         {
            id desc = metal_new("MTLSamplerDescriptor");
            const mtl_uint minMag = f == VKB_FILTER_NEAREST ? MTL_FILTER_NEAREST : MTL_FILTER_LINEAR;
            mtl_uint address;

            if (!desc)
               return 0;
            metal_set_uint(desc, "setMinFilter:", minMag);
            metal_set_uint(desc, "setMagFilter:", minMag);
            /* LINEAR_NOMIP reads level 0 alone; the others the chain */
            metal_set_uint(desc, "setMipFilter:",
                  f == VKB_FILTER_LINEAR_NOMIP ? MTL_MIP_NONE
                  : f == VKB_FILTER_LINEAR ? MTL_MIP_LINEAR : MTL_MIP_NEAREST);
            if (w == VKB_WRAP_REPEAT)
               address = MTL_ADDRESS_REPEAT;
            else if (w == VKB_WRAP_CLAMP)
               address = MTL_ADDRESS_CLAMP;
            else if (mtl.hasBorder)
            {
               /* CLAMP_TO_ZERO is a black border with opaque alpha; the
                * alpha variant is black all through */
               address = MTL_ADDRESS_CLAMP_BORDER;
               metal_set_uint(desc, "setBorderColor:", w == VKB_WRAP_CLAMP_TO_ZERO
                     ? MTL_BORDER_OPAQUE_BLACK : MTL_BORDER_TRANSPARENT);
            }
            else if (w == VKB_WRAP_CLAMP_TO_ZERO)
               /* No border colour to set: iOS and tvOS, and macOS 10.11.
                * The engine has written the border into the image's own
                * edge - black, opaque (R_SetBorderTexels) - so the edge
                * is clamped to, which is what its GL renderers do on
                * every system.  Metal's own clamp to zero would have the
                * colour right and the alpha nought. */
               address = MTL_ADDRESS_CLAMP;
            else
               /* and nought all through is what Metal's clamp to zero
                * gives an image with an alpha channel */
               address = MTL_ADDRESS_CLAMP_ZERO;
            metal_set_uint(desc, "setSAddressMode:", address);
            metal_set_uint(desc, "setTAddressMode:", address);
            metal_set_uint(desc, "setRAddressMode:", address);
            if (a)
               metal_set_uint(desc, "setMaxAnisotropy:", (mtl_uint)1 << a);
            mtl_samplers[f][w][a] = metal_send_id(mtl.device, "newSamplerStateWithDescriptor:", desc);
            metal_release(&desc);
            if (!mtl_samplers[f][w][a])
               return 0;
         }
      }
   }
   return 1;
}

/*
================
mtl_texture_new
================
*/
static id mtl_texture_new(mtl_uint format, unsigned width, unsigned height, int levels,
      int cube, mtl_uint usage)
{
   id tex;
   id desc = metal_new("MTLTextureDescriptor");

   if (!desc)
      return NULL;
   metal_set_uint(desc, "setTextureType:", cube ? MTL_TEXTURE_CUBE : MTL_TEXTURE_2D);
   metal_set_uint(desc, "setPixelFormat:", format);
   metal_set_uint(desc, "setWidth:", width);
   metal_set_uint(desc, "setHeight:", height);
   metal_set_uint(desc, "setMipmapLevelCount:", (mtl_uint)levels);
   metal_set_uint(desc, "setStorageMode:", MTL_STORAGE_PRIVATE);
   metal_set_uint(desc, "setUsage:", usage);
   tex = metal_send_id(mtl.device, "newTextureWithDescriptor:", desc);
   metal_release(&desc);
   return tex;
}

/*
================
metal_image_create
================
*/
unsigned metal_image_create(unsigned width, unsigned height, int levels, int cube,
      enum vkb_format format, enum vkb_filter filter, enum vkb_wrap wrap, int anisotropy)
{
   const mtl_format_t *fmt = metal_format(format);
   mtl_image_t *im;
   unsigned slot;
   id tex;

   if (!mtl.device || !width || !height || (unsigned)format >= VKB_FORMAT_COUNT)
      return 0;
   if (fmt->block && !mtl.hasBC)
      return 0;
   levels = mtl_image_levels(width, height, levels);
   tex    = mtl_texture_new(fmt->format, width, height, levels, cube, MTL_USAGE_SHADER_READ);
   if (!tex)
      return 0;
   slot = mtl_image_slot();
   if (!slot)
   {
      metal_release(&tex);
      return 0;
   }
   im          = &mtl_images[slot];
   im->tex     = tex;
   im->sampler = mtl_sampler(filter, wrap, anisotropy, levels > 1);
   im->width   = width;
   im->height  = height;
   im->levels  = levels;
   im->cube    = (unsigned char)(cube != 0);
   im->format  = (unsigned char)format;
   im->target  = 0;
   im->live    = 1;
   return slot;
}

/*
================
metal_image_create_target

A texture the frame draws into or copies into: _currentRender and
_currentDepth, the post chain's targets, the scene image, the frame images.
================
*/
unsigned metal_image_create_target(unsigned width, unsigned height, enum vkb_format format)
{
   const mtl_format_t *fmt = metal_format(format);
   mtl_image_t *im;
   unsigned slot;
   id tex;

   if (!mtl.device || !width || !height || (unsigned)format >= VKB_FORMAT_COUNT || fmt->block)
      return 0;
   tex = mtl_texture_new(fmt->format, width, height, 1, 0,
         MTL_USAGE_SHADER_READ | MTL_USAGE_RENDER_TARGET);
   if (!tex)
      return 0;
   slot = mtl_image_slot();
   if (!slot)
   {
      metal_release(&tex);
      return 0;
   }
   im          = &mtl_images[slot];
   im->tex     = tex;
   /* read whole and clamped by the post passes; a depth is not filtered,
    * which not every GPU could do */
   im->sampler = mtl_sampler(format == VKB_FORMAT_DEPTH ? VKB_FILTER_NEAREST
         : VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0, 0);
   im->width   = width;
   im->height  = height;
   im->levels  = 1;
   im->cube    = 0;
   im->format  = (unsigned char)format;
   im->target  = 1;
   im->live    = 1;
   return slot;
}

/*
================
metal_image_destroy

A command buffer keeps the textures it was told of, so one that is in
flight is no reason to wait.  But the render thread may be between finding
an image and telling its command buffer of it: what the main thread lets
go of meanwhile is kept until the handoff.
================
*/
void metal_image_destroy(unsigned image)
{
   mtl_image_t *im = metal_image_get(image);
   id tex;

   if (!im)
      return;
   tex = im->tex;
   if (metal_side() == MTL_SIDE_MAIN && vkt_busy() && mtl_grave_count < MTL_GRAVES)
   {
      /* the slot stays taken, and the image there to be drawn with */
      mtl_graves[mtl_grave_count++] = image;
      return;
   }
   mtl_image_slot_free(im);
   metal_release(&tex);
}

void metal_image_filter(unsigned image, enum vkb_filter filter, enum vkb_wrap wrap,
      int anisotropy)
{
   mtl_image_t *im = metal_image_get(image);
   id sampler;

   if (!im)
      return;
   sampler = mtl_sampler(filter, wrap, anisotropy, im->levels > 1);
   if (sampler)
      im->sampler = sampler;
}

/*
================
mtl_expand_row

One row of a format stored wider than the engine hands it over, as the
Vulkan backend's view swizzle shows the same texels to a shader: A8 as
(1, 1, 1, a), I16 as (i, i, i, i), LA16 as (l, l, l, a).
================
*/
static void mtl_expand_row(unsigned char *dst, const unsigned char *src, unsigned width, int expand)
{
   unsigned x;

   switch (expand)
   {
      case MTL_EXPAND_A8:
         for (x = 0; x < width; x++, dst += 4)
         {
            dst[0] = dst[1] = dst[2] = 255;
            dst[3] = src[x];
         }
         break;
      case MTL_EXPAND_I16:
         for (x = 0; x < width; x++, dst += 8, src += 2)
         {
            dst[0] = dst[2] = dst[4] = dst[6] = src[0];
            dst[1] = dst[3] = dst[5] = dst[7] = src[1];
         }
         break;
      case MTL_EXPAND_LA16:
         for (x = 0; x < width; x++, dst += 8, src += 4)
         {
            dst[0] = dst[2] = dst[4] = src[0];
            dst[1] = dst[3] = dst[5] = src[1];
            dst[6] = src[2];
            dst[7] = src[3];
         }
         break;
      default:
         break;
   }
}

/*
================
metal_uploads_flush

The calling side's staged uploads, as a command buffer of blits committed
on the frontend's queue: it runs before everything committed after it, so
before the draws of the frame being recorded and of every one to come.
The staging buffer is the GPU's to read until that command buffer has
completed.
================
*/
void metal_uploads_flush(void)
{
   mtl_upload_side_t *side = &mtl_upload_sides[metal_side()];
   mtl_stage_t *stage;
   id pool, cmd, blit;
   unsigned i;

   if (!side->count || side->stage < 0)
      return;
   stage = &mtl_stages[side->stage];
   pool  = metal_pool_new();
   cmd   = metal_send(mtl.queue, "commandBuffer");
   blit  = cmd ? metal_send(cmd, "blitCommandEncoder") : NULL;
   for (i = 0; i < side->count; i++)
   {
      mtl_upload_t *u = &side->uploads[i];

      if (blit)
      {
         mtl_origin_t at;
         mtl_size_t size;

         at.x = at.y = at.z = 0;
         size.width  = u->width;
         size.height = u->height;
         size.depth  = 1;
         MTL_CALL(void, (id, SEL, id, mtl_uint, mtl_uint, mtl_uint, mtl_size_t, id,
               mtl_uint, mtl_uint, mtl_origin_t))(blit,
               MTL_SEL("copyFromBuffer:sourceOffset:sourceBytesPerRow:"
                  "sourceBytesPerImage:sourceSize:toTexture:destinationSlice:"
                  "destinationLevel:destinationOrigin:"),
               stage->buffer, (mtl_uint)u->offset, (mtl_uint)u->pitch,
               (mtl_uint)u->pitch * u->rows, size, u->tex, (mtl_uint)u->face,
               (mtl_uint)u->level, at);
      }
      metal_release(&u->tex);
   }
   side->count = 0;
   side->stage = -1;
   if (blit)
   {
      metal_send(blit, "endEncoding");
      metal_send(cmd, "commit");
      stage->flown = metal_retain(cmd);
   }
   stage->used = 0;
   retro_atomic_store_release_int(&stage->taken, 0);
   metal_pool_drain(pool);
}

/*
================
mtl_stage_alloc

Room in the side's staging buffer.  A full one goes to the queue with the
uploads it holds, and another is taken: one the GPU has finished with, or
a new one - which is a load, where memory is made; in play a cinematic's
pictures go round the few there are.
================
*/
static unsigned char *mtl_stage_alloc(mtl_upload_side_t *side, unsigned bytes, unsigned *offset)
{
   mtl_stage_t *stage = side->stage >= 0 ? &mtl_stages[side->stage] : NULL;
   unsigned i;

   bytes = (bytes + 15u) & ~15u;
   if (stage && (stage->used + bytes > stage->size || side->count == MTL_UPLOADS))
   {
      metal_uploads_flush();
      stage = NULL;
   }
   for (i = 0; i < MTL_MAX_STAGES && !stage; i++)
   {
      mtl_stage_t *s = &mtl_stages[i];

      if (     retro_atomic_load_relaxed_int(&s->taken)
            || (retro_atomic_fetch_or_int(&s->taken, 1) & 1))
         continue;
      /* this side's now; whether it will do is looked at */
      if (s->flown && metal_completed(s->flown))
         metal_release(&s->flown);
      if (!s->flown && !s->buffer)
      {
         s->size   = bytes > MTL_STAGE_BYTES ? bytes : MTL_STAGE_BYTES;
         s->buffer = metal_buffer_new(s->size, MTL_STORAGE_SHARED);
         s->map    = s->buffer ? (unsigned char *)metal_send(s->buffer, "contents") : NULL;
         if (!s->map)
            metal_release(&s->buffer);
      }
      if (s->flown || !s->buffer || s->size < bytes)
      {
         retro_atomic_store_release_int(&s->taken, 0);
         continue;
      }
      s->used     = 0;
      side->stage = (int)i;
      stage       = s;
   }
   if (!stage)
      return NULL;
   *offset      = stage->used;
   stage->used += bytes;
   return stage->map + *offset;
}

/*
================
metal_image_upload
================
*/
int metal_image_upload(unsigned image, int level, int face, const void *data, size_t bytes)
{
   mtl_image_t *im = metal_image_get(image);
   mtl_upload_side_t *side = &mtl_upload_sides[metal_side()];
   const mtl_format_t *fmt;
   const unsigned char *src = (const unsigned char *)data;
   unsigned char *dst;
   mtl_upload_t *u;
   unsigned width, height, rows, cols, srcPitch, dstPitch, offset = 0, y;
   int i;

   if (!im || !data || !bytes || level < 0 || level >= im->levels)
      return 0;
   if (face < 0 || face >= (im->cube ? 6 : 1))
      return 0;
   fmt    = metal_format((enum vkb_format)im->format);
   width  = im->width;
   height = im->height;
   for (i = 0; i < level; i++)
   {
      if (width > 1)
         width >>= 1;
      if (height > 1)
         height >>= 1;
   }
   cols     = fmt->block ? (width + 3) / 4 : width;
   rows     = fmt->block ? (height + 3) / 4 : height;
   srcPitch = cols * fmt->srcBytes;
   dstPitch = cols * fmt->texelBytes;
   if ((size_t)srcPitch * rows > bytes)
      return 0;

   dst = mtl_stage_alloc(side, dstPitch * rows, &offset);
   if (!dst)
   {
      mtl.uploadSpills++;
      return 0;
   }
   if (fmt->expand == MTL_EXPAND_NONE)
      memcpy(dst, src, (size_t)dstPitch * rows);
   else
   {
      for (y = 0; y < rows; y++)
         mtl_expand_row(dst + (size_t)y * dstPitch, src + (size_t)y * srcPitch, width, fmt->expand);
   }

   u         = &side->uploads[side->count++];
   u->tex    = metal_retain(im->tex);
   u->offset = offset;
   u->pitch  = dstPitch;
   u->rows   = rows;
   u->width  = width;
   u->height = height;
   u->level  = (unsigned)level;
   u->face   = (unsigned)face;
   return 1;
}

/*
================
metal_images_handoff

On the main thread, with the render thread idle: the images that were let
go of while it recorded, and the main thread's uploads, which the frame
about to be recorded draws with.
================
*/
void metal_images_handoff(void)
{
   unsigned i;

   for (i = 0; i < mtl_grave_count; i++)
   {
      mtl_image_t *im = &mtl_images[mtl_graves[i]];
      id tex = im->tex;

      mtl_image_slot_free(im);
      metal_release(&tex);
   }
   mtl_grave_count = 0;
   metal_uploads_flush();
}

/*
================
metal_images_init
metal_images_shutdown
================
*/
static id mtl_none_make(int cube)
{
   static const unsigned char black[4] = { 0, 0, 0, 255 };
   id tex = mtl_texture_new(MTL_FORMAT_RGBA8, 1, 1, 1, cube, MTL_USAGE_SHADER_READ);
   mtl_upload_side_t *side = &mtl_upload_sides[MTL_SIDE_MAIN];
   int face;

   for (face = 0; tex && face < (cube ? 6 : 1); face++)
   {
      unsigned offset = 0;
      unsigned char *dst = mtl_stage_alloc(side, 4, &offset);
      mtl_upload_t *u;

      if (!dst)
         break;
      memcpy(dst, black, 4);
      u         = &side->uploads[side->count++];
      u->tex    = metal_retain(tex);
      u->offset = offset;
      u->pitch  = 4;
      u->rows   = 1;
      u->width  = 1;
      u->height = 1;
      u->level  = 0;
      u->face   = (unsigned)face;
   }
   return tex;
}

int metal_images_init(void)
{
   unsigned i;

   memset(mtl_images, 0, sizeof(mtl_images));
   memset(mtl_samplers, 0, sizeof(mtl_samplers));
   memset(mtl_stages, 0, sizeof(mtl_stages));
   memset(mtl_upload_sides, 0, sizeof(mtl_upload_sides));
   memset(mtl_graves, 0, sizeof(mtl_graves));
   mtl_grave_count = 0;
   for (i = 0; i < MTL_SIDES; i++)
      mtl_upload_sides[i].stage = -1;
   if (!mtl_samplers_make())
      return 0;
   /* what a unit with no image of the engine's is given */
   mtl_none[0] = mtl_none_make(0);
   mtl_none[1] = mtl_none_make(1);
   if (!mtl_none[0] || !mtl_none[1])
      return 0;
   metal_uploads_flush();
   return 1;
}

void metal_images_shutdown(void)
{
   unsigned i, s;
   int f, w, a;

   for (s = 0; s < MTL_SIDES; s++)
   {
      for (i = 0; i < mtl_upload_sides[s].count; i++)
         metal_release(&mtl_upload_sides[s].uploads[i].tex);
   }
   for (i = 1; i < MTL_MAX_IMAGES; i++)
      metal_release(&mtl_images[i].tex);
   metal_release(&mtl_none[0]);
   metal_release(&mtl_none[1]);
   for (i = 0; i < MTL_MAX_STAGES; i++)
   {
      metal_release(&mtl_stages[i].flown);
      metal_release(&mtl_stages[i].buffer);
   }
   for (f = 0; f < VKB_FILTER_COUNT; f++)
      for (w = 0; w < 4; w++)
         for (a = 0; a < MTL_ANISO_STEPS; a++)
            metal_release(&mtl_samplers[f][w][a]);
   memset(mtl_images, 0, sizeof(mtl_images));
   memset(mtl_stages, 0, sizeof(mtl_stages));
   memset(mtl_upload_sides, 0, sizeof(mtl_upload_sides));
   mtl_grave_count = 0;
}

#endif /* HAVE_METAL_RENDERER */
