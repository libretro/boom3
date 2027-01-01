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

#ifndef __GAME_TARGET_H__
#define __GAME_TARGET_H__

#include "idlib/math/Interpolate.h"

#include "Entity.h"
#include "ai/quake4_ai.h"

/*
===============================================================================

idTarget

===============================================================================
*/

class idTarget : public idEntity {
public:
	CLASS_PROTOTYPE( idTarget );
};


/*
===============================================================================

idTarget_Remove

===============================================================================
*/

class idTarget_Remove : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_Remove );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_Show

===============================================================================
*/

class idTarget_Show : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_Show );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_Damage

===============================================================================
*/

class idTarget_Damage : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_Damage );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_SessionCommand

===============================================================================
*/

class idTarget_SessionCommand : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_SessionCommand );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_EndLevel

===============================================================================
*/

class idTarget_EndLevel : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_EndLevel );

private:
	void				Event_Activate( idEntity *activator );

};


/*
===============================================================================

idTarget_WaitForButton

===============================================================================
*/

class idTarget_WaitForButton : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_WaitForButton );

	void				Think( void );

private:
	void				Event_Activate( idEntity *activator );
};

/*
===============================================================================

idTarget_SetGlobalShaderTime

===============================================================================
*/

class idTarget_SetGlobalShaderTime : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_SetGlobalShaderTime );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_SetShaderParm

===============================================================================
*/

class idTarget_SetShaderParm : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_SetShaderParm );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_SetShaderTime

===============================================================================
*/

class idTarget_SetShaderTime : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_SetShaderTime );

private:
	void				Event_Activate( idEntity *activator );
};

/*
===============================================================================

idTarget_FadeEntity

===============================================================================
*/

class idTarget_FadeEntity : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_FadeEntity );

						idTarget_FadeEntity( void );

	void				Save( idSaveGame *savefile ) const;
	void				Restore( idRestoreGame *savefile );

	void				Think( void );

private:
	idVec4				fadeFrom;
	int					fadeStart;
	int					fadeEnd;

	void				Event_Activate( idEntity *activator );
};

/*
===============================================================================

idTarget_LightFadeIn

===============================================================================
*/

class idTarget_LightFadeIn : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_LightFadeIn );

private:
	void				Event_Activate( idEntity *activator );
};

/*
===============================================================================

idTarget_LightFadeOut

===============================================================================
*/

class idTarget_LightFadeOut : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_LightFadeOut );

private:
	void				Event_Activate( idEntity *activator );
};

/*
===============================================================================

idTarget_Give

===============================================================================
*/

class idTarget_Give : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_Give );

	void				Spawn( void );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_GiveEmail

===============================================================================
*/

class idTarget_GiveEmail : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_GiveEmail );

	void				Spawn( void );

private:
	void				Event_Activate( idEntity *activator );
};

/*
===============================================================================

idTarget_SetModel

===============================================================================
*/

class idTarget_SetModel : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_SetModel );

	void				Spawn( void );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_SetInfluence

===============================================================================
*/

typedef struct SavedGui_s {
	SavedGui_s() {memset(gui, 0, sizeof(idUserInterface*)*MAX_RENDERENTITY_GUI); };
	idUserInterface*	gui[MAX_RENDERENTITY_GUI];
} SavedGui_t;

class idTarget_SetInfluence : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_SetInfluence );

						idTarget_SetInfluence( void );

	void				Save( idSaveGame *savefile ) const;
	void				Restore( idRestoreGame *savefile );

	void				Spawn( void );

private:
	void				Event_Activate( idEntity *activator );
	void				Event_RestoreInfluence();
	void				Event_GatherEntities();
	void				Event_Flash( float flash, int out );
	void				Event_ClearFlash( float flash );
	void				Think( void );

	idList<int>			lightList;
	idList<int>			guiList;
	idList<int>			soundList;
	idList<int>			genericList;
	float				flashIn;
	float				flashOut;
	float				delay;
	idStr				flashInSound;
	idStr				flashOutSound;
	idEntity *			switchToCamera;
	idInterpolate<float>fovSetting;
	bool				soundFaded;
	bool				restoreOnTrigger;
	idList<SavedGui_t>	savedGuiList;
};


/*
===============================================================================

idTarget_SetKeyVal

===============================================================================
*/

class idTarget_SetKeyVal : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_SetKeyVal );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_SetFov

===============================================================================
*/

class idTarget_SetFov : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_SetFov );

	void				Save( idSaveGame *savefile ) const;
	void				Restore( idRestoreGame *savefile );

	void				Think( void );

private:
	idInterpolate<int>	fovSetting;

	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_SetPrimaryObjective

===============================================================================
*/

class idTarget_SetPrimaryObjective : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_SetPrimaryObjective );

private:
	void				Event_Activate( idEntity *activator );
};

/*
===============================================================================

idTarget_LockDoor

===============================================================================
*/

class idTarget_LockDoor: public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_LockDoor );

private:
	void				Event_Activate( idEntity *activator );
};

/*
===============================================================================

idTarget_CallObjectFunction

===============================================================================
*/

class idTarget_CallObjectFunction : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_CallObjectFunction );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_LockDoor

===============================================================================
*/

class idTarget_EnableLevelWeapons : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_EnableLevelWeapons );

private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_Tip

===============================================================================
*/

class idTarget_Tip : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_Tip );

						idTarget_Tip( void );

	void				Spawn( void );

	void				Save( idSaveGame *savefile ) const;
	void				Restore( idRestoreGame *savefile );

