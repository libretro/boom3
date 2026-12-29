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

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <math.h>

#include "quake4_ai.h"

typedef struct {
	const char			*name;
	quake4_ai_kind_t	kind;
	float				rate;		/* seconds, where the def has none */
	quake4_ai_stance_t	stance;
	const char			*anim;
	int					own_pace;	/* its rate alone, not the pause of its kind */
	int					unasked;	/* one to evade that it also does while nobody hit it */
	int					slot;		/* where a mind has it: these never change, or a save would */
} quake4_ai_table_t;

/* In the order they are thought of. */
#define QUAKE4_AI_SLOT_JUMP_BACK	31

static const quake4_ai_table_t quake4_ai_table[QUAKE4_AI_ACTIONS] = {
	{ "meleeAttack",		QUAKE4_AI_MELEE,	0.2f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 0 },
	{ "elbowAttack",		QUAKE4_AI_MELEE,	1.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 1 },
	{ "meleeMoveAttack",	QUAKE4_AI_MELEE,	0.5f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 2 },
	{ "slashMoveAttack",	QUAKE4_AI_MELEE,	0.5f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 3 },
	{ "popupAttack",		QUAKE4_AI_MELEE,	4.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 4 },
	{ "leapAttack",			QUAKE4_AI_SPECIAL,	3.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 5 },
	{ "bansheeAttack",		QUAKE4_AI_SPECIAL,	5.0f, QUAKE4_AI_ANYWHERE, "banshee", 0, 0, 39 },
	{ "flameThrower",		QUAKE4_AI_SPECIAL,	2.0f, QUAKE4_AI_ANYWHERE, "flamethrower", 0, 0, 40 },
	{ "chargeAttack",		QUAKE4_AI_SPECIAL,	4.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 6 },
	{ "specialAttack",		QUAKE4_AI_SPECIAL,	5.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 7 },
	{ "grenadeAttack",		QUAKE4_AI_SPECIAL,	4.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 8 },
	{ "rocketAttack",		QUAKE4_AI_SPECIAL,	3.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 9 },
	{ "missileAttack",		QUAKE4_AI_SPECIAL,	4.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 10 },
	{ "railgunAttack",		QUAKE4_AI_SPECIAL,	6.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 11 },
	{ "plasmaAttack",		QUAKE4_AI_SPECIAL,	3.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 12 },
	{ "dmgAttack",			QUAKE4_AI_SPECIAL,	6.0f, QUAKE4_AI_ANYWHERE, "range_attack_dmg", 0, 0, 13 },
	{ "lightningAttack",	QUAKE4_AI_SPECIAL,	4.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 14 },
	{ "dropSpawners",	QUAKE4_AI_SPECIAL,	4.0f, QUAKE4_AI_ANYWHERE, "drop_spawners", 0, 0, 15 },
	{ "stompAttack",	QUAKE4_AI_SPECIAL,	3.0f, QUAKE4_AI_ANYWHERE, "shockwave_stomp", 0, 0, 16 },
	{ "cannonsweepAttack",	QUAKE4_AI_SPECIAL,	4.0f, QUAKE4_AI_ANYWHERE, "range_attack_cannonsweep", 0, 0, 17 },
	{ "lightningPattern1Attack",	QUAKE4_AI_SPECIAL,	4.0f, QUAKE4_AI_ANYWHERE, "range_blast", 0, 0, 18 },
	{ "lightningPattern2Attack",	QUAKE4_AI_SPECIAL,	4.0f, QUAKE4_AI_ANYWHERE, "claw_sweep", 0, 0, 19 },
	{ "MIRVAttack",	QUAKE4_AI_SPECIAL,	4.0f, QUAKE4_AI_GROUND, "attack_vert", 0, 0, 20 },
	{ "blasterSweepGroundAttack",	QUAKE4_AI_SPECIAL,	3.0f, QUAKE4_AI_GROUND, "attack_spray_grd", 0, 0, 21 },
	{ "blasterSweepAirAttack",	QUAKE4_AI_SPECIAL,	3.0f, QUAKE4_AI_AIR, "attack_spray_air", 0, 0, 22 },
	{ "shotgunRocket",	QUAKE4_AI_RANGED,	1.0f, QUAKE4_AI_GROUND, "shotgunRocket_attack", 0, 0, 23 },
	{ "FlyingRangedAttack",	QUAKE4_AI_RANGED,	2.0f, QUAKE4_AI_AIR, "flyingRanged_attack", 0, 0, 24 },
	{ "cannonAttack",	QUAKE4_AI_RANGED,	1.0f, QUAKE4_AI_ANYWHERE, "range_cannon", 0, 0, 25 },
	{ "nailgunAttack",		QUAKE4_AI_RANGED,	1.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 26 },
	{ "blasterAttack",		QUAKE4_AI_RANGED,	1.0f, QUAKE4_AI_GROUND, "attack_blaster", 0, 0, 27 },
	{ "mgunAttack",			QUAKE4_AI_RANGED,	1.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 28 },
	{ "whipAttack",			QUAKE4_AI_RANGED,	1.5f, QUAKE4_AI_ANYWHERE, NULL, 1, 0, 29 },
	{ "heavyBlasterAttack",	QUAKE4_AI_RANGED,	2.0f, QUAKE4_AI_ANYWHERE, "range_blaster", 0, 0, 41 },
	{ "sprayAttack",		QUAKE4_AI_RANGED,	2.0f, QUAKE4_AI_ANYWHERE, "fire_forward_spray", 0, 0, 42 },
	{ "sprayScream",		QUAKE4_AI_RANGED,	2.0f, QUAKE4_AI_ANYWHERE, "fire_forward_spray", 0, 0, 43 },
	{ "vomitAttack",		QUAKE4_AI_RANGED,	1.5f, QUAKE4_AI_ANYWHERE, "vomit_attack", 0, 0, 44 },
	{ "crouchRangedAttack",	QUAKE4_AI_RANGED,	2.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 45 },
	{ "rangedAttack",		QUAKE4_AI_RANGED,	1.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 30 },
	{ "rollAttack",			QUAKE4_AI_EVADE,	3.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 1, 46 },
	{ "jumpBack",			QUAKE4_AI_EVADE,	4.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, QUAKE4_AI_SLOT_JUMP_BACK },
	{ "evadeLeft",			QUAKE4_AI_EVADE,	3.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 32 },
	{ "evadeRight",			QUAKE4_AI_EVADE,	3.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 33 },
	{ "strafe",				QUAKE4_AI_EVADE,	3.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 1, 34 },
	{ "sidestepLeft",		QUAKE4_AI_EVADE,	5.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 35 },
	{ "sidestepRight",		QUAKE4_AI_EVADE,	5.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 36 },
	{ "dodge",				QUAKE4_AI_EVADE,	4.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 37 },
	{ "angry",				QUAKE4_AI_EVADE,	10.0f, QUAKE4_AI_ANYWHERE, NULL, 0, 0, 38 }
};

