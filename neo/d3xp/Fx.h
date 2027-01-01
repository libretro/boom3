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

#ifndef __GAME_FX_H__
#define __GAME_FX_H__

#include "renderer/RenderWorld.h"
#include "renderer/quake4_fx.h"
#include "quake4_debris.h"

#include "Entity.h"

/*
===============================================================================

  Special effects.

===============================================================================
*/

typedef struct {
	renderLight_t			renderLight;			// light presented to the renderer
	qhandle_t				lightDefHandle;			// handle to renderer light def
	renderEntity_t			renderEntity;			// used to present a model to the renderer
	int						modelDefHandle;			// handle to static renderer model
	float					delay;
	int						particleSystem;
	int						start;
	bool					soundStarted;
	bool					shakeStarted;
	bool					decalDropped;
	bool					launched;
} idFXLocalAction;

class idEntityFx : public idEntity {
public:
	CLASS_PROTOTYPE( idEntityFx );

							idEntityFx();
	virtual					~idEntityFx();

	void					Spawn( void );

	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

	virtual void			Think();
	void					Setup( const char *fx );
	void					Run( int time );
	void					Start( int time );
	void					Stop( void );
	const int				Duration( void );
	const char *			EffectName( void );
	const char *			Joint( void );
	const bool				Done();

	virtual void			WriteToSnapshot( idBitMsgDelta &msg ) const;
	virtual void			ReadFromSnapshot( const idBitMsgDelta &msg );
	virtual void			ClientPredictionThink( void );

	static idEntityFx *		StartFx( const char *fx, const idVec3 *useOrigin, const idMat3 *useAxis, idEntity *ent, bool bind );

protected:
	void					Event_Trigger( idEntity *activator );
	void					Event_ClearFx( void );

	void					CleanUp( void );
	void					CleanUpSingleAction( const idFXSingleAction& fxaction, idFXLocalAction& laction );
	void					ApplyFade( const idFXSingleAction& fxaction, idFXLocalAction& laction, const int time, const int actualStart );

	int						started;
	int						nextTriggerTime;
	const idDeclFX *		fxEffect;				// GetFX() should be called before using fxEffect as a pointer
	idList<idFXLocalAction>	actions;
	idStr					systemName;
};

/*
===============================================================================

  Quake 4's effects (*.fx) that run in the level

  They are no entities: a shot makes several of them. What one looks like is
  the renderer's (idRenderModelQuake4Fx), its sounds, lights, marks and
  shakes are made here.

===============================================================================
*/

const int QUAKE4_MAX_EFFECTS	= 384;
const int QUAKE4_MAX_PLACES		= 40;		// kept of one that is on its way
const int QUAKE4_MAX_FX_LIGHTS	= 2;		// that one effect has

typedef struct quake4Effect_s {
	int						serial;			// 0 where there is none
	idRenderModel *			model;
	idEntityPtr<idEntity>	owner;
	jointHandle_t			joint;
	idVec3					offset;			// to the owner, or its joint, or in the world
	idMat3					axis;
	bool					bound;
	bool					aims;			// points to its end
	bool					leaves;			// has particles that stay where they were born
	bool					lands;			// has some that stop at the floor
	int						keepUntil;		// a beam's, that is made as long as it is asked for
	int						seenTime;		// what it did until then has been done
	qhandle_t				entityHandle;
	qhandle_t				lightHandles[ QUAKE4_MAX_FX_LIGHTS ];
	idSoundEmitter *		sound;
	int						soundIndex;		// as a save says it, until there are any
	renderEntity_t			renderEntity;
	quake4fx_run_t			run;
	quake4fx_floor_t		ground;			// not in a save: it is found again
	quake4fx_place_t		places[ QUAKE4_MAX_PLACES ];
} quake4Effect_t;

const int QUAKE4_MAX_DEBRIS		= 96;		// pieces that fly or lie about

typedef struct quake4Debris_s {
	const idDict *			def;			// NULL where there is none
	quake4_debris_piece_t	piece;
	float					scale;
	int						trail;			// the effect behind it
	int						seenTime;
	bool					passes;			// through walls
	bool					sounded;
	qhandle_t				entityHandle;
	idSoundEmitter *		sound;
	int						soundIndex;		// as a save says it, until there are any
	renderEntity_t			renderEntity;
} quake4Debris_t;

