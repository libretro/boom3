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

#ifdef __cplusplus
extern "C" {
#endif

/* What a character of Quake 4 can do in a fight, and which of it comes
 * next. Its entityDef has all of it in keys: "action_<name>" for whether it
 * can, and "action_<name>_minrange", _maxrange, _rate and _chance for when.
 * Times are the game's, in ms; nothing here reads a clock. */

#define QUAKE4_AI_ACTIONS	24

typedef enum {
	QUAKE4_AI_MELEE,		/* first, where in reach */
	QUAKE4_AI_SPECIAL,		/* the leaps, grenades and the like */
	QUAKE4_AI_RANGED,
	QUAKE4_AI_EVADE			/* gets out of the way, when it was hit */
} quake4_ai_kind_t;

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
	QUAKE4_AI_ORDER_FACE
} quake4_ai_order_t;

/* No pointers and nothing but int and float: a savegame has it as it is. */
typedef struct {
	quake4_ai_action_t	mind_actions[QUAKE4_AI_ACTIONS];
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
} quake4_ai_mind_t;

/* The name the defs have for an action, or NULL past the last */
const char *quake4_ai_action_name( int action );
quake4_ai_kind_t quake4_ai_action_kind( int action );

void quake4_ai_init( quake4_ai_mind_t *mind, unsigned int seed );
/* rate is in seconds, 0 for one the def has none of; chance 0 is always */
void quake4_ai_enable( quake4_ai_mind_t *mind, int action, float min_range, float max_range, float rate, float chance );
/* The action for now, or -1. enemy_seen and hurt are what the character
 * knows; an action that is chosen is not ready again for its delay. */
int quake4_ai_choose( quake4_ai_mind_t *mind, int now, float range, int enemy_seen, int hurt );
/* From how near it can shoot, and 0 for one that has to come close */
float quake4_ai_reach( const quake4_ai_mind_t *mind );

void quake4_ai_order( quake4_ai_mind_t *mind, quake4_ai_order_t kind, int loop, int end_idle, int blend, float distance );
void quake4_ai_order_done( quake4_ai_mind_t *mind );

#ifdef __cplusplus
}
#endif

#endif
