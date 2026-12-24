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

#ifndef __QUAKE4_DEBRIS_H__
#define __QUAKE4_DEBRIS_H__

/*
	What flies about in Quake 4 and hurts nobody: casings, chunks, limbs. A
	piece is where its last bounce sent it, worked out from the time since
	then, so that it is the same at any rate of frames.

	Lengths are in the game's units, times in seconds. The struct is nothing
	but numbers: a savegame has it as it is.
*/

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	float	piece_pos[3];			/* when this flight began */
	float	piece_vel[3];
	float	piece_axis[9];			/* its x, y and z in the world */
	float	piece_spin[3];			/* around the world's axes, radians a second */
	float	piece_began;
	float	piece_ends;				/* and is gone then */
	float	piece_gravity;			/* downwards */
	float	piece_drag;				/* the part of its speed it loses in a second */
	float	piece_bounce;			/* the part of its speed off a wall it keeps */
	float	piece_rub;				/* the part along it it loses */
	int		piece_bounces;
	int		piece_rests;
} quake4_debris_piece_t;

/* Where it is at a time, and how fast it goes. velocity and axis may be NULL. */
void quake4_debris_at( const quake4_debris_piece_t *piece, float time, float pos[3], float velocity[3], float axis[9] );

/* It hit something with that normal, there and then: it bounces, or comes to
 * rest. Is how hard it hit, a speed. */
float quake4_debris_hit( quake4_debris_piece_t *piece, float time, const float pos[3], const float normal[3] );

/* How much of its size it has: it shrinks away in the end */
float quake4_debris_size( const quake4_debris_piece_t *piece, float time );

#ifdef __cplusplus
}
#endif

#endif /* !__QUAKE4_DEBRIS_H__ */
