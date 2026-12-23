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

In addition, the Doom 3 Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/

#include "sys/platform.h"
#include "framework/FileSystem.h"
#include "framework/Session.h"

// libretro-common integer sinc resampler: used to resample PCM samples to
// 44.1kHz once at load time (instead of the per-block duplicating upsampler
// in the mixer). Include before snd_local.h / idlib string macros.
#include <audio/sinc_resampler_int16.h>
#include <features/features_cpu.h>
#include <formats/audio.h>

#include "sound/snd_local.h"

static idDynamicBlockAlloc<byte, 1<<20, 1<<10>	soundCacheAllocator;

/*
===================
idSoundCache::idSoundCache()
===================
*/
idSoundCache::idSoundCache() {
	soundCacheAllocator.Init();
	soundCacheAllocator.SetLockMemory( true );
	listCache.AssureSize( 1024, NULL );
	listCache.SetGranularity( 256 );
	insideLevelLoad = false;
	levelLoadPending.SetGranularity( 256 );
	levelLoadCursor = 0;
}

/*
   The filter tables are most of what a resampler costs to make, more than the
   resampling of many a sample does, and are the same for all: this one is kept
   for its tables, and the one for each sample is a sibling of it.
*/
static void *rsLoadTables;

/*
===================
idSoundCache::~idSoundCache()
===================
*/
idSoundCache::~idSoundCache() {
	listCache.DeleteContents( true );
	soundCacheAllocator.Shutdown();
	sinc_resampler_int16_free( rsLoadTables );
	rsLoadTables = NULL;
}

/*
===================
idSoundCache::::GetObject

returns a single cached object pointer
===================
*/
const idSoundSample* idSoundCache::GetObject( const int index ) const {
	if (index<0 || index>listCache.Num()) {
		return NULL;
	}
	return listCache[index];
}

/*
===================
idSoundCache::FindSound

Adds a sound object to the cache and returns a handle for it.
===================
*/
idSoundSample *idSoundCache::FindSound( const idStr& filename, bool loadOnDemandOnly ) {
	idStr fname;

	fname = filename;
	fname.BackSlashesToSlashes();
	fname.ToLower();

	declManager->MediaPrint( "%s\n", fname.c_str() );

	// check to see if object is already in cache
	for( int i = 0; i < listCache.Num(); i++ ) {
		idSoundSample *def = listCache[i];
		if ( def && def->name == fname ) {
			def->levelLoadReferenced = true;
			if ( def->purged && !loadOnDemandOnly && !insideLevelLoad ) {
				// during level load the pump (EndLevelLoadStep) loads this;
				// leave it purged so the load spreads across frames.
				def->Load();
			}
			return def;
		}
	}

	// create a new entry
	idSoundSample *def = new idSoundSample;

	int shandle = listCache.FindNull();
	if ( shandle != -1 ) {
		listCache[shandle] = def;
	} else {
		shandle = listCache.Append( def );
	}

	def->name = fname;
	def->levelLoadReferenced = true;
	def->onDemand = loadOnDemandOnly;
	def->purged = true;

	if ( !loadOnDemandOnly && !insideLevelLoad ) {
		// this may make it a default sound if it can't be loaded
		def->Load();
	}
	// (during level load, the sample stays purged and is loaded by the
	//  EndLevelLoadStep() pump so the work spreads across frames)

	return def;
}

/*
===================
idSoundCache::ReloadSounds

Completely nukes the current cache
===================
*/
void idSoundCache::ReloadSounds( bool force ) {
	int i;

	for( i = 0; i < listCache.Num(); i++ ) {
		idSoundSample *def = listCache[i];
		if ( def ) {
			def->Reload( force );
		}
	}
}

/*
====================
BeginLevelLoad

Mark all file based images as currently unused,
but don't free anything.  Calls to ImageFromFile() will
either mark the image as used, or create a new image without
loading the actual data.
====================
*/
void idSoundCache::BeginLevelLoad() {
	insideLevelLoad = true;

	for ( int i = 0 ; i < listCache.Num() ; i++ ) {
		idSoundSample *sample = listCache[ i ];
		if ( !sample ) {
			continue;
		}

		if ( com_purgeAll.GetBool() ) {
			sample->PurgeSoundSample();
		}

		sample->levelLoadReferenced = false;
		sample->amplitudeWanted = false;
	}

	soundCacheAllocator.FreeEmptyBaseBlocks();
}

