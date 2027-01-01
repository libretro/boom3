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

#ifdef MSB_FIRST
  #define STB_VORBIS_BIG_ENDIAN
#endif

#include "sys/platform.h"
#include "framework/FileSystem.h"

// libretro-common audio_transfer: WAV/OGG decode (rwav/rvorbis).
#include <formats/audio.h>
#include <audio/audio_resampler.h>
#include <features/features_cpu.h>

#include "sound/snd_local.h"

/*
===================================================================================

  Thread safe decoder memory allocator.

  Each OggVorbis decoder consumes about 150kB of memory.

===================================================================================
*/

idDynamicBlockAlloc<byte, 1<<20, 128>		decoderMemoryAllocator;

const int MIN_OGGVORBIS_MEMORY				= 768 * 1024;

/*
===================================================================================

  OggVorbis file loading/decoding.

===================================================================================
*/

/*
   Ogg decoders that are done with their sample. Setting one up is most of
   what opening a sample costs, 0.3 ms and more, and audio_transfer_start()
   on a decoder that was used before keeps that where the next sample was
   encoded with the same settings. A game has a few kinds of those (Quake 4
   about twenty), so one of the right kind is looked for: what kind a file
   is, its identification header says. The buffer one had may be gone by
   now, so it gets the next before anything else is done with it.
*/
#define OGG_POOL_SIZE 96	// as many as start at once where a Quake 4 fight is worst
#define OGG_POOL_READY ( com_quake4 ? 64 : 16 )	// set up while a level loads
#define OGG_POOL_KINDS 12
#define OGG_KIND_OFFSET 28	// behind the page header, which has one lace
#define OGG_KIND_SIZE 30

typedef struct oggPoolEntry_s {
	void *			handle;
	byte			kind[OGG_KIND_SIZE];
} oggPoolEntry_t;

static oggPoolEntry_t oggPool[OGG_POOL_SIZE];
static int oggPoolCount;

static void OggPool_Kind( byte *kind, const void *data, int size ) {
	if ( data != NULL && size >= OGG_KIND_OFFSET + OGG_KIND_SIZE ) {
		memcpy( kind, (const byte *)data + OGG_KIND_OFFSET, OGG_KIND_SIZE );
	} else {
		memset( kind, 0, OGG_KIND_SIZE );
	}
}

static int OggPool_Num( const byte *kind ) {
	int num = 0;
	for ( int i = 0; i < oggPoolCount; i++ ) {
		num += memcmp( oggPool[i].kind, kind, OGG_KIND_SIZE ) == 0;
	}
	return num;
}

static void *OggPool_Take( int index ) {
	void *handle = oggPool[index].handle;
	oggPool[index] = oggPool[--oggPoolCount];
	return handle;
}

static void *OggPool_Setup( void *handle, const void *data, int size ) {
	if ( handle == NULL ) {
		return NULL;
	}
	audio_transfer_set_buffer_ptr( handle, AUDIO_TYPE_VORBIS, (void *)data, size );
	if ( !audio_transfer_start( handle, AUDIO_TYPE_VORBIS ) || !audio_transfer_is_valid( handle, AUDIO_TYPE_VORBIS ) ) {
		audio_transfer_free( handle, AUDIO_TYPE_VORBIS );
		return NULL;
	}
	return handle;
}

// kind is for OggPool_Retire
static void *OggPool_Open( const void *data, int size, byte *kind ) {
	OggPool_Kind( kind, data, size );
	for ( int i = oggPoolCount - 1; i >= 0; i-- ) {
		if ( memcmp( oggPool[i].kind, kind, OGG_KIND_SIZE ) == 0 ) {
			return OggPool_Setup( OggPool_Take( i ), data, size );
		}
	}
	// none: while there is room it gets one of its own, for the next like it
	if ( oggPoolCount < OGG_POOL_SIZE ) {
		return OggPool_Setup( audio_transfer_new( AUDIO_TYPE_VORBIS ), data, size );
	}
	int best = 0, bestNum = 0;
	for ( int i = 0; i < oggPoolCount; i++ ) {
		const int num = OggPool_Num( oggPool[i].kind );
		if ( num > bestNum ) {
			best = i;
			bestNum = num;
		}
	}
	return OggPool_Setup( OggPool_Take( best ), data, size );
}

static void OggPool_Retire( void *handle, const byte *kind ) {
	if ( oggPoolCount < OGG_POOL_SIZE ) {
		oggPool[oggPoolCount].handle = handle;
		memcpy( oggPool[oggPoolCount++].kind, kind, OGG_KIND_SIZE );
	} else {
		audio_transfer_free( handle, AUDIO_TYPE_VORBIS );
	}
}

/*
====================
idWaveFile::OpenOGG
====================
*/
int idWaveFile::OpenOGG( const char* strFileName, waveformatex_t *pwfx ) {

	memset( pwfx, 0, sizeof( waveformatex_t ) );

	mhmmio = fileSystem->OpenFileRead( strFileName );
	if ( !mhmmio )
		return -1;

	int fileSize = mhmmio->Length();
	byte* oggFileData = (byte*)Mem_Alloc( fileSize );

	mhmmio->Read( oggFileData, fileSize );

	// Probe format and length via libretro-common audio_transfer (rvorbis).
	byte kind[OGG_KIND_SIZE];
	void *at = OggPool_Open( oggFileData, fileSize, kind );
	if ( at == NULL ) {
		Mem_Free( oggFileData );
		common->Warning( "Opening OGG file '%s' with audio_transfer failed\n", strFileName );
		fileSystem->CloseFile( mhmmio );
		mhmmio = NULL;
		return -1;
	}

	mfileTime = mhmmio->Timestamp();

	unsigned channels = 0, rate = 0;
	uint64_t totalFrames = 0;
	audio_transfer_info( at, AUDIO_TYPE_VORBIS, &channels, &rate, &totalFrames );
	int numSamples = (int)totalFrames;
	if ( numSamples == 0 ) {
		common->Warning( "Couldn't get sound length of '%s' with audio_transfer\n", strFileName );
		// TODO:  return -1 etc?
	}

	mpwfx.Format.nSamplesPerSec = rate;
	mpwfx.Format.nChannels = channels;
	mpwfx.Format.wBitsPerSample = sizeof(short) * 8;
	mdwSize = numSamples * channels;	// pcm samples * num channels
	mbIsReadingFromMemory = false;

	{
		OggPool_Retire( at, kind );
		fileSystem->CloseFile( mhmmio );
		mhmmio = NULL;

		/*
		   The probe just read the whole file into oggFileData; the cache's
		   Read() wants exactly those bytes. The old path freed the buffer,
		   reopened the file and read it from the filesystem a second time,
		   which for pk4 content decompresses every OGG's zip entry twice
		   per level load - 1253 entries in the demo alone. Serve the read
		   from the copy already in memory instead; Close() owns and frees
		   it (see idWaveFile::Close).
		*/
		mpwfx.Format.wFormatTag = WAVE_FORMAT_TAG_OGG;
		mpbData = (short *)oggFileData;
		mpbDataCur = mpbData;
		mulDataSize = fileSize;
		mbIsReadingFromMemory = true;
		mMemSize = fileSize;
	}

	memcpy( pwfx, &mpwfx, sizeof( waveformatex_t ) );

	isOgg = true;

	return 0;
}

/*
===================================================================================

  idSampleDecoderLocal

===================================================================================
*/

/* surplus output frames held between blocks; see rsCarry below */
#define RESAMPLE_CARRY_FRAMES	64
/* the resampler is fed no further ahead of what it has put out */
#define RESAMPLE_AHEAD_FRAMES	128

