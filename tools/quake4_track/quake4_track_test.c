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

#include <stdio.h>
#include <string.h>
#include <math.h>

#include "d3xp/quake4_track.h"

static int quake4_track_failed;

#define CHECK( x ) do { if ( !( x ) ) { printf( "%s:%d: %s\n", __FILE__, __LINE__, #x ); quake4_track_failed = 1; } } while ( 0 )

#define CIRCLE	33
static quake4_track_point_t circle[CIRCLE];

/* a quarter of a circle of 1000 */
static void quake4_track_test_place( void ) {
	const double quarter = 3.14159265358979 / 2.0;
	float all, pos[3], dir[3];
	int i;

	for ( i = 0; i < CIRCLE; i++ ) {
		const double a = quarter * i / ( CIRCLE - 1 );
		circle[i].point_pos[0] = (float)( 1000.0 * sin( a ) );
		circle[i].point_pos[1] = (float)( 1000.0 * cos( a ) );
		circle[i].point_pos[2] = 64.0f;
	}
	all = quake4_track_measure( circle, CIRCLE );
	CHECK( fabs( all - 1000.0 * quarter ) < 0.5 );
	for ( i = 0; i <= 1000; i++ ) {
		const double a = quarter * i / 1000.0;

		quake4_track_at( circle, CIRCLE, all * i / 1000.0f, pos, dir );
		CHECK( fabs( pos[0] - 1000.0 * sin( a ) ) < 0.5 && fabs( pos[1] - 1000.0 * cos( a ) ) < 0.5 );
		CHECK( fabs( pos[2] - 64.0f ) < 0.001 );
		CHECK( dir[0] * cos( a ) - dir[1] * sin( a ) > 0.999 );
	}
	/* no further than the ends */
	quake4_track_at( circle, CIRCLE, -50.0f, pos, dir );
	CHECK( pos[1] == 1000.0f );
	quake4_track_at( circle, CIRCLE, all + 50.0f, pos, dir );
	CHECK( pos[0] > 999.9f );
	quake4_track_at( circle, 0, 1.0f, pos, dir );
	CHECK( pos[0] == 0.0f );
	quake4_track_at( circle, 1, 1.0f, pos, dir );
	CHECK( pos[1] == 1000.0f );
}

/* how far it is, frame by frame; the time it stood still at in when */
static float quake4_track_run( int hz, float want, float accel, float decel, float length, float seconds, float *speed, float *when ) {
	const int num = (int)( seconds * hz + 0.5f );
	float place = 0.0f;
	int i;

	*speed = 0.0f;
	*when = -1.0f;
	for ( i = 0; i < num; i++ ) {
		place += quake4_track_step( speed, want, accel, decel, length >= 0.0f ? length - place : -1.0f, 1.0f / hz );
		if ( *when < 0.0f && length >= 0.0f && place >= length ) {
			*when = (float)( i + 1 ) / hz;
		}
	}
	return place;
}

static void quake4_track_test_speed( void ) {
	static const int rates[] = { 50, 60, 72, 90, 120, 144, 240 };
	int i;

	for ( i = 0; i < (int)( sizeof( rates ) / sizeof( rates[0] ) ); i++ ) {
		float speed, when, place;

		/* 650 at 80 a second is 8.125 seconds and 2640.6 on the way */
		place = quake4_track_run( rates[i], 650.0f, 80.0f, 500.0f, -1.0f, 20.0f, &speed, &when );
		CHECK( fabs( place - ( 2640.625 + 650.0 * 11.875 ) ) < 1.0 );
		CHECK( speed == 650.0f );
		/* on a table: 2 seconds each to speed up and to stop, 100 each */
		place = quake4_track_run( rates[i], 100.0f, 50.0f, 50.0f, 600.0f, 12.0f, &speed, &when );
		CHECK( place == 600.0f && speed == 0.0f );
		CHECK( fabs( when - 8.0f ) < 0.1f );
		/* too short to get to that speed */
		place = quake4_track_run( rates[i], 100.0f, 50.0f, 50.0f, 50.0f, 6.0f, &speed, &when );
		CHECK( place == 50.0f && speed == 0.0f );
		CHECK( fabs( when - 2.0f ) < 0.1f );
		/* none to speed up at */
		place = quake4_track_run( rates[i], 100.0f, 0.0f, 0.0f, 50.0f, 6.0f, &speed, &when );
		CHECK( place == 50.0f );
	}
	/* not faster for one in front of it */
	CHECK( quake4_track_behind( 2000.0f, 300.0f, 1500.0f, 150.0f, 750.0f ) == 1500.0f );
	CHECK( quake4_track_behind( 150.0f, 300.0f, 1500.0f, 150.0f, 750.0f ) == 300.0f );
	CHECK( quake4_track_behind( 0.0f, 300.0f, 1500.0f, 150.0f, 750.0f ) == 0.0f );
	CHECK( quake4_track_behind( 150.0f, 900.0f, 500.0f, 150.0f, 750.0f ) == 500.0f );
	CHECK( quake4_track_beside( 0.0f, 650.0f, 1500.0f ) == 650.0f );
	CHECK( quake4_track_beside( 9000.0f, 650.0f, 1500.0f ) == 1500.0f );
	CHECK( quake4_track_beside( -9000.0f, 650.0f, 1500.0f ) == 0.0f );
}

static void quake4_track_way( quake4_track_node_t *node, int a, int b, int open, int goal ) {
	int i;

	for ( i = 0; i < QUAKE4_TRACK_WAYS; i++ ) {
		node->node_way[i] = -1;
	}
	node->node_way[0] = (short)a;
	node->node_way[1] = (short)b;
	node->node_open = (short)open;
	node->node_goal = (short)goal;
}

static void quake4_track_test_way( void ) {
	quake4_track_node_t nodes[6];

	CHECK( quake4_track_named( "A_3", "A" ) );
	CHECK( quake4_track_named( "BtoA_1", "a" ) );
	CHECK( quake4_track_named( "BtoExitB_2", "ExitB" ) );
	CHECK( !quake4_track_named( "BtoExitB_2", "B" ) );
	CHECK( !quake4_track_named( "BtoA_1", "B" ) );
	CHECK( !quake4_track_named( "A_3", "" ) );
	CHECK( !quake4_track_named( "A", "ExitA" ) );

	/* 0 -> 1 -> 2 -> 0, and by 3 from 1 to 4 */
	quake4_track_way( &nodes[0], 1, -1, 1, 0 );
	quake4_track_way( &nodes[1], 2, 3, 1, 0 );
	quake4_track_way( &nodes[2], 0, -1, 1, 0 );
	quake4_track_way( &nodes[3], 4, -1, 1, 0 );
	quake4_track_way( &nodes[4], -1, -1, 1, 1 );
	CHECK( quake4_track_next( nodes, 5, 0 ) == 1 );
	CHECK( quake4_track_next( nodes, 5, 1 ) == 3 );
	CHECK( quake4_track_next( nodes, 5, 4 ) == -1 );
	nodes[3].node_open = 0;
	CHECK( quake4_track_next( nodes, 5, 1 ) == 2 );
	nodes[2].node_open = 0;
	CHECK( quake4_track_next( nodes, 5, 1 ) == -1 );
	CHECK( quake4_track_next( nodes, 5, 7 ) == -1 );
}

int main( void ) {
	quake4_track_test_place();
	quake4_track_test_speed();
	quake4_track_test_way();
	if ( !quake4_track_failed ) {
		printf( "quake4_track: ok\n" );
	}
	return quake4_track_failed;
}
