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

#include "d3xp/quake4_vehicle.h"

static int quake4_vehicle_failed;

#define CHECK( x ) do { if ( !( x ) ) { printf( "%s:%d: %s\n", __FILE__, __LINE__, #x ); quake4_vehicle_failed = 1; } } while ( 0 )

static void quake4_vehicle_test_guns( void ) {
	const quake4_vehicle_gun_t rockets = { 300, 6, 3000, 6 };
	const quake4_vehicle_gun_t bullets = { 100, 0, 0, 2 };
	quake4_vehicle_gun_state_t state;
	int time, reload, reloads = 0, shots = 0, last = -1;

	quake4_vehicle_gun_init( &rockets, &state );
	for ( time = 0; time < 10000; time += 16 ) {
		const int barrel = quake4_vehicle_gun_fire( &rockets, &state, time, &reload );
		if ( barrel >= 0 ) {
			CHECK( barrel == shots % 6 );
			CHECK( last < 0 || time - last >= 300 - 16 );
			last = time;
			shots++;
		}
		reloads += reload;
		if ( reload ) {
			CHECK( quake4_vehicle_gun_charge( &rockets, &state, time ) == 0.0f );
			CHECK( fabs( quake4_vehicle_gun_charge( &rockets, &state, time + 1500 ) - 0.5 ) < 0.01 );
		}
	}
	/* 1.5 seconds of rockets, 3 to charge */
	CHECK( shots >= 12 && shots <= 18 && reloads == shots / 6 );

	quake4_vehicle_gun_init( &bullets, &state );
	CHECK( quake4_vehicle_gun_fire( &bullets, &state, 0, &reload ) == 0 );
	CHECK( quake4_vehicle_gun_fire( &bullets, &state, 50, &reload ) == -1 );
	CHECK( quake4_vehicle_gun_fire( &bullets, &state, 100, &reload ) == 1 && !reload );
	CHECK( quake4_vehicle_gun_charge( &bullets, &state, 100 ) == 1.0f );

	/* as fast at any rate of frames */
	{
		static const int rates[] = { 50, 60, 72, 90, 120, 144, 165, 240 };
		const quake4_vehicle_gun_t fast = { 80, 0, 0, 1 };
		int i, frame;

		for ( i = 0; i < (int)( sizeof( rates ) / sizeof( rates[0] ) ); i++ ) {
			quake4_vehicle_gun_init( &fast, &state );
			shots = 0;
			for ( frame = 0; frame < 20 * rates[i]; frame++ ) {
				shots += quake4_vehicle_gun_fire( &fast, &state, frame * 1000 / rates[i], &reload ) >= 0;
			}
			CHECK( shots == 250 );
		}
	}
}

static void quake4_vehicle_test_hull( void ) {
	const quake4_vehicle_hull_t hull = { 500.0f, 20.0f, 6000, 100.0f, 50.0f, 6000 };
	quake4_vehicle_hull_state_t state;
	int time, begins = 0;

	quake4_vehicle_hull_init( &hull, &state );
	CHECK( quake4_vehicle_hull_damage( &state, 60.0f, 0, 1000 ) == 0 && state.hull_health == 500.0f );
	CHECK( quake4_vehicle_hull_damage( &state, 60.0f, 0, 1000 ) == 1 && state.hull_health == 500.0f && state.hull_shield == 0.0f );
	CHECK( quake4_vehicle_hull_damage( &state, 60.0f, 0, 1000 ) == 2 && state.hull_health == 440.0f );
	for ( time = 1000; time < 6900; time += 100 ) {
		CHECK( quake4_vehicle_hull_mend( &hull, &state, time, 0.1f ) == 0 && state.hull_health == 440.0f );
	}
	for ( ; time < 20000; time += 100 ) {
		begins += quake4_vehicle_hull_mend( &hull, &state, time, 0.1f );
	}
	CHECK( begins == 1 && state.hull_health == 500.0f && state.hull_shield == 100.0f );
	CHECK( quake4_vehicle_hull_damage( &state, 60.0f, 1, time ) == 2 && state.hull_shield == 100.0f );
	quake4_vehicle_hull_damage( &state, 9000.0f, 1, time );
	quake4_vehicle_hull_mend( &hull, &state, time + 60000, 1.0f );
	CHECK( state.hull_health <= 0.0f );
}