private:
	idVec3				playerPos;

	void				Event_Activate( idEntity *activator );
	void				Event_TipOff( void );
	void				Event_GetPlayerPos( void );
};

/*
===============================================================================

idTarget_GiveSecurity

===============================================================================
*/
class idTarget_GiveSecurity : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_GiveSecurity );
private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_RemoveWeapons

===============================================================================
*/
class idTarget_RemoveWeapons : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_RemoveWeapons );
private:
	void				Event_Activate( idEntity *activator );
};


/*
===============================================================================

idTarget_LevelTrigger

===============================================================================
*/
class idTarget_LevelTrigger : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_LevelTrigger );
private:
	void				Event_Activate( idEntity *activator );
};

/*
===============================================================================

idTarget_EnableStamina

===============================================================================
*/
class idTarget_EnableStamina : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_EnableStamina );
private:
	void				Event_Activate( idEntity *activator );
};

/*
===============================================================================

idTarget_FadeSoundClass

===============================================================================
*/
class idTarget_FadeSoundClass : public idTarget {
public:
	CLASS_PROTOTYPE( idTarget_FadeSoundClass );
private:
	void				Event_Activate( idEntity *activator );
	void				Event_RestoreVolume();
};


/*
===============================================================================

Quake 4's: what tells its characters where to stay, waits for what becomes of
them, and brings new ones

===============================================================================
*/

class idQuake4Tether : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4Tether );

	void						Spawn( void );
	void						Save( idSaveGame *savefile ) const;
	void						Restore( idRestoreGame *savefile );
	const quake4_ai_tether_t &	Tether( void ) const;
	// how far a place is out of it, or in it as a negative number
	float						Out( const idVec3 &place ) const;
	// gives it to the characters it targets, and not to who set it off
	void						TetherTargets( idEntity *activator );

private:
	mutable quake4_ai_tether_t	tether;

	void						Event_Activate( idEntity *activator );
};

// a place its characters do not go through
class idQuake4Avoid : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4Avoid );

								idQuake4Avoid();
								~idQuake4Avoid();
	static void					ImageGlobals( void );
	void						Spawn( void );
	void						Restore( idRestoreGame *savefile );

	// the first that is in the way of one of a team, or NULL
	static const idQuake4Avoid *	Find( int team, const idVec3 &from, const idVec3 &to );
	float						Radius( void ) const { return radius; }

private:
	idLinkList<idQuake4Avoid>	avoidNode;
	float						radius;
	int							team;			// or -1 for all

	void						ReadKeys( void );
};

// makes its targets leave enemies alone, or not
class idQuake4Mood : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4Mood );

private:
	void						Event_Activate( idEntity *activator );
};

// says to save, and that the way out is near
class idQuake4Notice : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4Notice );

private:
	void						Event_Activate( idEntity *activator );
	void						Event_Hide( void );
};

// ends the game: somebody who was to live has died
class idQuake4Failure : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4Failure );

private:
	void						Event_Activate( idEntity *activator );
	void						Event_Over( void );
};

// shows how its target is doing
class idQuake4BossBattle : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4BossBattle );

								idQuake4BossBattle();
	void						Save( idSaveGame *savefile ) const;
	void						Restore( idRestoreGame *savefile );
	virtual void				Think( void );

private:
	bool						on;
	float						most;
	float						shield;

	void						Event_Activate( idEntity *activator );
	void						Event_SetMaxBossHealth( float health );
	void						Event_SetShieldPercent( float percent );
	void						Event_AllowShieldBar( float allow );
	void						Event_AllowShieldWarnBar( float allow );
};

// carries off what stands or lies on it
class idQuake4Conveyor : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4Conveyor );

								idQuake4Conveyor();
	void						Spawn( void );
	void						Save( idSaveGame *savefile ) const;
	void						Restore( idRestoreGame *savefile );
	virtual void				Think( void );

private:
	idVec3						way;			// how fast, and where to

	void						Event_FindTargets( void );
};

class idQuake4AITrigger : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4AITrigger );

								idQuake4AITrigger();
	void						Spawn( void );
	void						Save( idSaveGame *savefile ) const;
	void						Restore( idRestoreGame *savefile );

private:
	idList< idEntityPtr<idEntity> >	tested;
	bool						found;

	void						Event_Begin( void );
	void						Event_Check( void );
	void						Event_Activate( idEntity *activator );
};

class idQuake4Launcher : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4Launcher );

								idQuake4Launcher();
	void						Spawn( void );
	void						Save( idSaveGame *savefile ) const;
	void						Restore( idRestoreGame *savefile );

private:
	bool						on;

	void						Event_Activate( idEntity *activator );
	void						Event_Launch( void );
};

class idQuake4Spawner : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4Spawner );

	void						Spawn( void );
	void						Save( idSaveGame *savefile ) const;
	void						Restore( idRestoreGame *savefile );

	// one more, that something thrown there brings
	void						SpawnAt( const idVec3 &origin );
	bool						IsOver( void );

private:
	quake4_ai_spawner_t			spawner;
	idList< idEntityPtr<idEntity> >	spawned;

	int							NumActive( void );
	bool						SpawnOne( const idVec3 *at );
	void						Call( const char *key, idEntity *ent );
	void						Event_Activate( idEntity *activator );
	void						Event_Check( void );
	void						Event_NumActive( void );
	void						Event_GetActive( float index );
	void						Event_RemoveNull( void );
};

#endif /* !__GAME_TARGET_H__ */
