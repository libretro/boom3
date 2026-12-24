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

#include "quake4_vehicle.h"

static float quake4_vehicle_wrap( float angle ) {
	angle = (float)fmod( angle, 360.0 );
	if ( angle > 180.0f ) {
		angle -= 360.0f;
	} else if ( angle <= -180.0f ) {
		angle += 360.0f;
	}
	return angle;
}

static float quake4_vehicle_clamp( float x, float least, float most ) {
	return x < least ? least : ( x > most ? most : x );
}

float quake4_vehicle_turn( float from, float to, float most ) {
	return quake4_vehicle_clamp( quake4_vehicle_wrap( to - from ), -most, most );
}

float quake4_vehicle_limit( float angle, float least, float most ) {
	angle = quake4_vehicle_wrap( angle );
	return least == most ? angle : quake4_vehicle_clamp( angle, least, most );
}

/*
================
Guns
================
*/
#define QUAKE4_VEHICLE_LATE	21		/* a frame, at no less than 50 of them a second */

void quake4_vehicle_gun_init( const quake4_vehicle_gun_t *gun, quake4_vehicle_gun_state_t *state ) {
	memset( state, 0, sizeof( *state ) );
	state->gun_left = gun->gun_loads;
}

/* what it charged since the last look */
static void quake4_vehicle_gun_load( const quake4_vehicle_gun_t *gun, quake4_vehicle_gun_state_t *state, int time ) {
	if ( gun->gun_loads > 0 && state->gun_left <= 0 && time >= state->gun_charged ) {
		state->gun_left = gun->gun_loads;
	}
}

int quake4_vehicle_gun_fire( const quake4_vehicle_gun_t *gun, quake4_vehicle_gun_state_t *state, int time, int *reload ) {
	int barrel;

	*reload = 0;
	quake4_vehicle_gun_load( gun, state, time );
	if ( time < state->gun_next || ( gun->gun_loads > 0 && state->gun_left <= 0 ) ) {
		return -1;
	}
	/* what a frame was late for this shot is not added to the next, or the
	 * gun would be slower at some rates of frames than at others */
	state->gun_next = ( time - state->gun_next < QUAKE4_VEHICLE_LATE ? state->gun_next : time ) + gun->gun_delay;
	if ( gun->gun_loads > 0 && --state->gun_left <= 0 ) {
		state->gun_charged = time + gun->gun_charge_time;
		*reload = 1;
	}
	barrel = state->gun_barrel;
	state->gun_barrel = gun->gun_barrels > 0 ? ( barrel + 1 ) % gun->gun_barrels : 0;
	return barrel;
}

float quake4_vehicle_gun_charge( const quake4_vehicle_gun_t *gun, const quake4_vehicle_gun_state_t *state, int time ) {
	if ( gun->gun_loads <= 0 || state->gun_left > 0 || gun->gun_charge_time <= 0 ) {
		return 1.0f;
	}
	return quake4_vehicle_clamp( 1.0f - (float)( state->gun_charged - time ) / (float)gun->gun_charge_time, 0.0f, 1.0f );
}

/*
================
Shield and hull
================
*/
void quake4_vehicle_hull_init( const quake4_vehicle_hull_t *hull, quake4_vehicle_hull_state_t *state ) {
	state->hull_health = hull->hull_max;
	state->hull_shield = hull->shield_max;
	state->hull_hit = -1000000;
}

int quake4_vehicle_hull_damage( quake4_vehicle_hull_state_t *state, float damage, int no_shield, int time ) {
	state->hull_hit = time;
	if ( !no_shield && state->hull_shield > 0.0f ) {
		state->hull_shield -= damage;
		if ( state->hull_shield > 0.0f ) {
			return 0;
		}
		/* what breaks it does not get through it */
		state->hull_shield = 0.0f;
		return 1;
	}
	state->hull_health -= damage;
	return 2;
}

int quake4_vehicle_hull_mend( const quake4_vehicle_hull_t *hull, quake4_vehicle_hull_state_t *state, int time, float seconds ) {
	int begins = 0;

	if ( state->hull_health > 0.0f && hull->hull_rate > 0.0f && time >= state->hull_hit + hull->hull_wait
			&& state->hull_health < hull->hull_max ) {
		state->hull_health += hull->hull_rate * seconds;
		if ( state->hull_health > hull->hull_max ) {
			state->hull_health = hull->hull_max;
		}
	}
	if ( hull->shield_rate > 0.0f && time >= state->hull_hit + hull->shield_wait && state->hull_shield < hull->shield_max ) {
		begins = state->hull_shield <= 0.0f;
		state->hull_shield += hull->shield_rate * seconds;
		if ( state->hull_shield > hull->shield_max ) {
			state->hull_shield = hull->shield_max;
		}
	}
	return begins;
}