/*
====================
EndLevelLoad

Free all samples marked as unused
====================
*/
void idSoundCache::EndLevelLoadStart() {
	common->Printf( "----- idSoundCache::EndLevelLoad -----\n" );

	insideLevelLoad = false;
	levelLoadPending.SetNum( 0, false );
	levelLoadCursor = 0;
	amplitudeCursor = 0;

	// purge the ones we don't need; collect the referenced-but-purged ones
	// so EndLevelLoadStep() can Load() them a bounded number at a time.
	int useCount = 0, purgeCount = 0;
	for ( int i = 0 ; i < listCache.Num() ; i++ ) {
		idSoundSample	*sample = listCache[ i ];
		if ( !sample ) {
			continue;
		}
		if ( !sample->levelLoadReferenced ) {
			if ( !sample->purged ) {
				purgeCount += sample->objectMemSize;
				sample->PurgeSoundSample();
			}
			continue;
		}
		// referenced this level
		if ( sample->purged ) {
			// not resident yet (deferred by FindSound during level load) -
			// queue it for the pump
			levelLoadPending.Append( sample );
		} else {
			useCount += sample->objectMemSize;
		}
	}

	common->Printf( "%5ik referenced\n", useCount / 1024 );
	common->Printf( "%5ik purged\n", purgeCount / 1024 );
}

/*
====================
idSoundCache::EndLevelLoadStep

Load up to maxSamples of the pending samples collected by
EndLevelLoadStart(). Each Load() does the file read, decode, and (for
sub-44kHz PCM) the one-shot sinc resample. Returns true while samples remain
(call again next frame); false when the level's sound load is complete.
====================
*/
bool idSoundCache::EndLevelLoadStep( int maxSamples ) {
	int loaded = 0;

	while ( levelLoadCursor < levelLoadPending.Num() && loaded < maxSamples ) {
		idSoundSample *sample = levelLoadPending[ levelLoadCursor ];
		levelLoadCursor++;

		// re-check: a sample can get loaded on demand (played) between frames
		if ( sample && sample->purged ) {
			sample->Load();
			loaded++;
		}

		if ( ( levelLoadCursor & 15 ) == 0 ) {
			session->PacifierUpdate();
		}
	}

	if ( levelLoadCursor < levelLoadPending.Num() ) {
		return true;	// more remain
	}

	// the amplitudes of what the level's lights follow; each is a decode of
	// the whole sample
	for ( loaded = 0; amplitudeCursor < listCache.Num(); amplitudeCursor++ ) {
		idSoundSample *sample = listCache[ amplitudeCursor ];
		if ( !sample || !sample->amplitudeWanted || sample->purged ) {
			continue;
		}
		sample->amplitudeWanted = false;
		sample->EnsureAmplitudeData( 0x7fffffff );
		if ( ++loaded >= 8 && maxSamples != 0x7fffffff ) {
			return true;
		}
	}

	levelLoadPending.SetNum( 0, false );
	levelLoadCursor = 0;
	return false;
}

/*
====================
idSoundCache::EndLevelLoadFinish
====================
*/
void idSoundCache::EndLevelLoadFinish() {
	// the sounds that are converted as they play: have what that takes ready
	const idSoundSample *stream = NULL;
	int lastRate = 0;
	for ( int i = 0; i < listCache.Num(); i++ ) {
		const idSoundSample *sample = listCache[ i ];
		if ( sample && !sample->purged && sample->objectInfo.wFormatTag == WAVE_FORMAT_TAG_OGG
				&& (int)sample->objectInfo.nSamplesPerSec != snd_SampleRate()
				&& (int)sample->objectInfo.nSamplesPerSec != lastRate ) {
			lastRate = sample->objectInfo.nSamplesPerSec;
			idSampleDecoder::PrepareRate( lastRate );
		}
		// 22 kHz mono are most
		if ( sample && !sample->purged && !sample->defaultSound && sample->nonCacheData
				&& sample->objectInfo.wFormatTag == WAVE_FORMAT_TAG_OGG
				&& ( stream == NULL || ( sample->objectInfo.nSamplesPerSec == 22050 && sample->objectInfo.nChannels == 1 ) ) ) {
			stream = sample;
		}
	}
	if ( stream ) {
		idSampleDecoder::PrepareStreams( stream );
	}

	soundCacheAllocator.FreeEmptyBaseBlocks();
}

/*
====================
idSoundCache::DrainPending

Load every referenced-but-purged sample now (one controlled pass). Used to
flush samples that FindSound() deferred while SetDeferLoads(true) was in
effect (the post-load warmup window), so the level's first-moment sounds are
resident before gameplay proper instead of hitching one by one.
====================
*/
void idSoundCache::DrainPending() {
	for ( int i = 0 ; i < listCache.Num() ; i++ ) {
		idSoundSample *sample = listCache[ i ];
		if ( sample && sample->purged && sample->levelLoadReferenced ) {
			sample->Load();
		}
	}
	soundCacheAllocator.FreeEmptyBaseBlocks();
}

