/*
 * egl_host: a headless libretro frontend for comparing boom3's renderers.
 *
 * It creates the context the core asks for with SET_HW_RENDER - desktop GL
 * (compatibility or core, any version) or GLES 2, 3 or 3.x - on an EGL
 * display without a window (Mesa's surfaceless platform; llvmpipe needs no
 * GPU), hands the core an 8-bit framebuffer object with depth and stencil
 * as the frontend's framebuffer, runs the frames and prints a hash of each
 * frame the core presents.  Two runs of the same content and options with
 * different renderers must print the same hashes when the renderers are
 * bit-exact with each other on that driver.
 *
 *   egl_host <core.so> <content> <frames> [key=value ...]
 *
 * key=value pairs answer the core's options (doom_renderer=es31, ...);
 * ppm=<file> writes the last frame; from=<n> starts printing hashes at
 * frame n; shots=<n>,<n>,... with ppm=<prefix> writes those frames as
 * <prefix>_<n>.ppm; allocs=<n> fails the run when the core reports more
 * than n renderer allocations over its in-game frames, reads=<n> when the
 * main thread read more than n bytes from files over them; sound=1 prints
 * how much of the sound each frame brings, and a hash of it; unseen=<n> has
 * the core told from frame n on that two of every three frames are not
 * shown, and the third is to be the picture it is without; ahead=<n> is a
 * frontend's run-ahead from frame n on, a state, a frame nobody sees and the
 * state back ahead of every one, and is to print the same.  HOST_SYS_DIR in
 * the environment is the system and save directory.
 *
 * A core that asks to shut down (RETRO_ENVIRONMENT_SHUTDOWN) runs no more
 * frames: the host unloads it as a frontend would, and says so.
 *
 * Linux: Mesa's EGL and GL (libegl-dev libgl-dev libgles-dev).
 *   cc -std=c89 -O1 -g -o egl_host egl_host.c -ldl -lEGL -Wl,--no-as-needed -lm
 */
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "../../neo/sys/libretro-common/include/libretro.h"

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif
#ifndef EGL_OPENGL_ES3_BIT
#define EGL_OPENGL_ES3_BIT 0x40
#endif
#ifndef EGL_CONTEXT_MAJOR_VERSION
#define EGL_CONTEXT_MAJOR_VERSION 0x3098
#define EGL_CONTEXT_MINOR_VERSION 0x30FB
#define EGL_CONTEXT_OPENGL_PROFILE_MASK 0x30FD
#define EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT 0x00000001
#define EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT 0x00000002
#endif

/* the GL the host itself calls, through eglGetProcAddress */
typedef unsigned int GLuint_t;
typedef void (*gl_gen_t)(int, GLuint_t *);
typedef void (*gl_bind_t)(unsigned, GLuint_t);
typedef void (*gl_rbstorage_t)(unsigned, unsigned, int, int);
typedef void (*gl_fbrb_t)(unsigned, unsigned, unsigned, GLuint_t);
typedef void (*gl_teximage_t)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
typedef void (*gl_texparam_t)(unsigned, unsigned, int);
typedef void (*gl_fbtex_t)(unsigned, unsigned, unsigned, GLuint_t, int);
typedef unsigned (*gl_check_t)(unsigned);
typedef void (*gl_read_t)(int, int, int, int, unsigned, unsigned, void *);
typedef void (*gl_pixelstore_t)(unsigned, int);
typedef void *(*gl_fence_t)(unsigned, unsigned);
typedef unsigned (*gl_waitsync_t)(void *, unsigned, khronos_uint64_t);
typedef void (*gl_deletesync_t)(void *);

static gl_gen_t        pGenFramebuffers, pGenRenderbuffers, pGenTextures;
static gl_bind_t       pBindTexture;
static gl_teximage_t   pTexImage2D;
static gl_fence_t      pFenceSync;
static gl_waitsync_t   pClientWaitSync;
static gl_deletesync_t pDeleteSync;
static gl_texparam_t   pTexParameteri;
static gl_fbtex_t      pFramebufferTexture2D;
static gl_bind_t       pBindFramebuffer, pBindRenderbuffer;
static gl_rbstorage_t  pRenderbufferStorage;
static gl_fbrb_t       pFramebufferRenderbuffer;
static gl_check_t      pCheckFramebufferStatus;
static gl_read_t       pReadPixels;
static gl_pixelstore_t pPixelStorei;

