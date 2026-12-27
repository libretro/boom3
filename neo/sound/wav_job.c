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
#include <string.h>

#include <boolean.h>
#include <audio/sinc_resampler_int16.h>
#include <formats/audio.h>

#include "sound/wav_job.h"

#define WAV_CHUNK	1024	/* input frames per feed */

short *wav_resample( void *tables, wavpull_t pull, void *user, int frames,
		int channels, int rate, int outRate, int *outFrames )
{
	short pulled[WAV_CHUNK * 2];
	short in[WAV_CHUNK * 2];
	short out[WAV_CHUNK * 8 + 64];	/* what a chunk gets at 4x (11025 -> 44100) */
	double ratio;
	short *result;
	void *re;
	int cap;
	int chunk = WAV_CHUNK;
	int made = 0;
	int failed = 0;

	if ( rate >= outRate || frames <= 0 || !tables ) {
		return NULL;
	}
	ratio = (double)outRate / (double)rate;
	if ( ratio > 4.0 ) {
		/* (11025 -> 48000 is more already) */
		chunk = (int)( WAV_CHUNK * 4 / ratio );
		if ( chunk < 16 ) {
			return NULL;
		}
	}
	if ( frames > 0x7fffffff / 4 / ratio ) {
		return NULL;
	}
	cap = (int)( frames * ratio ) + 64;
	result = (short *)malloc( (size_t)cap * channels * sizeof( short ) );
	if ( !result ) {
		return NULL;
	}
	re = sinc_resampler_int16_sibling( tables );
	if ( !re ) {
		free( result );
		return NULL;
	}

	for ( ;; ) {
		struct resampler_data_int16 d;
		int n = pull( user, pulled, chunk );
		int got;
		int i;

		if ( n < 0 ) {
			failed = 1;
			break;
		}
		if ( n == 0 ) {
			break;
		}

		memset( &d, 0, sizeof( d ) );
		d.ratio = ratio;
		d.input_frames = n;
		d.data_out = out;
		if ( channels == 2 ) {
			d.data_in = pulled;
		} else {
			for ( i = 0; i < n; i++ ) {
				in[i * 2 + 0] = in[i * 2 + 1] = pulled[i];
			}
			d.data_in = in;
		}
		sinc_resampler_int16_process( re, &d );

		got = (int)d.output_frames;
		if ( made + got > cap ) {
			failed = 1;	/* cannot happen for sane ratios; fail closed */
			break;
		}
		if ( channels == 2 ) {
			memcpy( result + made * 2, out, got * 2 * sizeof( short ) );
		} else {
			for ( i = 0; i < got; i++ ) {
				result[made + i] = out[i * 2];
			}
		}
		made += got;
	}
	sinc_resampler_int16_free( re );

	if ( failed || made <= 0 ) {
		free( result );
		return NULL;
	}
	*outFrames = made;
	return result;
}

typedef struct {
	void	*at;
	int		done;
} wavread_t;

static int wav_pull( void *user, short *dst, int maxFrames )
{
	wavread_t *r = (wavread_t *)user;
	size_t got = 0;
	int ret;

	if ( r->done ) {
		return 0;
	}
	ret = audio_transfer_read_s16( r->at, AUDIO_TYPE_WAV, dst, (size_t)maxFrames, &got );
	if ( ret == AUDIO_PROCESS_END || ret == AUDIO_PROCESS_ERROR_END || got == 0 ) {
		r->done = 1;
	}
	if ( ret == AUDIO_PROCESS_ERROR && got == 0 ) {
		return -1;
	}
	return (int)got;
}

int wav_decode( const void *file, size_t len, void *tables, int outRate, wavdata_t *out )
{
	void *at = audio_transfer_new( AUDIO_TYPE_WAV );
	unsigned channels = 0;
	unsigned rate = 0;
	uint64_t frames = 0;

	out->pcm = NULL;
	if ( !at ) {
		return 0;
	}
	audio_transfer_set_buffer_ptr( at, AUDIO_TYPE_WAV, (void *)file, len );
	if ( !audio_transfer_start( at, AUDIO_TYPE_WAV )
			|| !audio_transfer_is_valid( at, AUDIO_TYPE_WAV )
			|| !audio_transfer_info( at, AUDIO_TYPE_WAV, &channels, &rate, &frames )
			|| channels < 1 || channels > 2 || frames == 0
			|| rate < 1000 || rate > 384000 || frames > 0x7fffffff / 4 ) {
		audio_transfer_free( at, AUDIO_TYPE_WAV );
		return 0;
	}

	out->channels = (int)channels;
	out->samples = (int)( frames * channels );
	out->rate = (int)rate;

	if ( (int)rate < outRate ) {
		/* decoded into the resampler piece by piece: the samples at the
		   file's rate are never there as a whole */
		wavread_t r;
		int made = 0;

		r.at = at;
		r.done = 0;
		out->pcm = wav_resample( tables, wav_pull, &r, (int)frames, (int)channels, (int)rate, outRate, &made );
		if ( out->pcm ) {
			out->samples = made * (int)channels;
			out->rate = outRate;
		} else if ( !audio_transfer_seek( at, AUDIO_TYPE_WAV, 0 ) ) {
			/* it took some of the stream, and what follows needs all */
			audio_transfer_free( at, AUDIO_TYPE_WAV );
			return 0;
		}
	}

	if ( !out->pcm ) {
		/* at the output's rate already, or the above could not */
		size_t left = (size_t)frames;
		short *dst;

		out->pcm = (short *)calloc( (size_t)out->samples, sizeof( short ) );
		if ( !out->pcm ) {
			audio_transfer_free( at, AUDIO_TYPE_WAV );
			return 0;
		}
		dst = out->pcm;
		while ( left > 0 ) {
			size_t got = 0;
			int ret = audio_transfer_read_s16( at, AUDIO_TYPE_WAV, dst, left, &got );
			if ( got > 0 ) {
				dst += got * channels;
				left -= ( got <= left ) ? got : left;
			}
			if ( ret == AUDIO_PROCESS_END || ret == AUDIO_PROCESS_ERROR || ret == AUDIO_PROCESS_ERROR_END || got == 0 ) {
				break;
			}
		}
	}

	audio_transfer_free( at, AUDIO_TYPE_WAV );
	return 1;
}

void wavjob_run( workjob_t *work, int worker )
{
	wavjob_t *job = (wavjob_t *)work;
	const rzip_entry_t *entry = rzip_entry_at( job->zip, job->index );
	const void *data;
	void *mem = NULL;
	int len;

	(void)worker;
	job->ok = 0;
	job->data.pcm = NULL;
	if ( !entry || entry->uncompressedSize == 0 || entry->uncompressedSize > 0x40000000
			|| retro_atomic_load_acquire_int( &work->cancel ) ) {
		return;
	}
	len = (int)entry->uncompressedSize;

	data = entry->method == 0 ? rzip_entry_borrow( job->zip, job->index, NULL ) : NULL;
	if ( !data ) {
		rzip_file_t *f = rzip_file_open_quiet( job->zip, job->index );
		int ok;

		if ( !f ) {
			return;
		}
		mem = malloc( len );
		ok = mem && rzip_file_read( f, mem, len ) == len && rzip_file_error( f ) == RZIP_ERR_NONE;
		rzip_file_close( f );
		if ( !ok ) {
			free( mem );
			return;
		}
		data = mem;
	}
	job->ok = wav_decode( data, (size_t)len, job->tables, job->outRate, &job->data );
	free( mem );
}