/*
====================
idSoundCache::EndLevelLoad

Blocking convenience: Start + drain every pending sample + Finish. Kept for
callers that aren't driven by the per-frame load pump.
====================
*/
void idSoundCache::EndLevelLoad() {
	EndLevelLoadStart();
	while ( EndLevelLoadStep( 0x7fffffff ) ) {
	}
	EndLevelLoadFinish();
}

/*
===================
idSoundCache::PrintMemInfo
===================
*/
void idSoundCache::PrintMemInfo( MemInfo_t *mi ) {
	int i, j, num = 0, total = 0;
	int *sortIndex;
	idFile *f;

	f = fileSystem->OpenFileWrite( mi->filebase + "_sounds.txt" );
	if ( !f ) {
		return;
	}

	// count
	for ( i = 0; i < listCache.Num(); i++, num++ ) {
		if ( !listCache[i] ) {
			break;
		}
	}

	// sort first
	sortIndex = new int[num];

	for ( i = 0; i < num; i++ ) {
		sortIndex[i] = i;
	}

	for ( i = 0; i < num - 1; i++ ) {
		for ( j = i + 1; j < num; j++ ) {
			if ( listCache[sortIndex[i]]->objectMemSize < listCache[sortIndex[j]]->objectMemSize ) {
				int temp = sortIndex[i];
				sortIndex[i] = sortIndex[j];
				sortIndex[j] = temp;
			}
		}
	}

	// print next
	for ( i = 0; i < num; i++ ) {
		idSoundSample *sample = listCache[sortIndex[i]];

		// this is strange
		if ( !sample ) {
			continue;
		}

		total += sample->objectMemSize;
		f->Printf( "%s %s\n", idStr::FormatNumber( sample->objectMemSize ).c_str(), sample->name.c_str() );
	}

	mi->soundAssetsTotal = total;

	f->Printf( "\nTotal sound bytes allocated: %s\n", idStr::FormatNumber( total ).c_str() );
	fileSystem->CloseFile( f );
	delete[] sortIndex;
}


/*
==========================================================================

idSoundSample

==========================================================================
*/

/*
===================
idSoundSample::idSoundSample
===================
*/
idSoundSample::idSoundSample() {
	memset( &objectInfo, 0, sizeof(waveformatex_t) );
	objectSize = 0;
	objectMemSize = 0;
	nonCacheData = NULL;
	nonCacheDataBorrowed = false;
	amplitudeData = NULL;
	amplitudeBuildFailed = false;
	amplitudeDecoder = NULL;
	amplitudeLength = 0;
	amplitudeDone = 0;
	amplitudeWanted = false;
	defaultSound = false;
	onDemand = false;
	purged = false;
	levelLoadReferenced = false;
}

/*
===================
idSoundSample::~idSoundSample
===================
*/
idSoundSample::~idSoundSample() {
	PurgeSoundSample();
}

/*
===================
idSoundSample::LengthInOutputSamples
===================
*/
int idSoundSample::LengthInOutputSamples( void ) const {
	/*
	   objectSize is in source samples; the caller wants the length in OUTPUT
	   samples (the mixer's clock domain).

	   The shifts below are the historical 11025/22050 -> 44100 expansions.
	   PCM assets are resampled to the output rate when they are loaded, so
	   they land in the final branch with nSamplesPerSec already equal to the
	   output rate. Ogg is deliberately left encoded at its authored rate and
	   resampled per block while streaming, so it needs scaling here - without
	   it a 44.1kHz Ogg reports its source length at 96kHz output and every
	   sound is treated as 2.18x shorter than it is, cutting playback short
	   and confusing the looping and completion checks.
	*/
	/*
	   The historical << 2 / << 1 branches were the 11025/22050 -> 44100
	   expansions, i.e. the general ratio below with the output rate fixed
	   at 44100 - at which they are exactly equal (44100/11025 == 4,
	   44100/22050 == 2). At 48kHz/96kHz output they under-reported the
	   length of every sub-44.1kHz Ogg (PCM never gets here mismatched: it
	   is resampled to the output rate at load), cutting looping and
	   completion checks short. One ratio covers every rate pair.
	*/
	if ( objectInfo.nSamplesPerSec != snd_SampleRate() ) {
		return (int)( ( (int64_t)objectSize * snd_SampleRate() ) / objectInfo.nSamplesPerSec );
	} else {
		return objectSize;
	}
}

