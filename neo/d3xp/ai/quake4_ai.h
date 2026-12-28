/*
===========================================================================

Doom 3 GPL Source Code
Copyright (C) 1999-2011 id Software LLC, a ZeniMax Media company.

This file is part of the Doom 3 GPL Source Code ("Doom 3 Source Code").

Doom 3 Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 Source Code.  If not, see <http://www.gnu.org/licenses/>.

===========================================================================
*/

#ifndef __QUAKE4_AI_H__
#define __QUAKE4_AI_H__

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a character of Quake 4 can do in a fight, and which of it comes
 * next. Its entityDef has all of it in keys: "action_<name>" for whether it
 * can, and "action_<name>_minrange", _maxrange, _rate and _chance for when.
 * Times are the game's, in ms; nothing here reads a clock. */

#define QUAKE4_AI_ACTIONS	47
#define QUAKE4_AI_ACTIONS_9	39		/* as many as saves of layout 9 have */

typedef enum {
	QUAKE4_AI_MELEE,		/* first, where in reach */
	QUAKE4_AI_SPECIAL,		/* the leaps, grenades and the like */
	QUAKE4_AI_RANGED,
	QUAKE4_AI_EVADE,		/* gets out of the way, when it was hit */
	QUAKE4_AI_KINDS
} quake4_ai_kind_t;

/* Some can only be done on the ground, or in the air, by one that has both */
typedef enum {
	QUAKE4_AI_ANYWHERE,
	QUAKE4_AI_GROUND,
	QUAKE4_AI_AIR
} quake4_ai_stance_t;

typedef struct {
	float	action_min_range;
	float	action_max_range;	/* below 0 for any distance */
	float	action_chance;		/* 0 to 1 */
	int		action_delay;		/* from one to the next */
	int		action_ready;		/* when it can be done again */
	int		action_enabled;
} quake4_ai_action_t;

/* What a script tells it to do, in place of what it would */
typedef enum {
	QUAKE4_AI_ORDER_NONE,
	QUAKE4_AI_ORDER_ANIM,
	QUAKE4_AI_ORDER_MOVE,
	QUAKE4_AI_ORDER_FACE,
	QUAKE4_AI_ORDER_JUMP		/* down from where it is; the distance is a yaw */
} quake4_ai_order_t;

/* What takes the damage before it does itself. Amounts are of damage. */
typedef struct {
	float	shield_left;
	float	shield_most;		/* 0 for one that has none */
	int		shield_asked;		/* 1 since it was half gone, 2 since it was all gone */
} quake4_ai_shield_t;

typedef enum {
	QUAKE4_AI_SHIELD_NONE,		/* it was not there */
	QUAKE4_AI_SHIELD_HELD,
	QUAKE4_AI_SHIELD_BROKE
} quake4_ai_shield_hit_t;

/* damage is what is left of it for who is behind. The hit that breaks it goes
 * no further. */
quake4_ai_shield_hit_t quake4_ai_shield_hit( quake4_ai_shield_t *shield, int *damage );
/* 1 the first time it is down to half, 2 the first time it is gone, or 0 */
int quake4_ai_shield_asks( quake4_ai_shield_t *shield );
/* So much more in a sixtieth of a second. 1 while there is room for more. */
int quake4_ai_shield_charge( quake4_ai_shield_t *shield, float amount, float seconds );

/* The bosses. A level has them do one thing after another, by name. */
typedef enum {
	QUAKE4_AI_MOVE_NONE,
	QUAKE4_AI_MOVE_DMG,
	QUAKE4_AI_MOVE_DMG_GRENADES,
	QUAKE4_AI_MOVE_CANNON,
	QUAKE4_AI_MOVE_CANNON_SWEEP,
	QUAKE4_AI_MOVE_CHARGE,
	QUAKE4_AI_MOVE_STOMP,
	QUAKE4_AI_MOVE_SWEEP1,
	QUAKE4_AI_MOVE_SWEEP2,
	QUAKE4_AI_MOVE_HEAL,
	QUAKE4_AI_MOVE_SPAWN,		/* from here on not by name */
	QUAKE4_AI_MOVE_TELEPORT,
	QUAKE4_AI_MOVE_TAKEOFF,
	QUAKE4_AI_MOVE_LAND,
	QUAKE4_AI_MOVES
} quake4_ai_move_t;

