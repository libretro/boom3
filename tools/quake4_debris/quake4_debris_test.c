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

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "d3xp/quake4_debris.h"
#include "renderer/quake4_types.h"
#include "renderer/quake4_dds.h"

static int failed;

#define CHECK( x ) do { if ( !( x ) ) { printf( "%s:%d: %s\n", __FILE__, __LINE__, #x ); failed = 1; } } while ( 0 )

static void start( quake4_debris_piece_t *piece ) {
	memset( piece, 0, sizeof( *piece ) );
	piece->piece_pos[2] = 50.0f;
	piece->piece_vel[0] = 100.0f;
	piece->piece_vel[2] = 200.0f;
	piece->piece_axis[0] = piece->piece_axis[4] = piece->piece_axis[8] = 1.0f;
	piece->piece_spin[2] = 3.0f;
	piece->piece_ends = 5.0f;
	piece->piece_gravity = 1066.0f;
	piece->piece_drag = 0.4f;
	piece->piece_bounce = 0.4f;
	piece->piece_rub = 0.2f;
}

/* falls on a floor at 0, looked at so many times a second */
static void fall( quake4_debris_piece_t *piece, int rate ) {
	static const float up[3] = { 0.0f, 0.0f, 1.0f };
	int i, j;

	start( piece );
	for ( i = 1; i < 4 * rate && !piece->piece_rests; i++ ) {
		const float before = (float)( i - 1 ) / (float)rate, now = (float)i / (float)rate;
		float a[3], b[3];

		quake4_debris_at( piece, before, a, NULL, NULL );
		quake4_debris_at( piece, now, b, NULL, NULL );
		if ( b[2] < 0.0f ) {
			const float part = a[2] / ( a[2] - b[2] );

			for ( j = 0; j < 3; j++ ) {
				a[j] += ( b[j] - a[j] ) * part;
			}
			a[2] = 0.0f;
			quake4_debris_hit( piece, before + ( now - before ) * part, a, up );
		}
	}
}

static int find( const char *name ) {
	static const char * const names[] = { "", "none", "metal", "flesh" };
	int i;

	for ( i = 1; i < 4; i++ ) {
		if ( !strcmp( name, names[i] ) ) {
			return i;
		}
	}
	return 0;
}

static void test_debris( void ) {
	static const float up[3] = { 0.0f, 0.0f, 1.0f };
	quake4_debris_piece_t piece, other;
	float pos[3], velocity[3], axis[9], q[3];

	start( &piece );
	quake4_debris_at( &piece, 0.0f, pos, velocity, axis );
	CHECK( pos[2] == 50.0f && velocity[0] == 100.0f && axis[0] == 1.0f );
	/* half a second in one go, without and with drag */
	piece.piece_drag = 0.0f;
	quake4_debris_at( &piece, 0.5f, pos, velocity, axis );
	CHECK( fabs( pos[0] - 50.0f ) < 0.01f );
	CHECK( fabs( pos[2] - ( 50.0f + 100.0f - 0.125f * 1066.0f ) ) < 0.01f );
	CHECK( fabs( axis[0] - cos( 1.5 ) ) < 0.0001 && fabs( axis[1] - sin( 1.5 ) ) < 0.0001 );
	piece.piece_drag = 0.01f;
	quake4_debris_at( &piece, 0.5f, q, NULL, NULL );
	CHECK( fabs( pos[0] - q[0] ) < 0.2f && fabs( pos[2] - q[2] ) < 0.5f );
	/* never faster than it can fall */
	piece.piece_drag = 2.0f;
	quake4_debris_at( &piece, 100.0f, pos, velocity, NULL );
	CHECK( fabs( velocity[2] + 533.0f ) < 0.1f && fabs( velocity[0] ) < 0.01f );

	/* off the floor it goes up with less, and hard is how hard it was */
	start( &piece );
	piece.piece_drag = 0.0f;
	piece.piece_vel[2] = -500.0f;
	pos[0] = pos[1] = pos[2] = 0.0f;
	CHECK( fabs( quake4_debris_hit( &piece, 0.0f, pos, up ) - 500.0f ) < 0.01f );
	CHECK( fabs( piece.piece_vel[2] - 200.0f ) < 0.01f && fabs( piece.piece_vel[0] - 80.0f ) < 0.01f && !piece.piece_rests );

	/* it comes to rest, at the same place at any rate */
	fall( &piece, 60 );
	fall( &other, 240 );
	CHECK( piece.piece_rests && other.piece_rests );
	CHECK( piece.piece_bounces == other.piece_bounces );
	CHECK( fabs( piece.piece_pos[0] - other.piece_pos[0] ) < 2.0f && piece.piece_pos[0] > 40.0f );
	quake4_debris_at( &piece, 4.0f, pos, velocity, NULL );
	CHECK( pos[0] == piece.piece_pos[0] && velocity[0] == 0.0f );

	CHECK( quake4_debris_size( &piece, 4.0f ) == 1.0f );
	CHECK( fabs( quake4_debris_size( &piece, 4.75f ) - 0.5f ) < 0.001f );
	CHECK( quake4_debris_size( &piece, 6.0f ) == 0.0f );
}

