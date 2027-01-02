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
#include "idlib/LangDict.h"
#include "renderer/ModelManager.h"

#include "gamesys/SysCvar.h"
#include "script/Script_Thread.h"
#include "Light.h"
#include "Player.h"
#include "Mover.h"
#include "Misc.h"
#include "Moveable.h"
#include "WorldSpawn.h"
#include "Sound.h"

#include "Fx.h"
#include "Projectile.h"
#include "ai/AI.h"
#include "Target.h"

/*
===============================================================================

idTarget

Invisible entities that affect other entities or the world when activated.

===============================================================================
*/

CLASS_DECLARATION( idEntity, idTarget )
END_CLASS


/*
===============================================================================

idTarget_Remove

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_Remove )
	EVENT( EV_Activate, idTarget_Remove::Event_Activate )
END_CLASS

/*
================
idTarget_Remove::Event_Activate
================
*/
void idTarget_Remove::Event_Activate( idEntity *activator ) {
	int			i;
	idEntity	*ent;

	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent ) {
			ent->PostEventMS( &EV_Remove, 0 );
		}
	}

	// delete our self when done
	PostEventMS( &EV_Remove, 0 );
}


/*
===============================================================================

idTarget_Show

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_Show )
	EVENT( EV_Activate, idTarget_Show::Event_Activate )
END_CLASS

/*
================
idTarget_Show::Event_Activate
================
*/
void idTarget_Show::Event_Activate( idEntity *activator ) {
	int			i;
	idEntity	*ent;

	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent ) {
			ent->Show();
		}
	}

	// delete our self when done
	PostEventMS( &EV_Remove, 0 );
}


/*
===============================================================================

idTarget_Damage

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_Damage )
	EVENT( EV_Activate, idTarget_Damage::Event_Activate )
END_CLASS

/*
================
idTarget_Damage::Event_Activate
================
*/
void idTarget_Damage::Event_Activate( idEntity *activator ) {
	int			i;
	const char *damage;
	idEntity *	ent;

	damage = spawnArgs.GetString( "def_damage", "damage_generic" );
	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent ) {
			ent->Damage( this, this, vec3_origin, damage, 1.0f, INVALID_JOINT );
		}
	}
}


/*
===============================================================================

idTarget_SessionCommand

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_SessionCommand )
	EVENT( EV_Activate, idTarget_SessionCommand::Event_Activate )
END_CLASS

/*
================
idTarget_SessionCommand::Event_Activate
================
*/
void idTarget_SessionCommand::Event_Activate( idEntity *activator ) {
	gameLocal.sessionCommand = spawnArgs.GetString( "command" );
}


/*
===============================================================================

idTarget_EndLevel

Just a modified form of idTarget_SessionCommand
===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_EndLevel )
	EVENT( EV_Activate,		idTarget_EndLevel::Event_Activate )
END_CLASS

/*
================
idTarget_EndLevel::Event_Activate
================
*/
void idTarget_EndLevel::Event_Activate( idEntity *activator ) {
	idStr nextMap;

	if ( spawnArgs.GetBool( "endOfGame" ) ) {
		cvarSystem->SetCVarBool( "g_nightmare", true );
		gameLocal.sessionCommand = com_quake4 ? "credits" : "disconnect";
		return;
	}

	if ( !spawnArgs.GetString( "nextMap", "", nextMap ) ) {
		gameLocal.Printf( "idTarget_SessionCommand::Event_Activate: no nextMap key\n" );
		return;
	}

	if ( spawnArgs.GetInt( "devmap", "0" ) ) {
		gameLocal.sessionCommand = "devmap ";	// only for special demos
	} else {
		gameLocal.sessionCommand = "map ";
	}

	gameLocal.sessionCommand += nextMap;
}


/*
===============================================================================

idTarget_WaitForButton

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_WaitForButton )
	EVENT( EV_Activate, idTarget_WaitForButton::Event_Activate )
END_CLASS

/*
================
idTarget_WaitForButton::Event_Activate
================
*/
void idTarget_WaitForButton::Event_Activate( idEntity *activator ) {
	if ( thinkFlags & TH_THINK ) {
		BecomeInactive( TH_THINK );
	} else {
		// always allow during cinematics
		cinematic = true;
		BecomeActive( TH_THINK );
	}
}

/*
================
idTarget_WaitForButton::Think
================
*/
void idTarget_WaitForButton::Think( void ) {
	idPlayer *player;

	if ( thinkFlags & TH_THINK ) {
		player = gameLocal.GetLocalPlayer();
		// any player's, in a co-operative game
		const idCoopMirror all( player );
		for ( int mate = 0; mate < all.numMates; mate++ ) {
			if ( !( all.mates[ mate ]->oldButtons & BUTTON_ATTACK ) && ( all.mates[ mate ]->usercmd.buttons & BUTTON_ATTACK ) ) {
				player = all.mates[ mate ];
				break;
			}
		}
		if ( player && !( player->oldButtons & BUTTON_ATTACK ) && ( player->usercmd.buttons & BUTTON_ATTACK ) ) {
			player->usercmd.buttons &= ~BUTTON_ATTACK;
			BecomeInactive( TH_THINK );
			ActivateTargets( player );
		}
	} else {
		BecomeInactive( TH_ALL );
	}
}


/*
===============================================================================

idTarget_SetGlobalShaderParm

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_SetGlobalShaderTime )
EVENT( EV_Activate,	idTarget_SetGlobalShaderTime::Event_Activate )
END_CLASS

/*
================
idTarget_SetGlobalShaderTime::Event_Activate
================
*/
void idTarget_SetGlobalShaderTime::Event_Activate( idEntity *activator ) {
	int parm = spawnArgs.GetInt( "globalParm" );
	float time = -MS2SEC( gameLocal.time );
	if ( parm >= 0 && parm < MAX_GLOBAL_SHADER_PARMS ) {
		gameLocal.globalShaderParms[parm] = time;
	}
}

/*
===============================================================================

idTarget_SetShaderParm

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_SetShaderParm )
	EVENT( EV_Activate,	idTarget_SetShaderParm::Event_Activate )
END_CLASS

/*
================
idTarget_SetShaderParm::Event_Activate
================
*/
void idTarget_SetShaderParm::Event_Activate( idEntity *activator ) {
	int			i;
	idEntity *	ent;
	float		value;
	idVec3		color;
	int			parmnum;

	// set the color on the targets
	if ( spawnArgs.GetVector( "_color", "1 1 1", color ) ) {
		for( i = 0; i < targets.Num(); i++ ) {
			ent = targets[ i ].GetEntity();
			if ( ent ) {
				ent->SetColor( color[ 0 ], color[ 1 ], color[ 2 ] );
			}
		}
	}

	// set any shader parms on the targets
	for( parmnum = 0; parmnum < MAX_ENTITY_SHADER_PARMS; parmnum++ ) {
		if ( spawnArgs.GetFloat( va( "shaderParm%d", parmnum ), "0", value ) ) {
			for( i = 0; i < targets.Num(); i++ ) {
				ent = targets[ i ].GetEntity();
				if ( ent ) {
					ent->SetShaderParm( parmnum, value );
				}
			}
			if (spawnArgs.GetBool("toggle") && (value == 0 || value == 1)) {
				int val = value;
				val ^= 1;
				value = val;
				spawnArgs.SetFloat(va("shaderParm%d", parmnum), value);
			}
		}
	}
}


/*
===============================================================================

idTarget_SetShaderTime

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_SetShaderTime )
	EVENT( EV_Activate,	idTarget_SetShaderTime::Event_Activate )
END_CLASS

/*
================
idTarget_SetShaderTime::Event_Activate
================
*/
void idTarget_SetShaderTime::Event_Activate( idEntity *activator ) {
	int			i;
	idEntity *	ent;
	float		time;

	time = -MS2SEC( gameLocal.time );
	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent ) {
			ent->SetShaderParm( SHADERPARM_TIMEOFFSET, time );
			if ( ent->IsType( idLight::Type ) ) {
				static_cast<idLight *>(ent)->SetLightParm( SHADERPARM_TIMEOFFSET, time );
			}
		}
	}
}

/*
===============================================================================

idTarget_FadeEntity

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_FadeEntity )
	EVENT( EV_Activate,				idTarget_FadeEntity::Event_Activate )
END_CLASS

/*
================
idTarget_FadeEntity::idTarget_FadeEntity
================
*/
idTarget_FadeEntity::idTarget_FadeEntity( void ) {
	fadeFrom.Zero();
	fadeStart = 0;
	fadeEnd = 0;
}

/*
================
idTarget_FadeEntity::Save
================
*/
void idTarget_FadeEntity::Save( idSaveGame *savefile ) const {
	savefile->WriteVec4( fadeFrom );
	savefile->WriteInt( fadeStart );
	savefile->WriteInt( fadeEnd );
}

/*
================
idTarget_FadeEntity::Restore
================
*/
void idTarget_FadeEntity::Restore( idRestoreGame *savefile ) {
	savefile->ReadVec4( fadeFrom );
	savefile->ReadInt( fadeStart );
	savefile->ReadInt( fadeEnd );
}

/*
================
idTarget_FadeEntity::Event_Activate
================
*/
void idTarget_FadeEntity::Event_Activate( idEntity *activator ) {
	idEntity *ent;
	int i;

	if ( !targets.Num() ) {
		return;
	}

	// always allow during cinematics
	cinematic = true;
	BecomeActive( TH_THINK );

	ent = this;
	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent ) {
			ent->GetColor( fadeFrom );
			break;
		}
	}

	fadeStart = gameLocal.time;
	fadeEnd = gameLocal.time + SEC2MS( spawnArgs.GetFloat( "fadetime" ) );
}

/*
================
idTarget_FadeEntity::Think
================
*/
void idTarget_FadeEntity::Think( void ) {
	int			i;
	idEntity	*ent;
	idVec4		color;
	idVec4		fadeTo;
	float		frac;

	if ( thinkFlags & TH_THINK ) {
		GetColor( fadeTo );
		if ( gameLocal.time >= fadeEnd ) {
			color = fadeTo;
			BecomeInactive( TH_THINK );
		} else {
			frac = ( float )( gameLocal.time - fadeStart ) / ( float )( fadeEnd - fadeStart );
			color.Lerp( fadeFrom, fadeTo, frac );
		}

		// set the color on the targets
		for( i = 0; i < targets.Num(); i++ ) {
			ent = targets[ i ].GetEntity();
			if ( ent ) {
				ent->SetColor( color );
			}
		}
	} else {
		BecomeInactive( TH_ALL );
	}
}

