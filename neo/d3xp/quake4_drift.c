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

#include <math.h>

#include "quake4_drift.h"

#define QUAKE4_DRIFT_RAD	( 3.14159265f / 180.0f )
#define QUAKE4_DRIFT_WIDEN	0.5f	/* seconds until it is all of the way out */

/* -1 to 1, always the same for the same two numbers */
static float quake4_drift_random( unsigned int seed, unsigned int which ) {
	unsigned int x = ( seed ^ ( which * 0x9e3779b9u ) ) & 0xffffffffu;

	x = ( ( x ^ ( x >> 16 ) ) * 0x45d9f3bu ) & 0xffffffffu;
	x = ( ( x ^ ( x >> 16 ) ) * 0x45d9f3bu ) & 0xffffffffu;
	x ^= x >> 16;
	return (float)( x & 0xffffu ) / 32767.5f - 1.0f;
}

/*
================
From one place to the next

It stands still beside its way where it turns, so that there is no edge in it.
================
*/
static void quake4_drift_wander( const quake4_drift_t *drift, float seconds, float side[2] ) {
	const float most = drift->drift_speed * drift->drift_step;
	float at[2] = { 0.0f, 0.0f }, go[2] = { 0.0f, 0.0f };
	float along;
	int knot, i, j;

	if ( drift->drift_step <= 0.0f ) {
		return;
	}
	if ( seconds >= drift->drift_step * QUAKE4_DRIFT_KNOTS ) {
		return;
	}
	knot = (int)( seconds / drift->drift_step );
	along = seconds / drift->drift_step - (float)knot;
	for ( i = 0; i <= knot; i++ ) {
		float length;

		for ( j = 0; j < 2; j++ ) {
			at[j] += go[j];
			/* in a square within the circle */
			go[j] = 0.7071f * drift->drift_reach * quake4_drift_random( drift->drift_seed, (unsigned int)( i * 2 + j ) ) - at[j];
		}
		length = (float)sqrt( go[0] * go[0] + go[1] * go[1] );
		if ( length > most ) {
			go[0] *= most / length;
			go[1] *= most / length;
		}
	}
	for ( j = 0; j < 2; j++ ) {
		side[j] = go[j] * 6.0f * along * ( 1.0f - along ) / drift->drift_step;
	}
}

static void quake4_drift_wind( const quake4_drift_t *drift, float seconds, float side[2] ) {
	const float turn = drift->drift_turn * QUAKE4_DRIFT_RAD * ( quake4_drift_random( drift->drift_seed, 1 ) < 0.0f ? -1.0f : 1.0f );
	const float angle = 3.14159265f * quake4_drift_random( drift->drift_seed, 0 ) + turn * seconds;
	const float out = seconds < QUAKE4_DRIFT_WIDEN ? seconds / QUAKE4_DRIFT_WIDEN : 1.0f;
	const float wider = seconds < QUAKE4_DRIFT_WIDEN ? drift->drift_reach / QUAKE4_DRIFT_WIDEN : 0.0f;
	const float c = (float)cos( angle ), s = (float)sin( angle );

	side[0] = wider * c - drift->drift_reach * out * turn * s;
	side[1] = wider * s + drift->drift_reach * out * turn * c;
}

void quake4_drift_velocity( const quake4_drift_t *drift, float seconds, float side[2] ) {
	side[0] = side[1] = 0.0f;
	seconds -= drift->drift_wait;
	if ( seconds < 0.0f ) {
		return;
	}
	if ( drift->drift_kind == QUAKE4_DRIFT_WANDER ) {
		quake4_drift_wander( drift, seconds, side );
	} else if ( drift->drift_kind == QUAKE4_DRIFT_WIND ) {
		quake4_drift_wind( drift, seconds, side );
	}
}
