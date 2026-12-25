/*
 * metal_host: the Metal backend draws what the Vulkan one draws.
 *
 * No game and no Mac: the frames are this file's own, made of random
 * draws through the functions the engine draws with (vk_backend.h), the
 * same ones for both backends.  Vulkan runs on lavapipe; Metal on mtlsim,
 * the stand-in that holds the backend to Metal's rules and runs the AIR
 * the core carries as this machine's code (mtlsim.h).  Each frame is taken
 * off the GPU by the backend's own capture and compared.  It is
 * tools/deko3d_host's test, for this renderer.
 *
 *   metal_host [frames=N] [seed=N] [only=N] [from=N] [to=N] [draws=N] [ppm=prefix] [lag=N] [bc=0]
 *              [save=dir]
 *   metal_host_mac against=dir [frames=N] ...            (make check-mac, on a Mac)
 *
 * Exits 0; 1 where a rule was broken; 4 where the pictures differ and
 * nothing else is wrong; 77, on a Mac, where there is no Metal device.
 *
 * First comes a frame for every program there is, three times over, with
 * one draw in it: a difference there has a name.  Then frames of many
 * draws: into the frame image, into a scene image of another size and
 * format with a chain of post passes after it, and with the display
 * transform in place.
 *
 * What only this renderer has to get right is looked at as well:
 *
 *   - every other frame warms each draw's states before it draws, as the
 *     engine does, and none may then be made at the draw;
 *   - the texture the frontend is handed is the frame that was captured,
 *     with nothing copied in between;
 *   - the GPU is `lag` command buffers behind the core, which never waits
 *     for it: a ring is written again only when its frame is done;
 *   - nothing of Metal's is left alive after the backend is shut down.
 *
 * The shadow volumes are the engine's own here, as they are with every
 * backend that builds none on the GPU.  Block compressed textures are BC1
 * to BC3 (the stand-in decodes no BC7), and no sampler is anisotropic: the
 * two software renderers do not filter that alike.  MTLSIM_OLD=1 is a
 * system of macOS 10.11; bc=0 one with no block compression.
 *
 * VK_ICD_FILENAMES picks lavapipe.
 *
 * What this cannot show is whether Apple's Metal takes the AIR, and draws
 * the same with it.  Built with HOST_MAC there is no Vulkan and no
 * stand-in: the same frames are drawn on Metal itself, on the system's
 * device, and held against the pictures the stand-in drew on Linux
 * (save=dir there, against=dir here).  The limits are the stand-in's, set
 * against lavapipe: a GPU filters its own way, so pictures that differ
 * there are looked at before they are called wrong.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#ifndef HOST_MAC
#include <vulkan/vulkan.h>
#endif

#include "libretro.h"
#ifndef HOST_MAC
#include "libretro_vulkan.h"
#include "mtlsim.h"
#else
#include <objc/message.h>
#include <objc/runtime.h>
extern id MTLCreateSystemDefaultDevice(void);
#endif
#include "libretro_metal.h"
#include "framework/workpool.h"
#include "renderer/native_dispatch.h"
#include "renderer/vk/vk_backend.h"
#include "renderer/vk/vk_hdr_block.h"
#include "renderer/metal/metal_backend.h"

void objc_msgSend(void);
/* through a pointer, as the backend sends its own */
static void (*volatile send)(void) = objc_msgSend;

#define W 640
#define H 480
#define SCENE_W 800
#define SCENE_H 600
#define SOLO 3                       /* frames with one draw, a program */
#define MAX_PICTURES 1024
#define TEXTURES 16
#define BATCH 30                     /* frames before the renderer is started anew */
#define CUBES 3
#define LIMIT 100.0                  /* pixels in 10000 that may be off, or squares of them */
#define LIMIT_MANY 1500.0             /* pixels, where many draws lie over one another */

/* idDrawVert */
typedef struct { float xyz[3], st[2], normal[3], tangent[2][3]; unsigned char color[4]; } vert_t;

typedef struct { unsigned w, h, bytes; unsigned char *px; } picture_t;
static picture_t pictures[2][MAX_PICTURES];
static int side;                     /* 0 Vulkan, 1 Metal */
static int failures;
static int with_bc = 1;
static unsigned lag;
static int ahead;                    /* the work pool makes what is warmed */
static unsigned most_draws = ~0u;

/* the engine's state bits: tr_local.h */
#define GLS_DEPTHMASK        0x00000100u
#define GLS_REDMASK          0x00000200u
#define GLS_DEPTHFUNC_ALWAYS 0x00010000u
#define GLS_DEPTHFUNC_EQUAL  0x00020000u

/* --- what the backends want of the core --------------------------------- */

uint32_t encoding_crc32(uint32_t crc, const uint8_t *p, size_t n) { (void)p; (void)n; return crc; }
bool filestream_exists(const char *path) { (void)path; return false; }
int64_t filestream_read_file(const char *path, void **buf, int64_t *len) { (void)path; (void)buf; (void)len; return 0; }
bool filestream_write_file(const char *path, const void *p, int64_t n) { (void)path; (void)p; (void)n; return false; }
/* --- numbers ------------------------------------------------------------ */

static uint32_t rng;
static unsigned rnd(unsigned n)
{
   rng ^= rng << 13;
   rng ^= rng >> 17;
   rng ^= rng << 5;
   return (rng >> 4) % n;
}
static float rndf(float a, float b) { return a + (b - a) * (float)rnd(65536) / 65536.0f; }

static unsigned sync_index;

#ifdef HOST_MAC
/* --- on a Mac: Metal itself, and no Vulkan ------------------------------- */

/* What the stand-in counts and Metal does not say.  Metal's own API
 * validation (MTL_DEBUG_LAYER=1) stops the host where the stand-in would
 * have counted an error. */
static unsigned mtlsim_draws, mtlsim_passes, mtlsim_loads, mtlsim_errors;
static unsigned mtlsim_alive(void) { return 2; }
static int device;
#define vkDeviceWaitIdle(d) ((void)(d))
static void vk_show(void) { }

/* The GPU is as late as it is.  The host has no display to wait for, so
 * it waits here, as a frontend does for a frame it has no room to queue:
 * a command buffer behind everything the core has committed.  This is the
 * host's wait; the core has none. */
static void mtlsim_advance(id queue, unsigned frames_late)
{
   id pool = ((id (*)(id, SEL))send)((id)objc_getClass("NSAutoreleasePool"), sel_registerName("new"));
   id cb   = ((id (*)(id, SEL))send)(queue, sel_registerName("commandBuffer"));
   (void)frames_late;
   ((void (*)(id, SEL))send)(cb, sel_registerName("commit"));
   ((void (*)(id, SEL))send)(cb, sel_registerName("waitUntilCompleted"));
   ((void (*)(id, SEL))send)(pool, sel_registerName("drain"));
}
#else
/* --- Vulkan ------------------------------------------------------------- */

static VkInstance instance;
static VkPhysicalDevice gpu;
static VkDevice device;
static struct retro_hw_render_interface_vulkan vk;