/*
===============================================================================

idTarget_LightFadeIn

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_LightFadeIn )
	EVENT( EV_Activate,				idTarget_LightFadeIn::Event_Activate )
END_CLASS

/*
================
idTarget_LightFadeIn::Event_Activate
================
*/
void idTarget_LightFadeIn::Event_Activate( idEntity *activator ) {
	idEntity *ent;
	idLight *light;
	int i;
	float time;

	if ( !targets.Num() ) {
		return;
	}

	time = spawnArgs.GetFloat( "fadetime" );
	ent = this;
	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( !ent ) {
			continue;
		}
		if ( ent->IsType( idLight::Type ) ) {
			light = static_cast<idLight *>( ent );
			light->FadeIn( time );
		} else {
			gameLocal.Printf( "'%s' targets non-light '%s'", name.c_str(), ent->GetName() );
		}
	}
}

/*
===============================================================================

idTarget_LightFadeOut

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_LightFadeOut )
	EVENT( EV_Activate,				idTarget_LightFadeOut::Event_Activate )
END_CLASS

/*
================
idTarget_LightFadeOut::Event_Activate
================
*/
void idTarget_LightFadeOut::Event_Activate( idEntity *activator ) {
	idEntity *ent;
	idLight *light;
	int i;
	float time;

	if ( !targets.Num() ) {
		return;
	}

	time = spawnArgs.GetFloat( "fadetime" );
	ent = this;
	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( !ent ) {
			continue;
		}
		if ( ent->IsType( idLight::Type ) ) {
			light = static_cast<idLight *>( ent );
			light->FadeOut( time );
		} else {
			gameLocal.Printf( "'%s' targets non-light '%s'", name.c_str(), ent->GetName() );
		}
	}
}

/*
===============================================================================

idTarget_Give

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_Give )
	EVENT( EV_Activate,				idTarget_Give::Event_Activate )
END_CLASS

/*
================
idTarget_Give::Spawn
================
*/
void idTarget_Give::Spawn( void ) {
	if ( spawnArgs.GetBool( "onSpawn" ) ) {
		PostEventMS( &EV_Activate, 50, this );
	}
}

/*
================
idTarget_Give::Event_Activate
================
*/
void idTarget_Give::Event_Activate( idEntity *activator ) {

	if ( spawnArgs.GetBool( "development" ) && developer.GetInteger() == 0 ) {
		return;
	}

	static int giveNum = 0;
	idPlayer *player = gameLocal.GetLocalPlayer();
	if ( player ) {
		const idKeyValue *kv = spawnArgs.MatchPrefix( "item", NULL );
		while ( kv ) {
			const idDict *dict = gameLocal.FindEntityDefDict( kv->GetValue(), false );
			if ( dict ) {
				idDict d2;
				d2.Copy( *dict );
				d2.Set( "name", va( "givenitem_%i", giveNum++ ) );
				idEntity *ent = NULL;
				if ( gameLocal.SpawnEntityDef( d2, &ent ) && ent && ent->IsType( idItem::Type ) ) {
					idItem *item = static_cast<idItem*>(ent);
					item->GiveToPlayer( gameLocal.GetLocalPlayer() );
				}
			}
			kv = spawnArgs.MatchPrefix( "item", kv );
		}
	}
}

/*
===============================================================================

idTarget_GiveEmail

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_GiveEmail )
EVENT( EV_Activate,				idTarget_GiveEmail::Event_Activate )
END_CLASS

/*
================
idTarget_GiveEmail::Spawn
================
*/
void idTarget_GiveEmail::Spawn( void ) {
}

/*
================
idTarget_GiveEmail::Event_Activate
================
*/
void idTarget_GiveEmail::Event_Activate( idEntity *activator ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	const idDeclPDA *pda = player->GetPDA();
	if ( pda ) {
		player->GiveEmail( spawnArgs.GetString( "email" ) );
	} else {
		player->ShowTip( spawnArgs.GetString( "text_infoTitle" ), spawnArgs.GetString( "text_PDANeeded" ), true );
	}
}


/*
===============================================================================

idTarget_SetModel

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_SetModel )
	EVENT( EV_Activate,	idTarget_SetModel::Event_Activate )
END_CLASS

/*
================
idTarget_SetModel::Spawn
================
*/
void idTarget_SetModel::Spawn( void ) {
	const char *model;

	model = spawnArgs.GetString( "newmodel" );
	if ( declManager->FindType( DECL_MODELDEF, model, false ) == NULL ) {
		// precache the render model
		renderModelManager->FindModel( model );
		// precache .cm files only
		collisionModelManager->LoadModel( model, true );
	}
}

/*
================
idTarget_SetModel::Event_Activate
================
*/
void idTarget_SetModel::Event_Activate( idEntity *activator ) {
	for( int i = 0; i < targets.Num(); i++ ) {
		idEntity *ent = targets[ i ].GetEntity();
		if ( ent ) {
			ent->SetModel( spawnArgs.GetString( "newmodel" ) );
		}
	}
}


/*
===============================================================================

idTarget_SetInfluence

===============================================================================
*/

const idEventDef EV_RestoreInfluence( "<RestoreInfluece>" );
const idEventDef EV_GatherEntities( "<GatherEntities>" );
const idEventDef EV_Flash( "<Flash>", "fd" );
const idEventDef EV_ClearFlash( "<ClearFlash>", "f" );

CLASS_DECLARATION( idTarget, idTarget_SetInfluence )
	EVENT( EV_Activate,	idTarget_SetInfluence::Event_Activate )
	EVENT( EV_RestoreInfluence,	idTarget_SetInfluence::Event_RestoreInfluence )
	EVENT( EV_GatherEntities, idTarget_SetInfluence::Event_GatherEntities )
	EVENT( EV_Flash, idTarget_SetInfluence::Event_Flash )
	EVENT( EV_ClearFlash, idTarget_SetInfluence::Event_ClearFlash )
END_CLASS

/*
================
idTarget_SetInfluence::idTarget_SetInfluence
================
*/
idTarget_SetInfluence::idTarget_SetInfluence( void ) {
	flashIn = 0.0f;
	flashOut = 0.0f;
	delay = 0.0f;
	switchToCamera = NULL;
	soundFaded = false;
	restoreOnTrigger = false;
}

/*
================
idTarget_SetInfluence::Save
================
*/
void idTarget_SetInfluence::Save( idSaveGame *savefile ) const {
	int i;

	savefile->WriteInt( lightList.Num() );
	for( i = 0; i < lightList.Num(); i++ ) {
		savefile->WriteInt( lightList[ i ] );
	}

	savefile->WriteInt( guiList.Num() );
	for( i = 0; i < guiList.Num(); i++ ) {
		savefile->WriteInt( guiList[ i ] );
	}

	savefile->WriteInt( soundList.Num() );
	for( i = 0; i < soundList.Num(); i++ ) {
		savefile->WriteInt( soundList[ i ] );
	}

	savefile->WriteInt( genericList.Num() );
	for( i = 0; i < genericList.Num(); i++ ) {
		savefile->WriteInt( genericList[ i ] );
	}

	savefile->WriteFloat( flashIn );
	savefile->WriteFloat( flashOut );

	savefile->WriteFloat( delay );

	savefile->WriteString( flashInSound );
	savefile->WriteString( flashOutSound );

	savefile->WriteObject( switchToCamera );

	savefile->WriteFloat( fovSetting.GetStartTime() );
	savefile->WriteFloat( fovSetting.GetDuration() );
	savefile->WriteFloat( fovSetting.GetStartValue() );
	savefile->WriteFloat( fovSetting.GetEndValue() );

	savefile->WriteBool( soundFaded );
	savefile->WriteBool( restoreOnTrigger );

	savefile->WriteInt( savedGuiList.Num() );
	for( i = 0; i < savedGuiList.Num(); i++ )
	{
		for(int j = 0; j < MAX_RENDERENTITY_GUI; j++)
			savefile->WriteUserInterface(savedGuiList[i].gui[j], savedGuiList[i].gui[j] ? savedGuiList[i].gui[j]->IsUniqued() : false);
	}
}

/*
================
idTarget_SetInfluence::Restore
================
*/
void idTarget_SetInfluence::Restore( idRestoreGame *savefile ) {
	int i, num;
	int itemNum;
	float set;

	savefile->ReadInt( num );
	for( i = 0; i < num; i++ ) {
		savefile->ReadInt( itemNum );
		lightList.Append( itemNum );
	}

	savefile->ReadInt( num );
	for( i = 0; i < num; i++ ) {
		savefile->ReadInt( itemNum );
		guiList.Append( itemNum );
	}

	savefile->ReadInt( num );
	for( i = 0; i < num; i++ ) {
		savefile->ReadInt( itemNum );
		soundList.Append( itemNum );
	}

	savefile->ReadInt( num );
	for ( i = 0; i < num; i++ ) {
		savefile->ReadInt( itemNum );
		genericList.Append( itemNum );
	}

	savefile->ReadFloat( flashIn );
	savefile->ReadFloat( flashOut );

	savefile->ReadFloat( delay );

	savefile->ReadString( flashInSound );
	savefile->ReadString( flashOutSound );

	savefile->ReadObject( reinterpret_cast<idClass *&>( switchToCamera ) );

	savefile->ReadFloat( set );
	fovSetting.SetStartTime( set );
	savefile->ReadFloat( set );
	fovSetting.SetDuration( set );
	savefile->ReadFloat( set );
	fovSetting.SetStartValue( set );
	savefile->ReadFloat( set );
	fovSetting.SetEndValue( set );

	savefile->ReadBool( soundFaded );
	savefile->ReadBool( restoreOnTrigger );

	savefile->ReadInt( num );
	for( i = 0; i < num; i++ ) {
		SavedGui_t temp;
		for(int j = 0; j < MAX_RENDERENTITY_GUI; j++)
			savefile->ReadUserInterface(temp.gui[j]);
		savedGuiList.Append( temp );
	}
}

/*
================
idTarget_SetInfluence::Spawn
================
*/
void idTarget_SetInfluence::Spawn() {
	PostEventMS( &EV_GatherEntities, 0 );
	flashIn = spawnArgs.GetFloat( "flashIn", "0" );
	flashOut = spawnArgs.GetFloat( "flashOut", "0" );
	flashInSound = spawnArgs.GetString( "snd_flashin" );
	flashOutSound = spawnArgs.GetString( "snd_flashout" );
	delay = spawnArgs.GetFloat( "delay" );
	soundFaded = false;
	restoreOnTrigger = false;

	// always allow during cinematics
	cinematic = true;
}

/*
================
idTarget_SetInfluence::Event_Flash
================
*/
void idTarget_SetInfluence::Event_Flash( float flash, int out ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	player->playerView.Fade( idVec4( 1, 1, 1, 1 ), flash );
	const idCoopMirror all( player );
	const idSoundShader *shader = NULL;
	if ( !out && flashInSound.Length() ){
		shader = declManager->FindSound( flashInSound );
		player->StartSoundShader( shader, SND_CHANNEL_VOICE, 0, false, NULL );
		for ( int mate = 0; mate < all.numMates; mate++ ) {
			all.mates[ mate ]->StartSoundShader( shader, SND_CHANNEL_VOICE, 0, false, NULL );
		}
	} else if ( out && ( flashOutSound.Length() || flashInSound.Length() ) ) {
		shader = declManager->FindSound( flashOutSound.Length() ? flashOutSound : flashInSound );
		player->StartSoundShader( shader, SND_CHANNEL_VOICE, 0, false, NULL );
		for ( int mate = 0; mate < all.numMates; mate++ ) {
			all.mates[ mate ]->StartSoundShader( shader, SND_CHANNEL_VOICE, 0, false, NULL );
		}
	}
	PostEventSec( &EV_ClearFlash, flash, flash );
}