static void test_types( void ) {
	static const char text[] =
		"materialType none\n{\n\tdescription \"rgb 9 { materialType\"\n\trgb 0,0,0\n}\n"
		"// materialType flesh { rgb 1,2,3 }\n"
		"materialtype Metal {\n\trgb\t102, 102, 102 }\n/* rgb 4,4,4 */materialType flesh\n{ rgb 204,102,102\n}\n"
		"materialType unheardof { rgb 255,255,255 }\n";
	static unsigned char big[256 * 128 * 4];
	static quake4_types_map_t map;
	quake4_types_key_t key;
	unsigned char four[2 * 2 * 4];
	int i;

	quake4_types_key( &key, text, (int)sizeof( text ) - 1, find );
	CHECK( key.key_num == 3 );
	CHECK( key.key_type[1] == 2 && key.key_rgb[1][2] == 102 );
	CHECK( key.key_type[2] == 3 && key.key_rgb[2][0] == 204 );

	/* metal and flesh, over nothing and nearly metal */
	memset( four, 0, sizeof( four ) );
	four[0] = four[1] = four[2] = 102;
	four[4] = 204;
	four[5] = four[6] = 102;
	four[12] = 98;
	four[13] = four[14] = 105;
	CHECK( quake4_types_make( &map, &key, four, 2, 2 ) && map.map_width == 2 );
	CHECK( quake4_types_at( &map, 0.25f, 0.25f ) == 2 );
	CHECK( quake4_types_at( &map, 0.75f, 0.25f ) == 3 );
	CHECK( quake4_types_at( &map, 0.25f, 0.75f ) == 1 );
	CHECK( quake4_types_at( &map, 0.75f, 0.75f ) == 2 );
	CHECK( quake4_types_at( &map, 5.75f, -3.75f ) == 3 );
	CHECK( quake4_types_at( &map, -0.000000001f, 1.0f ) > 0 );

	/* a big one, the right half of flesh */
	for ( i = 0; i < 256 * 128; i++ ) {
		big[i * 4] = (unsigned char)( ( i & 255 ) >= 128 ? 204 : 102 );
		big[i * 4 + 1] = big[i * 4 + 2] = 102;
	}
	CHECK( quake4_types_make( &map, &key, big, 256, 128 ) && map.map_width == 64 && map.map_height == 64 );
	CHECK( quake4_types_at( &map, 0.49f, 0.99f ) == 2 && quake4_types_at( &map, 0.51f, 0.0f ) == 3 );
	CHECK( !quake4_types_make( &map, &key, NULL, 4, 4 ) );
	quake4_types_key( &key, "", 0, find );
	CHECK( key.key_num == 0 && !quake4_types_make( &map, &key, big, 256, 128 ) );
	quake4_types_key( &key, "materialType", 12, find );
	quake4_types_key( &key, "materialType metal { rgb \"", 26, find );
	CHECK( key.key_num == 1 );
}

