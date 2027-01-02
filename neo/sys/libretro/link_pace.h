/*
 * link_pace: when the consoles that run one game tic by tic make their
 * commands, and when they run a tic.
 *
 * A tic needs every player's command for it, and what the others sent is
 * there a while later.  Each makes its own ahead of the game by that while:
 * that is the lag of its player.  Two things are decided here:
 *
 * - None is further ahead than another.  One that began sooner, or went on
 *   while another loaded, would otherwise have more than its share of the lag
 *   for the rest of the game.  Each says with a command how far it is ahead of
 *   each other one; one with more leaves out some of its commands.
 * - The game moves evenly.  Commands that come late come many at once: no
 *   more tics than are due are run of them, and what is left is kept for the
 *   next that are late, for as long as such come.
 *
 * Counts only: no clock, no allocation, and nothing of it is in the game.
 */
#ifndef BOOM3_LINK_PACE_H
#define BOOM3_LINK_PACE_H

#ifdef __cplusplus
extern "C" {
#endif

/* The most commands made ahead of the game at 60 Hz: two fifths of a second, one
 * way.  With more on the way than that the game slows down. */
#define B3PACE_AHEAD 24

#define B3PACE_PLAYERS 4

typedef struct b3pace
{
   /* of both differences, over the commands heard of each other one */
   int lead_sum[B3PACE_PLAYERS];
   int lead_count[B3PACE_PLAYERS];
   int skip_left;       /* commands to leave out */
   int skip_since;
   int settle_at;       /* another one has to have heard this many first */
   int spare_least;     /* tics left over, at the least, for a while now */
   int spare_frames;
   int spare_take;
   /* for who wants to know */
   unsigned long told_frames, told_stood;
} b3pace_t;

void b3pace_reset(b3pace_t *pace);

/* A command of another console came, its number other_made - 1.  made and
 * taken are this console's counts of its own and of that one's, and other_lead
 * what came with it: how many of its own that one had made then and not heard
 * the like of from this one. */
void b3pace_heard(b3pace_t *pace, unsigned other, int made, int taken,
      int other_made, int other_lead);

/* A command is due.  Nonzero: make it. */
int b3pace_make(b3pace_t *pace, int made);

/* Tics to run in a frame: due have passed since the last one, and for ready
 * of them every command is here. */
int b3pace_run(b3pace_t *pace, int due, int ready);

#ifdef __cplusplus
}
#endif

#endif