static void quake4_vehicle_test_turn( void ) {
	CHECK( fabs( quake4_vehicle_turn( 170.0f, -170.0f, 90.0f ) - 20.0f ) < 0.01f );
	CHECK( fabs( quake4_vehicle_turn( -170.0f, 170.0f, 5.0f ) + 5.0f ) < 0.01f );
	CHECK( quake4_vehicle_limit( 50.0f, -35.0f, 12.0f ) == 12.0f );
	CHECK( fabs( quake4_vehicle_limit( 350.0f, -35.0f, 12.0f ) + 10.0f ) < 0.01f );
	CHECK( fabs( quake4_vehicle_limit( 150.0f, 0.0f, 0.0f ) - 150.0f ) < 0.01f );
}

static void quake4_vehicle_test_hover( void ) {
	const quake4_vehicle_hover_t hover = { 600.0f, 500.0f, 70.0f };
	const float dt = 1.0f / 60.0f, gravity = 1066.0f;
	float height = 60.0f, speed = 0.0f, lowest = 60.0f, rate = 0.0f;
	float velocity[2] = { 0.0f, 300.0f }, yaw = 0.0f, acceleration[2];
	int i;

	/* let go from above, it comes to rest at its height and never touches */
	for ( i = 0; i < 600; i++ ) {
		speed += ( quake4_vehicle_lift( height, 20.0f, speed, gravity ) - gravity ) * dt;
		height += speed * dt;
		if ( height < lowest ) {
			lowest = height;
		}
	}
	CHECK( lowest > 0.0f );
	CHECK( fabs( height - 20.0f ) < 1.0f && fabs( speed ) < 1.0f );
	CHECK( quake4_vehicle_lift( 51.0f, 20.0f, -1000.0f, gravity ) == 0.0f );

	for ( i = 0; i < 180; i++ ) {
		quake4_vehicle_drive( &hover, 1.0f, 0.0f, velocity, dt, acceleration );
		velocity[0] += acceleration[0] * dt;
		velocity[1] += acceleration[1] * dt;
	}
	CHECK( fabs( velocity[0] - 600.0f ) < 1.0f && fabs( velocity[1] ) < 1.0f );
	for ( i = 0; i < 180; i++ ) {
		quake4_vehicle_drive( &hover, 0.0f, 0.0f, velocity, dt, acceleration );
		velocity[0] += acceleration[0] * dt;
	}
	CHECK( fabs( velocity[0] ) < 0.1f );

	{
		float places[4][2] = { { 100, 70 }, { -110, 70 }, { 100, -70 }, { -110, -70 } }, heights[4], slope[2];

		for ( i = 0; i < 4; i++ ) {
			heights[i] = 50.0f + 0.3f * places[i][0] - 0.1f * places[i][1];
		}
		quake4_vehicle_slope( places, heights, 4, slope );
		CHECK( fabs( slope[0] - 0.3f ) < 0.001f && fabs( slope[1] + 0.1f ) < 0.001f );
		quake4_vehicle_slope( places, heights, 0, slope );
		CHECK( slope[0] == 0.0f && slope[1] == 0.0f );
	}

	/* both ways at once is no faster */
	quake4_vehicle_drive( &hover, 1.0f, 1.0f, velocity, 1000.0f, acceleration );
	CHECK( fabs( acceleration[0] * acceleration[0] + acceleration[1] * acceleration[1] - 0.36f ) < 0.01f );

	/* turns to where it is to be, and does not swing past it by much */
	for ( i = 0; i < 240; i++ ) {
		rate = quake4_vehicle_steer( &hover, 90.0f - yaw, rate, dt );
		yaw += rate * dt;
		CHECK( rate <= 70.01f && yaw < 92.0f );
	}
	CHECK( fabs( yaw - 90.0f ) < 0.5f );
}