class idSampleDecoderLocal : public idSampleDecoder {
public:
	virtual void			Decode( idSoundSample *sample, int outputOffset, int outputCount, float *dest );
	virtual void			ClearDecoder( void );
	virtual void			ClearIdle( void );
	virtual idSoundSample *	GetSample( void ) const;
	virtual void			WriteStreamState( idFile *f );
	virtual void			ArmPendingStreamState( idFile *f );
	void					FreePendingStreamState( void );
	void					InitPendingStreamState( void ) { pendSinc = NULL; pendSincSize = 0; pendCarryFrames = 0; pendSourceFrame = 0; }
	virtual int				GetLastDecodeTime( void ) const;

	void					Clear( void );
	int						DecodePCM( idSoundSample *sample, int outputOffset, int outputCount, float *dest );
	int						DecodeOGG( idSoundSample *sample, int outputOffset, int outputCount, float *dest );

private:
	bool					failed;				// set if decoding failed
	bool					warnedSeekWrap;		// one wrap warning per sample, not one per lap
	int						lastFormat;			// last format being decoded
	idSoundSample *			lastSample;			// last sample being decoded
	int						lastSampleOffset;	// last offset into the decoded sample
	uint64_t				sourceFrame;		// that the stream is at
	uint64_t				pendSourceFrame;	// that of a restored state
	int						lastDecodeTime;		// last time decoding sound

	void *					atHandle;			// libretro-common audio_transfer OGG handle
	byte					atKind[OGG_KIND_SIZE];	// what it is set up for

	/*
	   Ogg rate-conversion state.

	   Ogg stays encoded at its authored rate - the sound cache resamples PCM
	   once at load but leaves Ogg alone, since resampling it there would force
	   a full decode into memory - so it has to be converted per block while
	   streaming. That means the resampler must itself be a stream: an earlier
	   per-block one that restarted its phase and discarded the source frames
	   it had not consumed put a discontinuity at every block boundary,
	   measured as a step of 8956 against a largest legitimate step of 864,
	   once per retro_run.

	   This is libretro-common's sinc resampler, which holds that state
	   internally. It was already in the tree and built, just unused.
	*/
	void *					rsHandle;			// sinc resampler, NULL until needed
	int						rsSrcRate;			// rate the handle was built for
	int						rsDstRate;
	/*
	   The resampler returns a few more frames than asked for - measured 2 to
	   5 per block at 44.1->96kHz, because the exact output count for a given
	   input depends on its internal phase. Discarding them would drop 2-5
	   samples of audio per block, which is a discontinuity every retro_run
	   and audible as scratching. They are held here and emitted first next
	   time instead.
	*/
	float					rsCarry[RESAMPLE_CARRY_FRAMES * 2];
	// pending savestate stream state, applied after the post-restore seek
	byte *					pendSinc;
	int						pendSincSize;
	int						pendSrcRate, pendDstRate;
	int						pendCarryFrames;
	float					pendCarry[RESAMPLE_CARRY_FRAMES * 2];
	int						rsCarryFrames;

	/*
	   For the images of the game's memory (idlib/Heap.h). How a decoder was is
	   noted at the first it does after each; going back to that is its fields,
	   and the resampler's state. What was read of the stream since the oldest
	   is kept too and read again: a seek back would have to set the vorbis
	   decoder up afresh. That is for the few last images. Of older ones, as
	   there are for a rewind, a sound has its place and is opened there again.
	*/
public:
	typedef struct {
		unsigned int		image;
		idSampleDecoderLocal *of;
		bool				failed, warnedSeekWrap;
		int					lastFormat;
		idSoundSample *		lastSample;
		int					lastSampleOffset;
		uint64_t			sourceFrame, pendSourceFrame;
		int					lastDecodeTime;
		void *				atHandle;
		int					rsSrcRate, rsDstRate;
		int					rsCarryFrames;
		bool				pending;		// state is pendSinc
		bool				aged;			// without the state and what was read
		int					stateSize;		// 0 is no resampler
		int					stateRoom;
		byte *				state;
		unsigned int		replayEpoch;
		uint64_t			replayFrame;
		float				rsCarry[RESAMPLE_CARRY_FRAMES * 2];
	}						imageNote_t;

	void					ImageTouch( void );
	void					ImageUndo( const imageNote_t &was );
	void					ImageInit( void );
	void					ImageFree( void );
	void					ImageAge( void );

	bool					inImages;		// a channel's
	unsigned int			imageNoted;		// the last it has a note of
	const imageNote_t *		imageFirst;		// during a restore
private:
	int						ReadSource( int channels, float *dest, size_t frames, size_t *got );
	void					DropReplay( void ) { replayFrames = replayAt = 0; replayEpoch++; }
	void					ReplayRoom( int channels, int more );

	float *					replay;
	int						replayRoom, replayFrames, replayAt;
	unsigned int			replayEpoch;	// another one is another place or stream
	uint64_t				replayBase;		// what the first of it is counted as
};

idBlockAlloc<idSampleDecoderLocal, 64>		sampleDecoderAllocator;

typedef struct {
	idSampleDecoderLocal *	decoder;
	unsigned int			image;
} decoderImage_t;

// all in the order of the images
static idList<idSampleDecoderLocal::imageNote_t *>	decoderNotes;
static idList<idSampleDecoderLocal::imageNote_t *>	decoderNotesFree;
static int											decoderNotesAged;	// the first so many of those
static idList<decoderImage_t>						decoderImageMade;
static int											decoderFreedAged;
static idList<decoderImage_t>						decoderImageFreed;

typedef struct {
	byte *					state;
	int						room;
} decoderState_t;
static idList<decoderState_t>						decoderStatesFree;

static void Decoder_ImageNote( idList<decoderImage_t> &list, idSampleDecoderLocal *decoder ) {
	decoderImage_t &note = list.Alloc();
	note.decoder = decoder;
	note.image = Mem_GameImageNewest();
}

/*
   Sinc resampler handles. Building the filter table costs ~3 ms at the
   quality in use (multiples of that on weak FPUs) and used to happen
   inside MixFrame at the first decode of every streaming sound whose
   rate differs from the output - with 22 kHz assets that is nearly every
   stream start, and a busy moment starts several. One handle of each rate
   pair is kept for its tables, made when the level is loaded
   (idSampleDecoder::PrepareRate), and every stream's is a sibling of it:
   the same tables and a state of its own. Retired handles park in the
   pool; adoption resets the stream state to the exact post-init state
   (the resampler's own reset), so a pooled handle or a sibling is
   bit-identical to a fresh one and the output is independent of pool
   history. All use is on the main thread.
*/
#define RS_POOL_SIZE 8
static struct { void *handle; int srcRate, dstRate; } rsPool[RS_POOL_SIZE];

#define RS_TABLES 4
static struct { void *handle; int srcRate, dstRate; } rsTables[RS_TABLES];

/* the handle that has the tables for a rate pair; NULL if there can be none */
static void *RsTables_Get( int srcRate, int dstRate ) {
	int slot = 0;

	for ( int i = 0; i < RS_TABLES; i++ ) {
		if ( rsTables[i].handle && rsTables[i].srcRate == srcRate && rsTables[i].dstRate == dstRate ) {
			return rsTables[i].handle;
		}
		// a free one, else one for an output rate gone by
		if ( rsTables[slot].handle && ( !rsTables[i].handle || rsTables[i].dstRate != dstRate ) ) {
			slot = i;
		}
	}
	if ( rsTables[slot].handle ) {
		sinc_resampler.free( rsTables[slot].handle );	// its siblings keep the tables
	}
	rsTables[slot].handle = sinc_resampler.init( NULL, (double)dstRate / (double)srcRate,
			RESAMPLER_QUALITY_HIGHER, (resampler_simd_mask_t)cpu_features_get() );
	rsTables[slot].srcRate = srcRate;
	rsTables[slot].dstRate = dstRate;
	return rsTables[slot].handle;
}

