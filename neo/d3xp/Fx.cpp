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
#include "renderer/ModelManager.h"

#include "gamesys/SysCvar.h"
#include "Player.h"
#include "Projectile.h"
#include "WorldSpawn.h"

#include "Fx.h"

/*
===============================================================================

	idEntityFx

===============================================================================
*/

const idEventDef EV_Fx_KillFx( "_killfx" );
const idEventDef EV_Fx_Action( "_fxAction", "e" );		// implemented by subclasses

CLASS_DECLARATION( idEntity, idEntityFx )
EVENT( EV_Activate,		idEntityFx::Event_Trigger )
EVENT( EV_Fx_KillFx,	idEntityFx::Event_ClearFx )
END_CLASS


/*
================
idEntityFx::Save
================
*/
void idEntityFx::Save( idSaveGame *savefile ) const {
	int i;

	savefile->WriteInt( started );
	savefile->WriteInt( nextTriggerTime );
	savefile->WriteFX( fxEffect );
	savefile->WriteString( systemName );

	savefile->WriteInt( actions.Num() );

	for ( i = 0; i < actions.Num(); i++ ) {

		if ( actions[i].lightDefHandle >= 0 ) {
			savefile->WriteBool( true );
			savefile->WriteRenderLight( actions[i].renderLight );
		} else {
			savefile->WriteBool( false );
		}

		if ( actions[i].modelDefHandle >= 0 ) {
			savefile->WriteBool( true );
			savefile->WriteRenderEntity( actions[i].renderEntity );
		} else {
			savefile->WriteBool( false );
		}

		savefile->WriteFloat( actions[i].delay );
		savefile->WriteInt( actions[i].start );
		savefile->WriteBool( actions[i].soundStarted );
		savefile->WriteBool( actions[i].shakeStarted );
		savefile->WriteBool( actions[i].decalDropped );
		savefile->WriteBool( actions[i].launched );
	}
}

/*
================
idEntityFx::Restore
================
*/
void idEntityFx::Restore( idRestoreGame *savefile ) {
	int i;
	int num;
	bool hasObject;

	savefile->ReadInt( started );
	savefile->ReadInt( nextTriggerTime );
	savefile->ReadFX( fxEffect );
	savefile->ReadString( systemName );

	savefile->ReadInt( num );

	actions.SetNum( num );
	for ( i = 0; i < num; i++ ) {

		savefile->ReadBool( hasObject );
		if ( hasObject ) {
			savefile->ReadRenderLight( actions[i].renderLight );
			actions[i].lightDefHandle = gameRenderWorld->AddLightDef( &actions[i].renderLight );
		} else {
			memset( &actions[i].renderLight, 0, sizeof( renderLight_t ) );
			actions[i].lightDefHandle = -1;
		}

		savefile->ReadBool( hasObject );
		if ( hasObject ) {
			savefile->ReadRenderEntity( actions[i].renderEntity );
			actions[i].modelDefHandle = gameRenderWorld->AddEntityDef( &actions[i].renderEntity );
		} else {
			memset( &actions[i].renderEntity, 0, sizeof( renderEntity_t ) );
			actions[i].modelDefHandle = -1;
		}

		savefile->ReadFloat( actions[i].delay );

		// let the FX regenerate the particleSystem
		actions[i].particleSystem = -1;

		savefile->ReadInt( actions[i].start );
		savefile->ReadBool( actions[i].soundStarted );
		savefile->ReadBool( actions[i].shakeStarted );
		savefile->ReadBool( actions[i].decalDropped );
		savefile->ReadBool( actions[i].launched );
	}
}

/*
================
idEntityFx::Setup
================
*/
void idEntityFx::Setup( const char *fx ) {

	if ( started >= 0 ) {
		return;					// already started
	}

	// early during MP Spawn() with no information. wait till we ReadFromSnapshot for more
	if ( gameLocal.isClient && ( !fx || fx[0] == '\0' ) ) {
		return;
	}

	systemName = fx;
	started = 0;

	fxEffect = static_cast<const idDeclFX *>( declManager->FindType( DECL_FX, systemName.c_str() ) );

	if ( fxEffect ) {
		idFXLocalAction localAction;

		memset( &localAction, 0, sizeof( idFXLocalAction ) );

		actions.AssureSize( fxEffect->events.Num(), localAction );

		for( int i = 0; i<fxEffect->events.Num(); i++ ) {
			const idFXSingleAction& fxaction = fxEffect->events[i];

			idFXLocalAction& laction = actions[i];
			if ( fxaction.random1 || fxaction.random2 ) {
				laction.delay = fxaction.random1 + gameLocal.random.RandomFloat() * ( fxaction.random2 - fxaction.random1 );
			} else {
				laction.delay = fxaction.delay;
			}
			laction.start = -1;
			laction.lightDefHandle = -1;
			laction.modelDefHandle = -1;
			laction.particleSystem = -1;
			laction.shakeStarted = false;
			laction.decalDropped = false;
			laction.launched = false;
		}
	}
}

/*
================
idEntityFx::EffectName
================
*/
const char *idEntityFx::EffectName( void ) {
	return fxEffect ? fxEffect->GetName() : NULL;
}

/*
================
idEntityFx::Joint
================
*/
const char *idEntityFx::Joint( void ) {
	return fxEffect ? fxEffect->joint.c_str() : NULL;
}

/*
================
idEntityFx::CleanUp
================
*/
void idEntityFx::CleanUp( void ) {
	if ( !fxEffect ) {
		return;
	}
	for( int i = 0; i < fxEffect->events.Num(); i++ ) {
		const idFXSingleAction& fxaction = fxEffect->events[i];
		idFXLocalAction& laction = actions[i];
		CleanUpSingleAction( fxaction, laction );
	}
}

/*
================
idEntityFx::CleanUpSingleAction
================
*/
void idEntityFx::CleanUpSingleAction( const idFXSingleAction& fxaction, idFXLocalAction& laction ) {
	if ( laction.lightDefHandle != -1 && fxaction.sibling == -1 && fxaction.type != FX_ATTACHLIGHT ) {
		gameRenderWorld->FreeLightDef( laction.lightDefHandle );
		laction.lightDefHandle = -1;
	}
	if ( laction.modelDefHandle != -1 && fxaction.sibling == -1 && fxaction.type != FX_ATTACHENTITY ) {
		gameRenderWorld->FreeEntityDef( laction.modelDefHandle );
		laction.modelDefHandle = -1;
	}
	laction.start = -1;
}

/*
================
idEntityFx::Start
================
*/
void idEntityFx::Start( int time ) {
	if ( !fxEffect ) {
		return;
	}
	started = time;
	for( int i = 0; i < fxEffect->events.Num(); i++ ) {
		idFXLocalAction& laction = actions[i];
		laction.start = time;
		laction.soundStarted = false;
		laction.shakeStarted = false;
		laction.particleSystem = -1;
		laction.decalDropped = false;
		laction.launched = false;
	}
}

/*
================
idEntityFx::Stop
================
*/
void idEntityFx::Stop( void ) {
	CleanUp();
	started = -1;
}

/*
================
idEntityFx::Duration
================
*/
const int idEntityFx::Duration( void ) {
	int max = 0;

	if ( !fxEffect ) {
		return max;
	}
	for( int i = 0; i < fxEffect->events.Num(); i++ ) {
		const idFXSingleAction& fxaction = fxEffect->events[i];
		int d = ( fxaction.delay + fxaction.duration ) * 1000.0f;
		if ( d > max ) {
			max = d;
		}
	}

	return max;
}


/*
================
idEntityFx::Done
================
*/
const bool idEntityFx::Done() {
	if (started > 0 && gameLocal.time > started + Duration()) {
		return true;
	}
	return false;
}

/*
================
idEntityFx::ApplyFade
================
*/
void idEntityFx::ApplyFade( const idFXSingleAction& fxaction, idFXLocalAction& laction, const int time, const int actualStart ) {
	if ( fxaction.fadeInTime || fxaction.fadeOutTime ) {
		float fadePct = (float)( time - actualStart ) / ( 1000.0f * ( ( fxaction.fadeInTime != 0 ) ? fxaction.fadeInTime : fxaction.fadeOutTime ) );
		if (fadePct > 1.0) {
			fadePct = 1.0;
		}
		if ( laction.modelDefHandle != -1 ) {
			laction.renderEntity.shaderParms[SHADERPARM_RED] = (fxaction.fadeInTime) ? fadePct : 1.0f - fadePct;
			laction.renderEntity.shaderParms[SHADERPARM_GREEN] = (fxaction.fadeInTime) ? fadePct : 1.0f - fadePct;
			laction.renderEntity.shaderParms[SHADERPARM_BLUE] = (fxaction.fadeInTime) ? fadePct : 1.0f - fadePct;

			gameRenderWorld->UpdateEntityDef( laction.modelDefHandle, &laction.renderEntity );
		}
		if ( laction.lightDefHandle != -1 ) {
			laction.renderLight.shaderParms[SHADERPARM_RED] = fxaction.lightColor.x * ( (fxaction.fadeInTime) ? fadePct : 1.0f - fadePct );
			laction.renderLight.shaderParms[SHADERPARM_GREEN] = fxaction.lightColor.y * ( (fxaction.fadeInTime) ? fadePct : 1.0f - fadePct );
			laction.renderLight.shaderParms[SHADERPARM_BLUE] = fxaction.lightColor.z * ( (fxaction.fadeInTime) ? fadePct : 1.0f - fadePct );

			gameRenderWorld->UpdateLightDef( laction.lightDefHandle, &laction.renderLight );
		}
	}
}