/*
===================
idSoundSample::EnsureAmplitudeData

Build the per-512-output-samples min/max table that FindAmplitude's fast
path reads. Kept until purge, so material sound registers and screen shakes
do not decode through the CHANNEL's decoder: that fought the mixer for the
stream position, and on Ogg every position change is a vorbis seek plus
a resampler-history reset - two of them per frame while an actor talks,
which is a frame-rate collapse on weak hosts.

The table is built sequentially through a decoder of its own, and only as
far as it is asked for: a whole sample at once is some 10 ms for a light's
buzz, in the middle of a frame, where following a sound as it plays is a
small piece now and then. The sounds the level's lights follow are done
whole while it loads (idSoundShader::PrepareAmplitude), as those are
playing long before they are seen.

A failed build marks the sample and FindAmplitude falls back to the old
path rather than retrying every query.
===================
*/
void idSoundSample::EnsureAmplitudeData( int upTo ) {
	static const int CHUNK = 4096;		// a multiple of the table's 512
	float buf[CHUNK];

	if ( amplitudeBuildFailed || defaultSound || purged ) {
		return;
	}
	if ( amplitudeData == NULL ) {
		amplitudeLength = LengthInOutputSamples();
		if ( amplitudeLength <= 0 ) {
			amplitudeBuildFailed = true;
			return;
		}
		amplitudeData = (byte *)soundCacheAllocator.Alloc( ( amplitudeLength + 511 ) / 512 * 2 * sizeof( short ) );
		if ( amplitudeData == NULL ) {
			amplitudeBuildFailed = true;
			return;
		}
		amplitudeDone = 0;
	}
	upTo = Max( upTo, 0 );
	if ( amplitudeDone >= amplitudeLength || amplitudeDone > upTo ) {
		return;
	}
	if ( amplitudeDecoder == NULL ) {
		amplitudeDecoder = idSampleDecoder::Alloc();
		if ( amplitudeDecoder == NULL ) {
			soundCacheAllocator.Free( amplitudeData );
			amplitudeData = NULL;
			amplitudeBuildFailed = true;
			return;
		}
	}
	short *table = (short *)amplitudeData;
	while ( amplitudeDone < amplitudeLength && amplitudeDone <= upTo ) {
		const int want = Min( amplitudeLength - amplitudeDone, CHUNK );

		amplitudeDecoder->Decode( this, amplitudeDone, want, buf );
		for ( int i = 0; i < want; i += 512 ) {
			const int block = ( amplitudeDone + i ) / 512;
			const int span = Min( want - i, 512 );
			float mx = -32768.0f, mn = 32767.0f;
			for ( int k = 0; k < span; k++ ) {
				float v = buf[i + k];
				if ( v > mx ) mx = v;
				if ( v < mn ) mn = v;
			}
			table[block * 2 + 0] = (short)idMath::ClampFloat( -32768.0f, 32767.0f, mx );
			table[block * 2 + 1] = (short)idMath::ClampFloat( -32768.0f, 32767.0f, mn );
		}
		amplitudeDone += want;
	}
	if ( amplitudeDone >= amplitudeLength ) {
		idSampleDecoder::Free( amplitudeDecoder );
		amplitudeDecoder = NULL;
	}
}

/*
===================
idSoundSample::MakeDefault
===================
*/
void idSoundSample::MakeDefault( void ) {
	int		i;
	float	v;
	int		sample;

	memset( &objectInfo, 0, sizeof( objectInfo ) );

	objectInfo.nChannels = 1;
	objectInfo.wBitsPerSample = 16;
	objectInfo.nSamplesPerSec = snd_SampleRate();

	objectSize = MIXBUFFER_SAMPLES * 2;
	objectMemSize = objectSize * sizeof( short );

	nonCacheData = (byte *)soundCacheAllocator.Alloc( objectMemSize );

	short *ncd = (short *)nonCacheData;

	for ( i = 0; i < MIXBUFFER_SAMPLES; i ++ ) {
		v = sin( idMath::PI * 2 * i / 64 );
		sample = v * 0x4000;
		ncd[i*2+0] = sample;
		ncd[i*2+1] = sample;
	}

	defaultSound = true;
}

/*
===================
idSoundSample::GetNewTimeStamp
===================
*/
ID_TIME_T idSoundSample::GetNewTimeStamp( void ) const {
	ID_TIME_T timestamp;

	fileSystem->ReadFile( name, NULL, &timestamp );
	if ( timestamp == FILE_NOT_FOUND_TIMESTAMP ) {
		idStr oggName = name;
		oggName.SetFileExtension( ".ogg" );
		fileSystem->ReadFile( oggName, NULL, &timestamp );
	}
	return timestamp;
}

