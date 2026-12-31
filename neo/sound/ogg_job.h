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

#ifndef __OGG_JOB_H__
#define __OGG_JOB_H__

#include <stddef.h>

#include "framework/workpool.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An Ogg Vorbis file in memory made into 16 bit samples at the rate the core
 * puts out, whole: a level's loops, which would be decoded again each time
 * round. No heap but malloc and no state but the job's, so any thread can do
 * it. */

/* output samples that share a pair of idSoundSample's amplitude table */
#define OGGJOB_AMPLITUDE_SPAN	512

typedef struct oggjob_s {
	workjob_t	work;			/* first */

	/* in */
	const void	*file;			/* there until the job is the owner's again */
	size_t		len;
	void		*resampler;		/* a sinc_resampler of the job's own, or NULL at the output's rate */
	double		ratio;			/* output rate / file's rate */
	int			channels;
	int			samples;		/* to make, of all channels together */

	/* out: malloc's, NULL if it failed */
	int			ran;
	short		*pcm;
	short		*amplitude;		/* the largest and the smallest sample of each span */

	/* the owner's, for a job that is let go of while a thread is at it */
	void		*held;
	int			heldBorrowed;
	struct oggjob_s *next;
} oggjob_t;

/* workjob_t's run for one of these */
void	oggjob_run( workjob_t *job, int worker );

#ifdef __cplusplus
}
#endif

#endif /* !__OGG_JOB_H__ */