/*
================
idEntityFx::Run
================
*/
void idEntityFx::Run( int time ) {
	int ieff, j;
	idEntity *ent = NULL;
	const idDict *projectileDef = NULL;
	idProjectile *projectile = NULL;

	if ( !fxEffect ) {
		return;
	}

	for( ieff = 0; ieff < fxEffect->events.Num(); ieff++ ) {
		const idFXSingleAction& fxaction = fxEffect->events[ieff];
		idFXLocalAction& laction = actions[ieff];

		//
		// if we're currently done with this one
		//
		if ( laction.start == -1 ) {
			continue;
		}

		//
		// see if it's delayed
		//
		if ( laction.delay ) {
			if ( laction.start + (time - laction.start) < laction.start + (laction.delay * 1000) ) {
				continue;
			}
		}

		//
		// each event can have it's own delay and restart
		//
		int actualStart = laction.delay ? laction.start + (int)( laction.delay * 1000 ) : laction.start;
		float pct = (float)( time - actualStart ) / (1000 * fxaction.duration );
		if ( pct >= 1.0f ) {
			laction.start = -1;
			float totalDelay = 0.0f;
			if ( fxaction.restart ) {
				if ( fxaction.random1 || fxaction.random2 ) {
					totalDelay = fxaction.random1 + gameLocal.random.RandomFloat() * (fxaction.random2 - fxaction.random1);
				} else {
					totalDelay = fxaction.delay;
				}
				laction.delay = totalDelay;
				laction.start = time;
			}
			continue;
		}

		if ( fxaction.fire.Length() ) {
			for( j = 0; j < fxEffect->events.Num(); j++ ) {
				if ( fxEffect->events[j].name.Icmp( fxaction.fire ) == 0 ) {
					actions[j].delay = 0;
				}
			}
		}

		idFXLocalAction *useAction;
		if ( fxaction.sibling == -1 ) {
			useAction = &laction;
		} else {
			useAction = &actions[fxaction.sibling];
		}
		assert( useAction );

		switch( fxaction.type ) {
			case FX_ATTACHLIGHT:
			case FX_LIGHT: {
				if ( useAction->lightDefHandle == -1 ) {
					if ( fxaction.type == FX_LIGHT ) {
						memset( &useAction->renderLight, 0, sizeof( renderLight_t ) );
						useAction->renderLight.origin = GetPhysics()->GetOrigin() + fxaction.offset;
						useAction->renderLight.axis = GetPhysics()->GetAxis();
						useAction->renderLight.lightRadius[0] = fxaction.lightRadius;
						useAction->renderLight.lightRadius[1] = fxaction.lightRadius;
						useAction->renderLight.lightRadius[2] = fxaction.lightRadius;
						useAction->renderLight.shader = declManager->FindMaterial( fxaction.data, false );
						useAction->renderLight.shaderParms[ SHADERPARM_RED ]	= fxaction.lightColor.x;
						useAction->renderLight.shaderParms[ SHADERPARM_GREEN ]	= fxaction.lightColor.y;
						useAction->renderLight.shaderParms[ SHADERPARM_BLUE ]	= fxaction.lightColor.z;
						useAction->renderLight.shaderParms[ SHADERPARM_TIMESCALE ]	= 1.0f;
						useAction->renderLight.shaderParms[ SHADERPARM_TIMEOFFSET ] = -MS2SEC( time );
						useAction->renderLight.referenceSound = refSound.referenceSound;
						useAction->renderLight.pointLight = true;
						if ( fxaction.noshadows ) {
							useAction->renderLight.noShadows = true;
						}
						useAction->lightDefHandle = gameRenderWorld->AddLightDef( &useAction->renderLight );
					}
					if ( fxaction.noshadows ) {
						for( j = 0; j < fxEffect->events.Num(); j++ ) {
							idFXLocalAction& laction2 = actions[j];
							if ( laction2.modelDefHandle != -1 ) {
								laction2.renderEntity.noShadow = true;
							}
						}
					}
				}
				ApplyFade( fxaction, *useAction, time, actualStart );
				break;
			}
			case FX_SOUND: {
				if ( !useAction->soundStarted ) {
					useAction->soundStarted = true;
					const idSoundShader *shader = declManager->FindSound(fxaction.data);
					StartSoundShader( shader, SND_CHANNEL_ANY, 0, false, NULL );
					for( j = 0; j < fxEffect->events.Num(); j++ ) {
						idFXLocalAction& laction2 = actions[j];
						if ( laction2.lightDefHandle != -1 ) {
							laction2.renderLight.referenceSound = refSound.referenceSound;
							gameRenderWorld->UpdateLightDef( laction2.lightDefHandle, &laction2.renderLight );
						}
					}
				}
				break;
			}
			case FX_DECAL: {
				if ( !useAction->decalDropped ) {
					useAction->decalDropped = true;
					gameLocal.ProjectDecal( GetPhysics()->GetOrigin(), GetPhysics()->GetGravity(), 8.0f, true, fxaction.size, fxaction.data );
				}
				break;
			}
			case FX_SHAKE: {
				if ( !useAction->shakeStarted ) {
					idDict args;
					args.Clear();
					args.SetFloat( "kick_time", fxaction.shakeTime );
					args.SetFloat( "kick_amplitude", fxaction.shakeAmplitude );
					for ( j = 0; j < gameLocal.numClients; j++ ) {
						idPlayer *player = gameLocal.GetClientByNum( j );
						if ( player && ( player->GetPhysics()->GetOrigin() - GetPhysics()->GetOrigin() ).LengthSqr() < Square( fxaction.shakeDistance ) ) {
							if ( !gameLocal.isMultiplayer || !fxaction.shakeIgnoreMaster || GetBindMaster() != player ) {
								player->playerView.DamageImpulse( fxaction.offset, &args );
							}
						}
					}
					if ( fxaction.shakeImpulse != 0.0f && fxaction.shakeDistance != 0.0f ) {
						idEntity *ignore_ent = NULL;
						if ( gameLocal.isMultiplayer ) {
							ignore_ent = this;
							if ( fxaction.shakeIgnoreMaster ) {
								ignore_ent = GetBindMaster();
							}
						}
						// lookup the ent we are bound to?
						gameLocal.RadiusPush( GetPhysics()->GetOrigin(), fxaction.shakeDistance, fxaction.shakeImpulse, this, ignore_ent, 1.0f, true );
					}
					useAction->shakeStarted = true;
				}
				break;
			}
			case FX_ATTACHENTITY:
			case FX_PARTICLE:
			case FX_MODEL: {
				if ( useAction->modelDefHandle == -1 ) {
					memset( &useAction->renderEntity, 0, sizeof( renderEntity_t ) );
					useAction->renderEntity.origin = GetPhysics()->GetOrigin() + fxaction.offset;
					useAction->renderEntity.axis = (fxaction.explicitAxis) ? fxaction.axis : GetPhysics()->GetAxis();
					useAction->renderEntity.hModel = renderModelManager->FindModel( fxaction.data );
					useAction->renderEntity.shaderParms[ SHADERPARM_RED ]		= 1.0f;
					useAction->renderEntity.shaderParms[ SHADERPARM_GREEN ]		= 1.0f;
					useAction->renderEntity.shaderParms[ SHADERPARM_BLUE ]		= 1.0f;
					useAction->renderEntity.shaderParms[ SHADERPARM_TIMEOFFSET ] = -MS2SEC( time );
					useAction->renderEntity.shaderParms[3] = 1.0f;
					useAction->renderEntity.shaderParms[5] = 0.0f;
					if ( useAction->renderEntity.hModel ) {
						useAction->renderEntity.bounds = useAction->renderEntity.hModel->Bounds( &useAction->renderEntity );
					}
					useAction->modelDefHandle = gameRenderWorld->AddEntityDef( &useAction->renderEntity );
				} else if ( fxaction.trackOrigin ) {
					useAction->renderEntity.origin = GetPhysics()->GetOrigin() + fxaction.offset;
					useAction->renderEntity.axis = fxaction.explicitAxis ? fxaction.axis : GetPhysics()->GetAxis();
					gameRenderWorld->UpdateEntityDef( useAction->modelDefHandle, &useAction->renderEntity );
				}
				ApplyFade( fxaction, *useAction, time, actualStart );
				break;
			}
			case FX_LAUNCH: {
				if ( gameLocal.isClient ) {
					// client never spawns entities outside of ClientReadSnapshot
					useAction->launched = true;
					break;
				}
				if ( !useAction->launched ) {
					useAction->launched = true;
					projectile = NULL;
					// FIXME: may need to cache this if it is slow
					projectileDef = gameLocal.FindEntityDefDict( fxaction.data, false );
					if ( !projectileDef ) {
						gameLocal.Warning( "projectile \'%s\' not found", fxaction.data.c_str() );
					} else {
						gameLocal.SpawnEntityDef( *projectileDef, &ent, false );
						if ( ent && ent->IsType( idProjectile::Type ) ) {
							projectile = ( idProjectile * )ent;
							projectile->Create( this, GetPhysics()->GetOrigin(), GetPhysics()->GetAxis()[0] );
							projectile->Launch( GetPhysics()->GetOrigin(), GetPhysics()->GetAxis()[0], vec3_origin );
						}
					}
				}
				break;
			}
			case FX_SHOCKWAVE: {
				if ( gameLocal.isClient ) {
					useAction->shakeStarted = true;
					break;
				}
				if ( !useAction->shakeStarted ) {
					idStr	shockDefName;
					useAction->shakeStarted = true;

					shockDefName = fxaction.data;
					if ( !shockDefName.Length() ) {
						shockDefName = "func_shockwave";
					}

					projectileDef = gameLocal.FindEntityDefDict( shockDefName, false );
					if ( !projectileDef ) {
						gameLocal.Warning( "shockwave \'%s\' not found", shockDefName.c_str() );
					} else {
						gameLocal.SpawnEntityDef( *projectileDef, &ent );
						ent->SetOrigin( GetPhysics()->GetOrigin() + fxaction.offset );
						ent->PostEventMS( &EV_Remove, ent->spawnArgs.GetInt( "duration" ) );
					}
				}
				break;
			}
		}
	}
}

/*
================
idEntityFx::idEntityFx
================
*/
idEntityFx::idEntityFx() {
	fxEffect = NULL;
	started = -1;
	nextTriggerTime = -1;
	fl.networkSync = true;
}

/*
================
idEntityFx::~idEntityFx
================
*/
idEntityFx::~idEntityFx() {
	CleanUp();
	fxEffect = NULL;
}