class idQuake4Effects {
public:
							idQuake4Effects();

	void					Clear( void );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );
	// once the sounds of the save are there
	void					RestoreSounds( void );
	void					Think( void );

	static idRenderModel *	Find( const char *name );

	// each gives a handle, or 0 if there is no such effect
	int						Play( const char *name, const idVec3 &origin, const idMat3 &axis, bool loop = false, const idVec3 *end = NULL );
	int						PlayBound( const char *name, idEntity *owner, jointHandle_t joint, const idVec3 &offset, const idMat3 &axis, bool loop = false );

	void					Stop( int handle );
	void					Stop( const idEntity *owner, const char *name );
	void					SetEnd( int handle, const idVec3 &end );
	void					SetStrength( int handle, float strength );
	void					SetColor( int handle, const idVec4 &color );
	void					Keep( int handle, int msec );
	void					Aim( int handle );
	void					Move( int handle, const idVec3 &origin, const idMat3 &axis );

	// a piece that flies off and is of no consequence: a def says what it is
	// like, and life and gravity are its own if they are not below 0
	void					Throw( const idDict *def, const idVec3 &origin, const idMat3 &axis, const idVec3 &velocity, const idVec3 &spin, float life = -1.0f, float gravity = -1.0f );
	// as the def throws it itself, seen from what throws it
	void					Eject( const idDict *def, const idVec3 &origin, const idMat3 &view, const idVec3 &velocity );
	// all an effect needs later on
	static void				Precache( const char *name, int depth = 0 );
	bool					IsPlaying( int handle ) const;
	// one of that name there that goes on, or 0
	int						Playing( const char *name, const idEntity *owner, jointHandle_t joint ) const;

	// what a shot looks like where it hits
	static const char *		ImpactName( const idDict &dict, const trace_t &hit );

private:
	quake4Effect_t			effects[ QUAKE4_MAX_EFFECTS ];
	int						lastSerial;
	int						numUsed;		// none is at or after this

	quake4Debris_t			debris[ QUAKE4_MAX_DEBRIS ];

	void					FreeDebris( quake4Debris_t &one );
	void					ThinkDebris( quake4Debris_t &one );
	void					PlaceDebris( quake4Debris_t &one );
	quake4Effect_t *		Get( int handle );
	int						Start( const char *name, bool loop );
	void					Free( quake4Effect_t &effect );
	void					Place( quake4Effect_t &effect );
	void					Present( quake4Effect_t &effect );
	void					Happen( quake4Effect_t &effect );
	void					FindFloor( quake4Effect_t &effect );
	void					Land( quake4Effect_t &effect, float before, float now );
	static float			Table( const void *table, float x );
};

/*
===============================================================================

  The lamp on a gun of Quake 4, the player's or a marine's

===============================================================================
*/

class idQuake4Lamp {
public:
							idQuake4Lamp();
							~idQuake4Lamp();

	void					Setup( const idDict &def );
	bool					Works( void ) const { return light.shader != NULL; }
	bool					IsOn( void ) const { return on; }
	void					Turn( bool toOn );
	// each frame, where it is
	void					Present( const idVec3 &origin, const idMat3 &axis, bool hidden );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

private:
	bool					on;
	qhandle_t				handle;
	renderLight_t			light;
};

/*
===============================================================================

  func_fx of Quake 4

===============================================================================
*/

class idQuake4FxEntity : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4FxEntity );

							idQuake4FxEntity();
	virtual					~idQuake4FxEntity();

	void					Spawn( void );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );
	virtual void			Think( void );

private:
	int						effect;
	bool					loop;
	idEntityPtr<idEntity>	lookAt;

	void					Event_LookAtTarget( void );

	void					Start( void );
	void					Event_Start( void );
	void					Event_Stop( void );
	void					Event_Activate( idEntity *activator );
	void					Event_IsOn( void );
};

class idTeleporter : public idEntityFx {
public:
	CLASS_PROTOTYPE( idTeleporter );

private:
	// teleporters to this location
	void					Event_DoAction( idEntity *activator );
};

#endif /* !__GAME_FX_H__ */