static VkInstance make_instance(void *opaque, const VkInstanceCreateInfo *info)
{
   VkInstance i = VK_NULL_HANDLE;
   (void)opaque;
   return vkCreateInstance(info, NULL, &i) == VK_SUCCESS ? i : VK_NULL_HANDLE;
}
static VkDevice make_device(VkPhysicalDevice phys, void *opaque, const VkDeviceCreateInfo *info)
{
   VkDevice d = VK_NULL_HANDLE;
   (void)opaque;
   return vkCreateDevice(phys, info, NULL, &d) == VK_SUCCESS ? d : VK_NULL_HANDLE;
}
static VkSemaphore handed[8];
static uint32_t num_handed;
static void vk_set_image(void *h, const struct retro_vulkan_image *i, uint32_t n, const VkSemaphore *s, uint32_t q)
{
   (void)h; (void)i; (void)q;
   num_handed = n < 8 ? n : 8;
   if (num_handed)
      memcpy(handed, s, num_handed * sizeof(*s));
}
/* a frontend's frame, as far as the core's semaphores go */
static void vk_show(void)
{
   VkPipelineStageFlags at[8];
   VkSubmitInfo si;
   unsigned i;
   if (!num_handed)
      return;
   for (i = 0; i < 8; i++)
      at[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
   memset(&si, 0, sizeof(si));
   si.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
   si.waitSemaphoreCount = num_handed;
   si.pWaitSemaphores    = handed;
   si.pWaitDstStageMask  = at;
   vkQueueSubmit(vk.queue, 1, &si, VK_NULL_HANDLE);
   num_handed = 0;
}
static uint32_t get_sync_index(void *h) { (void)h; return sync_index; }
static uint32_t get_sync_index_mask(void *h) { (void)h; return 7; }
static void vk_set_command_buffers(void *h, uint32_t n, const VkCommandBuffer *c) { (void)h; (void)n; (void)c; }
static void vk_nothing(void *h) { (void)h; }
static void vk_set_signal(void *h, VkSemaphore s) { (void)h; (void)s; }

static int vk_start(void)
{
   const struct retro_hw_render_context_negotiation_interface_vulkan *n = vkb_negotiation();
   struct retro_vulkan_context ctx;
   uint32_t count = 1;
   memset(&ctx, 0, sizeof(ctx));
   instance = n->create_instance(vkGetInstanceProcAddr, n->get_application_info(), make_instance, NULL);
   if (!instance || vkEnumeratePhysicalDevices(instance, &count, &gpu) < 0 || !count
         || !n->create_device2(&ctx, instance, gpu, VK_NULL_HANDLE, vkGetInstanceProcAddr, make_device, NULL))
      return 0;
   device                    = ctx.device;
   vk.interface_type         = RETRO_HW_RENDER_INTERFACE_VULKAN;
   vk.interface_version      = RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION;
   vk.instance               = instance;
   vk.gpu                    = ctx.gpu ? ctx.gpu : gpu;
   vk.device                 = device;
   vk.get_device_proc_addr   = vkGetDeviceProcAddr;
   vk.get_instance_proc_addr = vkGetInstanceProcAddr;
   vk.queue                  = ctx.queue;
   vk.queue_index            = ctx.queue_family_index;
   vk.set_image              = vk_set_image;
   vk.get_sync_index         = get_sync_index;
   vk.get_sync_index_mask    = get_sync_index_mask;
   vk.set_command_buffers    = vk_set_command_buffers;
   vk.wait_sync_index        = vk_nothing;
   vk.lock_queue             = vk_nothing;
   vk.unlock_queue           = vk_nothing;
   vk.set_signal_semaphore   = vk_set_signal;
   return vkb_init(&vk, W, H);
}

#endif /* HOST_MAC */

/* --- Metal -------------------------------------------------------------- */

static struct retro_hw_render_interface_metal mtl;
static id mtl_device, mtl_queue;
static void *shown;                  /* the texture the frontend has */
static unsigned shown_count, set_from_outside;
static int in_present;

static void mtl_set_texture(void *h, void *texture)
{
   (void)h;
   shown = texture;
   if (texture)
      shown_count++;
   /* the interface is the main thread's, at the present and at shutdown */
   if (texture && !in_present)
      set_from_outside++;
}
static unsigned mtl_get_sync_index(void *h) { (void)h; return sync_index; }
static unsigned mtl_get_sync_index_mask(void *h) { (void)h; return 7; }
static void mtl_wait_sync_index(void *h) { (void)h; }
static void mtl_log(const char *text) { fputs(text, stdout); }

static int mtl_start(void)
{
   if (!mtl_device)
   {
      mtl_device = MTLCreateSystemDefaultDevice();
      mtl_queue  = ((id (*)(id, SEL))send)(mtl_device, sel_registerName("newCommandQueue"));
   }
   mtl.interface_type      = RETRO_HW_RENDER_INTERFACE_METAL;
   mtl.interface_version   = RETRO_HW_RENDER_INTERFACE_METAL_VERSION;
   mtl.device              = mtl_device;
   mtl.command_queue       = mtl_queue;
   mtl.set_texture         = mtl_set_texture;
   mtl.get_sync_index      = mtl_get_sync_index;
   mtl.get_sync_index_mask = mtl_get_sync_index_mask;
   mtl.wait_sync_index     = mtl_wait_sync_index;
   metal_set_log(mtl_log);
   return mtl_device && mtl_queue && metal_start(&mtl, W, H);
}

/* --- pictures ----------------------------------------------------------- */

static void sink(const unsigned char *px, unsigned w, unsigned h, enum vkb_format format, const char *name)
{
   picture_t *p = &pictures[side][atoi(name)];
   unsigned bytes = format == VKB_FORMAT_RGBA16F ? 8 : 4;
   p->w     = w;
   p->h     = h;
   p->bytes = bytes;
   free(p->px);
   p->px    = (unsigned char *)malloc((size_t)w * h * bytes);
   memcpy(p->px, px, (size_t)w * h * bytes);
}

static float half(const unsigned char *p)
{
   unsigned v = p[0] | (unsigned)p[1] << 8, e = (v >> 10) & 31, m = v & 1023;
   float f = e ? (float)ldexp(1.0 + m / 1024.0, (int)e - 15) : (float)ldexp(m / 1024.0, -14);
   return v & 0x8000 ? -f : f;
}

static float channel(const picture_t *p, size_t at, unsigned c)
{
   if (p->bytes == 8)
   {
      float f = half(p->px + at * 8 + c * 2);
      return f > 1.0f ? 1.0f : f < 0.0f ? 0.0f : f;
   }
   return p->px[at * 4 + c] / 255.0f;
}

/* save=: the Metal side's pictures, as files a Mac holds its own against */
static int save_pictures(const char *dir, int frames)
{
   char path[512];
   int i, n = 0;
   for (i = 0; i < frames; i++)
   {
      const picture_t *p = &pictures[1][i];
      uint32_t head[3];
      FILE *f;
      if (!p->px)
         continue;
      sprintf(path, "%.480s/%d.pic", dir, i);
      if (!(f = fopen(path, "wb")))
         return -1;
      head[0] = p->w; head[1] = p->h; head[2] = p->bytes;
      fwrite(head, sizeof(head), 1, f);
      fwrite(p->px, (size_t)p->w * p->h * p->bytes, 1, f);
      fclose(f);
      n++;
   }
   return n;
}

/* against=: those pictures, in the place of Vulkan's */
static int load_pictures(const char *dir, int frames)
{
   char path[512];
   int i, n = 0;
   for (i = 0; i < frames; i++)
   {
      picture_t *p = &pictures[0][i];
      uint32_t head[3];
      FILE *f;
      sprintf(path, "%.480s/%d.pic", dir, i);
      if (!(f = fopen(path, "rb")))
         continue;
      if (fread(head, sizeof(head), 1, f) == 1 && head[0] && head[0] <= 4096 && head[1] && head[1] <= 4096
            && (head[2] == 4 || head[2] == 8))
      {
         const size_t size = (size_t)head[0] * head[1] * head[2];
         p->w = head[0]; p->h = head[1]; p->bytes = head[2];
         p->px = (unsigned char *)malloc(size);
         if (p->px && fread(p->px, size, 1, f) == 1)
            n++;
         else
         {
            free(p->px);
            p->px = NULL;
         }
      }
      fclose(f);
   }
   return n;
}

static void write_ppm(const char *prefix, int n, int which)
{
   char path[512];
   const picture_t *p = &pictures[which][n];
   size_t i;
   unsigned c;
   FILE *f;
   if (!p->px)
      return;
   sprintf(path, "%.400s%03d_%s.ppm", prefix, n, which ? "metal" : "vulkan");
   f = fopen(path, "wb");
   if (!f)
      return;
   fprintf(f, "P6\n%u %u\n255\n", p->w, p->h);
   for (i = 0; i < (size_t)p->w * p->h; i++)
      for (c = 0; c < 3; c++)
         fputc((int)(channel(p, i, c) * 255.0f + 0.5f), f);
   fclose(f);
}

/* pixels a channel of which is further off than a step or two of the
 * blending, in every ten thousand */
static double difference(int n)
{
   const picture_t *a = &pictures[0][n], *b = &pictures[1][n];
   size_t i, off = 0;
   unsigned c;
   if (!a->px || !b->px || a->w != b->w || a->h != b->h || a->bytes != b->bytes)
      return -1.0;
   for (i = 0; i < (size_t)a->w * a->h; i++)
      for (c = 0; c < 4; c++)
         if (fabs(channel(a, i, c) - channel(b, i, c)) > 5.0 / 255.0)
         {
            off++;
            break;
         }
   return off * 10000.0 / ((double)a->w * a->h);
}

/* The same of squares of eight by eight pixels: one is off where a quarter
 * of its pixels are and its mean is too.  Where many draws blend over one
 * another a step of rounding in one is many in the next, here and there,
 * and no two renderers round alike: that goes in a square's mean.  An edge
 * that falls a pixel to the side is a few of a square's pixels.  A draw
 * that is missing, misplaced or of another colour is neither. */
static double difference_of_squares(int n)
{
   const picture_t *a = &pictures[0][n], *b = &pictures[1][n];
   unsigned x, y, i, j, c, off = 0, squares = 0;
   if (!a->px || !b->px || a->w != b->w || a->h != b->h || a->bytes != b->bytes)
      return -1.0;
   for (y = 0; y + 8 <= a->h; y += 8)
      for (x = 0; x + 8 <= a->w; x += 8, squares++)
      {
         double sum[4] = { 0.0, 0.0, 0.0, 0.0 };
         unsigned pixels = 0;
         for (j = 0; j < 8; j++)
            for (i = 0; i < 8; i++)
            {
               const size_t at = (size_t)(y + j) * a->w + x + i;
               int far = 0;
               for (c = 0; c < 4; c++)
               {
                  const double d = channel(a, at, c) - channel(b, at, c);
                  sum[c] += d;
                  far |= fabs(d) > 5.0 / 255.0;
               }
               pixels += (unsigned)far;
            }
         for (c = 0; c < 4 && pixels >= 16; c++)
            if (fabs(sum[c]) > 64.0 * 5.0 / 255.0)
            {
               off++;
               break;
            }
      }
   return off * 10000.0 / (double)squares;
}

/* --- what is drawn with ------------------------------------------------- */

static unsigned tex[TEXTURES], cube[CUBES + 1], cur_color, cur_depth, post[2], side_color, side_depth, black;
/* _currentRender and a side target have the scene's format */
static unsigned colors[2], sides[2];
static unsigned vb, vb_at, ib, ib_at, ib16, ib16_at, sb, sb_at;
static unsigned quad_indexes, soup_first, soup_indexes;
static vert_t mesh[9 * 9 + 48 * 3];

/* what the open pass is, for warming a draw as the engine does */
static enum vkb_format pass_format;
static enum vkb_pass pass_kind;
static int warming;

static const struct { enum vkb_format format; unsigned w, h, texel; int block; } kinds[] =
{
   { VKB_FORMAT_RGBA8,   64,  64,  4, 0 }, { VKB_FORMAT_BGRA8,  32, 128,  4, 0 },
   { VKB_FORMAT_A8,      64,  32,  1, 0 }, { VKB_FORMAT_I16,    64,  64,  2, 0 },
   { VKB_FORMAT_LA16,    16,  64,  4, 0 }, { VKB_FORMAT_RGBA16, 32,  32,  8, 0 },
   { VKB_FORMAT_RGBA16F, 32,  16,  8, 0 }, { VKB_FORMAT_RGB10A2, 64, 64,  4, 0 },
   { VKB_FORMAT_BC1,     64,  64,  8, 1 }, { VKB_FORMAT_BC2,    64,  32, 16, 1 },
   { VKB_FORMAT_BC3,    128,  64, 16, 1 }
};
#define KINDS (sizeof(kinds) / sizeof(kinds[0]))
#define PLAIN_KINDS 8

/* A texel's value: waves that go up and across, each channel's from a
 * place of its own, a little noise, and something of its level's own.  A
 * flip, a slip or a level in another's place does not go unseen.  They
 * come round at the texture's edges, and a level is the one below it but
 * for its tint: where the two renderers look up a hair apart, or pick
 * their levels a little apart, the picture is all but the same. */
/* A cube's levels are tinted less: which level a reflection takes where
 * it crosses from face to face is each implementation's own. */
static float level_tint = 6.0f / 255.0f;

static float texel_value(unsigned x, unsigned y, unsigned w, unsigned h, unsigned c, int level)
{
   const float u = ((float)x + 0.5f) / (float)w, v = ((float)y + 0.5f) / (float)h;
   float f = 0.5f + 0.17f * (float)sin(6.2831853 * u + 1.3 * c + 0.4)
                  + 0.17f * (float)sin(6.2831853 * v + 0.7 * c + 1.9);
   f += (float)rnd(4) / 255.0f + (float)(level % 4) * level_tint * (c == 3 ? 0.0f : 1.0f);
   return f > 1.0f ? 1.0f : f;
}

static unsigned to_half(float f)
{
   int e;
   double m = frexp((double)f, &e);         /* an eighth to one: normal */
   return (unsigned)((e - 1 + 15) << 10) | ((unsigned)((m * 2.0 - 1.0) * 1024.0) & 1023);
}

static void texels(unsigned char *p, enum vkb_format format, unsigned w, unsigned h, int level)
{
   unsigned x, y, c;
   if (format == VKB_FORMAT_BC1 || format == VKB_FORMAT_BC2 || format == VKB_FORMAT_BC3)
   {
      /* blocks of two colours near one another, by the same slopes */
      const unsigned bytes = format == VKB_FORMAT_BC1 ? 8 : 16;
      for (y = 0; y < (h + 3) / 4; y++)
         for (x = 0; x < (w + 3) / 4; x++, p += bytes)
         {
            unsigned char *col = format == VKB_FORMAT_BC1 ? p : p + 8;
            const unsigned r = (unsigned)(texel_value(x, y, (w + 3) / 4, (h + 3) / 4, 0, level) * 31.0f);
            const unsigned g = (unsigned)(texel_value(x, y, (w + 3) / 4, (h + 3) / 4, 1, level) * 63.0f);
            const unsigned b = (unsigned)(texel_value(x, y, (w + 3) / 4, (h + 3) / 4, 2, level) * 31.0f);
            /* the first the greater: four colours, none of them clear */
            const unsigned c0 = r << 11 | g << 5 | b, c1 = (r ? r - 1 : 0) << 11 | (g > 1 ? g - 2 : 0) << 5 | (b ? b - 1 : 0);
            const unsigned hi = c0 > c1 ? c0 : c1 + 1, lo = c0 > c1 ? c1 : c1;
            col[0] = (unsigned char)hi; col[1] = (unsigned char)(hi >> 8);
            col[2] = (unsigned char)lo; col[3] = (unsigned char)(lo >> 8);
            for (c = 4; c < 8; c++)
               col[c] = (unsigned char)rnd(256);
            if (format == VKB_FORMAT_BC2)
               for (c = 0; c < 8; c++)
                  p[c] = (unsigned char)(0x99 + 0x11 * rnd(3) + (0x90 + 0x10 * rnd(3)) * 0);
            else if (format == VKB_FORMAT_BC3)
            {
               p[0] = (unsigned char)(200 - rnd(8));
               p[1] = (unsigned char)(150 + rnd(8));
               for (c = 2; c < 8; c++)
                  p[c] = (unsigned char)rnd(256);
            }
         }
      return;
   }
   for (y = 0; y < h; y++)
      for (x = 0; x < w; x++)
      {
         float v[4];
         for (c = 0; c < 4; c++)
            v[c] = texel_value(x, y, w, h, c, level);
         switch (format)
         {
            case VKB_FORMAT_A8:
               *p++ = (unsigned char)(v[3] * 255.0f);
               break;
            case VKB_FORMAT_I16:
               *p++ = (unsigned char)rnd(256);
               *p++ = (unsigned char)(v[0] * 255.0f);
               break;
            case VKB_FORMAT_LA16:
               *p++ = (unsigned char)rnd(256);
               *p++ = (unsigned char)(v[0] * 255.0f);
               *p++ = (unsigned char)rnd(256);
               *p++ = (unsigned char)(v[3] * 255.0f);
               break;
            case VKB_FORMAT_RGBA16:
               for (c = 0; c < 4; c++)
               {
                  *p++ = (unsigned char)rnd(256);
                  *p++ = (unsigned char)(v[c] * 255.0f);
               }
               break;
            case VKB_FORMAT_RGBA16F:
               for (c = 0; c < 4; c++)
               {
                  const unsigned hf = to_half(v[c] < 0.125f ? 0.125f : v[c]);
                  *p++ = (unsigned char)hf;
                  *p++ = (unsigned char)(hf >> 8);
               }
               break;
            case VKB_FORMAT_RGB10A2:
            {
               const uint32_t word = (uint32_t)(v[0] * 1023.0f) | (uint32_t)(v[1] * 1023.0f) << 10
                  | (uint32_t)(v[2] * 1023.0f) << 20 | (uint32_t)(v[3] * 3.0f + 0.5f) << 30;
               memcpy(p, &word, 4);
               p += 4;
               break;
            }
            case VKB_FORMAT_BGRA8:
               *p++ = (unsigned char)(v[2] * 255.0f);
               *p++ = (unsigned char)(v[1] * 255.0f);
               *p++ = (unsigned char)(v[0] * 255.0f);
               *p++ = (unsigned char)(v[3] * 255.0f);
               break;
            default:
               for (c = 0; c < 4; c++)
                  *p++ = (unsigned char)(v[c] * 255.0f);
               break;
         }
      }
}

static int one_level;   /* the next texture has no levels below its first */

static unsigned make_texture(unsigned kind, int is_cube, enum vkb_filter filter, enum vkb_wrap wrap)
{
   static unsigned char px[128 * 128 * 8];
   unsigned w = is_cube ? 32 : kinds[kind].w, h = is_cube ? 32 : kinds[kind].h, id;
   int level, face, levels = 1;
   level_tint = (is_cube ? 2.0f : 6.0f) / 255.0f;
   while ((w >> levels) || (h >> levels))
      levels++;
   if (is_cube && (filter == VKB_FILTER_NEAREST || one_level))
      levels = 1;
   id = vkb_image_create(w, h, levels, is_cube, kinds[kind].format, filter, wrap, 0);
   if (!id)
   {
      printf("FAILED  a texture of format %d was not made\n", (int)kinds[kind].format);
      failures++;
      return 0;
   }
   for (level = 0; level < levels; level++)
   {
      unsigned lw = w >> level ? w >> level : 1, lh = h >> level ? h >> level : 1;
      unsigned bytes = kinds[kind].block ? (lw + 3) / 4 * ((lh + 3) / 4) * kinds[kind].texel : lw * lh * kinds[kind].texel;
      for (face = 0; face < (is_cube ? 6 : 1); face++)
      {
         texels(px, kinds[kind].format, lw, lh, level + face);
         if (!vkb_image_upload(id, level, face, px, bytes))
         {
            printf("FAILED  an upload\n");
            failures++;
         }
      }
   }
   return id;
}

static void make_geometry(void)
{
   enum { GRID = 9, SOUP = 48 };
   vert_t *v = mesh;
   static float s[SOUP * 3][4];
   static unsigned idx[(GRID - 1) * (GRID - 1) * 6 + SOUP * 3];
   static unsigned short idx16[(GRID - 1) * (GRID - 1) * 6 + SOUP * 3];
   unsigned i, x, y, n = 0;
   memset(v, 0, sizeof(mesh));
   for (i = 0; i < GRID * GRID + SOUP * 3; i++)
   {
      int in_grid = i < GRID * GRID;
      float nx = rndf(-0.4f, 0.4f), ny = rndf(-0.4f, 0.4f);
      v[i].xyz[0]    = in_grid ? (float)(i % GRID) / 4.0f - 1.0f : rndf(-1.0f, 1.0f);
      v[i].xyz[1]    = in_grid ? (float)(i / GRID) / 4.0f - 1.0f : rndf(-1.0f, 1.0f);
      v[i].xyz[2]    = in_grid ? rndf(-0.1f, 0.1f) : rndf(-0.8f, 0.8f);
      v[i].st[0]     = in_grid ? v[i].xyz[0] * 0.5f + 0.5f : rndf(0.0f, 2.0f);
      v[i].st[1]     = in_grid ? v[i].xyz[1] * 0.5f + 0.5f : rndf(0.0f, 2.0f);
      v[i].normal[0] = nx;
      v[i].normal[1] = ny;
      v[i].normal[2] = (float)sqrt(1.0 - nx * nx - ny * ny);
      v[i].tangent[0][0] = v[i].normal[2];
      v[i].tangent[0][2] = -nx;
      v[i].tangent[1][1] = v[i].normal[2];
      v[i].tangent[1][2] = -ny;
      for (x = 0; x < 4; x++)
         v[i].color[x] = (unsigned char)(96 + rnd(160));
   }
   for (y = 0; y < GRID - 1; y++)
      for (x = 0; x < GRID - 1; x++)
      {
         unsigned a = y * GRID + x;
         idx[n++] = a;     idx[n++] = a + 1;        idx[n++] = a + GRID;
         idx[n++] = a + GRID; idx[n++] = a + 1;     idx[n++] = a + GRID + 1;
      }
   quad_indexes = n;
   soup_first   = n;
   for (i = 0; i < SOUP * 3; i++)
      idx[n++] = GRID * GRID + i;
   soup_indexes = SOUP * 3;
   for (i = 0; i < n; i++)
      idx16[i] = (unsigned short)idx[i];
   for (i = 0; i < SOUP * 3; i++)
   {
      s[i][0] = rndf(-1.0f, 1.0f);
      s[i][1] = rndf(-1.0f, 1.0f);
      s[i][2] = rndf(-0.8f, 0.8f);
      s[i][3] = 1.0f;
   }
   if (     !vkb_static_alloc(sizeof(mesh), 0, &vb, &vb_at)
         || !vkb_static_alloc(sizeof(s), 0, &sb, &sb_at)
         || !vkb_static_alloc(n * 4, 1, &ib, &ib_at)
         || !vkb_static_alloc(n * 2, 2, &ib16, &ib16_at))
   {
      printf("FAILED  no static buffers\n");
      failures++;
      return;
   }
   vkb_static_upload(vb, vb_at, v, sizeof(mesh));
   vkb_static_upload(sb, sb_at, s, sizeof(s));
   vkb_static_upload(ib, ib_at, idx, n * 4);
   vkb_static_upload(ib16, ib16_at, idx16, n * 2);
}

static void make_everything(void)
{
   static const unsigned char none[16] = { 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255 };
   const unsigned num = with_bc ? KINDS : PLAIN_KINDS;
   unsigned i;
   for (i = 0; i < TEXTURES; i++)
   {
      const enum vkb_format format = kinds[i % num].format;
      unsigned wrap = i / 4 % 4;
      /* A8, I16 and LA16 are read through a swizzle on Vulkan and deko3d,
       * which their border goes through as well; Metal and Direct3D 11
       * store them as the four channels, and their border is the plain
       * one.  A light's images, which are what the engine clamps to zero,
       * are none of the three: they are not drawn so here. */
      if (wrap >= VKB_WRAP_CLAMP_TO_ZERO
            && (format == VKB_FORMAT_A8 || format == VKB_FORMAT_I16 || format == VKB_FORMAT_LA16))
         wrap = i & 1;
      /* A system with no border colour (MTLSIM_OLD here; iOS) clamps a
       * CLAMP_TO_ZERO image to its edge, where the engine has written the
       * border.  These images have no border written, so there they are
       * drawn with the border that is nought all through, which such a
       * system has. */
      if (wrap == VKB_WRAP_CLAMP_TO_ZERO && getenv("MTLSIM_OLD") && atoi(getenv("MTLSIM_OLD")))
         wrap = VKB_WRAP_CLAMP_TO_ZERO_ALPHA;
      tex[i] = make_texture(i % num, 0, (enum vkb_filter)(i % VKB_FILTER_COUNT), (enum vkb_wrap)wrap);
   }
   for (i = 0; i < CUBES; i++)
      /* the third is read from its first level alone, unfiltered: where a
       * face ends, which level the two renderers take is a toss-up */
      cube[i] = make_texture(i == 1 && with_bc ? 8 : 0, 1, i == 2 ? VKB_FILTER_NEAREST : VKB_FILTER_LINEAR, VKB_WRAP_CLAMP);
   /* and one of a single level, filtered, for the bumpy environment */
   one_level   = 1;
   cube[CUBES] = make_texture(0, 1, VKB_FILTER_LINEAR, VKB_WRAP_CLAMP);
   one_level   = 0;
   black      = vkb_image_create(2, 2, 1, 0, VKB_FORMAT_RGBA8, VKB_FILTER_NEAREST, VKB_WRAP_REPEAT, 0);
   vkb_image_upload(black, 0, 0, none, sizeof(none));
   colors[0]  = vkb_image_create_target(W, H, VKB_FORMAT_RGBA8);
   colors[1]  = vkb_image_create_target(W, H, VKB_FORMAT_RGBA16F);
   sides[0]   = vkb_image_create_target(W / 2, H / 2, VKB_FORMAT_RGBA8);
   sides[1]   = vkb_image_create_target(W / 2, H / 2, VKB_FORMAT_RGBA16F);
   cur_depth  = vkb_image_create_target(W, H, VKB_FORMAT_DEPTH);
   post[0]    = vkb_image_create_target(W / 2, H / 2, VKB_FORMAT_RGBA16F);
   post[1]    = vkb_image_create_target(W / 4, H / 4, VKB_FORMAT_RGBA16F);
   side_depth = vkb_image_create_target(W / 2, H / 2, VKB_FORMAT_DEPTH);
   make_geometry();
}

/* --- draws -------------------------------------------------------------- */

static void identity(float *m)
{
   memset(m, 0, 16 * sizeof(float));
   m[0] = m[5] = m[10] = m[15] = 1.0f;
}

/* a view with some perspective in it: w goes with z */
static void set_view(unsigned w, unsigned h)
{
   vkb_view_block_t v;
   identity(v.view);
   identity(v.projection);
   v.projection[0]  = 1.1f;
   v.projection[5]  = 1.2f;
   v.projection[10] = 0.9f;
   v.projection[11] = 0.3f;
   v.projection[15] = 1.2f;
   memcpy(v.viewProjection, v.projection, sizeof(v.projection));
   v.viewport[0] = v.viewport[1] = 0.0f;
   v.viewport[2] = 1.0f / (float)w;
   v.viewport[3] = 1.0f / (float)h;
   vkb_set_view(&v);
}

static void fill_block(vkb_draw_block_t *b, unsigned w, unsigned h)
{
   float a = rndf(-3.1f, 3.1f), k = rndf(0.4f, 1.0f);
   unsigned i;
   memset(b, 0, sizeof(*b));
   identity(b->modelMatrix);
   b->modelMatrix[0]  = (float)cos(a) * k;
   b->modelMatrix[1]  = (float)sin(a) * k;
   b->modelMatrix[4]  = -(float)sin(a) * k;
   b->modelMatrix[5]  = (float)cos(a) * k;
   b->modelMatrix[12] = rndf(-0.4f, 0.4f);
   b->modelMatrix[13] = rndf(-0.4f, 0.4f);
   b->modelMatrix[14] = rndf(-0.6f, 0.6f);
   if (rnd(3) == 0)
      b->modelMatrix[0] = -b->modelMatrix[0], b->modelMatrix[1] = -b->modelMatrix[1];
   memcpy(b->modelViewMatrix, b->modelMatrix, sizeof(b->modelMatrix));
   b->modelViewMatrix[14] -= 3.0f;
   identity(b->textureMatrix);
   b->textureMatrix[0]  = rndf(0.5f, 3.0f);
   b->textureMatrix[5]  = rndf(0.5f, 3.0f);
   b->textureMatrix[12] = rndf(-1.0f, 1.0f);
   b->textureMatrix[13] = rndf(-1.0f, 1.0f);
   for (i = 0; i < 16; i++)
      b->lightProjection[i] = rndf(-0.5f, 0.5f);
   b->lightProjection[0]  += 0.6f;
   b->lightProjection[5]  += 0.6f;
   b->lightProjection[10] += 0.6f;
   b->lightProjection[3]   = b->lightProjection[7] = b->lightProjection[11] = 0.0f;
   b->lightProjection[15]  = 1.0f;
   for (i = 0; i < 4; i++)
   {
      b->glColor[i]          = rndf(0.4f, 1.0f);
      b->localViewOrigin[i]  = i == 3 ? 1.0f : rndf(-0.5f, 0.5f) + (i == 2 ? 3.0f : 0.0f);
      b->localLightOrigin[i] = i == 3 ? 1.0f : rndf(-1.0f, 1.0f) + (i == 2 ? 2.0f : 0.0f);
      b->diffuseColor[i]     = rndf(0.5f, 1.5f);
      b->specularColor[i]    = rndf(0.0f, 0.5f);
      b->fogColor[i]         = rndf(0.0f, 1.0f);
      b->clipPlane[i]        = i == 3 ? 0.5f : rndf(-0.5f, 0.5f);
   }
   b->colorModulateAdd[0] = rnd(2) ? 1.0f : 0.0f;
   b->colorModulateAdd[1] = b->colorModulateAdd[0] == 0.0f ? 1.0f : 0.0f;
   b->colorModulateAdd[3] = rnd(2) ? 0.4f : 0.0f;
   b->hdrParms[0]         = rndf(0.7f, 1.2f);
   b->hdrParms[1]         = (float)rnd(2);
   b->hdrParms[3]         = rnd(2) ? 1.0f : 0.8f;
   b->bumpMatrixS[0]      = b->diffuseMatrixS[0] = b->specularMatrixS[0] = rndf(0.5f, 2.0f);
   b->bumpMatrixT[1]      = b->diffuseMatrixT[1] = b->specularMatrixT[1] = rndf(0.5f, 2.0f);
   b->bumpMatrixS[3]      = rndf(-1.0f, 1.0f);
   b->screenParms[0]      = 1.0f / (float)w;
   b->screenParms[1]      = 1.0f / (float)h;
   b->screenParms[2]      = b->screenParms[3] = 1.0f;
   b->vertexParms[0][0]   = rndf(0.1f, 0.5f);
   b->vertexParms[0][1]   = rndf(0.1f, 0.5f);
   b->vertexParms[0][2]   = 0.1f;
   b->vertexParms[1][0]   = 1.0f / 64.0f;
   b->vertexParms[1][1]   = 1.0f / 48.0f;
   b->vertexParms[2][0]   = b->vertexParms[2][1] = b->vertexParms[2][2] = 1.0f;
}

static int is_post(int p)
{
   return p == VKB_PROGRAM_BLIT || (p >= VKB_PROGRAM_HDR_BRIGHT && p <= VKB_PROGRAM_LOWRES_COMPOSITE);
}

/* the units a program samples: c a cube, s the scene's copy, d its
 * depth's, t any texture, l one filtered linearly: those are looked up at
 * a half exactly, which without filtering is a tie between two texels */
static const char *units(int p)
{
   switch (p)
   {
      case VKB_PROGRAM_SKYBOX: case VKB_PROGRAM_REFLECT: case VKB_PROGRAM_DIFFUSE_CUBE: return "c";
      /* Its normal map is a plain one, read filtered, and its cube has
       * one level.  The normal is turned into a direction and looked up
       * in the cube: a decoder's last bit is another texel there, and
       * the level a direction that jumps from pixel to pixel asks for
       * is each implementation's own sum - the stand-in's is not quite
       * lavapipe's, and Metal's will be neither.  The cubes with levels
       * are drawn by the programs that read them straight. */
      case VKB_PROGRAM_BUMPY_ENVIRONMENT:   return "Cp";
      case VKB_PROGRAM_SOFT_PARTICLE: case VKB_PROGRAM_SOFT_PARTICLE_KEEP: return "td";
      case VKB_PROGRAM_HEAT_HAZE:           return "st";
      case VKB_PROGRAM_HEAT_HAZE_MASK: case VKB_PROGRAM_HEAT_HAZE_MASK_VERTEX: return "stt";
      case VKB_PROGRAM_COLOR_PROCESS:       return "s";
      case VKB_PROGRAM_LOWRES_DOWN:         return "d";
      case VKB_PROGRAM_INTERACTION: case VKB_PROGRAM_INTERACTION_PHONG: return "ttttt";
      case VKB_PROGRAM_SHADOW: case VKB_PROGRAM_ZFILL_OPAQUE: return "";
      case VKB_PROGRAM_ZFILL_CLIP: case VKB_PROGRAM_FOG: case VKB_PROGRAM_BLEND_LIGHT: return "tl";
      default: break;
   }
   return is_post(p) ? "s" : "ttt";
}

static unsigned draws_warmed, misses_when_warmed;

/* the draw, with its states made first where the frame is one that warms:
 * what is then made at the draw is a miss the engine would have too */
static void submit(const vkb_draw_t *d, int fullscreen)
{   if (getenv("HOST_DRAWS"))
      printf("  draw: program %u bits %08x cull %u stencil %u ref %u mask %x mirror %u line %u transmit %u "
            "bias %g %g indexes %u at %u short %u fullscreen %d images %u %u %u %u %u %u in %u\n",
            d->program, d->stateBits, d->cull, d->stencil, d->stencilRef, d->stencilMask, d->mirror, d->lineMode,
            d->transmit, d->depthBias[0], d->depthBias[1], d->indexCount, d->indexOffset, d->shortIndexes,
            fullscreen, d->image[0], d->image[1], d->image[2], d->image[3], d->image[4], d->image[5],
            d->inputImage);

   if (warming)
   {
      const unsigned before = vkb_pipeline_misses();
      /* asked of the work pool, and drawn with at once: the draw comes
       * before a thread has begun, while one is at it, or after */
      vkb_warm(d, pass_format, pass_kind);
      if (fullscreen)
         vkb_draw_fullscreen(d);
      else
         vkb_draw(d);
      draws_warmed++;
      misses_when_warmed += vkb_pipeline_misses() - before;
      return;
   }
   if (fullscreen)
      vkb_draw_fullscreen(d);
   else
      vkb_draw(d);
}

static void draw(int program, int solo, unsigned w, unsigned h)
{
   static const unsigned src[] = { 0, 1, 3, 4, 5, 6, 7, 8 }, dst[] = { 0, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80 };
   vkb_draw_block_t b;
   vkb_draw_t d;
   const char *u = units(program);
   unsigned i;
   memset(&d, 0, sizeof(d));
   fill_block(&b, w, h);
   d.block   = &b;
   d.program = (unsigned char)program;
   for (i = 0; u[i]; i++)
      if (u[i] == 'p')
      {
         const unsigned num = with_bc ? KINDS : PLAIN_KINDS;
         unsigned k = rnd(TEXTURES);
         while (k % num >= PLAIN_KINDS || k % VKB_FILTER_COUNT != VKB_FILTER_LINEAR)
            k = (k + 1) % TEXTURES;
         d.image[i] = tex[k];
      }
      else if (u[i] == 'C')
         d.image[i] = cube[CUBES];
      else
      d.image[i] = u[i] == 'c' ? cube[rnd(CUBES)] : u[i] == 's' ? cur_color : u[i] == 'd' ? cur_depth
         : tex[u[i] == 'l' ? rnd(TEXTURES / VKB_FILTER_COUNT) * VKB_FILTER_COUNT + VKB_FILTER_LINEAR : rnd(TEXTURES)];
   if (getenv("HOST_VERBOSE") && solo)
   {
      printf("  program %d:", program);
      for (i = 0; u[i]; i++)
      {
         unsigned k;
         for (k = 0; k <= CUBES; k++)
            if (d.image[i] == cube[k])
               printf(" cube %u", k);
         for (k = 0; k < TEXTURES; k++)
            if (d.image[i] == tex[k])
               printf(" texture %u", k);
      }
      printf("\n");
   }
   if (is_post(program))
   {
      d.stateBits = GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHMASK | (solo || rnd(3) ? 0 : 0x20);
      submit(&d, 1);
      return;
   }
   d.shortIndexes = (unsigned char)rnd(2);
   d.indexBuffer  = d.shortIndexes ? ib16 : ib;
   d.indexOffset  = d.shortIndexes ? ib16_at : ib_at;
   d.vertexBuffer = vb;
   d.vertexOffset = vb_at;
   d.indexCount   = quad_indexes;
   d.stencilRef   = 128;
   if (rnd(3) == 0)
   {
      d.indexOffset += soup_first * (d.shortIndexes ? 2 : 4);
      d.indexCount   = soup_indexes;
   }
   if (rnd(4) == 0)
   {
      /* out of the frame's ring, as the engine's own geometry is */
      unsigned buffer = 0, at = 0;
      vert_t *v = (vert_t *)vkb_ring_alloc_frame(4 * sizeof(vert_t), sizeof(vert_t), &buffer, &at);
      unsigned ibuffer = 0, iat = 0;
      unsigned *q = (unsigned *)vkb_ring_alloc_frame(6 * 4, 4, &ibuffer, &iat);
      static const unsigned order[6] = { 0, 1, 2, 2, 1, 3 };
      if (v && q && at % sizeof(vert_t) == 0)
      {
         for (i = 0; i < 4; i++)
         {
            vert_t t;
            memset(&t, 0, sizeof(t));
            t.xyz[0]    = i & 1 ? 0.8f : -0.8f;
            t.xyz[1]    = i & 2 ? 0.7f : -0.7f;
            t.st[0]     = (float)(i & 1);
            t.st[1]     = (float)(i >> 1);
            t.normal[2] = t.tangent[0][0] = t.tangent[1][1] = 1.0f;
            memset(t.color, 220, 4);
            v[i]        = t;
         }
         memcpy(q, order, sizeof(order));
         d.vertexBuffer = buffer;
         d.vertexOffset = at;
         d.indexBuffer  = ibuffer;
         d.indexOffset  = iat;
         d.indexCount   = 6;
         d.shortIndexes = 0;
      }
   }
   if (program == VKB_PROGRAM_SHADOW)
   {
      d.layout       = VKB_VERTEX_SHADOW;
      d.vertexBuffer = sb;
      d.vertexOffset = sb_at;
      d.indexBuffer  = d.shortIndexes ? ib16 : ib;
      d.indexOffset  = d.shortIndexes ? ib16_at : ib_at;
      d.indexCount   = 144;
      d.stencil      = (unsigned char)(rnd(2) ? VKB_STENCIL_SHADOW_PASS : VKB_STENCIL_SHADOW_FAIL);
      d.stencilMask  = 255;
      d.mirror       = (unsigned char)rnd(2);
      d.stateBits    = 0x1e00u | GLS_DEPTHMASK;     /* no colour */
      submit(&d, 0);
      /* and what it left, seen */
      memset(&d, 0, sizeof(d));
      fill_block(&b, w, h);
      d.block        = &b;
      d.program      = VKB_PROGRAM_DIFFUSE;
      d.image[0]     = tex[0];
      d.vertexBuffer = vb;
      d.vertexOffset = vb_at;
      d.indexBuffer  = ib;
      d.indexOffset  = ib_at;
      d.indexCount   = quad_indexes;
      d.stencil      = (unsigned char)(rnd(2) ? VKB_STENCIL_TEST : VKB_STENCIL_UNMARKED);
      d.stencilRef   = 128;
      d.stencilMask  = 255;
      d.stateBits    = GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHMASK;
      submit(&d, 0);
      return;
   }
   d.cull      = (unsigned char)rnd(3);
   d.stateBits = rnd(4) ? 0 : GLS_DEPTHFUNC_ALWAYS;
   if (rnd(2))
      d.stateBits |= GLS_DEPTHMASK;
   if (!solo || rnd(3) == 0)
      if (rnd(2))
      {
         /* Every factor there is, on a surface of one layer.  The soup
          * lies over itself many times, and a blend that feeds on what
          * is there turns one step of rounding into any colour at all:
          * there it is a blend that does not, so that the two renderers
          * can be held to one another. */
         if (d.indexCount == soup_indexes)
            d.stateBits |= rnd(2) ? 0x5 | 0x60 : 0x1 | 0x60;
         else
            d.stateBits |= src[rnd(8)] | dst[rnd(8)];
      }
   if (rnd(6) == 0)
      d.stateBits |= GLS_REDMASK << rnd(4);
   if (rnd(5) == 0)
   {
      static const unsigned char ops[] = { VKB_STENCIL_TEST, VKB_STENCIL_MARK, VKB_STENCIL_MARKED, VKB_STENCIL_UNMARKED };
      d.stencil     = ops[rnd(4)];
      d.stencilRef  = 126 + rnd(5);
      d.stencilMask = rnd(2) ? 255 : 0x7f;       /* never 0: that is every bit, but to Vulkan */
   }
   if (rnd(6) == 0)
   {
      /* The units are the engine's own size (r_offsetUnits is -600), and
       * no greater.  A unit is the least step of the depth image: of
       * Vulkan's 24 bits here always 2^-24, of Metal's float 2^-24 from
       * a depth of a half up - where a game's scene lies, all but what
       * touches the near plane - and less below it.  These frames have
       * depths of every size, so units by the ten thousand, which no
       * material asks for, are a picture of that and of nothing else. */
      d.depthBias[0] = rndf(-600.0f, 600.0f);
      d.depthBias[1] = rndf(-1.0f, 1.0f);
   }
   if (rnd(10) == 0)
      d.transmit = 1;
   submit(&d, 0);
}

static int a_program(void)
{
   int p;
   do
      p = (int)rnd(VKB_PROGRAM_COUNT);
   while (is_post(p));
   return p;
}

/* two draws for a ground, so that every frame has something in it */
static void ground(unsigned w, unsigned h)
{
   static const float grey[4] = { 0.25f, 0.3f, 0.35f, 0.5f };
   vkb_clear(1, 1, 1, grey, 128);
   draw(VKB_PROGRAM_DIFFUSE, 1, w, h);
   draw(VKB_PROGRAM_DIFFUSE, 1, w, h);
   vkb_copy_color(cur_color, 0, 0, W, H);
   vkb_copy_depth(cur_depth, 0, 0, W, H);
}

static void target_post(unsigned image, enum vkb_format format)
{
   vkb_post_begin(image, 0, 0);
   pass_format = format;
   pass_kind   = VKB_PASS_POST;
}

static void inplace(void)
{
   vkb_hdr_block_t b;
   vkb_draw_t d;
   unsigned i;
   memset(&b, 0, sizeof(b));
   b.gamut[0] = b.gamut[5] = b.gamut[10] = 1.0f;
   b.parms[0] = 0.02f;
   b.parms[1] = 5.0f;
   b.parms[3] = 0.8f;
   b.halBloom[3] = 0.2f;
   b.outEncBandW[2] = b.outEncBandW[3] = 0.5f;
   b.expandEncFrame[2] = 1.0f;
   b.gm[3] = 1.0f;
   memset(&d, 0, sizeof(d));
   d.block      = &b;
   d.blockBytes = sizeof(b);
   d.program    = VKB_PROGRAM_HDR_COMPOSITE_INPLACE;
   d.stateBits  = GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHMASK;
   for (i = 1; i < 6; i++)
      d.image[i] = black;
   d.inputImage = vkb_image_scene_ref();
   if (vkb_post_begin_inplace())
   {
      pass_format = VKB_FORMAT_RGBA8;
      pass_kind   = VKB_PASS_INPLACE;
      submit(&d, 1);
   }
   else
   {
      printf("FAILED  no pass in place\n");
      failures++;
   }
   vkb_post_end();
}

static void present(void)
{
   if (side)
   {
      in_present = 1;
      metal_present();
      in_present = 0;
      /* the GPU, as far behind the core as was asked */
      mtlsim_advance(mtl_queue, lag);
   }
   else
      vk_show();
   vkb_presented();
}

static void frame(int n)
{
   char name[16];
   const int solo   = n < SOLO * VKB_PROGRAM_COUNT;
   const int kind   = solo ? 0 : n % 4;
   const int p      = solo ? n / SOLO : 0;
   const enum vkb_format scene = kind == 1 ? VKB_FORMAT_RGBA16F : VKB_FORMAT_RGBA8;
   unsigned w = kind == 1 ? SCENE_W : W, h = kind == 1 ? SCENE_H : H, i, num;
   int before = failures;

   cur_color  = colors[kind == 1];
   side_color = sides[kind == 1];
   warming    = n & 1;
   if (side && ahead)
      vkb_warm_ahead(warming);
   /* the frontend's interface, asked for again as the core does it */
   if (side)
      metal_interface_moved(&mtl);
   vkb_frame_handoff();
   if (!vkb_begin_frame(kind == 1 ? VKB_TARGET_SCENE : VKB_TARGET_FRAME, w, h, VKB_FORMAT_RGBA16F))
   {
      printf("FAILED  frame %d did not begin\n", n);
      failures++;
      return;
   }
   pass_format = scene;
   pass_kind   = VKB_PASS_SCENE;
   set_view(w, h);
   vkb_viewport(0, 0, (int)w, (int)h);
   vkb_scissor(0, 0, (int)w, (int)h);
   vkb_depth_range(0.0f, 1.0f);
   ground(w, h);

   if (solo)
   {
      if (p == VKB_PROGRAM_HDR_COMPOSITE || p == VKB_PROGRAM_HDR_COMPOSITE_INPLACE)
         inplace();
      else if (is_post(p))
      {
         target_post(post[0], VKB_FORMAT_RGBA16F);
         draw(p, 1, W / 2, H / 2);
         vkb_post_end();
         target_post(0, VKB_FORMAT_RGBA8);
         {
            vkb_draw_block_t b;
            vkb_draw_t d;
            memset(&d, 0, sizeof(d));
            fill_block(&b, W, H);
            d.block     = &b;
            d.program   = VKB_PROGRAM_BLIT;
            d.image[0]  = post[0];
            d.stateBits = GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHMASK;
            submit(&d, 1);
         }
         vkb_post_end();
      }
      else
         draw(p, 1, w, h);
   }
   else
   {
      num = 6 + rnd(30);
      for (i = 0; i < num && i < most_draws; i++)
      {
         if (getenv("HOST_DRAWS"))
            printf(" step %u\n", i);
         if (rnd(6) == 0)
         {
            int x = (int)rnd(w / 2), y = (int)rnd(h / 2), vw = 40 + (int)rnd(w / 2 - 40), vh = 40 + (int)rnd(h / 2 - 40);
            vkb_viewport(x, y, vw, vh);
            vkb_scissor(x + (int)rnd(20), y + (int)rnd(20), vw - (int)rnd(30), vh - (int)rnd(30));
            vkb_depth_range(0.0f, rnd(2) ? 0.5f : 1.0f);
         }
         else if (rnd(6) == 0)
         {
            vkb_viewport(0, 0, (int)w, (int)h);
            vkb_scissor(0, 0, (int)w, (int)h);
            vkb_depth_range(0.0f, 1.0f);
         }
         if (rnd(9) == 0)
         {
            if (getenv("HOST_DRAWS")) printf("  copy color\n");
            vkb_copy_color(cur_color, 0, 0, W, H);
         }
         if (rnd(9) == 0)
         {
            if (getenv("HOST_DRAWS")) printf("  copy color part\n");
            vkb_copy_color_part(cur_color, 0, 0, W, H, 33, 47, 200, 150);
         }
         if (rnd(9) == 0)
         {
            if (getenv("HOST_DRAWS")) printf("  copy depth\n");
            vkb_copy_depth(cur_depth, 0, 0, W, H);
         }
         if (rnd(12) == 0)
         {
            float c[4] = { 0.6f, 0.2f, 0.1f, 1.0f };
            int what = 1 + (int)rnd(7);
            if (getenv("HOST_DRAWS")) printf("  clear %d\n", what);
            vkb_clear(what & 1, what & 2, what & 4, c, 127);
         }
         if (rnd(12) == 0 && vkb_side_begin(side_color, side_depth))
         {
            float c[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            if (getenv("HOST_DRAWS")) printf("  side\n");
            vkb_clear(1, 1, 1, c, 128);
            draw(a_program(), 0, W / 2, H / 2);
            draw(a_program(), 0, W / 2, H / 2);
            vkb_side_end();
         }
         if (rnd(10) == 0)
         {
            if (getenv("HOST_DRAWS")) printf("  flush\n");
            vkb_flush();
         }
         draw(a_program(), 0, w, h);
      }
      if (kind == 1)
      {
         vkb_draw_block_t b;
         vkb_draw_t d;
         memset(&d, 0, sizeof(d));
         fill_block(&b, SCENE_W, SCENE_H);
         d.block     = &b;
         d.stateBits = GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHMASK;
         d.program   = VKB_PROGRAM_HDR_BRIGHT;
         d.image[0]  = vkb_image_scene_ref();
         target_post(post[0], VKB_FORMAT_RGBA16F);
         submit(&d, 1);
         d.program   = VKB_PROGRAM_HDR_DOWN_KARIS;
         d.image[0]  = post[0];
         target_post(post[1], VKB_FORMAT_RGBA16F);
         submit(&d, 1);
         d.program   = VKB_PROGRAM_BLIT;
         d.image[0]  = vkb_image_scene_ref();
         target_post(0, VKB_FORMAT_RGBA8);
         submit(&d, 1);
         d.program   = VKB_PROGRAM_HDR_UP;
         d.image[0]  = post[1];
         d.stateBits |= 0x20;
         submit(&d, 1);
         vkb_post_end();
      }
      else if (kind == 2)
         inplace();
   }
   sprintf(name, "%d", n);
   if (!vkb_capture(0, 0, W, H, name))
   {
      printf("FAILED  frame %d could not be taken\n", n);
      failures++;
   }
   if (!vkb_end_frame())
   {
      printf("FAILED  frame %d did not end\n", n);
      failures++;
   }
   present();
   if (failures != before)
      printf("        (%s)\n", side ? "Metal" : "Vulkan");
}

/* the frontend's texture is the frame that was captured: nothing was
 * copied between the two, and nothing drawn after */
static void check_shown(int n)
{
   static unsigned char px[W * H * 4];
   const picture_t *p = &pictures[1][n];
   unsigned w = 0, h = 0, format = 0;
   size_t i, off = 0;
#ifdef HOST_MAC
   /* the frame's texture is the GPU's alone there; what was captured is
    * what the backend read back of it */
   (void)px; (void)p; (void)w; (void)h; (void)format; (void)i; (void)off;
#else
   if (!shown || !p->px || p->bytes != 4)
      return;
   mtlsim_texture_size((id)shown, &w, &h, &format);
   if (w != W || h != H || !mtlsim_texture_rgba8((id)shown, px, W, H))
   {
      printf("FAILED  the frontend's texture of frame %d is %ux%u of format %u\n", n, w, h, format);
      failures++;
      return;
   }
   for (i = 0; i < (size_t)W * H * 4; i++)
      off += px[i] != p->px[i];
   if (off)
   {
      printf("FAILED  the frontend's texture of frame %d is not the frame: %lu bytes differ\n", n, (unsigned long)off);
      failures++;
   }
#endif
}

static int from_frame = 0, to_frame = 1 << 30;   /* from= to=: the frames that are drawn */

static void run(int which, int first, int frames, unsigned seed, int only)
{
   int i, last = -1;
   side       = which;
   sync_index = 0;
   rng        = 0x12345u;
   vkb_set_capture_sink(sink);
   make_everything();
   for (i = first; i < frames; i++)
   {
      rng = (seed * 65537u + (unsigned)i) * 2654435761u | 1u;
      if ((only < 0 || i == only) && i >= from_frame && i <= to_frame)
      {
         frame(i);
         last = i;
      }
      sync_index = (sync_index + 1) % 3;
   }
   /* the captures come at a handoff, once the GPU is past their frame */
   if (which)
      mtlsim_advance(mtl_queue, 0);
   else
      vkDeviceWaitIdle(device);
   vkb_frame_handoff();
   if (which && last >= 0)
      check_shown(last);
   for (i = 0; i < 6; i++)
   {
      static const float c[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
      if (which)
         mtlsim_advance(mtl_queue, 0);
      else
         vkDeviceWaitIdle(device);
      vkb_frame_handoff();
      if (vkb_begin_frame(VKB_TARGET_FRAME, W, H, VKB_FORMAT_RGBA8))
      {
         vkb_clear(1, 1, 1, c, 128);
         vkb_end_frame();
         present();
      }
      sync_index = (sync_index + 1) % 3;
   }
   if (which)
      mtlsim_advance(mtl_queue, 0);
}

int main(int argc, char **argv)
{
   const char *ppm = NULL, *save = NULL, *against = NULL;
   int frames = SOLO * VKB_PROGRAM_COUNT + 120, only = -1, i, wrong = 0;
   unsigned seed = 1, pipelines = 0, misses = 0;
   double worst = 0.0, worst_squares = 0.0;

   for (i = 1; i < argc; i++)
   {
      if (!strncmp(argv[i], "frames=", 7))       frames  = atoi(argv[i] + 7);
      else if (!strncmp(argv[i], "seed=", 5))    seed    = (unsigned)atoi(argv[i] + 5);
      else if (!strncmp(argv[i], "only=", 5))    only    = atoi(argv[i] + 5);
      else if (!strncmp(argv[i], "from=", 5))    from_frame = atoi(argv[i] + 5);
      else if (!strncmp(argv[i], "to=", 3))      to_frame   = atoi(argv[i] + 3);
      else if (!strncmp(argv[i], "ppm=", 4))     ppm     = argv[i] + 4;
      else if (!strncmp(argv[i], "save=", 5))    save    = argv[i] + 5;
      else if (!strncmp(argv[i], "against=", 8)) against = argv[i] + 8;
      else if (!strncmp(argv[i], "lag=", 4))     lag     = (unsigned)atoi(argv[i] + 4);
      else if (!strncmp(argv[i], "draws=", 6))   most_draws = (unsigned)atoi(argv[i] + 6);
      else if (!strncmp(argv[i], "ahead=", 6))   ahead   = atoi(argv[i] + 6);
      else if (!strncmp(argv[i], "bc=", 3))      with_bc = atoi(argv[i] + 3);
      else
         return 2;
   }
   if (frames > MAX_PICTURES)
      frames = MAX_PICTURES;
   if (!with_bc)
      setenv("MTLSIM_BC", "0", 1);

#ifdef HOST_MAC
   /* the pictures the stand-in drew on Linux, where they were held against
    * Vulkan's, are what Metal's are held against here */
   if (!against || load_pictures(against, frames) <= 0)
   {
      printf("against=<directory> has to name the pictures metal_host saved (save=) on Linux\n");
      return 2;
   }
   if (!(mtl_device = MTLCreateSystemDefaultDevice()))
   {
      printf("no Metal device here: nothing was drawn\n");
      return 77;
   }
   mtl_queue = ((id (*)(id, SEL))send)(mtl_device, sel_registerName("newCommandQueue"));
#else
   (void)against;
   (void)load_pictures;
   native_dispatch_select(NATIVE_DISPATCH_VULKAN);
   if (!vk_start())
   {
      printf("FAILED  Vulkan did not start\n");
      return 1;
   }
   /* The renderer is started anew every so often, as a frontend that loses
    * its context has it.  It has to be: states this mixed fill Vulkan's
    * table of pipelines, which leaves out what comes after. */
   for (i = 0; i < frames; i += BATCH)
   {
      if (i && !vkb_init(&vk, W, H))
      {
         printf("FAILED  Vulkan did not start again\n");
         return 1;
      }
      run(0, i, i + BATCH < frames ? i + BATCH : frames, seed, only);
      if (vkb_pipeline_count() >= 1024)
      {
         printf("FAILED  too many pipelines for Vulkan by frame %d: draws are missing\n", i + BATCH);
         failures++;
      }
      vkDeviceWaitIdle(device);
      vkb_shutdown();
   }

#endif
   if (!native_dispatch_select(NATIVE_DISPATCH_METAL))
   {
      printf("FAILED  the dispatcher has no Metal\n");
      return 1;
   }
   draws_warmed = misses_when_warmed = 0;
   for (i = 0; i < frames; i += BATCH)
   {
      if (!mtl_start())
      {
         printf("FAILED  Metal did not start%s\n", i ? " again" : "");
         return 1;
      }
#ifdef HOST_MAC
      if (with_bc && !vkb_has_bc())
      {
         printf("this device has no BC textures and the pictures were drawn with them: nothing to hold against\n");
         return 77;
      }
#else
      if (vkb_has_bc() != with_bc || vkb_shadows_available() || vkb_depth_read_ready())
      {
         printf("FAILED  Metal says it has what it has not\n");
         failures++;
      }
#endif
      shown_count = 0;
      run(1, i, i + BATCH < frames ? i + BATCH : frames, seed, only);
      if (!shown_count)
      {
         printf("FAILED  the frontend was given no texture\n");
         failures++;
      }
      if (metal_gpu_shadows_dropped() || metal_depth_bounds_dropped() || vkb_owner_violations()
            || vkb_upload_spills())
      {
         printf("FAILED  Metal dropped %u volumes and %u depth bounds, %u calls from the wrong side, %u uploads\n",
               metal_gpu_shadows_dropped(), metal_depth_bounds_dropped(), vkb_owner_violations(),
               vkb_upload_spills());
         failures++;
      }
      pipelines += vkb_pipeline_count();
      misses    += vkb_pipeline_misses();
      vkb_shutdown();
      if (shown)
      {
         printf("FAILED  the frontend still has a texture after the shutdown\n");
         failures++;
      }
   }
   if (set_from_outside)
   {
      printf("FAILED  the frontend was handed a texture %u times outside metal_present\n", set_from_outside);
      failures++;
   }
   if (misses_when_warmed)
   {
      printf("FAILED  %u states were made at a draw that had been warmed\n", misses_when_warmed);
      failures++;
   }
   workpool_stop();
#ifndef HOST_MAC
   if (ahead && !mtlsim_pipelines_elsewhere)
   {
      printf("FAILED  no thread of the work pool made a pipeline state\n");
      failures++;
   }
#endif
   /* the device and its queue are the frontend's: all else is gone */
   mtlsim_advance(mtl_queue, 0);
   if (mtlsim_alive() != 2)
   {
      printf("FAILED  %u of Metal's objects are alive after the shutdown, beside the device and the queue\n",
            mtlsim_alive() - 2);
      failures++;
   }

   for (i = 0; i < frames; i++)
   {
      const int solo = i < SOLO * VKB_PROGRAM_COUNT;
      double off, squares;
      int bad;
      if ((only >= 0 && i != only) || i < from_frame || i > to_frame)
         continue;
      /* one draw is held to its pixels; many over one another to their
       * squares, and to their pixels more loosely */
      off     = difference(i);
      squares = difference_of_squares(i);
      /* and the one program that looks a texel up by a direction it
       * worked out from another texture as many draws are: the last bit
       * of a filter's weight moves the direction, and lavapipe filters
       * in fixed point */
      bad     = off < 0.0 || squares > LIMIT
             || off > (solo && i / SOLO != VKB_PROGRAM_BUMPY_ENVIRONMENT ? LIMIT : LIMIT_MANY);
      if (off > worst && solo)
         worst = off;
      if (squares > worst_squares)
         worst_squares = squares;
      if (getenv("HOST_VERBOSE"))
         printf("frame %d: %.1f pixels, %.1f squares\n", i, off, squares);
      if (bad)
      {
         wrong++;
         if (solo)
            printf("FAILED  frame %d, program %d: ", i, i / SOLO);
         else
            printf("FAILED  frame %d, of kind %d: ", i, i % 4);
         if (off < 0.0)
            printf("not there on %s\n", pictures[0][i].px ? "Metal" : "Vulkan");
         else
            printf("%.0f pixels and %.0f squares in 10000 are not Vulkan's\n", off, squares);
      }
      if (ppm && (only >= 0 || bad))
      {
         write_ppm(ppm, i, 0);
         write_ppm(ppm, i, 1);
      }
   }
   printf("%d frames, %u draws in %u passes (%u loaded their colour), %u draws warmed, %u pipeline states "
         "(%u made at a draw that was not warmed), %d unlike Vulkan's, at worst %.1f pixels in 10000 of a "
         "frame of one draw and %.1f squares of any, %u Metal errors: %s\n",
         frames, mtlsim_draws, mtlsim_passes, mtlsim_loads, draws_warmed, pipelines, misses, wrong, worst,
         worst_squares, mtlsim_errors, wrong || failures || mtlsim_errors ? "FAILED" : "ok");
   if (save && !(wrong || failures || mtlsim_errors))
   {
      const int n = save_pictures(save, frames);
      if (n <= 0)
      {
         printf("FAILED  the pictures could not be saved to %s\n", save);
         return 1;
      }
      printf("%d pictures saved to %s\n", n, save);
   }
   /* 4: the renderer ran and broke no rule, and its pictures are not the
    * reference's - which on a Mac is a GPU's own filtering as likely as a
    * mistake, and is looked at before it is called one */
   if (wrong && !failures && !mtlsim_errors)
      return 4;
   return failures || mtlsim_errors;
}