/*
================
idEntityFx::Spawn
================
*/
void idEntityFx::Spawn( void ) {

	if ( g_skipFX.GetBool() ) {
		return;
	}

	const char *fx;
	nextTriggerTime = 0;
	fxEffect = NULL;
	if ( spawnArgs.GetString( "fx", "", &fx ) ) {
		systemName = fx;
	}
	if ( !spawnArgs.GetBool( "triggered" ) ) {
		Setup( fx );
		if ( spawnArgs.GetBool( "test" ) || spawnArgs.GetBool( "start" ) || spawnArgs.GetFloat ( "restart" ) ) {
			PostEventMS( &EV_Activate, 0, this );
		}
	}
}

/*
================
idEntityFx::Think

  Clears any visual fx started when {item,mob,player} was spawned
================
*/
void idEntityFx::Think( void ) {
	if ( g_skipFX.GetBool() ) {
		return;
	}

	if ( thinkFlags & TH_THINK ) {
		Run( gameLocal.time );
	}

	RunPhysics();
	Present();
}

/*
================
idEntityFx::Event_ClearFx

  Clears any visual fx started when item(mob) was spawned
================
*/
void idEntityFx::Event_ClearFx( void ) {

	if ( g_skipFX.GetBool() ) {
		return;
	}

	Stop();
	CleanUp();
	BecomeInactive( TH_THINK );

	if ( spawnArgs.GetBool("test") ) {
		PostEventMS( &EV_Activate, 0, this );
	} else {
		if ( spawnArgs.GetFloat( "restart" ) || !spawnArgs.GetBool( "triggered")) {
			float rest = spawnArgs.GetFloat( "restart", "0" );
			if ( rest == 0.0f ) {
				PostEventSec( &EV_Remove, 0.1f );
			} else {
				rest *= gameLocal.random.RandomFloat();
				PostEventSec( &EV_Activate, rest, this );
			}
		}
	}
}

/*
================
idEntityFx::Event_Trigger
================
*/
void idEntityFx::Event_Trigger( idEntity *activator ) {

	if ( g_skipFX.GetBool() ) {
		return;
	}

	float		fxActionDelay;
	const char *fx;

	if ( gameLocal.time < nextTriggerTime ) {
		return;
	}

	if ( spawnArgs.GetString( "fx", "", &fx) ) {
		Setup( fx );
		Start( gameLocal.time );
		PostEventMS( &EV_Fx_KillFx, Duration() );
		BecomeActive( TH_THINK );
	}

	fxActionDelay = spawnArgs.GetFloat( "fxActionDelay" );
	if ( fxActionDelay != 0.0f ) {
		nextTriggerTime = gameLocal.time + SEC2MS( fxActionDelay );
	} else {
		// prevent multiple triggers on same frame
		nextTriggerTime = gameLocal.time + 1;
	}
	PostEventSec( &EV_Fx_Action, fxActionDelay, activator );
}


/*
================
idEntityFx::StartFx
================
*/
idEntityFx *idEntityFx::StartFx( const char *fx, const idVec3 *useOrigin, const idMat3 *useAxis, idEntity *ent, bool bind ) {

	if ( g_skipFX.GetBool() || !fx || !*fx ) {
		return NULL;
	}

	idDict args;
	args.SetBool( "start", true );
	args.Set( "fx", fx );
	idEntityFx *nfx = static_cast<idEntityFx *>( gameLocal.SpawnEntityType( idEntityFx::Type, &args ) );
	if ( nfx->Joint() && *nfx->Joint() ) {
		nfx->BindToJoint( ent, nfx->Joint(), true );
		nfx->SetOrigin( vec3_origin );
	} else {
		nfx->SetOrigin( (useOrigin) ? *useOrigin : ent->GetPhysics()->GetOrigin() );
		nfx->SetAxis( (useAxis) ? *useAxis : ent->GetPhysics()->GetAxis() );
	}

	if ( bind ) {
		// never bind to world spawn
		if ( ent != gameLocal.world ) {
			nfx->Bind( ent, true );
		}
	}
	nfx->Show();
	return nfx;
}

/*
=================
idEntityFx::WriteToSnapshot
=================
*/
void idEntityFx::WriteToSnapshot( idBitMsgDelta &msg ) const {
	GetPhysics()->WriteToSnapshot( msg );
	WriteBindToSnapshot( msg );
	msg.WriteInt( ( fxEffect != NULL ) ? gameLocal.ServerRemapDecl( -1, DECL_FX, fxEffect->Index() ) : -1 );
	msg.WriteInt( started );
}

/*
=================
idEntityFx::ReadFromSnapshot
=================
*/
void idEntityFx::ReadFromSnapshot( const idBitMsgDelta &msg ) {
	int fx_index, start_time, max_lapse;

	GetPhysics()->ReadFromSnapshot( msg );
	ReadBindFromSnapshot( msg );
	fx_index = gameLocal.ClientRemapDecl( DECL_FX, msg.ReadInt() );
	start_time = msg.ReadInt();

	if ( fx_index != -1 && start_time > 0 && !fxEffect && started < 0 ) {
		spawnArgs.GetInt( "effect_lapse", "1000", max_lapse );
		if ( gameLocal.time - start_time > max_lapse ) {
			// too late, skip the effect completely
			started = 0;
			return;
		}
		const idDeclFX *fx = static_cast<const idDeclFX *>( declManager->DeclByIndex( DECL_FX, fx_index ) );
		if ( !fx ) {
			gameLocal.Error( "FX at index %d not found", fx_index );
		}
		fxEffect = fx;
		Setup( fx->GetName() );
		Start( start_time );
	}
}

/*
=================
idEntityFx::ClientPredictionThink
=================
*/
void idEntityFx::ClientPredictionThink( void ) {
	if ( gameLocal.isNewFrame ) {
		Run( gameLocal.time );
	}
	RunPhysics();
	Present();
}

/*
===============================================================================

  idTeleporter

===============================================================================
*/

CLASS_DECLARATION( idEntityFx, idTeleporter )
	EVENT( EV_Fx_Action,	idTeleporter::Event_DoAction )
END_CLASS

/*
================
idTeleporter::Event_DoAction
================
*/
void idTeleporter::Event_DoAction( idEntity *activator ) {
	idAngles a( 0, spawnArgs.GetFloat( "angle" ), 0 );
	activator->Teleport( GetPhysics()->GetOrigin(), a, NULL );
}

/*
===============================================================================

  idQuake4Effects

===============================================================================
*/

// all is as the sound shader has it
static const soundShaderParms_t quake4FxSound = { 0 };

idQuake4Effects::idQuake4Effects() {
	for ( int i = 0; i < QUAKE4_MAX_EFFECTS; i++ ) {
		effects[ i ].serial = 0;
	}
	for ( int i = 0; i < QUAKE4_MAX_DEBRIS; i++ ) {
		debris[ i ].def = NULL;
	}
	lastSerial = 0;
	numUsed = 0;
}

void idQuake4Effects::Clear( void ) {
	for ( int i = 0; i < numUsed; i++ ) {
		if ( effects[ i ].serial ) {
			Free( effects[ i ] );
		}
	}
	for ( int i = 0; i < QUAKE4_MAX_DEBRIS; i++ ) {
		FreeDebris( debris[ i ] );
	}
	numUsed = 0;
}

quake4Effect_t *idQuake4Effects::Get( int handle ) {
	quake4Effect_t &effect = effects[ ( handle & 0xffff ) % QUAKE4_MAX_EFFECTS ];

	return handle && effect.serial == handle >> 16 ? &effect : NULL;
}

void idQuake4Effects::Aim( int handle ) {
	quake4Effect_t *effect = Get( handle );

	if ( effect ) {
		effect->aims = true;
	}
}

bool idQuake4Effects::IsPlaying( int handle ) const {
	return handle && effects[ ( handle & 0xffff ) % QUAKE4_MAX_EFFECTS ].serial == handle >> 16;
}

int idQuake4Effects::Playing( const char *name, const idEntity *owner, jointHandle_t joint ) const {
	const idRenderModel *model = Find( name );

	for ( int i = 0; model && i < numUsed; i++ ) {
		const quake4Effect_t &effect = effects[ i ];
		if ( effect.serial && effect.model == model && effect.joint == joint && effect.bound && effect.run.stopped <= 0.0f && effect.owner.GetEntity() == owner ) {
			return ( effect.serial << 16 ) | i;
		}
	}
	return 0;
}

idRenderModel *idQuake4Effects::Find( const char *name ) {
	if ( !name[ 0 ] ) {
		return NULL;
	}
	idStr file = name;
	file.DefaultFileExtension( ".fx" );
	idRenderModel *model = renderModelManager->FindModel( file );
	return model && model->Quake4Effect() ? model : NULL;
}

const char *idQuake4Effects::ImpactName( const idDict &dict, const trace_t &hit ) {
	const idMaterial *material = hit.c.material;

	if ( material ) {
		const char *type = material->GetQuake4Type();
		if ( material->HasQuake4Map() ) {
			// it is not all of one: what is drawn there says which
			modelTrace_t drawn;
			if ( gameRenderWorld->Trace( drawn, hit.c.point + hit.c.normal * 8.0f, hit.c.point - hit.c.normal * 8.0f, 0.0f, false, true ) ) {
				type = drawn.quake4Type;
			}
		}
		if ( type[ 0 ] ) {
			if ( !idStr::Icmp( type, "none" ) ) {
				return "";
			}
			const char *name = dict.GetString( va( "fx_impact_%s", type ) );
			if ( name[ 0 ] ) {
				return name;
			}
		}
	}
	return dict.GetString( "fx_impact" );
}

