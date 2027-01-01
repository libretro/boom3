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

#ifndef __SND_LOCAL_H__
#define __SND_LOCAL_H__

#include "framework/UsercmdGen.h"
#include "sound/sound.h"
#include "sound/snd_reverb.h"
#include "sound/snd_envirofx.h"
#include "sound/efxlib.h"

// demo sound commands
typedef enum {
	SCMD_STATE,				// followed by a load game state
	SCMD_PLACE_LISTENER,
	SCMD_ALLOC_EMITTER,

	SCMD_FREE,
	SCMD_UPDATE,
	SCMD_START,
	SCMD_MODIFY,
	SCMD_STOP,
	SCMD_FADE
} soundDemoCommand_t;

const int SOUND_MAX_CHANNELS		= 8;
// four seconds.  Pinned to the content rate on purpose: this is a
// wall-clock grace period before a decoder is released, not a count of
// tics, and deriving it from a tick that can now vary would silently
// halve it.  It was also a namespace-scope const initialised from the
// tick, which would have frozen at whatever the static-init value was.
const int SOUND_DECODER_FREE_DELAY	= 1000 * MIXBUFFER_SAMPLES / ( 1000 / CONTENT_AUTHORED_HZ );

/*
   Output sample rate. Chosen once at startup from the core option and fixed
   for the lifetime of the core, because retro_get_system_av_info() is queried
   once and the frontend's resampler is configured from it.

   PRIMARYFREQ was a compile-time constant; everything that needs the rate now
   reads snd_SampleRate() instead. The name is kept as the default so the few
   places that legitimately mean "the rate Doom 3 shipped at" - notably the
   on-disk sample format, which is always 11025/22050/44100 - still say so.
*/
const int PRIMARYFREQ			= 44100;		// native rate of the game's assets

/* snd_sampleRate / snd_SampleRate() are declared in snd_reverb.h, which is
   included above and needs them for its delay-line tables. */
void snd_SetSampleRate( int hz );
const float SND_EPSILON			= 1.0f / 32768.0f;	// if volume is below this, it will always multiply to zero

const int ROOM_SLICES_IN_BUFFER		= 10;

class idAudioBuffer;
class idWaveFile;
class idSoundCache;
class idSoundHRTF;
class idSoundSample;
class idSampleDecoder;
class idSoundWorldLocal;


/*
===================================================================================

	General extended waveform format structure.
	Use this for all NON PCM formats.

===================================================================================
*/

#ifdef WIN32
#pragma pack(1)
#endif
struct waveformatex_s {
	word    wFormatTag;        /* format type */
	word    nChannels;         /* number of channels (i.e. mono, stereo...) */
	dword   nSamplesPerSec;    /* sample rate */
	dword   nAvgBytesPerSec;   /* for buffer estimation */
	word    nBlockAlign;       /* block size of data */
	word    wBitsPerSample;    /* Number of bits per sample of mono data */
	word    cbSize;            /* The count in bytes of the size of
									extra information (after cbSize) */
} PACKED;

typedef waveformatex_s waveformatex_t;

/* OLD general waveform format structure (information common to all formats) */
struct waveformat_s {
	word    wFormatTag;        /* format type */
	word    nChannels;         /* number of channels (i.e. mono, stereo, etc.) */
	dword   nSamplesPerSec;    /* sample rate */
	dword   nAvgBytesPerSec;   /* for buffer estimation */
	word    nBlockAlign;       /* block size of data */
} PACKED;

typedef waveformat_s waveformat_t;

/* flags for wFormatTag field of WAVEFORMAT */
enum {
	WAVE_FORMAT_TAG_PCM		= 1,
	WAVE_FORMAT_TAG_OGG		= 2
};

/* specific waveform format structure for PCM data */
struct pcmwaveformat_s {
	waveformat_t	wf;
	word			wBitsPerSample;
} PACKED;

typedef pcmwaveformat_s pcmwaveformat_t;

#ifndef mmioFOURCC
#define mmioFOURCC( ch0, ch1, ch2, ch3 )				\
		( (dword)(byte)(ch0) | ( (dword)(byte)(ch1) << 8 ) |	\
		( (dword)(byte)(ch2) << 16 ) | ( (dword)(byte)(ch3) << 24 ) )
#endif

#define fourcc_riff     mmioFOURCC('R', 'I', 'F', 'F')

struct waveformatextensible_s {
	waveformatex_t    Format;
	union {
		word wValidBitsPerSample;       /* bits of precision  */
		word wSamplesPerBlock;          /* valid if wBitsPerSample==0*/
		word wReserved;                 /* If neither applies, set to zero*/
	} Samples;
	dword           dwChannelMask;      /* which channels are */
										/* present in stream  */
	int            SubFormat;
} PACKED;