typedef struct {
	int		boss_pattern;		/* does what it is told, and nothing else */
	int		boss_next;			/* what it is told, or 0 */
	int		boss_busy;			/* with the one before */
	int		boss_flight;		/* the move that takes it up or down, or 0 */
	int		boss_air;
	int		boss_stage;			/* does more, the higher it is */
	int		boss_spawns;		/* can send for others once more */
	int		boss_cornered;
	int		boss_form;			/* 1 while it is down, 2 after that */
	int		boss_walk_until;	/* goes where it is to be before it does more; so do all others */
	int		boss_thread;		/* of the level, that does it for it */
	int		beam_kind;			/* 1 turns after its enemy, 2 goes with the arm */
	int		beam_until;
	int		beam_next;			/* when it hurts again */
	int		beam_effect;
	float	beam_yaw;
	int		wave_start;			/* 0 for none on its way over the ground */
	float	wave_origin[3];
	int		wave_hit;
} quake4_ai_boss_t;

/* 0 where it is still busy, or the level is to ask again */
int quake4_ai_boss_ask( quake4_ai_boss_t *boss, const char *move_name );
/* The one to do now. It is busy with it until it asks for the next. */
quake4_ai_move_t quake4_ai_boss_take( quake4_ai_boss_t *boss, int now );
/* The animation of a move; one with a ! is the script object's to do */
const char *quake4_ai_boss_anim( quake4_ai_move_t move );
/* An angle that goes so far to another at the most, the short way */
float quake4_ai_turn( float yaw, float goal, float most );
/* The wave of a stomp: 1 while it is under whoever is at that distance. It is
 * as long under them at any frame rate, so once is enough for the one hit. */
int quake4_ai_wave_under( int start, int now, float distance );
int quake4_ai_wave_over( int start, int now );

/* No pointers and nothing but int and float: a savegame has it as it is. */
typedef struct {
	quake4_ai_action_t	mind_actions[QUAKE4_AI_ACTIONS_9];
	unsigned int		mind_seed;
	int					mind_passive;		/* leaves enemies alone */
	int					mind_undying;
	int					mind_follows;		/* the player, once spoken to */
	int					mind_speak_end;
	int					mind_talked;		/* how often the player spoke to it */
	int					order_kind;
	int					order_active;
	int					order_loop;
	int					order_end_idle;
	int					order_blend;
	float				order_distance;
	int					order_until;		/* does it over until then */
	int					order_through;		/* what stops it again after: it began in something */
	int					tether_going;		/* 1 walks back into it, 2 runs, 3 runs
												 * about in it to see its enemy */
	int					tether_retry;
	int					tether_act;			/* when it last did something on its way there */
	int					tether_met;			/* until when it counts as in one that let it go */
	int					move_pace;			/* 1 always runs, 2 always walks */
	int					move_none;			/* stays where it is */
	int					heal_enabled;
	int					heal_asked;
	int					heal_until;			/* gives up on getting there */
	int					heal_ready;
	quake4_ai_shield_t	mind_shield;
	int					burst_least;		/* shots one after another, 0 for one that does not */
	int					burst_most;
	float				lock_place[3];		/* shoots there and not where the enemy goes */
	int					lock_until;
	int					crawl_joint;		/* where an effect is on its way down, below 0 for none yet */
	int					crawl_next;
	int					crawl_until;
	int					regen_rate;			/* gets so much better every second */
	int					regen_next;
	quake4_ai_boss_t	mind_boss;
	int					cover_place;		/* the one it is at or goes to, from 1 on */
	int					cover_side;
	int					cover_until;
	int					cover_next;			/* looks for one again */
	int					cover_seen;			/* when it could last shoot from there */
	int					hide_next;			/* not again before then */
	int					hide_until;
	int					rush_said;			/* a friend: when it asks the one before it what he wants */
	int					timer_delay[QUAKE4_AI_KINDS];	/* between any two of a kind, from the end of one on */
	int					timer_ready[QUAKE4_AI_KINDS];
	int					action_doing;		/* the last it chose, from 1 on, until it asks again */
	/* a save of layout 9 ends here */
	quake4_ai_action_t	mind_more[QUAKE4_AI_ACTIONS - QUAKE4_AI_ACTIONS_9];
} quake4_ai_mind_t;

#define QUAKE4_AI_MIND_9	( offsetof( quake4_ai_mind_t, mind_more ) )

quake4_ai_action_t *quake4_ai_state( quake4_ai_mind_t *mind, int action );

/* Where a level wants a character to stay: in some distance of a place, or
 * behind a line */