/*
================
idQuake4Effects::Precache
================
*/
void idQuake4Effects::Precache( const char *name, int depth ) {
	const idRenderModel *model = Find( name );

	if ( !model ) {
		return;
	}
	const quake4fx_def_t *def = model->Quake4Effect();
	for ( int i = 0; i < def->numSegments; i++ ) {
		const quake4fx_segment_t &segment = def->segments[ i ];

		if ( segment.splat[ 0 ] && idStr::Icmp( segment.splat, name ) && depth < 4 ) {
			Precache( segment.splat, depth + 1 );
		}
		if ( segment.particle == QUAKE4FX_DEBRIS && segment.other[ 0 ] ) {
			gameLocal.FindEntityDef( segment.other, false );
		} else if ( segment.kind == QUAKE4FX_EFFECT && segment.other[ 0 ] && idStr::Icmp( segment.other, name ) ) {
			const idRenderModel *other = Find( segment.other );
			if ( other && other != model ) {
				const quake4fx_def_t *then = other->Quake4Effect();
				for ( int j = 0; j < then->numSegments; j++ ) {
					if ( then->segments[ j ].particle == QUAKE4FX_DEBRIS && then->segments[ j ].other[ 0 ] ) {
						gameLocal.FindEntityDef( then->segments[ j ].other, false );
					}
				}
			}
		}
	}
}

/*
================
Debris

A piece is no entity: it has a model, a way to go until it hits something,
and perhaps smoke behind it. The number of them is fixed, the one that would
be gone first makes room.
================
*/
void idQuake4Effects::Throw( const idDict *def, const idVec3 &origin, const idMat3 &axis, const idVec3 &velocity, const idVec3 &spin, float life, float gravity ) {
	const float now = MS2SEC( gameLocal.time );
	const float world = gameLocal.GetGravity().Length();
	int place = 0;

	if ( !def || !def->GetString( "model" )[ 0 ] ) {
		return;
	}
	idRenderModel *model = renderModelManager->FindModel( def->GetString( "model" ) );
	if ( !model || model->IsDefaultModel() ) {
		return;
	}
	for ( int i = 0; i < QUAKE4_MAX_DEBRIS; i++ ) {
		if ( !debris[ i ].def ) {
			place = i;
			break;
		}
		if ( debris[ i ].piece.piece_ends < debris[ place ].piece.piece_ends ) {
			place = i;
		}
	}

	quake4Debris_t &one = debris[ place ];
	quake4_debris_piece_t &piece = one.piece;

	FreeDebris( one );
	one.def = def;
	one.scale = def->GetFloat( "scale", "1" );
	one.passes = def->GetBool( "nonsolid" );
	one.sounded = false;
	one.seenTime = gameLocal.time;
	one.trail = def->GetString( "fx_trail" )[ 0 ] ? Play( def->GetString( "fx_trail" ), origin, axis, true ) : 0;
	one.entityHandle = -1;
	one.sound = NULL;

	memset( &piece, 0, sizeof( piece ) );
	memcpy( piece.piece_pos, origin.ToFloatPtr(), sizeof( piece.piece_pos ) );
	memcpy( piece.piece_vel, velocity.ToFloatPtr(), sizeof( piece.piece_vel ) );
	memcpy( piece.piece_axis, axis.ToFloatPtr(), sizeof( piece.piece_axis ) );
	memcpy( piece.piece_spin, spin.ToFloatPtr(), sizeof( piece.piece_spin ) );
	piece.piece_began = now;
	piece.piece_ends = now + ( life > 0.0f ? life : def->GetFloat( "duration", "5" ) );
	piece.piece_gravity = gravity >= 0.0f ? world * gravity : ( def->GetFloat( "density", "1" ) > 0.0f ? world : 0.0f );
	piece.piece_drag = def->GetFloat( "linear_friction", "0.1" );
	piece.piece_bounce = idMath::ClampFloat( 0.3f, 0.6f, def->GetFloat( "bouncyness" ) );
	piece.piece_rub = idMath::ClampFloat( 0.0f, 0.9f, def->GetFloat( "friction", "0.2" ) );
	PlaceDebris( one );
}

void idQuake4Effects::Eject( const idDict *def, const idVec3 &origin, const idMat3 &view, const idVec3 &velocity ) {
	idVec3 linear, angular;

	if ( !def ) {
		return;
	}
	linear = def->GetVector( "linear_velocity" );
	angular = def->GetVector( "angular_velocity" );
	const idVec3 linearRange = def->GetVector( "linear_velocity_range" );
	const idVec3 angularRange = def->GetVector( "angular_velocity_range" );
	for ( int i = 0; i < 3; i++ ) {
		linear[ i ] *= 1.0f + linearRange[ i ] * gameLocal.random.CRandomFloat();
		angular[ i ] = DEG2RAD( angular[ i ] ) * ( 1.0f + angularRange[ i ] * gameLocal.random.CRandomFloat() );
	}
	Throw( def, origin, view, velocity + linear * view, angular * view );
}

void idQuake4Effects::FreeDebris( quake4Debris_t &one ) {
	if ( !one.def ) {
		return;
	}
	if ( one.entityHandle != -1 ) {
		gameRenderWorld->FreeEntityDef( one.entityHandle );
	}
	if ( one.sound ) {
		one.sound->Free( false );
	}
	Stop( one.trail );
	one.def = NULL;
}

void idQuake4Effects::PlaceDebris( quake4Debris_t &one ) {
	const float now = MS2SEC( gameLocal.time );
	const float size = one.scale * quake4_debris_size( &one.piece, now );
	renderEntity_t &renderEntity = one.renderEntity;
	idVec3 origin, velocity;
	idMat3 axis;

	quake4_debris_at( &one.piece, now, origin.ToFloatPtr(), velocity.ToFloatPtr(), &axis[ 0 ][ 0 ] );
	if ( one.entityHandle == -1 ) {
		memset( &renderEntity, 0, sizeof( renderEntity ) );
		renderEntity.hModel = renderModelManager->FindModel( one.def->GetString( "model" ) );
		renderEntity.noShadow = true;
		for ( int i = 0; i < 4; i++ ) {
			renderEntity.shaderParms[ i ] = 1.0f;
		}
	} else if ( renderEntity.origin == origin && renderEntity.axis == axis * size ) {
		return;
	}
	renderEntity.origin = origin;
	renderEntity.axis = axis * size;
	renderEntity.bounds = renderEntity.hModel->Bounds( &renderEntity );
	if ( one.entityHandle == -1 ) {
		one.entityHandle = gameRenderWorld->AddEntityDef( &renderEntity );
	} else {
		gameRenderWorld->UpdateEntityDef( one.entityHandle, &renderEntity );
	}
	if ( one.trail ) {
		const float whole = one.def->GetFloat( "trailAttenuateSpeed", "200" );
		const float fast = velocity.Length();
		Move( one.trail, origin, fast > 1.0f ? velocity.ToMat3() : axis );
		SetStrength( one.trail, whole > 0.0f ? Min( 1.0f, fast / whole ) : 1.0f );
		if ( one.piece.piece_rests ) {
			Stop( one.trail );
			one.trail = 0;
		}
	}
}

void idQuake4Effects::ThinkDebris( quake4Debris_t &one ) {
	const float before = MS2SEC( one.seenTime );
	const float now = MS2SEC( gameLocal.time );

	one.seenTime = gameLocal.time;
	if ( now >= one.piece.piece_ends ) {
		FreeDebris( one );
		return;
	}
	if ( !one.piece.piece_rests && !one.passes && now > before ) {
		idVec3 from, to;
		trace_t tr;

		quake4_debris_at( &one.piece, before, from.ToFloatPtr(), NULL, NULL );
		quake4_debris_at( &one.piece, now, to.ToFloatPtr(), NULL, NULL );
		gameLocal.clip.TracePoint( tr, from, to, CONTENTS_SOLID, NULL );
		if ( tr.fraction < 1.0f ) {
			const idVec3 at = tr.endpos + tr.c.normal * 0.25f;
			const float hard = quake4_debris_hit( &one.piece, before + ( now - before ) * tr.fraction, at.ToFloatPtr(), tr.c.normal.ToFloatPtr() );
			const char *name = one.def->GetString( "snd_bounce" );

			if ( name[ 0 ] && hard > 40.0f && !( one.sounded && one.def->GetBool( "bounce_sound_once" ) ) ) {
				if ( !one.sound ) {
					one.sound = gameSoundWorld->AllocSoundEmitter();
				}
				one.sound->UpdateEmitter( at, 0, &quake4FxSound );
				one.sound->StartSound( declManager->FindSound( name ), SND_CHANNEL_ANY, gameLocal.random.RandomFloat() );
				one.sounded = true;
			}
		}
	}
	PlaceDebris( one );
}

void idQuake4Effects::Move( int handle, const idVec3 &origin, const idMat3 &axis ) {
	quake4Effect_t *effect = Get( handle );

	if ( effect && !effect->bound ) {
		effect->offset = origin;
		effect->axis = axis;
	}
}

int idQuake4Effects::Start( const char *name, bool loop ) {
	idRenderModel *model = Find( name );
	int i;

	if ( !model ) {
		return 0;
	}
	for ( i = 0; i < QUAKE4_MAX_EFFECTS && effects[ i ].serial; i++ ) {
	}
	if ( i == QUAKE4_MAX_EFFECTS ) {
		return 0;
	}
	if ( i >= numUsed ) {
		numUsed = i + 1;
	}
	lastSerial = ( lastSerial + 1 ) & 0x7fff;
	if ( !lastSerial ) {
		lastSerial = 1;
	}

	const quake4fx_def_t *	def = model->Quake4Effect();
	quake4Effect_t &		effect = effects[ i ];

	effect.serial = lastSerial;
	effect.model = model;
	effect.owner = NULL;
	effect.joint = INVALID_JOINT;
	effect.offset.Zero();
	effect.axis.Identity();
	effect.bound = false;
	effect.leaves = false;
	effect.lands = false;
	effect.aims = false;
	effect.keepUntil = 0;
	effect.seenTime = gameLocal.time - 1;
	effect.entityHandle = -1;
	effect.sound = NULL;
	for ( int j = 0; j < QUAKE4_MAX_FX_LIGHTS; j++ ) {
		effect.lightHandles[ j ] = -1;
	}
	for ( int j = 0; j < def->numSegments; j++ ) {
		if ( def->segments[ j ].kind == QUAKE4FX_EMITTER && !def->segments[ j ].locked ) {
			effect.leaves = true;
		}
		if ( def->segments[ j ].lands ) {
			effect.lands = true;
		}
	}
	memset( &effect.renderEntity, 0, sizeof( effect.renderEntity ) );
	effect.renderEntity.hModel = model;
	effect.renderEntity.axis.Identity();
	effect.renderEntity.noShadow = true;
	effect.renderEntity.noSelfShadow = true;
	effect.renderEntity.quake4Fx = &effect.run;
	memset( &effect.run, 0, sizeof( effect.run ) );
	effect.run.places = effect.places;
	effect.run.floor = effect.lands ? &effect.ground : NULL;
	effect.ground.known = 0;
	effect.run.loop = loop;
	effect.run.seed = (unsigned)( lastSerial * 7919 + i );
	effect.run.began = MS2SEC( gameLocal.time );
	effect.run.strength = 1.0f;
	for ( int j = 0; j < 4; j++ ) {
		effect.run.color[ j ] = 1.0f;
		effect.renderEntity.shaderParms[ j ] = 1.0f;
	}
	effect.renderEntity.shaderParms[ SHADERPARM_TIMEOFFSET ] = -effect.run.began;
	return ( lastSerial << 16 ) | i;
}