#define MAX_OPTIONS 64
static const char *opt_key[MAX_OPTIONS];
static const char *opt_val[MAX_OPTIONS];
static int num_opts;
static const struct retro_core_option_v2_definition *core_options;

static struct retro_hw_render_callback hw;
static int have_hw;
static GLuint_t fbo, fbo_color, fbo_depth;
static unsigned fb_w = 640, fb_h = 480;
static unsigned frame_w, frame_h;
static int presented;
static int frame_index;
static int print_from;
static const char *ppm_path;
static const char *shots;
static unsigned char *pixels;
/* RETRO_PIXEL_FORMAT_SCRGB_RGBA16F: the frame is read back as linear
 * light relative to the 200-nit paper white the host reports, encoded
 * sRGB, so a renderer compares with another on the same picture */
static int scrgb;
static float *pixels_f;

static unsigned char srgb8(float lin)
{
   float v;
   if (lin <= 0.0f)
      return 0;
   if (lin >= 1.0f)
      return 255;
   v = lin <= 0.0031308f ? lin * 12.92f : 1.055f * (float)pow(lin, 1.0 / 2.4) - 0.055f;
   return (unsigned char)(v * 255.0f + 0.5f);
}
static EGLDisplay dpy;

static long draw_path_programs = -1;
static long game_allocs = -1;
static long game_reads = -1;
static long reads_budget = -1;
static long allocs_budget = -1;

static void log_cb(enum retro_log_level level, const char *fmt, ...)
{
   va_list ap;
   (void)level;
   /* the core's report at unload, "boom3: gl programs %u, made on the
    * draw path %u": its format string names it, its arguments are read
    * off the list the way vfprintf would */
   if (strstr(fmt, "made on the draw path %u"))
   {
      va_list ap2;
      va_start(ap2, fmt);
      (void)va_arg(ap2, unsigned);
      draw_path_programs = (long)va_arg(ap2, unsigned);
      va_end(ap2);
   }
   /* "boom3: game frames %u, heap allocations %u, renderer allocations %u, file bytes read %u" */
   if (strstr(fmt, "renderer allocations %u"))
   {
      va_list ap2;
      va_start(ap2, fmt);
      (void)va_arg(ap2, unsigned);
      (void)va_arg(ap2, unsigned);
      game_allocs = (long)va_arg(ap2, unsigned);
      game_reads  = (long)va_arg(ap2, unsigned);
      va_end(ap2);
   }
   va_start(ap, fmt);
   vfprintf(stderr, fmt, ap);
   va_end(ap);
}

static uintptr_t get_fb(void) { return fbo; }

static retro_proc_address_t get_proc(const char *sym)
{
   return (retro_proc_address_t)eglGetProcAddress(sym);
}

/* the frame into pixels */
static void read_frame(unsigned w, unsigned h)
{
   pBindFramebuffer(0x8CA8 /* GL_READ_FRAMEBUFFER */, fbo);
   pPixelStorei(0x0D05 /* GL_PACK_ALIGNMENT */, 1);
   if (scrgb)
   {
      unsigned i;
      pReadPixels(0, 0, (int)w, (int)h, 0x1908 /* GL_RGBA */, 0x1406 /* GL_FLOAT */, pixels_f);
      for (i = 0; i < w * h; i++)
      {
         pixels[i * 4 + 0] = srgb8(pixels_f[i * 4 + 0] * (80.0f / 200.0f));
         pixels[i * 4 + 1] = srgb8(pixels_f[i * 4 + 1] * (80.0f / 200.0f));
         pixels[i * 4 + 2] = srgb8(pixels_f[i * 4 + 2] * (80.0f / 200.0f));
         pixels[i * 4 + 3] = 255;
      }
      return;
   }
   pReadPixels(0, 0, (int)w, (int)h, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, pixels);
}

