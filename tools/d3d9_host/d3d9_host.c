/*
 * d3d9_host: a headless libretro Direct3D 9 frontend for the core's
 * Direct3D 9 renderer, the counterpart of d3d11_host, vk_host and egl_host.
 *
 * It answers SET_HW_RENDER for RETRO_HW_CONTEXT_D3D9, hands the core
 * retro_hw_render_interface_d3d9 - its device by turns, the frame's
 * texture named outright, three sync indices rotating - and after each
 * frame the core presents reads the texture it set into host memory to
 * print a hash of it, as the other hosts do.  The frames are read back
 * fully synchronously; the harness measures correctness, not speed.
 *
 *   d3d9_host <core.dll> <content> <frames> [key=value ...]
 *
 * then=<content>, up to eight of them, is loaded after the game before it
 * was unloaded, in the same copy of the core, and run for as many frames on
 * a device of its own: "game <n>" is printed ahead of its frames.
 *
 * key=value pairs answer the core's options; ppm=<file> writes the last
 * frame; from=<n> starts printing hashes at frame n; shots=<n>,<n>,...
 * with ppm=<prefix> writes those frames as <prefix>_<n>.ppm; pad=from,to,id
 * holds a joypad button between two frames; reset=<n> resets the device
 * before frame n, with context_destroy and context_reset around it, as a
 * frontend does on a lost device, and fails the run if the reset is
 * refused because the core left a resource behind; allocs=<n> fails the run when
 * the core reports more than n renderer allocations over its in-game
 * frames, reads=<n> when the main thread read more than n bytes from files
 * over them.  Alpha is the frontend's to ignore and is left out of the
 * hash.
 *
 * The interface's rules on the lock are checked as the core runs:
 * set_texture only with the lock held, wait_sync_index only without it,
 * and the lock never held across video_refresh or a return from
 * retro_run.  The host exits 3 when one is broken, naming the first.
 *
 * The host is a frontend that uses its device between the core's turns:
 * after reading a frame back it leaves the render states, the targets and
 * the stages a frontend would leave changed, and says so through
 * lock_context, so a core that relies on what it set last frame draws
 * wrong here.
 *
 * HOST_SYS_DIR names the system and save directory.
 *
 * Windows, or Wine: built with mingw-w64 or MSVC.
 *   x86_64-w64-mingw32-gcc -std=c89 -O1 -g -o d3d9_host.exe d3d9_host.c -ld3d9
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../neo/sys/libretro-common/include/libretro.h"
#include "../../neo/sys/libretro-common/include/libretro_d3d9.h"

#define MAX_OPTIONS 64
#define SYNC_COUNT 3

static const char *opt_key[MAX_OPTIONS];
static const char *opt_val[MAX_OPTIONS];
static int num_opts;

static struct retro_hw_render_callback hw;
static int have_hw;
#define MAX_THEN 8
static const char *then_content[MAX_THEN];
static int num_then;
static struct retro_hw_render_interface_d3d9 iface;

static IDirect3D9 *d3d;
static IDirect3DDevice9 *device;
static IDirect3DSurface9 *backbuffer;
static IDirect3DSurface9 *staging;
static D3DSURFACE_DESC staging_desc;

/* the context, by turns */
static CRITICAL_SECTION context_lock;
static DWORD context_core_thread;   /* the thread that last released it */
static int context_used_by_host;
static int context_depth;           /* how many times the core holds it */
static DWORD context_holder;        /* the thread that does; the core has two */

/* whether the calling thread is the one holding the lock: the rules are
 * about the caller, and the core's other thread may rightly hold it */
static int context_held_here(void)
{
   return context_depth > 0 && context_holder == GetCurrentThreadId();
}
/* the interface's rules on when the lock may be held, broken */
static long contract_violations;
static const char *contract_first;

static void contract(const char *what)
{
   if (!contract_violations++)
      contract_first = what;
}

static IDirect3DTexture9 *frame_texture;
static unsigned sync_index;

static unsigned fb_w = 640, fb_h = 480;
static unsigned frame_w, frame_h;
static int presented;
static int frame_index;
/* the core asked to be unloaded: no more frames of this game are run */
static int shutdown_asked;
static int print_from;
static int reset_frame;
static const char *ppm_path;
static const char *shots;
static const struct retro_core_option_v2_definition *core_options;
static unsigned char *pixels;       /* RGBA8, top row first */