int idQuake4Effects::Play( const char *name, const idVec3 &origin, const idMat3 &axis, bool loop, const idVec3 *end ) {
	const int handle = Start( name, loop );
	quake4Effect_t *effect = Get( handle );

	if ( effect ) {
		effect->offset = origin;
		effect->axis = axis;
		SetEnd( handle, end ? *end : origin );
		Present( *effect );
	}
	return handle;
}

int idQuake4Effects::PlayBound( const char *name, idEntity *owner, jointHandle_t joint, const idVec3 &offset, const idMat3 &axis, bool loop ) {
	const int handle = Start( name, loop );
	quake4Effect_t *effect = Get( handle );

	if ( effect ) {
		effect->owner = owner;
		effect->bound = true;
		effect->joint = joint;
		effect->offset = offset;
		effect->axis = axis;
		Present( *effect );
		if ( effect->serial ) {
			SetEnd( handle, effect->renderEntity.origin );
		}
	}
	return handle;
}

void idQuake4Effects::Free( quake4Effect_t &effect ) {
	if ( effect.entityHandle != -1 ) {
		gameRenderWorld->FreeEntityDef( effect.entityHandle );
	}
	for ( int i = 0; i < QUAKE4_MAX_FX_LIGHTS; i++ ) {
		if ( effect.lightHandles[ i ] != -1 ) {
			gameRenderWorld->FreeLightDef( effect.lightHandles[ i ] );
		}
	}
	if ( effect.sound ) {
		effect.sound->Free( false );
	}
	effect.sound = NULL;
	effect.serial = 0;
}

void idQuake4Effects::Stop( int handle ) {
	quake4Effect_t *effect = Get( handle );

	if ( effect && effect->run.stopped <= 0.0f ) {
		effect->run.stopped = MS2SEC( gameLocal.time );
		if ( effect->sound && effect->run.loop ) {
			effect->sound->StopSound( SND_CHANNEL_ANY );
		}
	}
}

void idQuake4Effects::Stop( const idEntity *owner, const char *name ) {
	const idRenderModel *model = Find( name );

	for ( int i = 0; i < numUsed; i++ ) {
		if ( effects[ i ].serial && effects[ i ].owner.GetEntity() == owner && ( !name[ 0 ] || effects[ i ].model == model ) ) {
			Stop( ( effects[ i ].serial << 16 ) | i );
		}
	}
}

void idQuake4Effects::SetEnd( int handle, const idVec3 &end ) {
	quake4Effect_t *effect = Get( handle );

	if ( effect ) {
		effect->run.end[ 0 ] = end.x;
		effect->run.end[ 1 ] = end.y;
		effect->run.end[ 2 ] = end.z;
	}
}

void idQuake4Effects::SetStrength( int handle, float strength ) {
	quake4Effect_t *effect = Get( handle );

	if ( effect ) {
		effect->run.strength = strength;
	}
}

void idQuake4Effects::SetColor( int handle, const idVec4 &color ) {
	quake4Effect_t *effect = Get( handle );

	if ( effect ) {
		for ( int i = 0; i < 4; i++ ) {
			effect->run.color[ i ] = color[ i ];
		}
	}
}

void idQuake4Effects::Keep( int handle, int msec ) {
	quake4Effect_t *effect = Get( handle );

	if ( effect ) {
		effect->keepUntil = gameLocal.time + msec;
	}
}

/*
================
idQuake4Effects::Place

Where it is now, and where it was, for what it leaves behind
================
*/
void idQuake4Effects::Place( quake4Effect_t &effect ) {
	renderEntity_t &renderEntity = effect.renderEntity;
	idEntity *owner = effect.bound ? effect.owner.GetEntity() : NULL;

	if ( effect.bound && !owner ) {
		// it stays where its owner went
		effect.bound = false;
		effect.offset = renderEntity.origin;
		effect.axis = renderEntity.axis;
		if ( effect.run.loop && effect.run.stopped <= 0.0f ) {
			effect.run.stopped = MS2SEC( gameLocal.time );
			if ( effect.sound ) {
				effect.sound->StopSound( SND_CHANNEL_ANY );
			}
		}
	}
	if ( !owner ) {
		renderEntity.origin = effect.offset;
		renderEntity.axis = effect.axis;
		return;
	}

	const renderEntity_t *of = owner->GetRenderEntity();
	idVec3 origin = owner->GetPhysics()->GetOrigin();
	idMat3 axis = owner->GetPhysics()->GetAxis();
	if ( effect.joint != INVALID_JOINT && owner->GetAnimator() ) {
		idVec3 jointOrigin;
		idMat3 jointAxis;
		if ( owner->GetAnimator()->GetJointTransform( effect.joint, gameLocal.time, jointOrigin, jointAxis ) ) {
			origin = of->origin + jointOrigin * of->axis;
			axis = jointAxis * of->axis;
		}
	} else if ( owner->IsType( idActor::Type ) ) {
		origin = of->origin;
		axis = of->axis;
	}
	renderEntity.origin = origin + effect.offset * axis;
	renderEntity.axis = effect.axis * axis;
	if ( effect.aims ) {
		idVec3 way = idVec3( effect.run.end[ 0 ], effect.run.end[ 1 ], effect.run.end[ 2 ] ) - renderEntity.origin;
		if ( way.Normalize() > 0.1f ) {
			renderEntity.axis = way.ToMat3();
		}
	}
	renderEntity.weaponDepthHack = of->weaponDepthHack;
	renderEntity.allowSurfaceInViewID = of->allowSurfaceInViewID;
	renderEntity.suppressSurfaceInViewID = of->suppressSurfaceInViewID;

	if ( !effect.leaves ) {
		return;
	}
	const float time = MS2SEC( gameLocal.time );
	int &num = effect.run.numPlaces;
	if ( num > 0 && time - effect.places[ num - 1 ].time < 0.033f ) {
		return;
	}
	if ( num == QUAKE4_MAX_PLACES ) {
		memmove( &effect.places[ 0 ], &effect.places[ 1 ], ( num - 1 ) * sizeof( effect.places[ 0 ] ) );
		num--;
	}
	effect.places[ num ].time = time;
	memcpy( effect.places[ num ].origin, renderEntity.origin.ToFloatPtr(), sizeof( effect.places[ num ].origin ) );
	memcpy( effect.places[ num ].axis, renderEntity.axis.ToFloatPtr(), sizeof( effect.places[ num ].axis ) );
	num++;
}

/*
================
idQuake4Effects::FindFloor

How high the ground is under it and around it, for what falls out of it: also
that which is an entity, as terrain often is. It is
the same for the same place, as a save does not have it. Under what moves it is
only looked for in the middle, as that is every frame.
================
*/
void idQuake4Effects::FindFloor( quake4Effect_t &effect ) {
	const float			step = 64.0f;
	quake4fx_floor_t &	ground = effect.ground;
	const idVec3		origin = effect.renderEntity.origin;
	const idVec3		from = origin + effect.renderEntity.axis[ 0 ] * 2.0f + idVec3( 0.0f, 0.0f, 2.0f );
	trace_t				tr;

	if ( ground.known && origin.Compare( idVec3( ground.origin[ 0 ], ground.origin[ 1 ], ground.origin[ 2 ] ) ) ) {
		return;
	}
	const idEntity *owner = effect.owner.GetEntity();
	const bool moves = effect.owner.GetSpawnId() && !( owner && owner->IsType( idQuake4FxEntity::Type ) && !owner->GetBindMaster() );
	ground.known = 1;
	ground.step = step;
	memcpy( ground.origin, origin.ToFloatPtr(), sizeof( ground.origin ) );
	gameLocal.clip.TracePoint( tr, from, from - idVec3( 0.0f, 0.0f, 1024.0f ), CONTENTS_SOLID, NULL );
	const float middle = tr.fraction > 0.0f && tr.fraction < 1.0f ? tr.endpos.z : QUAKE4FX_NO_FLOOR;
	for ( int i = 0; i < 9; i++ ) {
		ground.height[ i ] = middle;
		if ( i == 4 || moves ) {
			continue;
		}
		const idVec3 there = from + idVec3( ( i % 3 - 1 ) * step, ( i / 3 - 1 ) * step, 0.0f );
		gameLocal.clip.TracePoint( tr, from, there, CONTENTS_SOLID, NULL );
		if ( tr.fraction < 1.0f ) {
			continue;		// it does not get there
		}
		gameLocal.clip.TracePoint( tr, there, there - idVec3( 0.0f, 0.0f, 1024.0f ), CONTENTS_SOLID, NULL );
		ground.height[ i ] = tr.fraction < 1.0f ? tr.endpos.z : QUAKE4FX_NO_FLOOR;
	}
}