quake4_ai_action_t *quake4_ai_state( quake4_ai_mind_t *mind, int action ) {
	const int slot = quake4_ai_table[action].slot;

	return slot < QUAKE4_AI_ACTIONS_9 ? &mind->mind_actions[slot] : &mind->mind_more[slot - QUAKE4_AI_ACTIONS_9];
}

const char *quake4_ai_action_name( int action ) {
	if ( action < 0 || action >= QUAKE4_AI_ACTIONS ) {
		return NULL;
	}
	return quake4_ai_table[action].name;
}

quake4_ai_kind_t quake4_ai_action_kind( int action ) {
	return quake4_ai_table[action].kind;
}

const char *quake4_ai_action_anim( int action ) {
	return quake4_ai_table[action].anim;
}

/* 0 to just under 1. Every character has its own, so what one does is not
 * changed by how many others there are. */
static float quake4_ai_random( quake4_ai_mind_t *mind ) {
	mind->mind_seed = ( mind->mind_seed * 1103515245U + 12345U ) & 0xffffffffU;
	return (float)( ( mind->mind_seed >> 16 ) & 0x7fffU ) / 32768.0f;
}

void quake4_ai_init( quake4_ai_mind_t *mind, unsigned int seed ) {
	memset( mind, 0, sizeof( *mind ) );
	mind->mind_seed = seed;
}

