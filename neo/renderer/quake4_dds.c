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

#include <string.h>

#include <formats/rdds.h>

#include "quake4_dds.h"

#define QUAKE4_DDS_HEADER	128
#define QUAKE4_DDS_SIDE		8192

int quake4_dds_name( const char *program, int place, char *out, int size ) {
	const char *s = program;
	const char *first = program;	/* the first image that is named */
	const char *paren;
	int num = 0;
	int past = 0;					/* the first image is behind */

	for ( paren = strchr( program, '(' ); paren; paren = strchr( first, '(' ) ) {
		const char *comma = strpbrk( first, ",)" );

		if ( comma && comma < paren ) {
			break;
		}
		first = paren + 1;
	}
	if ( place < 0 || place > 1 || ( place == 1 && first != program ) ) {
		return 0;
	}

	if ( first != program || place == 1 ) {
		if ( size < 9 ) {
			return 0;
		}
		memcpy( out, "progimg/", 8 );
		num = 8;
	}
	for ( ; *s; s++ ) {
		char c = *s;

		if ( num + 5 > size ) {
			return 0;
		}
		if ( c == ' ' || c == ')' ) {
			continue;
		}
		if ( c == '\\' ) {
			c = '/';
		} else if ( c >= 'A' && c <= 'Z' ) {
			c = (char)( c + 'a' - 'A' );
		}
		if ( c == '(' ) {
			if ( !past && s < first ) {
				c = '/';
			} else {
				out[num++] = '_';
				c = '_';
			}
		} else if ( c == ',' ) {
			past = 1;
			c = '_';
		} else if ( c == '/' && past ) {
			c = '_';
		} else if ( c == '.' && ( !strncmp( s, ".tga", 4 ) || !strncmp( s, ".TGA", 4 ) ) ) {
			s += 3;
			continue;
		}
		if ( num + 5 > size ) {
			return 0;
		}
		out[num++] = c;
	}
	memcpy( out + num, ".dds", 5 );
	return 1;
}

static unsigned quake4_dds_word( const unsigned char *data ) {
	return (unsigned)data[0] | (unsigned)data[1] << 8 | (unsigned)data[2] << 16 | (unsigned)data[3] << 24;
}

/* the bytes of a block of four by four, or 1 for a byte a pixel */
static int quake4_dds_unit( const unsigned char *data ) {
	const unsigned char *code = data + 84;

	if ( !memcmp( code, "DXT1", 4 ) ) {
		return 8;
	}
	if ( !memcmp( code, "DXT5", 4 ) || !memcmp( code, "RXGB", 4 ) ) {
		return 16;
	}
	if ( !quake4_dds_word( code ) && quake4_dds_word( data + 88 ) == 8 ) {
		return 1;
	}
	return 0;
}

int quake4_dds_size( const unsigned char *data, int length, int *width, int *height ) {
	unsigned w, h;
	int unit;

	*width = *height = 0;
	if ( length < QUAKE4_DDS_HEADER || memcmp( data, "DDS ", 4 ) ) {
		return 0;
	}
	h = quake4_dds_word( data + 12 );
	w = quake4_dds_word( data + 16 );
	unit = quake4_dds_unit( data );
	if ( !unit || !w || !h || w > QUAKE4_DDS_SIDE || h > QUAKE4_DDS_SIDE ) {
		return 0;
	}
	if ( unit > 1 ) {
		if ( (unsigned)( length - QUAKE4_DDS_HEADER ) / (unsigned)unit < ( ( w + 3 ) / 4 ) * ( ( h + 3 ) / 4 ) ) {
			return 0;
		}
	} else if ( (unsigned)( length - QUAKE4_DDS_HEADER ) < w * h ) {
		return 0;
	}
	*width = (int)w;
	*height = (int)h;
	return 1;
}

void quake4_dds_rgba( const unsigned char *data, int width, int height, unsigned char *rgba ) {
	const int unit = quake4_dds_unit( data );
	const int swapped = !memcmp( data + 84, "RXGB", 4 );	/* red is where alpha goes */
	const int pitch = width * 4;
	int x, y, i;

	data += QUAKE4_DDS_HEADER;
	if ( unit == 1 ) {
		for ( i = 0; i < width * height; i++ ) {
			rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 255;
			rgba[i * 4 + 3] = data[i];
		}
		return;
	}
	for ( y = 0; y < height; y += 4 ) {
		for ( x = 0; x < width; x += 4, data += unit ) {
			unsigned char *out = rgba + y * pitch + x * 4;

			if ( x + 4 <= width && y + 4 <= height ) {
				if ( unit == 8 ) {
					rdds_decode_block_bc1( data, out, pitch );
				} else {
					rdds_decode_block_bc3( data, out, pitch );
				}
			} else {
				unsigned char block[64];
				const int wide = width - x < 4 ? width - x : 4;

				if ( unit == 8 ) {
					rdds_decode_block_bc1( data, block, 16 );
				} else {
					rdds_decode_block_bc3( data, block, 16 );
				}
				for ( i = 0; i < 4 && y + i < height; i++ ) {
					memcpy( out + i * pitch, block + i * 16, (size_t)wide * 4 );
				}
			}
		}
	}
	if ( swapped ) {
		for ( i = 0; i < width * height; i++ ) {
			rgba[i * 4] = rgba[i * 4 + 3];
			rgba[i * 4 + 3] = 255;
		}
	}
}
