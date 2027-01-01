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

#ifndef __SAVE_JOB_H__
#define __SAVE_JOB_H__

#include <stddef.h>

#include <streams/file_stream.h>

#include "framework/workpool.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A saved game on its way to the disk. The game is in memory as a whole by
 * then; what is left is to write that, and the few lines beside it that say
 * what it is, with the sum of it last. No state but the job's, so a thread of
 * the work pool does it and no frame waits for the disk.
 *
 * Whoever hands it out leaves data alone until it is back. The files are
 * open already, and closed by this, also when it fails. */
typedef struct savejob_s {
	workjob_t	work;			/* first */
	RFILE		*save_file;
	RFILE		*save_text_file;
	const void	*save_data;
	size_t		save_size;
	char		save_text[2048];	/* without the sum */
	int			save_ok;
} savejob_t;

/* workjob_t's run for one of these */
void	savejob_run( workjob_t *job, int worker );

/* What a save is told by: its length and the sum of it. At least 24 bytes. */
void	savejob_sum( char *out, size_t size, unsigned sum );

#ifdef __cplusplus
}
#endif

#endif /* !__SAVE_JOB_H__ */