/* Two 32-bit FNV-1a lanes over the colour bytes (alpha is the frontend's
 * to ignore), printed as one 64-bit hex value. */
static int unseen_from = -1, frame_unseen;   /* unseen= */
static int ahead_from = -1, ahead_running, ahead_context; /* ahead= */

static void hash_frame(unsigned w, unsigned h, char out[17])
{
   unsigned long a = 2166136261UL;
   unsigned long b = 0x811c9dc5UL ^ 0x5bd1e995UL;
   unsigned i;
   read_frame(w, h);
   for (i = 0; i < w * h * 4; i++)
   {
      if ((i & 3) == 3)
         continue;
      a = ((a ^ pixels[i]) * 16777619UL) & 0xffffffffUL;
      b = ((b ^ pixels[i] ^ (i & 0xff)) * 16777619UL) & 0xffffffffUL;
   }
   sprintf(out, "%08lx%08lx", a, b);
}

static void write_ppm(unsigned w, unsigned h)
{
   FILE *f = fopen(ppm_path, "wb");
   int y;
   unsigned x;
   if (!f)
      return;
   fprintf(f, "P6 %u %u 255\n", w, h);
   for (y = (int)h - 1; y >= 0; y--)
      for (x = 0; x < w; x++)
         fwrite(pixels + ((unsigned)y * w + x) * 4, 1, 3, f);
   fclose(f);
}

/* A frontend shows its frames, and so the core is never more than two
 * ahead of the drawing.  Without this a software renderer is handed
 * hundreds of them, and the core stands still for seconds when something
 * waits for them all. */
static void show_frame(void)
{
   static void *shown[2];
   void **fence = &shown[presented & 1];
   if (!pFenceSync || !pClientWaitSync || !pDeleteSync)
      return;
   if (*fence)
   {
      pClientWaitSync(*fence, 1 /* GL_SYNC_FLUSH_COMMANDS_BIT */, ~(khronos_uint64_t)0);
      pDeleteSync(*fence);
   }
   *fence = pFenceSync(0x9117 /* GL_SYNC_GPU_COMMANDS_COMPLETE */, 0);
}

static void video_refresh(const void *data, unsigned w, unsigned h, size_t pitch)
{
   char hash[17];
   (void)pitch;
   if (data != RETRO_HW_FRAME_BUFFER_VALID)
      return;
   show_frame();
   presented++;
   frame_w = w;
   frame_h = h;
   if (frame_index >= print_from)
   {
      hash_frame(w, h, hash);
      printf("frame %d %ux%u %s\n", frame_index, w, h, hash);
   }
   if (shots && ppm_path)
   {
      const char *p = shots;
      while (p && *p)
      {
         if (atoi(p) == frame_index)
         {
            char name[512];
            const char *keep = ppm_path;
            sprintf(name, "%s_%d.ppm", keep, frame_index);
            read_frame(w, h);
            ppm_path = name;
            write_ppm(w, h);
            ppm_path = keep;
            break;
         }
         p = strchr(p, ',');
         if (p)
            p++;
      }
   }
}

/* sound=1: how much of the sound each frame brings, and a hash of it */
static int print_sound;
static void sound_line(const int16_t *d, size_t frames)
{
   unsigned long hash = 2166136261ul;
   size_t i;
   for (i = 0; i < frames * 2; i++)
      hash = ((hash ^ (unsigned long)(uint16_t)d[i]) * 16777619ul) & 0xfffffffful;
   printf("sound %d %lu %08lx\n", frame_index, (unsigned long)frames, hash);
}
static size_t audio_batch(const int16_t *d, size_t frames)
{
   if (print_sound)
      sound_line(d, frames);
   return frames;
}
static void audio_sample(int16_t l, int16_t r) { (void)l; (void)r; }
static void input_poll(void) { }
static int16_t input_state(unsigned a, unsigned b, unsigned c, unsigned d)
{ (void)a; (void)b; (void)c; (void)d; return 0; }

/* the HDR presentation contract a frontend with HDR output on hands the
 * core: a PQ swapchain, paper white 200 nits, peak 1000, accurate gamut */