static void *RsPool_Acquire( int srcRate, int dstRate ) {
	for ( int i = 0; i < RS_POOL_SIZE; i++ ) {
		if ( rsPool[i].handle && rsPool[i].srcRate == srcRate && rsPool[i].dstRate == dstRate ) {
			void *h = rsPool[i].handle;
			rsPool[i].handle = NULL;
			sinc_resampler.reset( h );
			return h;
		}
	}
	void *tables = RsTables_Get( srcRate, dstRate );
	return tables ? sinc_resampler.sibling( tables ) : NULL;
}

static void RsPool_Retire( void *handle, int srcRate, int dstRate ) {
	for ( int i = 0; i < RS_POOL_SIZE; i++ ) {
		if ( rsPool[i].handle == NULL ) {
			rsPool[i].handle = handle;
			rsPool[i].srcRate = srcRate;
			rsPool[i].dstRate = dstRate;
			return;
		}
	}
	sinc_resampler.free( handle );	// pool full: oldest policy not needed at this size
}

static void RsPool_Shutdown( void ) {
	for ( int i = 0; i < RS_POOL_SIZE; i++ ) {
		if ( rsPool[i].handle ) {
			sinc_resampler.free( rsPool[i].handle );
			rsPool[i].handle = NULL;
		}
	}
	for ( int i = 0; i < RS_TABLES; i++ ) {
		if ( rsTables[i].handle ) {
			sinc_resampler.free( rsTables[i].handle );
			rsTables[i].handle = NULL;
		}
	}
}

/*
====================
idSampleDecoder::PrepareStreams

Decoders for the sounds that will start at once, of each kind the level has:
more of a kind the level has more sounds of, and two of each at least
====================
*/
void idSampleDecoder::PrepareStreams( const idList<idSoundSample *> &samples ) {
	struct {
		const idSoundSample *	sample;
		byte					kind[OGG_KIND_SIZE];
		int						num, want;
	} kinds[OGG_POOL_KINDS];
	int numKinds = 0, total = 0, room = OGG_POOL_READY;
	byte kind[OGG_KIND_SIZE];

	for ( int i = 0; i < samples.Num(); i++ ) {
		const idSoundSample *sample = samples[ i ];
		int k;
		if ( !sample || sample->purged || sample->defaultSound || !sample->nonCacheData || sample->objectInfo.wFormatTag != WAVE_FORMAT_TAG_OGG ) {
			continue;
		}
		OggPool_Kind( kind, sample->nonCacheData, sample->objectMemSize );
		for ( k = 0; k < numKinds && memcmp( kinds[k].kind, kind, OGG_KIND_SIZE ) != 0; k++ ) {
		}
		if ( k == numKinds ) {
			if ( numKinds == OGG_POOL_KINDS ) {
				continue;
			}
			kinds[k].sample = sample;
			memcpy( kinds[k].kind, kind, OGG_KIND_SIZE );
			kinds[k].num = 0;
			numKinds++;
		}
		kinds[k].num++;
		total++;
	}
	if ( numKinds == 0 ) {
		return;
	}
	for ( int k = 0; k < numKinds; k++ ) {
		kinds[k].want = Min( kinds[k].num, 2 );
		room -= kinds[k].want;
	}
	for ( int k = 0, left = room; k < numKinds; k++ ) {
		const int more = Min( kinds[k].num - kinds[k].want, left * kinds[k].num / total );
		kinds[k].want += more;
		room -= more;
	}

	// what is there of other kinds goes, and what there is too much of where room is short
	for ( int i = oggPoolCount - 1; i >= 0; i-- ) {
		int k;
		for ( k = 0; k < numKinds && memcmp( kinds[k].kind, oggPool[i].kind, OGG_KIND_SIZE ) != 0; k++ ) {
		}
		if ( k == numKinds || ( oggPoolCount > OGG_POOL_SIZE - 2 * OGG_POOL_KINDS && OggPool_Num( oggPool[i].kind ) > kinds[k].want ) ) {
			audio_transfer_free( OggPool_Take( i ), AUDIO_TYPE_VORBIS );
		}
	}
	for ( int k = 0; k < numKinds; k++ ) {
		for ( int n = OggPool_Num( kinds[k].kind ); n < kinds[k].want && oggPoolCount < OGG_POOL_SIZE; n++ ) {
			void *handle = OggPool_Setup( audio_transfer_new( AUDIO_TYPE_VORBIS ), kinds[k].sample->nonCacheData, kinds[k].sample->objectMemSize );
			if ( handle == NULL ) {
				break;
			}
			OggPool_Retire( handle, kinds[k].kind );
		}
	}
}

/*
====================
idSampleDecoder::PrepareRate
====================
*/
void idSampleDecoder::PrepareRate( int rate ) {
	RsTables_Get( rate, snd_SampleRate() );
}

/*
====================
idSampleDecoder::AllocResampler

One of the caller's own, to be freed with sinc_resampler.free. Making it is
the main thread's; using it is any thread's.
====================
*/
void *idSampleDecoder::AllocResampler( int rate ) {
	void *tables = RsTables_Get( rate, snd_SampleRate() );
	return tables ? sinc_resampler.sibling( tables ) : NULL;
}

/*
====================
idSampleDecoder::Init
====================
*/
void idSampleDecoder::Init( void ) {
	decoderMemoryAllocator.Init();
	decoderMemoryAllocator.SetLockMemory( true );
	decoderMemoryAllocator.SetFixedBlocks( 10 );
}

/*
====================
idSampleDecoder::Shutdown
====================
*/
void idSampleDecoder::Shutdown( void ) {
	decoderMemoryAllocator.Shutdown();
	RsPool_Shutdown();
	while ( oggPoolCount > 0 ) {
		audio_transfer_free( oggPool[--oggPoolCount].handle, AUDIO_TYPE_VORBIS );
	}
	sampleDecoderAllocator.Shutdown();
	decoderNotesFree.Append( decoderNotes );
	for ( int i = 0; i < decoderNotesFree.Num(); i++ ) {
		Mem_Free( decoderNotesFree[i]->state );
		delete decoderNotesFree[i];
	}
	for ( int i = 0; i < decoderStatesFree.Num(); i++ ) {
		Mem_Free( decoderStatesFree[i].state );
	}
	decoderStatesFree.Clear();
	decoderNotes.Clear();
	decoderNotesAged = decoderFreedAged = 0;
	decoderNotesFree.Clear();
	decoderImageMade.Clear();
	decoderImageFreed.Clear();
}

/*
====================
idSampleDecoder::Alloc
====================
*/
idSampleDecoder *idSampleDecoder::Alloc( bool channels ) {
	Mem_EngineScope();
	idSampleDecoderLocal *decoder = sampleDecoderAllocator.Alloc();
	decoder->InitPendingStreamState();	// fresh slot: pointer is garbage
	decoder->ImageInit();
	decoder->inImages = channels;
	decoder->Clear();
	if ( channels && Mem_GameImageNewest() != MEM_IMAGE_NONE ) {
		Decoder_ImageNote( decoderImageMade, decoder );
	}
	return decoder;
}

