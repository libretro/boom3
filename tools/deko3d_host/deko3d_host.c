/*
 * deko3d_host: the deko3d backend draws what the Vulkan one draws.
 *
 * No game and no Switch: the frames are this file's own, made of random
 * draws through the functions the engine draws with (vk_backend.h), the
 * same ones for both backends.  Vulkan runs on lavapipe, deko3d on
 * devkitPro's own library with OpenGL for a GPU (dk_gl.c), and each frame
 * is taken off the GPU by the backend's own capture and compared.
 *
 *   deko3d_host [frames=N] [seed=N] [only=N] [ppm=prefix]
 *   deko3d_host full
 *
 * First comes a frame for every program there is, three times over, with
 * one draw in it: a difference there has a name.  Then frames with one
 * shadow volume, the layers of it counted; then frames of many
 * draws, into the frame image, into a scene image of another size and
 * format with a chain of post passes after it, and with the display
 * transform in place.
 *
 * The shadow volumes are built by compute on both sides, from closed
 * surfaces and open ones with their silhouette edges and face planes; a few
 * frames build hundreds.  The depth bounds test changes no picture where
 * the bound is no farther than the draw, which is how the engine uses it:
 * so it is asked of deko3d, and Vulkan, whose software driver has not got
 * it, draws without.
 *
 * "full" is Vulkan alone, with more states than its table of pipelines
 * has room for: the draws past that are left out, and nothing breaks.
 *
 * VK_ICD_FILENAMES picks lavapipe.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#include <vulkan/vulkan.h>

#include "libretro.h"
#include "libretro_vulkan.h"
#include "libretro_deko3d.h"
#include "dk_gl.h"
#include "framework/workpool.h"
#include "renderer/native_dispatch.h"
#include "renderer/vk/vk_backend.h"
#include "renderer/vk/vk_hdr_block.h"
#include "renderer/deko3d/deko3d_backend.h"

#define W 640
#define H 480
#define SCENE_W 800
#define SCENE_H 600
#define SOLO 3                       /* frames with one draw, a program */
#define COUNTS 30                    /* frames with one shadow volume, its layers counted */
#define MAX_PICTURES 1024
#define TEXTURES 16
#define BATCH 30                     /* frames before the renderer is started anew */
#define CUBES 3

/* idDrawVert */
typedef struct { float xyz[3], st[2], normal[3], tangent[2][3]; unsigned char color[4]; } vert_t;

typedef struct { unsigned w, h, bytes; unsigned char *px; } picture_t;
static picture_t pictures[2][MAX_PICTURES];
static int side;                     /* 0 Vulkan, 1 deko3d */
static int failures;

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
int  workpool_threads(void) { return 0; }
int  workpool_submit(workjob_t *job) { (void)job; return 0; }
int  workpool_take(workjob_t *job) { (void)job; return 0; }
int  workjob_state(workjob_t *job) { (void)job; return WORKJOB_IDLE; }
void workpool_stop(void) { }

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

/* --- Vulkan ------------------------------------------------------------- */

static VkInstance instance;
static VkPhysicalDevice gpu;
static VkDevice device;
static struct retro_hw_render_interface_vulkan vk;
static unsigned sync_index;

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

/* --- deko3d ------------------------------------------------------------- */

static struct retro_hw_render_interface_deko3d dk;
static DkImage shown;
static int have_shown;

static void dk_set_image(void *h, const struct retro_deko3d_image *i, const DkFence *f)
{
   (void)h; (void)f;
   have_shown = i != NULL;
   if (i)
      shown = *i->image;
}

static int dk_start(const char *shaders)
{
   dk.interface_type      = RETRO_HW_RENDER_INTERFACE_DEKO3D;
   dk.interface_version   = RETRO_HW_RENDER_INTERFACE_DEKO3D_VERSION;
   dk.device              = dkgl_start(shaders);
   dk.set_image           = dk_set_image;
   dk.get_sync_index      = get_sync_index;
   dk.get_sync_index_mask = get_sync_index_mask;
   dk.wait_sync_index     = vk_nothing;
   return dk.device && deko3d_start(&dk, W, H);
}

