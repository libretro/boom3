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

#ifndef __QUAKE4_TYPES_H__
#define __QUAKE4_TYPES_H__

/*
	What a surface of Quake 4 is made of, where that is not the same all over
	it: a picture has a colour for each kind, and a list says which. All that
	is kept of the picture is a small map of numbers.
*/

#ifdef __cplusplus
extern "C" {
#endif

#define QUAKE4_TYPES_SIDE	64		/* the most a map has each way */
#define QUAKE4_TYPES_MOST	64

typedef struct {
	int				map_width;
	int				map_height;
	unsigned char	map_types[QUAKE4_TYPES_SIDE * QUAKE4_TYPES_SIDE];
} quake4_types_map_t;

typedef struct {
	int				key_num;
	unsigned char	key_rgb[QUAKE4_TYPES_MOST][3];
	unsigned char	key_type[QUAKE4_TYPES_MOST];
} quake4_types_key_t;

/* The list as the game has it. find gives a name its number. */
void quake4_types_key( quake4_types_key_t *key, const char *text, int length, int ( *find )( const char *name ) );

/* From four bytes a pixel, the top row first. 0 if there is nothing in it. */
int quake4_types_make( quake4_types_map_t *map, const quake4_types_key_t *key, const unsigned char *rgba, int width, int height );

/* What is there, at texture coordinates, which go around */
int quake4_types_at( const quake4_types_map_t *map, float s, float t );

#ifdef __cplusplus
}
#endif

#endif /* !__QUAKE4_TYPES_H__ */