typedef enum {
	QUAKE4_AI_TETHER_NONE,
	QUAKE4_AI_TETHER_RADIUS,
	QUAKE4_AI_TETHER_BEHIND,
	QUAKE4_AI_TETHER_LOCATION	/* where the level has the same name for it; its renderer knows */
} quake4_ai_tether_kind_t;

typedef struct {
	int		tether_kind;
	float	tether_origin[3];
	float	tether_forward[3];
	float	tether_range;		/* 0 is any, for a line */
} quake4_ai_tether_t;

/* How far a place is out of it, or how far it is in as a negative number */
float quake4_ai_tether_out( const quake4_ai_tether_t *tether, const float *place );

/* How it takes a hit: 0 goes on with what it does, 1 flinches, 2 more so. The
 * thresholds are its def's: 1 is any hit and 0 none; big is 0 where it has no
 * such one. */
int quake4_ai_flinch( int damage, int threshold, int big );

/* What a medic makes of the health of who it looks after: that same health
 * where it does nothing. asked is that it was told to, and does not wait
 * for it to be bad. */
int quake4_ai_heal_to( int health, int max_health, int least, int enough, int amount, int asked );

/* What brings new enemies into a level. Times are the game's, in ms. */
typedef struct {
	int		spawner_left;		/* how many there are to come, or below 0 for no end */
	int		spawner_max_active;
	int		spawner_wave;		/* at the same time */
	int		spawner_delay;
	int		spawner_next;
	int		spawner_on;
	int		spawner_each_trigger;	/* one for each time it is triggered */
} quake4_ai_spawner_t;

void quake4_ai_spawner_trigger( quake4_ai_spawner_t *spawner, int now );
/* how many are to come now, with that many of its enemies alive */
int quake4_ai_spawner_due( const quake4_ai_spawner_t *spawner, int now, int active );
/* that many came; 0 is that there was no place for one */
void quake4_ai_spawner_came( quake4_ai_spawner_t *spawner, int now, int count );

/* Where somebody is as another one sees it. The name is what the defs have
 * for a line about it. */
const char *quake4_ai_where( const float *forward, const float *left, const float *way );

/* How often something comes, in ms: "least,most", or one number about which it
 * is. 0 where the text says nothing of it. */
int quake4_ai_rate( const char *text, int *least, int *most );

/* How close it comes before it stands and shoots, 0 for all of the way: one
 * that only rushes does, and one that can do both does so with an enemy that
 * is nearer than aggressive. reach is what its weapon has, most how far off
 * it wants to be at the most, 0 for not said. */
float quake4_ai_stand( int ranged, int rush, float range, float aggressive, float most, float reach );

/* Time to get out of sight: an enemy it sees and has no way to hurt, or
 * little health left */
int quake4_ai_hides( int seen, int helpless, int health, int max_health );

/* The name the defs have for an action, or NULL past the last */
const char *quake4_ai_action_name( int action );
quake4_ai_kind_t quake4_ai_action_kind( int action );
/* a gun it fires for some time while it does something else: no other one
 * before that is over */
void quake4_ai_volley( quake4_ai_mind_t *mind, int action, int now, int length );
/* which way one goes around its enemy: 1 left, -1 right, 0 not now. Some of
 * the time, of pace milliseconds, and not two of them at once. */
int quake4_ai_circle( int now, int who, int pace );
/* and the animation of one that the defs say none for, or NULL */
const char *quake4_ai_action_anim( int action );

void quake4_ai_init( quake4_ai_mind_t *mind, unsigned int seed );
/* rate is in seconds, 0 for one the def has none of; chance 0 is always */
void quake4_ai_enable( quake4_ai_mind_t *mind, int action, float min_range, float max_range, float rate, float chance );
/* The action for now, or -1. enemy_seen and hurt are what the character
 * knows; an action that is chosen is not ready again for its delay. */
int quake4_ai_choose( quake4_ai_mind_t *mind, int now, float range, int enemy_seen, int hurt );
/* A round place it is not to go through: a line there from a place to another
 * goes through it, and it neither is in it nor goes to it */
int quake4_ai_avoids( const float *center, float radius, const float *from, const float *to );
/* How many shots it has for this time, 1 at the least */
int quake4_ai_burst( quake4_ai_mind_t *mind );
/* From how near it can shoot, and 0 for one that has to come close */
float quake4_ai_reach( const quake4_ai_mind_t *mind );

void quake4_ai_order( quake4_ai_mind_t *mind, quake4_ai_order_t kind, int loop, int end_idle, int blend, float distance );
void quake4_ai_order_done( quake4_ai_mind_t *mind );

#ifdef __cplusplus
}
#endif

#endif