typedef waveformatextensible_s waveformatextensible_t;

typedef dword fourcc;

/* RIFF chunk information data structure */
struct mminfo_s {
	fourcc			ckid;           /* chunk ID */
	dword			cksize;         /* chunk size */
	fourcc			fccType;        /* form type or list type */
	dword			dwDataOffset;   /* offset of data portion of chunk */
} PACKED;

typedef mminfo_s mminfo_t;

#ifdef WIN32
#pragma pack()
#endif

/*
===================================================================================

idWaveFile

===================================================================================
*/

class idWaveFile {
public:
					idWaveFile( void );
					~idWaveFile( void );

	int				Open( const char* strFileName, waveformatex_t* pwfx = NULL );
	int				Read( byte* pBuffer, int dwSizeToRead, int *pdwSizeRead );
	int				Close( void );
	int				ResetFile( void );

	int				GetOutputSize( void ) { return mdwSize; }
	int				GetMemorySize( void ) { return mMemSize; }

	waveformatextensible_t	mpwfx;        // Pointer to waveformatex structure

private:
	idFile *		mhmmio;			// I/O handle for the WAVE
	mminfo_t		mck;			// Multimedia RIFF chunk
	mminfo_t		mckRiff;		// used when opening a WAVE file
	dword			mdwSize;		// size in samples
	dword			mMemSize;		// size of the wave data in memory
	ID_TIME_T			mfileTime;

	bool			mbIsReadingFromMemory;
	short *			mpbData;
	short *			mpbDataCur;
	dword			mulDataSize;

	bool			isOgg;

private:
	int				ReadMMIO( void );

	int				OpenOGG( const char* strFileName, waveformatex_t* pwfx = NULL );
};


/*
===================================================================================

idSoundEmitterLocal

===================================================================================
*/

typedef enum {
	REMOVE_STATUS_INVALID				= -1,
	REMOVE_STATUS_ALIVE					=  0,
	REMOVE_STATUS_WAITSAMPLEFINISHED	=  1,
	REMOVE_STATUS_SAMPLEFINISHED		=  2
} removeStatus_t;

class idSoundFade {
public:
	int				fadeStartSample;
	int				fadeEndSample;
	float				fadeStartVolume;		// in dB
	float				fadeEndVolume;			// in dB

	void				Clear();
	float				FadeDbAtSampleTime( int currentSampleTime );
};

class SoundFX {
protected:
	bool				initialized;

	int				channel;
	int				maxlen;

	float*				buffer;
	float				continuitySamples[4];

	float				param;

public:
						SoundFX()										{ channel = 0; buffer = NULL; initialized = false; maxlen = 0; memset( continuitySamples, 0, sizeof( float ) * 4 ); };
	virtual				~SoundFX()										{ if ( buffer ) delete buffer; };

	virtual void		Initialize()									{ };
	virtual void		ProcessSample( float* in, float* out ) = 0;

	void			SetChannel( int chan )							{ channel = chan; };
	int			GetChannel()									{ return channel; };

	void			SetContinuitySamples( float in1, float in2, float out1, float out2 )		{ continuitySamples[0] = in1; continuitySamples[1] = in2; continuitySamples[2] = out1; continuitySamples[3] = out2; };		// FIXME?
	void			GetContinuitySamples( float& in1, float& in2, float& out1, float& out2 )	{ in1 = continuitySamples[0]; in2 = continuitySamples[1]; out1 = continuitySamples[2]; out2 = continuitySamples[3]; };

	void			SetParameter( float val )						{ param = val; };
};

class SoundFX_LowpassFast : public SoundFX {
	float				freq;
	float				res;
	float				a1, a2, a3;
	float				b1, b2;

public:
	virtual void		ProcessSample( float* in, float* out );
	void				SetParms( float p1 = 0, float p2 = 0, float p3 = 0 );

	void				Clear() {
		freq = res = 0.0f;
		a1 = a2 = a3 = 0.0f;
		b1 = b2 = 0.0f;
	}

	void				WriteState( idFile *f ) const {
		const float v[11] = { continuitySamples[0], continuitySamples[1], continuitySamples[2], continuitySamples[3], freq, res, a1, a2, a3, b1, b2 };
		f->Write( v, sizeof( v ) );
	}
	void				ReadState( idFile *f ) {
		float v[11] = { 0.0f };
		f->Read( v, sizeof( v ) );
		SetContinuitySamples( v[0], v[1], v[2], v[3] );
		freq = v[4]; res = v[5]; a1 = v[6]; a2 = v[7]; a3 = v[8]; b1 = v[9]; b2 = v[10];
	}
};