/*
================
idTarget_SetInfluence::Event_ClearFlash
================
*/
void idTarget_SetInfluence::Event_ClearFlash( float flash ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	player->playerView.Fade( vec4_zero , flash );
}
/*
================
idTarget_SetInfluence::Event_GatherEntities
================
*/
void idTarget_SetInfluence::Event_GatherEntities() {
	int i, listedEntities;
	idEntity *entityList[ MAX_GENTITIES ];

	bool lights = spawnArgs.GetBool( "effect_lights" );
	bool sounds = spawnArgs.GetBool( "effect_sounds" );
	bool guis = spawnArgs.GetBool( "effect_guis" );
	bool models = spawnArgs.GetBool( "effect_models" );
	bool vision = spawnArgs.GetBool( "effect_vision" );
	bool targetsOnly = spawnArgs.GetBool( "targetsOnly" );

	lightList.Clear();
	guiList.Clear();
	soundList.Clear();
	savedGuiList.Clear();

	if ( spawnArgs.GetBool( "effect_all" ) )
		lights = sounds = guis = models = vision = true;

	if ( targetsOnly ) {
		listedEntities = targets.Num();
		for ( i = 0; i < listedEntities; i++ )
			entityList[i] = targets[i].GetEntity();
	} else {
		float radius = spawnArgs.GetFloat( "radius" );
		listedEntities = gameLocal.EntitiesWithinRadius( GetPhysics()->GetOrigin(), radius, entityList, MAX_GENTITIES );
	}

	for( i = 0; i < listedEntities; i++ ) {
		idEntity *ent = entityList[ i ];
		if ( ent ) {
			if ( lights && ent->IsType( idLight::Type ) && ent->spawnArgs.FindKey( "color_demonic" ) ) {
				lightList.Append( ent->entityNumber );
				continue;
			}
			if ( sounds && ent->IsType( idSound::Type ) && ent->spawnArgs.FindKey( "snd_demonic" ) ) {
				soundList.Append( ent->entityNumber );
				continue;
			}
			if ( guis && ent->GetRenderEntity() && ent->GetRenderEntity()->gui[ 0 ] && ent->spawnArgs.FindKey( "gui_demonic" ) ) {
				guiList.Append( ent->entityNumber );
				SavedGui_t temp;
				savedGuiList.Append(temp);
				continue;
			}
			if ( ent->IsType( idStaticEntity::Type ) && ent->spawnArgs.FindKey( "color_demonic" ) ) {
				genericList.Append( ent->entityNumber );
				continue;
			}
		}
	}
	idStr temp;
	temp = spawnArgs.GetString( "switchToView" );
	switchToCamera = ( temp.Length() ) ? gameLocal.FindEntity( temp ) : NULL;

}

/*
================
idTarget_SetInfluence::Event_Activate
================
*/
void idTarget_SetInfluence::Event_Activate( idEntity *activator ) {
	int i, j;
	idEntity *ent;
	idLight *light;
	idSound *sound;
	idStaticEntity *generic;
	const char *parm;
	const char *skin;
	bool update;
	idVec3 color;
	idVec4 colorTo;
	idPlayer *player;

	player = gameLocal.GetLocalPlayer();

	if ( spawnArgs.GetBool( "triggerActivate" ) ) {
		if ( restoreOnTrigger ) {
			ProcessEvent( &EV_RestoreInfluence );
			restoreOnTrigger = false;
			return;
		}
		restoreOnTrigger = true;
	}

	float fadeTime = spawnArgs.GetFloat( "fadeWorldSounds" );

	if ( delay > 0.0f ) {
		PostEventSec( &EV_Activate, delay, activator );
		delay = 0.0f;
		// start any sound fading now
		if ( fadeTime ) {
			gameSoundWorld->FadeSoundClasses( 0, -40.0f, fadeTime );
			soundFaded = true;
		}
		return;
	} else if ( fadeTime && !soundFaded ) {
		gameSoundWorld->FadeSoundClasses( 0, -40.0f, fadeTime );
		soundFaded = true;
	}

	if ( spawnArgs.GetBool( "triggerTargets" ) ) {
		ActivateTargets( activator );
	}

	if ( flashIn ) {
		PostEventSec( &EV_Flash, 0.0f, flashIn, 0 );
	}

	parm = spawnArgs.GetString( "snd_influence" );
	if ( parm && *parm ) {
		PostEventSec( &EV_StartSoundShader, flashIn, parm, SND_CHANNEL_ANY );
	}

	if ( switchToCamera ) {
		switchToCamera->PostEventSec( &EV_Activate, flashIn + 0.05f, this );
	}

	int fov = spawnArgs.GetInt( "fov" );
	if ( fov ) {
		fovSetting.Init( gameLocal.time, SEC2MS( spawnArgs.GetFloat( "fovTime" ) ), player->DefaultFov(), fov );
		BecomeActive( TH_THINK );
	}
	if ( com_quake4 && spawnArgs.GetFloat( "fov_initial" ) > 0.0f ) {
		// back to what it is, unless that is said too
		fovSetting.Init( gameLocal.time, SEC2MS( spawnArgs.GetFloat( "fovTime" ) ), spawnArgs.GetFloat( "fov_initial" ), fov ? fov : player->DefaultFov() );
		BecomeActive( TH_THINK );
	}

	for ( i = 0; i < genericList.Num(); i++ ) {
		ent = gameLocal.entities[genericList[i]];
		if ( ent == NULL ) {
			continue;
		}
		generic = static_cast<idStaticEntity*>( ent );
		color = generic->spawnArgs.GetVector( "color_demonic" );
		colorTo.Set( color.x, color.y, color.z, 1.0f );
		generic->Fade( colorTo, spawnArgs.GetFloat( "fade_time", "0.25" ) );
	}

	for ( i = 0; i < lightList.Num(); i++ ) {
		ent = gameLocal.entities[lightList[i]];
		if ( ent == NULL || !ent->IsType( idLight::Type ) ) {
			continue;
		}
		light = static_cast<idLight *>(ent);
		parm = light->spawnArgs.GetString( "mat_demonic" );
		if ( parm && *parm ) {
			light->SetShader( parm );
		}

		color = light->spawnArgs.GetVector( "_color" );
		color = light->spawnArgs.GetVector( "color_demonic", color.ToString() );
		colorTo.Set( color.x, color.y, color.z, 1.0f );
		light->Fade( colorTo, spawnArgs.GetFloat( "fade_time", "0.25" ) );
	}

	for ( i = 0; i < soundList.Num(); i++ ) {
		ent = gameLocal.entities[soundList[i]];
		if ( ent == NULL || !ent->IsType( idSound::Type ) ) {
			continue;
		}
		sound = static_cast<idSound *>(ent);
		parm = sound->spawnArgs.GetString( "snd_demonic" );
		if ( parm && *parm ) {
			if ( sound->spawnArgs.GetBool( "overlayDemonic" ) ) {
				sound->StartSound( "snd_demonic", SND_CHANNEL_DEMONIC, 0, false, NULL );
			} else {
				sound->StopSound( SND_CHANNEL_ANY, false );
				sound->SetSound( parm );
			}
		}
	}

	for ( i = 0; i < guiList.Num(); i++ ) {
		ent = gameLocal.entities[guiList[i]];
		if ( ent == NULL || ent->GetRenderEntity() == NULL ) {
			continue;
		}
		update = false;

		for ( j = 0; j < MAX_RENDERENTITY_GUI; j++ ) {
			if ( ent->GetRenderEntity()->gui[ j ] && ent->spawnArgs.FindKey( j == 0 ? "gui_demonic" : va( "gui_demonic%d", j+1 ) ) ) {
				//Backup the old one
				savedGuiList[i].gui[j] = ent->GetRenderEntity()->gui[ j ];
				ent->GetRenderEntity()->gui[ j ] = uiManager->FindGui( ent->spawnArgs.GetString( j == 0 ? "gui_demonic" : va( "gui_demonic%d", j+1 ) ), true );
				update = true;
			}
		}

		if ( update ) {
			ent->UpdateVisuals();
			ent->Present();
		}
	}

	player->SetInfluenceLevel( spawnArgs.GetInt( "influenceLevel" ) );

	int snapAngle = spawnArgs.GetInt( "snapAngle" );
	if ( snapAngle ) {
		idAngles ang( 0, snapAngle, 0 );
		player->SetViewAngles( ang );
		player->SetAngles( ang );
	}

	if ( spawnArgs.GetBool( "effect_vision" ) ) {
		parm = spawnArgs.GetString( "mtrVision" );
		skin = spawnArgs.GetString( "skinVision" );
		player->SetInfluenceView( parm, skin, spawnArgs.GetInt( "visionRadius" ), this );
	}

	parm = spawnArgs.GetString( "mtrWorld" );
	if ( parm && *parm ) {
		gameLocal.SetGlobalMaterial( declManager->FindMaterial( parm ) );
	}

	if ( !restoreOnTrigger ) {
		PostEventMS( &EV_RestoreInfluence, SEC2MS( spawnArgs.GetFloat( "time" ) ) );
	}
}

/*
================
idTarget_SetInfluence::Think
================
*/
void idTarget_SetInfluence::Think( void ) {
	if ( thinkFlags & TH_THINK ) {
		idPlayer *player = gameLocal.GetLocalPlayer();
		player->SetInfluenceFov( fovSetting.GetCurrentValue( gameLocal.time ) );
		if ( fovSetting.IsDone( gameLocal.time ) ) {
			if ( !spawnArgs.GetBool( "leaveFOV" ) ) {
				player->SetInfluenceFov( 0 );
			}
			BecomeInactive( TH_THINK );
		}
	} else {
		BecomeInactive( TH_ALL );
	}
}


