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

/* quake4_fx.c on its own, with an effect of its own. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "renderer/quake4_fx.h"

static int quake4_fx_failed;

#define CHECK( x ) do { if ( !( x ) ) { printf( "%s:%d: %s\n", __FILE__, __LINE__, #x ); quake4_fx_failed = 1; } } while ( 0 )

static const char quake4_fx_text[] =
	"// a comment\n"
	"effect effects/test\n{\n"
	"	size 50\n"
	"	unknown \"thing\" { what { ever 1,2 } }\n"
	"	sound \"s\" { start 0.25,0.25 soundShader \"some_sound\" }\n"
	"	spawner \"ring\" { count 8,8 locked sprite { duration 1,1 blend add material \"m\"\n"
	"		start { position { cylinder 0,-10,-10,0,10,10 surface linearSpacing } size { point 2,2 } }\n"
	"		motion { fade { envelope \"linear\" } size { envelope linear } } end { size { point 4,4 relative } } } }\n"
	"	emitter \"rain\" { duration 1,1 count 20,20 line { duration 0.5,0.5 material \"m\" gravity 1,1\n"
	"		start { velocity { point 100,0,0 } length { point 5,0,0 } } } }\n"
	"	spawner \"beam\" { count 1,1 constant line { duration 2,2 material \"m\" tiling 10\n"
	"		start { length { line 0,0,0,0,0,0 useEndOrigin } } } }\n"
	"	spawner \"bolt\" { count 1,1 electricity { duration 1,1 fork 2 jitterSize 1,2,2 jitterRate 0.1 material \"m\"\n"
	"		start { length { point 40,0,0 } } } }\n"
	"	spawner \"rock\" { count 2,2 sprite { duration 1,1 material \"m\" trailType smoke\n"
	"		start { velocity { point 100,0,0 } } } }\n"
	"	trail \"smoke\" { count 10,10 sprite { duration 0.5,0.5 material \"m\" } }\n"
	"	light \"l\" { light { duration 0.5,0.5 material \"m\" start { size { point 90,80,70 } tint { point 1,0.5,0 } }\n"
	"		motion { tint { envelope linear } } } }\n"
	"}\n";

static float quake4_fx_table( const void *table, float x ) {
	(void)table;
	return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
}

static quake4fx_vertex_t quake4_fx_verts[QUAKE4FX_MAX_QUADS * 4];
static quake4fx_vertex_t quake4_fx_again[QUAKE4FX_MAX_QUADS * 4];

/* the text cut anywhere, or with a byte changed: read or refused, no more */
static void quake4_fx_broken( void ) {
	char text[sizeof( quake4_fx_text )];
	char name[32], error[64];
	unsigned state = 1;
	size_t i;

	for ( i = 0; i < sizeof( quake4_fx_text ); i++ ) {
		quake4fx_free( quake4fx_parse( quake4_fx_text, (int)i, name, sizeof( name ), error, sizeof( error ) ) );
	}
	for ( i = 0; i < 3000; i++ ) {
		memcpy( text, quake4_fx_text, sizeof( text ) );
		state = state * 1103515245u + 12345u;
		text[( state >> 8 ) % ( sizeof( text ) - 1 )] = "{}\",9 -."[( state >> 24 ) & 7];
		quake4fx_free( quake4fx_parse( text, (int)sizeof( text ) - 1, name, sizeof( name ), error, sizeof( error ) ) );
	}
}

