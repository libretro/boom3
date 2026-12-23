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

#ifndef __WORKPOOL_H__
#define __WORKPOOL_H__

#include <retro_atomic.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Threads that do pieces of a level load. A job is a self-contained piece
 * of work in memory of its owner's, the main thread's: what it reads must
 * not change while it is out, and it may touch nothing of the engine that
 * is not made for any thread - no heap but malloc, no files but rzip's.
 *
 * Nobody waits for a job. The owner looks whether it is done, and one that
 * no thread has begun it can take back and do itself. One that is being
 * done when it is no longer wanted is told so and left alone until done.
 *
 * Only the main thread may call these. */

#define WORKPOOL_MAX_THREADS	4

#define WORKJOB_IDLE	0	/* the owner's: not handed out, or taken back */
#define WORKJOB_OUT		1	/* queued, or being done */
#define WORKJOB_DONE	2	/* the owner's again, done */
#define WORKJOB_DROPPED	3	/* the owner's again, not done: the pool stopped */

typedef struct workjob_s {
	retro_atomic_int_t	state;
	retro_atomic_int_t	cancel;		/* set by the owner: be quick about it */
	int					slot;
	/* worker: 0 for the main thread, 1 and up for the pool's */
	void				( *run )( struct workjob_s *job, int worker );
} workjob_t;

/* how many threads there would be to help, 0 for none */
int		workpool_threads( void );

/* False when the queue is full or there is no pool; the job is the owner's
 * still. The threads are started by the first job there is. */
int		workpool_submit( workjob_t *job );

/* Takes back a job no thread has begun. False if one has. */
int		workpool_take( workjob_t *job );

int		workjob_state( workjob_t *job );

/* Ends the threads, each after the job it is on, and drops the jobs none
 * had begun. For teardown, and before files are closed that jobs read. */
void	workpool_stop( void );

#ifdef __cplusplus
}
#endif

#endif /* !__WORKPOOL_H__ */