/*
====================
idSampleDecoder::Free
====================
*/
void idSampleDecoder::Free( idSampleDecoder *decoder ) {
	Mem_EngineScope();
	idSampleDecoderLocal *localDecoder = static_cast<idSampleDecoderLocal *>( decoder );
	if ( localDecoder->inImages && Mem_GameImageNewest() != MEM_IMAGE_NONE ) {
		Decoder_ImageNote( decoderImageFreed, localDecoder );
		return;
	}
	Delete( localDecoder );
}

void idSampleDecoder::Delete( idSampleDecoder *decoder ) {
	idSampleDecoderLocal *localDecoder = static_cast<idSampleDecoderLocal *>( decoder );
	localDecoder->ImageFree();
	localDecoder->FreePendingStreamState();
	localDecoder->ClearDecoder();
	sampleDecoderAllocator.Free( localDecoder );
}

/*
====================
idSampleDecoder::GetNumUsedBlocks
====================
*/
int idSampleDecoder::GetNumUsedBlocks( void ) {
	return decoderMemoryAllocator.GetNumUsedBlocks();
}

/*
====================
idSampleDecoder::GetUsedBlockMemory
====================
*/
int idSampleDecoder::GetUsedBlockMemory( void ) {
	return decoderMemoryAllocator.GetUsedBlockMemory();
}

/*
====================
idSampleDecoderLocal::Clear
====================
*/
void idSampleDecoderLocal::Clear( void ) {
	/* NOTE: the pending savestate stream state is deliberately NOT
	   touched here: ClearDecoder ends in Clear(), and the first
	   post-restore decode clears to establish its format - wiping the
	   armed state there was exactly the bug. Fresh-slot initialization
	   happens once in idSampleDecoder::Alloc. */
	failed = false;
	warnedSeekWrap = false;
	lastFormat = WAVE_FORMAT_TAG_PCM;
	lastSample = NULL;
	lastSampleOffset = 0;
	sourceFrame = 0;
	lastDecodeTime = 0;
	atHandle = NULL;
	rsHandle = NULL;
	rsSrcRate = 0;
	rsDstRate = 0;
	rsCarryFrames = 0;
}

/*
====================
idSampleDecoderLocal::ClearDecoder
====================
*/
void idSampleDecoderLocal::ClearDecoder( void ) {
	/*
	   NOTE: the armed savestate stream state (pendSinc) deliberately
	   survives this: the first post-restore Decode clears to establish
	   the format before the pending state can apply. It is freed on
	   decoder retirement (idSampleDecoder::Free) or on re-arm.
	*/
	switch( lastFormat ) {
		case WAVE_FORMAT_TAG_PCM: {
			break;
		}
		case WAVE_FORMAT_TAG_OGG: {
			if ( atHandle != NULL ) {
				OggPool_Retire( atHandle, atKind );
				atHandle = NULL;
			}
			if ( rsHandle != NULL ) {
				RsPool_Retire( rsHandle, rsSrcRate, rsDstRate );
				rsHandle = NULL;
				rsSrcRate = 0;
				rsDstRate = 0;
			}
			rsCarryFrames = 0;
			break;
		}
	}

	Clear();
}

/*
====================
idSampleDecoderLocal::ClearIdle
====================
*/
void idSampleDecoderLocal::ClearIdle( void ) {
	Mem_EngineScope();
	if ( atHandle != NULL || rsHandle != NULL || lastSample != NULL ) {
		ImageTouch();
		ClearDecoder();
	}
}

/*
====================
idSampleDecoder::ImageRestore
====================
*/
void idSampleDecoder::ImageRestore( unsigned int image ) {
	int i, num;

	Mem_EngineScope();

	// of several notes of one the first has how it was
	for ( num = decoderNotes.Num(); num > 0 && decoderNotes[num - 1]->image >= image; num-- ) {
		decoderNotes[num - 1]->of->imageFirst = decoderNotes[num - 1];
	}
	for ( i = num; i < decoderNotes.Num(); i++ ) {
		if ( decoderNotes[i]->of->imageFirst == decoderNotes[i] ) {
			decoderNotes[i]->of->ImageUndo( *decoderNotes[i] );
		}
		decoderNotesFree.Append( decoderNotes[i] );
	}
	decoderNotes.SetNum( num, false );
	decoderNotesAged = Min( decoderNotesAged, num );

	for ( num = decoderImageMade.Num(); num > 0 && decoderImageMade[num - 1].image >= image; num-- ) {
		Delete( decoderImageMade[num - 1].decoder );
	}
	decoderImageMade.SetNum( num, false );

	// they are in use again, or were among the made
	for ( num = decoderImageFreed.Num(); num > 0 && decoderImageFreed[num - 1].image >= image; num-- ) {
	}
	decoderImageFreed.SetNum( num, false );
	decoderFreedAged = Min( decoderFreedAged, num );
}

/*
====================
idSampleDecoder::ImageForget
====================
*/
void idSampleDecoder::ImageForget( unsigned int oldest ) {
	int num;

	Mem_EngineScope();
	for ( num = 0; num < decoderNotes.Num() && decoderNotes[num]->image < oldest; num++ ) {
		decoderNotesFree.Append( decoderNotes[num] );
	}
	decoderNotes.RemoveFront( num );
	decoderNotesAged = Max( decoderNotesAged - num, 0 );
	for ( num = 0; num < decoderImageMade.Num() && decoderImageMade[num].image < oldest; num++ ) {
	}
	decoderImageMade.RemoveFront( num );
	for ( num = 0; num < decoderImageFreed.Num() && decoderImageFreed[num].image < oldest; num++ ) {
		Delete( decoderImageFreed[num].decoder );
	}
	decoderImageFreed.RemoveFront( num );
	decoderFreedAged = Max( decoderFreedAged - num, 0 );
}

/*
====================
idSampleDecoder::ImageSave

What the sounds have of images that are no longer of the last few takes too
much to keep for all of a rewind.
====================
*/
#define DECODER_IMAGES_WHOLE 16

void idSampleDecoder::ImageSave( unsigned int newest ) {
	Mem_EngineScope();
	for ( ; decoderNotesAged < decoderNotes.Num()
			&& decoderNotes[decoderNotesAged]->image + DECODER_IMAGES_WHOLE <= newest; decoderNotesAged++ ) {
		idSampleDecoderLocal::imageNote_t *note = decoderNotes[decoderNotesAged];
		note->aged = true;
		if ( note->state ) {
			decoderStatesFree.Alloc().state = note->state;
			decoderStatesFree[ decoderStatesFree.Num() - 1 ].room = note->stateRoom;
			note->state = NULL;
			note->stateRoom = 0;
		}
	}
	for ( ; decoderFreedAged < decoderImageFreed.Num()
			&& decoderImageFreed[decoderFreedAged].image + DECODER_IMAGES_WHOLE <= newest; decoderFreedAged++ ) {
		decoderImageFreed[decoderFreedAged].decoder->ImageAge();
	}
}