// Resample PCM sample data to 44.1kHz once, at load time, using the
// libretro-common integer sinc resampler. Doing it here on the whole,
// contiguous sample (rather than per-block in the mixer) means the sinc
// filter has correct context across the entire sample and the mixer's
// per-block path becomes a trivial 1:1 copy. The int16 sinc is documented
// as deterministic and bit-identical across compilers/architectures, so
// this stays byte-reproducible.

/*
===================
ResamplePCMToOutput

Resamples interleaved 16-bit PCM from srcRate to 44100 Hz. Returns a newly
soundCacheAllocator'd buffer and writes the output sample-count (per channel)
to *outFrames. Returns NULL on failure (caller keeps the native-rate data).
===================
*/
/*
   Pull-driven core: the resample loop consumes source frames from a
   callback instead of a flat buffer, so decode and resample can fuse -
   the caller's pull can be a memory walk (ResamplePCMToOutput below)
   or a live audio_transfer_read_s16 (LoadWAV_transfer), and the full
   decoded intermediate never needs to exist in the latter case. The
   bench's chunk-invariance oracle is what makes this safe: the sinc's
   sequential chunked output is bit-identical regardless of how the
   pull slices the stream, so fusing changes no output byte.
   pull returns frames written (interleaved at 'channels'), 0 at end,
   negative on error.
*/
typedef int (*rsPull_t)( void *ud, short *dst, int maxFrames );

static short *ResampleStreamToOutput( rsPull_t pull, void *ud, int srcFramesTotal,
		int channels, int srcRate, int *outFrames ) {
	if ( srcRate >= snd_SampleRate() || srcFramesTotal <= 0 ) {
		return NULL;	// nothing to do
	}

	double ratio = (double)snd_SampleRate() / (double)srcRate;

	#define RS_CHUNK 1024	/* input frames per feed */

	int outCap = (int)( srcFramesTotal * ratio ) + 64;
	short *result = (short *)soundCacheAllocator.Alloc( outCap * channels * sizeof( short ) );

	if ( !rsLoadTables ) {
		/* the vector kernels give the bits of the scalar one */
		rsLoadTables = sinc_resampler_int16_init_simd( 1.0, SINC_INT16_QUALITY_HIGHER, 0, (unsigned)cpu_features_get() );
	}
	void *re = rsLoadTables ? sinc_resampler_int16_sibling( rsLoadTables ) : NULL;
	if ( !re ) {
		soundCacheAllocator.Free( (byte *)result );
		return NULL;
	}

	static short pullBuf[RS_CHUNK * 2];
	static short chunkIn[RS_CHUNK * 2];
	static short chunkOut[RS_CHUNK * 8];	/* covers ratios up to ~4x (11025 -> 44100) */

	int producedFrames = 0;
	bool failed = false;
	for ( ;; ) {
		int n = pull( ud, pullBuf, RS_CHUNK );
		if ( n < 0 ) {
			failed = true;
			break;
		}
		if ( n == 0 ) {
			break;
		}

		struct resampler_data_int16 d;
		memset( &d, 0, sizeof( d ) );
		d.ratio = ratio;
		d.input_frames = n;
		d.data_out = chunkOut;
		if ( channels == 2 ) {
			d.data_in = pullBuf;
		} else {
			for ( int i = 0; i < n; i++ ) {
				chunkIn[i*2+0] = chunkIn[i*2+1] = pullBuf[i];
			}
			d.data_in = chunkIn;
		}
		sinc_resampler_int16_process( re, &d );

		int got = (int)d.output_frames;
		if ( producedFrames + got > outCap ) {
			failed = true;	/* cannot happen for sane ratios; fail closed */
			break;
		}
		if ( channels == 2 ) {
			memcpy( result + producedFrames * 2, chunkOut, got * 2 * sizeof( short ) );
		} else {
			for ( int i = 0; i < got; i++ ) {
				result[producedFrames + i] = chunkOut[i*2+0];
			}
		}
		producedFrames += got;
	}
	sinc_resampler_int16_free( re );

	if ( failed || producedFrames <= 0 ) {
		soundCacheAllocator.Free( (byte *)result );
		return NULL;
	}

	*outFrames = producedFrames;
	return result;
	#undef RS_CHUNK
}

/* memory pull for the flat-buffer callers (the idWaveFile fallback path) */
typedef struct rsMemPull_s {
	const short *src;
	int pos;
	int total;
	int channels;
} rsMemPull_t;