/*
================
idQuake4Effects::Land

What came down since the last frame leaves its mark, or splashes
================
*/
void idQuake4Effects::Land( quake4Effect_t &effect, float before, float now ) {
	const quake4fx_def_t *	def = effect.model->Quake4Effect();
	const idVec3			origin = effect.renderEntity.origin;
	const idMat3			axis = effect.renderEntity.axis;
	const int				serial = effect.serial;

	for ( int i = 0; i < def->numSegments && effect.serial == serial; i++ ) {
		const quake4fx_segment_t &segment = def->segments[ i ];
		const int most = 4;
		float places[ most * 3 ];
		quake4fx_view_t view;

		if ( !segment.splat[ 0 ] || numUsed > QUAKE4_MAX_EFFECTS / 2 ) {
			continue;
		}
		const idVec3 gravity = idVec3( 0.0f, 0.0f, -1066.0f ) * axis.Transpose();
		const idVec3 end = ( idVec3( effect.run.end[ 0 ], effect.run.end[ 1 ], effect.run.end[ 2 ] ) - origin ) * axis.Transpose();
		memset( &view, 0, sizeof( view ) );
		view.def = def;
		view.table = Table;
		view.places = effect.run.places;
		view.numPlaces = effect.run.numPlaces;
		view.floor = effect.run.floor;
		view.now.time = MS2SEC( gameLocal.time );
		memcpy( view.now.origin, origin.ToFloatPtr(), sizeof( view.now.origin ) );
		memcpy( view.now.axis, axis.ToFloatPtr(), sizeof( view.now.axis ) );
		memcpy( view.gravity, gravity.ToFloatPtr(), sizeof( view.gravity ) );
		memcpy( view.end, end.ToFloatPtr(), sizeof( view.end ) );
		view.age = now;
		view.stopped = effect.run.stopped > 0.0f ? effect.run.stopped - effect.run.began : -1.0f;
		view.strength = effect.run.strength;
		view.seed = effect.run.seed;
		view.loop = effect.run.loop;

		const int num = quake4fx_landed( &view, i, before, now, places, most );
		for ( int j = 0; j < num; j++ ) {
			const idVec3 at = origin + idVec3( places[ j * 3 ], places[ j * 3 + 1 ], places[ j * 3 + 2 ] ) * axis;
			trace_t tr;
			gameLocal.clip.TracePoint( tr, at + idVec3( 0.0f, 0.0f, 12.0f ), at - idVec3( 0.0f, 0.0f, 12.0f ), CONTENTS_SOLID, NULL );
			if ( tr.fraction > 0.0f && tr.fraction < 1.0f ) {
				Play( segment.splat, tr.endpos, tr.c.normal.ToMat3() );
			}
		}
	}
}

/*
================
idQuake4Effects::Happen

What began since the last frame
================
*/
void idQuake4Effects::Happen( quake4Effect_t &effect ) {
	const quake4fx_def_t *	def = effect.model->Quake4Effect();
	const idVec3			origin = effect.renderEntity.origin;
	const idMat3			axis = effect.renderEntity.axis;
	const float				before = MS2SEC( effect.seenTime ) - effect.run.began;
	const float				now = MS2SEC( gameLocal.time ) - effect.run.began;
	const int				serial = effect.serial;

	effect.seenTime = gameLocal.time;
	if ( effect.lands ) {
		// also what was on its way when it was stopped
		Land( effect, before, now );
		if ( effect.serial != serial ) {
			return;
		}
	}
	if ( effect.run.stopped > 0.0f ) {
		return;
	}
	for ( int i = 0; i < def->numSegments && effect.serial == serial; i++ ) {
		const quake4fx_segment_t &segment = def->segments[ i ];

		if ( segment.particle == QUAKE4FX_DEBRIS ) {
			const idDict *what = gameLocal.FindEntityDefDict( segment.other, false );
			quake4fx_thrown_t thrown[ 8 ];
			quake4fx_view_t view;

			if ( !what ) {
				continue;
			}
			memset( &view, 0, sizeof( view ) );
			view.def = def;
			view.age = now;
			view.stopped = -1.0f;
			view.strength = effect.run.strength;
			view.seed = effect.run.seed;
			view.loop = effect.run.loop;
			view.now.axis[ 0 ] = view.now.axis[ 4 ] = view.now.axis[ 8 ] = 1.0f;
			const int num = quake4fx_throws( &view, i, before, now, thrown, 8 );
			for ( int j = 0; j < num; j++ ) {
				const quake4fx_thrown_t &one = thrown[ j ];
				const idVec3 at( one.origin[ 0 ], one.origin[ 1 ], one.origin[ 2 ] );
				const idVec3 way( one.velocity[ 0 ], one.velocity[ 1 ], one.velocity[ 2 ] );
				const idVec3 spin( one.spin[ 0 ], one.spin[ 1 ], one.spin[ 2 ] );
				trace_t tr;
				// not from the other side of a wall
				gameLocal.clip.TracePoint( tr, origin, origin + at * axis, CONTENTS_SOLID, NULL );
				Throw( what, tr.fraction < 1.0f ? tr.endpos + tr.c.normal : tr.endpos, axis, way * axis, spin * axis * idMath::TWO_PI, what->FindKey( "duration" ) ? -1.0f : Max( one.life, 3.0f ),
					one.gravity > 0.0f ? one.gravity : -1.0f );
			}
			continue;
		}
		if ( segment.kind != QUAKE4FX_SOUND && segment.kind != QUAKE4FX_DECAL_SEGMENT && segment.kind != QUAKE4FX_SHAKE
				&& segment.kind != QUAKE4FX_DOUBLE_VISION && segment.kind != QUAKE4FX_EFFECT ) {
			continue;
		}
		if ( quake4fx_begins( def, effect.run.seed, effect.run.loop, i, before, now ) < 0.0f ) {
			continue;
		}
		switch ( segment.kind ) {
			case QUAKE4FX_SOUND: {
				const idSoundShader *shader = declManager->FindSound( segment.other );
				if ( !shader || ( effect.sound && effect.run.loop && ( shader->GetParms()->soundShaderFlags & SSF_LOOPING ) ) ) {
					break;
				}
				if ( !effect.sound ) {
					effect.sound = gameSoundWorld->AllocSoundEmitter();
				}
				effect.sound->UpdateEmitter( origin, 0, &quake4FxSound );
				effect.sound->StartSound( shader, (s_channelType)( SND_CHANNEL_ANY + 1 + ( i & 7 ) ), gameLocal.random.RandomFloat() );
				break;
			}
			case QUAKE4FX_DECAL_SEGMENT: {
				quake4fx_view_t view;
				quake4fx_state_t state;

				memset( &view, 0, sizeof( view ) );
				view.def = def;
				view.age = now;
				view.stopped = -1.0f;
				view.strength = effect.run.strength;
				view.seed = effect.run.seed;
				view.now.axis[ 0 ] = view.now.axis[ 4 ] = view.now.axis[ 8 ] = 1.0f;
				quake4fx_segment_t mark = segment;
				memset( mark.envelope, 0, sizeof( mark.envelope ) );
				mark.life[ 0 ] = mark.life[ 1 ] = 1000.0f;
				quake4fx_def_t one = *def;
				one.segments = &mark;
				one.numSegments = 1;
				view.def = &one;
				view.loop = 0;
				view.age = mark.start[ 1 ] + 0.001f;
				if ( quake4fx_state( &view, 0, &state ) ) {
					gameLocal.ProjectDecal( origin + axis[ 0 ] * 2.0f, -axis[ 0 ], 8.0f, true, 2.0f * state.size[ 0 ], segment.material,
						state.rotate * idMath::TWO_PI + 0.001f );
				}
				break;
			}
			case QUAKE4FX_SHAKE:
			case QUAKE4FX_DOUBLE_VISION: {
				// it turns the gun as well: linked consoles do it for every player
				const bool all = gameLocal.coop || gameLocal.versus;
				const float msec = SEC2MS( quake4fx_range( effect.run.seed + i, segment.duration ) );

				for ( int j = 0; j < ( all ? gameLocal.numClients : 1 ); j++ ) {
					idPlayer *player = all ? static_cast<idPlayer *>( gameLocal.entities[ j ] ) : gameLocal.GetLocalPlayer();
					float much = quake4fx_range( effect.run.seed + i, segment.scale );

					if ( !player ) {
						continue;
					}
					const float away = ( player->GetEyePosition() - origin ).Length();
					if ( segment.attenuation[ 1 ] > 0.0f ) {
						if ( away >= segment.attenuation[ 1 ] ) {
							continue;
						}
						if ( away > segment.attenuation[ 0 ] ) {
							much *= ( segment.attenuation[ 1 ] - away ) / ( segment.attenuation[ 1 ] - segment.attenuation[ 0 ] );
						}
					}
					if ( segment.kind == QUAKE4FX_SHAKE ) {
						player->playerView.Quake4Shake( msec, much );
					} else {
						player->playerView.Quake4DoubleVision( msec, much );
					}
				}
				break;
			}
			case QUAKE4FX_EFFECT:
				if ( idStr::Icmp( Find( segment.other ) ? Find( segment.other )->Name() : "", effect.model->Name() ) ) {
					Play( segment.other, origin, axis );
				}
				break;
			default:
				break;
		}
	}
}

