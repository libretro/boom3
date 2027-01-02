/*
 * link_pace: two to four consoles and the network between them as numbers, to see
 * what neo/sys/libretro/link_pace.c makes of it.
 *
 * Each case says how late what is sent comes, how uneven that is, how often
 * it stands still, and how much later each console begins than the one before.
 * With more than two the first one is the host, and what one of the others
 * sends another goes by way of it.  For each
 * the last 40 of 60 seconds are looked at: the lag of the players in tics, least and most,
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
   int made, taken[B3PACE_PLAYERS], tic, begins;
   /* of its commands, at each other one */
   double lands[B3PACE_PLAYERS][FRAMES + 64];
   int lead[B3PACE_PLAYERS][FRAMES + 64];
   double last[B3PACE_PLAYERS];
   double lag;
   int ran, stood, hurried;
} side_t;

static side_t sides[B3PACE_PLAYERS];
static unsigned long seed;

static double chance(void)
{
   seed = seed * 1103515245ul + 12345ul;
   return (double)((seed >> 16) & 0x7fff) / 32768.0;
}

static void play(int players, int paced, double lag, double jitter, int every, double stall,
      int later, int hole)
{
   int f, k, n;
   seed = 7;
   memset(sides, 0, sizeof(sides));
   for (k = 0; k < players; k++)
   {
      b3pace_reset(&sides[k].pace);
      sides[k].begins = k * later;
   }
   for (f = 0; f < FRAMES; f++)
      for (k = 0; k < players; k++)
      {
         side_t *s = &sides[k];
         const int ahead = paced ? B3PACE_AHEAD : 10;
         int ready, run, i;
         if (f < s->begins)
            continue;
         ready = FRAMES;
         for (n = 0; n < players; n++)
         {
            const side_t *o = &sides[n];
            if (n == k)
               continue;
            while (s->taken[n] < o->made && o->lands[k][s->taken[n]] <= (double)f)
            {
               s->taken[n]++;
               b3pace_heard(&s->pace, (unsigned)n, s->made, s->taken[n],
                     s->taken[n], o->lead[k][s->taken[n] - 1]);
            }
            if (s->taken[n] < ready)
               ready = s->taken[n];
         }
         /* the second one is in its menu for a while */
         if (!(k == 1 && f >= 600 && f < 600 + hole) && s->made < s->tic + ahead
               && (!paced || b3pace_make(&s->pace, s->made)))
         {
            for (n = 0; n < players; n++)
            {
               double at = (double)f + 0.5 + jitter * chance()
                     + (n && k ? 2.0 * lag : lag);
               if (every && f % every < (int)stall)
                  at += stall - (double)(f % every);
               if (at < s->last[n])
                  at = s->last[n];
               s->last[n]           = at;
               s->lands[n][s->made] = at;
               s->lead[n][s->made]  = s->made + 1 - s->taken[n];
            }
            s->made++;
         }
         ready = (s->made < ready ? s->made : ready) - s->tic;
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
      int players;
      double lag, jitter;
      int every;
      double stall;
      int later, hole;
      double most_lag;           /* of either player */
      int most_stood;
   } cases[] = {
      { "one room",                       2, 0.0, 0.0,   0,  0.0,  0,   0,  2.0,   0 },
      { "one room, begun apart",          2, 0.0, 0.0,   0,  0.0, 90,   0,  2.5,   0 },
      { "one room, a menu for 2 s",       2, 0.0, 0.0,   0,  0.0,  0, 120,  2.5,   0 },
      { "20 ms, 10 more at times",        2, 1.2, 0.6,   0,  0.0, 30,   0,  4.5,  30 },
      { "50 ms, 15 more at times",        2, 3.0, 0.9,   0,  0.0, 30,   0,  6.5,  30 },
      { "50 ms, 50 more at times",        2, 3.0, 3.0,   0,  0.0, 30,   0,  9.0,  60 },
      { "50 ms, and lost for 200 ms",     2, 3.0, 0.9, 300, 12.0, 30,   0,  9.0, 160 },
      { "100 ms",                         2, 6.0, 0.6,   0,  0.0, 30,   0,  9.5,  30 },
      { "200 ms",                        2, 12.0, 0.6,   0,  0.0, 30,   0, 15.5,  30 },
      { "300 ms",                        2, 18.0, 0.6,   0,  0.0, 30,   0, 22.0,  30 },
      { "three, one room",                3, 0.0, 0.0,   0,  0.0, 45,   0,  2.5,   0 },
      { "four, one room, a menu",         4, 0.0, 0.0,   0,  0.0, 45, 120,  2.5,   0 },
      { "four, 20 ms to the host",        4, 1.2, 0.6,   0,  0.0, 30,   0,  6.0,  30 },
      { "four, 50 ms to the host",        4, 3.0, 0.9,   0,  0.0, 30,   0, 10.0,  30 },
      { "four, 50 ms, lost for 200 ms",   4, 3.0, 0.9, 300, 12.0, 30,   0, 12.0, 160 }
   };
   unsigned i;
   int bad = 0;
   printf("%-30s %-7s %13s %12s %8s %8s\n", "", "", "lag, tics", "stood still",
         "hurried", "speed");
   for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
   {
      int paced;
      for (paced = 0; paced < 2; paced++)
      {
         double least = 1000.0, most = 0.0;
         int stood = 0, hurried = 0, wrong, k;
         play(cases[i].players, paced, cases[i].lag, cases[i].jitter,
               cases[i].every, cases[i].stall, cases[i].later, cases[i].hole);
         for (k = 0; k < cases[i].players; k++)
         {
            const side_t *s  = &sides[k];
            const double lag = s->lag / (s->ran ? s->ran : 1);
            if (lag < least)
               least = lag;
            if (lag > most)
               most = lag;
            if (s->stood > stood)
               stood = s->stood;
            if (s->hurried > hurried)
               hurried = s->hurried;
         }
         wrong = paced && (most > cases[i].most_lag || stood > cases[i].most_stood);
         printf("%-30s %-7s %6.1f %6.1f %12d %8d %7.0f%%%s\n",
               paced ? "" : cases[i].name, paced ? "now" : "before", least,
               most, stood, hurried, 100.0 * sides[0].ran / (FRAMES - FROM),
               wrong ? "  TOO MUCH" : "");
         bad |= wrong;
      }
   }
   return bad;
}