/*
================
Hovering

A spring that swings a little over once a second, and is damped to less than
one swing. At the height it is to be at it carries its share of the weight.
================
*/
#define HOVER_STIFF		55.0f
#define HOVER_DAMP		9.0f

float quake4_vehicle_lift( float distance, float height, float speed_up, float gravity ) {
	const float reach = height * QUAKE4_VEHICLE_REACH;
	float lift;

	if ( distance >= reach || height <= 0.0f ) {
		return 0.0f;
	}
	/* the weight it carries fades out to where the pad has nothing under it */
	lift = distance <= height ? gravity : gravity * ( reach - distance ) / ( reach - height );
	if ( distance < height ) {
		lift += HOVER_STIFF * ( height - distance );
	}
	lift -= HOVER_DAMP * speed_up;
	/* it does not pull down, and is no catapult */
	return quake4_vehicle_clamp( lift, 0.0f, gravity * 5.0f );
}

void quake4_vehicle_drive( const quake4_vehicle_hover_t *hover, float forward, float left, const float velocity[2],
		float seconds, float acceleration[2] ) {
	const float size = (float)sqrt( forward * forward + left * left );
	/* it rolls out slower than it drives */
	const float most = hover->hover_accel * ( size == 0.0f ? 0.6f : 1.0f );
	const float scale = size > 1.0f ? hover->hover_speed / size : hover->hover_speed;
	float over;

	if ( seconds <= 0.0f ) {
		acceleration[0] = acceleration[1] = 0.0f;
		return;
	}
	acceleration[0] = ( forward * scale - velocity[0] ) / seconds;
	acceleration[1] = ( left * scale - velocity[1] ) / seconds;
	over = (float)sqrt( acceleration[0] * acceleration[0] + acceleration[1] * acceleration[1] );
	if ( over > most ) {
		acceleration[0] *= most / over;
		acceleration[1] *= most / over;
	}
}

void quake4_vehicle_slope( float places[][2], const float *heights, int num, float slope[2] ) {
	int axis, i;

	/* they are at the corners of a rectangle, more or less, so that one way
	 * says nothing of the other */
	for ( axis = 0; axis < 2; axis++ ) {
		float middle = 0.0f, height = 0.0f, over = 0.0f, under = 0.0f;

		slope[axis] = 0.0f;
		for ( i = 0; i < num; i++ ) {
			middle += places[i][axis] / (float)num;
			height += heights[i] / (float)num;
		}
		for ( i = 0; i < num; i++ ) {
			const float from = places[i][axis] - middle;
			over += from * ( heights[i] - height );
			under += from * from;
		}
		if ( under > 1.0f ) {
			slope[axis] = quake4_vehicle_clamp( over / under, -1.0f, 1.0f );
		}
	}
}

float quake4_vehicle_steer( const quake4_vehicle_hover_t *hover, float to_go, float rate, float seconds ) {
	const float want = quake4_vehicle_clamp( to_go * 3.0f, -hover->hover_turn, hover->hover_turn );
	const float most = hover->hover_turn * 5.0f * seconds;

	return rate + quake4_vehicle_clamp( want - rate, -most, most );
}

/*
================
Walking
================
*/

/* Where in the cycle its feet are as at the start of an animation that ends
 * it. Stopping waits for the next of these. */
typedef struct {
	float		stop_frame;
	const char	*stop_anim;
} quake4_vehicle_walk_stop_t;

static const quake4_vehicle_walk_stop_t walk_stops[2][4] = {
	{
		{ 2.0f,		"forward_stop_leftmid" },
		{ 6.0f,		"forward_stop_left" },
		{ 23.0f,	"forward_stop_rightmid" },
		{ 27.0f,	"forward_stop_right" }
	}, {
		{ 1.0f,		"backward_stop_leftmid" },
		{ 7.0f,		"backward_stop_left" },
		{ 22.0f,	"backward_stop_rightmid" },
		{ 28.0f,	"backward_stop_right" }
	}
};

/* the stop that lies between two frames of the cycle, which may have come
 * around between them */
static const char *quake4_vehicle_walk_stop( int back, float before, float now ) {
	int i;

	for ( i = 0; i < 4; i++ ) {
		const float frame = walk_stops[back][i].stop_frame;
		if ( before <= now ? ( frame > before && frame <= now ) : ( frame > before || frame <= now ) ) {
			return walk_stops[back][i].stop_anim;
		}
	}
	return NULL;
}

