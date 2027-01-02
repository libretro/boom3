/*
 * link_host: two to four consoles, each the core drawn by its own vk_host,
 * joined by a cable - the libretro link interface with every end in one
 * process.
 *
 *   link_host <core.so> <content 0> <content 1> <frames> <out dir> [arg ...]
 *
 * content=<path>, once or twice, is for a third console and a fourth.
 *
 * An argument "0:key=value" to "3:key=value" goes to that console's vk_host
 * (see there: options, ppm=, shots=, pad=, stick=), one without a number to
 * all.  plug=<frame> and pull=<frame> put the cable in and take it out at
 * that frame; it is in from the start unless the first of them is a plug.
 * nolink=1 answers no link interface at all.
 *
 * lag=<ms> makes the cable a network: what is sent comes that much later, and
 * up to jitter=<ms> more.  stall=<every>,<ms> holds everything back for that
 * long once every so many frames, as a packet that was lost does to what
 * comes after it.  Nothing overtakes, and a run still repeats exactly.
 *
 * Each console is loaded from its own copy of the core and of vk_host, so
 * none sees another's statics, and runs on its own thread; only one of them
 * ever runs, and it changes at an advance that has to wait for another
 * console, so a run repeats exactly.  Each one's output goes to
 * <out dir>/<n>.txt.
 *
 * This is the smallest bus that keeps the interface's rules for a few ports.
 * RetroArch's own is libretro-common/link; samples/link/harness there hosts
 * the same consoles on it.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../neo/sys/libretro-common/include/libretro.h"

#define CONSOLES    4
#define MAX_ARGS    1024
#define MAX_EVENTS  64
#define FOREVER     1.0e18

typedef int (*console_main_t)(bool (*)(void *), int, char **);

struct message
{
   struct message *next;
   double lands;              /* seconds */
   size_t len;
   unsigned from;
   unsigned char data[RETRO_LINK_MAX_PAYLOAD];
};

/* also what the core holds as its handle */
struct console
{
   unsigned index;
   int argc;
   char *argv[MAX_ARGS];
   int log;
   console_main_t run;
   int result;

   bool attached;
   double rate;
   double local, promise, granted;
   double span;
   bool in_frame;
   long frame;                /* frames started with the port attached */
   bool cabled, told;
   struct message *head, *tail;
   unsigned long sent, received, bytes;
};

static struct console consoles[CONSOLES];
static unsigned console_count = 2;
static struct { long frame; bool plug; } events[MAX_EVENTS];
static int event_count;
static bool no_link;
static double net_lag, net_jitter, net_stall;       /* seconds */
static long net_stall_every;
static unsigned long net_seed = 1;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t turned = PTHREAD_COND_INITIALIZER;
static unsigned turn;
static bool finished[CONSOLES];

static struct console *current(void)
{
   return &consoles[turn];
}

static void take_output(void)
{
   dup2(current()->log, 1);
   dup2(current()->log, 2);
}

/* Lets another console run until this one is let. */
static void hand_over(struct console *c, unsigned to)
{
   unsigned self = c->index;
   if (finished[to])
      return;
   fflush(stdout);
   fflush(stderr);
   pthread_mutex_lock(&lock);
   turn = to;
   pthread_cond_broadcast(&turned);
   while (turn != self)
      pthread_cond_wait(&turned, &lock);
   pthread_mutex_unlock(&lock);
   take_output();
}

static bool cable_at(long frame)
{
   bool in = !(event_count && events[0].plug);
   int i;
   for (i = 0; i < event_count; i++)
      if (events[i].frame <= frame)
         in = events[i].plug;
   return in;
}

/* When what is sent at a moment is there. */
static double net_lands(const struct console *c, double at)
{
   if (net_lag <= 0.0 && net_jitter <= 0.0 && net_stall <= 0.0)
      return at;
   net_seed = net_seed * 1103515245ul + 12345ul;
   at      += net_lag + net_jitter * (double)((net_seed >> 16) & 0x7fff) / 32768.0;
   if (net_stall_every && c->frame % net_stall_every < (long)(net_stall * 60.0))
      at   += net_stall - (double)(c->frame % net_stall_every) / 60.0;
   return at;
}

