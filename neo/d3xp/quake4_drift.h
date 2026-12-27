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

#ifndef __QUAKE4_DRIFT_H__
#define __QUAKE4_DRIFT_H__

/*
	How a projectile of Quake 4 leaves its straight way: how fast it goes to
	the side and up at a time, with that time the only thing that counts. So
	it goes the same way with any rate of frames, and a save needs no more
	than where the numbers come from.
*/

#ifdef __cplusplus
extern "C" {
#endif

#define QUAKE4_DRIFT_KNOTS	64

typedef enum {
	QUAKE4_DRIFT_NONE,
	QUAKE4_DRIFT_WANDER,		/* from one place beside its way to another */
	QUAKE4_DRIFT_WIND			/* around its way */
} quake4_drift_kind_t;

typedef struct {
	quake4_drift_kind_t	drift_kind;
	unsigned int	drift_seed;
	float			drift_reach;	/* how far from its way */
	float			drift_step;		/* seconds from one place to the next */
	float			drift_speed;	/* at most, on average, between two places */
	float			drift_turn;		/* degrees a second, around its way */
	float			drift_wait;		/* seconds before it begins */
} quake4_drift_t;

void quake4_drift_velocity( const quake4_drift_t *drift, float seconds, float side[2] );

#ifdef __cplusplus
}
#endif

#endif /* !__QUAKE4_DRIFT_H__ */
