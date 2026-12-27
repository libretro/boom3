/* Where a projectile is after some time does not depend on the rate of
   frames, it does not get further from its way than it may, and it does
   leave it. */
#include <math.h>
#include <stdio.h>

#include "d3xp/quake4_drift.h"

static int bad = 0;

static void go( const quake4_drift_t *d, int rate, float at[3] ) {
	int i;

	at[0] = at[1] = at[2] = 0.0f;
	for ( i = 0; i < rate * 5; i++ ) {
		float side[2], off;

		quake4_drift_velocity( d, ( (float)i + 0.5f ) / (float)rate, side );
		at[0] += side[0] / (float)rate;
		at[1] += side[1] / (float)rate;
		off = (float)sqrt( at[0] * at[0] + at[1] * at[1] );
		if ( off > at[2] ) {
			at[2] = off;
		}
	}
}

int main( void ) {
	quake4_drift_t d[4];
	unsigned int seed;
	int i, j;

	for ( i = 0; i < 4; i++ ) {
		d[i].drift_kind = i < 2 ? QUAKE4_DRIFT_WANDER : QUAKE4_DRIFT_WIND;
		d[i].drift_reach = i == 0 ? 15.0f : i == 1 ? 400.0f : i == 2 ? 10.0f : 20.0f;
		d[i].drift_step = i == 0 ? 0.35f : 4.0f;
		d[i].drift_speed = i == 0 ? 100.0f : 800.0f;
		d[i].drift_turn = i == 2 ? 900.0f : 225.0f;
		d[i].drift_wait = i == 3 ? 3.0f : 0.0f;
	}
	for ( i = 0; i < 4; i++ ) {
		for ( seed = 1; seed < 200; seed++ ) {
			float a[3];
			int rates[3];

			rates[0] = 60; rates[1] = 120; rates[2] = 240;
			d[i].drift_seed = seed * 7919u;
			for ( j = 0; j < 3; j++ ) {
				float b[3];

				go( &d[i], rates[j], b );
				if ( j == 0 ) {
					a[0] = b[0]; a[1] = b[1]; a[2] = b[2];
				}
				if ( fabs( a[0] - b[0] ) > d[i].drift_reach * 0.1f || fabs( a[1] - b[1] ) > d[i].drift_reach * 0.1f ) {
					printf( "kind %d seed %u: %f %f at 60, %f %f at %d\n", i, seed, a[0], a[1], b[0], b[1], rates[j] );
					bad = 1;
				}
				if ( b[2] > d[i].drift_reach * ( i < 2 ? 1.05f : 2.1f ) || b[2] < d[i].drift_reach * 0.02f ) {
					printf( "kind %d seed %u: %f from its way\n", i, seed, b[2] );
					bad = 1;
				}
			}
		}
	}
	printf( "quake4_drift: %s\n", bad ? "FAILED" : "ok" );
	return bad;
}