static int RsMemPull( void *ud, short *dst, int maxFrames ) {
	rsMemPull_t *m = (rsMemPull_t *)ud;
	int n = m->total - m->pos;
	if ( n <= 0 ) {
		return 0;
	}
	if ( n > maxFrames ) {
		n = maxFrames;
	}
	memcpy( dst, m->src + m->pos * m->channels, n * m->channels * sizeof( short ) );
	m->pos += n;
	return n;
}

static short *ResamplePCMToOutput( const short *src, int srcFrames, int channels, int srcRate, int *outFrames ) {
	rsMemPull_t m;
	m.src = src;
	m.pos = 0;
	m.total = srcFrames;
	m.channels = channels;
	return ResampleStreamToOutput( RsMemPull, &m, srcFrames, channels, srcRate, outFrames );
}

// Load a WAV via libretro-common audio_transfer instead of idWaveFile. Reads
// the whole file, decodes straight to int16 with audio_transfer_read_s16
// (the cache is int16, so this is the no-round-trip target format), and
// fills *info + *outData (soundCacheAllocator'd) + *outBytes. Returns true on
// success; falls back to idWaveFile otherwise.

static bool LoadWAV_transfer( const char *name, waveformatex_t *info, byte **outData, int *outBytes, int *outSamples ) {
	void *fileBuf = NULL;
	int fileLen = fileSystem->ReadFile( name, &fileBuf, NULL );
	if ( fileLen <= 0 || fileBuf == NULL ) {
		if ( fileBuf ) {
			fileSystem->FreeFile( fileBuf );
		}
		return false;
	}

	void *at = audio_transfer_new( AUDIO_TYPE_WAV );
	if ( !at ) {
		fileSystem->FreeFile( fileBuf );
		return false;
	}

	audio_transfer_set_buffer_ptr( at, AUDIO_TYPE_WAV, fileBuf, (size_t)fileLen );

	if ( !audio_transfer_start( at, AUDIO_TYPE_WAV ) || !audio_transfer_is_valid( at, AUDIO_TYPE_WAV ) ) {
		audio_transfer_free( at, AUDIO_TYPE_WAV );
		fileSystem->FreeFile( fileBuf );
		return false;
	}

	unsigned channels = 0, rate = 0;
	uint64_t totalFrames = 0;
	if ( !audio_transfer_info( at, AUDIO_TYPE_WAV, &channels, &rate, &totalFrames )
			|| channels < 1 || channels > 2 || totalFrames == 0 ) {
		audio_transfer_free( at, AUDIO_TYPE_WAV );
		fileSystem->FreeFile( fileBuf );
		return false;
	}

	int totalSamples = (int)( totalFrames * channels );
	short *pcm = NULL;
	unsigned outRate = rate;

	if ( rate < (unsigned)snd_SampleRate() ) {
		/*
		   Sub-output-rate WAV: fuse decode and resample. The pull hands
		   read_s16 chunks straight to the sinc, so the full decoded
		   intermediate never exists - load peak is the compressed file
		   plus the final output-rate buffer. Output bytes are identical
		   to the old decode-all-then-resample pipeline by the
		   chunk-invariance oracle.
		*/
		struct atPull_s { void *at; unsigned ch; bool done; } ap = { at, channels, false };
		struct local {
			static int Pull( void *ud, short *dst, int maxFrames ) {
				struct atPull_s *p = (struct atPull_s *)ud;
				if ( p->done ) {
					return 0;
				}
				size_t got = 0;
				int ret = audio_transfer_read_s16( p->at, AUDIO_TYPE_WAV, dst, (size_t)maxFrames, &got );
				if ( ret == AUDIO_PROCESS_END || ret == AUDIO_PROCESS_ERROR_END || got == 0 ) {
					p->done = true;
				}
				if ( ret == AUDIO_PROCESS_ERROR && got == 0 ) {
					return -1;
				}
				return (int)got;
			}
		};
		int outFrames = 0;
		pcm = ResampleStreamToOutput( local::Pull, &ap, (int)totalFrames, (int)channels, (int)rate, &outFrames );
		if ( pcm != NULL ) {
			totalSamples = outFrames * (int)channels;
			outRate = (unsigned)snd_SampleRate();
		} else {
			/*
			   The fused path consumed an unknown amount of the stream;
			   the plain-decode fallback below must start from frame 0
			   or it reads a partially-drained transfer. If the rewind
			   fails, fail the whole loader - the caller falls back to
			   idWaveFile, which reopens the file itself.
			*/
			if ( !audio_transfer_seek( at, AUDIO_TYPE_WAV, 0 ) ) {
				audio_transfer_free( at, AUDIO_TYPE_WAV );
				fileSystem->FreeFile( fileBuf );
				return false;
			}
		}
	}

	if ( pcm == NULL ) {
		/* at output rate already, or the fused path declined: plain decode */
		pcm = (short *)soundCacheAllocator.Alloc( totalSamples * sizeof( short ) );

		// pull the whole stream out in bounded chunks (read_s16 is the
		// caller-paced analogue of image_transfer_process; here we drain it
		// to completion at load time). frames are per-channel.
		size_t framesLeft = (size_t)totalFrames;
		short *dst = pcm;
		while ( framesLeft > 0 ) {
			size_t got = 0;
			int ret = audio_transfer_read_s16( at, AUDIO_TYPE_WAV, dst, framesLeft, &got );
			if ( got > 0 ) {
				dst += got * channels;
				framesLeft -= ( got <= framesLeft ) ? got : framesLeft;
			}
			if ( ret == AUDIO_PROCESS_END || ret == AUDIO_PROCESS_ERROR || ret == AUDIO_PROCESS_ERROR_END || got == 0 ) {
				break;
			}
		}
	}

	audio_transfer_free( at, AUDIO_TYPE_WAV );
	fileSystem->FreeFile( fileBuf );

	// fill the format info the way idWaveFile::Open would have
	memset( info, 0, sizeof( *info ) );
	info->wFormatTag = WAVE_FORMAT_TAG_PCM;
	info->nChannels = (word)channels;
	info->nSamplesPerSec = outRate;
	info->wBitsPerSample = 16;
	info->nBlockAlign = (word)( channels * sizeof( short ) );
	info->nAvgBytesPerSec = outRate * channels * sizeof( short );

	*outData = (byte *)pcm;
	*outBytes = totalSamples * sizeof( short );
	*outSamples = totalSamples;
	return true;
}

