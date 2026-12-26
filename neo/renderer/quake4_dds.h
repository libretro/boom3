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

#ifndef __QUAKE4_DDS_H__
#define __QUAKE4_DDS_H__

/*
	The demo of Quake 4 has its images in .dds files alone, where the game
	has them in dds/ beside the .tga files: an image's by its own name, and
	what comes of an image program in progimg/.
*/

#ifdef __cplusplus
extern "C" {
#endif

/*
	What the file of an image or an image program is called there. The name
	is as R_ParsePastImageProgram gives it. For an image, the second place
	gives its name in progimg/. 0 if there is no such place or no room.
*/
int quake4_dds_name( const char *program, int place, char *out, int size );

/* The size of what is in the file, or 0 if quake4_dds_rgba cannot read it */
int quake4_dds_size( const unsigned char *data, int length, int *width, int *height );

/* Its largest level as four bytes a pixel, the top row first */
void quake4_dds_rgba( const unsigned char *data, int width, int height, unsigned char *rgba );

#ifdef __cplusplus
}
#endif

#endif /* !__QUAKE4_DDS_H__ */