static bool hdr_metadata(void *data)
{
   struct retro_hdr_metadata *md = (struct retro_hdr_metadata *)data;
   if (md->version != 1 || md->size < sizeof(*md))
      return false;
   md->output_mode      = 1;
   md->source_formats   = RETRO_HDR_SOURCE_FORMAT_HDR10_2101010 | RETRO_HDR_SOURCE_FORMAT_SCRGB_RGBA16F;
   md->paper_white_nits = 200.0f;
   md->max_nits         = 1000.0f;
   md->min_nits         = 0.0f;
   md->expand_gamut     = 0;
   md->color_primaries  = 9;
   md->transfer_function = 16;
   return true;
}

/* The display behind it, for GET_DISPLAY_METADATA: HOST_DISPLAY names its
 * primaries - p3 (the default), rec2020, rec709 - or none for a frontend
 * that knows nothing of its display.  Peak 1000 nits, from the EDID. */
static bool display_metadata(void *data)
{
   static const unsigned short prims[3][8] = {
      { 6800, 3200, 2650, 6900, 1500,  600, 3127, 3290 },  /* P3-D65  */
      { 7080, 2920, 1700, 7970, 1310,  460, 3127, 3290 },  /* Rec.2020 */
      { 6400, 3300, 3000, 6000, 1500,  600, 3127, 3290 }   /* Rec.709 */
   };
   struct retro_display_metadata *dm = (struct retro_display_metadata *)data;
   const char *which = getenv("HOST_DISPLAY");
   int sel = 0;
   unsigned i;
   if (dm->version != 1 || dm->size < sizeof(*dm))
      return false;
   dm->hdr.version = 1;
   dm->hdr.size    = sizeof(dm->hdr);
   if (!hdr_metadata(&dm->hdr))
      return false;
   if (which && !strcmp(which, "none"))
      return true;
   if (which && !strcmp(which, "rec2020"))
      sel = 1;
   else if (which && !strcmp(which, "rec709"))
      sel = 2;
   for (i = 0; i < 8; i++)
      dm->caps.primaries_xy[i] = prims[sel][i];
   dm->caps.peak_nits           = 1000.0f;
   dm->caps.max_frame_avg_nits  = 400.0f;
   dm->caps.supported_eotf_mask = 3;
   dm->caps.capability_source   = 2;
   return true;
}

static int shutdown_asked;