void idQuake4Effects::Present( quake4Effect_t &effect ) {
	const quake4fx_def_t *def = effect.model->Quake4Effect();
	const float now = MS2SEC( gameLocal.time );
	const int serial = effect.serial;
	const idVec3 wasAt = effect.renderEntity.origin;
	const idMat3 wasAxis = effect.renderEntity.axis;
	const idBounds wasBounds = effect.renderEntity.bounds;

	Place( effect );
	if ( effect.lands ) {
		FindFloor( effect );
	}
	Happen( effect );
	if ( effect.serial != serial ) {
		return;
	}
	if ( effect.sound ) {
		effect.sound->UpdateEmitter( effect.renderEntity.origin, 0, &quake4FxSound );
	}

	const idEntity *owner = effect.bound ? effect.owner.GetEntity() : NULL;
	if ( owner && owner->IsHidden() ) {
		if ( effect.entityHandle != -1 ) {
			gameRenderWorld->FreeEntityDef( effect.entityHandle );
			effect.entityHandle = -1;
		}
	} else {
		effect.renderEntity.bounds = effect.model->Bounds( &effect.renderEntity );
		if ( effect.entityHandle == -1 ) {
			effect.entityHandle = gameRenderWorld->AddEntityDef( &effect.renderEntity );
		} else if ( effect.renderEntity.origin != wasAt || effect.renderEntity.axis != wasAxis || effect.renderEntity.bounds != wasBounds ) {
			// the renderer works out its particles for every view it is in
			gameRenderWorld->UpdateEntityDef( effect.entityHandle, &effect.renderEntity );
		}
	}

	int lights = 0;
	for ( int i = 0; i < def->numSegments && lights < QUAKE4_MAX_FX_LIGHTS; i++ ) {
		const quake4fx_segment_t &segment = def->segments[ i ];
		quake4fx_view_t view;
		quake4fx_state_t state;

		if ( segment.kind != QUAKE4FX_LIGHT_SEGMENT ) {
			continue;
		}
		memset( &view, 0, sizeof( view ) );
		view.def = def;
		view.table = Table;
		view.age = now - effect.run.began;
		view.stopped = effect.run.stopped > 0.0f ? effect.run.stopped - effect.run.began : -1.0f;
		view.strength = effect.run.strength;
		view.seed = effect.run.seed;
		view.loop = effect.run.loop;
		memcpy( view.color, effect.run.color, sizeof( view.color ) );

		qhandle_t &handle = effect.lightHandles[ lights++ ];
		if ( ( owner && owner->IsHidden() ) || !quake4fx_state( &view, i, &state ) ) {
			if ( handle != -1 ) {
				gameRenderWorld->FreeLightDef( handle );
				handle = -1;
			}
			continue;
		}
		renderLight_t light;
		memset( &light, 0, sizeof( light ) );
		light.shader = declManager->FindMaterial( segment.material );
		light.pointLight = true;
		light.noShadows = !segment.shadows;
		light.origin = effect.renderEntity.origin + idVec3( state.origin[ 0 ], state.origin[ 1 ], state.origin[ 2 ] ) * effect.renderEntity.axis;
		light.axis = effect.renderEntity.axis;
		light.lightRadius.Set( Max( 1.0f, state.size[ 0 ] ), Max( 1.0f, state.size[ 1 ] ), Max( 1.0f, state.size[ 2 ] ) );
		light.shaderParms[ SHADERPARM_RED ] = state.tint[ 0 ];
		light.shaderParms[ SHADERPARM_GREEN ] = state.tint[ 1 ];
		light.shaderParms[ SHADERPARM_BLUE ] = state.tint[ 2 ];
		light.shaderParms[ SHADERPARM_ALPHA ] = 1.0f;
		light.shaderParms[ SHADERPARM_TIMEOFFSET ] = -effect.run.began;
		if ( handle == -1 ) {
			handle = gameRenderWorld->AddLightDef( &light );
		} else {
			gameRenderWorld->UpdateLightDef( handle, &light );
		}
	}
}

float idQuake4Effects::Table( const void *table, float x ) {
	return static_cast<const idDeclTable *>( table )->TableLookup( x );
}

void idQuake4Effects::Think( void ) {
	for ( int i = 0; i < QUAKE4_MAX_DEBRIS; i++ ) {
		if ( debris[ i ].def ) {
			ThinkDebris( debris[ i ] );
		}
	}
	for ( int i = 0; i < numUsed; i++ ) {
		quake4Effect_t &effect = effects[ i ];

		if ( !effect.serial ) {
			continue;
		}
		if ( effect.keepUntil && gameLocal.time > effect.keepUntil ) {
			Stop( ( effect.serial << 16 ) | i );
		}

		const quake4fx_run_t &run = effect.run;
		const float length = effect.model->Quake4Effect()->length + 0.1f;
		const float age = MS2SEC( gameLocal.time ) - ( run.loop ? run.stopped : run.began );
		if ( ( !run.loop || run.stopped > 0.0f ) && age > length ) {
			Free( effect );
			continue;
		}
		Present( effect );
	}
	while ( numUsed > 0 && !effects[ numUsed - 1 ].serial ) {
		numUsed--;
	}
}

void idQuake4Effects::Save( idSaveGame *savefile ) const {
	savefile->WriteInt( lastSerial );
	savefile->WriteInt( numUsed );
	for ( int i = 0; i < numUsed; i++ ) {
		const quake4Effect_t &effect = effects[ i ];

		savefile->WriteInt( effect.serial );
		if ( !effect.serial ) {
			continue;
		}
		savefile->WriteString( effect.model->Name() );
		effect.owner.Save( savefile );
		savefile->WriteJoint( effect.joint );
		savefile->WriteVec3( effect.offset );
		savefile->WriteMat3( effect.axis );
		savefile->WriteBool( effect.bound );
		savefile->WriteBool( effect.aims );
		savefile->WriteInt( effect.keepUntil );
		savefile->WriteInt( effect.seenTime );
		savefile->WriteInt( effect.sound ? effect.sound->Index() : 0 );
		savefile->WriteVec3( effect.renderEntity.origin );
		savefile->WriteMat3( effect.renderEntity.axis );
		savefile->WriteInt( effect.renderEntity.allowSurfaceInViewID );
		savefile->WriteInt( effect.renderEntity.suppressSurfaceInViewID );
		savefile->WriteBool( effect.renderEntity.weaponDepthHack );
		savefile->WriteInt( effect.run.loop );
		savefile->WriteInt( (int)effect.run.seed );
		savefile->WriteFloat( effect.run.began );
		savefile->WriteFloat( effect.run.stopped );
		savefile->WriteFloat( effect.run.strength );
		for ( int j = 0; j < 4; j++ ) {
			savefile->WriteFloat( effect.run.color[ j ] );
		}
		for ( int j = 0; j < 3; j++ ) {
			savefile->WriteFloat( effect.run.end[ j ] );
		}
		savefile->WriteInt( effect.run.numPlaces );
		for ( int j = 0; j < effect.run.numPlaces; j++ ) {
			savefile->WriteFloat( effect.places[ j ].time );
			for ( int k = 0; k < 3; k++ ) {
				savefile->WriteFloat( effect.places[ j ].origin[ k ] );
			}
			for ( int k = 0; k < 9; k++ ) {
				savefile->WriteFloat( effect.places[ j ].axis[ k ] );
			}
		}
	}

	int num = 0;
	for ( int i = 0; i < QUAKE4_MAX_DEBRIS; i++ ) {
		num += debris[ i ].def != NULL;
	}
	savefile->WriteInt( num );
	for ( int i = 0; i < QUAKE4_MAX_DEBRIS; i++ ) {
		const quake4Debris_t &one = debris[ i ];

		if ( !one.def ) {
			continue;
		}
		savefile->WriteInt( i );
		savefile->WriteString( one.def->GetString( "classname" ) );
		savefile->Write( &one.piece, sizeof( one.piece ) );
		savefile->WriteFloat( one.scale );
		savefile->WriteInt( one.trail );
		savefile->WriteInt( one.seenTime );
		savefile->WriteBool( one.passes );
		savefile->WriteBool( one.sounded );
		savefile->WriteInt( one.sound ? one.sound->Index() : 0 );
	}
}

void idQuake4Effects::Restore( idRestoreGame *savefile ) {
	int serial, used, number;

	savefile->ReadInt( serial );
	savefile->ReadInt( used );
	numUsed = 0;
	for ( int i = 0; i < used; i++ ) {
		idStr name;
		int saved;

		savefile->ReadInt( saved );
		if ( !saved ) {
			continue;
		}
		savefile->ReadString( name );
		// at its place, for those that hold a handle
		for ( int j = 0; j < i; j++ ) {
			if ( !effects[ j ].serial ) {
				effects[ j ].serial = -1;
			}
		}
		const int handle = Start( name, false );
		for ( int j = 0; j < i; j++ ) {
			if ( effects[ j ].serial == -1 ) {
				effects[ j ].serial = 0;
			}
		}
		if ( !handle ) {
			savefile->Error( "idQuake4Effects::Restore: no effect '%s'", name.c_str() );
		}
		quake4Effect_t &effect = effects[ i ];
		effect.serial = saved;
		effect.owner.Restore( savefile );
		savefile->ReadJoint( effect.joint );
		savefile->ReadVec3( effect.offset );
		savefile->ReadMat3( effect.axis );
		savefile->ReadBool( effect.bound );
		savefile->ReadBool( effect.aims );
		savefile->ReadInt( effect.keepUntil );
		savefile->ReadInt( effect.seenTime );
		savefile->ReadInt( number );
		effect.soundIndex = number;
		savefile->ReadVec3( effect.renderEntity.origin );
		savefile->ReadMat3( effect.renderEntity.axis );
		savefile->ReadInt( effect.renderEntity.allowSurfaceInViewID );
		savefile->ReadInt( effect.renderEntity.suppressSurfaceInViewID );
		savefile->ReadBool( effect.renderEntity.weaponDepthHack );
		savefile->ReadInt( effect.run.loop );
		savefile->ReadInt( number );
		effect.run.seed = (unsigned)number;
		savefile->ReadFloat( effect.run.began );
		savefile->ReadFloat( effect.run.stopped );
		savefile->ReadFloat( effect.run.strength );
		for ( int j = 0; j < 4; j++ ) {
			savefile->ReadFloat( effect.run.color[ j ] );
		}
		for ( int j = 0; j < 3; j++ ) {
			savefile->ReadFloat( effect.run.end[ j ] );
		}
		savefile->ReadInt( effect.run.numPlaces );
		if ( effect.run.numPlaces < 0 || effect.run.numPlaces > QUAKE4_MAX_PLACES ) {
			savefile->Error( "idQuake4Effects::Restore: bad save" );
		}
		for ( int j = 0; j < effect.run.numPlaces; j++ ) {
			savefile->ReadFloat( effect.places[ j ].time );
			for ( int k = 0; k < 3; k++ ) {
				savefile->ReadFloat( effect.places[ j ].origin[ k ] );
			}
			for ( int k = 0; k < 9; k++ ) {
				savefile->ReadFloat( effect.places[ j ].axis[ k ] );
			}
		}
		effect.renderEntity.shaderParms[ SHADERPARM_TIMEOFFSET ] = -effect.run.began;
		effect.renderEntity.bounds = effect.model->Bounds( &effect.renderEntity );
		effect.entityHandle = gameRenderWorld->AddEntityDef( &effect.renderEntity );
	}
	numUsed = used;
	lastSerial = serial;

	savefile->ReadInt( number );
	for ( int i = 0; i < number; i++ ) {
		idStr name;
		int place, index;

		savefile->ReadInt( place );
		savefile->ReadString( name );
		if ( place < 0 || place >= QUAKE4_MAX_DEBRIS ) {
			savefile->Error( "idQuake4Effects::Restore: bad save" );
		}
		quake4Debris_t &one = debris[ place ];
		one.def = gameLocal.FindEntityDefDict( name, false );
		if ( !one.def ) {
			savefile->Error( "idQuake4Effects::Restore: no debris '%s'", name.c_str() );
		}
		savefile->Read( &one.piece, sizeof( one.piece ) );
		savefile->ReadFloat( one.scale );
		savefile->ReadInt( one.trail );
		savefile->ReadInt( one.seenTime );
		savefile->ReadBool( one.passes );
		savefile->ReadBool( one.sounded );
		savefile->ReadInt( index );
		one.sound = NULL;
		one.soundIndex = index;
		one.entityHandle = -1;
		PlaceDebris( one );
	}
}