static void drop_messages(struct console *c)
{
   while (c->head)
   {
      struct message *m = c->head;
      c->head = m->next;
      free(m);
   }
   c->tail = NULL;
}

/* --- the interface -------------------------------------------------------- */

static retro_link_port_t *RETRO_CALLCONV link_attach(unsigned port,
      const char *id, uint64_t rate)
{
   struct console *c = current();
   (void)id;
   if (port || !rate)
      return NULL;
   c->attached = true;
   c->rate     = (double)rate;
   return (retro_link_port_t *)c;
}

static void RETRO_CALLCONV link_detach(retro_link_port_t *handle)
{
   struct console *c = (struct console *)handle;
   c->attached = false;
   c->cabled   = false;
   drop_messages(c);
}

static int RETRO_CALLCONV link_peers(retro_link_port_t *handle, unsigned *count)
{
   struct console *c = (struct console *)handle;
   if (count)
      *count = c->cabled ? console_count : 0;
   return c->cabled ? (int)c->index : -1;
}

static bool RETRO_CALLCONV link_send(retro_link_port_t *handle, uint64_t tick,
      unsigned to, const void *buf, size_t len)
{
   struct console *c     = (struct console *)handle;
   double at             = (double)tick / c->rate;
   unsigned k;
   if (len > RETRO_LINK_MAX_PAYLOAD || (!buf && len))
      return false;
   if (at + 1.0e-9 < c->local)
   {
      fprintf(stderr, "link_host: console %u sent into the past\n", c->index);
      exit(4);
   }
   if (at < c->promise)
      at = c->promise;
   if (!c->cabled)
      return true;
   if (to != RETRO_LINK_BROADCAST && (to == c->index || to >= console_count))
      return false;
   at       = net_lands(c, at);
   for (k = 0; k < console_count; k++)
   {
      struct console *other = &consoles[k];
      struct message *m;
      double lands          = at;
      if (k == c->index || (to != RETRO_LINK_BROADCAST && to != k)
            || !other->attached)
         continue;
      m        = (struct message *)calloc(1, sizeof(*m));
      if (other->tail && lands < other->tail->lands)
         lands = other->tail->lands;
      m->lands = lands;
      m->len   = len;
      m->from  = c->index;
      if (len)
         memcpy(m->data, buf, len);
      if (other->tail)
         other->tail->next = m;
      else
         other->head = m;
      other->tail = m;
   }
   c->sent++;
   c->bytes += (unsigned long)len;
   return true;
}

static struct message *ready(struct console *c)
{
   return c->head && c->head->lands < c->granted - 1.0e-9 ? c->head : NULL;
}

static const void *RETRO_CALLCONV link_peek(retro_link_port_t *handle,
      uint64_t *tick, unsigned *from, size_t *len)
{
   struct console *c = (struct console *)handle;
   struct message *m = ready(c);
   if (len)
      *len = m ? m->len : 0;
   if (!m)
      return NULL;
   if (tick)
      *tick = (uint64_t)(m->lands * c->rate + 0.5);
   if (from)
      *from = m->from;
   return m->data;
}

static bool RETRO_CALLCONV link_recv(retro_link_port_t *handle, uint64_t *tick,
      unsigned *from, void *buf, size_t *len)
{
   struct console *c = (struct console *)handle;
   struct message *m = ready(c);
   size_t max        = len ? *len : 0;
   if (!link_peek(handle, tick, from, len))
      return false;
   if (buf)
   {
      if (max < m->len)
         return false;
      memcpy(buf, m->data, m->len);
   }
   c->head = m->next;
   if (!c->head)
      c->tail = NULL;
   free(m);
   c->received++;
   return true;
}