class FracTime {
public:
	int			time;
	float		frac;

	void		Set( int val )					{ time = val; frac = 0; };
	void		Increment( float val )			{ frac += val; while ( frac >= 1.f ) { time++; frac--; } };
};

enum {
	PLAYBACK_RESET,
	PLAYBACK_ADVANCING
};

class idSoundChannel;

class idSlowChannel {
	bool					active;
	const idSoundChannel*	chan;

	int						playbackState;
	int						triggerOffset;

	FracTime				newPosition;
	int						newSampleOffset;

	FracTime				curPosition;
	int						curSampleOffset;

	SoundFX_LowpassFast		lowpass;

	// functions
	void					GenerateSlowChannel( FracTime& playPos, int outputCount, float* finalBuffer );

	float					GetSlowmoSpeed();

public:

	void					AttachSoundChannel( const idSoundChannel *chan );
	void					Reset();

	void					GatherChannelSamples( int outputOffset, int outputCount, float *dest );

	// of a savestate
	void					WriteState( idFile *f ) const {
		const int v[8] = { active, playbackState, triggerOffset, newPosition.time, newSampleOffset, curPosition.time, curSampleOffset, 0 };
		f->Write( v, sizeof( v ) );
		f->WriteFloat( newPosition.frac );
		f->WriteFloat( curPosition.frac );
		lowpass.WriteState( f );
	}
	void					ReadState( idFile *f, const idSoundChannel *channel ) {
		int v[8] = { 0 };
		f->Read( v, sizeof( v ) );
		active = v[0] != 0;
		playbackState = v[1];
		triggerOffset = v[2];
		newPosition.time = v[3];
		newSampleOffset = v[4];
		curPosition.time = v[5];
		curSampleOffset = v[6];
		f->ReadFloat( newPosition.frac );
		f->ReadFloat( curPosition.frac );
		lowpass.ReadState( f );
		chan = channel;
	}

	bool					IsActive()				{ return active; };
	FracTime				GetCurrentPosition()	{ return curPosition; };
};

class idSoundChannel {
public:
						idSoundChannel( void );
						~idSoundChannel( void );

	void				Clear( void );
	void				Start( void );
	void				Stop( void );
	void				GatherChannelSamples( int outputOffset, int outputCount, float *dest ) const;

	bool				triggerState;
	int					triggerSampleTime;		// hardware time sample the channel started
	int					triggerGameSampleTime;	// game time sample time the channel started
	soundShaderParms_t	parms;					// combines the shader parms and the per-channel overrides
	idSoundSample *		leadinSample;			// if not looped, this is the only sample
	s_channelType		triggerChannel;
	const idSoundShader *soundShader;
	idSampleDecoder *	decoder;
	float				diversity;
	float				lastVolume;				// last calculated volume based on distance
	float				lastV[6];
	/*
	   Per-channel air-absorption shelf state for the reverb send: a
	   one-pole low-pass at the EAX statistical HF reference (5 kHz),
	   blended by airAbsorptionGainHF^meters. Not in the on-disk
	   savegame (a load restarts it and the shelf settles within a
	   millisecond); the libretro state blob's DSP section carries both
	   states so a savestate restore continues them exactly.
	*/
	float				airLpF;
	int					airLpI;
	// occlusion shelf state: one-pole at 5 kHz on the gathered source,
	// engaged when the portal path exceeds the straight line. Float
	// state for the float pipeline, integer twin for the s16 pipeline -
	// same split as airLpF/airLpI, and for the same reason: the s16
	// pipeline's cross-compiler bit-exactness claim cannot survive a
	// float IIR with persistent state in its path. Reset in Clear();
	// not in the on-disk savegame, carried by the libretro state
	// blob's DSP section - same contract as airLp*.
	float				occLpF;
	int					occLpI;
	/*
	   Binaural FIR input history (s_HRTF): the last taps-1 gathered
	   source samples, one buffer per pipeline like the shelves above.
	   287 = SND_HRTF_MAX_TAPS-1 (static-asserted where snd_hrtf.h is
	   included). Carried by the DSP savestate section for triggered
	   channels; reset in Clear().
	*/
	float				hrtfHistF[287];
	short				hrtfHistI[287];
	int					hrtfHistValid;	// 0 => history is stale, zero before use
	/*
	   Exact input-keyed caches for the per-block powf derivations: the
	   stored result is reused only when the inputs compare equal, so the
	   output is bit-identical to recomputing - static emitters and a
	   still listener recompute never, moving ones exactly as often as
	   before. Transient like the filter states; sentinels force the
	   first block to compute.
	*/
	float				occCacheG, occCacheDetour, occCacheHfG;
	float				airCacheAbs, airCacheDist, airCacheHfG;
	/*
	   Savestate stream-state blob, parked on the CHANNEL because the
	   decoder object is not stable between the state restore and the
	   first mix; the channel hands it to whichever decoder actually
	   gathers, which arms it for the resampler-branch apply.
	*/
	mutable byte *		pendStream;
	mutable int			pendStreamSize;				// last calculated volume for each speaker, so we can smoothly fade
	idSoundFade			channelFade;
	bool				triggered;
	bool				stopped;