/*
====================
idSampleDecoderLocal::ImageTouch

Ahead of a change to it.
====================
*/
void idSampleDecoderLocal::ImageTouch( void ) {
	const unsigned int newest = Mem_GameImageNewest();
	imageNote_t *note;

	if ( !inImages || newest == MEM_IMAGE_NONE || imageNoted == newest ) {
		return;
	}
	imageNoted = newest;
	if ( decoderNotesFree.Num() ) {
		note = decoderNotesFree[ decoderNotesFree.Num() - 1 ];
		decoderNotesFree.SetNum( decoderNotesFree.Num() - 1, false );
	} else {
		note = new imageNote_t;
		note->state = NULL;
		note->stateRoom = 0;
	}
	decoderNotes.Append( note );

	if ( note->state == NULL && decoderStatesFree.Num() ) {
		note->state = decoderStatesFree[ decoderStatesFree.Num() - 1 ].state;
		note->stateRoom = decoderStatesFree[ decoderStatesFree.Num() - 1 ].room;
		decoderStatesFree.SetNum( decoderStatesFree.Num() - 1, false );
	}

	note->image = newest;
	note->of = this;
	note->aged = false;
	note->failed = failed;
	note->warnedSeekWrap = warnedSeekWrap;
	note->lastFormat = lastFormat;
	note->lastSample = lastSample;
	note->lastSampleOffset = lastSampleOffset;
	note->sourceFrame = sourceFrame;
	note->lastDecodeTime = lastDecodeTime;
	note->atHandle = atHandle;
	note->replayEpoch = replayEpoch;
	note->replayFrame = replayBase + replayAt;
	note->pending = pendSinc != NULL;
	if ( note->pending ) {
		note->rsSrcRate = pendSrcRate;
		note->rsDstRate = pendDstRate;
		note->pendSourceFrame = pendSourceFrame;
		note->rsCarryFrames = pendCarryFrames;
		memcpy( note->rsCarry, pendCarry, pendCarryFrames * 2 * sizeof( float ) );
		note->stateSize = pendSincSize;
	} else {
		note->rsSrcRate = rsSrcRate;
		note->rsDstRate = rsDstRate;
		note->rsCarryFrames = rsCarryFrames;
		memcpy( note->rsCarry, rsCarry, rsCarryFrames * 2 * sizeof( float ) );
		note->stateSize = rsHandle ? (int)sinc_resampler.state( rsHandle, NULL, 0, 0 ) : 0;
	}
	if ( note->stateSize > note->stateRoom ) {
		Mem_Free( note->state );
		note->state = (byte *)Mem_Alloc( note->stateSize );
		note->stateRoom = note->stateSize;
	}
	if ( note->pending ) {
		memcpy( note->state, pendSinc, note->stateSize );
	} else if ( note->stateSize ) {
		sinc_resampler.state( rsHandle, note->state, note->stateSize, 0 );
	}
}

/*
====================
idSampleDecoderLocal::ImageUndo
====================
*/
void idSampleDecoderLocal::ImageUndo( const imageNote_t &was ) {
	const bool same = !was.aged && !was.pending && replayEpoch == was.replayEpoch && atHandle == was.atHandle && lastSample == was.lastSample
			&& lastFormat == was.lastFormat && pendSinc == NULL;

	imageNoted = MEM_IMAGE_NONE;
	if ( same && was.stateSize && rsHandle && rsSrcRate == was.rsSrcRate && rsDstRate == was.rsDstRate ) {
		sinc_resampler.state( rsHandle, was.state, was.stateSize, 1 );
	} else if ( !same || was.stateSize || rsHandle ) {
		// another sound since, or another place in this one. As from a savestate:
		// it is opened again, and goes on from where it was
		FreePendingStreamState();
		ClearDecoder();
		DropReplay();
		if ( was.stateSize && !was.aged ) {
			pendSinc = (byte *)Mem_Alloc( was.stateSize );
			memcpy( pendSinc, was.state, was.stateSize );
			pendSincSize = was.stateSize;
			pendSrcRate = was.rsSrcRate;
			pendDstRate = was.rsDstRate;
			pendSourceFrame = was.pending ? was.pendSourceFrame : was.sourceFrame;
			pendCarryFrames = was.rsCarryFrames;
			memcpy( pendCarry, was.rsCarry, was.rsCarryFrames * 2 * sizeof( float ) );
		}
		if ( was.failed ) {
			failed = true;
			lastSample = was.lastSample;
			lastFormat = was.lastFormat;
		}
		lastDecodeTime = was.lastDecodeTime;
		return;
	}
	failed = was.failed;
	warnedSeekWrap = was.warnedSeekWrap;
	lastSampleOffset = was.lastSampleOffset;
	sourceFrame = was.sourceFrame;
	lastDecodeTime = was.lastDecodeTime;
	rsCarryFrames = was.rsCarryFrames;
	memcpy( rsCarry, was.rsCarry, rsCarryFrames * 2 * sizeof( float ) );
	replayAt = (int)( was.replayFrame - replayBase );
}

/*
====================
idSampleDecoderLocal::ImageInit
====================
*/
void idSampleDecoderLocal::ImageInit( void ) {
	imageNoted = MEM_IMAGE_NONE;
	imageFirst = NULL;
	replay = NULL;
	replayRoom = replayFrames = replayAt = 0;
	replayEpoch = 0;
	replayBase = 0;
}

/*
====================
idSampleDecoderLocal::ImageFree
====================
*/
void idSampleDecoderLocal::ImageFree( void ) {
	Mem_Free( replay );
	ImageInit();
}

/*
====================
idSampleDecoderLocal::ImageAge

It is freed, and only there for an image that is no longer of the last few.
====================
*/
void idSampleDecoderLocal::ImageAge( void ) {
	const unsigned int noted = imageNoted;
	const bool was = failed;

	FreePendingStreamState();
	ClearDecoder();
	DropReplay();
	Mem_Free( replay );
	replay = NULL;
	replayRoom = 0;
	imageNoted = noted;
	failed = was;
}

/*
====================
idSampleDecoderLocal::ReplayRoom

For more frames behind what there is. What is ahead of the oldest note is done
with.
====================
*/
void idSampleDecoderLocal::ReplayRoom( int channels, int more ) {
	uint64_t from = replayBase + replayAt;

	for ( int i = decoderNotesAged; i < decoderNotes.Num(); i++ ) {
		if ( decoderNotes[i]->of == this && decoderNotes[i]->replayEpoch == replayEpoch ) {
			from = Min( from, decoderNotes[i]->replayFrame );
		}
	}

	const int done = (int)( from - replayBase );
	if ( done ) {
		replayFrames -= done;
		replayAt -= done;
		replayBase = from;
		memmove( replay, replay + done * channels, replayFrames * channels * sizeof( float ) );
	}
	if ( replayFrames + more > replayRoom ) {
		const int room = ( replayFrames + more ) * 2 + 1024;
		float *larger = (float *)Mem_Alloc( room * 2 * sizeof( float ) );

		if ( replayFrames ) {
			memcpy( larger, replay, replayFrames * channels * sizeof( float ) );
		}
		Mem_Free( replay );
		replay = larger;
		replayRoom = room;
	}
}

/*
====================
idSampleDecoderLocal::ReadSource

The next frames of the stream, by way of what an image had read of it.
====================
*/
int idSampleDecoderLocal::ReadSource( int channels, float *dest, size_t frames, size_t *got ) {
	size_t again = Min( (size_t)( replayFrames - replayAt ), frames );
	size_t more = 0;
	int ret = AUDIO_PROCESS_NEXT;

	if ( again ) {
		memcpy( dest, replay + replayAt * channels, again * channels * sizeof( float ) );
		replayAt += (int)again;
	}
	if ( again < frames ) {
		ret = audio_transfer_read_f32( atHandle, AUDIO_TYPE_VORBIS, dest + again * channels, frames - again, &more );
		if ( again && ret != AUDIO_PROCESS_NEXT ) {
			more = 0;
			ret = AUDIO_PROCESS_NEXT;		// it says so again when nothing is ahead of it
		}
		if ( !inImages || Mem_GameImageNewest() == MEM_IMAGE_NONE ) {
			replayBase += replayFrames + more;
			replayFrames = replayAt = 0;
		} else if ( more ) {
			if ( replayFrames + (int)more > replayRoom ) {
				ReplayRoom( channels, (int)more );
			}
			memcpy( replay + replayFrames * channels, dest + again * channels, more * channels * sizeof( float ) );
			replayFrames += (int)more;
			replayAt = replayFrames;
		}
	}
	*got = again + more;
	return ret;
}