/* --- pictures ----------------------------------------------------------- */

static void sink(const unsigned char *px, unsigned w, unsigned h, enum vkb_format format, const char *name)
{
   picture_t *p = &pictures[side][atoi(name)];
   unsigned bytes = format == VKB_FORMAT_RGBA16F ? 8 : 4;
   p->w     = w;
   p->h     = h;
   p->bytes = bytes;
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

static void write_ppm(const char *prefix, int n, int which)
{
   char path[512];
   const picture_t *p = &pictures[which][n];
   size_t i;
   unsigned c;
   FILE *f;
   if (!p->px)
      return;
   sprintf(path, "%.400s%03d_%s.ppm", prefix, n, which ? "deko3d" : "vulkan");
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

/* --- what is drawn with ------------------------------------------------- */

static unsigned tex[TEXTURES], cube[CUBES], cur_color, cur_depth, post[2], side_color, side_depth, black;
/* _currentRender and a side target have the scene's format */
static unsigned colors[2], sides[2];
static unsigned vb, vb_at, ib, ib_at, ib16, ib16_at, sb, sb_at;
static unsigned quad_indexes, soup_first, soup_indexes;

/* what shadows are cast by: tori, and one with a row of quads left out */
#define CASTERS 3
#define CAST_VERTS 640
#define FRAME_VOLUMES 4
#define MANY_VOLUMES 300
typedef struct { unsigned verts, faces, edges, vb, vb_at, ib, ib_at, sil, sil_at, planes, planes_at; unsigned char shorts; } caster_t;
static caster_t casters[CASTERS];
static unsigned caster_indexes[CASTERS][CAST_VERTS * 6];
static float caster_planes[CASTERS][CAST_VERTS * 2][4];
static struct { float light[4]; } volumes[MANY_VOLUMES];
static unsigned num_volumes;
#ifdef NO_COMPUTE /* deko3d without it: the engine builds the volumes itself */
#define VOLUMES 0
#else
#define VOLUMES 1
#endif
#define VOLUME_KEY(i) ((const void *)&volumes[i])
static vert_t mesh[9 * 9 + 48 * 3];

static const struct { enum vkb_format format; unsigned w, h, texel; int block; } kinds[] =
{
   { VKB_FORMAT_RGBA8,   64,  64,  4, 0 }, { VKB_FORMAT_BGRA8,  32, 128,  4, 0 },
   { VKB_FORMAT_A8,      64,  32,  1, 0 }, { VKB_FORMAT_I16,    64,  64,  2, 0 },
   { VKB_FORMAT_LA16,    16,  64,  4, 0 }, { VKB_FORMAT_BC1,    64,  64,  8, 1 },
   { VKB_FORMAT_BC2,     64,  32, 16, 1 }, { VKB_FORMAT_BC3,   128,  64, 16, 1 },
   { VKB_FORMAT_BC7,     64,  64, 16, 1 }, { VKB_FORMAT_RGBA16, 32,  32,  8, 0 },
   { VKB_FORMAT_RGBA16F, 32,  16,  8, 0 }, { VKB_FORMAT_RGB10A2, 64, 64,  4, 0 }
};
#define KINDS (sizeof(kinds) / sizeof(kinds[0]))

static void texels(unsigned char *p, unsigned bytes, enum vkb_format format, unsigned w, unsigned texel)
{
   unsigned i;
   if (format == VKB_FORMAT_RGBA16F)
   {
      for (i = 0; i < bytes; i += 2)
      {
         unsigned v = 0x3000u + rnd(0x0c00);        /* an eighth to one */
         p[i]     = (unsigned char)v;
         p[i + 1] = (unsigned char)(v >> 8);
      }
      return;
   }
   /* rows that go up and across, and noise over them: a flip or a slip
    * does not go unseen */
   for (i = 0; i < bytes; i++)
   {
      unsigned x = i / texel % (w ? w : 1), y = i / texel / (w ? w : 1);
      p[i] = (unsigned char)((x * 5 * (i % texel + 1) + y * 3) / 2 + rnd(60));
   }
}

static unsigned make_texture(unsigned kind, int is_cube, enum vkb_filter filter, enum vkb_wrap wrap, int aniso)
{
   static unsigned char px[128 * 128 * 8];
   unsigned w = is_cube ? 32 : kinds[kind].w, h = is_cube ? 32 : kinds[kind].h, id;
   int level, face, levels = 1;
   while ((w >> levels) || (h >> levels))
      levels++;
   id = vkb_image_create(w, h, levels, is_cube, kinds[kind].format, filter, wrap, aniso);
   for (level = 0; level < levels; level++)
   {
      unsigned lw = w >> level ? w >> level : 1, lh = h >> level ? h >> level : 1;
      unsigned bytes = kinds[kind].block ? (lw + 3) / 4 * ((lh + 3) / 4) * kinds[kind].texel : lw * lh * kinds[kind].texel;
      for (face = 0; face < (is_cube ? 6 : 1); face++)
      {
         texels(px, bytes, kinds[kind].format, lw, kinds[kind].texel);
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

static void make_caster(unsigned n, unsigned across, unsigned around, int open)
{
   static float v[CAST_VERTS * 2][4];
   static unsigned sil[CAST_VERTS * 3][4];
   static unsigned short shorts[CAST_VERTS * 6];
   caster_t *c   = &casters[n];
   unsigned *idx = caster_indexes[n];
   const unsigned quads = open ? (around - 1) * across : around * across;
   unsigned i, j, k, edges = 0;
   c->verts  = across * around;
   c->faces  = quads * 2;
   c->shorts = (unsigned char)(n & 1);
   for (j = 0; j < around; j++)
      for (i = 0; i < across; i++)
      {
         const double a = 6.283185307 * j / around, b = 6.283185307 * i / across;
         const double r = 0.13 + rndf(-0.02f, 0.02f);
         float *p = v[(j * across + i) * 2];
         p[0] = (float)((0.32 + r * cos(b)) * cos(a));
         p[1] = (float)((0.32 + r * cos(b)) * sin(a));
         p[2] = (float)(r * sin(b));
         p[3] = 1.0f;
         memcpy(p + 4, p, 12);
         p[7] = 0.0f;
      }
   for (j = 0; j < quads / across; j++)
      for (i = 0; i < across; i++)
      {
         const unsigned q = j * across + i, i1 = (i + 1) % across, j1 = (j + 1) % around;
         const unsigned a = q, b = j1 * across + i, d = j * across + i1, e = j1 * across + i1;
         const unsigned left = j ? (q - across) * 2 + 1 : open ? ~0u : ((around - 1) * across + i) * 2 + 1;
         const unsigned prev = (j * across + (i + across - 1) % across) * 2 + 1;
         unsigned *t = idx + q * 6;
         /* a b d, and d b e */
         t[0] = a; t[1] = b; t[2] = d;
         t[3] = d; t[4] = b; t[5] = e;
         sil[edges][0] = b; sil[edges][1] = d; sil[edges][2] = q * 2; sil[edges++][3] = q * 2 + 1;
         sil[edges][0] = d; sil[edges][1] = a; sil[edges][2] = q * 2; sil[edges++][3] = left;
         sil[edges][0] = a; sil[edges][1] = b; sil[edges][2] = q * 2; sil[edges++][3] = prev;
         if (open && j + 1 == quads / across)
         {
            sil[edges][0] = b; sil[edges][1] = e; sil[edges][2] = q * 2 + 1; sil[edges++][3] = ~0u;
         }
      }
   c->edges = edges;
   for (i = 0; i < c->faces; i++)
   {
      const float *a = v[idx[i * 3] * 2], *b = v[idx[i * 3 + 1] * 2], *d = v[idx[i * 3 + 2] * 2];
      float *p = caster_planes[n][i], s = 0.0f;
      for (k = 0; k < 3; k++)
      {
         const unsigned x = (k + 1) % 3, y = (k + 2) % 3;
         p[k] = (b[x] - a[x]) * (d[y] - a[y]) - (b[y] - a[y]) * (d[x] - a[x]);
         s   += p[k] * p[k];
      }
      s = (float)sqrt(s);
      for (k = 0; k < 3; k++)
         p[k] /= s;
      p[3] = -(p[0] * a[0] + p[1] * a[1] + p[2] * a[2]);
   }
   for (i = 0; i < c->faces * 3; i++)
      shorts[i] = (unsigned short)idx[i];
   if (     !vkb_static_alloc(c->verts * 32, 0, &c->vb, &c->vb_at)
         || !vkb_static_alloc(c->faces * 3 * (c->shorts ? 2 : 4), c->shorts ? 2 : 1, &c->ib, &c->ib_at)
         || !vkb_static_alloc(edges * 16, 0, &c->sil, &c->sil_at)
         || !vkb_static_alloc(c->faces * 16, 0, &c->planes, &c->planes_at))
   {
      printf("FAILED  no buffers for the shadows\n");
      failures++;
      return;
   }
   vkb_static_upload(c->vb, c->vb_at, v, c->verts * 32);
   if (c->shorts)
      vkb_static_upload(c->ib, c->ib_at, shorts, c->faces * 6);
   else
      vkb_static_upload(c->ib, c->ib_at, idx, c->faces * 12);
   vkb_static_upload(c->sil, c->sil_at, sil, edges * 16);
   vkb_static_upload(c->planes, c->planes_at, caster_planes[n], c->faces * 16);
}

/* the front end's part: what the frame will draw, before it is handed over */
static void queue_volumes(unsigned n)
{
   unsigned i, k, p;
   n = VOLUMES ? n : 0;
   num_volumes = n;
   for (i = 0; i < n; i++)
   {
      const unsigned which = i % CASTERS;
      const caster_t *c    = &casters[which];
      vkb_shadow_volume_t v;
      void *q;
      memset(&v, 0, sizeof(v));
      v.vertexBuffer = c->vb;     v.vertexOffset = c->vb_at;
      v.indexBuffer  = c->ib;     v.indexOffset  = c->ib_at;
      v.silBuffer    = c->sil;    v.silOffset    = c->sil_at;
      v.planeBuffer  = c->planes; v.planeOffset  = c->planes_at;
      v.numIndexes   = c->faces * 3;
      v.numSilEdges  = c->edges;
      v.shortIndexes = c->shorts;
      v.dotOrder     = (unsigned char)rnd(2);
      if (rnd(3) == 0)
      {
         /* as a surface that moves has them: written for this frame */
         q = vkb_ring_alloc(c->faces * 16, 16, &v.planeBuffer, &v.planeOffset);
         if (q)
            memcpy(q, caster_planes[which], c->faces * 16);
         q = vkb_ring_alloc(c->faces * 12, 4, &v.indexBuffer, &v.indexOffset);
         if (q)
            memcpy(q, caster_indexes[which], c->faces * 12);
         v.shortIndexes = 0;
      }
      for (k = 0; k < 3; k++)
         volumes[i].light[k] = v.lightOrigin[k] = rndf(-1.5f, 1.5f);
      volumes[i].light[3] = 0.0f;
      v.cullPlanes = rnd(2) ? rnd(64) : 0;
      for (p = 0; p < 6; p++)
      {
         for (k = 0; k < 3; k++)
            v.clipPlanes[p][k] = rndf(-1.0f, 1.0f);
         v.clipPlanes[p][3] = rndf(0.0f, 0.6f);
      }
      if (!vkb_shadow_queue(VOLUME_KEY(i), &v))
      {
         printf("FAILED  a volume was not taken\n");
         failures++;
      }
   }
}

static void make_everything(void)
{
   static const unsigned char none[16] = { 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255 };
   unsigned i;
   for (i = 0; i < TEXTURES; i++)
      tex[i] = make_texture(i % KINDS, 0, (enum vkb_filter)(i % VKB_FILTER_COUNT), (enum vkb_wrap)(i / 4 % 4), i == 7 ? 8 : 0);
   for (i = 0; i < CUBES; i++)
      cube[i] = make_texture(i == 1 ? 5 : 0, 1, i == 2 ? VKB_FILTER_NEAREST : VKB_FILTER_LINEAR, VKB_WRAP_CLAMP, 0);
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
   make_caster(0, 12, 20, 0);
   make_caster(1, 9, 16, 0);
   make_caster(2, 10, 14, 1);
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
      case VKB_PROGRAM_BUMPY_ENVIRONMENT:   return "ct";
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

/* the least depth a draw of the grid can have, in the window */
static float least_depth(const vkb_draw_block_t *b, float range)
{
   float least = 1.0f;
   unsigned i;
   for (i = 0; i < 9 * 9; i++)
   {
      const float *p = mesh[i].xyz, *m = b->modelMatrix;
      const float z = m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14];
      const float d = 0.9f * z / (0.3f * z + 1.2f);
      if (d < least)
         least = d;
   }
   return least * range - 0.001f;
}

static float depth_range_far = 1.0f;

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
      d.image[i] = u[i] == 'c' ? cube[rnd(CUBES)] : u[i] == 's' ? cur_color : u[i] == 'd' ? cur_depth
         : tex[u[i] == 'l' ? rnd(TEXTURES / VKB_FILTER_COUNT) * VKB_FILTER_COUNT + VKB_FILTER_LINEAR : rnd(TEXTURES)];
   if (is_post(program))
   {
      d.stateBits = GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHMASK | (solo || rnd(3) ? 0 : 0x20);
      vkb_draw_fullscreen(&d);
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
      if (num_volumes && rnd(4))
      {
         const unsigned i  = rnd(num_volumes);
         const caster_t *c = &casters[i % CASTERS];
         d.vertexBuffer = c->vb;
         d.vertexOffset = c->vb_at;
         d.indexBuffer  = d.indexOffset = d.indexCount = 0;
         d.shortIndexes = 0;
         d.shadowCaps   = (unsigned char)rnd(2);
         d.shadowVolume = vkb_shadow_find(VOLUME_KEY(i));
         memcpy(b.localLightOrigin, volumes[i].light, sizeof(b.localLightOrigin));
         if (!d.shadowVolume)
         {
            printf("FAILED  a volume that was queued is not in the frame\n");
            failures++;
            return;
         }
      }
      vkb_draw(&d);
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
      vkb_draw(&d);
      return;
   }
   d.cull      = (unsigned char)rnd(3);
   d.stateBits = rnd(4) ? 0 : GLS_DEPTHFUNC_ALWAYS;
   if (rnd(2))
      d.stateBits |= GLS_DEPTHMASK;
   if (!solo || rnd(3) == 0)
      if (rnd(2))
         d.stateBits |= src[rnd(8)] | dst[rnd(8)];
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
      d.depthBias[0] = rndf(-60000.0f, 60000.0f);
      d.depthBias[1] = rndf(-1.0f, 1.0f);
   }
   if (rnd(10) == 0)
      d.transmit = 1;
   if (rnd(4) == 0 && d.vertexBuffer == vb && d.indexCount == quad_indexes && !(d.stateBits & (GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHFUNC_EQUAL))
         && d.depthBias[0] == 0.0f && d.depthBias[1] == 0.0f && program != VKB_PROGRAM_SKYBOX)
   {
      const float least = least_depth(&b, depth_range_far);
      if (side && least > 0.0f)
         d.depthMin = least;
   }
   vkb_draw(&d);
}

/* A volume's faces of one winding into the stencil, whatever is in front
 * of them, and how many lie over each pixel in shades of its own: a
 * triangle too many or too few is seen. */
static void count_volume(unsigned w, unsigned h)
{
   static const float none[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
   const unsigned i  = rnd(num_volumes);
   const caster_t *c = &casters[i % CASTERS];
   vkb_draw_block_t b;
   vkb_draw_t d;
   unsigned k;
   vkb_clear(1, 1, 1, none, 128);
   memset(&d, 0, sizeof(d));
   fill_block(&b, w, h);
   memcpy(b.localLightOrigin, volumes[i].light, sizeof(b.localLightOrigin));
   d.block        = &b;
   d.program      = VKB_PROGRAM_SHADOW;
   d.layout       = VKB_VERTEX_SHADOW;
   d.vertexBuffer = c->vb;
   d.vertexOffset = c->vb_at;
   d.shadowVolume = vkb_shadow_find(VOLUME_KEY(i));
   d.shadowCaps   = (unsigned char)(rnd(4) != 0);
   d.cull         = (unsigned char)(1 + rnd(2));
   d.stencil      = VKB_STENCIL_SHADOW_PASS;
   d.stencilRef   = 128;
   d.stencilMask  = 255;
   d.stateBits    = 0x1e00u | GLS_DEPTHMASK | GLS_DEPTHFUNC_ALWAYS;
   vkb_draw(&d);
   memset(&d, 0, sizeof(d));
   memset(&b, 0, sizeof(b));
   identity(b.modelMatrix);
   b.modelMatrix[0] = b.modelMatrix[5] = 1.4f;
   d.block        = &b;
   d.program      = VKB_PROGRAM_ZFILL_OPAQUE;
   d.vertexBuffer = vb;
   d.vertexOffset = vb_at;
   d.indexBuffer  = ib;
   d.indexOffset  = ib_at;
   d.indexCount   = quad_indexes;
   d.stencil      = VKB_STENCIL_MARKED;
   d.stencilMask  = 255;
   d.stateBits    = GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHMASK;
   for (k = 0; k < 25; k++)
   {
      d.stencilRef = 128 - 12 + k;
      if (k == 12)
         continue;
      b.glColor[0] = (float)(k % 5) / 4.0f;
      b.glColor[1] = (float)(k / 5) / 4.0f;
      b.glColor[2] = 0.5f;
      b.glColor[3] = 1.0f;
      vkb_draw(&d);
   }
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
      vkb_draw_fullscreen(&d);
   else
   {
      printf("FAILED  no pass in place\n");
      failures++;
   }
   vkb_post_end();
}

static void frame(int n, int count)
{
   char name[16];
   const int solo   = n < SOLO * VKB_PROGRAM_COUNT;
   const int counts = VOLUMES && !solo && n < SOLO * VKB_PROGRAM_COUNT + COUNTS;
   const int kind   = solo || counts ? 0 : n % 4;
   const int p      = solo ? n / SOLO : 0;
   unsigned w = kind == 1 ? SCENE_W : W, h = kind == 1 ? SCENE_H : H, i, num;
   int before = failures;
   (void)count;

   cur_color  = colors[kind == 1];
   side_color = sides[kind == 1];
   queue_volumes(n % 40 == 39 ? MANY_VOLUMES : FRAME_VOLUMES);
   vkb_frame_handoff();
   if (!vkb_begin_frame(kind == 1 ? VKB_TARGET_SCENE : VKB_TARGET_FRAME, w, h, VKB_FORMAT_RGBA16F))
   {
      printf("FAILED  frame %d did not begin\n", n);
      failures++;
      return;
   }
   set_view(w, h);
   vkb_viewport(0, 0, (int)w, (int)h);
   vkb_scissor(0, 0, (int)w, (int)h);
   depth_range_far = 1.0f;
   vkb_depth_range(0.0f, 1.0f);
   ground(w, h);

   if (solo)
   {
      if (p == VKB_PROGRAM_HDR_COMPOSITE || p == VKB_PROGRAM_HDR_COMPOSITE_INPLACE)
         inplace();
      else if (is_post(p))
      {
         vkb_post_begin(post[0], 0, 0);
         draw(p, 1, W / 2, H / 2);
         vkb_post_end();
         vkb_post_begin(0, 0, 0);
         {
            vkb_draw_block_t b;
            vkb_draw_t d;
            memset(&d, 0, sizeof(d));
            fill_block(&b, W, H);
            d.block     = &b;
            d.program   = VKB_PROGRAM_BLIT;
            d.image[0]  = post[0];
            d.stateBits = GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHMASK;
            vkb_draw_fullscreen(&d);
         }
         vkb_post_end();
      }
      else
         draw(p, 1, w, h);
   }
   else if (counts)
      count_volume(w, h);
   else
   {
      num = 6 + rnd(30);
      for (i = 0; i < num; i++)
      {
         if (rnd(6) == 0)
         {
            int x = (int)rnd(w / 2), y = (int)rnd(h / 2), vw = 40 + (int)rnd(w / 2 - 40), vh = 40 + (int)rnd(h / 2 - 40);
            vkb_viewport(x, y, vw, vh);
            vkb_scissor(x + (int)rnd(20), y + (int)rnd(20), vw - (int)rnd(30), vh - (int)rnd(30));
            depth_range_far = rnd(2) ? 0.5f : 1.0f;
            vkb_depth_range(0.0f, depth_range_far);
         }
         else if (rnd(6) == 0)
         {
            vkb_viewport(0, 0, (int)w, (int)h);
            vkb_scissor(0, 0, (int)w, (int)h);
            depth_range_far = 1.0f;
            vkb_depth_range(0.0f, 1.0f);
         }
         if (rnd(9) == 0)
            vkb_copy_color(cur_color, 0, 0, W, H);
         if (rnd(9) == 0)
            vkb_copy_color_part(cur_color, 0, 0, W, H, 33, 47, 200, 150);
         if (rnd(9) == 0)
            vkb_copy_depth(cur_depth, 0, 0, W, H);
         if (rnd(12) == 0)
         {
            float c[4] = { 0.6f, 0.2f, 0.1f, 1.0f };
            int what = 1 + (int)rnd(7);
            vkb_clear(what & 1, what & 2, what & 4, c, 127);
         }
         if (rnd(12) == 0 && vkb_side_begin(side_color, side_depth))
         {
            float c[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            vkb_clear(1, 1, 1, c, 128);
            draw(a_program(), 0, W / 2, H / 2);
            draw(a_program(), 0, W / 2, H / 2);
            vkb_side_end();
         }
         if (rnd(10) == 0)
            vkb_flush();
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
         vkb_post_begin(post[0], 0, 0);
         vkb_draw_fullscreen(&d);
         d.program   = VKB_PROGRAM_HDR_DOWN_KARIS;
         d.image[0]  = post[0];
         vkb_post_begin(post[1], 0, 0);
         vkb_draw_fullscreen(&d);
         d.program   = VKB_PROGRAM_BLIT;
         d.image[0]  = vkb_image_scene_ref();
         vkb_post_begin(0, 0, 0);
         vkb_draw_fullscreen(&d);
         d.program   = VKB_PROGRAM_HDR_UP;
         d.image[0]  = post[1];
         d.stateBits |= 0x20;
         vkb_draw_fullscreen(&d);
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
   if (side)
      deko3d_present();
   else
      vk_show();
   vkb_presented();
   if (failures != before)
      printf("        (%s)\n", side ? "deko3d" : "Vulkan");
}

static void run(int which, int first, int frames, unsigned seed, int only)
{
   int i;
   side       = which;
   sync_index = 0;
   rng        = 0x12345u;
   vkb_set_capture_sink(sink);
   make_everything();
   dkgl_may_wait(!which);
   for (i = first; i < frames; i++)
   {
      rng = (seed * 65537u + (unsigned)i) * 2654435761u | 1u;
      if (only < 0 || i == only)
         frame(i, frames);
      sync_index = (sync_index + 1) % 3;
      if (which)
         dkgl_run(1);
   }
   /* the captures come at a handoff, once the GPU is past their frame */
   for (i = 0; i < 6; i++)
   {
      static const float c[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
      if (which)
         dkgl_run(0);
      else
         vkDeviceWaitIdle(device);
      vkb_frame_handoff();
      if (vkb_begin_frame(VKB_TARGET_FRAME, W, H, VKB_FORMAT_RGBA8))
      {
         vkb_clear(1, 1, 1, c, 128);
         vkb_end_frame();
         if (which)
            deko3d_present();
         else
            vk_show();
         vkb_presented();
      }
      sync_index = (sync_index + 1) % 3;
   }
   dkgl_may_wait(1);
}

int main(int argc, char **argv)
{
   const char *ppm = NULL, *shaders = "build/glsl";
   int frames = SOLO * VKB_PROGRAM_COUNT + COUNTS + 120, only = -1, i, wrong = 0;
   unsigned seed = 1;
   double worst = 0.0;
   int full = 0;

   for (i = 1; i < argc; i++)
   {
      if (!strncmp(argv[i], "frames=", 7))       frames  = atoi(argv[i] + 7);
      else if (!strncmp(argv[i], "seed=", 5))    seed    = (unsigned)atoi(argv[i] + 5);
      else if (!strncmp(argv[i], "only=", 5))    only    = atoi(argv[i] + 5);
      else if (!strncmp(argv[i], "ppm=", 4))     ppm     = argv[i] + 4;
      else if (!strcmp(argv[i], "full"))         full    = 1;
      else if (!strncmp(argv[i], "shaders=", 8)) shaders = argv[i] + 8;
      else
         return 2;
   }
   if (frames > MAX_PICTURES)
      frames = MAX_PICTURES;

   native_dispatch_select(NATIVE_DISPATCH_VULKAN);
   if (!vk_start())
   {
      printf("FAILED  Vulkan did not start\n");
      return 1;
   }
   if (!vkb_shadows_available())
   {
      printf("FAILED  Vulkan builds no shadow volumes\n");
      return 1;
   }
   if (full)
   {
      const int first = SOLO * VKB_PROGRAM_COUNT + COUNTS;
      run(0, first, first + 80, seed, -1);
      vkDeviceWaitIdle(device);
      i = (int)vkb_pipeline_count();
      vkb_shutdown();
      printf("a full table: %d pipelines: %s\n", i, i == 1024 && !failures ? "ok" : "FAILED");
      return i != 1024 || failures;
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

   native_dispatch_select(NATIVE_DISPATCH_DEKO3D);
   if (!dk_start(shaders))
   {
      printf("FAILED  deko3d did not start\n");
      return 1;
   }
   for (i = 0; i < frames; i += BATCH)
   {
      if (i && !deko3d_start(&dk, W, H))
      {
         printf("FAILED  deko3d did not start again\n");
         return 1;
      }
      have_shown = 0;
      run(1, i, i + BATCH < frames ? i + BATCH : frames, seed, only);
      if (vkb_shadows_available() != VOLUMES)
      {
         printf("FAILED  deko3d builds %s shadow volumes\n", VOLUMES ? "no" : "");
         failures++;
      }
      if (!have_shown)
      {
         printf("FAILED  the frontend was given no image\n");
         failures++;
      }
      vkb_shutdown();
   }
   dkgl_stop(dk.device);
   /* the frame's command buffer and the uploads', in every start */
   i = 2 * ((frames + BATCH - 1) / BATCH);
   if (dkgl_list_runs() > (unsigned)i)
   {
      printf("FAILED  deko3d took %u KB for lists where %d will do: what is past a list's first is lost\n", dkgl_list_runs(), i);
      failures++;
   }

   for (i = 0; i < frames; i++)
   {
      double off;
      if (only >= 0 && i != only)
         continue;
      off = difference(i);
      if (off > worst)
         worst = off;
      if (off < 0.0 || off > 100.0)
      {
         wrong++;
         if (i >= SOLO * VKB_PROGRAM_COUNT && i < SOLO * VKB_PROGRAM_COUNT + COUNTS)
            printf("FAILED  frame %d, a volume: ", i);
         else if (i < SOLO * VKB_PROGRAM_COUNT)
            printf("FAILED  frame %d, program %d: ", i, i / SOLO);
         else
            printf("FAILED  frame %d, of kind %d: ", i, i % 4);
         if (off < 0.0)
            printf("not there on %s\n", pictures[0][i].px ? "deko3d" : "Vulkan");
         else
            printf("%.0f pixels in 10000 are not Vulkan's\n", off);
      }
      if (ppm && (only >= 0 || off < 0.0 || off > 100.0))
      {
         write_ppm(ppm, i, 0);
         write_ppm(ppm, i, 1);
      }
   }
   printf("%d frames, %u draws, %u dispatches, %u draws in depth bounds, %d unlike Vulkan's, at worst %.1f pixels in 10000, %u deko3d errors: %s\n",
         frames, dkgl_draws, dkgl_dispatches, dkgl_bounded, wrong, worst, dkgl_errors, wrong || failures || dkgl_errors ? "FAILED" : "ok");
   return wrong || failures || dkgl_errors;
}