	bool				paused;					// DG: currently paused, but generally still playing - for when menu is open etc

	bool				disallowSlow;

};

class idSoundEmitterLocal : public idSoundEmitter {
public:

						idSoundEmitterLocal( void );
	virtual				~idSoundEmitterLocal( void );

	//----------------------------------------------

	// the "time" parameters should be game time in msec, which is used to make queries
	// return deterministic values regardless of async buffer scheduling

	// a non-immediate free will let all currently playing sounds complete
	virtual void		Free( bool immediate );

	// the parms specified will be the default overrides for all sounds started on this emitter.
	// NULL is acceptable for parms
	virtual void		UpdateEmitter( const idVec3 &origin, int listenerId, const soundShaderParms_t *parms );

	// returns the length of the started sound in msec
	virtual int			StartSound( const idSoundShader *shader, const s_channelType channel, float diversity = 0, int shaderFlags = 0, bool allowSlow = true );

	// can pass SCHANNEL_ANY
	virtual void		ModifySound( const s_channelType channel, const soundShaderParms_t *parms );
	virtual void		StopSound( const s_channelType channel );
	virtual void		FadeSound( const s_channelType channel, float to, float over );

	virtual bool		CurrentlyPlaying( void ) const;

	// can pass SCHANNEL_ANY
	virtual	float		CurrentAmplitude( void );

	// used for save games
	virtual	int			Index( void ) const;

	//----------------------------------------------

	void				Clear( void );

	void				PauseAll( void );   // DG: to pause active OpenAL sources when entering menu etc
	void				UnPauseAll( void ); // DG: to resume active OpenAL sources when leaving menu etc

	void				OverrideParms( const soundShaderParms_t *base, const soundShaderParms_t *over, soundShaderParms_t *out );
	void				CheckForCompletion( int currentSampleTime );
	void				Spatialize( idVec3 listenerPos, int listenerArea, idRenderWorld *rw );

	idSoundWorldLocal *	soundWorld;				// the world that holds this emitter

	int					index;						// in world emitter list
	removeStatus_t		removeStatus;

	idVec3				origin;
	int					listenerId;
	soundShaderParms_t	parms;						// default overrides for all channels


	// the following are calculated in UpdateEmitter, and don't need to be archived
	float				maxDistance;				// greatest of all playing channel distances
	int					lastValidPortalArea;		// so an emitter that slides out of the world continues playing
	bool				playing;					// if false, no channel is active
	bool				hasShakes;
	idVec3				spatializedOrigin;			// the virtual sound origin, either the real sound origin,
													// or a point through a portal chain
	float				realDistance;				// in meters
	float				distance;					// in meters, this may be the straight-line distance, or
													// it may go through a chain of portals.  If there
													// is not an open-portal path, distance will be > maxDistance

	// a single soundEmitter can have many channels playing from the same point
	idSoundChannel		channels[SOUND_MAX_CHANNELS];

	idSlowChannel		slowChannels[SOUND_MAX_CHANNELS];

	idSlowChannel		GetSlowChannel( const idSoundChannel *chan );
	void				SetSlowChannel( const idSoundChannel *chan, idSlowChannel slow );
	void				ResetSlowChannel( const idSoundChannel *chan );

	// this is just used for feedback to the game or rendering system:
	// flashing lights and screen shakes.  Because the material expression
	// evaluation doesn't do common subexpression removal, we cache the
	// last generated value
	int					ampTime;
	float				amplitude;
};


/*
===================================================================================

idSoundWorldLocal

===================================================================================
*/

class s_stats {
public:
	s_stats( void ) {
		rinuse = 0;
		runs = 1;
		timeinprocess = 0;
		missedWindow = 0;
		missedUpdateWindow = 0;
		activeSounds = 0;
	}
	int		rinuse;
	int		runs;
	int		timeinprocess;
	int		missedWindow;
	int		missedUpdateWindow;
	int		activeSounds;
};

typedef struct soundPortalTrace_s {
	int		portalArea;
	const struct soundPortalTrace_s	*prevStack;
} soundPortalTrace_t;