/*
================
idTarget_SetInfluence::Event_RestoreInfluence
================
*/
void idTarget_SetInfluence::Event_RestoreInfluence() {
	int i, j;
	idEntity *ent;
	idLight *light;
	idSound *sound;
	idStaticEntity *generic;
	bool update;
	idVec3 color;
	idVec4 colorTo;

	if ( flashOut ) {
		PostEventSec( &EV_Flash, 0.0f, flashOut, 1 );
	}

	if ( switchToCamera ) {
		switchToCamera->PostEventMS( &EV_Activate, 0.0f, this );
	}

	for ( i = 0; i < genericList.Num(); i++ ) {
		ent = gameLocal.entities[genericList[i]];
		if ( ent == NULL ) {
			continue;
		}
		generic = static_cast<idStaticEntity*>( ent );
		colorTo.Set( 1.0f, 1.0f, 1.0f, 1.0f );
		generic->Fade( colorTo, spawnArgs.GetFloat( "fade_time", "0.25" ) );
	}

	for ( i = 0; i < lightList.Num(); i++ ) {
		ent = gameLocal.entities[lightList[i]];
		if ( ent == NULL || !ent->IsType( idLight::Type ) ) {
			continue;
		}
		light = static_cast<idLight *>(ent);
		if ( !light->spawnArgs.GetBool( "leave_demonic_mat" ) ) {
			const char *texture = light->spawnArgs.GetString( "texture", "lights/squarelight1" );
			light->SetShader( texture );
		}
		color = light->spawnArgs.GetVector( "_color" );
		colorTo.Set( color.x, color.y, color.z, 1.0f );
		light->Fade( colorTo, spawnArgs.GetFloat( "fade_time", "0.25" ) );
	}

	for ( i = 0; i < soundList.Num(); i++ ) {
		ent = gameLocal.entities[soundList[i]];
		if ( ent == NULL || !ent->IsType( idSound::Type ) ) {
			continue;
		}
		sound = static_cast<idSound *>(ent);
		sound->StopSound( SND_CHANNEL_ANY, false );
		sound->SetSound( sound->spawnArgs.GetString( "s_shader" ) );
	}

	for ( i = 0; i < guiList.Num(); i++ ) {
		ent = gameLocal.entities[guiList[i]];
		if ( ent == NULL || GetRenderEntity() == NULL ) {
			continue;
		}
		update = false;
		for( j = 0; j < MAX_RENDERENTITY_GUI; j++ ) {
			if ( ent->GetRenderEntity()->gui[ j ] ) {
				ent->GetRenderEntity()->gui[ j ] = savedGuiList[i].gui[j];
				update = true;
			}
		}
		if ( update ) {
			ent->UpdateVisuals();
			ent->Present();
		}
	}

	idPlayer *player = gameLocal.GetLocalPlayer();
	player->SetInfluenceLevel( 0 );
	player->SetInfluenceView( NULL, NULL, 0.0f, NULL );
	player->SetInfluenceFov( 0 );
	gameLocal.SetGlobalMaterial( NULL );
	float fadeTime = spawnArgs.GetFloat( "fadeWorldSounds" );
	if ( fadeTime ) {
		gameSoundWorld->FadeSoundClasses( 0, 0.0f, fadeTime / 2.0f );
	}

}

/*
===============================================================================

idTarget_SetKeyVal

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_SetKeyVal )
	EVENT( EV_Activate,	idTarget_SetKeyVal::Event_Activate )
END_CLASS

/*
================
idTarget_SetKeyVal::Event_Activate
================
*/
void idTarget_SetKeyVal::Event_Activate( idEntity *activator ) {
	int i;
	idStr key, val;
	idEntity *ent;
	const idKeyValue *kv;
	int n;

	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent ) {
			kv = spawnArgs.MatchPrefix("keyval");
			while ( kv ) {
				n = kv->GetValue().Find( ";" );
				if ( n > 0 ) {
					key = kv->GetValue().Left( n );
					val = kv->GetValue().Right( kv->GetValue().Length() - n - 1 );
					ent->spawnArgs.Set( key, val );
					for ( int j = 0; j < MAX_RENDERENTITY_GUI; j++ ) {
						if ( ent->GetRenderEntity()->gui[ j ] ) {
							if ( idStr::Icmpn( key, "gui_", 4 ) == 0 ) {
								ent->GetRenderEntity()->gui[ j ]->SetStateString( key, val );
								ent->GetRenderEntity()->gui[ j ]->StateChanged( gameLocal.time );
							}
						}
					}
				}
				kv = spawnArgs.MatchPrefix( "keyval", kv );
			}
			ent->UpdateChangeableSpawnArgs( NULL );
			ent->UpdateVisuals();
			ent->Present();
		}
	}
}

/*
===============================================================================

idTarget_SetFov

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_SetFov )
	EVENT( EV_Activate,	idTarget_SetFov::Event_Activate )
END_CLASS


/*
================
idTarget_SetFov::Save
================
*/
void idTarget_SetFov::Save( idSaveGame *savefile ) const {

	savefile->WriteFloat( fovSetting.GetStartTime() );
	savefile->WriteFloat( fovSetting.GetDuration() );
	savefile->WriteFloat( fovSetting.GetStartValue() );
	savefile->WriteFloat( fovSetting.GetEndValue() );
}

/*
================
idTarget_SetFov::Restore
================
*/
void idTarget_SetFov::Restore( idRestoreGame *savefile ) {
	float setting;

	savefile->ReadFloat( setting );
	fovSetting.SetStartTime( setting );
	savefile->ReadFloat( setting );
	fovSetting.SetDuration( setting );
	savefile->ReadFloat( setting );
	fovSetting.SetStartValue( setting );
	savefile->ReadFloat( setting );
	fovSetting.SetEndValue( setting );

	fovSetting.GetCurrentValue( gameLocal.time );
}

/*
================
idTarget_SetFov::Event_Activate
================
*/
void idTarget_SetFov::Event_Activate( idEntity *activator ) {
	// always allow during cinematics
	cinematic = true;

	idPlayer *player = gameLocal.GetLocalPlayer();
	fovSetting.Init( gameLocal.time, SEC2MS( spawnArgs.GetFloat( "time" ) ), player ? player->DefaultFov() : g_fov.GetFloat(), spawnArgs.GetFloat( "fov" ) );
	BecomeActive( TH_THINK );
}

/*
================
idTarget_SetFov::Think
================
*/
void idTarget_SetFov::Think( void ) {
	if ( thinkFlags & TH_THINK ) {
		idPlayer *player = gameLocal.GetLocalPlayer();
		player->SetInfluenceFov( fovSetting.GetCurrentValue( gameLocal.time ) );
		if ( fovSetting.IsDone( gameLocal.time ) ) {
			player->SetInfluenceFov( 0.0f );
			BecomeInactive( TH_THINK );
		}
	} else {
		BecomeInactive( TH_ALL );
	}
}


/*
===============================================================================

idTarget_SetPrimaryObjective

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_SetPrimaryObjective )
	EVENT( EV_Activate,	idTarget_SetPrimaryObjective::Event_Activate )
END_CLASS

/*
================
idTarget_SetPrimaryObjective::Event_Activate
================
*/
void idTarget_SetPrimaryObjective::Event_Activate( idEntity *activator ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	const idCoopMirror all( player );
	const char *text = spawnArgs.GetString( "text", Engine_LanguageDict()->GetString( "#str_04253" ) );
	if ( player && player->objectiveSystem ) {
		player->objectiveSystem->SetStateString( "missionobjective", text );
	}
	for ( int mate = 0; mate < all.numMates; mate++ ) {
		if ( all.mates[ mate ]->objectiveSystem ) {
			all.mates[ mate ]->objectiveSystem->SetStateString( "missionobjective", text );
		}
	}
}

/*
===============================================================================

idTarget_LockDoor

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_LockDoor )
	EVENT( EV_Activate,	idTarget_LockDoor::Event_Activate )
END_CLASS

/*
================
idTarget_LockDoor::Event_Activate
================
*/
void idTarget_LockDoor::Event_Activate( idEntity *activator ) {
	int i;
	idEntity *ent;
	int lock;

	lock = spawnArgs.GetInt( "locked", "1" );
	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent && ent->IsType( idDoor::Type ) ) {
			if ( static_cast<idDoor *>( ent )->IsLocked() ) {
				static_cast<idDoor *>( ent )->Lock( 0 );
			} else {
				static_cast<idDoor *>( ent )->Lock( lock );
			}
		}
	}
}

/*
===============================================================================

idTarget_CallObjectFunction

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_CallObjectFunction )
	EVENT( EV_Activate,	idTarget_CallObjectFunction::Event_Activate )
END_CLASS

/*
================
idTarget_CallObjectFunction::Event_Activate
================
*/
void idTarget_CallObjectFunction::Event_Activate( idEntity *activator ) {
	int					i;
	idEntity			*ent;
	const function_t	*func;
	const char			*funcName;
	idThread			*thread;

	funcName = spawnArgs.GetString( "call" );
	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent && ent->scriptObject.HasObject() ) {
			func = ent->scriptObject.GetFunction( funcName );
			if ( !func ) {
				gameLocal.Error( "Function '%s' not found on entity '%s' for function call from '%s'", funcName, ent->name.c_str(), name.c_str() );
			}
			if ( func->type->NumParameters() != 1 ) {
				gameLocal.Error( "Function '%s' on entity '%s' has the wrong number of parameters for function call from '%s'", funcName, ent->name.c_str(), name.c_str() );
			}
			if ( !ent->scriptObject.GetTypeDef()->Inherits( func->type->GetParmType( 0 ) ) ) {
				gameLocal.Error( "Function '%s' on entity '%s' is the wrong type for function call from '%s'", funcName, ent->name.c_str(), name.c_str() );
			}
			// create a thread and call the function
			thread = new idThread();
			thread->CallFunction( ent, func, true );
			thread->Start();
		}
	}
}


/*
===============================================================================

idTarget_EnableLevelWeapons

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_EnableLevelWeapons )
	EVENT( EV_Activate,	idTarget_EnableLevelWeapons::Event_Activate )
END_CLASS

/*
================
idTarget_EnableLevelWeapons::Event_Activate
================
*/
void idTarget_EnableLevelWeapons::Event_Activate( idEntity *activator ) {
	int i;
	const char *weap;

	gameLocal.world->spawnArgs.SetBool( "no_Weapons", spawnArgs.GetBool( "disable" ) );

	if ( spawnArgs.GetBool( "disable" ) ) {
		for( i = 0; i < gameLocal.numClients; i++ ) {
			if ( gameLocal.entities[ i ] ) {
				gameLocal.entities[ i ]->ProcessEvent( &EV_Player_DisableWeapon );
			}
		}
	} else {
		weap = spawnArgs.GetString( "weapon" );
		for( i = 0; i < gameLocal.numClients; i++ ) {
			if ( gameLocal.entities[ i ] ) {
				gameLocal.entities[ i ]->ProcessEvent( &EV_Player_EnableWeapon );
				if ( weap && weap[ 0 ] ) {
					gameLocal.entities[ i ]->PostEventSec( &EV_Player_SelectWeapon, 0.5f, weap );
				}
			}
		}
	}
}

/*
===============================================================================

idTarget_Tip

===============================================================================
*/

const idEventDef EV_TipOff( "<TipOff>" );
extern const idEventDef EV_GetPlayerPos( "<getplayerpos>" );

CLASS_DECLARATION( idTarget, idTarget_Tip )
	EVENT( EV_Activate,		idTarget_Tip::Event_Activate )
	EVENT( EV_TipOff,		idTarget_Tip::Event_TipOff )
	EVENT( EV_GetPlayerPos,	idTarget_Tip::Event_GetPlayerPos )
