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
#include <audio/audio_resampler.h>
#include <audio/sinc_resampler_int16.h>
#include <features/features_cpu.h>

#include "sound/snd_local.h"
#include "sound/wav_job.h"
#include "sound/ogg_job.h"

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
	levelLoadStarted = 0;
	levelLoops.SetGranularity( 64 );
	levelLoopCursor = 0;
	levelLoopStarted = 0;
	levelLoopsFound = false;
	amplitudeCursor = 0;
}

/*
   The filter tables are most of what a resampler costs to make, more than the
   resampling of many a sample does, and are the same for all: this one is kept
   for its tables, and the one for each sample is a sibling of it.
*/
static void *rsLoadTables;

// jobs for the work pool that were given up while a thread was at them
static wavjob_t *orphanLoads;
static oggjob_t *orphanLoops;

/*
===================
FreeLoopJob

With the file, if the sample left it that
===================
*/
static void FreeLoopJob( oggjob_t *job ) {
	if ( job->held && job->heldBorrowed ) {
		fileSystem->ReleaseFileView( job->held );
	} else if ( job->held ) {
		soundCacheAllocator.Free( (byte *)job->held );
	}
	if ( job->resampler ) {
		sinc_resampler.free( job->resampler );
	}
	free( job->pcm );
	free( job->amplitude );
	free( job );
}

/*
===================
ReapLoads

Frees those whose thread is done.
===================
*/
static void ReapLoads( void ) {
	wavjob_t **link = &orphanLoads;

	while ( *link ) {
		wavjob_t *job = *link;
		if ( workjob_state( &job->work ) != WORKJOB_OUT ) {
			*link = job->next;
			free( job->data.pcm );
			free( job );
		} else {
			link = &job->next;
		}
	}

	oggjob_t **loop = &orphanLoops;

	while ( *loop ) {
		oggjob_t *job = *loop;
		if ( workjob_state( &job->work ) != WORKJOB_OUT ) {
			*loop = job->next;
			FreeLoopJob( job );
		} else {
			loop = &job->next;
		}
	}
}

/*
===================
idSoundCache::~idSoundCache()
===================
*/
idSoundCache::~idSoundCache() {
	workpool_stop();
	listCache.DeleteContents( true );
	ReapLoads();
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
	Mem_EngineScope();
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

		sample->DropLoad();		// of a load that was dropped part way
		if ( sample->loopJob ) {
			sample->PurgeSoundSample();
		}
		sample->loopWanted = false;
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
	levelLoadStarted = 0;
	levelLoops.SetNum( 0, false );
	levelLoopCursor = 0;
	levelLoopStarted = 0;
	levelLoopsFound = false;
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

	// the work pool gets to work on them before their turn comes
	StartLoads();

	common->Printf( "%5ik referenced\n", useCount / 1024 );
	common->Printf( "%5ik purged\n", purgeCount / 1024 );
}

// what a sample counts for of EndLevelLoadStep's budget, in microseconds of
// some computer: so much each and one for so many bytes read, or samples
// decoded for their amplitudes
static const int SAMPLE_LOAD_COST = 300;
static const int SAMPLE_LOAD_RATE = 100;
static const int AMPLITUDE_RATE = 100;
static const int LOOP_RATE = 200;

// what a level's loops may take when they are decoded, the shortest first
#if defined(VITA) || defined(__vita__)
static const int LOOP_MEMORY = 8 << 20;
#else
static const int LOOP_MEMORY = 48 << 20;
#endif

/*
====================
idSoundCache::StartLoads

Keeps the work pool some samples ahead of the one to be loaded next.
====================
*/
void idSoundCache::StartLoads() {
	static const int LOADS_AHEAD = 48;

	ReapLoads();
	if ( !workpool_threads() ) {
		return;
	}
	levelLoadStarted = Max( levelLoadStarted, levelLoadCursor );
	while ( levelLoadStarted < levelLoadPending.Num() && levelLoadStarted < levelLoadCursor + LOADS_AHEAD ) {
		levelLoadPending[ levelLoadStarted++ ]->StartLoad();
	}
}

/*
====================
idSoundCache::LoadPending

Loads a sample StartLoads() has been at. While a thread is at it this one
does others of those to come, and it never waits: with none left to do it
loads the sample a second time.
====================
*/
void idSoundCache::LoadPending( idSoundSample *sample ) {
	Mem_EngineScope();
	int ahead = levelLoadCursor;

	while ( !sample->FinishLoad( false ) ) {
		bool idle = true;
		while ( idle && ahead < levelLoadStarted ) {
			wavjob_t *job = levelLoadPending[ ahead++ ]->loadJob;
			if ( job && workpool_take( &job->work ) ) {
				wavjob_run( &job->work, 0 );
				idle = false;
			}
		}
		if ( idle ) {
			sample->FinishLoad( true );
			return;
		}
	}
}

