/* What a Quake 4 character does next, without the game: in reach, not
 * before it is ready, and the same again from the same seed. */
#include <stdio.h>
#include <string.h>

#include "d3xp/ai/quake4_ai.h"
#include "d3xp/ai/quake4_cover.h"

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

	{
		quake4_ai_tether_t tether;
		quake4_ai_spawner_t spawner;
		float place[3];

		memset( &tether, 0, sizeof( tether ) );
		place[0] = 100.0f;
		place[1] = place[2] = 0.0f;
		CHECK( quake4_ai_tether_out( &tether, place ) < 0.0f );
		tether.tether_kind = QUAKE4_AI_TETHER_RADIUS;
		tether.tether_range = 64.0f;
		CHECK( quake4_ai_tether_out( &tether, place ) == 36.0f );
		tether.tether_kind = QUAKE4_AI_TETHER_BEHIND;
		tether.tether_forward[0] = 1.0f;
		CHECK( quake4_ai_tether_out( &tether, place ) == 100.0f );
		place[0] = -20.0f;
		CHECK( quake4_ai_tether_out( &tether, place ) < 0.0f );
		place[0] = -100.0f;
		CHECK( quake4_ai_tether_out( &tether, place ) == 36.0f );

		memset( &spawner, 0, sizeof( spawner ) );
		spawner.spawner_left = 3;
		spawner.spawner_max_active = 2;
		spawner.spawner_wave = 2;
		spawner.spawner_delay = 500;
		CHECK( quake4_ai_spawner_due( &spawner, 0, 0 ) == 0 );
		quake4_ai_spawner_trigger( &spawner, 0 );
		CHECK( quake4_ai_spawner_due( &spawner, 0, 0 ) == 2 );
		CHECK( quake4_ai_spawner_due( &spawner, 0, 1 ) == 1 );
		CHECK( quake4_ai_spawner_due( &spawner, 0, 2 ) == 0 );
		quake4_ai_spawner_came( &spawner, 0, 2 );
		CHECK( quake4_ai_spawner_due( &spawner, 499, 0 ) == 0 );
		CHECK( quake4_ai_spawner_due( &spawner, 500, 0 ) == 1 );
		quake4_ai_spawner_came( &spawner, 500, 1 );
		CHECK( quake4_ai_spawner_due( &spawner, 5000, 0 ) == 0 );
		memset( &spawner, 0, sizeof( spawner ) );
		spawner.spawner_left = -1;
		spawner.spawner_max_active = 4;
		spawner.spawner_each_trigger = 1;
		quake4_ai_spawner_trigger( &spawner, 0 );
		CHECK( quake4_ai_spawner_due( &spawner, 0, 0 ) == 1 );
		quake4_ai_spawner_came( &spawner, 0, 1 );
		CHECK( quake4_ai_spawner_due( &spawner, 9999, 0 ) == 0 );
	}

	CHECK( quake4_ai_heal_to( 30, 100, 35, 75, 50, 0 ) == 80 );
	CHECK( quake4_ai_heal_to( 60, 100, 35, 75, 50, 0 ) == 60 );
	CHECK( quake4_ai_heal_to( 60, 100, 35, 75, 50, 1 ) == 100 );
	CHECK( quake4_ai_heal_to( 75, 100, 35, 75, 50, 1 ) == 75 );
	CHECK( quake4_ai_heal_to( 0, 100, 35, 75, 50, 1 ) == 50 );

	/* what is said, and how often */
	{
		static const float forward[3] = { 0.0f, 1.0f, 0.0f }, left[3] = { -1.0f, 0.0f, 0.0f };
		static const float ways[5][3] = { { 10.0f, 100.0f, 0.0f }, { -100.0f, 10.0f, 0.0f }, { 100.0f, 10.0f, 5.0f }, { 5.0f, -100.0f, -40.0f }, { 0.0f, 50.0f, 90.0f } };
		int least = 0, most = 0;

		CHECK( !strcmp( quake4_ai_where( forward, left, ways[0] ), "lipsync_enemy_default" ) );
		CHECK( !strcmp( quake4_ai_where( forward, left, ways[1] ), "lipsync_enemy_left" ) );
		CHECK( !strcmp( quake4_ai_where( forward, left, ways[2] ), "lipsync_enemy_right" ) );
		CHECK( !strcmp( quake4_ai_where( forward, left, ways[3] ), "lipsync_enemy_behind" ) );
		CHECK( !strcmp( quake4_ai_where( forward, left, ways[4] ), "lipsync_enemy_high" ) );
		CHECK( quake4_ai_rate( "4,9", &least, &most ) && least == 4000 && most == 9000 );
		CHECK( quake4_ai_rate( "8", &least, &most ) && least == 4000 && most == 12000 );
		CHECK( !quake4_ai_rate( "", &least, &most ) );
	}
	CHECK( quake4_ai_heal_to( 5, 100, 60, 75, 10, 0 ) == 60 );

	{
		quake4_ai_shield_t shield;
		int hit = 60, i;

		memset( &shield, 0, sizeof( shield ) );
		CHECK( quake4_ai_shield_hit( &shield, &hit ) == QUAKE4_AI_SHIELD_NONE && hit == 60 );
		CHECK( quake4_ai_shield_asks( &shield ) == 0 );
		shield.shield_left = shield.shield_most = 100.0f;
		CHECK( quake4_ai_shield_asks( &shield ) == 0 );
		CHECK( quake4_ai_shield_hit( &shield, &hit ) == QUAKE4_AI_SHIELD_HELD && hit == 0 && shield.shield_left == 40.0f );
		CHECK( quake4_ai_shield_asks( &shield ) == 1 && quake4_ai_shield_asks( &shield ) == 0 );
		hit = 500;
		CHECK( quake4_ai_shield_hit( &shield, &hit ) == QUAKE4_AI_SHIELD_BROKE && hit == 0 && shield.shield_left == 0.0f );
		CHECK( quake4_ai_shield_asks( &shield ) == 2 && quake4_ai_shield_asks( &shield ) == 0 );
		hit = 5;
		CHECK( quake4_ai_shield_hit( &shield, &hit ) == QUAKE4_AI_SHIELD_NONE && hit == 5 );
		/* as fast at any rate of frames */
		for ( i = 0; quake4_ai_shield_charge( &shield, 2.0f, 1.0f / 240.0f ); i++ ) {
		}
		CHECK( i >= 198 && i <= 201 && shield.shield_left == 100.0f );
		hit = 60;
		quake4_ai_shield_hit( &shield, &hit );
		CHECK( quake4_ai_shield_asks( &shield ) == 1 );
	}
	{
		static const float center[2] = { 100.0f, 0.0f };
		static const float here[2] = { 0.0f, 0.0f };
		static const float past[2] = { 200.0f, 0.0f };
		static const float before[2] = { 40.0f, 0.0f };
		static const float inside[2] = { 110.0f, 10.0f };
		static const float aside[2] = { 200.0f, 300.0f };

		CHECK( quake4_ai_avoids( center, 50.0f, here, past ) );
		CHECK( !quake4_ai_avoids( center, 50.0f, here, before ) );
		CHECK( !quake4_ai_avoids( center, 50.0f, here, inside ) && !quake4_ai_avoids( center, 50.0f, inside, past ) );
		CHECK( !quake4_ai_avoids( center, 50.0f, here, aside ) && !quake4_ai_avoids( center, 50.0f, here, here ) );
	}
	quake4_ai_init( &a, 9 );
	CHECK( quake4_ai_burst( &a ) == 1 );
	a.burst_least = 6;
	a.burst_most = 12;
	for ( t = 0, n = 99, last = 0; t < 500; t++ ) {
		const int shots = quake4_ai_burst( &a );
		n = shots < n ? shots : n;
		last = shots > last ? shots : last;
	}
	CHECK( n == 6 && last == 12 );

	/* a boss does what it is told, one after another, and first goes up,
	 * is somewhere else or sends for others */
	{
		quake4_ai_boss_t boss;

		memset( &boss, 0, sizeof( boss ) );
		CHECK( quake4_ai_boss_take( &boss, 0 ) == QUAKE4_AI_MOVE_NONE );
		CHECK( quake4_ai_boss_ask( &boss, "actionStomp" ) );
		CHECK( !quake4_ai_boss_ask( &boss, "actionDMG" ) );
		boss.boss_flight = QUAKE4_AI_MOVE_TAKEOFF;
		boss.boss_spawns = 1;
		boss.boss_cornered = 1;
		boss.boss_walk_until = 1000;
		CHECK( quake4_ai_boss_take( &boss, 0 ) == QUAKE4_AI_MOVE_TAKEOFF );
		CHECK( quake4_ai_boss_take( &boss, 999 ) == QUAKE4_AI_MOVE_NONE );
		CHECK( quake4_ai_boss_take( &boss, 1000 ) == QUAKE4_AI_MOVE_TELEPORT );
		CHECK( quake4_ai_boss_take( &boss, 1000 ) == QUAKE4_AI_MOVE_SPAWN );
		CHECK( quake4_ai_boss_take( &boss, 1000 ) == QUAKE4_AI_MOVE_STOMP );
		CHECK( !quake4_ai_boss_ask( &boss, "actionDMG" ) );
		CHECK( quake4_ai_boss_take( &boss, 1000 ) == QUAKE4_AI_MOVE_NONE );
		/* one there is none of is done at once, or a level waits for ever */
		CHECK( quake4_ai_boss_ask( &boss, "actionNone" ) );
		CHECK( quake4_ai_boss_ask( &boss, "actionDMG" ) );
		CHECK( quake4_ai_boss_take( &boss, 1000 ) == QUAKE4_AI_MOVE_DMG );
		for ( t = 0; t < QUAKE4_AI_MOVES; t++ ) {
			CHECK( quake4_ai_boss_anim( (quake4_ai_move_t)t ) != NULL );
		}
	}
	CHECK( quake4_ai_turn( 350.0f, 10.0f, 5.0f ) == 355.0f );
	CHECK( quake4_ai_turn( 10.0f, 350.0f, 5.0f ) == 5.0f );
	CHECK( quake4_ai_turn( 10.0f, 12.0f, 5.0f ) == 12.0f );

	/* a wave is as long under somebody at any frame rate */
	for ( n = 4; n <= 16; n += 4 ) {
		int under = 0;
		for ( t = 0; !quake4_ai_wave_over( 0, t ); t += n ) {
			under += quake4_ai_wave_under( 0, t, 300.0f ) ? n : 0;
		}
		CHECK( under >= 64 && under <= 96 );
	}
	CHECK( !quake4_ai_wave_under( 0, 1300, 780.0f ) );

	/* on the ground, or in the air */
	quake4_ai_init( &a, 1 );
	quake4_ai_enable( &a, find( "FlyingRangedAttack" ), 0.0f, -1.0f, 1.0f, 0.0f );
	quake4_ai_enable( &a, find( "shotgunRocket" ), 0.0f, -1.0f, 1.0f, 0.0f );
	quake4_ai_enable( &a, melee, 0.0f, 100.0f, 1.0f, 0.0f );
	CHECK( quake4_ai_choose( &a, 0, 50.0f, 1, 0 ) == melee );
	CHECK( quake4_ai_choose( &a, 0, 50.0f, 1, 0 ) == find( "shotgunRocket" ) );
	CHECK( quake4_ai_choose( &a, 0, 50.0f, 1, 0 ) == -1 );
	a.mind_boss.boss_air = 1;
	CHECK( quake4_ai_choose( &a, 9000, 50.0f, 1, 0 ) == find( "FlyingRangedAttack" ) );
	CHECK( quake4_ai_choose( &a, 9000, 50.0f, 1, 0 ) == -1 );

	/* some time between two of a kind, whichever they are */
	quake4_ai_init( &a, 1 );
	a.timer_delay[QUAKE4_AI_RANGED] = 2000;
	quake4_ai_enable( &a, find( "rangedAttack" ), 0.0f, -1.0f, 0.1f, 0.0f );
	quake4_ai_enable( &a, find( "blasterAttack" ), 0.0f, -1.0f, 0.1f, 0.0f );
	quake4_ai_enable( &a, melee, 0.0f, 100.0f, 0.1f, 0.0f );
	CHECK( quake4_ai_choose( &a, 0, 500.0f, 1, 0 ) >= 0 );
	CHECK( quake4_ai_choose( &a, 3000, 500.0f, 1, 0 ) == -1 );
	CHECK( quake4_ai_choose( &a, 4900, 500.0f, 1, 0 ) == -1 );
	CHECK( quake4_ai_choose( &a, 4900, 50.0f, 1, 0 ) == melee );
	CHECK( quake4_ai_choose( &a, 5100, 500.0f, 1, 0 ) >= 0 );

	/* a whip has its own pace */
	quake4_ai_init( &a, 1 );
	a.timer_delay[QUAKE4_AI_RANGED] = 2000;
	quake4_ai_enable( &a, find( "whipAttack" ), 0.0f, -1.0f, 0.1f, 0.0f );
	CHECK( quake4_ai_choose( &a, 0, 500.0f, 1, 0 ) >= 0 );
	CHECK( quake4_ai_choose( &a, 500, 500.0f, 1, 0 ) >= 0 );

	/* to the side also while nobody hits it, back only then */
	quake4_ai_init( &a, 1 );
	quake4_ai_enable( &a, find( "strafe" ), 200.0f, 800.0f, 1.0f, 0.0f );
	quake4_ai_enable( &a, find( "jumpBack" ), 0.0f, -1.0f, 1.0f, 0.0f );
	CHECK( quake4_ai_choose( &a, 0, 100.0f, 1, 0 ) == -1 );
	CHECK( quake4_ai_choose( &a, 0, 500.0f, 0, 0 ) == -1 );
	CHECK( quake4_ai_choose( &a, 0, 500.0f, 1, 0 ) == find( "strafe" ) );
	CHECK( quake4_ai_choose( &a, 0, 500.0f, 1, 1 ) == find( "jumpBack" ) );
	/* also where it could strike, but only if it was hurt */
	quake4_ai_init( &a, 1 );
	quake4_ai_enable( &a, find( "jumpBack" ), 0.0f, 80.0f, 4.0f, 0.0f );
	quake4_ai_enable( &a, find( "meleeAttack" ), 0.0f, 100.0f, 0.0f, 0.0f );
	CHECK( quake4_ai_choose( &a, 0, 50.0f, 1, 0 ) == find( "meleeAttack" ) );
	CHECK( quake4_ai_choose( &a, 100, 50.0f, 1, 1 ) == find( "jumpBack" ) );
	CHECK( quake4_ai_choose( &a, 400, 50.0f, 1, 1 ) == find( "meleeAttack" ) );

	/* each has a place of its own, and what old saves have is where it was */
	{
		int i, j;
		for ( i = 0; i < QUAKE4_AI_ACTIONS; i++ ) {
			for ( j = 0; j < i; j++ ) {
				CHECK( quake4_ai_state( &a, i ) != quake4_ai_state( &a, j ) );
			}
		}
	}
	CHECK( quake4_ai_state( &a, find( "meleeAttack" ) ) == &a.mind_actions[0] );
	CHECK( quake4_ai_state( &a, find( "rangedAttack" ) ) == &a.mind_actions[30] );
	CHECK( quake4_ai_state( &a, find( "angry" ) ) == &a.mind_actions[38] );
	CHECK( quake4_ai_state( &a, find( "rollAttack" ) ) == &a.mind_more[7] );

	/* rockets that are ready again when they are done leave time for the rest */
	{
		int now, does, rockets = 0, blasts = 0;

		quake4_ai_init( &a, 1 );
		quake4_ai_enable( &a, find( "rocketAttack" ), 0.0f, -1.0f, 2.0f, 0.0f );
		quake4_ai_enable( &a, find( "heavyBlasterAttack" ), 0.0f, -1.0f, 2.0f, 0.0f );
		for ( now = 0; now < 60000; now += 3000 ) {
			does = quake4_ai_choose( &a, now, 500.0f, 1, 0 );
			rockets += does == find( "rocketAttack" );
			blasts += does == find( "heavyBlasterAttack" );
		}
		CHECK( rockets == 10 && blasts == 10 );
	}

	/* a gladiator, a turret and a grunt */
	CHECK( quake4_ai_flinch( 9, 10, 90 ) == 0 && quake4_ai_flinch( 10, 10, 90 ) == 1 && quake4_ai_flinch( 90, 10, 90 ) == 2 );
	CHECK( quake4_ai_flinch( 1000, 0, 0 ) == 0 && quake4_ai_flinch( 1, 1, 0 ) == 1 && quake4_ai_flinch( 1000, 1, 0 ) == 1 );

	/* a volley keeps its other guns still */
	quake4_ai_init( &a, 1 );
	a.timer_delay[QUAKE4_AI_RANGED] = 500;
	quake4_ai_enable( &a, find( "mgunAttack" ), 0.0f, -1.0f, 0.1f, 0.0f );
	quake4_ai_enable( &a, find( "missileAttack" ), 0.0f, -1.0f, 0.1f, 0.0f );
	quake4_ai_volley( &a, find( "mgunAttack" ), 0, 2000 );
	CHECK( quake4_ai_choose( &a, 1900, 500.0f, 1, 0 ) == -1 );
	CHECK( quake4_ai_choose( &a, 2100, 500.0f, 1, 0 ) == find( "missileAttack" ) );
	CHECK( quake4_ai_circle( 0, 0, 4000 ) != 0 && quake4_ai_circle( 1900, 0, 4000 ) == quake4_ai_circle( 0, 0, 4000 ) );
	CHECK( quake4_ai_circle( 2100, 0, 4000 ) == 0 && quake4_ai_circle( 500, 3, 0 ) == 0 );

	/* how it fights */
	CHECK( quake4_ai_stand( 0, 1, 900.0f, 0.0f, 700.0f, 1500.0f ) == 0.0f );
	CHECK( quake4_ai_stand( 1, 1, 200.0f, 300.0f, 600.0f, 1500.0f ) == 0.0f );
	CHECK( quake4_ai_stand( 1, 1, 400.0f, 300.0f, 600.0f, 1500.0f ) == 600.0f );
	CHECK( quake4_ai_stand( 1, 0, 200.0f, 384.0f, 1000.0f, 750.0f ) == 750.0f );
	CHECK( quake4_ai_stand( 0, 0, 200.0f, 0.0f, 0.0f, 750.0f ) == 750.0f );
	CHECK( quake4_ai_hides( 1, 1, 100, 100 ) && quake4_ai_hides( 1, 0, 30, 100 ) );
	CHECK( !quake4_ai_hides( 1, 0, 40, 100 ) && !quake4_ai_hides( 0, 1, 10, 100 ) );

	/* behind something: a wall that covers to +x */
	{
		static const float self[3] = { -100.0f, 0.0f, 0.0f }, near_foe[3] = { 100.0f, 0.0f, 0.0f };
		static const float foe[3] = { 600.0f, 50.0f, 0.0f }, behind[3] = { -600.0f, 0.0f, 0.0f }, beside[3] = { 10.0f, 600.0f, 0.0f };
		quake4_cover_t wall, low;
		float eye[3];

		quake4_cover_set( &wall, 19, 72, 254, 127, 0.0f, 0.0f, 0.0f );
		quake4_cover_set( &low, 45, 48, 254, 127, 0.0f, 0.0f, 0.0f );
		CHECK( quake4_cover_cost( &wall, self, foe, 300.0f, 1000.0f ) >= 0.0f );
		CHECK( quake4_cover_cost( &wall, self, behind, 300.0f, 1000.0f ) < 0.0f );
		CHECK( quake4_cover_cost( &wall, self, beside, 300.0f, 1000.0f ) < 0.0f );
		CHECK( quake4_cover_cost( &wall, self, near_foe, 300.0f, 1000.0f ) < 0.0f );
		CHECK( quake4_cover_cost( &wall, self, foe, 300.0f, 500.0f ) < 0.0f );
		CHECK( quake4_cover_holds( &wall, foe, 200.0f ) && !quake4_cover_holds( &wall, behind, 200.0f ) && !quake4_cover_holds( &wall, near_foe, 200.0f ) );
		quake4_cover_eye( &wall, QUAKE4_COVER_LEFT, eye );
		CHECK( eye[1] > 30.0f && eye[2] == 64.0f );
		quake4_cover_eye( &low, QUAKE4_COVER_RIGHT, eye );
		CHECK( eye[1] < -30.0f && eye[2] == 44.0f );
		CHECK( !strcmp( quake4_cover_anim( &wall, QUAKE4_COVER_LEFT ), "cover_left" ) );
		CHECK( !strcmp( quake4_cover_anim( &low, QUAKE4_COVER_RIGHT ), "crouch_cover_right" ) );
		CHECK( !strcmp( quake4_cover_anim( &low, QUAKE4_COVER_OVER ), "crouch_cover" ) );
	}

	printf( "quake4_ai: %s\n", quake4_ai_failed ? "FAILED" : "ok" );
	return quake4_ai_failed;
}
