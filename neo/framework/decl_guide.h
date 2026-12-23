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

#ifndef __DECL_GUIDE_H__
#define __DECL_GUIDE_H__

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Guides are Quake 4's templates for materials. A .guide file has them:
 *
 *   guide generic_shader( TextureParm )
 *   {
 *       diffusemap	textures/TextureParm_d
 *   }
 *
 * and a .mtr file makes a material of one where its text would stand,
 *
 *   guide textures/rock1 generic_shader( rocks/rock1 )
 *
 * or has one filled in among the rest of a material's text:
 *
 *   inlineGuide corpseBurnEffect( models/burn.tga )
 *
 * A parameter is replaced wherever its name is found, inside words too. */

/* Remembers the guides of a file. How many there were. */
int		decl_guide_add_file( const char *text, size_t length );

/* text is at a guide's name and its arguments. Returns the material's text,
 * braces included, to be freed by the caller, and how much of text the call
 * was; NULL if there is no such guide or the arguments are not as many as
 * it takes. used is set then too, past the arguments if there were any. */
char *	decl_guide_call( const char *text, size_t length, size_t *used, size_t *outLength );

/* A material's text with its inline guides filled in, to be freed by the
 * caller, or NULL when there are none in it. One not known is left out. */
char *	decl_guide_fill( const char *text, size_t length, size_t *outLength );

void	decl_guide_free_all( void );

#ifdef __cplusplus
}
#endif

#endif /* !__DECL_GUIDE_H__ */