/*
====================
idSampleDecoderLocal::GetSample
====================
*/
/*
====================
idSampleDecoderLocal::WriteStreamState / ArmPendingStreamState

Savestate stream continuity. The mutable stream state that the natural
post-restore reopen+seek cannot reproduce is the resampler's ring and
fractional-time phase plus the carried-over output frames: a fresh
resampler starts its output grid at phase zero for an arbitrary offset,
permanently shifting the resampled voice's subsample alignment. Writing
that state and re-applying it right after the seek's own reset makes the
restored stream continue bit-exactly. Of the vorbis side it is the frame
that is read next: the resampler is fed a little ahead of what it has put
out, so the offset of the output does not say. The seek is sample-exact.
====================
*/
void idSampleDecoderLocal::WriteStreamState( idFile *f ) {
	if ( pendSinc != NULL ) {
		// restored, and not played on yet
		f->WriteInt( 1 );
		f->WriteInt( pendSrcRate );
		f->WriteInt( pendDstRate );
		f->WriteInt( pendSincSize );
		f->Write( pendSinc, pendSincSize );
		f->WriteInt( (int)pendSourceFrame );
		f->WriteInt( pendCarryFrames );
		if ( pendCarryFrames > 0 ) {
			f->Write( pendCarry, pendCarryFrames * 2 * sizeof( float ) );
		}
		return;
	}
	int has = ( rsHandle != NULL ) ? 1 : 0;
	f->WriteInt( has );
	if ( !has ) {
		return;
	}
	f->WriteInt( rsSrcRate );
	f->WriteInt( rsDstRate );
	// the resampler's state through its interface: some 15 KiB, so not
	// on the stack
	int sz = (int)sinc_resampler.state( rsHandle, NULL, 0, 0 );
	f->WriteInt( sz );
	byte *tmp = (byte *)Mem_Alloc( sz );
	sinc_resampler.state( rsHandle, tmp, sz, 0 );
	f->Write( tmp, sz );
	Mem_Free( tmp );
	f->WriteInt( (int)sourceFrame );
	f->WriteInt( rsCarryFrames );
	if ( rsCarryFrames > 0 ) {
		f->Write( rsCarry, rsCarryFrames * 2 * sizeof( float ) );
	}
}

void idSampleDecoderLocal::FreePendingStreamState( void ) {
	if ( pendSinc != NULL ) {
		Mem_Free( pendSinc );
		pendSinc = NULL;
	}
	pendSincSize = 0;
	pendCarryFrames = 0;
}

void idSampleDecoderLocal::ArmPendingStreamState( idFile *f ) {
	FreePendingStreamState();
	int has = 0;
	f->ReadInt( has );
	if ( !has ) {
		return;
	}
	f->ReadInt( pendSrcRate );
	f->ReadInt( pendDstRate );
	int sz = 0;
	f->ReadInt( sz );
	if ( sz <= 0 || sz > 1 << 20 ) {
		return;
	}
	pendSinc = (byte *)Mem_Alloc( sz );
	pendSincSize = sz;
	f->Read( pendSinc, sz );
	int cf = 0;
	f->ReadInt( cf );
	pendSourceFrame = cf;
	cf = 0;
	f->ReadInt( cf );
	if ( cf > 0 && cf <= RESAMPLE_CARRY_FRAMES ) {
		f->Read( pendCarry, cf * 2 * sizeof( float ) );
		pendCarryFrames = cf;
	}
}

idSoundSample *idSampleDecoderLocal::GetSample( void ) const {
	return lastSample;
}

/*
====================
idSampleDecoderLocal::GetLastDecodeTime
====================
*/
int idSampleDecoderLocal::GetLastDecodeTime( void ) const {
	return lastDecodeTime;
}

/*
====================
idSampleDecoderLocal::Decode
====================
*/
void idSampleDecoderLocal::Decode( idSoundSample *sample, int outputOffset, int outputCount, float *dest ) {
	int readSamplesOut;

	Mem_EngineScope();
	ImageTouch();

	if ( sample->objectInfo.wFormatTag != lastFormat || sample != lastSample ) {
		ClearDecoder();
	}

	lastDecodeTime = soundSystemLocal.CurrentSoundTime;

	if ( failed ) {
		memset( dest, 0, outputCount * sizeof( dest[0] ) );
		return;
	}

	switch( sample->objectInfo.wFormatTag ) {
		case WAVE_FORMAT_TAG_PCM: {
			readSamplesOut = DecodePCM( sample, outputOffset, outputCount, dest );
			break;
		}
		case WAVE_FORMAT_TAG_OGG: {
			readSamplesOut = DecodeOGG( sample, outputOffset, outputCount, dest );
			break;
		}
		default: {
			readSamplesOut = 0;
			break;
		}
	}

	if ( readSamplesOut < outputCount )
		memset( dest + readSamplesOut, 0, ( outputCount - readSamplesOut ) * sizeof( dest[0] ) );
}

/*
====================
idSampleDecoderLocal::DecodePCM
====================
*/
int idSampleDecoderLocal::DecodePCM( idSoundSample *sample, int outputOffset, int outputCount, float *dest ) {
	const byte *first;
	int pos, size, readSamples;

	lastFormat = WAVE_FORMAT_TAG_PCM;
	lastSample = sample;

	/* source-domain view of the request. shift is 0 in the common case
	   (the sample was resampled to the output rate at load); the nonzero
	   values only serve the allocation-failure fallback that kept the
	   asset at its authored 11025/22050 rate. */
	int shift = 22050 / sample->objectInfo.nSamplesPerSec;
	int srcOffset = outputOffset >> shift;
	int srcCount = outputCount >> shift;

	if ( sample->nonCacheData == NULL ) {
		//assert( false );	// this should never happen ( note: I've seen that happen with the main thread down in idGameLocal::MapClear clearing entities - TTimo )
		// DG: see comment in DecodeOGG()
		common->Warning( "Called idSampleDecoderLocal::DecodePCM() on idSoundSample '%s' without nonCacheData\n", sample->name.c_str() );
		failed = true;
		return 0;
	}

	if ( !sample->FetchFromCache( srcOffset * sizeof( short ), &first, &pos, &size, false ) ) {
		failed = true;
		return 0;
	}

	if ( size - pos < srcCount * sizeof( short ) ) {
		readSamples = ( size - pos ) / sizeof( short );
	} else {
		readSamples = srcCount;
	}

	/*
	   PCM is resampled to the output rate when it is loaded, so the common
	   case here is nSamplesPerSec == snd_SampleRate() and the upsampler's
	   1:1 passthrough - which its implementations spell "44100" (the same
	   convention DecodeOGG uses; passing 48000/96000 lands in a dead
	   assert(0) branch that writes nothing, which played every .wav as
	   stale buffer garbage at those rates). The authored rate is only
	   passed through when the load-time resample could not run (allocation
	   failure keeps the native-rate data): at 44.1kHz output the historical
	   duplication is exact, at other rates it is a wrong-pitch fallback -
	   degraded, but it plays.
	*/
	SIMDProcessor->UpSamplePCMToOutput( dest, (const short *)(first+pos), readSamples,
			sample->objectInfo.nSamplesPerSec == snd_SampleRate() ? 44100 : sample->objectInfo.nSamplesPerSec,
			sample->objectInfo.nChannels );

	return ( readSamples << shift );
}