static uint64_t RETRO_CALLCONV link_advance(retro_link_port_t *handle,
      uint64_t local, uint64_t safe, uint64_t request, uint32_t *wake)
{
   struct console *c     = (struct console *)handle;
   double want           = (double)request / c->rate;
   unsigned k;

   if (request > safe)
   {
      fprintf(stderr, "link_host: console %u asks past its promise\n", c->index);
      exit(4);
   }
   c->local   = (double)local / c->rate;
   c->promise = (double)safe / c->rate;
   if (request == local)
   {
      c->in_frame = false;    /* the frame-end publish asks for nothing */
      return request;
   }
   if (!c->frame && c->index + 1 < console_count)
      hand_over(c, c->index + 1); /* the next one loads: they start together */
   if (!c->in_frame)
   {
      bool in     = cable_at(c->frame);
      for (k = 0; k < console_count; k++)
         in       = in && consoles[k].attached;
      c->in_frame = true;
      c->frame++;
      if (in != c->cabled)
      {
         drop_messages(c);
         c->cabled = in;
         c->told   = false;
      }
   }
   if (wake)
   {
      *wake   = c->told ? RETRO_LINK_WAKE_NONE : RETRO_LINK_WAKE_TOPOLOGY;
      c->told = true;
   }
   /* the consoles keep in step with the cable out as well, so that a frame
    * number means the same moment on both */
   for (k = 0; k < console_count; k++)
      while (!finished[k] && k != c->index && consoles[k].attached
            && consoles[k].promise + 1.0e-9 < want)
         hand_over(c, k);
   c->granted = want;
   if (wake && ready(c))
      *wake |= RETRO_LINK_WAKE_MESSAGE;
   return c->cabled ? request : RETRO_LINK_UNBOUNDED;
}

static void RETRO_CALLCONV link_advance_multi(
      struct retro_link_wait *const *waits, unsigned count)
{
   unsigned i;
   for (i = 0; i < count; i++)
      waits[i]->grant = link_advance(waits[i]->handle, waits[i]->local_tick,
            waits[i]->safe_tick, waits[i]->request_tick, &waits[i]->wake_flags);
}

static bool link_env(void *data)
{
   struct retro_link_interface *iface = (struct retro_link_interface *)data;
   if (no_link || !iface || !iface->interface_version)
      return false;
   iface->interface_version = RETRO_LINK_INTERFACE_VERSION;
   iface->attach            = link_attach;
   iface->detach            = link_detach;
   iface->peers             = link_peers;
   iface->send_msg          = link_send;
   iface->recv_msg          = link_recv;
   iface->advance           = link_advance;
   iface->advance_multi     = link_advance_multi;
   iface->peek              = link_peek;
   return true;
}

/* --- all of them ------------------------------------------------------ */

static void *console_thread(void *data)
{
   struct console *c = (struct console *)data;
   unsigned k;
   pthread_mutex_lock(&lock);
   while (turn != c->index)
      pthread_cond_wait(&turned, &lock);
   pthread_mutex_unlock(&lock);
   take_output();
   c->result = c->run(link_env, c->argc, c->argv);
   fflush(stdout);
   fflush(stderr);
   pthread_mutex_lock(&lock);
   finished[c->index] = true;
   for (k = 0; k < console_count; k++)
      if (!finished[k])
         turn = k;
   pthread_cond_broadcast(&turned);
   pthread_mutex_unlock(&lock);
   return NULL;
}

static bool copy_file(const char *from, const char *to)
{
   static char block[1 << 16];
   FILE *in  = fopen(from, "rb");
   FILE *out = fopen(to, "wb");
   size_t n;
   if (!in || !out)
   {
      fprintf(stderr, "link_host: cannot copy %s to %s\n", from, to);
      return false;
   }
   while ((n = fread(block, 1, sizeof(block), in)) > 0)
      fwrite(block, 1, n, out);
   fclose(in);
   fclose(out);
   return true;
}

static char *text(const char *a, const char *b)
{
   char *s = (char *)malloc(strlen(a) + strlen(b) + 1);
   strcpy(s, a);
   strcat(s, b);
   return s;
}