void quake4_ai_enable( quake4_ai_mind_t *mind, int action, float min_range, float max_range, float rate, float chance ) {
	quake4_ai_action_t *a;

	if ( action < 0 || action >= QUAKE4_AI_ACTIONS ) {
		return;
	}
	a = quake4_ai_state( mind, action );
	if ( rate <= 0.0f ) {
		rate = quake4_ai_table[action].rate;
	}
	/* some defs have a least distance beyond the greatest */
	if ( max_range >= 0.0f && min_range > max_range ) {
		min_range = 0.0f;
	}
	a->action_min_range = min_range;
	a->action_max_range = max_range;
	a->action_chance = chance > 0.0f ? chance : 1.0f;
	a->action_delay = (int)( rate * 1000.0f );
	a->action_ready = 0;
	a->action_enabled = 1;
}

static int quake4_ai_can( quake4_ai_mind_t *mind, int action, int now, float range, int enemy_seen, int hurt ) {
	const quake4_ai_table_t *what = &quake4_ai_table[action];
	const quake4_ai_action_t *a = quake4_ai_state( mind, action );

	if ( !a->action_enabled || now < a->action_ready || ( now < mind->timer_ready[what->kind] && !what->own_pace ) ) {
		return 0;
	}
	if ( what->kind == QUAKE4_AI_MELEE && mind->mind_boss.boss_air ) {
		return 0;
	}
	if ( what->stance == ( mind->mind_boss.boss_air ? QUAKE4_AI_GROUND : QUAKE4_AI_AIR ) ) {
		return 0;
	}
	if ( range < a->action_min_range || ( a->action_max_range >= 0.0f && range > a->action_max_range ) ) {
		return 0;
	}
	return ( what->kind == QUAKE4_AI_EVADE && !what->unasked ) ? hurt : enemy_seen;
}

int quake4_ai_choose( quake4_ai_mind_t *mind, int now, float range, int enemy_seen, int hurt ) {
	int i;

	if ( mind->action_doing ) {
		/* it is done with that one */
		const quake4_ai_kind_t did = quake4_ai_table[mind->action_doing - 1].kind;

		if ( !quake4_ai_table[mind->action_doing - 1].own_pace ) {
			mind->timer_ready[did] = now + mind->timer_delay[did];
		}
		mind->action_doing = 0;
	}
	for ( ;; ) {
		quake4_ai_action_t *a;
		int best = -1;

		/* A blow first and getting out of the way last. Of what is between
		 * them it is the one that could have been done for the longest, or
		 * the first would leave no time for the others. Only a jump back is
		 * for when it is close enough for a blow. */
		for ( i = 0; i < QUAKE4_AI_ACTIONS; i++ ) {
			const quake4_ai_kind_t kind = quake4_ai_table[i].kind;

			if ( !quake4_ai_can( mind, i, now, range, enemy_seen, hurt ) ) {
				continue;
			}
			if ( quake4_ai_table[i].slot == QUAKE4_AI_SLOT_JUMP_BACK ) {
				best = i;
				break;
			}
			if ( best < 0 ) {
				best = i;
			} else if ( quake4_ai_table[best].kind == QUAKE4_AI_MELEE || kind == QUAKE4_AI_EVADE || kind == QUAKE4_AI_MELEE ) {
				if ( kind == QUAKE4_AI_MELEE && quake4_ai_table[best].kind != QUAKE4_AI_MELEE ) {
					best = i;
				}
			} else if ( quake4_ai_table[best].kind == QUAKE4_AI_EVADE || quake4_ai_state( mind, i )->action_ready < quake4_ai_state( mind, best )->action_ready ) {
				best = i;
			}
		}
		if ( best < 0 ) {
			return -1;
		}
		a = quake4_ai_state( mind, best );
		/* asked again after as long whether it does it or not, or a small
		 * chance would come up within a few frames */
		a->action_ready = now + 1 + (int)( (float)a->action_delay * ( mind->mind_boss.boss_stage >= 2 ? 0.6f : 1.0f )
			* ( 0.75f + 0.5f * quake4_ai_random( mind ) ) );
		if ( quake4_ai_random( mind ) < a->action_chance ) {
			mind->action_doing = best + 1;
			return best;
		}
	}
}