void idQuake4Effects::RestoreSounds( void ) {
	int i;

	for ( i = 0; i < numUsed; i++ ) {
		if ( effects[ i ].serial && effects[ i ].soundIndex > 0 ) {
			effects[ i ].sound = gameSoundWorld->EmitterForIndex( effects[ i ].soundIndex );
		}
		effects[ i ].soundIndex = 0;
	}
	for ( i = 0; i < QUAKE4_MAX_DEBRIS; i++ ) {
		if ( debris[ i ].def && debris[ i ].soundIndex > 0 ) {
			debris[ i ].sound = gameSoundWorld->EmitterForIndex( debris[ i ].soundIndex );
		}
		debris[ i ].soundIndex = 0;
	}
}

/*
===============================================================================

  idQuake4Lamp

===============================================================================
*/

idQuake4Lamp::idQuake4Lamp() {
	on = false;
	handle = -1;
	memset( &light, 0, sizeof( light ) );
}

idQuake4Lamp::~idQuake4Lamp() {
	Turn( false );
}

void idQuake4Lamp::Setup( const idDict &def ) {
	const char *shader = def.GetString( "mtr_flashLightShader", def.GetString( "mtr_flashlight" ) );
	const idVec3 color = def.GetVector( "flashlightColor", "1 1 1" );
	const float radius = def.GetFloat( "flashlightRadius" );

	memset( &light, 0, sizeof( light ) );
	if ( !shader[ 0 ] ) {
		return;
	}
	light.shader = declManager->FindMaterial( shader, false );
	light.pointLight = def.GetBool( "flashlightPointLight", "1" );
	light.lightRadius.Set( radius, radius, radius );
	if ( !light.pointLight ) {
		light.target = def.GetVector( "flashlightTarget" );
		light.up = def.GetVector( "flashlightUp" );
		light.right = def.GetVector( "flashlightRight" );
		light.end = light.target;
	}
	for ( int i = 0; i < 3; i++ ) {
		light.shaderParms[ i ] = color[ i ];
	}
	light.shaderParms[ SHADERPARM_ALPHA ] = 1.0f;
}

void idQuake4Lamp::Turn( bool toOn ) {
	on = toOn;
	if ( !on && handle != -1 ) {
		if ( gameRenderWorld ) {
			gameRenderWorld->FreeLightDef( handle );
		}
		handle = -1;
	}
}

void idQuake4Lamp::Present( const idVec3 &origin, const idMat3 &axis, bool hidden ) {
	if ( !on || hidden || !light.shader ) {
		if ( handle != -1 ) {
			gameRenderWorld->FreeLightDef( handle );
			handle = -1;
		}
		return;
	}
	light.origin = origin;
	light.axis = axis;
	if ( handle == -1 ) {
		handle = gameRenderWorld->AddLightDef( &light );
	} else {
		gameRenderWorld->UpdateLightDef( handle, &light );
	}
}

void idQuake4Lamp::Save( idSaveGame *savefile ) const {
	savefile->WriteBool( on );
	savefile->WriteRenderLight( light );
}

void idQuake4Lamp::Restore( idRestoreGame *savefile ) {
	savefile->ReadBool( on );
	savefile->ReadRenderLight( light );
	handle = -1;
}

/*
===============================================================================

  idQuake4FxEntity

===============================================================================
*/



const idEventDef EV_Quake4FxStartNamed( "start", NULL );
const idEventDef EV_Quake4FxStopNamed( "stop", NULL );
const idEventDef EV_Quake4FxStart( "<quake4FxStart>", NULL );
const idEventDef EV_Quake4FxIsOn( "isOn", NULL, 'f' );

const idEventDef EV_Quake4LookAtTarget( "lookAtTarget" );

CLASS_DECLARATION( idEntity, idQuake4FxEntity )
	EVENT( EV_Quake4LookAtTarget,	idQuake4FxEntity::Event_LookAtTarget )
	EVENT( EV_Quake4FxStart,		idQuake4FxEntity::Event_Start )
	EVENT( EV_Quake4FxIsOn,			idQuake4FxEntity::Event_IsOn )
	EVENT( EV_Activate,				idQuake4FxEntity::Event_Activate )
	EVENT( EV_Quake4FxStartNamed,			idQuake4FxEntity::Event_Start )
	EVENT( EV_Quake4FxStopNamed,			idQuake4FxEntity::Event_Stop )
END_CLASS

idQuake4FxEntity::idQuake4FxEntity() {
	effect = 0;
	loop = false;
	lookAt = NULL;
}

idQuake4FxEntity::~idQuake4FxEntity() {
	if ( effect ) {
		gameLocal.quake4Effects->Stop( effect );
	}
}

void idQuake4FxEntity::Spawn( void ) {
	loop = spawnArgs.GetBool( "loop" );
	idQuake4Effects::Find( spawnArgs.GetString( "fx" ) );
	if ( spawnArgs.GetBool( "start_on" ) && !spawnArgs.GetBool( "triggered" ) ) {
		// after what it is bound to is there
		PostEventMS( &EV_Quake4FxStart, 0 );
	}
}

void idQuake4FxEntity::Save( idSaveGame *savefile ) const {
	savefile->WriteInt( effect );
	savefile->WriteBool( loop );
	lookAt.Save( savefile );
}

void idQuake4FxEntity::Restore( idRestoreGame *savefile ) {
	savefile->ReadInt( effect );
	savefile->ReadBool( loop );
	lookAt.Restore( savefile );
}

void idQuake4FxEntity::Start( void ) {
	idVec4 color;

	effect = gameLocal.quake4Effects->PlayBound( spawnArgs.GetString( "fx" ), this, INVALID_JOINT, vec3_origin, mat3_identity, loop );
	if ( !effect ) {
		return;
	}
	color[ 0 ] = color[ 1 ] = color[ 2 ] = 1.0f;
	idVec3 rgb;
	if ( spawnArgs.GetVector( "_color", "1 1 1", rgb ) ) {
		color[ 0 ] = rgb.x;
		color[ 1 ] = rgb.y;
		color[ 2 ] = rgb.z;
	}
	const float brightness = spawnArgs.GetFloat( "_brightness", "1" );
	color[ 0 ] *= brightness;
	color[ 1 ] *= brightness;
	color[ 2 ] *= brightness;
	color[ 3 ] = spawnArgs.GetFloat( "_alpha", "1" );
	gameLocal.quake4Effects->SetColor( effect, color );
	if ( targets.Num() && targets[ 0 ].GetEntity() ) {
		gameLocal.quake4Effects->SetEnd( effect, targets[ 0 ].GetEntity()->GetPhysics()->GetOrigin() );
		if ( spawnArgs.GetBool( "lookAtTarget" ) ) {
			lookAt = targets[ 0 ].GetEntity();
			BecomeActive( TH_THINK );
			Think();
		}
	}
	if ( !loop && spawnArgs.GetBool( "remove" ) ) {
		const idRenderModel *model = idQuake4Effects::Find( spawnArgs.GetString( "fx" ) );
		PostEventSec( &EV_Remove, model->Quake4Effect()->length + 0.1f );
	}
}

void idQuake4FxEntity::Event_LookAtTarget( void ) {
	spawnArgs.Set( "lookAtTarget", "1" );
	if ( targets.Num() && targets[ 0 ].GetEntity() ) {
		lookAt = targets[ 0 ].GetEntity();
		BecomeActive( TH_THINK );
	}
}

void idQuake4FxEntity::Think( void ) {
	idEntity *at = lookAt.GetEntity();

	if ( ( thinkFlags & TH_THINK ) && at ) {
		const idVec3 end = at->GetPhysics()->GetOrigin();
		idVec3 way = end - GetPhysics()->GetOrigin();
		if ( way.Normalize() > 0.1f ) {
			SetAxis( way.ToMat3() );
		}
		gameLocal.quake4Effects->SetEnd( effect, end );
	}
	RunPhysics();
	Present();
}

void idQuake4FxEntity::Event_Start( void ) {
	if ( !loop || !gameLocal.quake4Effects->IsPlaying( effect ) ) {
		Start();
	}
}

void idQuake4FxEntity::Event_Stop( void ) {
	gameLocal.quake4Effects->Stop( effect );
	effect = 0;
}

void idQuake4FxEntity::Event_Activate( idEntity *activator ) {
	if ( loop && gameLocal.quake4Effects->IsPlaying( effect ) ) {
		gameLocal.quake4Effects->Stop( effect );
		effect = 0;
		return;
	}
	Start();
}

void idQuake4FxEntity::Event_IsOn( void ) {
	idThread::ReturnFloat( gameLocal.quake4Effects->IsPlaying( effect ) ? 1.0f : 0.0f );
}