class idSoundWorldLocal : public idSoundWorld {
public:
	virtual					~idSoundWorldLocal( void );

	// call at each map start
	virtual void			ClearAllSoundEmitters( void );
	virtual void			StopAllSounds( void );

	// get a new emitter that can play sounds in this world
	virtual idSoundEmitter *AllocSoundEmitter( void );

	// for load games
	virtual idSoundEmitter *EmitterForIndex( int index );

	// query data from all emitters in the world
	virtual float			CurrentShakeAmplitudeForPosition( const int time, const idVec3 &listererPosition );

	// where is the camera/microphone
	// listenerId allows listener-private sounds to be added
	virtual void			PlaceListener( const idVec3 &origin, const idMat3 &axis, const int listenerId, const int gameTime, const idStr& areaName );

	// fade all sounds in the world with a given shader soundClass
	// to is in Db (sigh), over is in seconds
	virtual void			FadeSoundClasses( const int soundClass, const float to, const float over );

	// dumps the current state and begins archiving commands
	virtual void			StartWritingDemo( idDemoFile *demo );
	virtual void			StopWritingDemo( void );

	// read a sound command from a demo file
	virtual void			ProcessDemoCommand( idDemoFile *readDemo );

	// background music
	virtual void			PlayShaderDirectly( const char *name, int channel = -1 );

	// pause and unpause the sound world
	virtual void			Pause( void );
	virtual void			UnPause( void );
	virtual bool			IsPaused( void );


	// SaveGame Support
	virtual void			WriteToSaveGame( idFile *savefile );
	virtual void			ReadFromSaveGame( idFile *savefile );

	virtual void			ReadFromSaveGameSoundChannel( idFile *saveGame, idSoundChannel *ch );
	virtual void			ReadFromSaveGameSoundShaderParams( idFile *saveGame, soundShaderParms_t *params );
	virtual void			WriteToSaveGameSoundChannel( idFile *saveGame, idSoundChannel *ch );
	virtual void			WriteToSaveGameSoundShaderParams( idFile *saveGame, soundShaderParms_t *params );

	virtual void			SetSlowmo( bool active );
	virtual void			SetSlowmoSpeed( float speed );
	virtual void			SetEnviroSuit( bool active );

	//=======================================

							idSoundWorldLocal( void );

	void					Shutdown( void );
	void					Init( idRenderWorld *rw );

	// update
	void					ForegroundUpdate( int currentTime );
	void					OffsetSoundTime( int offsetSamples );

	idSoundEmitterLocal *	AllocLocalSoundEmitter();
	void					CalcEars( int numSpeakers, idVec3 realOrigin, idVec3 listenerPos, idMat3 listenerAxis, float ears[6], float spatialize );
	void					AddChannelContribution( idSoundEmitterLocal *sound, idSoundChannel *chan,
												int currentSampleTime, int numFrames, float *finalMixBuffer );
	void					MixLoop( int currentSampleTime, int numFrames, float *finalMixBuffer );

	static const int		MAX_LOOP_JOINS = 3;
	int						loopJoins;			// loops come into earshot in this block (AddChannelContribution)
	void					CountPortalSteps( void );
	void					ResolveOrigin( const int stackDepth, const soundPortalTrace_t *prevStack, const int soundArea, const float dist, const idVec3& soundOrigin, idSoundEmitterLocal *def );
	float					FindAmplitude( idSoundEmitterLocal *sound, const int localTime, const idVec3 *listenerPosition, const s_channelType channel, bool shakesOnly );

	//============================================

	idRenderWorld *			rw;				// for portals and debug drawing
	idDemoFile *			writeDemo;			// if not NULL, archive commands here

	idMat3					listenerAxis;
	idVec3					listenerPos;		// position in meters
	int						listenerPrivateId;
	idVec3					listenerQU;			// position in "quake units"
	int						listenerArea;
	idList<int>				portalSteps;			// from each area to the listener's
	idList<int>				portalStepsTodo;
	int						portalStepsArea;		// where the listener was then
	idStr					listenerAreaName;

	// environmental reverb (replaces the OpenAL EFX slot): per-world DSP,
	// preset selected by listener area, mono send accumulated during the
	// channel loop in whichever format the mixer is running
	// diversity RNG for PlayShaderDirectly (music/GUI); a member so its
	// seed can ride in the DSP savestate section - see WriteDSPState
	idRandom				playShaderRnd;
	// savestate-only DSP snapshot (libretro state blob section; the
	// on-disk savegame format is untouched). Same-binary contract like
	// any savestate: raw object images, validated by size.
	void					WriteDSPState( idFile *f );
	void					ReadDSPState( idFile *f );