static long draw_path_pipelines = -1;
static long game_allocs = -1;
static long game_reads = -1;
static long reads_budget = -1;
static long owner_violations = -1;
static long allocs_budget = -1;

static void log_cb(enum retro_log_level level, const char *fmt, ...)
{
   va_list ap;
   (void)level;
   /* the core's report at unload, "boom3: %s pipelines %u, made on the
    * draw path %u": its format string names it, its arguments are read
    * off the list the way vfprintf would */
   if (strstr(fmt, "made on the draw path %u") && strstr(fmt, "%s pipelines"))
   {
      va_list ap2;
      va_start(ap2, fmt);
      (void)va_arg(ap2, const char *);
      (void)va_arg(ap2, unsigned);
      draw_path_pipelines = (long)va_arg(ap2, unsigned);
      va_end(ap2);
   }
   /* "boom3: %s ownership violations %u, staging spills %u" */
   if (strstr(fmt, "%s ownership violations %u"))
   {
      va_list ap2;
      va_start(ap2, fmt);
      (void)va_arg(ap2, const char *);
      owner_violations = (long)va_arg(ap2, unsigned);
      owner_violations += (long)va_arg(ap2, unsigned);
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
   fflush(stderr);
}

/* --- the render interface the core calls --------------------------------- */

static bool iface_lock_context(void *handle)
{
   bool used;
   (void)handle;
   EnterCriticalSection(&context_lock);
   /* the host draws nothing of its own, but it does read the frame back
    * with the context, which leaves the bindings alone and says so
    * anyway: a real frontend would have drawn its whole frame */
   used = context_used_by_host != 0;
   context_used_by_host = 0;
   context_holder = GetCurrentThreadId();
   context_depth++;
   return used;
}

static void iface_unlock_context(void *handle)
{
   (void)handle;
   if (!context_held_here())
   {
      contract("unlock_context without the lock");
      return;
   }
   if (!--context_depth)
      context_holder = 0;
   context_core_thread = GetCurrentThreadId();
   LeaveCriticalSection(&context_lock);
}

static void iface_set_texture(void *handle, LPDIRECT3DTEXTURE9 texture)
{
   (void)handle;
   if (!context_held_here())
      contract("set_texture without the lock");
   frame_texture = texture;
}

static unsigned iface_get_sync_index(void *handle) { (void)handle; return sync_index; }
static unsigned iface_get_sync_index_mask(void *handle) { (void)handle; return (1u << SYNC_COUNT) - 1; }
static void iface_wait_sync_index(void *handle)
{
   (void)handle;
   if (context_held_here())
      contract("wait_sync_index with the lock held");
}

static int make_device(void)
{
   D3DPRESENT_PARAMETERS pp;
   HWND window;
   HRESULT hr;

   d3d = Direct3DCreate9(D3D_SDK_VERSION);
   if (!d3d)
   {
      fprintf(stderr, "d3d9_host: Direct3DCreate9 failed\n");
      return 0;
   }
   window = CreateWindowExA(0, "STATIC", "d3d9_host", WS_POPUP, 0, 0, 64, 64, NULL, NULL,
         GetModuleHandleA(NULL), NULL);
   memset(&pp, 0, sizeof(pp));
   pp.Windowed         = TRUE;
   pp.SwapEffect       = D3DSWAPEFFECT_DISCARD;
   pp.BackBufferFormat = D3DFMT_UNKNOWN;
   pp.BackBufferWidth  = 64;
   pp.BackBufferHeight = 64;
   pp.hDeviceWindow    = window;
   hr = IDirect3D9_CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
         D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, &device);
   if (FAILED(hr) || !device)
   {
      fprintf(stderr, "d3d9_host: CreateDevice failed (0x%08lx)\n", (unsigned long)hr);
      return 0;
   }
   IDirect3DDevice9_GetRenderTarget(device, 0, &backbuffer);

   InitializeCriticalSection(&context_lock);

   memset(&iface, 0, sizeof(iface));
   iface.interface_type    = RETRO_HW_RENDER_INTERFACE_D3D9;
   iface.interface_version = RETRO_HW_RENDER_INTERFACE_D3D9_VERSION;
   iface.handle            = &iface;
   iface.device            = device;
   iface.D3DCompile        = NULL;
   iface.lock_context      = iface_lock_context;
   iface.unlock_context    = iface_unlock_context;
   iface.set_texture       = iface_set_texture;
   iface.get_sync_index      = iface_get_sync_index;
   iface.get_sync_index_mask = iface_get_sync_index_mask;
   iface.wait_sync_index     = iface_wait_sync_index;
   fprintf(stderr, "d3d9_host: render interface version %u\n", iface.interface_version);
   return 1;
}