static bool env_cb(unsigned cmd, void *data)
{
   int i;
   switch (cmd & 0xffff)
   {
   case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
   {
      /* HOST_SURFACES names what the host offers beyond the SDR
       * surface: "hdr10", "scrgb" or both (the default), "none" */
      enum retro_pixel_format f = *(const enum retro_pixel_format *)data;
      const char *have = getenv("HOST_SURFACES");
      if (!have)
         have = "hdr10 scrgb";
      if (f == RETRO_PIXEL_FORMAT_SCRGB_RGBA16F && !strstr(have, "scrgb"))
         return false;
      if (f == RETRO_PIXEL_FORMAT_HDR10_2101010 && !strstr(have, "hdr10"))
         return false;
      scrgb = f == RETRO_PIXEL_FORMAT_SCRGB_RGBA16F;
      return true;
   }
   case RETRO_ENVIRONMENT_GET_HDR_METADATA & 0xffff:
      return hdr_metadata(data);
   case RETRO_ENVIRONMENT_GET_DISPLAY_METADATA & 0xffff:
      return display_metadata(data);
   case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
      ((struct retro_log_callback *)data)->log = log_cb;
      return true;
   case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
   case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
   {
      const char *dir = getenv("HOST_SYS_DIR");
      *(const char **)data = dir ? dir : "/tmp/egl_host_sys";
      return true;
   }
   case RETRO_ENVIRONMENT_GET_VARIABLE:
   {
      struct retro_variable *v = (struct retro_variable *)data;
      const struct retro_core_option_v2_definition *d;
      for (i = 0; i < num_opts; i++)
         if (!strcmp(v->key, opt_key[i]))
         {
            v->value = opt_val[i];
            return true;
         }
      /* else the default the core declared, as a frontend answers: a
       * core must not see an option unanswered */
      for (d = core_options; d && d->key; d++)
         if (!strcmp(v->key, d->key) && d->default_value)
         {
            v->value = d->default_value;
            return true;
         }
      v->value = NULL;
      return false;
   }
   case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
      *(unsigned *)data = 2;
      return true;
   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
      core_options = ((const struct retro_core_options_v2 *)data)->definitions;
      return true;
   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
      core_options = ((const struct retro_core_options_v2_intl *)data)->us->definitions;
      return true;
   case RETRO_ENVIRONMENT_SET_HW_RENDER:
   {
      struct retro_hw_render_callback *cb = (struct retro_hw_render_callback *)data;
      cb->get_current_framebuffer = get_fb;
      cb->get_proc_address = get_proc;
      hw = *cb;
      have_hw = 1;
      return true;
   }
   case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE & 0xffff:
      *(int *)data = (frame_unseen ? 0 : RETRO_AV_ENABLE_VIDEO) | RETRO_AV_ENABLE_AUDIO;
      return true;
   case RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT & 0xffff:
      *(int *)data = ahead_context ? RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE
            : RETRO_SAVESTATE_CONTEXT_NORMAL;
      return true;
   case RETRO_ENVIRONMENT_GET_EXECUTION_PHASE & 0xffff:
      *(int *)data = ahead_running ? RETRO_EXECUTION_PHASE_SPECULATIVE
            : RETRO_EXECUTION_PHASE_RETAINED;
      return true;
   case RETRO_ENVIRONMENT_GET_CAN_DUPE:
      *(bool *)data = true;
      return true;
   case RETRO_ENVIRONMENT_SHUTDOWN:
      shutdown_asked = 1;
      return true;
   case RETRO_ENVIRONMENT_SET_GEOMETRY:
   case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
      return true;
   }
   return false;
}

static EGLContext ctx;
static EGLSurface surf;

/* the context goes with the game, as a frontend's does */
static void free_context(void)
{
   eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
   eglDestroyContext(dpy, ctx);
   eglDestroySurface(dpy, surf);
   eglReleaseThread();
}

static int make_context(void)
{
   const char *client = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
   EGLConfig cfg;
   EGLint n = 0;
   EGLint cfg_attrs[] = { EGL_RENDERABLE_TYPE, 0, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
   EGLint ctx_attrs[16];
   int a = 0;
   static const EGLint pb[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
   int es = 0;
   unsigned major = hw.version_major, minor = hw.version_minor;

   switch (hw.context_type)
   {
   case RETRO_HW_CONTEXT_OPENGLES2:       es = 1; major = 2; minor = 0; break;
   case RETRO_HW_CONTEXT_OPENGLES3:       es = 1; major = 3; minor = 0; break;
   case RETRO_HW_CONTEXT_OPENGLES_VERSION: es = 1; break;
   case RETRO_HW_CONTEXT_OPENGL_CORE:     break;
   case RETRO_HW_CONTEXT_OPENGL:          if (!major) { major = 2; minor = 1; } break;
   default:
      fprintf(stderr, "egl_host: context type %d is not GL\n", (int)hw.context_type);
      return 0;
   }

   dpy = EGL_NO_DISPLAY;
   if (client && strstr(client, "EGL_MESA_platform_surfaceless"))
   {
      PFNEGLGETPLATFORMDISPLAYEXTPROC gpd =
         (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
      if (gpd)
         dpy = gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
   }
   if (dpy == EGL_NO_DISPLAY)
      dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
   if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, NULL, NULL))
      return 0;

   cfg_attrs[1] = es ? (major >= 3 ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_ES2_BIT) : EGL_OPENGL_BIT;
   eglBindAPI(es ? EGL_OPENGL_ES_API : EGL_OPENGL_API);
   if (!eglChooseConfig(dpy, cfg_attrs, &cfg, 1, &n) || n < 1)
      return 0;
   ctx_attrs[a++] = EGL_CONTEXT_MAJOR_VERSION;
   ctx_attrs[a++] = (EGLint)major;
   ctx_attrs[a++] = EGL_CONTEXT_MINOR_VERSION;
   ctx_attrs[a++] = (EGLint)minor;
   if (!es && (major > 3 || (major == 3 && minor >= 2)))
   {
      ctx_attrs[a++] = EGL_CONTEXT_OPENGL_PROFILE_MASK;
      ctx_attrs[a++] = hw.context_type == RETRO_HW_CONTEXT_OPENGL_CORE
         ? EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT : EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT;
   }
   ctx_attrs[a] = EGL_NONE;
   ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attrs);
   if (ctx == EGL_NO_CONTEXT)
      return 0;
   surf = eglCreatePbufferSurface(dpy, cfg, pb);
   if (!eglMakeCurrent(dpy, surf, surf, ctx))
      return 0;
   fprintf(stderr, "egl_host: %s %u.%u%s: %s\n", es ? "GLES" : "GL", major, minor,
         hw.context_type == RETRO_HW_CONTEXT_OPENGL_CORE ? " core" : "",
         (const char *)((const unsigned char *(*)(unsigned))eglGetProcAddress("glGetString"))(0x1F02));
   return 1;
}