	idSoundReverb			reverb;
	idEnviroSuitFX			enviroFX;	// ROE suit muffling, gated on enviroSuitActive
	idStr					reverbEffectName;	// currently applied preset
	int						reverbCachedArea;	// listener area the preset was resolved for
	int						reverbCachedGen;	// efxGeneration that resolution belongs to
	float					reverbSendF[MIXBUFFER_SAMPLES];
	int						reverbSendI[MIXBUFFER_SAMPLES];
	bool					listenerAreFiltersInitialized;

	int						gameMsec;
	int						gameSampleTime;
	int						pauseSampleTime;

	idList<idSoundEmitterLocal *>emitters;

	idSoundFade				soundClassFade[SOUND_MAX_CLASSES];	// for global sound fading


	idSoundEmitterLocal *	localSound;		// just for playShaderDirectly()

	bool					slowmoActive;
	float					slowmoSpeed;
	bool					enviroSuitActive;
};

/*
===================================================================================

idSoundSystemLocal

===================================================================================
*/


class idSoundSystemLocal : public idSoundSystem {
public:
	idSoundSystemLocal( ) {
		isInitialized = false;
		outputIsFloat = false;
	}

	// all non-hardware initialization
	virtual void			Init( void );

	// shutdown routine
	virtual	void			Shutdown( void );

	// sound is attached to the window, and must be recreated when the window is changed
	virtual bool			ShutdownHW( void );
	virtual bool			InitHW( void );

	// async loop, called at 60Hz
	// async loop, when the sound driver uses a write strategy
	// direct mixing called from the sound driver thread for OSes that support it
	virtual void			MixFrameFloat( float *dest, int numFrames );
	void					SetLimiterRate( int hz );
	virtual void			MixFrameS16( short *dest, int numFrames );
	virtual void			SetOutputFloat( bool isFloat ) { outputIsFloat = isFloat; }

	bool				outputIsFloat;

	idEFXFile			EFXDatabase;
	bool				efxloaded;
	// binaural renderer (s_HRTF); heap so only the TUs that use it pull
	// in the baked HRIR tables. NULL until InitHW resolves the rate.
	idSoundHRTF *			hrtf;
	int					efxGeneration;		// bumped on every EFX load/clear so worlds re-resolve cached presets
	static idCVar			s_useReverb;
	static idCVar			s_reverbGain;
	static idCVar			s_HRTF;
	static idCVar			s_reverse;

	idSoundCache *			soundCache;

	idSoundWorldLocal *		currentSoundWorld;	// the one to mix each frame

	bool				isInitialized;
	bool				muted;
	bool				shutdown;

	int				meterTops[256];
	int				meterTopsTime[256];

	float				volumesDB[1200];		// dB to float volume conversion

	int				CurrentSoundTime;		// master output-rate sample clock, advanced only by MixFrame*

	float				realAccum[6*MIXBUFFER_SAMPLES+16];

	/* peak limiter state: the smoothed gain and the per-sample
	 * coefficients, derived from the output rate.  Float pipeline
	 * only - nothing in the s16 path reads these. */
	float				outputLimiterEnv;
	float				outputLimiterGain;
	float				outputLimiterAttack;
	float				outputLimiterRelease;

	// The worlds are in the game's memory. This is the rest, for an image of it
	// (idlib/Heap.h).
	typedef struct {
		int				CurrentSoundTime;
		float			outputLimiterEnv, outputLimiterGain;
	}					image_t;
	void				ImageSave( image_t &image ) const;
	void				ImageRestore( const image_t &image );
	float *				finalMixBuffer;			// points inside realAccum at a 16 byte aligned boundary

	s_stats				soundStats;				// NOTE: updated throughout the code, not displayed anywhere

	dword *				graph;

	virtual void			SetMute( bool mute );

	virtual cinData_t		ImageForTime( const int milliseconds, const bool waveform );

	int				GetSoundDecoderInfo( int index, soundDecoderInfo_t &decoderInfo );

	// if rw == NULL, no portal occlusion or rendered debugging is available
	virtual idSoundWorld	*AllocSoundWorld( idRenderWorld *rw );

	// specifying NULL will cause silence to be played
	virtual void			SetPlayingSoundWorld( idSoundWorld *soundWorld );

	// some tools, like the sound dialog, may be used in both the game and the editor
	// This can return NULL, so check!
	virtual idSoundWorld	*GetPlayingSoundWorld( void );

	virtual	void			BeginLevelLoad( void );
	virtual	void			EndLevelLoad( const char *mapString );
	virtual	void			EndLevelLoadStart( const char *mapString );
	virtual	bool			EndLevelLoadStep( int &budget );
	virtual	void			EndLevelLoadFinish( void );
	virtual	void			SetDeferSampleLoads( bool defer );
	virtual	void			DrainPendingSamples( void );