/*
====================
idSampleDecoderLocal::DecodeOGG
====================
*/

/*
====================
idSampleDecoderLocal::DecodeOGG

Ogg Vorbis decode via libretro-common audio_transfer (rvorbis): open-once,
seek on offset change, decode in <=MIXBUFFER_SAMPLES chunks with
audio_transfer_read_f32 (the float path - no int<->float round-trip), then
UpSampleOGGToOutput to 44.1kHz.
====================
*/
int idSampleDecoderLocal::DecodeOGG( idSoundSample *sample, int outputOffset, int outputCount, float *dest ) {
	int readSamples, totalSamples;

	/*
	   Everything in this function is in OUTPUT samples (the mixer's clock
	   domain). The old pipeline counted in SOURCE samples and expanded by
	   << shift at the end because UpSampleOGGToOutput did the 11/22kHz ->
	   44.1kHz duplication. The streaming resampler below replaced that
	   duplication - it already produces output-rate frames - so the shift
	   accounting on top of it double-converted: a 22050 mono asset had its
	   request halved (>> shift), the resampler filled that half with
	   output-rate frames, and the << shift on the return claimed the full
	   block was written. Result: the second half of every mix block stayed
	   silent for every sub-44.1kHz Ogg (97% of the retail assets), which is
	   the block-cadence stutter this replaces. The only domain conversion
	   that survives is the seek below, where the file is addressed in
	   source frames.
	*/

	// open OGG if not yet opened
	if ( lastSample == NULL ) {
		if ( sample->nonCacheData == NULL ) {
			common->Warning( "Called idSampleDecoderLocal::DecodeOGG() on idSoundSample '%s' without nonCacheData\n", sample->name.c_str() );
			failed = true;
			return 0;
		}
		assert( atHandle == NULL );
		atHandle = OggPool_Open( sample->nonCacheData, sample->objectMemSize, atKind );
		if ( atHandle == NULL ) {
			common->Warning( "idSampleDecoderLocal::DecodeOGG() audio_transfer_start() for %s failed\n", sample->name.c_str() );
			failed = true;
			return 0;
		}
		lastFormat = WAVE_FORMAT_TAG_OGG;
		lastSample = sample;
		DropReplay();
	}

	if ( sample->objectInfo.nChannels > 2 ) {
		common->Warning( "Ogg Vorbis files with >2 channels are not supported!\n" );
		failed = true;
		return 0;
	}

	/*
	   Seek if the requested offset isn't where we are.

	   outputOffset is in OUTPUT samples, but audio_transfer_seek() addresses
	   the file in SOURCE frames. Those are the same thing only when the asset
	   rate matches the output rate. When they differ - Ogg is left encoded at
	   its authored rate and resampled per block below - the offset has to be
	   scaled, or every seek lands the wrong distance into the stream: at
	   96kHz output with a 44.1kHz asset it overshoots by 2.18x, which is
	   audible as the stream constantly jumping forward.
	*/
	if ( outputOffset != lastSampleOffset ) {
		DropReplay();
		uint64_t srcFrame = (uint64_t)( outputOffset / sample->objectInfo.nChannels );
		if ( sample->objectInfo.nSamplesPerSec != snd_SampleRate() ) {
			srcFrame = ( srcFrame * (uint64_t)sample->objectInfo.nSamplesPerSec )
					/ (uint64_t)snd_SampleRate();
		}
		if ( !audio_transfer_seek( atHandle, AUDIO_TYPE_VORBIS, srcFrame ) ) {
			/* A target past the last decodable frame is a wrap, not a broken
			 * decoder.  The looping path already reduces the offset modulo
			 * LengthInOutputSamples(), but that length comes from the Ogg
			 * header scaled to the output rate, and the scaling can land a
			 * frame or two beyond what the packets actually yield - which is
			 * why the failures cluster near the end of a loop.
			 *
			 * Treating that as failure was the real damage: the failed flag
			 * is permanent, and every later Decode of this sample memsets
			 * silence, so one overshoot at a wrap point killed the sound for
			 * the rest of the session.  A looping sample that overshoots
			 * should simply start its next lap, so retry at the beginning and
			 * only give up if the stream cannot be rewound either. */
			if ( srcFrame == 0
					|| !audio_transfer_seek( atHandle, AUDIO_TYPE_VORBIS, 0 ) ) {
				common->Warning( "idSampleDecoderLocal::DecodeOGG() seek(%d) for %s failed\n",
						outputOffset / sample->objectInfo.nChannels, sample->name.c_str() );
				failed = true;
				return 0;
			}
			srcFrame = 0;
			/* Warn once per sample: at a loop boundary this would otherwise
			 * repeat every wrap, for as long as the sound plays. */
			if ( !warnedSeekWrap ) {
				warnedSeekWrap = true;
				common->Warning( "idSampleDecoderLocal::DecodeOGG() seek(%d) for %s "
						"is past the end; wrapping to the start\n",
						outputOffset / sample->objectInfo.nChannels, sample->name.c_str() );
			}
		}
		/*
		   The resampler's filter history and any carried-over output frames
		   belong to the pre-seek position in the stream; blending them into
		   post-seek audio puts a burst of the old position at the new one
		   (audible when a looping sound wraps). Retiring the handle to the
		   pool and re-acquiring it below gets a clean-state handle for the
		   same rate pair at memset cost (the pool's adoption reset), or a
		   fresh init on a pool miss.
		*/
		sourceFrame = srcFrame;
		rsCarryFrames = 0;
		if ( rsHandle != NULL ) {
			RsPool_Retire( rsHandle, rsSrcRate, rsDstRate );
			rsHandle = NULL;
			rsSrcRate = 0;
			rsDstRate = 0;
		}
	}

	lastSampleOffset = outputOffset;

	// decode
	totalSamples = outputCount;
	readSamples = 0;
	do {
		/*
		   Static rather than stack: these are sized for the mix cap
		   (MIXBUFFER_SAMPLES, 4096 frames - what 96kHz at the 30fps floor
		   needs), so as locals they put 64KB on the stack and DecodeOGG is
		   reached from inside AddChannelContribution, which already has 49KB
		   of its own. 115KB of stack in the mix chain is a real problem on
		   targets with small thread stacks. Safe because the decoder runs only
		   on the main thread from a single call site and is not re-entrant -
		   the resampled buffer below was already static for the same reason.
		*/
		static float interleaved[MIXBUFFER_SAMPLES * 2];
		static float planarBuf[2][MIXBUFFER_SAMPLES];
		float *planar[2] = { planarBuf[0], planarBuf[1] };
		int ch = sample->objectInfo.nChannels;
		int reqSamples = Min( MIXBUFFER_SAMPLES, totalSamples / ch );
		int gotFrames = 0;		/* frames produced, always in the OUTPUT domain */
		if ( reqSamples == 0 ) {
			readSamples += totalSamples;
			totalSamples = 0;
			break;
		}

		/*
		   Ogg assets stay at their authored rate - the sound cache resamples
		   PCM once at load time but deliberately leaves Ogg encoded, since
		   resampling it there would force a full decode into memory. When the
		   output rate differs it has to be converted here, per block, or the
		   stream plays at the wrong pitch: 8.8% fast at 48kHz, 118% at 96kHz.

		   This is a streaming resampler, not a per-block one. Position is held
		   in an exact rational accumulator (rsNum/dstRate source frames) that
		   carries across calls, and the source frames read but not consumed are
		   kept in rsTail for the next block to interpolate from. Both matter:
		   restarting the phase each block put a discontinuity at every block
		   boundary, and rounding the phase increment to fixed point drifts.
		*/
		const int srcRate = sample->objectInfo.nSamplesPerSec;
		const int dstRate = snd_SampleRate();

		if ( srcRate == dstRate ) {
			/* no conversion: read straight through */
			size_t framesGot = 0;
			int ret = ReadSource( ch, interleaved, (size_t)reqSamples, &framesGot );
			if ( ret == AUDIO_PROCESS_ERROR || ret == AUDIO_PROCESS_ERROR_END ) {
				failed = true;
				break;
			}
			if ( framesGot == 0 ) {
				break;
			}
			gotFrames = (int)framesGot;
		} else {
			/*
			   Rebuild the resampler if the rate pair changed. Doing it lazily
			   keeps decoders that never touch a mismatched Ogg from paying for
			   the filter tables.
			*/
			if ( rsHandle == NULL || rsSrcRate != srcRate || rsDstRate != dstRate ) {
				if ( rsHandle != NULL ) {
					RsPool_Retire( rsHandle, rsSrcRate, rsDstRate );
					rsHandle = NULL;
				}
				rsHandle = RsPool_Acquire( srcRate, dstRate );
				if ( rsHandle == NULL ) {
					common->Warning( "idSampleDecoderLocal: could not create resampler for %s\n",
							sample->name.c_str() );
					failed = true;
					break;
				}
				rsSrcRate = srcRate;
				rsDstRate = dstRate;
			}
			/*
			   Savestate stream continuity: a restore armed the saved
			   resampler state; apply it once the handle for the same
			   rate pair exists (right here, after the post-restore
			   seek's own reset), then the stream continues bit-exactly.
			   Only where it left off: a sound that was not heard for a
			   while since goes on further along, without it.
			*/
			if ( pendSinc != NULL && ( pendSourceFrame + RESAMPLE_AHEAD_FRAMES < sourceFrame
					|| pendSourceFrame > sourceFrame + RESAMPLE_AHEAD_FRAMES ) ) {
				FreePendingStreamState();
			}
			if ( pendSinc != NULL && pendSrcRate == srcRate && pendDstRate == dstRate
					&& sinc_resampler.state( rsHandle, pendSinc, pendSincSize, 1 ) ) {
				if ( pendCarryFrames > 0 ) {
					memcpy( rsCarry, pendCarry, pendCarryFrames * 2 * sizeof( float ) );
					rsCarryFrames = pendCarryFrames;
				}
				DropReplay();
				if ( pendSourceFrame != sourceFrame
						&& audio_transfer_seek( atHandle, AUDIO_TYPE_VORBIS, pendSourceFrame ) ) {
					sourceFrame = pendSourceFrame;
				}
				Mem_Free( pendSinc );
				pendSinc = NULL;
				pendSincSize = 0;
				pendCarryFrames = 0;
			}

			/*
			   Fill reqSamples output frames, never discarding any the resampler
			   produces. It returns a few more than the ratio implies - measured
			   2 to 5 per block - because the exact count depends on its internal
			   phase; those go into rsCarry and come out first next time. An
			   earlier version clamped and dropped them, which put a
			   discontinuity in the stream once per block.
			*/
			static float rsIn[MIXBUFFER_SAMPLES * 2];
			static float rsOut[( MIXBUFFER_SAMPLES + RESAMPLE_CARRY_FRAMES ) * 2];
			int filled = 0;

			if ( rsCarryFrames > 0 ) {
				int take = ( rsCarryFrames < reqSamples ) ? rsCarryFrames : reqSamples;
				for ( int i = 0; i < take; i++ ) {
					for ( int c = 0; c < ch; c++ ) {
						interleaved[i * ch + c] = rsCarry[i * 2 + c];
					}
				}
				filled = take;
				rsCarryFrames -= take;
				if ( rsCarryFrames > 0 ) {
					memmove( rsCarry, rsCarry + take * 2,
							(size_t)rsCarryFrames * 2 * sizeof( float ) );
				}
			}

			bool streamEnded = false;
			while ( filled < reqSamples ) {
				int still = reqSamples - filled;
				int srcWanted = (int)( ( (int64_t)still * srcRate ) / dstRate ) + 1;
				if ( srcWanted > MIXBUFFER_SAMPLES ) {
					srcWanted = MIXBUFFER_SAMPLES;
				}

				size_t framesGot = 0;
				int ret = ReadSource( ch, rsIn, (size_t)srcWanted, &framesGot );
				if ( ret == AUDIO_PROCESS_ERROR || ret == AUDIO_PROCESS_ERROR_END ) {
					failed = true;
					streamEnded = true;
					break;
				}
				if ( framesGot == 0 ) {
					streamEnded = true;
					break;
				}
				sourceFrame += framesGot;

				/* the resampler works on interleaved stereo; widen mono */
				if ( ch == 1 ) {
					for ( int i = (int)framesGot - 1; i >= 0; i-- ) {
						float v = rsIn[i];
						rsIn[i*2+0] = v;
						rsIn[i*2+1] = v;
					}
				}

				struct resampler_data rd;
				memset( &rd, 0, sizeof( rd ) );
				rd.data_in      = rsIn;
				rd.data_out     = rsOut;
				rd.input_frames = framesGot;
				rd.ratio        = (double)dstRate / (double)srcRate;
				sinc_resampler.process( rsHandle, &rd );

				int got = (int)rd.output_frames;
				if ( got <= 0 ) {
					streamEnded = true;
					break;
				}

				int take = ( got < still ) ? got : still;
				for ( int i = 0; i < take; i++ ) {
					for ( int c = 0; c < ch; c++ ) {
						interleaved[( filled + i ) * ch + c] = rsOut[i * 2 + c];
					}
				}
				filled += take;

				int surplus = got - take;
				if ( surplus > 0 ) {
					if ( surplus > RESAMPLE_CARRY_FRAMES - rsCarryFrames ) {
						surplus = RESAMPLE_CARRY_FRAMES - rsCarryFrames;
					}
					if ( surplus > 0 ) {
						memcpy( rsCarry + rsCarryFrames * 2, rsOut + take * 2,
								(size_t)surplus * 2 * sizeof( float ) );
						rsCarryFrames += surplus;
					}
				}
			}

			if ( filled == 0 ) {
				break;		/* nothing left in the stream */
			}
			(void)streamEnded;
			gotFrames = filled;
		}

		// de-interleave into the planar layout UpSampleOGGToOutput expects
		for ( int i = 0; i < gotFrames; i++ ) {
			for ( int c = 0; c < ch; c++ ) {
				planarBuf[c][i] = interleaved[i * ch + c];
			}
		}

		int gotInterleaved = gotFrames * ch;
		/*
		   The data is already at the output rate by this point, whether it came
		   through the straight-through path or the resampler, so pass 44100 -
		   the upsampler's 1:1 passthrough case. Passing the asset's authored
		   rate would make it duplicate samples on top of the conversion.
		*/
		SIMDProcessor->UpSampleOGGToOutput( dest + readSamples, planar,
				gotInterleaved, 44100, sample->objectInfo.nChannels );

		readSamples += gotInterleaved;
		totalSamples -= gotInterleaved;
	} while ( totalSamples > 0 );

	lastSampleOffset += readSamples;

	return readSamples;
}
