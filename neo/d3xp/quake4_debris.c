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
#include <string.h>

#include "quake4_debris.h"

#define QUAKE4_DEBRIS_REST		40.0f	/* slower than that off the ground it lies there */
#define QUAKE4_DEBRIS_BOUNCES	12		/* and after so many it does as well */
#define QUAKE4_DEBRIS_SHRINKS	0.5f

/* turned around an axis through 0 */
static void quake4_debris_turn( const float spin[3], float time, const float from[9], float to[9] ) {
	const float rate = (float)sqrt( spin[0] * spin[0] + spin[1] * spin[1] + spin[2] * spin[2] );
	const float s = (float)sin( rate * time ), c = (float)cos( rate * time );
	float n[3];
	int i, j;

	if ( rate <= 0.0001f ) {
		memcpy( to, from, 9 * sizeof( to[0] ) );
		return;
	}
	for ( j = 0; j < 3; j++ ) {
		n[j] = spin[j] / rate;
	}
	for ( i = 0; i < 9; i += 3 ) {
		const float *v = from + i;
		const float along = ( n[0] * v[0] + n[1] * v[1] + n[2] * v[2] ) * ( 1.0f - c );

		to[i + 0] = v[0] * c + ( n[1] * v[2] - n[2] * v[1] ) * s + n[0] * along;
		to[i + 1] = v[1] * c + ( n[2] * v[0] - n[0] * v[2] ) * s + n[1] * along;
		to[i + 2] = v[2] * c + ( n[0] * v[1] - n[1] * v[0] ) * s + n[2] * along;
	}
}

void quake4_debris_at( const quake4_debris_piece_t *piece, float time, float pos[3], float velocity[3], float axis[9] ) {
	const float t = piece->piece_rests || time < piece->piece_began ? 0.0f : time - piece->piece_began;
	const float k = piece->piece_drag;
	int i;

	for ( i = 0; i < 3; i++ ) {
		const float g = i == 2 ? -piece->piece_gravity : 0.0f;
		const float v = piece->piece_vel[i];

		if ( k * t < 0.001f ) {
			pos[i] = piece->piece_pos[i] + ( v + 0.5f * g * t ) * t;
			if ( velocity ) {
				velocity[i] = v + g * t;
			}
		} else {
			/* it falls no faster than g / k */
			const float left = (float)exp( -k * t );

			pos[i] = piece->piece_pos[i] + g / k * t + ( v - g / k ) * ( 1.0f - left ) / k;
			if ( velocity ) {
				velocity[i] = g / k + ( v - g / k ) * left;
			}
		}
		if ( velocity && piece->piece_rests ) {
			velocity[i] = 0.0f;
		}
	}
	if ( axis ) {
		quake4_debris_turn( piece->piece_spin, t, piece->piece_axis, axis );
	}
}

float quake4_debris_hit( quake4_debris_piece_t *piece, float time, const float pos[3], const float normal[3] ) {
	float at[3], velocity[3], axis[9], into, off;
	int i;

	quake4_debris_at( piece, time, at, velocity, axis );
	into = -( velocity[0] * normal[0] + velocity[1] * normal[1] + velocity[2] * normal[2] );
	if ( into < 0.0f ) {
		into = 0.0f;
	}
	off = into * piece->piece_bounce;
	for ( i = 0; i < 3; i++ ) {
		const float along = velocity[i] + normal[i] * into;

		piece->piece_pos[i] = pos[i];
		piece->piece_vel[i] = along * ( 1.0f - piece->piece_rub ) + normal[i] * off;
		/* it turns less with each, and the other way */
		piece->piece_spin[i] *= -0.6f;
	}
	memcpy( piece->piece_axis, axis, sizeof( piece->piece_axis ) );
	piece->piece_began = time;
	if ( ( normal[2] > 0.7f && off < QUAKE4_DEBRIS_REST ) || ++piece->piece_bounces >= QUAKE4_DEBRIS_BOUNCES ) {
		piece->piece_rests = 1;
	}
	return into;
}

float quake4_debris_size( const quake4_debris_piece_t *piece, float time ) {
	const float left = ( piece->piece_ends - time ) / QUAKE4_DEBRIS_SHRINKS;

	return left >= 1.0f ? 1.0f : ( left <= 0.0f ? 0.0f : left );
}
