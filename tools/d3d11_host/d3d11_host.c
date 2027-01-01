/*
 * d3d11_host: a headless libretro Direct3D 11 frontend for the core's
 * D3D11 renderer, the counterpart of vk_host and egl_host.
 *
 * It answers SET_HW_RENDER for RETRO_HW_CONTEXT_D3D11, hands the core
 * version 2 of retro_hw_render_interface_d3d11 when the core negotiates
 * it - the immediate context by turns, the frame's texture named
 * outright, three sync indices rotating as a frontend's would - and
 * after each frame the core presents copies the texture it set into host
 * memory to print a hash of it, as the other hosts do.  The frames are
 * read back fully synchronously; the harness measures correctness, not
 * speed.
 *
 *   d3d11_host <core.dll> <content> <frames> [key=value ...]
 *
 * then=<content>, up to eight of them, is loaded after the game before it
 * was unloaded, in the same copy of the core, and run for as many frames on
 * a device of its own: "game <n>" is printed ahead of its frames.
 *
 * key=value pairs answer the core's options; ppm=<file> writes the last
 * frame; from=<n> starts printing hashes at frame n; shots=<n>,<n>,...
 * with ppm=<prefix> writes those frames as <prefix>_<n>.ppm; allocs=<n>
 * fails the run when the core reports more than n renderer allocations
 * over its in-game frames, reads=<n> when the main thread read more than
 * n bytes from files over them.  Alpha is the frontend's to ignore and is
 * left out of the hash.
 * leads=<n> is a run-ahead by one from frame n on: the frame itself is not
 * shown, the one after it is, for what it is, and the state is put back.
 * restart=<n>,<k> does before frame n what RetroArch's driver does when it
 * is restarted under a core that asked for its context to be kept:
 * context_reset with no context_destroy, the interface at another address
 * and the old one wiped, the context's
 * state cleared, and k sync indices
 * from there on; a third number that is not 0 makes it another device.
 *
 * The interface's rules on the context lock are checked as the core runs:
 * set_texture only with the lock held, wait_sync_index only without it,
 * and the lock never held across video_refresh or a return from
 * retro_run.  The host exits 3 when one is broken, naming the first.
 *
 * Nothing compiles on the draw path: the core reports at unload how many
 * state objects it made at a draw rather than ahead of it, and the host
 * exits 3 unless that is 0.
 *
 * HOST_ADAPTER=warp asks for the software rasterizer instead of the
 * hardware adapter; HOST_SYS_DIR names the system and save directory.
 *
 * Windows, or Wine: built with mingw-w64 or MSVC.
 *   x86_64-w64-mingw32-gcc -std=c89 -O1 -g -o d3d11_host.exe d3d11_host.c -ld3d11 -ldxguid
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../neo/sys/libretro-common/include/libretro.h"
#include "../../neo/sys/libretro-common/include/libretro_d3d11.h"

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
static unsigned iface_max = RETRO_HW_RENDER_INTERFACE_D3D11_VERSION;
static struct retro_hw_render_interface_d3d11 iface;
/* where the core is given it: see restart= */
static struct retro_hw_render_interface_d3d11 iface_moved;
static int iface_is_moved;

static ID3D11Device *device;
static ID3D11DeviceContext *context;
static D3D_FEATURE_LEVEL feature_level;
static ID3D11Texture2D *staging;
static D3D11_TEXTURE2D_DESC staging_desc;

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

static ID3D11Texture2D *frame_texture;
static unsigned sync_index;
static unsigned sync_count = SYNC_COUNT;
static int restart_at = -1, restart_count = SYNC_COUNT, restart_new;

static unsigned fb_w = 640, fb_h = 480;
static unsigned frame_w, frame_h;
static int presented;
static int frame_index;
static int leads_from = -1, leads_hidden, leads_context, leads_running;   /* leads= */
/* the core asked to be unloaded: no more frames of this game are run */
static int shutdown_asked;
static int print_from;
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

static void iface_set_texture(void *handle, ID3D11Texture2D *texture)
{
   (void)handle;
   if (!context_held_here())
      contract("set_texture without the lock");
   frame_texture = texture;
}

static unsigned iface_get_sync_index(void *handle) { (void)handle; return sync_index; }
static unsigned iface_get_sync_index_mask(void *handle) { (void)handle; return (1u << sync_count) - 1; }
static void iface_wait_sync_index(void *handle)
{
   (void)handle;
   if (context_held_here())
      contract("wait_sync_index with the lock held");
}