/* What a frontend does with its device between the core's turns, as far as
 * the core can tell: its own target and its own states, left behind. */
static void use_device(void)
{
   unsigned i;

   if (backbuffer)
      IDirect3DDevice9_SetRenderTarget(device, 0, backbuffer);
   IDirect3DDevice9_SetDepthStencilSurface(device, NULL);
   IDirect3DDevice9_SetVertexShader(device, NULL);
   IDirect3DDevice9_SetPixelShader(device, NULL);
   IDirect3DDevice9_SetStreamSource(device, 0, NULL, 0, 0);
   IDirect3DDevice9_SetIndices(device, NULL);
   for (i = 0; i < 8; i++)
      IDirect3DDevice9_SetTexture(device, i, NULL);
   IDirect3DDevice9_SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE);
   IDirect3DDevice9_SetRenderState(device, D3DRS_ZWRITEENABLE, FALSE);
   IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
   IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHABLENDENABLE, TRUE);
   IDirect3DDevice9_SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
   IDirect3DDevice9_SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
   IDirect3DDevice9_SetRenderState(device, D3DRS_SCISSORTESTENABLE, FALSE);
   IDirect3DDevice9_SetRenderState(device, D3DRS_STENCILENABLE, FALSE);
   IDirect3DDevice9_SetRenderState(device, D3DRS_COLORWRITEENABLE, 0xf);
}

/* the core's frames are scRGB: set when it asks for that surface */
static int scrgb_frames;

static unsigned half_to_8(unsigned h)
{
   /* Half floats, clamped: enough to see the picture and to hash it.  An
    * scRGB frame is read relative to a 200-nit paper white and encoded
    * sRGB, as vk_host and egl_host read theirs, so the hosts' pictures
    * can be compared. */
   unsigned e = (h >> 10) & 31, m = h & 1023;
   double v;
   if (h & 0x8000)
      return 0;
   if (e == 0)
      v = (double)m / 1024.0 / 16384.0;
   else if (e == 31)
      return 255;
   else
   {
      v = 1.0 + (double)m / 1024.0;
      if (e >= 15) { unsigned k; for (k = 15; k < e; k++) v *= 2.0; }
      else         { unsigned k; for (k = e; k < 15; k++) v *= 0.5; }
   }
   if (scrgb_frames)
   {
      v *= 80.0 / 200.0;
      if (v < 1.0)
         v = v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
   }
   if (v > 1.0)
      v = 1.0;
   return (unsigned)(v * 255.0 + 0.5);
}