END_CLASS


/*
================
idTarget_Tip::idTarget_Tip
================
*/
idTarget_Tip::idTarget_Tip( void ) {
	playerPos.Zero();
}

/*
================
idTarget_Tip::Spawn
================
*/
void idTarget_Tip::Spawn( void ) {
}

/*
================
idTarget_Tip::Save
================
*/
void idTarget_Tip::Save( idSaveGame *savefile ) const {
	savefile->WriteVec3( playerPos );
}

/*
================
idTarget_Tip::Restore
================
*/
void idTarget_Tip::Restore( idRestoreGame *savefile ) {
	savefile->ReadVec3( playerPos );
}

/*
================
idTarget_Tip::Event_Activate
================
*/
void idTarget_Tip::Event_GetPlayerPos( void ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	if ( player ) {
		playerPos = player->GetPhysics()->GetOrigin();
		PostEventMS( &EV_TipOff, 100 );
	}
}

/*
================
idTarget_Tip::Event_Activate
================
*/
void idTarget_Tip::Event_Activate( idEntity *activator ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	if ( player ) {
		if ( player->IsTipVisible() ) {
			PostEventSec( &EV_Activate, 5.1f, activator );
			return;
		}
		player->ShowTip( spawnArgs.GetString( "text_title" ), spawnArgs.GetString( "text_tip" ), false );
		PostEventMS( &EV_GetPlayerPos, 2000 );
	}
}

/*
================
idTarget_Tip::Event_TipOff
================
*/
void idTarget_Tip::Event_TipOff( void ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	if ( player ) {
		idVec3 v = player->GetPhysics()->GetOrigin() - playerPos;
		if ( v.Length() > 96.0f ) {
			player->HideTip();
		} else {
			PostEventMS( &EV_TipOff, 100 );
		}
	}
}


/*
===============================================================================

idTarget_GiveSecurity

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_GiveSecurity )
EVENT( EV_Activate,	idTarget_GiveSecurity::Event_Activate )
END_CLASS

/*
================
idTarget_GiveEmail::Event_Activate
================
*/
void idTarget_GiveSecurity::Event_Activate( idEntity *activator ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	if ( player ) {
		player->GiveSecurity( spawnArgs.GetString( "text_security" ) );
	}
}


/*
===============================================================================

idTarget_RemoveWeapons

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_RemoveWeapons )
EVENT( EV_Activate,	idTarget_RemoveWeapons::Event_Activate )
END_CLASS

/*
================
idTarget_RemoveWeapons::Event_Activate
================
*/
void idTarget_RemoveWeapons::Event_Activate( idEntity *activator ) {
	for( int i = 0; i < gameLocal.numClients; i++ ) {
		if ( gameLocal.entities[ i ] ) {
			idPlayer *player = static_cast< idPlayer* >( gameLocal.entities[i] );
			const idKeyValue *kv = spawnArgs.MatchPrefix( "weapon", NULL );
			while ( kv ) {
				player->RemoveWeapon( kv->GetValue() );
				kv = spawnArgs.MatchPrefix( "weapon", kv );
			}
			player->SelectWeapon( player->weapon_fists, true );
		}
	}
}


/*
===============================================================================

idTarget_LevelTrigger

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_LevelTrigger )
EVENT( EV_Activate,	idTarget_LevelTrigger::Event_Activate )
END_CLASS

/*
================
idTarget_LevelTrigger::Event_Activate
================
*/
void idTarget_LevelTrigger::Event_Activate( idEntity *activator ) {
	for( int i = 0; i < gameLocal.numClients; i++ ) {
		if ( gameLocal.entities[ i ] ) {
			idPlayer *player = static_cast< idPlayer* >( gameLocal.entities[i] );
			player->SetLevelTrigger( spawnArgs.GetString( "levelName" ), spawnArgs.GetString( "triggerName" ) );
		}
	}
}


/*
===============================================================================

idTarget_EnableStamina

===============================================================================
*/

CLASS_DECLARATION( idTarget, idTarget_EnableStamina )
EVENT( EV_Activate,	idTarget_EnableStamina::Event_Activate )
END_CLASS

/*
================
idTarget_EnableStamina::Event_Activate
================
*/
void idTarget_EnableStamina::Event_Activate( idEntity *activator ) {
	for( int i = 0; i < gameLocal.numClients; i++ ) {
		if ( gameLocal.entities[ i ] ) {
			idPlayer *player = static_cast< idPlayer* >( gameLocal.entities[i] );
			if ( spawnArgs.GetBool( "enable" ) ) {
				pm_stamina.SetFloat( player->spawnArgs.GetFloat( "pm_stamina" ) );
			} else {
				pm_stamina.SetFloat( 0.0f );
			}
		}
	}
}

/*
===============================================================================

idTarget_FadeSoundClass

===============================================================================
*/

const idEventDef EV_RestoreVolume( "<RestoreVolume>" );
CLASS_DECLARATION( idTarget, idTarget_FadeSoundClass )
EVENT( EV_Activate,	idTarget_FadeSoundClass::Event_Activate )
EVENT( EV_RestoreVolume, idTarget_FadeSoundClass::Event_RestoreVolume )
END_CLASS

/*
================
idTarget_FadeSoundClass::Event_Activate
================
*/
void idTarget_FadeSoundClass::Event_Activate( idEntity *activator ) {
	float fadeTime = spawnArgs.GetFloat( "fadeTime" );
	float fadeDB = spawnArgs.GetFloat( "fadeDB" );
	float fadeDuration = spawnArgs.GetFloat( "fadeDuration" );
	int fadeClass = spawnArgs.GetInt( "fadeClass" );
	// start any sound fading now
	if ( fadeTime ) {
		if ( com_quake4 && spawnArgs.GetBool( "fadeIn" ) ) {
			// one of its levels says by how much it comes back, not to what
			fadeDB = Min( fadeDB, 0.0f );
		}
		gameSoundWorld->FadeSoundClasses( fadeClass, spawnArgs.GetBool( "fadeIn" ) ? fadeDB : 0.0f - fadeDB, fadeTime );
		if ( fadeDuration ) {
			PostEventSec( &EV_RestoreVolume, fadeDuration );
		}
	}
}

/*
================
idTarget_FadeSoundClass::Event_RestoreVolume
================
*/
void idTarget_FadeSoundClass::Event_RestoreVolume() {
	float fadeTime = spawnArgs.GetFloat( "fadeTime" );
	float fadeDB = spawnArgs.GetFloat( "fadeDB" );
	// restore volume
	gameSoundWorld->FadeSoundClasses( 0, fadeDB, fadeTime );
}

/*
===============================================================================

idQuake4Tether

===============================================================================
*/

const idEventDef EV_Quake4Check( "<quake4Check>", NULL );
const idEventDef EV_Quake4Launch( "<quake4Launch>", NULL );

CLASS_DECLARATION( idEntity, idQuake4Tether )
	EVENT( EV_Activate,		idQuake4Tether::Event_Activate )
END_CLASS

void idQuake4Tether::Spawn( void ) {
	const char *kind = spawnArgs.GetString( "spawnclass" );

	memset( &tether, 0, sizeof( tether ) );
	if ( !idStr::Icmp( kind, "rvAITetherRadius" ) ) {
		tether.tether_kind = QUAKE4_AI_TETHER_RADIUS;
		tether.tether_range = spawnArgs.GetFloat( "radius", spawnArgs.GetString( "tetherRadius", "128" ) );
	} else if ( !idStr::Icmp( kind, "rvAITetherBehind" ) ) {
		tether.tether_kind = QUAKE4_AI_TETHER_BEHIND;
		tether.tether_range = spawnArgs.GetFloat( "range" );
	} else if ( spawnArgs.GetBool( "location" ) ) {
		tether.tether_kind = QUAKE4_AI_TETHER_LOCATION;
	}
	Tether();
}

// it can be bound to something that moves
const quake4_ai_tether_t &idQuake4Tether::Tether( void ) const {
	const idVec3 &origin = GetPhysics()->GetOrigin();
	const idMat3 &axis = GetPhysics()->GetAxis();

	memcpy( tether.tether_origin, origin.ToFloatPtr(), sizeof( tether.tether_origin ) );
	memcpy( tether.tether_forward, axis[ 0 ].ToFloatPtr(), sizeof( tether.tether_forward ) );
	return tether;
}

float idQuake4Tether::Out( const idVec3 &place ) const {
	if ( tether.tether_kind == QUAKE4_AI_TETHER_LOCATION ) {
		const idVec3 &origin = GetPhysics()->GetOrigin();
		const float away = ( place - origin ).ToVec2().Length();
		const idLocationEntity *here = gameLocal.LocationForPoint( origin );

		if ( !here ) {
			// most levels have no names for theirs, and mean the spot
			return away - 96.0f;
		}
		return gameLocal.LocationForPoint( place ) != here ? Max( away, 1.0f ) : Min( away, 64.0f ) - 65.0f;
	}
	return quake4_ai_tether_out( &Tether(), place.ToFloatPtr() );
}

void idQuake4Tether::Save( idSaveGame *savefile ) const {
	savefile->WriteInt( tether.tether_kind );
	savefile->WriteFloat( tether.tether_range );
}

void idQuake4Tether::Restore( idRestoreGame *savefile ) {
	memset( &tether, 0, sizeof( tether ) );
	savefile->ReadInt( tether.tether_kind );
	savefile->ReadFloat( tether.tether_range );
}

void idQuake4Tether::Event_Activate( idEntity *activator ) {
	TetherTargets( activator );
	if ( activator && activator->IsType( idAI::Type ) ) {
		static_cast<idAI *>( activator )->Quake4SetTether( this );
	}
}

void idQuake4Tether::TetherTargets( idEntity *activator ) {
	for ( int i = 0; i < targets.Num(); i++ ) {
		idEntity *ent = targets[ i ].GetEntity();

		if ( ent && ent->IsType( idAI::Type ) ) {
			if ( ent->IsHidden() && ent->spawnArgs.GetBool( "hide" ) ) {
				ent->ProcessEvent( &EV_Activate, activator );
			}
			static_cast<idAI *>( ent )->Quake4SetTether( this );
		} else if ( ent ) {
			ent->ProcessEvent( &EV_Activate, activator );
		}
	}
}

/*
===============================================================================

idQuake4Avoid

===============================================================================
*/

CLASS_DECLARATION( idEntity, idQuake4Avoid )
END_CLASS

static idLinkList<idQuake4Avoid> quake4Avoids;

idQuake4Avoid::idQuake4Avoid() {
	avoidNode.SetOwner( this );
	radius = 0.0f;
	team = -1;
}

idQuake4Avoid::~idQuake4Avoid() {
	avoidNode.Remove();
}

void idQuake4Avoid::ReadKeys( void ) {
	radius = spawnArgs.GetFloat( "radius", "128" );
	team = spawnArgs.GetInt( "teamFilter", "-1" );
	avoidNode.AddToEnd( quake4Avoids );
}

