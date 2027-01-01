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

#include <stdio.h>
#include <string.h>

#include <encodings/crc32.h>

#include "framework/save_job.h"

#define SAVEJOB_PIECE	( 1024 * 1024 )

void savejob_sum( char *out, size_t size, unsigned sum )
{
	sprintf( out, "%u:%08x", (unsigned)size, sum );
}

static int savejob_write( RFILE *file, const void *data, size_t size )
{
	const char *from = (const char *)data;

	while ( size ) {
		size_t piece = size < SAVEJOB_PIECE ? size : SAVEJOB_PIECE;
		int64_t wrote = filestream_write( file, from, (int64_t)piece );

		if ( wrote <= 0 ) {
			return 0;
		}
		from += wrote;
		size -= (size_t)wrote;
	}
	return 1;
}

void savejob_run( workjob_t *work, int worker )
{
	savejob_t *job = (savejob_t *)work;
	char line[40];
	char sum[32];
	int ok;

	(void)worker;
	ok = savejob_write( job->save_file, job->save_data, job->save_size );
	if ( filestream_close( job->save_file ) != 0 ) {
		ok = 0;
	}
	job->save_file = NULL;

	/* of what the file should be: one that is not all there is told by it,
	 * and refused when it is loaded */
	savejob_sum( sum, job->save_size, (unsigned)encoding_crc32( 0,
			(const uint8_t *)job->save_data, job->save_size ) );
	sprintf( line, "\"%s\"\n", sum );
	if ( !savejob_write( job->save_text_file, job->save_text, strlen( job->save_text ) )
			|| !savejob_write( job->save_text_file, line, strlen( line ) ) ) {
		ok = 0;
	}
	if ( filestream_close( job->save_text_file ) != 0 ) {
		ok = 0;
	}
	job->save_text_file = NULL;
	job->save_ok = ok;
}