/*
===================
idSoundSample::Load

Loads based on name, possibly doing a MakeDefault if necessary
===================
*/
void idSoundSample::Load( void ) {
	defaultSound = false;
	purged = false;

	timestamp = GetNewTimeStamp();

	if ( timestamp == FILE_NOT_FOUND_TIMESTAMP ) {
		common->Warning( "Couldn't load sound '%s' using default", name.c_str() );
		MakeDefault();
		return;
	}

	// load it
	idWaveFile	fh;
	waveformatex_t info;

	// audio_transfer WAV path: decode straight to int16 into the cache. Only
	// for .wav (OGG stays on the streaming idWaveFile/decoder path). If it
	// fails for any reason we fall through to the built-in loader below.
	idStr ext;
	idStr( name ).ExtractFileExtension( ext );
	if ( ext.Icmp( "wav" ) == 0 ) {
		byte *atData = NULL;
		int atBytes = 0, atSamples = 0;
		if ( LoadWAV_transfer( name, &info, &atData, &atBytes, &atSamples ) ) {
			if ( info.nChannels == 1 || info.nChannels == 2 ) {
				objectInfo = info;
				objectSize = atSamples;
				objectMemSize = atBytes;
				nonCacheData = atData;
				goto haveData;
			}
			// unusable channel count: drop it and fall back
			soundCacheAllocator.Free( atData );
		}
	}

	if ( fh.Open( name, &info ) == -1 ) {
		common->Warning( "Couldn't load sound '%s' using default", name.c_str() );
		MakeDefault();
		return;
	}

	if ( info.nChannels != 1 && info.nChannels != 2 ) {
		common->Warning( "idSoundSample: %s has %i channels, using default", name.c_str(), info.nChannels );
		fh.Close();
		MakeDefault();
		return;
	}

	if ( info.wBitsPerSample != 16 ) {
		common->Warning( "idSoundSample: %s is %dbits, expected 16bits using default", name.c_str(), info.wBitsPerSample );
		fh.Close();
		MakeDefault();
		return;
	}

	if ( info.nSamplesPerSec != 44100 && info.nSamplesPerSec != 22050 && info.nSamplesPerSec != 11025 ) {
		common->Warning( "idSoundCache: %s is %dHz, expected 11025, 22050 or 44100 Hz. Using default", name.c_str(), info.nSamplesPerSec );
		fh.Close();
		MakeDefault();
		return;
	}

	objectInfo = info;
	objectSize = fh.GetOutputSize();
	objectMemSize = fh.GetMemorySize();

	/*
	   OGG stays encoded in memory and streams at mix time, so for OGGs
	   nonCacheData is just the file's bytes - and pk4s store
	   already-compressed audio uncompressed, so on a mapped pak those
	   bytes already sit at a stable address for the pak's lifetime.
	   Borrow instead of copying: the resident music/ambience share of
	   the sound cache drops to zero on mapped platforms. PCM keeps the
	   copying path (it gets decoded/resampled in place downstream),
	   and any borrow shorter or longer than what idWaveFile reports
	   falls back rather than guessing.
	*/
	nonCacheDataBorrowed = false;
	if ( objectInfo.wFormatTag == WAVE_FORMAT_TAG_OGG ) {
		int viewLen = 0;
		const void *view = fileSystem->GetFileView( name, &viewLen );
		if ( view != NULL && viewLen == objectMemSize ) {
			nonCacheData = (byte *)view;
			nonCacheDataBorrowed = true;
		} else if ( view != NULL ) {
			fileSystem->ReleaseFileView( view );
		}
	}
	if ( !nonCacheDataBorrowed ) {
		nonCacheData = (byte *)soundCacheAllocator.Alloc( objectMemSize );
		fh.Read( nonCacheData, objectMemSize, NULL );
	}

	// note: the old OpenAL "hardware buffer" upload used to happen here; the
	// libretro core mixes everything in software from nonCacheData

haveData:
	// Optionally resample sub-44kHz PCM up to 44.1kHz once, here, with a sinc
	// filter - so the mixer never has to upsample per-block. OGG is left
	// alone (it stays encoded and streams; resampling it here would force a
	// full decode into memory). objectInfo.wFormatTag is PCM for .wav.
	if ( objectInfo.wFormatTag == WAVE_FORMAT_TAG_PCM
			&& objectInfo.nSamplesPerSec < snd_SampleRate()
			&& objectSize > 0 ) {
		int srcFrames = objectSize / objectInfo.nChannels;
		int outFrames = 0;
		short *resampled = ResamplePCMToOutput( (const short *)nonCacheData, srcFrames,
				objectInfo.nChannels, objectInfo.nSamplesPerSec, &outFrames );
		if ( resampled != NULL ) {
			// PCM only reaches here, never a borrow, but keep the
			// invariant explicit
			soundCacheAllocator.Free( nonCacheData );
			nonCacheData = (byte *)resampled;
			objectSize = outFrames * objectInfo.nChannels;
			objectMemSize = objectSize * sizeof( short );
			objectInfo.nSamplesPerSec = snd_SampleRate();
			objectInfo.nAvgBytesPerSec = snd_SampleRate() * objectInfo.nChannels * sizeof( short );
		}
	}

	fh.Close();
}