int main( void ) {
	char name[32], error[64];
	quake4fx_def_t *def;
	quake4fx_view_t view;
	quake4fx_place_t places[2];
	quake4fx_state_t state;
	int i, j, n;

	CHECK( quake4fx_parse( "table x { 1 }", 13, name, sizeof( name ), error, sizeof( error ) ) == NULL && error[0] );
	quake4_fx_broken();

	def = quake4fx_parse( quake4_fx_text, (int)sizeof( quake4_fx_text ) - 1, name, sizeof( name ), error, sizeof( error ) );
	CHECK( def != NULL );
	if ( !def ) {
		return 1;
	}
	CHECK( !strcmp( name, "effects/test" ) && def->numSegments == 8 && def->size == 50.0f && def->period == 1.0f );

	memset( &view, 0, sizeof( view ) );
	view.def = def;
	view.table = quake4_fx_table;
	view.stopped = -1.0f;
	view.strength = 1.0f;
	view.now.axis[0] = view.now.axis[4] = view.now.axis[8] = 1.0f;
	view.gravity[2] = -100.0f;
	view.eye[1] = -200.0f;
	view.left[0] = -1.0f;
	view.up[2] = 1.0f;
	view.end[0] = 100.0f;
	view.seed = 5;
	for ( i = 0; i < 4; i++ ) {
		view.color[i] = 1.0f;
	}

	/* 2 and 4 more, a line and one that never grows */
	CHECK( fabs( quake4fx_depth( &def->segments[1] ) - 4.8 ) < 0.01 );
	CHECK( quake4fx_depth( &def->segments[2] ) == -1.0f );
	CHECK( fabs( quake4fx_depth( &def->segments[5] ) ) <= 4.0 );

	/* a ring of sprites, half gone and grown by half at half of its life */
	view.age = 0.5f;
	CHECK( quake4fx_draw( &view, 1, 0, 1, quake4_fx_verts, QUAKE4FX_MAX_QUADS ) == 8 );
	for ( i = 0; i < 8; i++ ) {
		const quake4fx_vertex_t *v = quake4_fx_verts + i * 4;
		const float y = ( v[0].xyz[1] + v[3].xyz[1] ) * 0.5f, z = ( v[0].xyz[2] + v[3].xyz[2] ) * 0.5f;

		CHECK( fabs( sqrt( y * y + z * z ) - 10.0 ) < 0.01 );
		CHECK( fabs( v[0].xyz[2] - v[2].xyz[2] - 8.0f ) < 0.01f );
		CHECK( v[0].color[0] == 128 && v[0].color[3] == 128 );
	}
	view.age = 1.1f;
	CHECK( quake4fx_draw( &view, 1, 0, 1, quake4_fx_verts, QUAKE4FX_MAX_QUADS ) == 0 );
	view.loop = 1;
	CHECK( quake4fx_draw( &view, 1, 0, 1, quake4_fx_verts, QUAKE4FX_MAX_QUADS ) == 8 );
	view.loop = 0;

	/* ten of the twenty in a second are there at a time, and they fall */
	view.age = 0.99f;
	n = quake4fx_draw( &view, 2, 0, 0, quake4_fx_verts, QUAKE4FX_MAX_QUADS );
	CHECK( n >= 9 && n <= 11 );
	CHECK( quake4_fx_verts[0].xyz[0] > 40.0f && quake4_fx_verts[0].xyz[2] < -9.0f );

	/* to where it ends, with the texture ten times over */
	view.loop = 1;
	view.age = 77.0f;
	CHECK( quake4fx_draw( &view, 3, 0, 0, quake4_fx_verts, QUAKE4FX_MAX_QUADS ) == 1 );
	CHECK( fabs( quake4_fx_verts[1].xyz[0] - 100.0f ) < 0.01f && fabs( quake4_fx_verts[1].st[0] - 10.0f ) < 0.01f );
	view.stopped = 76.0f;
	CHECK( quake4fx_draw( &view, 3, 0, 0, quake4_fx_verts, QUAKE4FX_MAX_QUADS ) == 0 );
	view.stopped = -1.0f;
	view.loop = 0;

	/* never more than it says, no number that is none, the same every time */
	for ( j = 0; j < def->numSegments; j++ ) {
		for ( i = 0; i < 400; i++ ) {
			int k;

			view.loop = i & 1;
			view.age = (float)i * 0.013f;
			n = quake4fx_draw( &view, j, 0, 0, quake4_fx_verts, QUAKE4FX_MAX_QUADS );
			CHECK( n <= def->segments[j].quads );
			for ( k = 0; k < n * 4; k++ ) {
				CHECK( fabs( quake4_fx_verts[k].xyz[0] ) < 10000.0f );
			}
			CHECK( quake4fx_draw( &view, j, 0, 0, quake4_fx_again, QUAKE4FX_MAX_QUADS ) == n );
			CHECK( !memcmp( quake4_fx_verts, quake4_fx_again, (size_t)n * 4 * sizeof( quake4_fx_verts[0] ) ) );
			CHECK( quake4fx_draw( &view, j, 0, 0, quake4_fx_verts, 1 ) <= 1 );
		}
	}

	/* what is left behind stays where the effect was */
	memset( places, 0, sizeof( places ) );
	places[0].axis[0] = places[0].axis[4] = places[0].axis[8] = 1.0f;
	places[1] = places[0];
	places[0].time = 9.5f;
	places[1].time = 9.9f;
	places[1].origin[1] = 400.0f;
	view.places = places;
	view.numPlaces = 2;
	view.loop = 0;
	view.age = 0.5f;
	view.now.time = 10.0f;
	view.now.origin[1] = 500.0f;
	CHECK( quake4fx_draw( &view, 2, 0, 0, quake4_fx_verts, QUAKE4FX_MAX_QUADS ) > 5 );
	CHECK( fabs( quake4_fx_verts[0].xyz[1] + 500.0f ) < 2.0f );
	view.numPlaces = 0;

	/* the light, and when the sound begins */
	view.age = 0.25f;
	CHECK( quake4fx_state( &view, 7, &state ) && state.size[1] == 80.0f && fabs( state.tint[0] - 0.5f ) < 0.01f );
	view.age = 0.6f;
	CHECK( !quake4fx_state( &view, 7, &state ) );
	CHECK( quake4fx_begins( def, 5, 0, 0, 0.0f, 0.2f ) < 0.0f );
	CHECK( quake4fx_begins( def, 5, 0, 0, 0.2f, 0.3f ) == 0.25f );
	CHECK( quake4fx_begins( def, 5, 0, 0, 1.2f, 1.3f ) < 0.0f );
	CHECK( quake4fx_begins( def, 5, 1, 0, 1.2f, 1.3f ) == 1.25f );

	quake4fx_free( def );

	/* what it throws: the same pieces, however often it is asked */
	{
		static const char text[] = "effect effects/throws.fx { size 32\n"
			"emitter \"bits\" { duration 1,1 count 10,10 debris { duration 2,2 entityDef \"debris_bit\" gravity 1,1\n"
			"start { velocity { box 100,-20,50,200,20,90 } } motion { rotate { envelope \\\"linear\\\" } } end { rotate { point 6,0,0 } } } } }";
		quake4fx_thrown_t once[16], often[16];
		int               num, at = 0, k;

		def = quake4fx_parse( text, (int)sizeof( text ) - 1, name, sizeof( name ), error, sizeof( error ) );
		CHECK( def != NULL );
		if ( def ) {
			memset( &view, 0, sizeof( view ) );
			view.def = def;
			view.table = quake4_fx_table;
			view.stopped = -1.0f;
			view.strength = 1.0f;
			view.seed = 77;
			view.now.axis[0] = view.now.axis[4] = view.now.axis[8] = 1.0f;
			num = quake4fx_throws( &view, 0, -1.0f, 2.0f, once, 16 );
			CHECK( num == 10 && !strcmp( def->segments[0].other, "debris_bit" ) );
			for ( k = 0; k < 240; k++ )
				at += quake4fx_throws( &view, 0, (float)( k - 1 ) / 120.0f, (float)k / 120.0f, often + at, 16 - at );
			CHECK( at == num && !memcmp( once, often, (size_t)num * sizeof( once[0] ) ) );
			CHECK( once[3].velocity[0] >= 100.0f && once[3].velocity[0] <= 200.0f && once[3].velocity[2] >= 50.0f );
			CHECK( once[0].life == 2.0f && once[0].gravity == 1.0f && once[0].spin[0] == 3.0f );
			CHECK( once[9].born > 0.8f );
			quake4fx_free( def );
		}
	}

	/* what comes down on a floor: bounces and then lies there, or is gone and says where */
	{
		static const char text[] = "effect effects/lands.fx { size 300\n"
			"spawner \"bits\" { count 1,1 sprite { duration 5,5 gravity 1,1 start { position { point 0,0,50 } velocity { point 20,0,0 } size { point 2,2 } } impact { bounce 0.5 } } }\n"
			"emitter \"drips\" { duration 1,1 count 10,10 sprite { duration 2,2 gravity 1,1 start { position { box -5,-5,50,5,5,50 } size { point 1,1 } }\n"
			"impact { remove 1 effect \"effects/a\" effect \"effects/b\" } } } }";
		quake4fx_floor_t floor;
		float            places[96], was = 1000.0f, high = 0.0f, most = 0.0f, x = 0.0f, t;
		int              k, num = 0, slow;

		def = quake4fx_parse( text, (int)sizeof( text ) - 1, name, sizeof( name ), error, sizeof( error ) );
		CHECK( def != NULL );
		if ( def ) {
			CHECK( def->segments[0].lands == 2 && def->segments[0].bounce == 0.5f );
			CHECK( def->segments[1].lands == 1 && !strcmp( def->segments[1].splat, "effects/a" ) );
			memset( &floor, 0, sizeof( floor ) );
			floor.step = 64.0f;
			floor.known = 1;
			for ( k = 0; k < 9; k++ )
				floor.height[k] = 100.0f;
			floor.origin[2] = 110.0f;
			memset( &view, 0, sizeof( view ) );
			view.def = def;
			view.table = quake4_fx_table;
			view.floor = &floor;
			view.stopped = -1.0f;
			view.strength = 1.0f;
			view.seed = 5;
			view.now.axis[0] = view.now.axis[4] = view.now.axis[8] = 1.0f;
			view.now.origin[2] = 110.0f;
			view.gravity[2] = -1066.0f;
			view.left[1] = view.up[2] = 1.0f;
			view.color[0] = view.color[1] = view.color[2] = view.color[3] = 1.0f;
			/* from 60 over it, half of its speed is a quarter of the height */
			for ( k = 0; k <= 600; k++ ) {
				t = (float)k / 200.0f;
				view.age = view.now.time = t;
				CHECK( quake4fx_draw( &view, 0, 0, 0, quake4_fx_verts, 4 ) == 1 );
				high = 0.5f * ( quake4_fx_verts[0].xyz[2] + quake4_fx_verts[2].xyz[2] ) + 10.0f;
				CHECK( high > -0.05f && fabs( high - was ) < 2.5f + ( k ? 0.0f : 1000.0f ) );
				if ( t > 0.34f && high > most )
					most = high;
				was = high;
				if ( k == 500 )
					x = quake4_fx_verts[0].xyz[0];
			}
			CHECK( fabs( most - 15.0f ) < 0.2f );
			CHECK( fabs( high ) < 0.05f && quake4_fx_verts[0].xyz[0] == x && x > 5.0f );
			/* each once, at any frame rate */
			for ( slow = 0; slow < 2; slow++ ) {
				num = 0;
				for ( k = 1; k <= ( slow ? 60 : 600 ); k++ ) {
					const float step = slow ? 0.05f : 0.005f;
					view.now.time = (float)k * step;
					num += quake4fx_landed( &view, 1, (float)( k - 1 ) * step, (float)k * step, places + num * 3, 32 - num );
				}
				CHECK( num >= 9 && num <= 11 );
				CHECK( fabs( places[2] + 10.0f ) < 0.05f && fabs( places[num * 3 - 1] + 10.0f ) < 0.05f );
			}
			view.age = view.now.time = 2.0f;
			CHECK( quake4fx_draw( &view, 1, 0, 0, quake4_fx_verts, 64 ) == 0 );
			/* and where there is no floor it falls on */
			floor.known = 0;
			CHECK( quake4fx_landed( &view, 1, 0.0f, 2.0f, places, 32 ) == 0 );
			CHECK( quake4fx_draw( &view, 1, 0, 0, quake4_fx_verts, 64 ) > 5 );
			quake4fx_free( def );
		}
	}
	printf( "quake4_fx: %s\n", quake4_fx_failed ? "FAILED" : "ok" );
	return quake4_fx_failed;
}
