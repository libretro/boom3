/*
 * link_pace: see link_pace.h.  Tested by tools/link_pace.
 */
#include <string.h>

#include "link_pace.h"

#define B3PACE_HEARD   16   /* commands a judgement is made of */
#define B3PACE_MOST    4    /* tics run in one frame */
#define B3PACE_KEPT    4    /* tics kept without a question */
#define B3PACE_NONE     1000 /* more than ever are left over */
#define B3PACE_LOOKED  45   /* frames a tic has to have been left over */

void b3pace_reset(b3pace_t *pace)
{
   memset(pace, 0, sizeof(*pace));
   pace->settle_at   = -2 * B3PACE_NONE;
   pace->spare_least = B3PACE_NONE;
}

static void b3pace_forget(b3pace_t *pace)
{
   memset(pace->lead_sum, 0, sizeof(pace->lead_sum));
   memset(pace->lead_count, 0, sizeof(pace->lead_count));
}

void b3pace_heard(b3pace_t *pace, unsigned other, int made, int taken,
      int other_made, int other_lead)
{
   int ahead;

   if (pace->skip_left)
      return;
   /* what it says now is of before this console fell back */
   if (other_made - other_lead < pace->settle_at)
      return;
   /* (the other one counted the command itself, and this one's is due) */
   pace->lead_sum[other] += made + 1 - taken - other_lead;
   if (++pace->lead_count[other] < B3PACE_HEARD)
      return;
   ahead                   = pace->lead_sum[other] / (2 * B3PACE_HEARD);
   pace->lead_sum[other]   = 0;
   pace->lead_count[other] = 0;
   if (ahead > 0)
   {
      pace->skip_left = ahead;
      b3pace_forget(pace);
   }
}

int b3pace_make(b3pace_t *pace, int made)
{
   if (!pace->skip_left)
      return 1;
   /* now and then, as the player's view stands still for it */
   if (++pace->skip_since < (pace->skip_left > 3 ? 2 : 6))
      return 1;
   pace->skip_since = 0;
   if (!--pace->skip_left)
      pace->settle_at = made;
   return 0;
}

int b3pace_run(b3pace_t *pace, int due, int ready)
{
   int run = due;

   if (ready < 0)
      ready = 0;
   if (ready > due + B3PACE_KEPT)
      run = due + (ready > due + 2 * B3PACE_KEPT ? 2 : 1);
   else if (due && pace->spare_take)
   {
      run              = due + 1;
      pace->spare_take = 0;
   }
   if (run > B3PACE_MOST)
      run = B3PACE_MOST;
   if (run > ready)
      run = ready;
   if (!due)
      return run;

   if (ready - run < pace->spare_least)
      pace->spare_least = ready - run;
   if (run < due)
      pace->spare_least = 0;
   if (++pace->spare_frames >= B3PACE_LOOKED)
   {
      pace->spare_take   = pace->spare_least > 0;
      pace->spare_least  = B3PACE_NONE;
      pace->spare_frames = 0;
   }
   pace->told_frames++;
   if (run < due)
      pace->told_stood++;
   return run;
}
