/* What a Quake 4 character does next, without the game: in reach, not
 * before it is ready, and the same again from the same seed. */
#include <stdio.h>
#include <string.h>

#include "d3xp/ai/quake4_ai.h"

static int quake4_ai_failed;

#define CHECK( x ) \
	do { \
		if ( !( x ) ) { \
			printf( "line %d: %s\n", __LINE__, #x ); \
			quake4_ai_failed = 1; \
		} \
	} while ( 0 )

static int find( const char *name ) {
	int i;

	for ( i = 0; quake4_ai_action_name( i ); i++ ) {
		if ( !strcmp( quake4_ai_action_name( i ), name ) ) {
			return i;
		}
	}
	return -1;
}

int main( void ) {
	quake4_ai_mind_t a, b;
	const int melee = find( "meleeAttack" );
	const int ranged = find( "rangedAttack" );
	const int leap = find( "leapAttack" );
	const int evade = find( "evadeLeft" );
	int t, n, last;

	CHECK( melee >= 0 && ranged >= 0 && leap >= 0 && evade >= 0 );
	CHECK( quake4_ai_action_name( -1 ) == NULL && quake4_ai_action_name( QUAKE4_AI_ACTIONS ) == NULL );
	for ( t = 0; t < QUAKE4_AI_ACTIONS; t++ ) {
		CHECK( quake4_ai_action_name( t ) != NULL );
	}

	quake4_ai_init( &a, 1 );
	CHECK( quake4_ai_choose( &a, 0, 10.0f, 1, 1 ) == -1 );
	CHECK( quake4_ai_reach( &a ) == 0.0f );

	quake4_ai_enable( &a, melee, 0.0f, 72.0f, 0.0f, 0.0f );
	quake4_ai_enable( &a, ranged, 64.0f, 800.0f, 1.0f, 0.0f );
	quake4_ai_enable( &a, evade, 0.0f, -1.0f, 3.0f, 0.0f );
	CHECK( quake4_ai_reach( &a ) == 800.0f );
	CHECK( quake4_ai_choose( &a, 0, 70.0f, 1, 0 ) == melee );
	CHECK( quake4_ai_choose( &a, 1, 70.0f, 1, 0 ) == ranged );
	CHECK( quake4_ai_choose( &a, 2, 70.0f, 1, 0 ) == -1 );
	CHECK( quake4_ai_choose( &a, 9000, 900.0f, 1, 0 ) == -1 );
	CHECK( quake4_ai_choose( &a, 9000, 400.0f, 0, 0 ) == -1 );
	CHECK( quake4_ai_choose( &a, 9000, 400.0f, 0, 1 ) == evade );

	/* a least distance beyond the greatest is none */
	quake4_ai_init( &a, 1 );
	quake4_ai_enable( &a, melee, 130.0f, 110.0f, 1.0f, 0.0f );
	CHECK( quake4_ai_choose( &a, 0, 50.0f, 1, 0 ) == melee );

	/* never sooner than three quarters of its rate, and a chance is one */
	quake4_ai_init( &a, 7 );
	quake4_ai_enable( &a, leap, 0.0f, -1.0f, 2.0f, 0.25f );
	last = -10000;
	for ( n = 0, t = 0; t < 2000000; t += 16 ) {
		if ( quake4_ai_choose( &a, t, 100.0f, 1, 0 ) == leap ) {
			CHECK( t - last >= 1500 );
			last = t;
			n++;
		}
	}
	CHECK( n > 150 && n < 350 );

	/* the same seed, the same fight */
	quake4_ai_init( &a, 99 );
	quake4_ai_init( &b, 99 );
	quake4_ai_enable( &a, ranged, 0.0f, -1.0f, 0.5f, 0.5f );
	quake4_ai_enable( &b, ranged, 0.0f, -1.0f, 0.5f, 0.5f );
	CHECK( quake4_ai_reach( &a ) > 1000.0f );
	for ( t = 0; t < 100000; t += 16 ) {
		CHECK( quake4_ai_choose( &a, t, 1.0f, 1, 0 ) == quake4_ai_choose( &b, t, 1.0f, 1, 0 ) );
	}

	quake4_ai_order( &a, QUAKE4_AI_ORDER_ANIM, 1, 0, 4, 0.0f );
	CHECK( a.order_active && a.order_loop && a.order_blend == 4 );
	quake4_ai_order_done( &a );
	CHECK( !a.order_active && a.order_kind == QUAKE4_AI_ORDER_ANIM );

	printf( "quake4_ai: %s\n", quake4_ai_failed ? "FAILED" : "ok" );
	return quake4_ai_failed;
}
