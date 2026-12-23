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

#ifndef __WAV_JOB_H__
#define __WAV_JOB_H__

#include "framework/rzip.h"
#include "framework/workpool.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What a WAV file becomes when it is loaded: 16 bit samples at the rate the
 * core puts out. No heap but malloc and no state but the arguments', so any
 * thread can do it, and as a job of the work pool one does. */

typedef struct wavdata_s {
	short	*pcm;			/* malloc's */
	int		samples;		/* of all channels together */
	int		channels;
	int		rate;
} wavdata_t;

/* Up to maxFrames frames into dst: how many, 0 at the end, less than 0 when
 * it fails. */
typedef int ( *wavpull_t )( void *user, short *dst, int maxFrames );

/* Resamples what pull gives, frames of it, from rate up to outRate. The
 * integer resampler gives the same whatever the pieces it is fed in. tables
 * is a resampler that is there for its tables, which are most of what one
 * costs to make. NULL if there is nothing to do, or on failure; else
 * malloc's, and *outFrames is how many. */
short *	wav_resample( void *tables, wavpull_t pull, void *user, int frames,
		int channels, int rate, int outRate, int *outFrames );

/* A whole WAV file in memory. 0 if it is not one, or not plain mono or stereo. */
int		wav_decode( const void *file, size_t len, void *tables, int outRate, wavdata_t *out );

typedef struct wavjob_s {
	workjob_t	work;		/* first */
	rzip_t		*zip;
	int			index;
	void		*tables;
	int			outRate;
	int			ok;
	wavdata_t	data;
	struct wavjob_s *next;		/* the owner's */
} wavjob_t;

/* workjob_t's run for one of these */
void	wavjob_run( workjob_t *job, int worker );

#ifdef __cplusplus
}
#endif

#endif /* !__WAV_JOB_H__ */
