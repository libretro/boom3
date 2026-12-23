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

#ifndef __IMAGE_JOB_H__
#define __IMAGE_JOB_H__

#include "framework/rzip.h"
#include "framework/workpool.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An image program as a job for the work pool: read the TGA files out of
 * their paks, decode them and do to them what the program says, in the
 * order its parser would have. What comes out is what R_LoadImageProgram
 * gives, but in memory of malloc's. A job that meets anything but the plain
 * case - a file that is damaged or whose sides are no powers of two - fails,
 * and the image is then loaded the usual way, with its warnings. */

enum {
	IMAGEOP_LOAD,			/* push the image of a file */
	IMAGEOP_HEIGHTMAP,		/* arg[0]: scale */
	IMAGEOP_ADDNORMALS,		/* these two take the top image as their second */
	IMAGEOP_ADD,
	IMAGEOP_SMOOTHNORMALS,
	IMAGEOP_SCALE,			/* arg: scale of r, g, b, a */
	IMAGEOP_INVERTALPHA,
	IMAGEOP_INVERTCOLOR,
	IMAGEOP_MAKEINTENSITY,
	IMAGEOP_MAKEALPHA
};

#define IMAGEJOB_MAX_OPS	16
#define IMAGEJOB_MAX_PICS	4

typedef struct imageop_s {
	int				op;
	int				index;		/* the file's, in zip */
	rzip_t			*zip;
	float			arg[4];
} imageop_t;

typedef void ( *imageop_run_t )( const imageop_t *op, unsigned char *pic, int width, int height,
		const unsigned char *pic2, int width2, int height2 );

typedef struct imagejob_s {
	workjob_t		work;		/* first: a job is one of these */
	imageop_run_t	runOp;		/* does all but IMAGEOP_LOAD */
	int				numOps;
	imageop_t		ops[IMAGEJOB_MAX_OPS];
	/* what comes of it */
	int				ok;
	int				width;
	int				height;
	unsigned char	*pic;		/* free() it */
} imagejob_t;

/* workjob_t's run for one of these */
void	imagejob_run( workjob_t *job, int worker );

/* frees what the threads keep from image to image; none may be running */
void	imagejob_shutdown( void );

#ifdef __cplusplus
}
#endif

#endif /* !__IMAGE_JOB_H__ */