/* The frame the core set, into pixels as RGBA8. */
static int read_frame(unsigned w, unsigned h)
{
   D3DSURFACE_DESC desc;
   D3DLOCKED_RECT lr;
   IDirect3DSurface9 *surface = NULL;
   unsigned x, y;

   if (!frame_texture)
      return 0;
   if (FAILED(IDirect3DTexture9_GetLevelDesc(frame_texture, 0, &desc)))
      return 0;
   if (w > desc.Width)
      w = desc.Width;
   if (h > desc.Height)
      h = desc.Height;
   frame_w = w;
   frame_h = h;

   EnterCriticalSection(&context_lock);
   context_used_by_host = 1;

   if (!staging || staging_desc.Width != desc.Width || staging_desc.Height != desc.Height
         || staging_desc.Format != desc.Format)
   {
      if (staging)
         IDirect3DSurface9_Release(staging);
      staging      = NULL;
      staging_desc = desc;
      if (FAILED(IDirect3DDevice9_CreateOffscreenPlainSurface(device, desc.Width, desc.Height,
            desc.Format, D3DPOOL_SYSTEMMEM, &staging, NULL)))
      {
         LeaveCriticalSection(&context_lock);
         return 0;
      }
   }

   if (     FAILED(IDirect3DTexture9_GetSurfaceLevel(frame_texture, 0, &surface))
         || FAILED(IDirect3DDevice9_GetRenderTargetData(device, surface, staging))
         || FAILED(IDirect3DSurface9_LockRect(staging, &lr, NULL, D3DLOCK_READONLY)))
   {
      if (surface)
         IDirect3DSurface9_Release(surface);
      LeaveCriticalSection(&context_lock);
      return 0;
   }

   for (y = 0; y < h; y++)
   {
      const unsigned char *src = (const unsigned char *)lr.pBits + (size_t)y * (size_t)lr.Pitch;
      unsigned char *dst = pixels + (size_t)y * w * 4;
      for (x = 0; x < w; x++, dst += 4)
      {
         switch (desc.Format)
         {
            case D3DFMT_A2R10G10B10:
            case D3DFMT_A2B10G10R10:
            {
               unsigned long v = (unsigned long)src[x * 4] | ((unsigned long)src[x * 4 + 1] << 8)
                  | ((unsigned long)src[x * 4 + 2] << 16) | ((unsigned long)src[x * 4 + 3] << 24);
               const int rLow = desc.Format == D3DFMT_A2B10G10R10;
               dst[0] = (unsigned char)((v >> (rLow ? 2 : 22)) & 255);
               dst[1] = (unsigned char)((v >> 12) & 255);
               dst[2] = (unsigned char)((v >> (rLow ? 22 : 2)) & 255);
               dst[3] = 255;
               break;
            }
            case D3DFMT_A16B16G16R16F:
            {
               const unsigned char *p = src + x * 8;
               dst[0] = (unsigned char)half_to_8((unsigned)p[0] | ((unsigned)p[1] << 8));
               dst[1] = (unsigned char)half_to_8((unsigned)p[2] | ((unsigned)p[3] << 8));
               dst[2] = (unsigned char)half_to_8((unsigned)p[4] | ((unsigned)p[5] << 8));
               dst[3] = 255;
               break;
            }
            case D3DFMT_A8B8G8R8:
            case D3DFMT_X8B8G8R8:
               dst[0] = src[x * 4 + 0]; dst[1] = src[x * 4 + 1]; dst[2] = src[x * 4 + 2]; dst[3] = src[x * 4 + 3];
               break;
            default:   /* A8R8G8B8 and X8R8G8B8: blue first in memory */
               dst[0] = src[x * 4 + 2]; dst[1] = src[x * 4 + 1]; dst[2] = src[x * 4 + 0]; dst[3] = src[x * 4 + 3];
               break;
         }
      }
   }
   IDirect3DSurface9_UnlockRect(staging);
   IDirect3DSurface9_Release(surface);
   use_device();
   LeaveCriticalSection(&context_lock);
   return 1;
}

/* Two 32-bit FNV-1a lanes over the colour bytes, as the other hosts print. */
static void hash_frame(char out[17])
{
   unsigned long a = 2166136261UL;
   unsigned long b = 0x811c9dc5UL ^ 0x5bd1e995UL;
   unsigned i;
   for (i = 0; i < frame_w * frame_h * 4; i++)
   {
      if ((i & 3) == 3)
         continue;
      a = ((a ^ pixels[i]) * 16777619UL) & 0xffffffffUL;
      b = ((b ^ pixels[i] ^ (i & 0xff)) * 16777619UL) & 0xffffffffUL;
   }
   sprintf(out, "%08lx%08lx", a, b);
}

static void write_ppm(const char *path, unsigned w, unsigned h)
{
   FILE *f = fopen(path, "wb");
   unsigned x, y;
   if (!f)
      return;
   fprintf(f, "P6 %u %u 255\n", w, h);
   for (y = 0; y < h; y++)
      for (x = 0; x < w; x++)
         fwrite(pixels + ((size_t)y * w + x) * 4, 1, 3, f);
   fclose(f);
}