int main(int argc, char **argv)
{
   pthread_t threads[CONSOLES];
   pthread_attr_t attr;
   char self[1024], name[64];
   const char *out, *contents[CONSOLES];
   int report, i;
   unsigned k;
   long n;

   if (argc < 6)
   {
      fprintf(stderr, "usage: %s <core.so> <content 0> <content 1> <frames> <out dir> [arg ...]\n", argv[0]);
      return 2;
   }
   out         = argv[5];
   contents[0] = argv[2];
   contents[1] = argv[3];
   mkdir(out, 0777);
   n = (long)readlink("/proc/self/exe", self, sizeof(self) - 32);
   if (n < 0)
      return 2;
   self[n] = '\0';
   strcpy(strrchr(self, '/') + 1, "vk_console.so");
   report = dup(2);

   for (i = 6; i < argc; i++)
   {
      bool plug = !strncmp(argv[i], "plug=", 5);
      if (!strncmp(argv[i], "content=", 8) && console_count < CONSOLES)
         contents[console_count++] = argv[i] + 8;
      if (!strcmp(argv[i], "nolink=1"))
         no_link = true;
      if (!strncmp(argv[i], "lag=", 4))
         net_lag = atof(argv[i] + 4) / 1000.0;
      if (!strncmp(argv[i], "jitter=", 7))
         net_jitter = atof(argv[i] + 7) / 1000.0;
      if (!strncmp(argv[i], "stall=", 6))
      {
         const char *ms  = strchr(argv[i], ',');
         net_stall_every = atol(argv[i] + 6);
         net_stall       = ms ? atof(ms + 1) / 1000.0 : 0.0;
      }
      if ((plug || !strncmp(argv[i], "pull=", 5)) && event_count < MAX_EVENTS)
      {
         events[event_count].frame  = atol(argv[i] + 5);
         events[event_count++].plug = plug;
      }
   }
   for (k = 0; k < console_count; k++)
   {
      struct console *c = &consoles[k];
      char *core, *host, *dir;
      void *so;
      c->index = k;
      sprintf(name, "/core%u.so", k);
      core = text(out, name);
      sprintf(name, "/host%u.so", k);
      host = text(out, name);
      sprintf(name, "/dir%u", k);
      dir  = text(out, name);
      mkdir(dir, 0777);
      if (!copy_file(argv[1], core) || !copy_file(self, host))
         return 2;
      sprintf(name, "/%u.txt", k);
      c->log = open(text(out, name), O_WRONLY | O_CREAT | O_TRUNC, 0666);
      if (!(so = dlopen(host, RTLD_NOW | RTLD_LOCAL)))
      {
         fprintf(stderr, "link_host: %s\n", dlerror());
         return 2;
      }
      *(void **)&c->run    = dlsym(so, "vk_host_console");
      c->argv[c->argc++]   = host;
      c->argv[c->argc++]   = core;
      c->argv[c->argc++]   = (char *)contents[k];
      c->argv[c->argc++]   = argv[4];
      c->argv[c->argc++]   = text("dir=", dir);
      for (i = 6; i < argc && c->argc < MAX_ARGS; i++)
      {
         const char *arg = argv[i];
         if (!strncmp(arg, "content=", 8))
            continue;
         if (arg[0] >= '0' && arg[0] < '0' + CONSOLES && arg[1] == ':')
         {
            if ((unsigned)(arg[0] - '0') != k)
               continue;
            arg += 2;
         }
         c->argv[c->argc++] = text(arg, "");
      }
   }
   pthread_attr_init(&attr);
   pthread_attr_setstacksize(&attr, 16u << 20);
   for (k = 0; k < console_count; k++)
      pthread_create(&threads[k], &attr, console_thread, &consoles[k]);
   for (k = 0; k < console_count; k++)
      pthread_join(threads[k], NULL);
   dup2(report, 2);
   for (k = 0; k < console_count; k++)
      fprintf(stderr, "link_host: console %u: exit %d, %lu messages sent, %lu bytes, %lu taken\n",
            k, consoles[k].result, consoles[k].sent, consoles[k].bytes, consoles[k].received);
   for (k = 0; k < console_count; k++)
      if (consoles[k].result)
         return consoles[k].result;
   return 0;
}
