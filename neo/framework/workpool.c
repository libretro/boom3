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

#include <features/features_cpu.h>
#include <rthreads/rthreads.h>
#include <rthreads/retro_eventcount.h>

#include "framework/workpool.h"

#define WORKPOOL_SLOTS	256		/* a power of two */

int workjob_state( workjob_t *job )
{
	return retro_atomic_load_acquire_int( &job->state );
}

#ifdef HAVE_THREADS

/* The queue is a ring of job pointers. Whoever swaps a pointer out of its
 * slot has the job, thread or owner, so there is no moment at which two
 * could. Only the main thread fills slots, from wp_head on; that slot is
 * the oldest one too, so a search that starts there finds jobs in order. */
static retro_atomic_ptr_t	wp_slots[WORKPOOL_SLOTS];
static retro_atomic_int_t	wp_head;
static retro_atomic_int_t	wp_exit;
static retro_eventcount_t	wp_wake;
static sthread_t			*wp_thread[WORKPOOL_MAX_THREADS];
static int					wp_running;
static int					wp_index[WORKPOOL_MAX_THREADS];

static workjob_t *workpool_next( void )
{
	int first = retro_atomic_load_acquire_int( &wp_head );
	int i;

	for ( i = 0; i < WORKPOOL_SLOTS; i++ ) {
		retro_atomic_ptr_t *slot = &wp_slots[( first + i ) & ( WORKPOOL_SLOTS - 1 )];
		if ( retro_atomic_load_acquire_ptr( slot ) ) {
			workjob_t *job = (workjob_t *)retro_atomic_exchange_ptr( slot, NULL );
			if ( job ) {
				return job;
			}
		}
	}
	return NULL;
}

static int workpool_any( void )
{
	int i;

	for ( i = 0; i < WORKPOOL_SLOTS; i++ ) {
		if ( retro_atomic_load_acquire_ptr( &wp_slots[i] ) ) {
			return 1;
		}
	}
	return 0;
}

static void workpool_thread( void *parm )
{
	int worker = *(int *)parm;

	while ( !retro_atomic_load_acquire_int( &wp_exit ) ) {
		workjob_t *job = workpool_next();
		int key;

		if ( job ) {
			job->run( job, worker );
			retro_atomic_store_release_int( &job->state, WORKJOB_DONE );
			continue;
		}

		/* nothing queued: park until there is, or the end */
		key = retro_eventcount_prepare_wait( &wp_wake );
		if ( retro_atomic_load_acquire_int( &wp_exit ) || workpool_any() ) {
			retro_eventcount_cancel_wait( &wp_wake );
			continue;
		}
		retro_eventcount_commit_wait( &wp_wake, key );
	}
}

int workpool_threads( void )
{
	static int threads = -1;

	if ( threads < 0 ) {
		/* one core is the main thread's */
		threads = (int)cpu_features_get_core_amount() - 1;
		if ( threads > WORKPOOL_MAX_THREADS ) {
			threads = WORKPOOL_MAX_THREADS;
		}
		if ( threads < 0 ) {
			threads = 0;
		}
	}
	return threads;
}

static int workpool_start( void )
{
	int want = workpool_threads();

	if ( wp_running ) {
		return 1;
	}
	if ( !want || !retro_eventcount_init( &wp_wake ) ) {
		return 0;
	}
	while ( wp_running < want ) {
		wp_index[wp_running] = wp_running + 1;
		wp_thread[wp_running] = sthread_create( workpool_thread, &wp_index[wp_running] );
		if ( !wp_thread[wp_running] ) {
			break;
		}
		wp_running++;
	}
	if ( !wp_running ) {
		retro_eventcount_free( &wp_wake );
		return 0;
	}
	return 1;
}

int workpool_submit( workjob_t *job )
{
	int head = retro_atomic_load_acquire_int( &wp_head );

	if ( !workpool_start() || retro_atomic_load_acquire_ptr( &wp_slots[head] ) ) {
		return 0;
	}
	job->slot = head;
	retro_atomic_store_release_int( &job->cancel, 0 );
	retro_atomic_store_release_int( &job->state, WORKJOB_OUT );
	retro_atomic_store_release_ptr( &wp_slots[head], job );
	retro_atomic_store_release_int( &wp_head, ( head + 1 ) & ( WORKPOOL_SLOTS - 1 ) );
	retro_eventcount_notify( &wp_wake );
	return 1;
}

int workpool_take( workjob_t *job )
{
	if ( workjob_state( job ) != WORKJOB_OUT
			|| !retro_atomic_cas_ptr( &wp_slots[job->slot], job, NULL ) ) {
		return 0;
	}
	retro_atomic_store_release_int( &job->state, WORKJOB_IDLE );
	return 1;
}

void workpool_stop( void )
{
	int i;

	if ( !wp_running ) {
		return;
	}
	retro_atomic_store_release_int( &wp_exit, 1 );
	retro_eventcount_notify( &wp_wake );
	for ( i = 0; i < wp_running; i++ ) {
		sthread_join( wp_thread[i] );
		wp_thread[i] = NULL;
	}
	wp_running = 0;
	retro_atomic_store_release_int( &wp_exit, 0 );
	retro_eventcount_free( &wp_wake );
	for ( i = 0; i < WORKPOOL_SLOTS; i++ ) {
		workjob_t *job = (workjob_t *)retro_atomic_exchange_ptr( &wp_slots[i], NULL );
		if ( job ) {
			retro_atomic_store_release_int( &job->state, WORKJOB_DROPPED );
		}
	}
}

#else

int workpool_threads( void )
{
	return 0;
}

int workpool_submit( workjob_t *job )
{
	(void)job;
	return 0;
}

int workpool_take( workjob_t *job )
{
	(void)job;
	return 0;
}

void workpool_stop( void )
{
}

#endif