/* plays what it says, 42 frames for a cycle and 20 for all else */
static quake4_vehicle_walk_state_t walker;
static char walker_anim[64];
static float walker_frame;
static int walker_loops;

static int quake4_vehicle_step( int powered, int forward, int left, float turning ) {
	quake4_vehicle_walk_anim_t anim;
	const float length = !strcmp( walker_anim, "forward" ) || !strcmp( walker_anim, "backward" ) ? 42.0f : 20.0f;
	int done;

	walker_frame += 0.6f;
	done = walker_frame >= length;
	if ( done && walker_loops ) {
		walker_frame -= length - 1.0f;
	}
	quake4_vehicle_walk( &walker, powered, forward, left, turning, walker_frame, done, &anim );
	if ( anim.anim_name ) {
		strcpy( walker_anim, anim.anim_name );
		walker_loops = anim.anim_loops;
		walker_frame = 1.0f;
		return 1;
	}
	return 0;
}

/* until the next animation, and what it is */
static const char *quake4_vehicle_until( int powered, int forward, int left, float turning ) {
	int i;

	for ( i = 0; i < 500; i++ ) {
		if ( quake4_vehicle_step( powered, forward, left, turning ) ) {
			return walker_anim;
		}
	}
	return "";
}

static void quake4_vehicle_test_walk( void ) {
	int i;

	walker.walk_state = QUAKE4_WALK_OFFLINE;
	CHECK( !strcmp( quake4_vehicle_until( 0, 1, 0, 0.0f ), "" ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, 0, 0, 0.0f ), "start" ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, 0, 0, 0.0f ), "idle" ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, 0, 0, 5.0f ), "" ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, 1, 0, 0.0f ), "forward_start" ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, 1, 0, 0.0f ), "forward" ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, 1, 0, 0.0f ), "" ) );
	/* whenever it is let go it stops, and from a foot that fits */
	for ( i = 0; i < 80; i++ ) {
		int j;

		for ( j = 0; j <= i; j++ ) {
			quake4_vehicle_step( 1, 1, 0, 0.0f );
		}
		CHECK( !strcmp( walker_anim, "forward" ) );
		CHECK( !strncmp( quake4_vehicle_until( 1, 0, 0, 0.0f ), "forward_stop_", 13 ) );
		CHECK( !strcmp( quake4_vehicle_until( 1, 0, 0, 0.0f ), "idle" ) );
		quake4_vehicle_until( 1, 1, 0, 0.0f );
		quake4_vehicle_until( 1, 1, 0, 0.0f );
	}
	/* the other way around it stops first */
	CHECK( !strncmp( quake4_vehicle_until( 1, -1, 0, 0.0f ), "forward_stop_", 13 ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, -1, 0, 0.0f ), "backward_start" ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, -1, 0, 0.0f ), "backward" ) );
	CHECK( !strncmp( quake4_vehicle_until( 1, 0, 1, 0.0f ), "backward_stop_", 14 ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, 0, 1, 0.0f ), "strafe_left" ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, 0, 1, 0.0f ), "" ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, 0, 0, -30.0f ), "turn_right" ) );
	CHECK( !strcmp( quake4_vehicle_until( 1, 0, 0, 30.0f ), "turn_left" ) );
	CHECK( !strcmp( quake4_vehicle_until( 0, 0, 0, 30.0f ), "stop" ) );
	CHECK( !strcmp( quake4_vehicle_until( 0, 0, 0, 0.0f ), "idle_offline" ) );
}

int main( void ) {
	quake4_vehicle_test_guns();
	quake4_vehicle_test_hull();
	quake4_vehicle_test_turn();
	quake4_vehicle_test_hover();
	quake4_vehicle_test_walk();
	if ( !quake4_vehicle_failed ) {
		printf( "quake4_vehicle: ok\n" );
	}
	return quake4_vehicle_failed;
}