static void test_dds( void ) {
	static unsigned char file[128 + 16 * 4];
	static unsigned char rgba[8 * 8 * 4];
	char name[128];
	int w, h;

	CHECK( quake4_dds_name( "textures/a/b_d.tga", 0, name, sizeof( name ) ) && !strcmp( name, "textures/a/b_d.dds" ) );
	CHECK( quake4_dds_name( "Gfx\\env/c_back", 0, name, sizeof( name ) ) && !strcmp( name, "gfx/env/c_back.dds" ) );
	CHECK( quake4_dds_name( "gfx/env/c_back.tga", 1, name, sizeof( name ) ) && !strcmp( name, "progimg/gfx/env/c_back.dds" ) );
	CHECK( quake4_dds_name( "addnormals( a/b_local.tga, heightmap( c/b_h.tga, 4))", 0, name, sizeof( name ) )
		&& !strcmp( name, "progimg/addnormals/a/b_local_heightmap__c_b_h_4.dds" ) );
	CHECK( quake4_dds_name( "downsize( addnormals( a/b.tga, heightmap( c/d.tga, 2)), 1)", 0, name, sizeof( name ) )
		&& !strcmp( name, "progimg/downsize/addnormals/a/b_heightmap__c_d_2_1.dds" ) );
	CHECK( quake4_dds_name( "heightmap( a/r_h.tga, 2)", 0, name, sizeof( name ) ) && !strcmp( name, "progimg/heightmap/a/r_h_2.dds" ) );
	CHECK( !quake4_dds_name( "makealpha( a/b.tga)", 1, name, sizeof( name ) ) );
	CHECK( !quake4_dds_name( "textures/a/b_d.tga", 0, name, 18 ) && quake4_dds_name( "textures/a/b_d.tga", 0, name, 19 ) );
	CHECK( !quake4_dds_name( "makealpha( a/b.tga)", 0, name, 8 ) );

	/* six by six of one colour, the red of it as alpha */
	memcpy( file, "DDS ", 4 );
	file[12] = file[16] = 6;
	memcpy( file + 84, "RXGB", 4 );
	for ( w = 0; w < 4; w++ ) {
		file[128 + w * 16] = 77;
		file[128 + w * 16 + 1] = 77;
		file[128 + w * 16 + 8] = 0x1f;		/* all blue */
		file[128 + w * 16 + 10] = 0x1f;
	}
	CHECK( quake4_dds_size( file, sizeof( file ), &w, &h ) && w == 6 && h == 6 );
	memset( rgba, 1, sizeof( rgba ) );
	quake4_dds_rgba( file, 6, 6, rgba );
	CHECK( rgba[0] == 77 && rgba[1] == 0 && rgba[2] == 255 && rgba[3] == 255 );
	CHECK( rgba[35 * 4] == 77 && rgba[35 * 4 + 2] == 255 && rgba[36 * 4] == 1 );
	CHECK( !quake4_dds_size( file, sizeof( file ) - 1, &w, &h ) && w == 0 );
	CHECK( !quake4_dds_size( file, 100, &w, &h ) );
	file[19] = 255;
	CHECK( !quake4_dds_size( file, sizeof( file ), &w, &h ) );
	file[19] = 0;

	/* a byte a pixel */
	memset( file + 84, 0, 4 );
	file[88] = 8;
	file[128 + 35] = 9;
	CHECK( quake4_dds_size( file, 128 + 36, &w, &h ) && !quake4_dds_size( file, 128 + 35, &w, &h ) );
	quake4_dds_rgba( file, 6, 6, rgba );
	CHECK( rgba[35 * 4] == 255 && rgba[35 * 4 + 3] == 9 );
	file[84] = 'x';
	CHECK( !quake4_dds_size( file, sizeof( file ), &w, &h ) );
}

int main( void ) {
	test_debris();
	test_types();
	test_dds();
	if ( !failed ) {
		printf( "quake4_debris: OK\n" );
	}
	return failed;
}