static void quake4_vehicle_walk_to( quake4_vehicle_walk_state_t *state, quake4_vehicle_walk_anim_t *anim,
		quake4_vehicle_walk_t next, const char *name, int loops, int blend ) {
	state->walk_state = next;
	state->walk_frame = 0.0f;
	anim->anim_name = name;
	anim->anim_loops = loops;
	anim->anim_blend = blend;
}

#define WALK_TURN_MORE		8.0f	/* what is less is turned on the spot */

/* from standing, to whatever is asked for */
static void quake4_vehicle_walk_begin( quake4_vehicle_walk_state_t *state, int powered, int forward, int left,
		float turning, quake4_vehicle_walk_anim_t *anim ) {
	if ( !powered ) {
		quake4_vehicle_walk_to( state, anim, QUAKE4_WALK_POWER_DOWN, "stop", 0, 4 );
	} else if ( forward > 0 ) {
		quake4_vehicle_walk_to( state, anim, QUAKE4_WALK_START, "forward_start", 0, 4 );
	} else if ( forward < 0 ) {
		quake4_vehicle_walk_to( state, anim, QUAKE4_WALK_BACK_START, "backward_start", 0, 4 );
	} else if ( left ) {
		if ( state->walk_state != ( left > 0 ? QUAKE4_WALK_LEFT : QUAKE4_WALK_RIGHT ) ) {
			quake4_vehicle_walk_to( state, anim, left > 0 ? QUAKE4_WALK_LEFT : QUAKE4_WALK_RIGHT,
				left > 0 ? "strafe_left" : "strafe_right", 1, 6 );
		}
	} else if ( turning > WALK_TURN_MORE || turning < -WALK_TURN_MORE ) {
		const quake4_vehicle_walk_t side = turning > 0.0f ? QUAKE4_WALK_TURN_LEFT : QUAKE4_WALK_TURN_RIGHT;
		if ( state->walk_state != (int)side ) {
			quake4_vehicle_walk_to( state, anim, side, turning > 0.0f ? "turn_left" : "turn_right", 1, 6 );
		}
	} else if ( state->walk_state != QUAKE4_WALK_STAND ) {
		quake4_vehicle_walk_to( state, anim, QUAKE4_WALK_STAND, "idle", 1, 6 );
	}
}

void quake4_vehicle_walk( quake4_vehicle_walk_state_t *state, int powered, int forward, int left,
		float turning, float frame, int done, quake4_vehicle_walk_anim_t *anim ) {
	const float before = state->walk_frame;

	anim->anim_name = NULL;
	anim->anim_loops = 0;
	anim->anim_blend = 0;
	state->walk_frame = frame;

	switch ( state->walk_state ) {
		case QUAKE4_WALK_OFFLINE:
			if ( powered ) {
				quake4_vehicle_walk_to( state, anim, QUAKE4_WALK_POWER_UP, "start", 0, 0 );
			}
			break;
		case QUAKE4_WALK_POWER_UP:
			if ( done ) {
				quake4_vehicle_walk_begin( state, powered, forward, left, turning, anim );
			}
			break;
		case QUAKE4_WALK_POWER_DOWN:
			if ( done ) {
				quake4_vehicle_walk_to( state, anim, QUAKE4_WALK_OFFLINE, "idle_offline", 1, 0 );
			}
			break;
		case QUAKE4_WALK_START:
			if ( done ) {
				quake4_vehicle_walk_to( state, anim, QUAKE4_WALK_GO, "forward", 1, 0 );
			}
			break;
		case QUAKE4_WALK_BACK_START:
			if ( done ) {
				quake4_vehicle_walk_to( state, anim, QUAKE4_WALK_BACK, "backward", 1, 0 );
			}
			break;
		case QUAKE4_WALK_GO:
		case QUAKE4_WALK_BACK: {
			const int back = state->walk_state == QUAKE4_WALK_BACK;
			const char *stop;

			if ( powered && ( back ? forward < 0 : forward > 0 ) ) {
				break;
			}
			stop = quake4_vehicle_walk_stop( back, before, frame );
			if ( stop ) {
				quake4_vehicle_walk_to( state, anim, back ? QUAKE4_WALK_BACK_STOP : QUAKE4_WALK_STOP, stop, 0, 1 );
			}
			break;
		}
		case QUAKE4_WALK_STOP:
		case QUAKE4_WALK_BACK_STOP:
			if ( done ) {
				quake4_vehicle_walk_begin( state, powered, forward, left, turning, anim );
			}
			break;
		default:
			quake4_vehicle_walk_begin( state, powered, forward, left, turning, anim );
			break;
	}
}