static int make_device(void)
{
   static const D3D_FEATURE_LEVEL want[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
   const char *adapter = getenv("HOST_ADAPTER");
   D3D_DRIVER_TYPE type = adapter && !strcmp(adapter, "warp") ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
   HRESULT hr = D3D11CreateDevice(NULL, type, NULL, 0, want, 2, D3D11_SDK_VERSION,
         &device, &feature_level, &context);
   if (FAILED(hr))   /* a runtime that does not know 11_1 fails the whole list */
      hr = D3D11CreateDevice(NULL, type, NULL, 0, want + 1, 1, D3D11_SDK_VERSION,
            &device, &feature_level, &context);
   if (FAILED(hr))
   {
      fprintf(stderr, "d3d11_host: D3D11CreateDevice failed (0x%08lx)\n", (unsigned long)hr);
      return 0;
   }
   InitializeCriticalSection(&context_lock);

   memset(&iface, 0, sizeof(iface));
   iface.interface_type    = RETRO_HW_RENDER_INTERFACE_D3D11;
   iface.interface_version = iface_max < RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2
      ? iface_max : RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2;
   iface.handle            = &iface;
   iface.device            = device;
   iface.context           = context;
   iface.featureLevel      = feature_level;
   iface.D3DCompile        = NULL;
   iface.lock_context      = iface_lock_context;
   iface.unlock_context    = iface_unlock_context;
   iface.set_texture       = iface_set_texture;
   iface.get_sync_index      = iface_get_sync_index;
   iface.get_sync_index_mask = iface_get_sync_index_mask;
   iface.wait_sync_index     = iface_wait_sync_index;
   fprintf(stderr, "d3d11_host: feature level 0x%x, render interface version %u\n",
         (unsigned)feature_level, iface.interface_version);
   return 1;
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
   D3D11_TEXTURE2D_DESC desc;
   D3D11_MAPPED_SUBRESOURCE map;
   unsigned x, y;

   if (!frame_texture)
      return 0;
   ID3D11Texture2D_GetDesc(frame_texture, &desc);
   if (w > desc.Width)
      w = desc.Width;
   if (h > desc.Height)
      h = desc.Height;
   frame_w = w;
   frame_h = h;

   if (!staging || staging_desc.Width != desc.Width || staging_desc.Height != desc.Height
         || staging_desc.Format != desc.Format)
   {
      if (staging)
         ID3D11Texture2D_Release(staging);
      staging_desc                = desc;
      staging_desc.MipLevels      = 1;
      staging_desc.ArraySize      = 1;
      staging_desc.SampleDesc.Count = 1;
      staging_desc.SampleDesc.Quality = 0;
      staging_desc.Usage          = D3D11_USAGE_STAGING;
      staging_desc.BindFlags      = 0;
      staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      staging_desc.MiscFlags      = 0;
      staging = NULL;
      if (FAILED(ID3D11Device_CreateTexture2D(device, &staging_desc, NULL, &staging)))
         return 0;
   }

   EnterCriticalSection(&context_lock);
   context_used_by_host = 1;
   ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)staging, 0, 0, 0, 0,
         (ID3D11Resource *)frame_texture, 0, NULL);
   if (FAILED(ID3D11DeviceContext_Map(context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &map)))
   {
      LeaveCriticalSection(&context_lock);
      return 0;
   }
   for (y = 0; y < h; y++)
   {
      const unsigned char *src = (const unsigned char *)map.pData + (size_t)y * map.RowPitch;
      unsigned char *dst = pixels + (size_t)y * w * 4;
      for (x = 0; x < w; x++, dst += 4)
      {
         switch (desc.Format)
         {
            case DXGI_FORMAT_B8G8R8A8_UNORM:
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            case DXGI_FORMAT_B8G8R8X8_UNORM:
               dst[0] = src[x * 4 + 2]; dst[1] = src[x * 4 + 1]; dst[2] = src[x * 4 + 0]; dst[3] = src[x * 4 + 3];
               break;
            case DXGI_FORMAT_R10G10B10A2_UNORM:
            {
               unsigned long v = (unsigned long)src[x * 4] | ((unsigned long)src[x * 4 + 1] << 8)
                  | ((unsigned long)src[x * 4 + 2] << 16) | ((unsigned long)src[x * 4 + 3] << 24);
               dst[0] = (unsigned char)((v >> 2) & 255);
               dst[1] = (unsigned char)((v >> 12) & 255);
               dst[2] = (unsigned char)((v >> 22) & 255);
               dst[3] = 255;
               break;
            }
            case DXGI_FORMAT_R16G16B16A16_FLOAT:
            {
               const unsigned char *p = src + x * 8;
               dst[0] = (unsigned char)half_to_8((unsigned)p[0] | ((unsigned)p[1] << 8));
               dst[1] = (unsigned char)half_to_8((unsigned)p[2] | ((unsigned)p[3] << 8));
               dst[2] = (unsigned char)half_to_8((unsigned)p[4] | ((unsigned)p[5] << 8));
               dst[3] = 255;
               break;
            }
            default:   /* R8G8B8A8 and its sRGB form */
               dst[0] = src[x * 4 + 0]; dst[1] = src[x * 4 + 1]; dst[2] = src[x * 4 + 2]; dst[3] = src[x * 4 + 3];
               break;
         }
      }
   }
   ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)staging, 0);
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
      fprintf(stderr, "d3d11_host: frame %d: nothing to read back\n", frame_index);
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
   sync_index = (sync_index + 1) % sync_count;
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
      *(const char **)data = dir ? dir : "d3d11_host_sys";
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
      *(unsigned *)data = RETRO_HW_CONTEXT_D3D11;
      return true;
   case RETRO_ENVIRONMENT_SET_HW_RENDER:
   {
      struct retro_hw_render_callback *cb = (struct retro_hw_render_callback *)data;
      if (cb->context_type != RETRO_HW_CONTEXT_D3D11)
      {
         fprintf(stderr, "d3d11_host: the core asked for context type %d, not Direct3D 11\n", (int)cb->context_type);
         return false;
      }
      hw = *cb;
      have_hw = 1;
      return true;
   }
   case RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT:
   {
      struct retro_hw_render_context_negotiation_interface *probe =
         (struct retro_hw_render_context_negotiation_interface *)data;
      if (probe->interface_type != RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11)
         return false;
      /* HOST_IFACE=1 is a frontend that knows only version 1 */
      probe->interface_version = getenv("HOST_IFACE") && atoi(getenv("HOST_IFACE")) < 2
         ? 0 : RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11_VERSION;
      return true;
   }
   case RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE:
   {
      const struct retro_hw_render_context_negotiation_interface_d3d11 *neg =
         (const struct retro_hw_render_context_negotiation_interface_d3d11 *)data;
      if (neg->interface_type != RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11)
         return false;
      iface_max = neg->max_render_interface_version;
      return true;
   }
   case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE:
      if (!device)
         return false;
      *(const struct retro_hw_render_interface **)data = (const struct retro_hw_render_interface *)(iface_is_moved ? &iface_moved : &iface);
      return true;
   case RETRO_ENVIRONMENT_SHUTDOWN:
      shutdown_asked = 1;
      return true;
   case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE:
      if (data)
         *(int *)data = (leads_hidden ? 0 : RETRO_AV_ENABLE_VIDEO) | RETRO_AV_ENABLE_AUDIO;
      return 1;
   case RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT:
      if (data)
         *(int *)data = leads_context ? RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE
               : RETRO_SAVESTATE_CONTEXT_NORMAL;
      return 1;
   case RETRO_ENVIRONMENT_GET_EXECUTION_PHASE:
      if (data)
         *(int *)data = leads_running ? RETRO_EXECUTION_PHASE_SPECULATIVE
               : RETRO_EXECUTION_PHASE_RETAINED;
      return 1;
   case RETRO_ENVIRONMENT_GET_CAN_DUPE:
      *(bool *)data = true;
      return true;
   case RETRO_ENVIRONMENT_SET_GEOMETRY:
   case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
      return true;
   }
   return false;
}

