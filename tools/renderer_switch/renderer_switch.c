/*
 * renderer_switch: one game after another in the same copy of the core, each
 * on a renderer of its own.
 *
 * Where a core is linked into the frontend, or is just not let go of, what
 * the last game left in its variables is there for the next.  The hosts
 * beside this one each serve one kind of context, and their then= loads the
 * next game on the same one.  Here they take turns: each is built as a
 * module with its main() by the name of host_main, loaded for its turn and
 * unloaded after it, so that it starts from nothing itself, while the core
 * is held loaded over all of them.
 *
 *   renderer_switch <core> <out> <turn> [<turn> ...]
 *
 * A turn is one argument, "<host module>|<content>|<frames>|<key=value>|...",
 * the options being the host's.  What the host prints goes to <out>.<n>, n
 * from 0, and <out>.<n>.sys is its system and save directory.  The exit
 * code is that of the first host that did not end with 0.
 *
 * check.sh runs each turn alone and then all of them, and compares.
 */
#ifndef _WIN32
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#define SWITCH_OPEN(path)      ((void *)LoadLibraryA(path))
#define SWITCH_CLOSE(module)   FreeLibrary((HMODULE)(module))
#define SWITCH_PUTENV(s)       _putenv(s)
#else
#include <dlfcn.h>
#define SWITCH_OPEN(path)      dlopen(path, RTLD_NOW | RTLD_LOCAL)
#define SWITCH_CLOSE(module)   dlclose(module)
#define SWITCH_PUTENV(s)       putenv(s)
#endif

#define SWITCH_ARGS 64
#define SWITCH_PATH 4096

typedef int (*host_main_t)(int, char **);

/* putenv keeps the string itself */
static char switch_dir[SWITCH_PATH + 32];

static host_main_t switch_host_main(void *module)
{
   host_main_t host_main = NULL;
#ifdef _WIN32
   FARPROC found = GetProcAddress((HMODULE)module, "host_main");
#else
   void *found   = dlsym(module, "host_main");
#endif
   memcpy(&host_main, &found, sizeof(host_main));
   return host_main;
}

static int switch_turn(char *core, const char *out, int turn, char *spec)
{
   static char name[SWITCH_PATH + 32];
   char *args[SWITCH_ARGS + 1];
   char *next, *module_path;
   host_main_t host_main = NULL;
   void *module;
   int count = 0;
   int code;

   module_path   = spec;
   args[count++] = module_path;
   args[count++] = core;
   for (next = strchr(spec, '|'); next && count < SWITCH_ARGS; next = strchr(next, '|'))
   {
      *next++       = '\0';
      args[count++] = next;
   }
   args[count] = NULL;
   if (count < 4)
   {
      fprintf(stderr, "renderer_switch: turn %d has no content or no frames\n", turn);
      return 2;
   }

   if (strlen(out) >= SWITCH_PATH)
      return 2;
   sprintf(switch_dir, "HOST_SYS_DIR=%s.%d.sys", out, turn);
   SWITCH_PUTENV(switch_dir);
   sprintf(name, "%s.%d", out, turn);
   if (!freopen(name, "w", stdout))
   {
      fprintf(stderr, "renderer_switch: %s cannot be written\n", name);
      return 2;
   }

   module = SWITCH_OPEN(module_path);
   if (module)
      host_main = switch_host_main(module);
   if (!host_main)
   {
      fprintf(stderr, "renderer_switch: no host in %s\n", module_path);
      return 2;
   }
   code = host_main(count, args);
   /* a module on Windows can have a buffer of its own */
   fflush(NULL);
   SWITCH_CLOSE(module);
   fprintf(stderr, "renderer_switch: turn %d, %s: %d\n", turn, module_path, code);
   return code;
}

int main(int argc, char **argv)
{
   void *core;
   int i;

   if (argc < 4)
   {
      fprintf(stderr, "usage: %s <core> <out> <turn> [<turn> ...]\n", argv[0]);
      return 2;
   }
   /* held for as long as this runs: a host's own handle is one more */
   core = SWITCH_OPEN(argv[1]);
   if (!core)
   {
      fprintf(stderr, "renderer_switch: %s cannot be loaded\n", argv[1]);
      return 2;
   }
   for (i = 3; i < argc; i++)
   {
      int code = switch_turn(argv[1], argv[2], i - 3, argv[i]);
      if (code)
         return code;
   }
   return 0;
}
