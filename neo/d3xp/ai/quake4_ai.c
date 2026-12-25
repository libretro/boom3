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
#include <string.h>

#include <math.h>

#include "quake4_ai.h"

typedef struct {
	const char			*name;
	quake4_ai_kind_t	kind;
	float				rate;		/* seconds, where the def has none */
} quake4_ai_table_t;

/* In the order they are thought of. */
static const quake4_ai_table_t quake4_ai_table[QUAKE4_AI_ACTIONS] = {
	{ "meleeAttack",		QUAKE4_AI_MELEE,	0.2f },
	{ "elbowAttack",		QUAKE4_AI_MELEE,	1.0f },
	{ "meleeMoveAttack",	QUAKE4_AI_MELEE,	0.5f },
	{ "slashMoveAttack",	QUAKE4_AI_MELEE,	0.5f },
	{ "popupAttack",		QUAKE4_AI_MELEE,	4.0f },
	{ "leapAttack",			QUAKE4_AI_SPECIAL,	3.0f },
	{ "chargeAttack",		QUAKE4_AI_SPECIAL,	4.0f },
	{ "specialAttack",		QUAKE4_AI_SPECIAL,	5.0f },
	{ "grenadeAttack",		QUAKE4_AI_SPECIAL,	4.0f },
	{ "rocketAttack",		QUAKE4_AI_SPECIAL,	3.0f },
	{ "missileAttack",		QUAKE4_AI_SPECIAL,	4.0f },
	{ "railgunAttack",		QUAKE4_AI_SPECIAL,	6.0f },
	{ "plasmaAttack",		QUAKE4_AI_SPECIAL,	3.0f },
	{ "dmgAttack",			QUAKE4_AI_SPECIAL,	6.0f },
	{ "lightningAttack",	QUAKE4_AI_SPECIAL,	4.0f },
	{ "nailgunAttack",		QUAKE4_AI_RANGED,	1.0f },
	{ "blasterAttack",		QUAKE4_AI_RANGED,	1.0f },
	{ "mgunAttack",			QUAKE4_AI_RANGED,	1.0f },
	{ "whipAttack",			QUAKE4_AI_RANGED,	1.5f },
	{ "rangedAttack",		QUAKE4_AI_RANGED,	1.0f },
	{ "jumpBack",			QUAKE4_AI_EVADE,	4.0f },
	{ "evadeLeft",			QUAKE4_AI_EVADE,	3.0f },
	{ "evadeRight",			QUAKE4_AI_EVADE,	3.0f },
	{ "strafe",				QUAKE4_AI_EVADE,	3.0f },
	{ "sidestepLeft",		QUAKE4_AI_EVADE,	5.0f },
	{ "sidestepRight",		QUAKE4_AI_EVADE,	5.0f },
	{ "dodge",				QUAKE4_AI_EVADE,	4.0f },
	{ "angry",				QUAKE4_AI_EVADE,	10.0f }
};

const char *quake4_ai_action_name( int action ) {
	if ( action < 0 || action >= QUAKE4_AI_ACTIONS ) {
		return NULL;
	}
	return quake4_ai_table[action].name;
}

quake4_ai_kind_t quake4_ai_action_kind( int action ) {
	return quake4_ai_table[action].kind;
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
	a = &mind->mind_actions[action];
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

int quake4_ai_choose( quake4_ai_mind_t *mind, int now, float range, int enemy_seen, int hurt ) {
	int i;

	for ( i = 0; i < QUAKE4_AI_ACTIONS; i++ ) {
		quake4_ai_action_t *a = &mind->mind_actions[i];
		const quake4_ai_kind_t kind = quake4_ai_table[i].kind;

		if ( !a->action_enabled || now < a->action_ready ) {
			continue;
		}
		if ( range < a->action_min_range || ( a->action_max_range >= 0.0f && range > a->action_max_range ) ) {
			continue;
		}
		if ( kind == QUAKE4_AI_EVADE ? !hurt : !enemy_seen ) {
			continue;
		}
		/* asked again after as long whether it does it or not, or a small
		 * chance would come up within a few frames */
		a->action_ready = now + (int)( (float)a->action_delay * ( 0.75f + 0.5f * quake4_ai_random( mind ) ) );
		if ( quake4_ai_random( mind ) >= a->action_chance ) {
			continue;
		}
		return i;
	}
	return -1;
}

float quake4_ai_reach( const quake4_ai_mind_t *mind ) {
	float reach = 0.0f;
	int i;

	for ( i = 0; i < QUAKE4_AI_ACTIONS; i++ ) {
		const quake4_ai_action_t *a = &mind->mind_actions[i];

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

int quake4_ai_heal_to( int health, int max_health, int least, int enough, int amount, int asked ) {
	int healed;

	if ( health <= 0 || health >= max_health || health >= enough || ( !asked && health > least ) ) {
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
