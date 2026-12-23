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

#include <stdlib.h>

#include <boolean.h>
#include <formats/rtga.h>

#include "renderer/image_job.h"

typedef struct {
	unsigned char	*pic;
	int				width;
	int				height;
} jobpic_t;

/* one per thread, the main thread's first */
typedef struct {
	rtga_t			*tga;
	unsigned char	*file;
	size_t			fileSize;
} jobscratch_t;

static jobscratch_t	ij_scratch[WORKPOOL_MAX_THREADS + 1];

static bool imagejob_size( void *user, unsigned width, unsigned height )
{
	jobpic_t *p = (jobpic_t *)user;

	if ( width == 0 || height == 0 || width > 16384 || height > 16384
			|| ( width & ( width - 1 ) ) || ( height & ( height - 1 ) ) ) {
		return false;
	}
	p->width = (int)width;
	p->height = (int)height;
	p->pic = (unsigned char *)malloc( (size_t)width * height * 4 );
	return p->pic != NULL;
}

static uint8_t *imagejob_row( void *user, unsigned y )
{
	jobpic_t *p = (jobpic_t *)user;

	return p->pic + (size_t)y * p->width * 4;
}

static bool imagejob_load( const imageop_t *op, jobpic_t *out, jobscratch_t *s )
{
	const rzip_entry_t *entry = rzip_entry_at( op->zip, op->index );
	const unsigned char *data = NULL;
	struct rtga_rows rows;
	unsigned width = 0;
	unsigned height = 0;
	size_t len;

	out->pic = NULL;
	if ( !entry || entry->uncompressedSize == 0 || entry->uncompressedSize > 0x40000000 ) {
		return false;
	}
	len = (size_t)entry->uncompressedSize;

	if ( !s->tga ) {
		s->tga = rtga_alloc();
		if ( !s->tga ) {
			return false;
		}
	}

	if ( entry->method == 0 ) {
		data = rzip_entry_borrow( op->zip, op->index, NULL );
	}
	if ( !data ) {
		rzip_file_t *f;
		bool ok;

		if ( s->fileSize < len ) {
			free( s->file );
			s->file = (unsigned char *)malloc( len );
			s->fileSize = s->file ? len : 0;
			if ( !s->file ) {
				return false;
			}
		}
		f = rzip_file_open_quiet( op->zip, op->index );
		if ( !f ) {
			return false;
		}
		ok = rzip_file_read( f, s->file, (int)len ) == (int)len
			&& rzip_file_error( f ) == RZIP_ERR_NONE;
		rzip_file_close( f );
		if ( !ok ) {
			return false;
		}
		data = s->file;
	}

	rows.size = imagejob_size;
	rows.row = imagejob_row;
	rows.done = NULL;
	rows.user = out;
	if ( !rtga_decode_rows( s->tga, data, len, true, &rows, &width, &height ) ) {
		free( out->pic );
		out->pic = NULL;
		return false;
	}
	return true;
}

void imagejob_run( workjob_t *work, int worker )
{
	imagejob_t *job = (imagejob_t *)work;
	jobpic_t pics[IMAGEJOB_MAX_PICS];
	int num = 0;
	int i;

	job->ok = 0;
	job->pic = NULL;

	for ( i = 0; i < job->numOps; i++ ) {
		const imageop_t *op = &job->ops[i];

		if ( retro_atomic_load_acquire_int( &work->cancel ) ) {
			break;
		}
		if ( op->op == IMAGEOP_LOAD ) {
			if ( num == IMAGEJOB_MAX_PICS || !imagejob_load( op, &pics[num], &ij_scratch[worker] ) ) {
				break;
			}
			num++;
		} else if ( op->op == IMAGEOP_ADDNORMALS || op->op == IMAGEOP_ADD ) {
			if ( num < 2 ) {
				break;
			}
			job->runOp( op, pics[num - 2].pic, pics[num - 2].width, pics[num - 2].height,
					pics[num - 1].pic, pics[num - 1].width, pics[num - 1].height );
			num--;
			free( pics[num].pic );
		} else {
			if ( num < 1 ) {
				break;
			}
			job->runOp( op, pics[num - 1].pic, pics[num - 1].width, pics[num - 1].height, NULL, 0, 0 );
		}
	}

	if ( i == job->numOps && num == 1 ) {
		job->pic = pics[0].pic;
		job->width = pics[0].width;
		job->height = pics[0].height;
		job->ok = 1;
		return;
	}
	while ( num > 0 ) {
		free( pics[--num].pic );
	}
}

void imagejob_shutdown( void )
{
	int i;

	for ( i = 0; i <= WORKPOOL_MAX_THREADS; i++ ) {
		if ( ij_scratch[i].tga ) {
			rtga_free( ij_scratch[i].tga );
		}
		free( ij_scratch[i].file );
		ij_scratch[i].tga = NULL;
		ij_scratch[i].file = NULL;
		ij_scratch[i].fileSize = 0;
	}
}