static void RETRO_CALLCONV video_refresh(const void *data, unsigned w, unsigned h, size_t pitch)
{
   char hash[17];
   (void)pitch;
   if (context_held_here())
      contract("video_refresh with the lock held");
   if (data != RETRO_HW_FRAME_BUFFER_VALID)
      return;
   presented++;
   if (!read_frame(w, h))
   {
      fprintf(stderr, "d3d9_host: frame %d: nothing to read back\n", frame_index);
      return;
   }
   if (frame_index >= print_from)
   {
      hash_frame(hash);
      printf("frame %d %ux%u %s\n", frame_index, frame_w, frame_h, hash);
      fflush(stdout);
   }
   if (shots && ppm_path)
   {
      const char *p = shots;
      while (p && *p)
      {
         if (atoi(p) == frame_index)
         {
            char name[512];
            sprintf(name, "%s_%d.ppm", ppm_path, frame_index);
            write_ppm(name, frame_w, frame_h);
            break;
         }
         p = strchr(p, ',');
         if (p)
            p++;
      }
   }
   sync_index = (sync_index + 1) % SYNC_COUNT;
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
static size_t RETRO_CALLCONV audio_batch(const int16_t *d, size_t frames)
{
   if (print_sound)
      sound_line(d, frames);
   return frames;
}
static void RETRO_CALLCONV audio_sample(int16_t l, int16_t r) { (void)l; (void)r; }
static void RETRO_CALLCONV input_poll(void) { }
/* pad=from,to,id: a joypad button (its RETRO_DEVICE_ID_JOYPAD number) held
 * between two frames, as vk_host takes it */
#define PAD_HOLDS 64
static struct { int from, to, id; } pad_holds[PAD_HOLDS];
static int pad_hold_count;
static int16_t RETRO_CALLCONV input_state(unsigned a, unsigned b, unsigned c, unsigned d)
{
   int i;
   (void)c;
   if (a == 0 && b == RETRO_DEVICE_JOYPAD)
      for (i = 0; i < pad_hold_count; i++)
         if ((int)d == pad_holds[i].id && frame_index >= pad_holds[i].from
               && frame_index < pad_holds[i].to)
            return 1;
   return 0;
}

static bool RETRO_CALLCONV env_cb(unsigned cmd_id, void *data)
{
   int i;
   switch (cmd_id)
   {
   case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
   {
      /* HOST_SURFACES names what the host offers beyond the SDR
       * surface: "hdr10", "scrgb" or both, "none" (the default here) */
      enum retro_pixel_format f = *(const enum retro_pixel_format *)data;
      const char *have = getenv("HOST_SURFACES");
      if (!have)
         have = "none";
      if (f == RETRO_PIXEL_FORMAT_SCRGB_RGBA16F && !strstr(have, "scrgb"))
         return false;
      if (f == RETRO_PIXEL_FORMAT_HDR10_2101010 && !strstr(have, "hdr10"))
         return false;
      scrgb_frames = (f == RETRO_PIXEL_FORMAT_SCRGB_RGBA16F);
      return true;
   }
   case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
      ((struct retro_log_callback *)data)->log = log_cb;
      return true;
   case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
   case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
   {
      const char *dir = getenv("HOST_SYS_DIR");
      *(const char **)data = dir ? dir : "d3d9_host_sys";
      return true;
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
   case RETRO_ENVIRONMENT_GET_VARIABLE:
   {
      /* the command line's value, else the default the core declared,
       * as a frontend answers: a core must not see an option unanswered */
      struct retro_variable *v = (struct retro_variable *)data;
      const struct retro_core_option_v2_definition *d;
      for (i = 0; i < num_opts; i++)
         if (!strcmp(v->key, opt_key[i]))
         {
            v->value = opt_val[i];
            return true;
         }
      for (d = core_options; d && d->key; d++)
         if (!strcmp(v->key, d->key) && d->default_value)
         {
            v->value = d->default_value;
            return true;
         }
      v->value = NULL;
      return false;
   }
   case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER:
      *(unsigned *)data = RETRO_HW_CONTEXT_D3D9;
      return true;
   case RETRO_ENVIRONMENT_SET_HW_RENDER:
   {
      struct retro_hw_render_callback *cb = (struct retro_hw_render_callback *)data;
      if (cb->context_type != RETRO_HW_CONTEXT_D3D9)
      {
         fprintf(stderr, "d3d9_host: the core asked for context type %d, not Direct3D 9\n", (int)cb->context_type);
         return false;
      }
      hw = *cb;
      have_hw = 1;
      return true;
   }
   case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE:
      if (!device)
         return false;
      *(const struct retro_hw_render_interface **)data = (const struct retro_hw_render_interface *)&iface;
      return true;
   case RETRO_ENVIRONMENT_SHUTDOWN:
      shutdown_asked = 1;
      return true;
   case RETRO_ENVIRONMENT_GET_CAN_DUPE:
      *(bool *)data = true;
      return true;
   case RETRO_ENVIRONMENT_SET_GEOMETRY:
   case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
      return true;
   }
   return false;
}

/* ...and all of the host's own away with it.  What still holds the device
 * then is the core's, and was not let go of with the game. */
static void free_device(void)
{
   unsigned long left;
   if (staging)
      IDirect3DSurface9_Release(staging);
   if (backbuffer)
      IDirect3DSurface9_Release(backbuffer);
   left = IDirect3DDevice9_Release(device);
   IDirect3D9_Release(d3d);
   DeleteCriticalSection(&context_lock);
   memset(&iface, 0, sizeof(iface));
   staging             = NULL;
   backbuffer          = NULL;
   device              = NULL;
   d3d                 = NULL;
   context_core_thread = 0;
   have_hw       = 0;
   frame_texture = NULL;
   sync_index    = 0;
   if (left)
      fprintf(stderr, "d3d9_host: %lu references to the device are left\n", left);
}

/* A fault in the core or under it: where, as a module and an offset, and
 * the return addresses on the stack that lie in the core, which with the
 * core's symbols is most of a backtrace.  Then out, with a code of its
 * own, so a run under Wine does not sit in its debugger. */
static HMODULE core_dll;

static LONG WINAPI on_fault(EXCEPTION_POINTERS *info)
{
   MEMORY_BASIC_INFORMATION mbi;
   char name[MAX_PATH];
   const void *at = info->ExceptionRecord->ExceptionAddress;

   name[0] = 0;
   memset(&mbi, 0, sizeof(mbi));
   if (VirtualQuery(at, &mbi, sizeof(mbi)) && mbi.AllocationBase)
      GetModuleFileNameA((HMODULE)mbi.AllocationBase, name, sizeof(name));
   fprintf(stderr, "d3d9_host: fault 0x%08lx at %s+0x%lx, frame %d\n",
         (unsigned long)info->ExceptionRecord->ExceptionCode, name[0] ? name : "?",
         (unsigned long)((const char *)at - (const char *)mbi.AllocationBase), frame_index);
#ifdef _WIN64
   if (core_dll && VirtualQuery((const void *)core_dll, &mbi, sizeof(mbi)))
   {
      const char *base = (const char *)core_dll;
      const DWORD64 *sp = (const DWORD64 *)info->ContextRecord->Rsp;
      int i, shown = 0;

      for (i = 0; i < 2048 && shown < 24; i++)
      {
         MEMORY_BASIC_INFORMATION here;

         if (!(i & 511) && (!VirtualQuery(sp + i, &here, sizeof(here)) || here.State != MEM_COMMIT))
            break;
         if (VirtualQuery((const void *)(size_t)sp[i], &here, sizeof(here))
               && here.AllocationBase == (void *)core_dll && (here.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE)))
         {
            fprintf(stderr, "d3d9_host:   core+0x%lx\n", (unsigned long)((const char *)(size_t)sp[i] - base));
            shown++;
         }
      }
   }
#endif
   fflush(stderr);
   ExitProcess(4);
   return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char **argv)
{
   HMODULE dll;
   int frames, i, game;
   struct retro_game_info gi;
   struct retro_system_av_info av;
   void (RETRO_CALLCONV *set_env)(retro_environment_t);
   void (RETRO_CALLCONV *set_vid)(retro_video_refresh_t);
   void (RETRO_CALLCONV *set_as)(retro_audio_sample_t);
   void (RETRO_CALLCONV *set_ab)(retro_audio_sample_batch_t);
   void (RETRO_CALLCONV *set_ip)(retro_input_poll_t);
   void (RETRO_CALLCONV *set_is)(retro_input_state_t);
   void (RETRO_CALLCONV *r_init)(void);
   bool (RETRO_CALLCONV *r_load)(const struct retro_game_info *);
   void (RETRO_CALLCONV *r_av)(struct retro_system_av_info *);
   void (RETRO_CALLCONV *r_run)(void);
   void (RETRO_CALLCONV *r_unload)(void);
   void (RETRO_CALLCONV *r_deinit)(void);

   if (argc < 4)
   {
      fprintf(stderr, "usage: %s <core.dll> <content> <frames> [key=value ...]\n", argv[0]);
      return 2;
   }
   frames = atoi(argv[3]);
   for (i = 4; i < argc && num_opts < MAX_OPTIONS; i++)
   {
      char *eq = strchr(argv[i], '=');
      if (!eq)
         continue;
      *eq = '\0';
      if (!strcmp(argv[i], "then"))
      {
         if (num_then < MAX_THEN)
            then_content[num_then++] = eq + 1;
      }
      else if (!strcmp(argv[i], "pad"))
      {
         if (pad_hold_count < PAD_HOLDS && sscanf(eq + 1, "%d,%d,%d", &pad_holds[pad_hold_count].from,
               &pad_holds[pad_hold_count].to, &pad_holds[pad_hold_count].id) == 3)
            pad_hold_count++;
      }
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
      else if (!strcmp(argv[i], "reset"))
         reset_frame = atoi(eq + 1);
      else
      {
         opt_key[num_opts] = argv[i];
         opt_val[num_opts] = eq + 1;
         num_opts++;
      }
   }

   SetUnhandledExceptionFilter(on_fault);
   dll = LoadLibraryA(argv[1]);
   core_dll = dll;
   if (!dll)
   {
      fprintf(stderr, "LoadLibrary %s: error %lu\n", argv[1], (unsigned long)GetLastError());
      return 2;
   }
   *(FARPROC *)&set_env  = GetProcAddress(dll, "retro_set_environment");
   *(FARPROC *)&set_vid  = GetProcAddress(dll, "retro_set_video_refresh");
   *(FARPROC *)&set_as   = GetProcAddress(dll, "retro_set_audio_sample");
   *(FARPROC *)&set_ab   = GetProcAddress(dll, "retro_set_audio_sample_batch");
   *(FARPROC *)&set_ip   = GetProcAddress(dll, "retro_set_input_poll");
   *(FARPROC *)&set_is   = GetProcAddress(dll, "retro_set_input_state");
   *(FARPROC *)&r_init   = GetProcAddress(dll, "retro_init");
   *(FARPROC *)&r_load   = GetProcAddress(dll, "retro_load_game");
   *(FARPROC *)&r_av     = GetProcAddress(dll, "retro_get_system_av_info");
   *(FARPROC *)&r_run    = GetProcAddress(dll, "retro_run");
   *(FARPROC *)&r_unload = GetProcAddress(dll, "retro_unload_game");
   *(FARPROC *)&r_deinit = GetProcAddress(dll, "retro_deinit");
   if (!set_env || !r_init || !r_load || !r_run)
   {
      fprintf(stderr, "d3d9_host: %s is not a libretro core\n", argv[1]);
      return 2;
   }

   set_env(env_cb);
   set_vid(video_refresh);
   set_as(audio_sample);
   set_ab(audio_batch);
   set_ip(input_poll);
   set_is(input_state);
   for (game = 0; game <= num_then; game++)
   {
      r_init();

      memset(&gi, 0, sizeof(gi));
      gi.path = game ? then_content[game - 1] : argv[2];
      if (num_then)
         printf("game %d\n", game);
      if (!r_load(&gi))
      {
         fprintf(stderr, "d3d9_host: load failed\n");
         return 2;
      }
      if (!have_hw)
      {
         fprintf(stderr, "d3d9_host: the core asked for no hardware context\n");
         return 2;
      }
      memset(&av, 0, sizeof(av));
      r_av(&av);
      if (av.geometry.max_width && av.geometry.max_height)
      {
         fb_w = av.geometry.max_width;
         fb_h = av.geometry.max_height;
      }
      free(pixels);
      pixels = (unsigned char *)malloc((size_t)fb_w * fb_h * 4);
      if (!make_device())
         return 2;
      if (hw.context_reset)
         hw.context_reset();

      presented           = 0;
      draw_path_pipelines = -1;
      owner_violations    = -1;
      game_reads          = -1;
      game_allocs         = -1;
      shutdown_asked      = 0;
      for (frame_index = 0; frame_index < frames && !shutdown_asked; frame_index++)
      {
         if (frame_index == reset_frame && reset_frame > 0)
         {
            /* What a frontend does when it has to reset a plain Direct3D 9
             * device - V-Sync switched, the device lost: context_destroy,
             * where the core lets go of everything in the default pool, the
             * reset, which fails if it did not, and context_reset. */
            D3DPRESENT_PARAMETERS pp;
            HRESULT hr;

            if (hw.context_destroy)
               hw.context_destroy();
            frame_texture = NULL;
            if (staging)
               IDirect3DSurface9_Release(staging);
            staging = NULL;
            if (backbuffer)
               IDirect3DSurface9_Release(backbuffer);
            backbuffer = NULL;
            memset(&pp, 0, sizeof(pp));
            pp.Windowed         = TRUE;
            pp.SwapEffect       = D3DSWAPEFFECT_DISCARD;
            pp.BackBufferFormat = D3DFMT_UNKNOWN;
            pp.BackBufferWidth  = 64;
            pp.BackBufferHeight = 64;
            hr = IDirect3DDevice9_Reset(device, &pp);
            fprintf(stderr, "d3d9_host: device reset at frame %d: %s (0x%08lx)\n", frame_index,
                  SUCCEEDED(hr) ? "ok" : "FAILED - the core left something in the default pool",
                  (unsigned long)hr);
            if (FAILED(hr))
               contract("a default pool resource alive after context_destroy");
            IDirect3DDevice9_GetRenderTarget(device, 0, &backbuffer);
            context_used_by_host = 1;
            if (hw.context_reset)
               hw.context_reset();
         }
         r_run();
         /* by either of the core's threads: the frame is over */
         if (context_depth > 0)
            contract("the lock held across a return from retro_run");
      }

      if (ppm_path && presented && !shots)
         write_ppm(ppm_path, frame_w, frame_h);
      if (shutdown_asked)
         fprintf(stderr, "d3d9_host: the core asked to shut down after frame %d\n", frame_index - 1);
      fprintf(stderr, "d3d9_host: %d frames run, %d presented\n", frame_index, presented);
      if (hw.context_destroy)
         hw.context_destroy();
      r_unload();
      r_deinit();
      free_device();
      if (contract_violations)
      {
         fprintf(stderr, "d3d9_host: the render interface's locking rules broken %ld times, first: %s\n",
               contract_violations, contract_first);
         return 3;
      }
      if (draw_path_pipelines < 0)
      {
         fprintf(stderr, "d3d9_host: the core did not report its draw path state objects\n");
         return 3;
      }
      if (owner_violations != 0)
      {
         fprintf(stderr, "d3d9_host: %ld ownership violations or staging spills (the core reports %s)\n",
               owner_violations, owner_violations < 0 ? "nothing" : "them");
         return 3;
      }
      if (draw_path_pipelines > 0)
      {
         fprintf(stderr, "d3d9_host: %ld state objects made on the draw path (the core must warm every one)\n",
               draw_path_pipelines);
         return 3;
      }
      if (reads_budget >= 0 && (game_reads < 0 || game_reads > reads_budget))
      {
         fprintf(stderr, "d3d9_host: %ld bytes read from files on the main thread over the in-game frames, %ld allowed\n",
               game_reads, reads_budget);
         return 3;
      }
      if (allocs_budget >= 0 && (game_allocs < 0 || game_allocs > allocs_budget))
      {
         fprintf(stderr, "d3d9_host: %ld renderer allocations over the in-game frames, %ld allowed\n",
               game_allocs, allocs_budget);
         return 3;
      }
   }
   return 0;
}
