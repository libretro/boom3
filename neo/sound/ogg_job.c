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
#include <audio/audio_resampler.h>
#include <formats/audio.h>

#include "sound/ogg_job.h"

#define OGG_CHUNK		1024	/* source frames per read */
#define OGG_OUT_FRAMES	( OGG_CHUNK * 10 )	/* what a chunk makes at the most, 11025 -> 96000 */

typedef struct {
	float	read[OGG_CHUNK * 2];
	float	made[OGG_OUT_FRAMES * 2];
} oggbuf_t;

static short ogg_round( float v )
{
	if ( v >= 32767.0f ) {
		return 32767;
	}
	if ( v <= -32768.0f ) {
		return -32768;
	}
	return (short)( v < 0.0f ? v - 0.5f : v + 0.5f );
}

/* Into the table as idSoundSample::EnsureAmplitudeData puts it there: of the
 * samples before they are rounded, so that what follows a sound does the same
 * whichever way the table came to be. */
static void ogg_amplitude( short *table, float hi, float lo )
{
	if ( hi > 32767.0f ) {
		hi = 32767.0f;
	}
	if ( lo < -32768.0f ) {
		lo = -32768.0f;
	}
	table[0] = (short)hi;
	table[1] = (short)lo;
}

void oggjob_run( workjob_t *work, int worker )
{
	oggjob_t *job = (oggjob_t *)work;
	const int spans = ( job->samples + OGGJOB_AMPLITUDE_SPAN - 1 ) / OGGJOB_AMPLITUDE_SPAN;
	const int channels = job->channels;
	oggbuf_t *buf;
	void *at;
	float hi = -32768.0f;
	float lo = 32767.0f;
	int made = 0;
	int ok = 1;

	(void)worker;
	job->ran = 1;
	job->pcm = NULL;
	job->amplitude = NULL;
	if ( job->samples <= 0 || channels < 1 || channels > 2
			|| job->ratio * OGG_CHUNK + 64 > OGG_OUT_FRAMES ) {
		return;
	}

	at = audio_transfer_new( AUDIO_TYPE_VORBIS );
	buf = (oggbuf_t *)malloc( sizeof( *buf ) );
	/* what the file is short of its length is silence */
	job->pcm = (short *)calloc( (size_t)job->samples, sizeof( short ) );
	job->amplitude = (short *)malloc( (size_t)spans * 2 * sizeof( short ) );
	if ( at ) {
		audio_transfer_set_buffer_ptr( at, AUDIO_TYPE_VORBIS, (void *)job->file, job->len );
	}
	if ( !at || !buf || !job->pcm || !job->amplitude
			|| !audio_transfer_start( at, AUDIO_TYPE_VORBIS )
			|| !audio_transfer_is_valid( at, AUDIO_TYPE_VORBIS ) ) {
		ok = 0;
	}

	while ( ok && made < job->samples ) {
		const float *src = buf->read;
		size_t frames = 0;
		int step = channels;
		int i, c;
		int ret;

		if ( retro_atomic_load_acquire_int( &work->cancel ) ) {
			ok = 0;
			break;
		}
		ret = audio_transfer_read_f32( at, AUDIO_TYPE_VORBIS, buf->read, OGG_CHUNK, &frames );
		if ( ret == AUDIO_PROCESS_ERROR || ret == AUDIO_PROCESS_ERROR_END ) {
			ok = 0;		/* the decoder that plays it says what is wrong with it */
			break;
		}
		if ( frames == 0 ) {
			break;
		}
		if ( job->resampler ) {
			struct resampler_data rd;

			if ( channels == 1 ) {
				for ( i = (int)frames - 1; i >= 0; i-- ) {
					buf->read[i * 2 + 0] = buf->read[i * 2 + 1] = buf->read[i];
				}
			}
			memset( &rd, 0, sizeof( rd ) );
			rd.data_in = buf->read;
			rd.data_out = buf->made;
			rd.input_frames = frames;
			rd.ratio = job->ratio;
			sinc_resampler.process( job->resampler, &rd );
			frames = rd.output_frames;
			src = buf->made;
			step = 2;
		}
		for ( i = 0; i < (int)frames && made < job->samples; i++ ) {
			for ( c = 0; c < channels && made < job->samples; c++ ) {
				const float v = src[i * step + c] * 32768.0f;

				job->pcm[made] = ogg_round( v );
				if ( v > hi ) {
					hi = v;
				}
				if ( v < lo ) {
					lo = v;
				}
				if ( ++made % OGGJOB_AMPLITUDE_SPAN == 0 ) {
					ogg_amplitude( job->amplitude + ( made / OGGJOB_AMPLITUDE_SPAN - 1 ) * 2, hi, lo );
					hi = -32768.0f;
					lo = 32767.0f;
				}
			}
		}
	}

	if ( ok && made == 0 ) {
		ok = 0;
	}
	if ( ok ) {
		/* the span it ended in, with the silence there is in that, and those after it */
		int span = made / OGGJOB_AMPLITUDE_SPAN;

		if ( made < job->samples || made % OGGJOB_AMPLITUDE_SPAN ) {
			if ( made < job->samples ) {
				if ( hi < 0.0f ) {
					hi = 0.0f;
				}
				if ( lo > 0.0f ) {
					lo = 0.0f;
				}
			}
			ogg_amplitude( job->amplitude + span * 2, hi, lo );
			while ( ++span < spans ) {
				job->amplitude[span * 2 + 0] = 0;
				job->amplitude[span * 2 + 1] = 0;
			}
		}
	} else {
		free( job->pcm );
		free( job->amplitude );
		job->pcm = NULL;
		job->amplitude = NULL;
	}
	free( buf );
	if ( at ) {
		audio_transfer_free( at, AUDIO_TYPE_VORBIS );
	}
}
