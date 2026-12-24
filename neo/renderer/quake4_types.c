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
#include <stdlib.h>
#include <string.h>

#include "quake4_types.h"

typedef struct {
	const char	*at;
	const char	*end;
	char		word[64];
} quake4_types_text_t;

/* the next word, or what is between quotes; 0 at the end */
static int quake4_types_word( quake4_types_text_t *text ) {
	int num = 0, quoted = 0;

	for ( ;; ) {
		while ( text->at < text->end && ( (unsigned char)*text->at <= ' ' || *text->at == ',' ) ) {
			text->at++;
		}
		if ( text->at + 1 < text->end && text->at[0] == '/' && text->at[1] == '/' ) {
			while ( text->at < text->end && *text->at != '\n' ) {
				text->at++;
			}
			continue;
		}
		if ( text->at + 1 < text->end && text->at[0] == '/' && text->at[1] == '*' ) {
			text->at += 2;
			while ( text->at + 1 < text->end && !( text->at[0] == '*' && text->at[1] == '/' ) ) {
				text->at++;
			}
			text->at = text->at + 2 < text->end ? text->at + 2 : text->end;
			continue;
		}
		break;
	}
	if ( text->at >= text->end ) {
		return 0;
	}
	if ( *text->at == '"' ) {
		quoted = 1;
		text->at++;
	}
	while ( text->at < text->end ) {
		const char c = *text->at;

		if ( quoted ? c == '"' : ( (unsigned char)c <= ' ' || c == ',' || c == '"' ) ) {
			break;
		}
		if ( num < (int)sizeof( text->word ) - 1 ) {
			text->word[num++] = (char)( c >= 'A' && c <= 'Z' ? c + 32 : c );
		}
		text->at++;
		if ( !quoted && ( c == '{' || c == '}' ) ) {
			break;
		}
	}
	if ( quoted && text->at < text->end ) {
		text->at++;
	}
	text->word[num] = '\0';
	return 1;
}

void quake4_types_key( quake4_types_key_t *key, const char *text, int length, int ( *find )( const char *name ) ) {
	quake4_types_text_t words;
	int i, type = 0;

	key->key_num = 0;
	words.at = text;
	words.end = text + length;
	while ( quake4_types_word( &words ) ) {
		if ( !strcmp( words.word, "materialtype" ) ) {
			type = quake4_types_word( &words ) ? find( words.word ) : 0;
		} else if ( !strcmp( words.word, "description" ) ) {
			quake4_types_word( &words );
		} else if ( !strcmp( words.word, "rgb" ) ) {
			unsigned char rgb[3];

			for ( i = 0; i < 3; i++ ) {
				rgb[i] = (unsigned char)( quake4_types_word( &words ) ? atoi( words.word ) : 0 );
			}
			if ( type && key->key_num < QUAKE4_TYPES_MOST ) {
				memcpy( key->key_rgb[key->key_num], rgb, 3 );
				key->key_type[key->key_num++] = (unsigned char)type;
			}
			type = 0;
		}
	}
}

/* the kind whose colour is the nearest: the pictures were not always saved
 * without a loss */
static unsigned char quake4_types_near( const quake4_types_key_t *key, const unsigned char *rgb ) {
	int i, best = 0, least = 3 * 256 * 256;

	for ( i = 0; i < key->key_num; i++ ) {
		const int r = rgb[0] - key->key_rgb[i][0];
		const int g = rgb[1] - key->key_rgb[i][1];
		const int b = rgb[2] - key->key_rgb[i][2];
		const int d = r * r + g * g + b * b;

		if ( d < least ) {
			least = d;
			best = i;
		}
	}
	return key->key_type[best];
}

int quake4_types_make( quake4_types_map_t *map, const quake4_types_key_t *key, const unsigned char *rgba, int width, int height ) {
	int x, y;

	if ( !rgba || width <= 0 || height <= 0 || key->key_num <= 0 ) {
		return 0;
	}
	map->map_width = width < QUAKE4_TYPES_SIDE ? width : QUAKE4_TYPES_SIDE;
	map->map_height = height < QUAKE4_TYPES_SIDE ? height : QUAKE4_TYPES_SIDE;
	for ( y = 0; y < map->map_height; y++ ) {
		const int row = ( 2 * y + 1 ) * height / ( 2 * map->map_height );

		for ( x = 0; x < map->map_width; x++ ) {
			const int column = ( 2 * x + 1 ) * width / ( 2 * map->map_width );

			map->map_types[y * map->map_width + x] = quake4_types_near( key, rgba + ( row * width + column ) * 4 );
		}
	}
	return 1;
}

int quake4_types_at( const quake4_types_map_t *map, float s, float t ) {
	int x = (int)( ( s - (float)floor( s ) ) * (float)map->map_width );
	int y = (int)( ( t - (float)floor( t ) ) * (float)map->map_height );

	if ( x < 0 || x >= map->map_width ) {
		x = 0;
	}
	if ( y < 0 || y >= map->map_height ) {
		y = 0;
	}
	return map->map_types[y * map->map_width + x];
}
