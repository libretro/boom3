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

#ifndef __QUAKE4_COVER_H__
#define __QUAKE4_COVER_H__

/*
	The places to fight from behind something, that the .aas files of
	Quake 4 have. Each says how high it is, which way it covers, and where
	one can lean out of it.
*/

#ifdef __cplusplus
extern "C" {
#endif

#define QUAKE4_COVER_IS		1
#define QUAKE4_COVER_LEFT	2
#define QUAKE4_COVER_RIGHT	4
#define QUAKE4_COVER_OVER	8

typedef struct {
	int		cover_flags;
	int		cover_height;
	float	cover_normal[2];	/* to where it covers */
	float	cover_origin[3];
} quake4_cover_t;

/* from the numbers in the file */
void quake4_cover_set( quake4_cover_t *cover, int flags, int height, int normal_x, int normal_y, float x, float y, float z );

/* What it takes to go there, or below 0 for one that is of no use: too far
 * off, on the wrong side of it, or not at the distance to fight from. */
float quake4_cover_cost( const quake4_cover_t *cover, const float *self, const float *foe, float least, float most );

/* The enemy is still on the other side of it, and not on top of it */
int quake4_cover_holds( const quake4_cover_t *cover, const float *foe, float nearest );

/* Where the eyes are when leaning out to one of its sides */
void quake4_cover_eye( const quake4_cover_t *cover, int side, float eye[3] );

/* What the animations for a side of it begin with */
const char *quake4_cover_anim( const quake4_cover_t *cover, int side );

#ifdef __cplusplus
}
#endif

#endif /* !__QUAKE4_COVER_H__ */