void idQuake4Avoid::Spawn( void ) {
	ReadKeys();
}

void idQuake4Avoid::Restore( idRestoreGame *savefile ) {
	ReadKeys();
}

const idQuake4Avoid *idQuake4Avoid::Find( int team, const idVec3 &from, const idVec3 &to ) {
	for ( const idQuake4Avoid *avoid = quake4Avoids.Next(); avoid; avoid = avoid->avoidNode.Next() ) {
		const idVec3 &origin = avoid->GetPhysics()->GetOrigin();

		if ( ( avoid->team < 0 || avoid->team == team ) && idMath::Fabs( origin.z - from.z ) < 96.0f
				&& quake4_ai_avoids( origin.ToFloatPtr(), avoid->radius, from.ToFloatPtr(), to.ToFloatPtr() ) ) {
			return avoid;
		}
	}
	return NULL;
}

/*
===============================================================================

idQuake4Mood

===============================================================================
*/

CLASS_DECLARATION( idEntity, idQuake4Mood )
	EVENT( EV_Activate,		idQuake4Mood::Event_Activate )
END_CLASS

void idQuake4Mood::Event_Activate( idEntity *activator ) {
	const bool passive = !idStr::Icmp( spawnArgs.GetString( "spawnclass" ), "rvAIBecomePassive" );

	for ( int i = 0; i < targets.Num(); i++ ) {
		idEntity *ent = targets[ i ].GetEntity();

		if ( ent && ent->IsType( idAI::Type ) ) {
			static_cast<idAI *>( ent )->Quake4SetPassive( passive );
		}
	}
}

/*
===============================================================================

idQuake4AITrigger

Triggers its targets once those of them that are characters are dead, where
they are to be, or stand still. A spawner among them stands for all it brings.

===============================================================================
*/

const idEventDef EV_Quake4Begin( "<quake4Begin>", NULL );

CLASS_DECLARATION( idEntity, idQuake4AITrigger )
	EVENT( EV_Quake4Begin,	idQuake4AITrigger::Event_Begin )
	EVENT( EV_Quake4Check,	idQuake4AITrigger::Event_Check )
	EVENT( EV_Activate,		idQuake4AITrigger::Event_Activate )
END_CLASS

idQuake4AITrigger::idQuake4AITrigger() {
	found = false;
}

void idQuake4AITrigger::Spawn( void ) {
	if ( !spawnArgs.GetBool( "triggerFirst" ) ) {
		PostEventMS( &EV_Quake4Begin, 500 );
	}
}

void idQuake4AITrigger::Save( idSaveGame *savefile ) const {
	savefile->WriteBool( found );
	savefile->WriteInt( tested.Num() );
	for ( int i = 0; i < tested.Num(); i++ ) {
		tested[ i ].Save( savefile );
	}
}

void idQuake4AITrigger::Restore( idRestoreGame *savefile ) {
	int num;

	savefile->ReadBool( found );
	savefile->ReadInt( num );
	tested.SetNum( num );
	for ( int i = 0; i < num; i++ ) {
		tested[ i ].Restore( savefile );
	}
}

// One that something of its level triggers looks from then on. One that nothing
// does looks from the beginning.
void idQuake4AITrigger::Event_Begin( void ) {
	idStr level = gameLocal.world->spawnArgs.GetString( "call" );
	if ( level.Find( "::" ) > 0 && gameLocal.program.Quake4Knows( level.Left( level.Find( "::" ) ), name ) ) {
		return;
	}
	for ( const idEntity *ent = gameLocal.spawnedEntities.Next(); ent; ent = ent->spawnNode.Next() ) {
		for ( int i = 0; i < ent->targets.Num(); i++ ) {
			if ( ent->targets[ i ].GetEntity() == this ) {
				return;
			}
		}
	}
	Event_Check();
}

void idQuake4AITrigger::Event_Activate( idEntity *activator ) {
	// what triggers it is one more to look at
	if ( activator && activator->IsType( idAI::Type ) ) {
		idEntityPtr<idEntity> ptr;
		bool known = false;

		for ( int i = 0; i < tested.Num(); i++ ) {
			known = known || tested[ i ].GetEntity() == activator;
		}
		if ( !known ) {
			ptr = activator;
			tested.Append( ptr );
		}
	}
	CancelEvents( &EV_Quake4Begin );
	CancelEvents( &EV_Quake4Check );
	PostEventMS( &EV_Quake4Check, 0 );
}

void idQuake4AITrigger::Event_Check( void ) {
	const bool dead = spawnArgs.GetBool( "condition_dead" );
	const bool tether = spawnArgs.GetBool( "condition_tether" );
	const bool stop = spawnArgs.GetBool( "condition_stop" );
	int met = 0;

	if ( !found ) {
		found = true;
		for ( int i = 0; i < targets.Num(); i++ ) {
			if ( targets[ i ].GetEntity() && ( targets[ i ].GetEntity()->IsType( idAI::Type ) || targets[ i ].GetEntity()->IsType( idQuake4Spawner::Type ) ) ) {
				tested.Append( targets[ i ] );
			}
		}
	}
	for ( int i = 0; i < tested.Num(); i++ ) {
		idEntity *ent = tested[ i ].GetEntity();
		if ( ent && ent->IsType( idQuake4Spawner::Type ) ) {
			met += dead && static_cast<idQuake4Spawner *>( ent )->IsOver();
			continue;
		}
		const idAI *character = ent ? static_cast<const idAI *>( ent ) : NULL;
		const bool gone = !character || character->health <= 0;

		// one that has yet to come out is nowhere
		if ( dead ? gone : !gone && !character->IsHidden() && ( !tether || character->Quake4MetTether() ) && ( !stop || character->Quake4Stands() ) ) {
			met++;
		}
	}
	if ( !tested.Num() || met < tested.Num() * spawnArgs.GetFloat( "percent", "1" ) || ( !dead && !tether && !stop ) ) {
		PostEventMS( &EV_Quake4Check, 250 );
		return;
	}
	for ( int i = 0; i < targets.Num(); i++ ) {
		idEntity *ent = targets[ i ].GetEntity();

		if ( ent && !ent->IsType( idAI::Type ) && !ent->IsType( idQuake4Spawner::Type ) ) {
			ent->ProcessEvent( &EV_Activate, this );
		}
	}
	const float wait = spawnArgs.GetFloat( "wait", "-1" );
	if ( wait >= 0.0f ) {
		PostEventSec( &EV_Quake4Check, Max( 0.25f, wait ) );
	}
	// else not before it is triggered again
}

/*
===============================================================================

idQuake4Launcher

===============================================================================
*/

CLASS_DECLARATION( idEntity, idQuake4Launcher )
	EVENT( EV_Activate,		idQuake4Launcher::Event_Activate )
	EVENT( EV_Quake4Launch,	idQuake4Launcher::Event_Launch )
END_CLASS

idQuake4Launcher::idQuake4Launcher() {
	on = false;
}

void idQuake4Launcher::Spawn( void ) {
	if ( spawnArgs.GetBool( "start_on" ) ) {
		PostEventMS( &EV_Activate, 100, this );
	}
}

void idQuake4Launcher::Save( idSaveGame *savefile ) const {
	savefile->WriteBool( on );
}

void idQuake4Launcher::Restore( idRestoreGame *savefile ) {
	savefile->ReadBool( on );
}

void idQuake4Launcher::Event_Activate( idEntity *activator ) {
	if ( spawnArgs.GetFloat( "loop_interval" ) > 0.0f ) {
		on = !on;
		if ( !on ) {
			CancelEvents( &EV_Quake4Launch );
			return;
		}
	}
	Quake4PlayEffect( "fx_launch", "", false );
	PostEventSec( &EV_Quake4Launch, spawnArgs.GetFloat( "delay" ) );
}

void idQuake4Launcher::Event_Launch( void ) {
	const idDict *def = gameLocal.FindEntityDefDict( spawnArgs.GetString( "def_projectile" ), false );
	const float again = spawnArgs.GetFloat( "loop_interval" );
	const idVec3 origin = GetPhysics()->GetOrigin();
	idVec3 dir = GetPhysics()->GetAxis()[ 0 ];
	idEntity *ent;

	if ( on ) {
		PostEventSec( &EV_Quake4Launch, Max( 0.05f, again ) );
	}
	if ( !def ) {
		return;
	}
	for ( int i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent && ent->IsType( idQuake4FxEntity::Type ) ) {
			ent->ProcessEvent( &EV_Activate, this );
		}
		// where it goes, also if that is an effect
		if ( ent && ( i == 0 || !targets[ 0 ].GetEntity() ) ) {
			dir = ent->GetPhysics()->GetOrigin() - origin;
			dir.Normalize();
		}
	}

	idDict args = *def;
	if ( !args.GetString( "spawnclass" )[ 0 ] || !idStr::Icmp( args.GetString( "spawnclass" ), "rvHitScan" ) ) {
		idProjectile::MakeHitscan( args );
	}
	gameLocal.SpawnEntityDef( args, &ent, false );
	if ( !ent || !ent->IsType( idProjectile::Type ) ) {
		delete ent;
		return;
	}
	idProjectile *shot = static_cast<idProjectile *>( ent );
	shot->Create( this, origin, dir );
	shot->Launch( origin, dir, vec3_origin );
	// what is in a cinematic goes on in it
	shot->cinematic = cinematic;
}

/*
===============================================================================

idQuake4Spawner

===============================================================================
*/

const idEventDef EV_Quake4NumActive( "numActiveEntities", NULL, 'f' );
const idEventDef EV_Quake4GetActive( "getActiveEntity", "f", 'e' );
const idEventDef EV_Quake4RemoveNull( "removeNullActiveEntities" );

CLASS_DECLARATION( idEntity, idQuake4Spawner )
	EVENT( EV_Activate,			idQuake4Spawner::Event_Activate )
	EVENT( EV_Quake4Check,		idQuake4Spawner::Event_Check )
	EVENT( EV_Quake4NumActive,	idQuake4Spawner::Event_NumActive )
	EVENT( EV_Quake4GetActive,	idQuake4Spawner::Event_GetActive )
	EVENT( EV_Quake4RemoveNull,	idQuake4Spawner::Event_RemoveNull )
END_CLASS

void idQuake4Spawner::Spawn( void ) {
	memset( &spawner, 0, sizeof( spawner ) );
	spawner.spawner_left = spawnArgs.GetInt( "count", "-1" );
	spawner.spawner_max_active = spawnArgs.GetInt( "max_active", "4" );
	spawner.spawner_wave = Max( 1, spawnArgs.GetInt( "waves", "1" ) );
	spawner.spawner_delay = SEC2MS( spawnArgs.GetFloat( "delay", "2" ) );
	spawner.spawner_each_trigger = spawnArgs.GetBool( "trigger_only" );
}

