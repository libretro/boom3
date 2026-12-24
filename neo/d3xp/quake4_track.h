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

#ifndef __QUAKE4_TRACK_H__
#define __QUAKE4_TRACK_H__

/*
	Quake 4's tracks, as far as they are numbers: where something is that has
	gone so far along one, how fast it goes there, and which track comes
	next. Lengths are in the game's units, times in seconds.

	What is reached after some time does not depend on how many frames that
	time was cut into.
*/

#ifdef __cplusplus
extern "C" {
#endif

/* A track is points on its curve, close enough that a third degree curve from
 * one to the next is as good as the track's own */
typedef struct {
	float	point_pos[3];
	float	point_dir[3];		/* the way it goes there, of length 1 */
	float	point_at;			/* how far along the track that is */
} quake4_track_point_t;

/* Fills in the ways and lengths for where the points are, and is the length
 * of it all */
float quake4_track_measure( quake4_track_point_t *points, int num );

/* Where one is at a length along it, and the way it goes there */
void quake4_track_at( const quake4_track_point_t *points, int num, float at, float pos[3], float dir[3] );

/* Goes on for a while, and is how far that was. speed is what it has, and
 * will have; want what it is to have. left is how far the track still goes:
 * it slows down so as to stand at the end, or with less than 0 goes over it. */
float quake4_track_step( float *speed, float want, float accel, float decel, float left, float seconds );

/* The speed to keep beside another: ahead is how far it is in front, and
 * other_speed what it goes at */
float quake4_track_beside( float ahead, float other_speed, float most );

/* The speed not to run into one in front of it, that is so far away */
float quake4_track_behind( float distance, float other_speed, float want, float stand, float slow );

/* If a track of that name is one of those called after ideal: "A_3" and
 * "BtoA_1" are of "A" */
int quake4_track_named( const char *name, const char *ideal );

/* Tracks that go on into others */
#define QUAKE4_TRACK_WAYS	4
#define QUAKE4_TRACK_MOST	256
typedef struct {
	short	node_way[QUAKE4_TRACK_WAYS];	/* others, or -1 */
	short	node_open;
	short	node_goal;
} quake4_track_node_t;

/* Which way to take from one of them: the open one from where a goal is
 * nearest, else the first that is open, else -1 */
int quake4_track_next( const quake4_track_node_t *nodes, int num, int from );

#ifdef __cplusplus
}
#endif

#endif /* !__QUAKE4_TRACK_H__ */