void quake4_ai_volley( quake4_ai_mind_t *mind, int action, int now, int length ) {
	const quake4_ai_kind_t did = quake4_ai_table[action].kind;
	int i;

	for ( i = QUAKE4_AI_SPECIAL; i <= QUAKE4_AI_RANGED; i++ ) {
		const int ready = now + length + ( i == (int)did ? mind->timer_delay[i] : 0 );
		if ( mind->timer_ready[i] < ready ) {
			mind->timer_ready[i] = ready;
		}
	}
	mind->action_doing = 0;
}

int quake4_ai_circle( int now, int who, int pace ) {
	unsigned int turn;

	if ( pace <= 0 || now < 0 ) {
		return 0;
	}
	now += ( who & 15 ) * ( pace >> 4 );
	if ( now % pace >= pace / 2 ) {
		return 0;
	}
	turn = (unsigned int)( now / pace ) * 2654435761U + (unsigned int)who;
	return ( ( turn >> 13 ) & 1U ) ? 1 : -1;
}

float quake4_ai_reach( const quake4_ai_mind_t *mind ) {
	float reach = 0.0f;
	int i;

	for ( i = 0; i < QUAKE4_AI_ACTIONS; i++ ) {
		const quake4_ai_action_t *a = quake4_ai_state( (quake4_ai_mind_t *)mind, i );

		if ( !a->action_enabled || quake4_ai_table[i].kind != QUAKE4_AI_RANGED ) {
			continue;
		}
		if ( a->action_max_range < 0.0f ) {
			return 2000.0f;
		}
		if ( a->action_max_range > reach ) {
			reach = a->action_max_range;
		}
	}
	return reach;
}

void quake4_ai_order( quake4_ai_mind_t *mind, quake4_ai_order_t kind, int loop, int end_idle, int blend, float distance ) {
	mind->order_kind = kind;
	mind->order_active = kind != QUAKE4_AI_ORDER_NONE;
	mind->order_loop = loop;
	mind->order_end_idle = end_idle;
	mind->order_blend = blend;
	mind->order_distance = distance;
	mind->order_until = 0;
}

void quake4_ai_order_done( quake4_ai_mind_t *mind ) {
	mind->order_active = 0;
}

float quake4_ai_tether_out( const quake4_ai_tether_t *tether, const float *place ) {
	const float x = place[0] - tether->tether_origin[0];
	const float y = place[1] - tether->tether_origin[1];
	float ahead;

	switch ( tether->tether_kind ) {
		case QUAKE4_AI_TETHER_RADIUS:
			return (float)sqrt( x * x + y * y ) - tether->tether_range;
		case QUAKE4_AI_TETHER_BEHIND:
			ahead = x * tether->tether_forward[0] + y * tether->tether_forward[1];
			if ( tether->tether_range > 0.0f && -ahead - tether->tether_range > ahead ) {
				return -ahead - tether->tether_range;
			}
			return ahead;
		default:
			break;
	}
	return -1.0f;
}

void quake4_ai_spawner_trigger( quake4_ai_spawner_t *spawner, int now ) {
	if ( spawner->spawner_each_trigger ) {
		spawner->spawner_on++;
		spawner->spawner_next = now;
		return;
	}
	spawner->spawner_on = !spawner->spawner_on;
	spawner->spawner_next = now;
}

int quake4_ai_spawner_due( const quake4_ai_spawner_t *spawner, int now, int active ) {
	int count;

	if ( !spawner->spawner_on || now < spawner->spawner_next || spawner->spawner_left == 0 ) {
		return 0;
	}
	count = spawner->spawner_each_trigger ? 1 : spawner->spawner_wave;
	if ( spawner->spawner_left > 0 && count > spawner->spawner_left ) {
		count = spawner->spawner_left;
	}
	if ( count > spawner->spawner_max_active - active ) {
		count = spawner->spawner_max_active - active;
	}
	return count > 0 ? count : 0;
}

void quake4_ai_spawner_came( quake4_ai_spawner_t *spawner, int now, int count ) {
	if ( count <= 0 ) {
		return;
	}
	if ( spawner->spawner_left > 0 ) {
		spawner->spawner_left = spawner->spawner_left > count ? spawner->spawner_left - count : 0;
	}
	if ( spawner->spawner_each_trigger ) {
		spawner->spawner_on--;
	}
	spawner->spawner_next = now + spawner->spawner_delay;
}

