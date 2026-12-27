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

#include "quake4_cover.h"

#define QUAKE4_COVER_REACH	900.0f		/* as far as one goes for it */
#define QUAKE4_COVER_STAND	60			/* as high as that covers one who stands */

void quake4_cover_set( quake4_cover_t *cover, int flags, int height, int normal_x, int normal_y, float x, float y, float z ) {
	const float nx = (float)( normal_x - 127 ), ny = (float)( normal_y - 127 );
	const float length = (float)sqrt( nx * nx + ny * ny );

	cover->cover_flags = flags;
	cover->cover_height = height;
	cover->cover_normal[0] = length > 0.0f ? nx / length : 0.0f;
	cover->cover_normal[1] = length > 0.0f ? ny / length : 0.0f;
	cover->cover_origin[0] = x;
	cover->cover_origin[1] = y;
	cover->cover_origin[2] = z;
}

static float quake4_cover_flat( const float *a, const float *b, float way[2] ) {
	way[0] = b[0] - a[0];
	way[1] = b[1] - a[1];
	return (float)sqrt( way[0] * way[0] + way[1] * way[1] );
}

float quake4_cover_cost( const quake4_cover_t *cover, const float *self, const float *foe, float least, float most ) {
	float to_foe[2], to_self[2], between[2];
	const float range = quake4_cover_flat( cover->cover_origin, foe, to_foe );
	const float away = quake4_cover_flat( cover->cover_origin, self, to_self );
	const float now = quake4_cover_flat( self, foe, between );
	float ahead;

	if ( !( cover->cover_flags & QUAKE4_COVER_IS ) || !( cover->cover_flags & ( QUAKE4_COVER_LEFT | QUAKE4_COVER_RIGHT | QUAKE4_COVER_OVER ) ) ) {
		return -1.0f;
	}
	if ( range < least || range > most || away > QUAKE4_COVER_REACH || fabs( cover->cover_origin[2] - self[2] ) > 200.0f ) {
		return -1.0f;
	}
	ahead = ( to_foe[0] * cover->cover_normal[0] + to_foe[1] * cover->cover_normal[1] ) / range;
	if ( ahead < 0.6f ) {
		return -1.0f;
	}
	/* not past the enemy to get there */
	if ( away > now * 0.8f && range < now ) {
		return -1.0f;
	}
	return away + ( 1.0f - ahead ) * 400.0f;
}

int quake4_cover_holds( const quake4_cover_t *cover, const float *foe, float nearest ) {
	float way[2];
	const float range = quake4_cover_flat( cover->cover_origin, foe, way );

	return range >= nearest && way[0] * cover->cover_normal[0] + way[1] * cover->cover_normal[1] > range * 0.35f;
}

void quake4_cover_eye( const quake4_cover_t *cover, int side, float eye[3] ) {
	const float aside = side == QUAKE4_COVER_LEFT ? 36.0f : side == QUAKE4_COVER_RIGHT ? -36.0f : 0.0f;

	eye[0] = cover->cover_origin[0] - cover->cover_normal[1] * aside;
	eye[1] = cover->cover_origin[1] + cover->cover_normal[0] * aside;
	eye[2] = cover->cover_origin[2] + ( side == QUAKE4_COVER_OVER || cover->cover_height >= QUAKE4_COVER_STAND ? 64.0f : 44.0f );
}

const char *quake4_cover_anim( const quake4_cover_t *cover, int side ) {
	if ( side == QUAKE4_COVER_OVER ) {
		return "crouch_cover";
	}
	if ( cover->cover_height >= QUAKE4_COVER_STAND ) {
		return side == QUAKE4_COVER_LEFT ? "cover_left" : "cover_right";
	}
	return side == QUAKE4_COVER_LEFT ? "crouch_cover_left" : "crouch_cover_right";
}