void idQuake4Spawner::Save( idSaveGame *savefile ) const {
	savefile->Write( &spawner, sizeof( spawner ) );
	savefile->WriteInt( spawned.Num() );
	for ( int i = 0; i < spawned.Num(); i++ ) {
		spawned[ i ].Save( savefile );
	}
}

void idQuake4Spawner::Restore( idRestoreGame *savefile ) {
	int num;

	savefile->Read( &spawner, sizeof( spawner ) );
	savefile->ReadInt( num );
	spawned.SetNum( num );
	for ( int i = 0; i < num; i++ ) {
		spawned[ i ].Restore( savefile );
	}
}

void idQuake4Spawner::Event_Activate( idEntity *activator ) {
	if ( spawner.spawner_each_trigger && !targets.Num() ) {
		// has no places of its own: SpawnAt has them come
		return;
	}
	if ( !spawner.spawner_on && spawner.spawner_left == 0 && EventIsPosted( &EV_Quake4Check ) ) {
		// is on its way out
		return;
	}
	quake4_ai_spawner_trigger( &spawner, gameLocal.time );
	CancelEvents( &EV_Quake4Check );
	if ( spawner.spawner_on ) {
		PostEventMS( &EV_Quake4Check, 0 );
	} else {
		if ( spawnArgs.GetBool( "remove", "1" ) ) {
			spawner.spawner_left = 0;
			PostEventMS( &EV_Quake4Check, 0 );
		}
	}
}

/*
================
idQuake4Spawner::IsOver

Brings no more, and those it brought are dead
================
*/
bool idQuake4Spawner::IsOver( void ) {
	return spawner.spawner_left == 0 && !NumActive();
}

int idQuake4Spawner::NumActive( void ) {
	int active = 0;

	for ( int i = spawned.Num() - 1; i >= 0; i-- ) {
		const idEntity *ent = spawned[ i ].GetEntity();
		if ( !ent || ent->health <= 0 ) {
			spawned.RemoveIndex( i );
		} else {
			active++;
		}
	}
	// enemies it has as targets are some of those it makes up the number of
	for ( int i = 0; i < targets.Num(); i++ ) {
		const idEntity *ent = targets[ i ].GetEntity();
		if ( ent && ent->IsType( idAI::Type ) && ent->health > 0 && !ent->IsHidden() ) {
			active++;
		}
	}
	return active;
}

void idQuake4Spawner::Call( const char *key, idEntity *ent ) {
	const char *name = spawnArgs.GetString( key );

	if ( !name[ 0 ] ) {
		return;
	}
	const function_t *func = gameLocal.program.FindFunction( name );
	if ( !func ) {
		gameLocal.Warning( "spawner '%s' has no function '%s'", this->name.c_str(), name );
		return;
	}
	idThread *thread = new idThread();
	if ( func->type->NumParameters() > 0 && ent ) {
		thread->CallFunction( ent, func, true );
	} else {
		thread->CallFunction( func, false );
	}
	thread->DelayedStart( 0 );
}

void idQuake4Spawner::SpawnAt( const idVec3 &origin ) {
	if ( spawner.spawner_left != 0 && NumActive() < spawner.spawner_max_active && SpawnOne( &origin ) && spawner.spawner_left > 0 ) {
		spawner.spawner_left--;
	}
}

void idQuake4Spawner::Event_RemoveNull( void ) {
	NumActive();
}

bool idQuake4Spawner::SpawnOne( const idVec3 *at ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	idEntity *place = NULL;
	idEntity *ent;
	int seen = 0, num = 0;

	// those that wait among its targets come first, and are some of its number
	for ( int i = 0; i < targets.Num() && !at; i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent && ent->IsType( idAI::Type ) && ent->health > 0 && ent->IsHidden() ) {
			ent->ProcessEvent( &EV_Activate, this );
			if ( ent->IsHidden() ) {
				continue;
			}
			if ( spawnArgs.GetString( "fx_spawning" )[ 0 ] ) {
				gameLocal.quake4Effects->Play( spawnArgs.GetString( "fx_spawning" ), ent->GetPhysics()->GetOrigin(), mat3_identity );
			}
			if ( spawnArgs.GetBool( "auto_target", "1" ) ) {
				static_cast<idAI *>( ent )->Quake4Hunt();
			}
			Call( "call", this );
			Call( "call_spawned", ent );
			return true;
		}
	}

	// one of the places the player does not see
	const int first = targets.Num() ? gameLocal.random.RandomInt( targets.Num() ) : 0;
	for ( int i = 0; i < targets.Num() && !place && !at; i++ ) {
		idEntity *target = targets[ ( first + i ) % targets.Num() ].GetEntity();

		if ( !target || target->IsType( idAI::Type ) || target->IsType( idQuake4Tether::Type ) || target->IsType( idQuake4Spawner::Type ) ) {
			continue;
		}
		num++;
		const idVec3 origin = target->GetPhysics()->GetOrigin();
		if ( spawnArgs.GetBool( "skipVisible", "1" ) && player ) {
			idVec3 way = origin + idVec3( 0.0f, 0.0f, 40.0f ) - player->GetEyePosition();
			trace_t tr;
			if ( way * player->viewAxis[ 0 ] > 0.0f ) {
				gameLocal.clip.TracePoint( tr, player->GetEyePosition(), origin + idVec3( 0.0f, 0.0f, 40.0f ), MASK_OPAQUE, player );
				if ( tr.fraction >= 1.0f ) {
					seen++;
					continue;
				}
			}
		}
		if ( !spawnArgs.GetBool( "ignoreSpawnPointValidation" ) ) {
			// not into somebody
			const idBounds bounds = idBounds( idVec3( -20.0f, -20.0f, 4.0f ), idVec3( 20.0f, 20.0f, 72.0f ) ).Translate( origin );
			idEntity *others[ MAX_GENTITIES ];
			bool taken = false;
			const int count = gameLocal.clip.EntitiesTouchingBounds( bounds, CONTENTS_BODY, others, MAX_GENTITIES );
			for ( int j = 0; j < count; j++ ) {
				taken = taken || ( others[ j ]->IsType( idActor::Type ) && others[ j ]->health > 0 );
			}
			if ( taken ) {
				continue;
			}
		}
		place = target;
	}
	if ( !place && num > 0 ) {
		return false;
	}

	// what comes, by chance of those it has
	idStr classname = place ? place->spawnArgs.GetString( "def_spawn" ) : "";
	if ( !classname.Length() ) {
		int count = 0;
		for ( const idKeyValue *kv = spawnArgs.MatchPrefix( "def_spawn" ); kv; kv = spawnArgs.MatchPrefix( "def_spawn", kv ) ) {
			count++;
			if ( gameLocal.random.RandomInt( count ) == 0 ) {
				classname = kv->GetValue();
			}
		}
	}
	const idDict *def = gameLocal.FindEntityDefDict( classname, false );
	if ( !def ) {
		return false;
	}

	idDict args;
	const idEntity *from = place ? place : this;
	const idVec3 origin = at ? *at : from->GetPhysics()->GetOrigin();
	args.Set( "classname", classname );
	args.SetVector( "origin", origin );
	float yaw = from->GetPhysics()->GetAxis()[ 0 ].ToYaw();
	if ( spawnArgs.GetBool( "face_enemy", spawnArgs.GetString( "faceEnemy", "0" ) ) && player ) {
		yaw = ( player->GetPhysics()->GetOrigin() - origin ).ToYaw();
	}
	args.SetFloat( "angle", yaw );
	for ( int i = 0; i < 2; i++ ) {
		const idDict &extra = i ? from->spawnArgs : spawnArgs;
		for ( const idKeyValue *kv = extra.MatchPrefix( "spawn_" ); kv; kv = extra.MatchPrefix( "spawn_", kv ) ) {
			args.Set( kv->GetKey().c_str() + 6, kv->GetValue() );
		}
	}
	if ( !gameLocal.SpawnEntityDef( args, &ent ) || !ent ) {
		return false;
	}

	idEntityPtr<idEntity> ptr;
	ptr = ent;
	spawned.Append( ptr );
	if ( spawnArgs.GetString( "fx_spawning" )[ 0 ] ) {
		gameLocal.quake4Effects->Play( spawnArgs.GetString( "fx_spawning" ), ent->GetPhysics()->GetOrigin(), mat3_identity );
	}
	if ( ent->IsType( idAI::Type ) ) {
		idAI *character = static_cast<idAI *>( ent );
		idEntity *tether = gameLocal.FindEntity( args.GetString( "target_tether", args.GetString( "tether_target", args.GetString( "target" ) ) ) );

		if ( tether && tether->IsType( idQuake4Tether::Type ) ) {
			character->Quake4SetTether( tether );
		}
		if ( spawnArgs.GetBool( "auto_target", "1" ) ) {
			character->Quake4Hunt();
		}
	}
	ent->PostEventMS( &EV_Activate, 0, this );
	Call( "call", this );
	Call( "call_spawned", ent );
	if ( place && place->spawnArgs.GetBool( "remove" ) ) {
		place->PostEventMS( &EV_Remove, 0 );
	}
	return true;
}

void idQuake4Spawner::Event_Check( void ) {
	int count = 0;

	if ( !spawner.spawner_on && spawner.spawner_left == 0 ) {
		// was turned off: goes once nobody can ask it for those it brought
		if ( NumActive() ) {
			PostEventMS( &EV_Quake4Check, 500 );
		} else {
			PostEventMS( &EV_Remove, 0 );
		}
		return;
	}

	for ( int due = quake4_ai_spawner_due( &spawner, gameLocal.time, NumActive() ); due > 0 && SpawnOne( NULL ); due-- ) {
		count++;
	}
	quake4_ai_spawner_came( &spawner, gameLocal.time, count );
	if ( spawner.spawner_left == 0 ) {
		Call( "script_used_up", this );
		return;
	}
	if ( spawner.spawner_on ) {
		PostEventMS( &EV_Quake4Check, 250 );
	}
}

void idQuake4Spawner::Event_NumActive( void ) {
	NumActive();
	idThread::ReturnFloat( spawned.Num() );
}

void idQuake4Spawner::Event_GetActive( float index ) {
	const int i = idMath::FtoiFast( index );

	NumActive();
	idThread::ReturnEntity( i >= 0 && i < spawned.Num() ? spawned[ i ].GetEntity() : NULL );
}

/*
===============================================================================

	What Quake 4 has the player told

===============================================================================
*/

const idEventDef EV_Quake4Hide( "<quake4Hide>", NULL );

CLASS_DECLARATION( idEntity, idQuake4Notice )
	EVENT( EV_Activate,		idQuake4Notice::Event_Activate )
	EVENT( EV_Quake4Hide,	idQuake4Notice::Event_Hide )
END_CLASS

