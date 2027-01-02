/*
 * link_menu: what the link pages of the consoles say to one another - who is
 * on them, what game is chosen there, and when it starts.
 *
 * The choice is one choice seen on every screen: any player changes it, and
 * the later change stands.  The console at end 0 of the cable is the one that
 * starts a game, and says who is in it; a start asked for at another end is
 * asked of it.
 */
#ifndef BOOM3_LINK_MENU_H
#define BOOM3_LINK_MENU_H

#include <stdint.h>
#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

enum b3menu_mode
{
   B3MENU_DEATHMATCH = 0,
   B3MENU_COOPERATIVE,
   B3MENU_MODES
};

#define B3MENU_MAP_NAME 64

struct b3menu_rules
{
   char map[B3MENU_MAP_NAME];    /* "game/mp/d3dm1" */
   unsigned mode;
   unsigned frag_limit;          /* 0: none */
   unsigned time_limit;          /* minutes, 0: none */
   unsigned skill;               /* 0-3 */
   unsigned resume;              /* the end whose kept game goes on, and 1: map
                                  * is where; 0 for a new game */
};

/* What a console is, to the others. */
struct b3menu_console
{
   bool here;                    /* a console at that end that speaks this */
   bool on_page;                 /* it has the link page up */
   bool playing;                 /* it is in a link game */
   bool open;                    /* end 0: one that lets others in */
   unsigned tick_rate;           /* the simulation's, per second */
   uint32_t data_checksum;       /* its game data's */
};

enum b3menu_event
{
   B3MENU_NOTHING = 0,
   B3MENU_RULES,                 /* the choice was changed at another end */
   B3MENU_START_ASKED,           /* another end asks end 0 to start, or to be
                                  * let into the game that is on */
   B3MENU_GO,                    /* the game starts, by the rules held now, for
                                  * b3menu_players */
   B3MENU_READY_ASKED,           /* the same, with a level of it loaded: see
                                  * b3menu_ready_level */
   B3MENU_JOIN,                  /* this console is let into the game that is
                                  * on, see b3menu_joined */
   B3MENU_LEFT                   /* the console at that end left the game */
};

void b3menu_reset(void);
/* Once a frame: says what this console is when that has changed, or when it
 * has not been said for a while. */
void b3menu_speak(const struct b3menu_console *self);
/* The next thing another console said, and which; until B3MENU_NOTHING, every
 * frame. */
enum b3menu_event b3menu_listen(unsigned *from);

const struct b3menu_rules *b3menu_get_rules(void);
void b3menu_set_rules(const struct b3menu_rules *rules);
/* What the console at an end said of itself. */
const struct b3menu_console *b3menu_peer(unsigned end);

/* level is the one this console has loaded for the game that is on, or NULL. */
void b3menu_ask_start(const char *level);
/* Which one the console has that was B3MENU_READY_ASKED. */
const char *b3menu_ready_level(void);
/* The game starts, and this is its number, on every console from then on: what
 * comes late from the one before is told by it.  players has a bit for each end
 * that is in it. */
void b3menu_go(uint32_t game, unsigned players);
unsigned b3menu_players(void);
uint32_t b3menu_game(void);
void b3menu_leave(void);

/* The game that is on, for a console that is let into it.  With no players it
 * is for one that asked before it had the level loaded: which that is. */
struct b3menu_game_on
{
   struct b3menu_rules rules;
   uint32_t game;
   unsigned epoch;               /* of its messages */
   unsigned players;             /* how many, and the end of each, or */
   unsigned ends[4];             /* B3MENU_GONE for one who left */
};
#define B3MENU_GONE 0xff

void b3menu_let_in(unsigned end, const struct b3menu_game_on *on);
const struct b3menu_game_on *b3menu_joined(void);

#ifdef __cplusplus
}
#endif

#endif