	virtual void			PrintMemInfo( MemInfo_t *mi );


	//-------------------------

	int				GetCurrentSampleTime( void ) const;
	float				dB2Scale( const float val ) const;
	int				SamplesToMilliseconds( int samples ) const;
	int				MillisecondsToSamples( int ms ) const;


					// latches
					// mark available during initialization, or through an explicit test


	// DG: for CheckDeviceAndRecoverIfNeeded()
	int				resetRetryCount;

	static idCVar			s_quadraticFalloff;
	static idCVar			s_drawSounds;
	static idCVar			s_minVolume6;
	static idCVar			s_dotbias6;
	static idCVar			s_minVolume2;
	static idCVar			s_dotbias2;
	static idCVar			s_spatializationDecay;
	static idCVar			s_showStartSound;
	static idCVar			s_maxSoundsPerShader;
	static idCVar			s_meterTopTime;
	static idCVar			s_volume;
	static idCVar			s_constantAmplitude;
	static idCVar			s_playDefaultSound;
	static idCVar			s_useOcclusion;
	static idCVar			s_occlusionGainHF;
	static idCVar			s_subFraction;
	static idCVar			s_globalFraction;
	static idCVar			s_doorDistanceAdd;
	static idCVar			s_singleEmitter;
	static idCVar			s_numberOfSpeakers;
	static idCVar			s_clipVolumes;
	static idCVar			s_useEAXReverb;
	static idCVar			s_decompressionLimit;

	// soft-knee saturator at the output narrow (see Snd_SumToS16Soft /
	// Snd_SoftKneeFloatOutput); 0 = the plain hard clip, kept as an A/B
	// and verification escape hatch. Successor of the never-implemented
	// OpenAL-era s_alOutputLimiter, whose dangling declaration this
	// replaces.
	static idCVar			s_outputLimiter;
	static idCVar			s_peakLimiter;
	static idCVar			s_headroom_dB;

	static idCVar			s_slowAttenuate;

	static idCVar			s_enviroSuitCutoffFreq;
	static idCVar			s_enviroSuitCutoffQ;
	static idCVar			s_enviroSuitSkipLowpass;
	static idCVar			s_enviroSuitSkipReverb;

	static idCVar			s_reverbTime;
	static idCVar			s_reverbFeedback;
	static idCVar			s_enviroSuitVolumeScale;
	static idCVar			s_skipHelltimeFX;
};

extern	idSoundSystemLocal	soundSystemLocal;


/*
===================================================================================

  This class holds the actual wavefile bitmap, size, and info.

===================================================================================
*/

const int SCACHE_SIZE = MIXBUFFER_SAMPLES*20;	// 1/2 of a second (aroundabout)

class idSoundSample {
public:
					idSoundSample();
					~idSoundSample();

	idStr				name;						// name of the sample file
	ID_TIME_T			timestamp;					// the most recent of all images used in creation, for reloadImages command

	waveformatex_t			objectInfo;					// what are we caching
	int				objectSize;					// size of waveform in samples, excludes the header
	int				objectMemSize;				// object size in memory
	byte *				nonCacheData;				// if it's not cached
	bool					nonCacheDataBorrowed;	// nonCacheData is a filesystem view, not soundCacheAllocator memory
	byte *				amplitudeData;				// precomputed min,max amplitude pairs
	bool				amplitudeBuildFailed;		// don't retry a failed build every query
	idSampleDecoder *	amplitudeDecoder;			// while the table is being built; never the channel's
	int					amplitudeLength;			// output samples the table is of
	int					amplitudeDone;				// and how many of them it has so far
	bool				amplitudeWanted;			// a light follows it: build the table with the level
	void				EnsureAmplitudeData( int upTo );	// have the table up to this output sample
	bool				defaultSound;
	bool				onDemand;
	bool				purged;
	struct wavjob_s *	loadJob;					// the work pool's part of loading it, or NULL
	bool				loopWanted;					// something in the level goes round it
	struct oggjob_s *	loopJob;					// decoding it whole for that, or NULL
	bool				levelLoadReferenced;		// so we can tell which samples aren't needed any more