/*
===================
idSoundSample::PurgeSoundSample
===================
*/
void idSoundSample::PurgeSoundSample() {
	purged = true;

	if ( amplitudeDecoder ) {
		idSampleDecoder::Free( amplitudeDecoder );
		amplitudeDecoder = NULL;
	}
	if ( amplitudeData ) {
		soundCacheAllocator.Free( amplitudeData );
		amplitudeData = NULL;
	}
	amplitudeBuildFailed = false;

	if ( nonCacheData ) {
		if ( nonCacheDataBorrowed ) {
			fileSystem->ReleaseFileView( nonCacheData );
			nonCacheDataBorrowed = false;
		} else {
			soundCacheAllocator.Free( nonCacheData );
		}
		nonCacheData = NULL;
	}
}

/*
===================
idSoundSample::Reload
===================
*/
void idSoundSample::Reload( bool force ) {
	if ( !force ) {
		ID_TIME_T newTimestamp;

		// check the timestamp
		newTimestamp = GetNewTimeStamp();

		if ( newTimestamp == FILE_NOT_FOUND_TIMESTAMP ) {
			if ( !defaultSound ) {
				common->Warning( "Couldn't load sound '%s' using default", name.c_str() );
				MakeDefault();
			}
			return;
		}
		if ( newTimestamp == timestamp ) {
			return;	// don't need to reload it
		}
	}

	common->Printf( "reloading %s\n", name.c_str() );
	PurgeSoundSample();
	Load();
}

/*
===================
idSoundSample::FetchFromCache

Returns true on success.
===================
*/
bool idSoundSample::FetchFromCache( int offset, const byte **output, int *position, int *size, const bool allowIO ) {
	offset &= 0xfffffffe;

	if ( objectSize == 0 || offset < 0 || offset > objectSize * (int)sizeof( short ) || !nonCacheData ) {
		return false;
	}

	if ( output ) {
		*output = nonCacheData + offset;
	}
	if ( position ) {
		*position = 0;
	}
	if ( size ) {
		*size = objectSize * sizeof( short ) - offset;
		if ( *size > SCACHE_SIZE ) {
			*size = SCACHE_SIZE;
		}
	}
	return true;
}