void idQuake4Notice::Event_Activate( idEntity *activator ) {
	const char *kind = spawnArgs.GetString( "spawnclass" );
	idPlayer *player = gameLocal.GetLocalPlayer();

	if ( !player ) {
		return;
	}
	if ( !idStr::Icmp( kind, "rvFuncSaveGame" ) ) {
		if ( player->health > 0 && !gameLocal.sessionCommand.Length() ) {
			gameLocal.sessionCommand = "autosave";
		}
	} else {
		if ( !EventIsPosted( &EV_Quake4Hide ) ) {
			player->HudEvent( "showExit" );
		}
		CancelEvents( &EV_Quake4Hide );
		PostEventMS( &EV_Quake4Hide, 3000 );
	}
}

void idQuake4Notice::Event_Hide( void ) {
	if ( gameLocal.GetLocalPlayer() ) {
		gameLocal.GetLocalPlayer()->HudEvent( "hideExit" );
	}
}

const idEventDef EV_Quake4Over( "<quake4Over>", NULL );

CLASS_DECLARATION( idEntity, idQuake4Failure )
	EVENT( EV_Activate,		idQuake4Failure::Event_Activate )
	EVENT( EV_Quake4Over,	idQuake4Failure::Event_Over )
END_CLASS

void idQuake4Failure::Event_Activate( idEntity *activator ) {
	if ( EventIsPosted( &EV_Quake4Over ) || !gameLocal.GetLocalPlayer() ) {
		return;
	}
	gameLocal.GetLocalPlayer()->FailObjective( spawnArgs.GetString( "objectivetitle" ), spawnArgs.GetString( "objectivetext" ) );
	// the hud takes three seconds to go black
	PostEventMS( &EV_Quake4Over, 6000 );
}

void idQuake4Failure::Event_Over( void ) {
	gameLocal.sessionCommand = "died";
}

const idEventDef EV_Quake4SetMaxBossHealth( "setMaxBossHealth", "f" );
const idEventDef EV_Quake4SetShieldPercent( "setShieldPercent", "f" );
const idEventDef EV_Quake4AllowShieldBar( "allowShieldBar", "f" );
const idEventDef EV_Quake4AllowShieldWarnBar( "allowShieldWarnBar", "f" );

CLASS_DECLARATION( idEntity, idQuake4BossBattle )
	EVENT( EV_Activate,					idQuake4BossBattle::Event_Activate )
	EVENT( EV_Quake4SetMaxBossHealth,	idQuake4BossBattle::Event_SetMaxBossHealth )
	EVENT( EV_Quake4SetShieldPercent,	idQuake4BossBattle::Event_SetShieldPercent )
	EVENT( EV_Quake4AllowShieldBar,		idQuake4BossBattle::Event_AllowShieldBar )
	EVENT( EV_Quake4AllowShieldWarnBar,	idQuake4BossBattle::Event_AllowShieldWarnBar )
END_CLASS

idQuake4BossBattle::idQuake4BossBattle() {
	on = false;
	most = 0.0f;
	shield = 0.0f;
}

void idQuake4BossBattle::Save( idSaveGame *savefile ) const {
	savefile->WriteBool( on );
	savefile->WriteFloat( most );
	savefile->WriteFloat( shield );
}

void idQuake4BossBattle::Restore( idRestoreGame *savefile ) {
	savefile->ReadBool( on );
	savefile->ReadFloat( most );
	savefile->ReadFloat( shield );
}

void idQuake4BossBattle::Event_Activate( idEntity *activator ) {
	idPlayer *player = gameLocal.GetLocalPlayer();

	if ( on || !player ) {
		return;
	}
	on = true;
	if ( most <= 0.0f && targets.Num() && targets[ 0 ].GetEntity() ) {
		most = targets[ 0 ].GetEntity()->health;
	}
	StartSound( "snd_activate", SND_CHANNEL_ANY, 0, false, NULL );
	player->HudEvent( "showBossBar" );
	BecomeActive( TH_THINK );
}

void idQuake4BossBattle::Think( void ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	idEntity *boss = targets.Num() ? targets[ 0 ].GetEntity() : NULL;

	if ( !on || !player ) {
		BecomeInactive( TH_THINK );
		return;
	}
	if ( boss && boss->IsHidden() && boss->IsType( idAI::Type ) ) {
		static_cast<idAI *>( boss )->Quake4Enter();
	}
	if ( !boss || boss->health <= 0 ) {
		on = false;
		player->HudEvent( "hideBossShieldWarn" );
		player->HudEvent( "hideBossShieldBar" );
		player->HudEvent( "hideBossBar" );
		BecomeInactive( TH_THINK );
		return;
	}
	player->HudState( "boss_health", va( "%d", Min( boss->health, (int)most ) ) );
	player->HudState( "boss_maxhealth", va( "%d", (int)most ) );
	player->HudState( "boss_shield_percent", va( "%g", shield ) );
}

void idQuake4BossBattle::Event_SetMaxBossHealth( float health ) {
	most = health;
}

void idQuake4BossBattle::Event_SetShieldPercent( float percent ) {
	shield = percent;
}

void idQuake4BossBattle::Event_AllowShieldBar( float allow ) {
	if ( gameLocal.GetLocalPlayer() ) {
		gameLocal.GetLocalPlayer()->HudEvent( allow != 0.0f ? "showBossShieldBar" : "hideBossShieldBar" );
	}
}

void idQuake4BossBattle::Event_AllowShieldWarnBar( float allow ) {
	if ( gameLocal.GetLocalPlayer() ) {
		gameLocal.GetLocalPlayer()->HudEvent( allow != 0.0f ? "showBossShieldWarn" : "hideBossShieldWarn" );
	}
}

/*
===============================================================================

	idQuake4Conveyor

	A brush that is not seen, about where the top of the belt is that can be

===============================================================================
*/

CLASS_DECLARATION( idEntity, idQuake4Conveyor )
	EVENT( EV_FindTargets,	idQuake4Conveyor::Event_FindTargets )
END_CLASS

idQuake4Conveyor::idQuake4Conveyor() {
	way.Zero();
}

void idQuake4Conveyor::Spawn( void ) {
	float angle;

	// its angle is where things go, not how it lies
	GetPhysics()->SetAxis( mat3_identity );
	GetPhysics()->SetContents( GetPhysics()->GetContents() );
	if ( !spawnArgs.GetFloat( "moveAngle", "0", angle ) ) {
		spawnArgs.GetFloat( "angle", "0", angle );
	}
	way = idAngles( 0.0f, angle, 0.0f ).ToForward() * spawnArgs.GetFloat( "speed" );
	PostEventMS( &EV_FindTargets, 0 );
	BecomeActive( TH_THINK );
}

void idQuake4Conveyor::Save( idSaveGame *savefile ) const {
	savefile->WriteVec3( way );
}

void idQuake4Conveyor::Restore( idRestoreGame *savefile ) {
	savefile->ReadVec3( way );
}

void idQuake4Conveyor::Event_FindTargets( void ) {
	FindTargets();
	idEntity *from = targets.Num() ? targets[ 0 ].GetEntity() : NULL;
	idEntity *to = from ? gameLocal.FindEntity( from->spawnArgs.GetString( "target" ) ) : NULL;

	if ( to ) {
		idVec3 dir = to->GetPhysics()->GetOrigin() - from->GetPhysics()->GetOrigin();
		if ( dir.Normalize() > 0.0f ) {
			way = dir * spawnArgs.GetFloat( "speed" );
		}
	}
}

void idQuake4Conveyor::Think( void ) {
	idEntity *list[ MAX_GENTITIES ];
	idVec3 up = -gameLocal.GetGravity();
	const float speed = way.Length();
	const float over = 14.0f;		// what the brush is below what they lie on, or above it
	const float under = 8.0f;
	trace_t tr;
	idClipModel *belt = GetPhysics()->GetClipModel();

	if ( !belt || speed <= 0.0f || gameLocal.msec <= 0 ) {
		return;
	}
	up.Normalize();
	idBounds bounds = GetPhysics()->GetAbsBounds();
	bounds.AddPoint( bounds[ 1 ] + up * over );
	const int num = gameLocal.clip.EntitiesTouchingBounds( bounds, -1, list, MAX_GENTITIES );
	const idVec3 dir = way / speed;

	for ( int i = 0; i < num; i++ ) {
		idEntity *ent = list[ i ];
		idPhysics *physics = ent->GetPhysics();

		if ( ent == this || ent->IsHidden() || ent->IsBound() ) {
			continue;
		}
		if ( ent->IsType( idActor::Type ) && !physics->IsType( idPhysics_AF::Type ) ) {
			if ( ent->IsType( idPlayer::Type ) && ( static_cast<idPlayer *>( ent )->noclip || static_cast<idPlayer *>( ent )->quake4Riding.GetEntity() ) ) {
				continue;
			}
			const idVec3 from = physics->GetOrigin();
			gameLocal.clip.Translation( tr, from, from - up, physics->GetClipModel(), physics->GetClipModel()->GetAxis(), physics->GetClipMask(), ent );
			if ( tr.fraction >= 1.0f ) {
				continue;		// in the air
			}
			// the one it is in the middle of: two that meet do not add up
			gameLocal.clip.TranslationModel( tr, from + up * under, from - up * over, NULL, mat3_identity, -1,
				belt->Handle(), belt->GetOrigin(), belt->GetAxis() );
			if ( tr.fraction >= 1.0f ) {
				continue;
			}
			physics->SaveState();
			gameLocal.clip.Translation( tr, from, from + way * MS2SEC( gameLocal.msecPrecise ), physics->GetClipModel(), physics->GetClipModel()->GetAxis(), physics->GetClipMask(), ent );
			if ( tr.fraction > 0.0f ) {
				physics->SetOrigin( tr.endpos );
				physics->SetPushed( gameLocal.msec );
			}
		} else if ( ent->IsType( idMoveable::Type ) || ent->IsType( idAFEntity_Base::Type ) || ent->IsType( idMoveableItem::Type ) ) {
			for ( int j = 0; j < physics->GetNumClipModels(); j++ ) {
				idClipModel *part = physics->GetClipModel( j );
				if ( !part || !part->IsTraceModel() ) {
					continue;
				}
				gameLocal.clip.TranslationModel( tr, part->GetOrigin() + up * under, part->GetOrigin() - up * over, part, part->GetAxis(), -1,
					belt->Handle(), belt->GetOrigin(), belt->GetAxis() );
				if ( tr.fraction >= 1.0f ) {
					continue;
				}
				if ( physics->IsAtRest() ) {
					physics->Activate();
				}
				idVec3 velocity = physics->GetLinearVelocity( j );
				const float along = velocity * dir;
				// as rubbing on it would, in about a tenth of a second
				velocity += dir * ( speed - along ) * ( 1.0f - idMath::Exp( -10.0f * MS2SEC( gameLocal.msecPrecise ) ) );
				physics->SetLinearVelocity( velocity, j );
			}
		}
	}
}

/*
================
idQuake4Avoid::ImageGlobals
================
*/
void idQuake4Avoid::ImageGlobals( void ) {
	Mem_GameGlobal( &quake4Avoids, sizeof( quake4Avoids ) );
}