/*
====================
idSoundCache::FindLoops

The sounds of the level that are gone round and round, which are few and have
most of the decoding there is to do while it is played. They are decoded here
once, all of them before the level starts, so that how one sounds does not
depend on when that was, and there is no decoder of it for a savestate to keep.
====================
*/
static int LoopSort( idSoundSample * const *a, idSoundSample * const *b ) {
	const int d = ( *a )->LengthInOutputSamples() - ( *b )->LengthInOutputSamples();
	return d ? d : idStr::Cmp( ( *a )->name, ( *b )->name );
}

void idSoundCache::FindLoops() {
	const int limit = idSoundSystemLocal::s_decompressionLimit.GetInteger();
	const int num = declManager->GetNumDecls( DECL_SOUND );
	int bytes = 0;

	levelLoopsFound = true;
	if ( limit <= 0 ) {
		return;
	}
	// what entities have was marked as they were spawned (PrepareLoop)
	for ( int i = 0; i < num; i++ ) {
		const idSoundShader *shader = declManager->SoundByIndex( i, false );
		if ( shader && shader->GetState() != DS_UNPARSED ) {
			shader->PrepareLoop( 0 );
		}
	}
	for ( int i = 0; i < listCache.Num(); i++ ) {
		idSoundSample *sample = listCache[ i ];
		if ( sample && sample->loopWanted && sample->levelLoadReferenced && !sample->purged && !sample->defaultSound
				&& sample->nonCacheData && sample->objectInfo.wFormatTag == WAVE_FORMAT_TAG_OGG
				&& (int)sample->objectInfo.nSamplesPerSec <= snd_SampleRate()
				&& sample->LengthInOutputSamples() / sample->objectInfo.nChannels <= limit * snd_SampleRate() ) {
			levelLoops.Append( sample );
		}
	}
	levelLoops.Sort( LoopSort );
	for ( int i = 0; i < levelLoops.Num(); i++ ) {
		bytes += levelLoops[ i ]->LengthInOutputSamples() * (int)sizeof( short );
		if ( bytes > LOOP_MEMORY ) {
			levelLoops.SetNum( i, false );
		}
	}
}

/*
====================
idSoundCache::StartLoops
====================
*/
void idSoundCache::StartLoops() {
	static const int LOOPS_AHEAD = 12;

	ReapLoads();
	levelLoopStarted = Max( levelLoopStarted, levelLoopCursor );
	while ( levelLoopStarted < levelLoops.Num() && levelLoopStarted < levelLoopCursor + LOOPS_AHEAD ) {
		levelLoops[ levelLoopStarted++ ]->StartLoop();
	}
}