/* restart=: see the top of the file */
static void driver_restart(void)
{
   if (restart_new)
   {
      ID3D11DeviceContext_Release(context);
      ID3D11Device_Release(device);
      if (staging)
         ID3D11Texture2D_Release(staging);
      staging = NULL;
      make_device();
   }
   ID3D11DeviceContext_ClearState(context);
   ID3D11DeviceContext_Flush(context);
   iface_moved        = iface;
   iface_moved.handle = &iface_moved;
   iface_is_moved     = 1;
   memset(&iface, 0, sizeof(iface));
   sync_count = (unsigned)restart_count <= SYNC_COUNT && restart_count > 0 ? (unsigned)restart_count : SYNC_COUNT;
   sync_index = 0;
   hw.context_reset();
}

/* ...and all of the host's own away with it.  What still holds the device
 * then is the core's, and was not let go of with the game. */
static void free_device(void)
{
   unsigned long left;
   if (staging)
      ID3D11Texture2D_Release(staging);
   ID3D11DeviceContext_ClearState(context);
   ID3D11DeviceContext_Flush(context);
   ID3D11DeviceContext_Release(context);
   left = ID3D11Device_Release(device);
   DeleteCriticalSection(&context_lock);
   memset(&iface, 0, sizeof(iface));
   memset(&iface_moved, 0, sizeof(iface_moved));
   staging             = NULL;
   device              = NULL;
   context             = NULL;
   context_core_thread = 0;
   iface_is_moved      = 0;
   have_hw       = 0;
   frame_texture = NULL;
   sync_index    = 0;
   if (left)
      fprintf(stderr, "d3d11_host: %lu references to the device are left\n", left);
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
   size_t (RETRO_CALLCONV *r_state_size)(void);
   bool (RETRO_CALLCONV *r_state)(void *, size_t);
   bool (RETRO_CALLCONV *r_restore)(const void *, size_t);
   void *state      = NULL;
   size_t state_len = 0;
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
      else if (!strcmp(argv[i], "restart"))
         sscanf(eq + 1, "%d,%d,%d", &restart_at, &restart_count, &restart_new);
      else if (!strcmp(argv[i], "leads"))
         leads_from = atoi(eq + 1);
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

   dll = LoadLibraryA(argv[1]);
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
   *(FARPROC *)&r_state_size = GetProcAddress(dll, "retro_serialize_size");
   *(FARPROC *)&r_state      = GetProcAddress(dll, "retro_serialize");
   *(FARPROC *)&r_restore    = GetProcAddress(dll, "retro_unserialize");
   *(FARPROC *)&r_unload = GetProcAddress(dll, "retro_unload_game");
   *(FARPROC *)&r_deinit = GetProcAddress(dll, "retro_deinit");
   if (!set_env || !r_init || !r_load || !r_run)
   {
      fprintf(stderr, "d3d11_host: %s is not a libretro core\n", argv[1]);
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
         fprintf(stderr, "d3d11_host: load failed\n");
         return 2;
      }
      if (!have_hw)
      {
         fprintf(stderr, "d3d11_host: the core asked for no hardware context\n");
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
         if (frame_index == restart_at)
            driver_restart();
         if (leads_from >= 0 && frame_index >= leads_from)
         {
            int ok;
            leads_hidden = 1;
            r_run();
            leads_hidden  = 0;
            leads_context = 1;
            if (!state_len)
               state = malloc((state_len = r_state_size()) + 1);
            ok = r_state(state, state_len);
            leads_context = 0;
            leads_running = 1;
            frame_index++;
            if (ok)
               r_run();
            frame_index--;
            leads_running = 0;
            leads_context = 1;
            if (!ok || !r_restore(state, state_len))
            {
               fprintf(stderr, "d3d11_host: a state was refused after frame %d\n", frame_index);
               return 3;
            }
            leads_context = 0;
         }
         else
            r_run();
         /* by either of the core's threads: the frame is over */
         if (context_depth > 0)
            contract("the lock held across a return from retro_run");
      }

      if (ppm_path && presented && !shots)
         write_ppm(ppm_path, frame_w, frame_h);
      if (shutdown_asked)
         fprintf(stderr, "d3d11_host: the core asked to shut down after frame %d\n", frame_index - 1);
      fprintf(stderr, "d3d11_host: %d frames run, %d presented\n", frame_index, presented);
      if (hw.context_destroy)
         hw.context_destroy();
      r_unload();
      r_deinit();
      free_device();
      if (contract_violations)
      {
         fprintf(stderr, "d3d11_host: the render interface's locking rules broken %ld times, first: %s\n",
               contract_violations, contract_first);
         return 3;
      }
      if (draw_path_pipelines < 0)
      {
         fprintf(stderr, "d3d11_host: the core did not report its draw path state objects\n");
         return 3;
      }
      if (owner_violations != 0)
      {
         fprintf(stderr, "d3d11_host: %ld ownership violations or staging spills (the core reports %s)\n",
               owner_violations, owner_violations < 0 ? "nothing" : "them");
         return 3;
      }
      if (draw_path_pipelines > 0)
      {
         fprintf(stderr, "d3d11_host: %ld state objects made on the draw path (the core must warm every one)\n",
               draw_path_pipelines);
         return 3;
      }
      if (reads_budget >= 0 && (game_reads < 0 || game_reads > reads_budget))
      {
         fprintf(stderr, "d3d11_host: %ld bytes read from files on the main thread over the in-game frames, %ld allowed\n",
               game_reads, reads_budget);
         return 3;
      }
      if (allocs_budget >= 0 && (game_allocs < 0 || game_allocs > allocs_budget))
      {
         fprintf(stderr, "d3d11_host: %ld renderer allocations over the in-game frames, %ld allowed\n",
               game_allocs, allocs_budget);
         return 3;
      }
   }
   return 0;
}
