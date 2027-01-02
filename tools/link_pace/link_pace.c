/*
 * link_pace: two consoles and the network between them as numbers, to see
 * what neo/sys/libretro/link_pace.c makes of it.
 *
 * Each case says how late what is sent comes, how uneven that is, how often
 * it stands still, and how much later the second console begins.  For each
 * the last 40 of 60 seconds are looked at: the lag of either player in tics,
 * and the frames the game stood still or hurried.  "before" is what the core
 * did without it: run whatever is there.  Exits 1 if a case is worse than it
 * may be.
 */
#include <stdio.h>
#include <string.h>

#include "../../neo/sys/libretro/link_pace.h"

#define FRAMES 3600
#define FROM   1200

typedef struct side
{
   b3pace_t pace;
   int made, taken, tic, begins;
   double lands[FRAMES + 64];    /* of its commands, at the other one */
   int lead[FRAMES + 64];
   double last;
   double lag;
   int ran, stood, hurried;
} side_t;

static side_t sides[2];
static unsigned long seed;

static double chance(void)
{
   seed = seed * 1103515245ul + 12345ul;
   return (double)((seed >> 16) & 0x7fff) / 32768.0;
}

static void play(int paced, double lag, double jitter, int every, double stall,
      int later, int hole)
{
   int f, k;
   seed = 7;
   memset(sides, 0, sizeof(sides));
   for (k = 0; k < 2; k++)
      b3pace_reset(&sides[k].pace);
   sides[1].begins = later;
   for (f = 0; f < FRAMES; f++)
      for (k = 0; k < 2; k++)
      {
         side_t *s = &sides[k], *o = &sides[!k];
         const int ahead = paced ? B3PACE_AHEAD : 10;
         int ready, run, i;
         if (f < s->begins)
            continue;
         while (s->taken < o->made && o->lands[s->taken] <= (double)f)
         {
            s->taken++;
            b3pace_heard(&s->pace, s->made, s->taken, s->taken,
                  o->lead[s->taken - 1]);
         }
         /* the second one is in its menu for a while */
         if (!(k && f >= 600 && f < 600 + hole) && s->made < s->tic + ahead
               && (!paced || b3pace_make(&s->pace, s->made)))
         {
            double at = (double)f + 0.5 + lag + jitter * chance();
            if (every && f % every < (int)stall)
               at += stall - (double)(f % every);
            if (at < s->last)
               at = s->last;
            s->last            = at;
            s->lands[s->made]  = at;
            s->lead[s->made]   = s->made + 1 - s->taken;
            s->made++;
         }
         ready = (s->made < s->taken ? s->made : s->taken) - s->tic;
         run   = paced ? b3pace_run(&s->pace, 1, ready)
            : ready > 4 ? 4 : ready;
         for (i = 0; i < run; i++)
         {
            if (f >= FROM)
            {
               s->lag += (double)(s->made - s->tic);
               s->ran++;
            }
            s->tic++;
         }
         if (f >= FROM)
         {
            s->stood   += run < 1;
            s->hurried += run > 1;
         }
      }
}

int main(void)
{
   static const struct
   {
      const char *name;
      double lag, jitter;
      int every;
      double stall;
      int later, hole;
      double most_lag;           /* of either player */
      int most_stood;
   } cases[] = {
      { "one room",                       0.0, 0.0,   0,  0.0,  0,   0,  2.0,   0 },
      { "one room, begun apart",          0.0, 0.0,   0,  0.0, 90,   0,  2.5,   0 },
      { "one room, a menu for 2 s",       0.0, 0.0,   0,  0.0,  0, 120,  2.5,   0 },
      { "20 ms, 10 more at times",        1.2, 0.6,   0,  0.0, 30,   0,  4.5,  30 },
      { "50 ms, 15 more at times",        3.0, 0.9,   0,  0.0, 30,   0,  6.5,  30 },
      { "50 ms, 50 more at times",        3.0, 3.0,   0,  0.0, 30,   0,  9.0,  60 },
      { "50 ms, and lost for 200 ms",     3.0, 0.9, 300, 12.0, 30,   0,  9.0, 160 },
      { "100 ms",                         6.0, 0.6,   0,  0.0, 30,   0,  9.5,  30 },
      { "200 ms",                        12.0, 0.6,   0,  0.0, 30,   0, 15.5,  30 },
      { "300 ms",                        18.0, 0.6,   0,  0.0, 30,   0, 22.0,  30 }
   };
   unsigned i;
   int bad = 0;
   printf("%-28s %-7s %13s %13s %13s %8s\n", "", "", "lag, tics", "stood still",
         "hurried", "speed");
   for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
   {
      int paced;
      for (paced = 0; paced < 2; paced++)
      {
         double a, b;
         int wrong;
         play(paced, cases[i].lag, cases[i].jitter, cases[i].every,
               cases[i].stall, cases[i].later, cases[i].hole);
         a     = sides[0].lag / (sides[0].ran ? sides[0].ran : 1);
         b     = sides[1].lag / (sides[1].ran ? sides[1].ran : 1);
         wrong = paced && (a > cases[i].most_lag || b > cases[i].most_lag
               || sides[0].stood > cases[i].most_stood
               || sides[1].stood > cases[i].most_stood);
         printf("%-28s %-7s %6.1f %6.1f %6d %6d %6d %6d %7.0f%%%s\n",
               paced ? "" : cases[i].name, paced ? "now" : "before", a, b,
               sides[0].stood, sides[1].stood, sides[0].hurried,
               sides[1].hurried, 100.0 * sides[0].ran / (FRAMES - FROM),
               wrong ? "  TOO MUCH" : "");
         bad |= wrong;
      }
   }
   return bad;
}