/*
====================
idSoundCache::LoadLoop

As LoadPending. A loop that is not done with none left to do is done here too.
====================
*/
void idSoundCache::LoadLoop( idSoundSample *sample ) {
	Mem_EngineScope();
	int ahead = levelLoopCursor;

	while ( !sample->FinishLoop( false ) ) {
		bool idle = true;
		while ( idle && ahead < levelLoopStarted ) {
			oggjob_t *job = levelLoops[ ahead++ ]->loopJob;
			if ( job && workpool_take( &job->work ) ) {
				oggjob_run( &job->work, 0 );
				idle = false;
			}
		}
		if ( idle ) {
			sample->FinishLoop( true );
			return;
		}
	}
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
bool idSoundCache::EndLevelLoadStep( int &budget ) {

	while ( levelLoadCursor < levelLoadPending.Num() && budget > 0 ) {
		StartLoads();

		idSoundSample *sample = levelLoadPending[ levelLoadCursor ];
		levelLoadCursor++;

		// re-check: a sample can get loaded on demand (played) between frames
		if ( sample && sample->purged ) {
			int read = fileSystem->GetReadCount();
			LoadPending( sample );
			budget -= SAMPLE_LOAD_COST + ( fileSystem->GetReadCount() - read ) / SAMPLE_LOAD_RATE;
		} else if ( sample ) {
			sample->DropLoad();
		}

		if ( ( levelLoadCursor & 15 ) == 0 ) {
			session->PacifierUpdate();
		}
	}

	if ( levelLoadCursor < levelLoadPending.Num() ) {
		return true;	// more remain
	}

	if ( !levelLoopsFound ) {
		FindLoops();
	}
	while ( levelLoopCursor < levelLoops.Num() ) {
		if ( budget <= 0 ) {
			return true;
		}
		StartLoops();
		idSoundSample *sample = levelLoops[ levelLoopCursor++ ];
		LoadLoop( sample );
		budget -= SAMPLE_LOAD_COST + sample->objectSize / LOOP_RATE;
	}

	// the amplitudes of what the level's lights follow; each is a decode of
	// the whole sample
	for ( ; amplitudeCursor < listCache.Num(); amplitudeCursor++ ) {
		idSoundSample *sample = listCache[ amplitudeCursor ];
		if ( !sample || !sample->amplitudeWanted || sample->purged ) {
			continue;
		}
		if ( budget <= 0 ) {
			return true;
		}
		sample->amplitudeWanted = false;
		sample->EnsureAmplitudeData( 0x7fffffff );
		budget -= SAMPLE_LOAD_COST + sample->objectSize / AMPLITUDE_RATE;
	}

	levelLoadPending.SetNum( 0, false );
	levelLoadCursor = 0;
	levelLoadStarted = 0;
	levelLoops.SetNum( 0, false );
	levelLoopCursor = 0;
	levelLoopStarted = 0;
	return false;
}

/*
====================
idSoundCache::EndLevelLoadFinish
====================
*/
void idSoundCache::EndLevelLoadFinish() {
	// the sounds that are converted as they play: have what that takes ready
	int lastRate = 0;
	for ( int i = 0; i < listCache.Num(); i++ ) {
		const idSoundSample *sample = listCache[ i ];
		if ( sample && !sample->purged && sample->objectInfo.wFormatTag == WAVE_FORMAT_TAG_OGG
				&& (int)sample->objectInfo.nSamplesPerSec != snd_SampleRate()
				&& (int)sample->objectInfo.nSamplesPerSec != lastRate ) {
			lastRate = sample->objectInfo.nSamplesPerSec;
			idSampleDecoder::PrepareRate( lastRate );
		}
	}
	idSampleDecoder::PrepareStreams( listCache );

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
	Mem_EngineScope();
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
	int budget;
	do {
		budget = 0x7fffffff;
	} while ( EndLevelLoadStep( budget ) );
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
	loopWanted = false;
	loopJob = NULL;
	defaultSound = false;
	onDemand = false;
	purged = false;
	loadJob = NULL;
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
	Mem_EngineScope();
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
		amplitudeDecoder = idSampleDecoder::Alloc( false );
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
	Mem_EngineScope();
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
LoadTables

The resampler whose tables all the resampling at load time shares.
===================
*/
static void *LoadTables( void ) {
	if ( !rsLoadTables ) {
		// the vector kernels give the bits of the scalar one
		rsLoadTables = sinc_resampler_int16_init_simd( 1.0, SINC_INT16_QUALITY_HIGHER, 0, (unsigned)cpu_features_get() );
	}
	return rsLoadTables;
}

/*
===================
ResamplePCMToOutput

Resamples interleaved 16-bit PCM from srcRate to the output's rate, for what
idWaveFile loaded. Returns a new soundCacheAllocator'd buffer and writes the
output sample-count (per channel) to *outFrames. Returns NULL on failure
(caller keeps the native-rate data).
===================
*/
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

static byte *CacheCopy( const short *pcm, int samples ) {
	byte *data = (byte *)soundCacheAllocator.Alloc( samples * sizeof( short ) );
	memcpy( data, pcm, samples * sizeof( short ) );
	return data;
}

static short *ResamplePCMToOutput( const short *src, int srcFrames, int channels, int srcRate, int *outFrames ) {
	rsMemPull_t m;
	m.src = src;
	m.pos = 0;
	m.total = srcFrames;
	m.channels = channels;
	short *pcm = wav_resample( LoadTables(), RsMemPull, &m, srcFrames, channels, srcRate, snd_SampleRate(), outFrames );
	if ( pcm == NULL ) {
		return NULL;
	}
	short *result = (short *)CacheCopy( pcm, *outFrames * channels );
	free( pcm );
	return result;
}

/*
===================
idSoundSample::TakeWAV

Makes the sample of what wav_decode made of its file, which is freed.
===================
*/
void idSoundSample::TakeWAV( wavdata_t &wav ) {
	// fill the format info the way idWaveFile::Open would have
	memset( &objectInfo, 0, sizeof( objectInfo ) );
	objectInfo.wFormatTag = WAVE_FORMAT_TAG_PCM;
	objectInfo.nChannels = (word)wav.channels;
	objectInfo.nSamplesPerSec = wav.rate;
	objectInfo.wBitsPerSample = 16;
	objectInfo.nBlockAlign = (word)( wav.channels * sizeof( short ) );
	objectInfo.nAvgBytesPerSec = wav.rate * wav.channels * sizeof( short );
	objectSize = wav.samples;
	objectMemSize = wav.samples * sizeof( short );
	nonCacheData = CacheCopy( wav.pcm, wav.samples );
	free( wav.pcm );
	wav.pcm = NULL;
}

/*
===================
idSoundSample::LoadWAV

Loads a WAV file, straight to int16 at the output's rate. False if it is none
of the plain ones; idWaveFile has a go at it then.
===================
*/
bool idSoundSample::LoadWAV( void ) {
	Mem_EngineScope();
	void *fileBuf = NULL;
	int fileLen = fileSystem->ReadFile( name, &fileBuf, NULL );
	wavdata_t wav;

	bool ok = fileLen > 0 && fileBuf != NULL && wav_decode( fileBuf, fileLen, LoadTables(), snd_SampleRate(), &wav );
	if ( fileBuf ) {
		fileSystem->FreeFile( fileBuf );
	}
	if ( ok ) {
		TakeWAV( wav );
	}
	return ok;
}

/*
===================
idSoundSample::StartLoad

Has the work pool do the most of loading a WAV file that is in a pak.
===================
*/
void idSoundSample::StartLoad( void ) {
	Mem_EngineScope();
	struct rzip_s *pak;
	int index;
	int len = name.Length();

	if ( loadJob || !purged || len < 5 || idStr::Icmp( name.c_str() + len - 4, ".wav" )
			|| fileSystem->LocatePakFile( name, &pak, &index ) != 1 ) {
		return;
	}
	wavjob_t *job = (wavjob_t *)calloc( 1, sizeof( *job ) );
	if ( !job ) {
		return;
	}
	job->work.run = wavjob_run;
	job->zip = pak;
	job->index = index;
	job->tables = LoadTables();
	job->outRate = snd_SampleRate();
	if ( !workpool_submit( &job->work ) ) {
		free( job );
		return;
	}
	loadJob = job;
}

/*
===================
idSoundSample::FinishLoad

Load() for a sample StartLoad() was called for. The job is done here if no
thread has begun it. If one is at it this returns false, unless it is to be
finished whatever it takes: then the sample is loaded here all the same, and
the job left to run out.
===================
*/
bool idSoundSample::FinishLoad( bool must ) {
	Mem_EngineScope();
	wavjob_t *job = loadJob;

	if ( job && workjob_state( &job->work ) == WORKJOB_OUT ) {
		if ( workpool_take( &job->work ) ) {
			wavjob_run( &job->work, 0 );
		} else if ( !must ) {
			return false;
		}
	}
	int state = job ? workjob_state( &job->work ) : WORKJOB_DROPPED;
	if ( purged && ( state == WORKJOB_IDLE || state == WORKJOB_DONE ) && job->ok ) {
		defaultSound = false;
		purged = false;
		timestamp = 0;		// a pak's files have none
		fileSystem->AddToReadCount( (int)rzip_entry_at( job->zip, job->index )->uncompressedSize );
		TakeWAV( job->data );
	}
	DropLoad();
	if ( purged ) {
		Load();
	}
	return true;
}

/*
===================
idSoundSample::DropLoad

Lets go of the job, wherever it is.
===================
*/
void idSoundSample::DropLoad( void ) {
	Mem_EngineScope();
	wavjob_t *job = loadJob;

	loadJob = NULL;
	if ( !job ) {
		return;
	}
	if ( workjob_state( &job->work ) == WORKJOB_OUT && !workpool_take( &job->work ) ) {
		retro_atomic_store_release_int( &job->work.cancel, 1 );
		job->next = orphanLoads;
		orphanLoads = job;
		return;
	}
	free( job->data.pcm );
	free( job );
}

/*
===================
idSoundSample::NewLoopJob
===================
*/
struct oggjob_s *idSoundSample::NewLoopJob( void ) const {
	const int rate = objectInfo.nSamplesPerSec;
	oggjob_t *job;

	if ( purged || !nonCacheData || objectInfo.wFormatTag != WAVE_FORMAT_TAG_OGG ) {
		return NULL;
	}
	job = (oggjob_t *)calloc( 1, sizeof( *job ) );
	if ( !job ) {
		return NULL;
	}
	if ( rate != snd_SampleRate() ) {
		job->resampler = idSampleDecoder::AllocResampler( rate );
		if ( !job->resampler ) {
			free( job );
			return NULL;
		}
	}
	job->work.run = oggjob_run;
	job->file = nonCacheData;
	job->len = objectMemSize;
	job->ratio = (double)snd_SampleRate() / (double)rate;
	job->channels = objectInfo.nChannels;
	job->samples = LengthInOutputSamples();
	return job;
}

/*
===================
idSoundSample::StartLoop

Has the work pool decode it whole; with no pool FinishLoop() does.
===================
*/
void idSoundSample::StartLoop( void ) {
	Mem_EngineScope();
	if ( !loopJob ) {
		loopJob = NewLoopJob();
		if ( loopJob ) {
			workpool_submit( &loopJob->work );
		}
	}
}

/*
===================
idSoundSample::FinishLoop

False if a thread is at it still, unless it is to be finished whatever it
takes: then it is done here all the same. If it fails the sample is left as
it was, and is decoded as it plays.
===================
*/
bool idSoundSample::FinishLoop( bool must ) {
	Mem_EngineScope();
	oggjob_t *job;

	StartLoop();
	job = loopJob;
	if ( !job ) {
		return true;
	}
	if ( workjob_state( &job->work ) == WORKJOB_OUT && !workpool_take( &job->work ) ) {
		if ( !must ) {
			return false;
		}
		job = NewLoopJob();
		if ( job ) {
			oggjob_run( &job->work, 0 );
		}
		DropLoop();		// which has the file from here on
		if ( !job || !job->pcm ) {
			if ( job ) {
				FreeLoopJob( job );
			}
			PurgeSoundSample();
			Load();
			return true;
		}
	} else if ( !job->ran ) {
		oggjob_run( &job->work, 0 );
	}
	loopJob = NULL;

	if ( job->pcm ) {
		if ( amplitudeDecoder ) {
			idSampleDecoder::Free( amplitudeDecoder );
			amplitudeDecoder = NULL;
		}
		if ( amplitudeData ) {
			soundCacheAllocator.Free( amplitudeData );
		}
		amplitudeData = CacheCopy( job->amplitude, ( job->samples + OGGJOB_AMPLITUDE_SPAN - 1 ) / OGGJOB_AMPLITUDE_SPAN * 2 );
		amplitudeLength = job->samples;
		amplitudeDone = job->samples;
		amplitudeBuildFailed = false;

		FreeData();
		nonCacheData = CacheCopy( job->pcm, job->samples );
		objectSize = job->samples;
		objectMemSize = objectSize * sizeof( short );
		objectInfo.wFormatTag = WAVE_FORMAT_TAG_PCM;
		objectInfo.nSamplesPerSec = snd_SampleRate();
		objectInfo.wBitsPerSample = 16;
		objectInfo.nBlockAlign = (word)( objectInfo.nChannels * sizeof( short ) );
		objectInfo.nAvgBytesPerSec = snd_SampleRate() * objectInfo.nBlockAlign;
	}
	FreeLoopJob( job );
	return true;
}

/*
===================
idSoundSample::DropLoop

Lets go of the job. One a thread is at reads the file still, so the file goes
with it, and the sample has none: it is for the caller to purge it.
===================
*/
void idSoundSample::DropLoop( void ) {
	Mem_EngineScope();
	oggjob_t *job = loopJob;

	loopJob = NULL;
	if ( !job ) {
		return;
	}
	if ( workjob_state( &job->work ) == WORKJOB_OUT && !workpool_take( &job->work ) ) {
		retro_atomic_store_release_int( &job->work.cancel, 1 );
		job->held = nonCacheData;
		job->heldBorrowed = nonCacheDataBorrowed;
		nonCacheData = NULL;
		nonCacheDataBorrowed = false;
		job->next = orphanLoops;
		orphanLoops = job;
		return;
	}
	FreeLoopJob( job );
}

/*
===================
idSoundSample::FreeData
===================
*/
void idSoundSample::FreeData( void ) {
	Mem_EngineScope();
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
idSoundSample::Load

Loads based on name, possibly doing a MakeDefault if necessary
===================
*/
void idSoundSample::Load( void ) {
	Mem_EngineScope();
	DropLoad();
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
		if ( LoadWAV() ) {
			return;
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
	Mem_EngineScope();
	DropLoad();
	DropLoop();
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

	FreeData();
}

/*
===================
idSoundSample::Reload
===================
*/
void idSoundSample::Reload( bool force ) {
	Mem_EngineScope();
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