static int make_framebuffer(void)
{
   pGenFramebuffers = (gl_gen_t)eglGetProcAddress("glGenFramebuffers");
   pGenRenderbuffers = (gl_gen_t)eglGetProcAddress("glGenRenderbuffers");
   pBindFramebuffer = (gl_bind_t)eglGetProcAddress("glBindFramebuffer");
   pBindRenderbuffer = (gl_bind_t)eglGetProcAddress("glBindRenderbuffer");
   pRenderbufferStorage = (gl_rbstorage_t)eglGetProcAddress("glRenderbufferStorage");
   pFramebufferRenderbuffer = (gl_fbrb_t)eglGetProcAddress("glFramebufferRenderbuffer");
   pCheckFramebufferStatus = (gl_check_t)eglGetProcAddress("glCheckFramebufferStatus");
   pReadPixels = (gl_read_t)eglGetProcAddress("glReadPixels");
   pGenTextures = (gl_gen_t)eglGetProcAddress("glGenTextures");
   pBindTexture = (gl_bind_t)eglGetProcAddress("glBindTexture");
   pTexImage2D = (gl_teximage_t)eglGetProcAddress("glTexImage2D");
   pTexParameteri = (gl_texparam_t)eglGetProcAddress("glTexParameteri");
   pFramebufferTexture2D = (gl_fbtex_t)eglGetProcAddress("glFramebufferTexture2D");
   pPixelStorei = (gl_pixelstore_t)eglGetProcAddress("glPixelStorei");
   pFenceSync = (gl_fence_t)eglGetProcAddress("glFenceSync");
   pClientWaitSync = (gl_waitsync_t)eglGetProcAddress("glClientWaitSync");
   pDeleteSync = (gl_deletesync_t)eglGetProcAddress("glDeleteSync");
   if (!pGenFramebuffers || !pReadPixels)
      return 0;
   pGenFramebuffers(1, &fbo);
   pBindFramebuffer(0x8D40 /* GL_FRAMEBUFFER */, fbo);
   /* An scRGB frame goes to a float texture, as a frontend attaches it;
    * HOST_FBO=renderbuffer keeps it a renderbuffer, which the core
    * cannot draw onto in place. */
   if (scrgb && pGenTextures && pTexImage2D && pFramebufferTexture2D
         && !(getenv("HOST_FBO") && !strcmp(getenv("HOST_FBO"), "renderbuffer")))
   {
      pGenTextures(1, &fbo_color);
      pBindTexture(0x0DE1 /* GL_TEXTURE_2D */, fbo_color);
      pTexImage2D(0x0DE1, 0, 0x881A /* GL_RGBA16F */, (int)fb_w, (int)fb_h, 0,
            0x1908 /* GL_RGBA */, 0x140B /* GL_HALF_FLOAT */, NULL);
      pTexParameteri(0x0DE1, 0x2801 /* GL_TEXTURE_MIN_FILTER */, 0x2601 /* GL_LINEAR */);
      pTexParameteri(0x0DE1, 0x2800 /* GL_TEXTURE_MAG_FILTER */, 0x2601);
      pFramebufferTexture2D(0x8D40, 0x8CE0 /* COLOR0 */, 0x0DE1, fbo_color, 0);
   }
   else
   {
      pGenRenderbuffers(1, &fbo_color);
      pBindRenderbuffer(0x8D41, fbo_color);
      pRenderbufferStorage(0x8D41, scrgb ? 0x881A /* GL_RGBA16F */ : 0x8058 /* GL_RGBA8 */,
            (int)fb_w, (int)fb_h);
      pFramebufferRenderbuffer(0x8D40, 0x8CE0 /* COLOR0 */, 0x8D41, fbo_color);
   }
   pGenRenderbuffers(1, &fbo_depth);
   pBindRenderbuffer(0x8D41, fbo_depth);
   pRenderbufferStorage(0x8D41, 0x88F0 /* GL_DEPTH24_STENCIL8 */, (int)fb_w, (int)fb_h);
   pFramebufferRenderbuffer(0x8D40, 0x821A /* DEPTH_STENCIL */, 0x8D41, fbo_depth);
   if (pCheckFramebufferStatus(0x8D40) != 0x8CD5)
      return 0;
   pixels = (unsigned char *)malloc(fb_w * fb_h * 4);
   if (scrgb)
      pixels_f = (float *)malloc(fb_w * fb_h * 4 * sizeof(float));
   return 1;
}