float quake4_ai_stand( int ranged, int rush, float range, float aggressive, float most, float reach ) {
	if ( rush && ( !ranged || range < aggressive ) ) {
		return 0.0f;
	}
	return most > 0.0f && most < reach ? most : reach;
}

int quake4_ai_hides( int seen, int helpless, int health, int max_health ) {
	return seen && ( helpless || health * 3 < max_health );
}

const char *quake4_ai_where( const float *forward, const float *left, const float *way ) {
	const float flat = (float)sqrt( way[0] * way[0] + way[1] * way[1] );
	const float ahead = way[0] * forward[0] + way[1] * forward[1];
	const float aside = way[0] * left[0] + way[1] * left[1];

	if ( way[2] > flat * 0.6f ) {
		return "lipsync_enemy_high";
	}
	if ( ahead < flat * -0.7f ) {
		return "lipsync_enemy_behind";
	}
	if ( aside > flat * 0.7f ) {
		return "lipsync_enemy_left";
	}
	if ( aside < flat * -0.7f ) {
		return "lipsync_enemy_right";
	}
	return "lipsync_enemy_default";
}

int quake4_ai_rate( const char *text, int *least, int *most ) {
	const char *comma = strchr( text, ',' );
	const float first = (float)atof( text );

	if ( first <= 0.0f ) {
		return 0;
	}
	if ( comma && atof( comma + 1 ) >= first ) {
		*least = (int)( first * 1000.0f );
		*most = (int)( atof( comma + 1 ) * 1000.0f );
	} else {
		*least = (int)( first * 500.0f );
		*most = (int)( first * 1500.0f );
	}
	return 1;
}

int quake4_ai_flinch( int damage, int threshold, int big ) {
	if ( threshold <= 0 || damage < threshold ) {
		return 0;
	}
	return ( big > 0 && damage >= big ) ? 2 : 1;
}

int quake4_ai_heal_to( int health, int max_health, int least, int enough, int amount, int asked ) {
	int healed;

	if ( health >= max_health || health >= enough || ( !asked && health > least ) ) {
		return health;
	}
	healed = health + amount;
	if ( healed < least ) {
		healed = least;
	}
	return healed > max_health ? max_health : healed;
}

int quake4_ai_burst( quake4_ai_mind_t *mind ) {
	const int more = mind->burst_most - mind->burst_least;

	if ( mind->burst_most <= 0 ) {
		return 1;
	}
	return ( mind->burst_least > 0 ? mind->burst_least : 1 ) + ( more > 0 ? (int)( quake4_ai_random( mind ) * (float)( more + 1 ) ) : 0 );
}

quake4_ai_shield_hit_t quake4_ai_shield_hit( quake4_ai_shield_t *shield, int *damage ) {
	if ( shield->shield_left <= 0.0f || *damage <= 0 ) {
		return QUAKE4_AI_SHIELD_NONE;
	}
	shield->shield_left -= (float)*damage;
	*damage = 0;
	if ( shield->shield_left > 0.0f ) {
		return QUAKE4_AI_SHIELD_HELD;
	}
	shield->shield_left = 0.0f;
	return QUAKE4_AI_SHIELD_BROKE;
}

int quake4_ai_shield_asks( quake4_ai_shield_t *shield ) {
	const int asks = shield->shield_left <= 0.0f ? 2 : ( shield->shield_left <= 0.5f * shield->shield_most ? 1 : 0 );

	if ( shield->shield_most <= 0.0f || asks <= shield->shield_asked ) {
		return 0;
	}
	shield->shield_asked = asks;
	return asks;
}

int quake4_ai_shield_charge( quake4_ai_shield_t *shield, float amount, float seconds ) {
	if ( shield->shield_left < shield->shield_most ) {
		shield->shield_left += amount * seconds * 60.0f;
	}
	if ( shield->shield_left < shield->shield_most ) {
		return 1;
	}
	shield->shield_left = shield->shield_most;
	shield->shield_asked = 0;
	return 0;
}

