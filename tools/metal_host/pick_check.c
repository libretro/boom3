/*
 * pick_check: which hardware context the core asks for.
 *
 *   pick_check <core> [alone]
 *
 * Loads a core built with the Metal renderer and, for each video driver a
 * frontend may prefer and each value of the Renderer option, takes note of
 * the context retro_load_game asks for.  It stops there: no context is
 * given and no game is started, so it needs none.  `alone` is a core built
 * with HAVE_OPENGL=0, which asks for Metal whatever is preferred.
 *
 * Each case is a process of its own: the core is loaded once a process.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <dlfcn.h>
#include <unistd.h>
#include <sys/wait.h>
#include "libretro.h"

static unsigned preferred;
static const char *option;
static char here[] = ".";

static void quiet(enum retro_log_level level, const char *fmt, ...) { (void)level; (void)fmt; }

static bool environ_cb(unsigned cmd, void *data)
{
   switch (cmd)
   {
      case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER:
         *(unsigned *)data = preferred;
         return true;
      case RETRO_ENVIRONMENT_GET_VARIABLE:
      {
         struct retro_variable *var = (struct retro_variable *)data;
         if (var->key && !strcmp(var->key, "doom_renderer"))
         {
            var->value = option;
            return option != NULL;
         }
         return false;
      }
      case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
         ((struct retro_log_callback *)data)->log = quiet;
         return true;
      case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
         *(const char **)data = here;
         return true;
      case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
         return true;
      case RETRO_ENVIRONMENT_SET_HW_RENDER:
         _exit((int)((struct retro_hw_render_callback *)data)->context_type);
      default:
         return false;
   }
}

static void video(const void *p, unsigned w, unsigned h, size_t pitch) { (void)p; (void)w; (void)h; (void)pitch; }
static size_t audio(const int16_t *p, size_t n) { (void)p; return n; }
static void poll(void) { }
static int16_t state(unsigned a, unsigned b, unsigned c, unsigned d) { (void)a; (void)b; (void)c; (void)d; return 0; }

static int ask(const char *core)
{
   int status;
   pid_t pid = fork();
   if (pid == 0)
   {
      struct retro_game_info game;
      void *lib = dlopen(core, RTLD_NOW);
      if (!lib)
      {
         printf("%s\n", dlerror());
         fflush(stdout);
         _exit(200);
      }
      ((void (*)(retro_environment_t))dlsym(lib, "retro_set_environment"))(environ_cb);
      ((void (*)(retro_video_refresh_t))dlsym(lib, "retro_set_video_refresh"))(video);
      ((void (*)(retro_audio_sample_batch_t))dlsym(lib, "retro_set_audio_sample_batch"))(audio);
      ((void (*)(retro_input_poll_t))dlsym(lib, "retro_set_input_poll"))(poll);
      ((void (*)(retro_input_state_t))dlsym(lib, "retro_set_input_state"))(state);
      ((void (*)(void))dlsym(lib, "retro_init"))();
      memset(&game, 0, sizeof(game));
      game.path = "base/pak000.pk4";
      ((bool (*)(const struct retro_game_info *))dlsym(lib, "retro_load_game"))(&game);
      _exit(201);
   }
   if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status))
      return -1;
   return WEXITSTATUS(status);
}

int main(int argc, char **argv)
{
   static const struct { unsigned preferred; const char *option; unsigned want; } cases[] =
   {
      { RETRO_HW_CONTEXT_METAL,       "auto",   RETRO_HW_CONTEXT_METAL },
      { RETRO_HW_CONTEXT_METAL,       NULL,     RETRO_HW_CONTEXT_METAL },
      { RETRO_HW_CONTEXT_OPENGL,      "metal",  RETRO_HW_CONTEXT_METAL },
      { RETRO_HW_CONTEXT_OPENGL,      "auto",   RETRO_HW_CONTEXT_OPENGL },
      { RETRO_HW_CONTEXT_OPENGL_CORE, "auto",   RETRO_HW_CONTEXT_OPENGL_CORE },
      { RETRO_HW_CONTEXT_VULKAN,      "auto",   RETRO_HW_CONTEXT_VULKAN },
      { RETRO_HW_CONTEXT_METAL,       "vulkan", RETRO_HW_CONTEXT_VULKAN },
      { RETRO_HW_CONTEXT_METAL,       "arb2",   RETRO_HW_CONTEXT_OPENGL }
   };
   const int alone = argc > 2 && !strcmp(argv[2], "alone");
   unsigned i, failed = 0;
   if (argc < 2)
      return 2;
   for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
   {
      const int want = alone ? RETRO_HW_CONTEXT_METAL : (int)cases[i].want;
      int got;
      preferred = cases[i].preferred;
      option    = cases[i].option;
      fflush(stdout);
      got = ask(argv[1]);
      printf("%s  driver %u, option %s: context %d%s\n", got == want ? "ok    " : "FAILED",
            preferred, option ? option : "(none)", got, got == want ? "" : ", not the one wanted");
      failed += got != want;
   }
   return failed != 0;
}