int main(int argc, char **argv)
{
   void *so;
   int frames, i;
   struct retro_game_info gi;
   struct retro_system_av_info av;
   void (*set_env)(retro_environment_t);
   void (*set_vid)(retro_video_refresh_t);
   void (*set_as)(retro_audio_sample_t);
   void (*set_ab)(retro_audio_sample_batch_t);
   void (*set_ip)(retro_input_poll_t);
   void (*set_is)(retro_input_state_t);
   void (*r_init)(void);
   bool (*r_load)(const struct retro_game_info *);
   void (*r_av)(struct retro_system_av_info *);
   void (*r_run)(void);
   void (*r_unload)(void);
   void (*r_deinit)(void);
   size_t (*r_state_size)(void);
   bool (*r_state)(void *, size_t);
   bool (*r_restore)(const void *, size_t);
   void *state      = NULL;
   size_t state_len = 0;

   if (argc < 4)
   {
      fprintf(stderr, "usage: %s <core.so> <content> <frames> [key=value ...]\n", argv[0]);
      return 2;
   }
   frames = atoi(argv[3]);
   for (i = 4; i < argc && num_opts < MAX_OPTIONS; i++)
   {
      char *eq = strchr(argv[i], '=');
      if (!eq)
         continue;
      *eq = '\0';
      if (!strcmp(argv[i], "unseen"))
         unseen_from = atoi(eq + 1);
      else if (!strcmp(argv[i], "ahead"))
         ahead_from = atoi(eq + 1);
      else if (!strcmp(argv[i], "ppm"))
         ppm_path = eq + 1;
      else if (!strcmp(argv[i], "shots"))
         shots = eq + 1;
      else if (!strcmp(argv[i], "allocs"))
         allocs_budget = atol(eq + 1);
      else if (!strcmp(argv[i], "reads"))
         reads_budget = atol(eq + 1);
      else if (!strcmp(argv[i], "sound"))
         print_sound = atoi(eq + 1);
      else if (!strcmp(argv[i], "from"))
         print_from = atoi(eq + 1);
      else
      {
         opt_key[num_opts] = argv[i];
         opt_val[num_opts] = eq + 1;
         num_opts++;
      }
   }

   so = dlopen(argv[1], RTLD_NOW);
   if (!so)
   {
      fprintf(stderr, "dlopen: %s\n", dlerror());
      return 2;
   }
   *(void **)&set_env  = dlsym(so, "retro_set_environment");
   *(void **)&set_vid  = dlsym(so, "retro_set_video_refresh");
   *(void **)&set_as   = dlsym(so, "retro_set_audio_sample");
   *(void **)&set_ab   = dlsym(so, "retro_set_audio_sample_batch");
   *(void **)&set_ip   = dlsym(so, "retro_set_input_poll");
   *(void **)&set_is   = dlsym(so, "retro_set_input_state");
   *(void **)&r_init   = dlsym(so, "retro_init");
   *(void **)&r_load   = dlsym(so, "retro_load_game");
   *(void **)&r_av     = dlsym(so, "retro_get_system_av_info");
   *(void **)&r_run    = dlsym(so, "retro_run");
   *(void **)&r_unload = dlsym(so, "retro_unload_game");
   *(void **)&r_deinit = dlsym(so, "retro_deinit");
   *(void **)&r_state_size = dlsym(so, "retro_serialize_size");
   *(void **)&r_state      = dlsym(so, "retro_serialize");
   *(void **)&r_restore    = dlsym(so, "retro_unserialize");

   set_env(env_cb);
   set_vid(video_refresh);
   set_as(audio_sample);
   set_ab(audio_batch);
   set_ip(input_poll);
   set_is(input_state);
   r_init();

   memset(&gi, 0, sizeof(gi));
   gi.path = argv[2];
   if (!r_load(&gi))
   {
      fprintf(stderr, "egl_host: load failed\n");
      return 2;
   }
   if (!have_hw)
   {
      fprintf(stderr, "egl_host: the core asked for no hardware context\n");
      return 2;
   }
   memset(&av, 0, sizeof(av));
   r_av(&av);
   if (av.geometry.max_width && av.geometry.max_height)
   {
      fb_w = av.geometry.max_width;
      fb_h = av.geometry.max_height;
   }
   if (!make_context() || !make_framebuffer())
   {
      fprintf(stderr, "egl_host: no context or framebuffer for what the core asked\n");
      return 2;
   }
   if (hw.context_reset)
      hw.context_reset();

   for (frame_index = 0; frame_index < frames && !shutdown_asked; frame_index++)
   {
      if (ahead_from >= 0 && frame_index >= ahead_from)
      {
         ahead_context = 1;
         if (!state_len)
            state = malloc((state_len = r_state_size()) + 1);
         if (!r_state(state, state_len))
         {
            fprintf(stderr, "egl_host: no state ahead of frame %d\n", frame_index);
            return 3;
         }
         ahead_context = 0;
         ahead_running = frame_unseen = 1;
         r_run();
         ahead_running = 0;
         ahead_context = 1;
         if (!r_restore(state, state_len))
         {
            fprintf(stderr, "egl_host: the state was refused at frame %d\n", frame_index);
            return 3;
         }
         ahead_context = 0;
      }
      frame_unseen = unseen_from >= 0 && frame_index >= unseen_from && (frame_index - unseen_from) % 3 != 2;
      r_run();
   }
   if (shutdown_asked)
   {
      fprintf(stderr, "egl_host: the core asked to shut down after frame %d\n", frame_index - 1);
      frames = frame_index;
   }

   if (ppm_path && presented && !shots)
   {
      read_frame(frame_w, frame_h);
      write_ppm(frame_w, frame_h);
   }
   fprintf(stderr, "egl_host: %d frames run, %d presented\n", frames, presented);
   if (hw.context_destroy)
      hw.context_destroy();
   r_unload();
   r_deinit();
   free_context();
   if (draw_path_programs < 0)
   {
      fprintf(stderr, "egl_host: the core did not report its draw path programs\n");
      return 3;
   }
   if (draw_path_programs > 0)
   {
      fprintf(stderr, "egl_host: %ld programs made on the draw path (the core must build every one at init or at the option change)\n",
            draw_path_programs);
      return 3;
   }
   if (reads_budget >= 0 && (game_reads < 0 || game_reads > reads_budget))
   {
      fprintf(stderr, "egl_host: %ld bytes read from files on the main thread over the in-game frames, %ld allowed\n",
            game_reads, reads_budget);
      return 3;
   }
   if (allocs_budget >= 0 && (game_allocs < 0 || game_allocs > allocs_budget))
   {
      fprintf(stderr, "egl_host: %ld renderer allocations over the in-game frames, %ld allowed\n",
            game_allocs, allocs_budget);
      return 3;
   }
   return 0;
}