int quake4_ai_avoids( const float *center, float radius, const float *from, const float *to ) {
	const float x = to[0] - from[0], y = to[1] - from[1];
	const float a = center[0] - from[0], b = center[1] - from[1];
	const float c = center[0] - to[0], d = center[1] - to[1];
	const float whole = x * x + y * y;
	float along, p, q;

	if ( a * a + b * b <= radius * radius || c * c + d * d <= radius * radius || whole <= 0.0f ) {
		return 0;
	}
	along = ( a * x + b * y ) / whole;
	if ( along <= 0.0f || along >= 1.0f ) {
		return 0;
	}
	p = a - x * along;
	q = b - y * along;
	return p * p + q * q < radius * radius;
}

typedef struct {
	const char	*name;
	const char	*anim;
} quake4_ai_move_table_t;

static const quake4_ai_move_table_t quake4_ai_moves[QUAKE4_AI_MOVES] = {
	{ NULL,						"" },
	{ "actionDMG",				"range_attack_dmg" },
	{ "actionDMGrenades",		"range_attack_grenade_dm" },
	{ "actionCannon",			"range_cannon" },
	{ "actionCannonSweep",		"range_attack_cannonsweep" },
	{ "actionCharge",			"!charge" },
	{ "actionStomp",			"shockwave_stomp" },
	{ "actionLightningSweep1",	"range_blast" },
	{ "actionLightningSweep2",	"claw_sweep" },
	{ "actionHeal",				"!heal" },
	{ NULL,						"range_attack_grenade_spawn" },
	{ NULL,						"teleport_stomp" },
	{ NULL,						"!takeoff" },
	{ NULL,						"!land" }
};

const char *quake4_ai_boss_anim( quake4_ai_move_t move ) {
	return quake4_ai_moves[move].anim;
}

int quake4_ai_boss_ask( quake4_ai_boss_t *boss, const char *move_name ) {
	int i;

	if ( boss->boss_next || boss->boss_busy || boss->boss_flight ) {
		return 0;
	}
	for ( i = 0; i < QUAKE4_AI_MOVES; i++ ) {
		if ( quake4_ai_moves[i].name && !strcmp( quake4_ai_moves[i].name, move_name ) ) {
			boss->boss_next = i;
			break;
		}
	}
	/* a level asks until it is done: one there is none of is */
	return 1;
}

quake4_ai_move_t quake4_ai_boss_take( quake4_ai_boss_t *boss, int now ) {
	int move = boss->boss_flight;

	boss->boss_busy = 0;
	if ( move ) {
		boss->boss_flight = 0;
	} else if ( now < boss->boss_walk_until ) {
		return QUAKE4_AI_MOVE_NONE;
	} else if ( boss->boss_cornered ) {
		boss->boss_cornered = 0;
		move = QUAKE4_AI_MOVE_TELEPORT;
	} else if ( boss->boss_spawns ) {
		boss->boss_spawns = 0;
		move = QUAKE4_AI_MOVE_SPAWN;
	} else {
		move = boss->boss_next;
		boss->boss_next = 0;
	}
	boss->boss_busy = move != 0;
	return (quake4_ai_move_t)move;
}

float quake4_ai_turn( float yaw, float goal, float most ) {
	float way = (float)fmod( goal - yaw, 360.0 );

	if ( way > 180.0f ) {
		way -= 360.0f;
	} else if ( way < -180.0f ) {
		way += 360.0f;
	}
	if ( way > most ) {
		way = most;
	} else if ( way < -most ) {
		way = -most;
	}
	return yaw + way;
}

/* units in a second, how far it goes, and how much of the floor is up */
#define QUAKE4_AI_WAVE_SPEED	600.0f
#define QUAKE4_AI_WAVE_REACH	720.0f
#define QUAKE4_AI_WAVE_WIDTH	48.0f

static float quake4_ai_wave_at( int start, int now ) {
	return (float)( now - start ) * 0.001f * QUAKE4_AI_WAVE_SPEED;
}

int quake4_ai_wave_under( int start, int now, float distance ) {
	const float front = quake4_ai_wave_at( start, now );

	return distance <= front && distance >= front - QUAKE4_AI_WAVE_WIDTH && distance <= QUAKE4_AI_WAVE_REACH;
}

int quake4_ai_wave_over( int start, int now ) {
	return quake4_ai_wave_at( start, now ) > QUAKE4_AI_WAVE_REACH + QUAKE4_AI_WAVE_WIDTH;
}