	int				LengthInOutputSamples() const;
	ID_TIME_T			GetNewTimeStamp( void ) const;
	void				MakeDefault();				// turns it into a beep
	void				Load();						// loads the current sound based on name
	bool				LoadWAV();
	void				TakeWAV( struct wavdata_s &wav );
	void				StartLoad();
	bool				FinishLoad( bool must );
	void				DropLoad();
	void				FreeData();
	struct oggjob_s *	NewLoopJob() const;
	void				StartLoop();				// an Ogg file: decode it whole, as a job
	bool				FinishLoop( bool must );	// and make it a PCM sample
	void				DropLoop();
	void				Reload( bool force );		// reloads if timestamp has changed, or always if force
	void				PurgeSoundSample();			// frees all data
	bool				FetchFromCache( int offset, const byte **output, int *position, int *size, const bool allowIO );
};


/*
===================================================================================

  Sound sample decoder.

===================================================================================
*/

class idSampleDecoder {
public:
	static void			Init( void );
	static void			Shutdown( void );
	// one that is not a channel's is not for the images of the game's memory:
	// it goes on where it is when those are gone back to
	static idSampleDecoder *Alloc( bool channels = true );
	static void			Free( idSampleDecoder *decoder );
	static void			PrepareRate( int rate );
	static void *		AllocResampler( int rate );
	static void			PrepareStreams( const idList<idSoundSample *> &samples );
	static int			GetNumUsedBlocks( void );
	// what they did since an image of the game's memory is undone, or is not
	// going to be (idlib/Heap.h)
	static void			ImageSave( unsigned int newest );
	static void			ImageRestore( unsigned int image );
	static void			ImageForget( unsigned int oldest );
	static int			GetUsedBlockMemory( void );

	virtual				~idSampleDecoder( void ) {}
private:
	static void			Delete( idSampleDecoder *decoder );
public:
	virtual void			Decode( idSoundSample *sample, int outputOffset, int outputCount, float *dest ) = 0;
	virtual void			ClearDecoder( void ) = 0;
	virtual void			ClearIdle( void ) = 0;		// of one that was not heard for a while
	virtual idSoundSample *	GetSample( void ) const = 0;
	// savestate support: write the resampler stream state; arm a pending
	// copy that the decode path applies after its natural post-restore seek
	virtual void			WriteStreamState( idFile *f ) = 0;
	virtual void			ArmPendingStreamState( idFile *f ) = 0;
	virtual int			GetLastDecodeTime( void ) const = 0;
};


/*
===================================================================================

  The actual sound cache.

===================================================================================
*/

class idSoundCache {
public:
				idSoundCache();
				~idSoundCache();

	idSoundSample *		FindSound( const idStr &fname, bool loadOnDemandOnly );

	const int		GetNumObjects( void ) { return listCache.Num(); }
	const idSoundSample *	GetObject( const int index ) const;

	void			ReloadSounds( bool force );

	void			BeginLevelLoad();
	// Level-load sound residency is spread across frames so retro_run()
	// returns every frame (mirrors idImageManager). EndLevelLoadStart()
	// purges unreferenced samples and collects the referenced-but-purged
	// ones; EndLevelLoadStep() loads what the budget is good for and returns true while
	// more remain; EndLevelLoadFinish() frees empty base blocks. EndLevelLoad()
	// is kept as a blocking convenience (Start + drain-all + Finish).
	void			EndLevelLoad();
	void			EndLevelLoadStart();
	bool			EndLevelLoadStep( int &budget );
	void			EndLevelLoadFinish();

	// Lightweight defer control for the post-load warmup frames: the settle
	// frames run entity scripts that may reference (and would otherwise inline-
	// load) level sounds that fire moments into gameplay. SetDeferLoads(true)
	// makes FindSound() queue such samples into levelLoadPending instead of
	// loading inline; DrainPending() then loads them all in one controlled pass
	// before gameplay proper, so those first-moment sounds don't hitch
	// individually. Unlike BeginLevelLoad(), this does NOT touch reference
	// flags, so already-resident samples are unaffected.
	void			SetDeferLoads( bool defer ) { insideLevelLoad = defer; }
	void			DrainPending();

	void			PrintMemInfo( MemInfo_t *mi );

private:
	bool			insideLevelLoad;
	idList<idSoundSample*>	listCache;
	idList<idSoundSample*>	levelLoadPending;	// samples to Load() during the pump
	int			levelLoadCursor;	// drain position in levelLoadPending
	int			levelLoadStarted;	// how far StartLoads() is
	void			StartLoads();
	void			LoadPending( idSoundSample *sample );
	idList<idSoundSample*>	levelLoops;		// to be decoded whole
	int			levelLoopCursor;
	int			levelLoopStarted;
	bool			levelLoopsFound;
	void			FindLoops();
	void			StartLoops();
	void			LoadLoop( idSoundSample *sample );
	int					amplitudeCursor;		// next of listCache to look at for amplitudeWanted
};

#endif /* !__SND_LOCAL_H__ */
