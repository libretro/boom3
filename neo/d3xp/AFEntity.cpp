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
#include "idlib/geometry/JointTransform.h"
#include "renderer/ModelManager.h"

#include "gamesys/SysCvar.h"
#include "Item.h"
#include "Player.h"
#include "Fx.h"
#include "SmokeParticles.h"

#include "AFEntity.h"
#include "ai/AI.h"

/*
===============================================================================

  idMultiModelAF

===============================================================================
*/

CLASS_DECLARATION( idEntity, idMultiModelAF )
END_CLASS

/*
================
idMultiModelAF::Spawn
================
*/
void idMultiModelAF::Spawn( void ) {
	physicsObj.SetSelf( this );
}

/*
================
idMultiModelAF::~idMultiModelAF
================
*/
idMultiModelAF::~idMultiModelAF( void ) {
	int i;

	for ( i = 0; i < modelDefHandles.Num(); i++ ) {
		if ( modelDefHandles[i] != -1 ) {
			gameRenderWorld->FreeEntityDef( modelDefHandles[i] );
			modelDefHandles[i] = -1;
		}
	}
}

/*
================
idMultiModelAF::SetModelForId
================
*/
void idMultiModelAF::SetModelForId( int id, const idStr &modelName ) {
	modelHandles.AssureSize( id+1, NULL );
	modelDefHandles.AssureSize( id+1, -1 );
	modelHandles[id] = renderModelManager->FindModel( modelName );
}

/*
================
idMultiModelAF::Present
================
*/
void idMultiModelAF::Present( void ) {
	int i;

	// don't present to the renderer if the entity hasn't changed
	if ( !( thinkFlags & TH_UPDATEVISUALS ) ) {
		return;
	}
	BecomeInactive( TH_UPDATEVISUALS );

	for ( i = 0; i < modelHandles.Num(); i++ ) {

		if ( !modelHandles[i] ) {
			continue;
		}

		renderEntity.origin = physicsObj.GetOrigin( i );
		renderEntity.axis = physicsObj.GetAxis( i );
		renderEntity.hModel = modelHandles[i];
		renderEntity.bodyId = i;

		// add to refresh list
		if ( modelDefHandles[i] == -1 ) {
			modelDefHandles[i] = gameRenderWorld->AddEntityDef( &renderEntity );
		} else {
			gameRenderWorld->UpdateEntityDef( modelDefHandles[i], &renderEntity );
		}
	}
}

/*
================
idMultiModelAF::Think
================
*/
void idMultiModelAF::Think( void ) {
	RunPhysics();
	Present();
}


/*
===============================================================================

  idChain

===============================================================================
*/

CLASS_DECLARATION( idMultiModelAF, idChain )
END_CLASS

/*
================
idChain::BuildChain

  builds a chain hanging down from the ceiling
  the highest link is a child of the link below it etc.
  this allows an object to be attached to multiple chains while keeping a single tree structure
================
*/
void idChain::BuildChain( const idStr &name, const idVec3 &origin, float linkLength, float linkWidth, float density, int numLinks, bool bindToWorld ) {
	int i;
	float halfLinkLength = linkLength * 0.5f;
	idTraceModel trm;
	idClipModel *clip;
	idAFBody *body, *lastBody;
	idAFConstraint_BallAndSocketJoint *bsj;
	idAFConstraint_UniversalJoint *uj;
	idVec3 org;

	// create a trace model
	trm = idTraceModel( linkLength, linkWidth );
	trm.Translate( -trm.offset );

	org = origin - idVec3( 0, 0, halfLinkLength );

	lastBody = NULL;
	for ( i = 0; i < numLinks; i++ ) {

		// add body
		clip = new idClipModel( trm );
		clip->SetContents( CONTENTS_SOLID );
		clip->Link( gameLocal.clip, this, 0, org, mat3_identity );
		body = new idAFBody( name + idStr(i), clip, density );
		physicsObj.AddBody( body );

		// visual model for body
		SetModelForId( physicsObj.GetBodyId( body ), spawnArgs.GetString( "model" ) );

		// add constraint
		if ( bindToWorld ) {
			if ( !lastBody ) {
				uj = new idAFConstraint_UniversalJoint( name + idStr(i), body, lastBody );
				uj->SetShafts( idVec3( 0, 0, -1 ), idVec3( 0, 0, 1 ) );
				//uj->SetConeLimit( idVec3( 0, 0, -1 ), 30.0f );
				//uj->SetPyramidLimit( idVec3( 0, 0, -1 ), idVec3( 1, 0, 0 ), 90.0f, 30.0f );
			}
			else {
				uj = new idAFConstraint_UniversalJoint( name + idStr(i), lastBody, body );
				uj->SetShafts( idVec3( 0, 0, 1 ), idVec3( 0, 0, -1 ) );
				//uj->SetConeLimit( idVec3( 0, 0, 1 ), 30.0f );
			}
			uj->SetAnchor( org + idVec3( 0, 0, halfLinkLength ) );
			uj->SetFriction( 0.9f );
			physicsObj.AddConstraint( uj );
		}
		else {
			if ( lastBody ) {
				bsj = new idAFConstraint_BallAndSocketJoint( "joint" + idStr(i), lastBody, body );
				bsj->SetAnchor( org + idVec3( 0, 0, halfLinkLength ) );
				bsj->SetConeLimit( idVec3( 0, 0, 1 ), 60.0f, idVec3( 0, 0, 1 ) );
				physicsObj.AddConstraint( bsj );
			}
		}

		org[2] -= linkLength;

		lastBody = body;
	}
}

/*
================
idChain::Spawn
================
*/
void idChain::Spawn( void ) {
	int numLinks;
	float length, linkLength, linkWidth, density;
	bool drop;
	idVec3 origin;

	spawnArgs.GetBool( "drop", "0", drop );
	spawnArgs.GetInt( "links", "3", numLinks );
	spawnArgs.GetFloat( "length", idStr( numLinks * 32.0f ), length );
	spawnArgs.GetFloat( "width", "8", linkWidth );
	spawnArgs.GetFloat( "density", "0.2", density );
	linkLength = length / numLinks;
	origin = GetPhysics()->GetOrigin();

	// initialize physics
	physicsObj.SetSelf( this );
	physicsObj.SetGravity( gameLocal.GetGravity() );
	physicsObj.SetClipMask( MASK_SOLID | CONTENTS_BODY );
	SetPhysics( &physicsObj );

	BuildChain( "link", origin, linkLength, linkWidth, density, numLinks, !drop );
}

/*
===============================================================================

  idAFAttachment

===============================================================================
*/

CLASS_DECLARATION( idAnimatedEntity, idAFAttachment )
END_CLASS

/*
=====================
idAFAttachment::idAFAttachment
=====================
*/
idAFAttachment::idAFAttachment( void ) {
	body			= NULL;
	combatModel		= NULL;
	idleAnim		= 0;
	attachJoint		= INVALID_JOINT;
}

/*
=====================
idAFAttachment::~idAFAttachment
=====================
*/
idAFAttachment::~idAFAttachment( void ) {

	StopSound( SND_CHANNEL_ANY, false );

	delete combatModel;
	combatModel = NULL;
}

/*
=====================
idAFAttachment::Spawn
=====================
*/
void idAFAttachment::Spawn( void ) {
	idleAnim = animator.GetAnim( "idle" );
}

/*
=====================
idAFAttachment::SetBody
=====================
*/
void idAFAttachment::SetBody( idEntity *bodyEnt, const char *model, jointHandle_t attachJoint ) {
	bool bleed;

	body = bodyEnt;
	this->attachJoint = attachJoint;
	SetModel( model );
	fl.takedamage = true;

	bleed = body->spawnArgs.GetBool( "bleed" );
	spawnArgs.SetBool( "bleed", bleed );
}

/*
=====================
idAFAttachment::ClearBody
=====================
*/
void idAFAttachment::ClearBody( void ) {
	body = NULL;
	attachJoint = INVALID_JOINT;
	Hide();
}

/*
=====================
idAFAttachment::GetBody
=====================
*/
idEntity *idAFAttachment::GetBody( void ) const {
	return body;
}

/*
================
idAFAttachment::Save

archive object for savegame file
================
*/
void idAFAttachment::Save( idSaveGame *savefile ) const {
	savefile->WriteObject( body );
	savefile->WriteInt( idleAnim );
	savefile->WriteJoint( attachJoint );
}

/*
================
idAFAttachment::Restore

unarchives object from save game file
================
*/
void idAFAttachment::Restore( idRestoreGame *savefile ) {
	savefile->ReadObject( reinterpret_cast<idClass *&>( body ) );
	savefile->ReadInt( idleAnim );
	savefile->ReadJoint( attachJoint );

	SetCombatModel();
	LinkCombat();
}

/*
================
idAFAttachment::Hide
================
*/
void idAFAttachment::Hide( void ) {
	idEntity::Hide();
	UnlinkCombat();
}

/*
================
idAFAttachment::Show
================
*/
void idAFAttachment::Show( void ) {
	idEntity::Show();
	LinkCombat();
}

/*
============
idAFAttachment::Damage

Pass damage to body at the bindjoint
============
*/
void idAFAttachment::Damage( idEntity *inflictor, idEntity *attacker, const idVec3 &dir,
	const char *damageDefName, const float damageScale, const int location ) {

	if ( body ) {
		body->Damage( inflictor, attacker, dir, damageDefName, damageScale, attachJoint );
	}
}

/*
================
idAFAttachment::AddDamageEffect
================
*/
void idAFAttachment::AddDamageEffect( const trace_t &collision, const idVec3 &velocity, const char *damageDefName ) {
	if ( body ) {
		trace_t c = collision;
		c.c.id = JOINT_HANDLE_TO_CLIPMODEL_ID( attachJoint );
		body->AddDamageEffect( c, velocity, damageDefName );
	}
}

/*
================
idAFAttachment::GetImpactInfo
================
*/
void idAFAttachment::GetImpactInfo( idEntity *ent, int id, const idVec3 &point, impactInfo_t *info ) {
	if ( body ) {
		body->GetImpactInfo( ent, JOINT_HANDLE_TO_CLIPMODEL_ID( attachJoint ), point, info );
	} else {
		idEntity::GetImpactInfo( ent, id, point, info );
	}
}

/*
================
idAFAttachment::ApplyImpulse
================
*/
void idAFAttachment::ApplyImpulse( idEntity *ent, int id, const idVec3 &point, const idVec3 &impulse ) {
	if ( body ) {
		body->ApplyImpulse( ent, JOINT_HANDLE_TO_CLIPMODEL_ID( attachJoint ), point, impulse );
	} else {
		idEntity::ApplyImpulse( ent, id, point, impulse );
	}
}

/*
================
idAFAttachment::AddForce
================
*/
void idAFAttachment::AddForce( idEntity *ent, int id, const idVec3 &point, const idVec3 &force ) {
	if ( body ) {
		body->AddForce( ent, JOINT_HANDLE_TO_CLIPMODEL_ID( attachJoint ), point, force );
	} else {
		idEntity::AddForce( ent, id, point, force );
	}
}

/*
================
idAFAttachment::PlayIdleAnim
================
*/
void idAFAttachment::PlayIdleAnim( int blendTime ) {
	if ( idleAnim && ( idleAnim != animator.CurrentAnim( ANIMCHANNEL_ALL )->AnimNum() ) ) {
		animator.CycleAnim( ANIMCHANNEL_ALL, idleAnim, gameLocal.time, blendTime );
	}
}

/*
================
idAfAttachment::Think
================
*/
void idAFAttachment::Think( void ) {
	idAnimatedEntity::Think();
	if ( thinkFlags & TH_UPDATEPARTICLES ) {
		UpdateDamageEffects();
	}
}

/*
================
idAFAttachment::SetCombatModel
================
*/
void idAFAttachment::SetCombatModel( void ) {
	if ( combatModel ) {
		combatModel->Unlink();
		combatModel->LoadModel( modelDefHandle );
	} else {
		combatModel = new idClipModel( modelDefHandle );
	}
	combatModel->SetOwner( body );
}

/*
================
idAFAttachment::GetCombatModel
================
*/
idClipModel *idAFAttachment::GetCombatModel( void ) const {
	return combatModel;
}

/*
================
idAFAttachment::LinkCombat
================
*/
void idAFAttachment::LinkCombat( void ) {
	if ( fl.hidden ) {
		return;
	}

	if ( combatModel ) {
		combatModel->Link( gameLocal.clip, this, 0, renderEntity.origin, renderEntity.axis, modelDefHandle );
	}
}

/*
================
idAFAttachment::UnlinkCombat
================
*/
void idAFAttachment::UnlinkCombat( void ) {
	if ( combatModel ) {
		combatModel->Unlink();
	}
}


/*
===============================================================================

  idAFEntity_Base

===============================================================================
*/

const idEventDef EV_SetConstraintPosition( "SetConstraintPosition", "sv" );

CLASS_DECLARATION( idAnimatedEntity, idAFEntity_Base )
	EVENT( EV_SetConstraintPosition,	idAFEntity_Base::Event_SetConstraintPosition )
END_CLASS

static const float BOUNCE_SOUND_MIN_VELOCITY	= 80.0f;
static const float BOUNCE_SOUND_MAX_VELOCITY	= 200.0f;

/*
================
idAFEntity_Base::idAFEntity_Base
================
*/
idAFEntity_Base::idAFEntity_Base( void ) {
	combatModel = NULL;
	combatModelContents = 0;
	nextSoundTime = 0;
	spawnOrigin.Zero();
	spawnAxis.Identity();
}

/*
================
idAFEntity_Base::~idAFEntity_Base
================
*/
idAFEntity_Base::~idAFEntity_Base( void ) {
	delete combatModel;
	combatModel = NULL;
}

/*
================
idAFEntity_Base::Save
================
*/
void idAFEntity_Base::Save( idSaveGame *savefile ) const {
	savefile->WriteInt( combatModelContents );
	savefile->WriteClipModel( combatModel );
	savefile->WriteVec3( spawnOrigin );
	savefile->WriteMat3( spawnAxis );
	savefile->WriteInt( nextSoundTime );
	af.Save( savefile );
}

/*
================
idAFEntity_Base::Restore
================
*/
void idAFEntity_Base::Restore( idRestoreGame *savefile ) {
	savefile->ReadInt( combatModelContents );
	savefile->ReadClipModel( combatModel );
	savefile->ReadVec3( spawnOrigin );
	savefile->ReadMat3( spawnAxis );
	savefile->ReadInt( nextSoundTime );
	LinkCombat();

	af.Restore( savefile );
}

/*
================
idAFEntity_Base::Spawn
================
*/
void idAFEntity_Base::Spawn( void ) {
	spawnOrigin = GetPhysics()->GetOrigin();
	spawnAxis = GetPhysics()->GetAxis();
	nextSoundTime = 0;
}

/*
================
idAFEntity_Base::LoadAF
================
*/
bool idAFEntity_Base::LoadAF( void ) {
	idStr fileName;

	if ( !spawnArgs.GetString( "articulatedFigure", "*unknown*", fileName ) ) {
		return false;
	}

	af.SetAnimator( GetAnimator() );
	if ( !af.Load( this, fileName ) ) {
		gameLocal.Error( "idAFEntity_Base::LoadAF: Couldn't load af file '%s' on entity '%s'", fileName.c_str(), name.c_str() );
	}

	af.Start();

	af.GetPhysics()->Rotate( spawnAxis.ToRotation() );
	af.GetPhysics()->Translate( spawnOrigin );

	LoadState( spawnArgs );

	af.UpdateAnimation();
	animator.CreateFrame( gameLocal.time, true );
	UpdateVisuals();

	return true;
}

/*
================
idAFEntity_Base::Think
================
*/
void idAFEntity_Base::Think( void ) {
	RunPhysics();
	UpdateAnimation();
	if ( thinkFlags & TH_UPDATEVISUALS ) {
		Present();
		LinkCombat();
	}
}

/*
================
idAFEntity_Base::BodyForClipModelId
================
*/
int idAFEntity_Base::BodyForClipModelId( int id ) const {
	return af.BodyForClipModelId( id );
}

/*
================
idAFEntity_Base::SaveState
================
*/
void idAFEntity_Base::SaveState( idDict &args ) const {
	const idKeyValue *kv;

	// save the ragdoll pose
	af.SaveState( args );

	// save all the bind constraints
	kv = spawnArgs.MatchPrefix( "bindConstraint ", NULL );
	while ( kv ) {
		args.Set( kv->GetKey(), kv->GetValue() );
		kv = spawnArgs.MatchPrefix( "bindConstraint ", kv );
	}

	// save the bind if it exists
	kv = spawnArgs.FindKey( "bind" );
	if ( kv ) {
		args.Set( kv->GetKey(), kv->GetValue() );
	}
	kv = spawnArgs.FindKey( "bindToJoint" );
	if ( kv ) {
		args.Set( kv->GetKey(), kv->GetValue() );
	}
	kv = spawnArgs.FindKey( "bindToBody" );
	if ( kv ) {
		args.Set( kv->GetKey(), kv->GetValue() );
	}
}

/*
================
idAFEntity_Base::LoadState
================
*/
void idAFEntity_Base::LoadState( const idDict &args ) {
	af.LoadState( args );
}

/*
================
idAFEntity_Base::AddBindConstraints
================
*/
void idAFEntity_Base::AddBindConstraints( void ) {
	af.AddBindConstraints();
}

/*
================
idAFEntity_Base::RemoveBindConstraints
================
*/
void idAFEntity_Base::RemoveBindConstraints( void ) {
	af.RemoveBindConstraints();
}

/*
================
idAFEntity_Base::GetImpactInfo
================
*/
void idAFEntity_Base::GetImpactInfo( idEntity *ent, int id, const idVec3 &point, impactInfo_t *info ) {
	if ( af.IsActive() ) {
		af.GetImpactInfo( ent, id, point, info );
	} else {
		idEntity::GetImpactInfo( ent, id, point, info );
	}
}

/*
================
idAFEntity_Base::ApplyImpulse
================
*/
void idAFEntity_Base::ApplyImpulse( idEntity *ent, int id, const idVec3 &point, const idVec3 &impulse ) {
	if ( af.IsLoaded() ) {
		af.ApplyImpulse( ent, id, point, impulse );
	}
	if ( !af.IsActive() ) {
		idEntity::ApplyImpulse( ent, id, point, impulse );
	}
}

/*
================
idAFEntity_Base::AddForce
================
*/
void idAFEntity_Base::AddForce( idEntity *ent, int id, const idVec3 &point, const idVec3 &force ) {
	if ( af.IsLoaded() ) {
		af.AddForce( ent, id, point, force );
	}
	if ( !af.IsActive() ) {
		idEntity::AddForce( ent, id, point, force );
	}
}

/*
================
idAFEntity_Base::Collide
================
*/
bool idAFEntity_Base::Collide( const trace_t &collision, const idVec3 &velocity ) {
	float v, f;

	if ( af.IsActive() ) {
		v = -( velocity * collision.c.normal );
		if ( v > BOUNCE_SOUND_MIN_VELOCITY && gameLocal.time > nextSoundTime ) {
			f = v > BOUNCE_SOUND_MAX_VELOCITY ? 1.0f : idMath::Sqrt( v - BOUNCE_SOUND_MIN_VELOCITY ) * ( 1.0f / idMath::Sqrt( BOUNCE_SOUND_MAX_VELOCITY - BOUNCE_SOUND_MIN_VELOCITY ) );
			if ( StartSound( "snd_bounce", SND_CHANNEL_ANY, 0, false, NULL ) ) {
				// don't set the volume unless there is a bounce sound as it overrides the entire channel
				// which causes footsteps on ai's to not honor their shader parms
				SetSoundVolume( f );
			}
			nextSoundTime = gameLocal.time + 500;
		}
	}

	return false;
}

/*
================
idAFEntity_Base::GetPhysicsToVisualTransform
================
*/
bool idAFEntity_Base::GetPhysicsToVisualTransform( idVec3 &origin, idMat3 &axis ) {
	if ( af.IsActive() ) {
		af.GetPhysicsToVisualTransform( origin, axis );
		return true;
	}
	return idEntity::GetPhysicsToVisualTransform( origin, axis );
}

/*
================
idAFEntity_Base::UpdateAnimationControllers
================
*/
bool idAFEntity_Base::UpdateAnimationControllers( void ) {
	if ( af.IsActive() ) {
		if ( af.UpdateAnimation() ) {
			return true;
		}
	}
	return false;
}

/*
================
idAFEntity_Base::SetCombatModel
================
*/
void idAFEntity_Base::SetCombatModel( void ) {
	if ( combatModel ) {
		combatModel->Unlink();
		combatModel->LoadModel( modelDefHandle );
	} else {
		combatModel = new idClipModel( modelDefHandle );
	}
}

/*
================
idAFEntity_Base::GetCombatModel
================
*/
idClipModel *idAFEntity_Base::GetCombatModel( void ) const {
	return combatModel;
}

/*
================
idAFEntity_Base::SetCombatContents
================
*/
void idAFEntity_Base::SetCombatContents( bool enable ) {
	assert( combatModel );
	if ( enable && combatModelContents ) {
		assert( !combatModel->GetContents() );
		combatModel->SetContents( combatModelContents );
		combatModelContents = 0;
	} else if ( !enable && combatModel->GetContents() ) {
		assert( !combatModelContents );
		combatModelContents = combatModel->GetContents();
		combatModel->SetContents( 0 );
	}
}

/*
================
idAFEntity_Base::LinkCombat
================
*/
void idAFEntity_Base::LinkCombat( void ) {
	if ( fl.hidden ) {
		return;
	}
	if ( combatModel ) {
		combatModel->Link( gameLocal.clip, this, 0, renderEntity.origin, renderEntity.axis, modelDefHandle );
	}
}

/*
================
idAFEntity_Base::UnlinkCombat
================
*/
void idAFEntity_Base::UnlinkCombat( void ) {
	if ( combatModel ) {
		combatModel->Unlink();
	}
}

/*
================
idAFEntity_Base::FreeModelDef
================
*/
void idAFEntity_Base::FreeModelDef( void ) {
	UnlinkCombat();
	idEntity::FreeModelDef();
}

/*
===============
idAFEntity_Base::ShowEditingDialog
===============
*/
void idAFEntity_Base::ShowEditingDialog( void ) {
	common->InitTool( EDITOR_AF, &spawnArgs );
}

/*
================
idAFEntity_Base::DropAFs

  The entity should have the following key/value pairs set:
	"def_drop<type>AF"		"af def"
	"drop<type>Skin"		"skin name"
  To drop multiple articulated figures the following key/value pairs can be used:
	"def_drop<type>AF*"		"af def"
  where * is an aribtrary string.
================
*/
void idAFEntity_Base::DropAFs( idEntity *ent, const char *type, idList<idEntity *> *list ) {
	const idKeyValue *kv;
	const char *skinName;
	idEntity *newEnt;
	idAFEntity_Base *af;
	idDict args;
	const idDeclSkin *skin;

	// drop the articulated figures
	kv = ent->spawnArgs.MatchPrefix( va( "def_drop%sAF", type ), NULL );
	while ( kv ) {

		args.Set( "classname", kv->GetValue() );
		gameLocal.SpawnEntityDef( args, &newEnt );

		if ( newEnt && newEnt->IsType( idAFEntity_Base::Type ) ) {
			af = static_cast<idAFEntity_Base *>(newEnt);
			af->GetPhysics()->SetOrigin( ent->GetPhysics()->GetOrigin() );
			af->GetPhysics()->SetAxis( ent->GetPhysics()->GetAxis() );
			af->af.SetupPose( ent, gameLocal.time );
			if ( list ) {
				list->Append( af );
			}
		}

		kv = ent->spawnArgs.MatchPrefix( va( "def_drop%sAF", type ), kv );
	}

	// change the skin to hide all the dropped articulated figures
	skinName = ent->spawnArgs.GetString( va( "skin_drop%s", type ) );
	if ( skinName[0] ) {
		skin = declManager->FindSkin( skinName );
		ent->SetSkin( skin );
	}
}

/*
================
idAFEntity_Base::Event_SetConstraintPosition
================
*/
void idAFEntity_Base::Event_SetConstraintPosition( const char *name, const idVec3 &pos ) {
	af.SetConstraintPosition( name, pos );
}

/*
===============================================================================

idAFEntity_Gibbable

===============================================================================
*/

const idEventDef EV_Gib( "gib", "s" );
const idEventDef EV_Gibbed( "<gibbed>" );

CLASS_DECLARATION( idAFEntity_Base, idAFEntity_Gibbable )
	EVENT( EV_Gib,		idAFEntity_Gibbable::Event_Gib )
	EVENT( EV_Gibbed,	idAFEntity_Base::Event_Remove )
END_CLASS


/*
================
idAFEntity_Gibbable::idAFEntity_Gibbable
================
*/
idAFEntity_Gibbable::idAFEntity_Gibbable( void ) {
	skeletonModel = NULL;
	skeletonModelDefHandle = -1;
	gibbed = false;
	wasThrown = false;
}

/*
================
idAFEntity_Gibbable::~idAFEntity_Gibbable
================
*/
idAFEntity_Gibbable::~idAFEntity_Gibbable() {
	if ( skeletonModelDefHandle != -1 ) {
		gameRenderWorld->FreeEntityDef( skeletonModelDefHandle );
		skeletonModelDefHandle = -1;
	}
}

/*
================
idAFEntity_Gibbable::Save
================
*/
void idAFEntity_Gibbable::Save( idSaveGame *savefile ) const {
	savefile->WriteBool( gibbed );
	savefile->WriteBool( combatModel != NULL );
	savefile->WriteBool( wasThrown );
}

/*
================
idAFEntity_Gibbable::Restore
================
*/
void idAFEntity_Gibbable::Restore( idRestoreGame *savefile ) {
	bool hasCombatModel;

	savefile->ReadBool( gibbed );
	savefile->ReadBool( hasCombatModel );
	savefile->ReadBool( wasThrown );

	InitSkeletonModel();

	if ( hasCombatModel ) {
		SetCombatModel();
		LinkCombat();
	}
}

/*
================
idAFEntity_Gibbable::Spawn
================
*/
void idAFEntity_Gibbable::Spawn( void ) {
	InitSkeletonModel();

	gibbed = false;
	wasThrown = false;
}

/*
================
idAFEntity_Gibbable::InitSkeletonModel
================
*/
void idAFEntity_Gibbable::InitSkeletonModel( void ) {
	const char *modelName;
	const idDeclModelDef *modelDef;

	skeletonModel = NULL;
	skeletonModelDefHandle = -1;

	modelName = spawnArgs.GetString( "model_gib" );

	modelDef = NULL;
	if ( modelName[0] != '\0' ) {
		modelDef = static_cast<const idDeclModelDef *>( declManager->FindType( DECL_MODELDEF, modelName, false ) );
		if ( modelDef ) {
			skeletonModel = modelDef->ModelHandle();
		} else {
			skeletonModel = renderModelManager->FindModel( modelName );
		}
		if ( skeletonModel != NULL && renderEntity.hModel != NULL ) {
			if ( skeletonModel->NumJoints() != renderEntity.hModel->NumJoints() ) {
				gameLocal.Error( "gib model '%s' has different number of joints than model '%s'",
									skeletonModel->Name(), renderEntity.hModel->Name() );
			}
		}
	}
}

/*
================
idAFEntity_Gibbable::Present
================
*/
void idAFEntity_Gibbable::Present( void ) {
	renderEntity_t skeleton;

	if ( !gameLocal.isNewFrame ) {
		return;
	}

	// don't present to the renderer if the entity hasn't changed
	if ( !( thinkFlags & TH_UPDATEVISUALS ) ) {
		return;
	}

	// update skeleton model
	if ( gibbed && !IsHidden() && skeletonModel != NULL ) {
		skeleton = renderEntity;
		skeleton.hModel = skeletonModel;
		// add to refresh list
		if ( skeletonModelDefHandle == -1 ) {
			skeletonModelDefHandle = gameRenderWorld->AddEntityDef( &skeleton );
		} else {
			gameRenderWorld->UpdateEntityDef( skeletonModelDefHandle, &skeleton );
		}
	}

	idEntity::Present();
}

/*
================
idAFEntity_Gibbable::Damage
================
*/
void idAFEntity_Gibbable::Damage( idEntity *inflictor, idEntity *attacker, const idVec3 &dir, const char *damageDefName, const float damageScale, const int location ) {
	if ( !fl.takedamage ) {
		return;
	}
	idAFEntity_Base::Damage( inflictor, attacker, dir, damageDefName, damageScale, location );
	if ( health < -20 && spawnArgs.GetBool( "gib" ) ) {
		Gib( dir, damageDefName );
	}
}

/*
=====================
idAFEntity_Gibbable::SetThrown
=====================
*/
void idAFEntity_Gibbable::SetThrown( bool isThrown ) {

	if ( isThrown ) {
		int i, num = af.GetPhysics()->GetNumBodies();

		for ( i=0; i<num; i++ ) {
			idAFBody *body;

			body = af.GetPhysics()->GetBody( i );
			body->SetClipMask( MASK_MONSTERSOLID );
		}
	}

	wasThrown = isThrown;
}

/*
=====================
idAFEntity_Gibbable::Collide
=====================
*/
bool idAFEntity_Gibbable::Collide( const trace_t &collision, const idVec3 &velocity ) {

	if ( !gibbed && wasThrown ) {

		// Everything gibs (if possible)
		if ( spawnArgs.GetBool( "gib" ) ) {
			idEntity	*ent;

			ent = gameLocal.entities[ collision.c.entityNum ];
			if ( ent->fl.takedamage ) {
				ent->Damage( this, gameLocal.GetLocalPlayer(), collision.c.normal, "damage_thrown_ragdoll", 1.f, CLIPMODEL_ID_TO_JOINT_HANDLE( collision.c.id ) );
			}

			idVec3 vel = velocity;
			vel.NormalizeFast();
			Gib( vel, "damage_gib" );
		}
	}

	return idAFEntity_Base::Collide( collision, velocity );
}

/*
=====================
idAFEntity_Gibbable::SpawnGibs
=====================
*/
void idAFEntity_Gibbable::SpawnGibs( const idVec3 &dir, const char *damageDefName ) {
	int i;
	bool gibNonSolid;
	idVec3 entityCenter, velocity;
	idList<idEntity *> list;

	assert( !gameLocal.isClient );

	const idDict *damageDef = gameLocal.FindEntityDefDict( damageDefName );
	if ( !damageDef ) {
		gameLocal.Error( "Unknown damageDef '%s'", damageDefName );
	}

	// spawn gib articulated figures
	idAFEntity_Base::DropAFs( this, "gib", &list );

	// spawn gib items
	idMoveableItem::DropItems( this, "gib", &list );

	// blow out the gibs in the given direction away from the center of the entity
	entityCenter = GetPhysics()->GetAbsBounds().GetCenter();
	gibNonSolid = damageDef->GetBool( "gibNonSolid" );
	for ( i = 0; i < list.Num(); i++ ) {
		if ( gibNonSolid ) {
			list[i]->GetPhysics()->SetContents( 0 );
			list[i]->GetPhysics()->SetClipMask( 0 );
			list[i]->GetPhysics()->UnlinkClip();
			list[i]->GetPhysics()->PutToRest();
		} else {
			list[i]->GetPhysics()->SetContents( 0 );
			list[i]->GetPhysics()->SetClipMask( CONTENTS_SOLID );
			velocity = list[i]->GetPhysics()->GetAbsBounds().GetCenter() - entityCenter;
			velocity.NormalizeFast();
			velocity += ( i & 1 ) ? dir : -dir;
			list[i]->GetPhysics()->SetLinearVelocity( velocity * 75.0f );
		}
		// Don't allow grabber to pick up temporary gibs
		list[i]->noGrab = true;
		list[i]->GetRenderEntity()->noShadow = true;
		list[i]->GetRenderEntity()->shaderParms[ SHADERPARM_TIME_OF_DEATH ] = gameLocal.time * 0.001f;
		list[i]->PostEventSec( &EV_Remove, 4.0f );
	}
}

/*
============
idAFEntity_Gibbable::Gib
============
*/
void idAFEntity_Gibbable::Gib( const idVec3 &dir, const char *damageDefName ) {
	// only gib once
	if ( gibbed )
		return;

	// Don't grab this ent after it's been gibbed (and now invisible!)
	noGrab = true;

	const idDict *damageDef = gameLocal.FindEntityDefDict( damageDefName );
	if ( !damageDef )
		gameLocal.Error( "Unknown damageDef '%s'", damageDefName );

	if ( damageDef->GetBool( "gibNonSolid" ) ) {
		GetAFPhysics()->SetContents( 0 );
		GetAFPhysics()->SetClipMask( 0 );
		GetAFPhysics()->UnlinkClip();
		GetAFPhysics()->PutToRest();
	} else {
		GetAFPhysics()->SetContents( CONTENTS_CORPSE );
		GetAFPhysics()->SetClipMask( CONTENTS_SOLID );
	}

	UnlinkCombat();

	if ( g_bloodEffects.GetBool() ) {
		if ( gameLocal.time > gameLocal.GetGibTime() ) {
			gameLocal.SetGibTime( gameLocal.time + GIB_DELAY );
			SpawnGibs( dir, damageDefName );
			renderEntity.noShadow = true;
			renderEntity.shaderParms[ SHADERPARM_TIME_OF_DEATH ] = gameLocal.time * 0.001f;
			StartSound( "snd_gibbed", SND_CHANNEL_ANY, 0, false, NULL );
			gibbed = true;
		}
	} else {
		gibbed = true;
	}


	PostEventSec( &EV_Gibbed, 4.0f );
}

/*
============
idAFEntity_Gibbable::Event_Gib
============
*/
void idAFEntity_Gibbable::Event_Gib( const char *damageDefName ) {
	Gib( idVec3( 0, 0, 1 ), damageDefName );
}

/*
===============================================================================

  idAFEntity_Generic

===============================================================================
*/

CLASS_DECLARATION( idAFEntity_Gibbable, idAFEntity_Generic )
	EVENT( EV_Activate,			idAFEntity_Generic::Event_Activate )
END_CLASS

/*
================
idAFEntity_Generic::idAFEntity_Generic
================
*/
idAFEntity_Generic::idAFEntity_Generic( void ) {
	keepRunningPhysics = false;
}

/*
================
idAFEntity_Generic::~idAFEntity_Generic
================
*/
idAFEntity_Generic::~idAFEntity_Generic( void ) {
}

/*
================
idAFEntity_Generic::Save
================
*/
void idAFEntity_Generic::Save( idSaveGame *savefile ) const {
	savefile->WriteBool( keepRunningPhysics );
}

/*
================
idAFEntity_Generic::Restore
================
*/
void idAFEntity_Generic::Restore( idRestoreGame *savefile ) {
	savefile->ReadBool( keepRunningPhysics );
}

/*
================
idAFEntity_Generic::Think
================
*/
void idAFEntity_Generic::Think( void ) {
	idAFEntity_Base::Think();

	if ( keepRunningPhysics ) {
		BecomeActive( TH_PHYSICS );
	}
}

/*
================
idAFEntity_Generic::Spawn
================
*/
void idAFEntity_Generic::Spawn( void ) {
	if ( !LoadAF() ) {
		gameLocal.Error( "Couldn't load af file on entity '%s'", name.c_str() );
	}

	SetCombatModel();

	SetPhysics( af.GetPhysics() );

	af.GetPhysics()->PutToRest();
	if ( !spawnArgs.GetBool( "nodrop", "0" ) ) {
		af.GetPhysics()->Activate();
	}

	fl.takedamage = true;
}

/*
================
idAFEntity_Generic::Event_Activate
================
*/
void idAFEntity_Generic::Event_Activate( idEntity *activator ) {
	float delay;
	idVec3 init_velocity, init_avelocity;

	Show();

	af.GetPhysics()->EnableImpact();
	af.GetPhysics()->Activate();

	spawnArgs.GetVector( "init_velocity", "0 0 0", init_velocity );
	spawnArgs.GetVector( "init_avelocity", "0 0 0", init_avelocity );

	delay = spawnArgs.GetFloat( "init_velocityDelay", "0" );
	if ( delay == 0.0f ) {
		af.GetPhysics()->SetLinearVelocity( init_velocity );
	} else {
		PostEventSec( &EV_SetLinearVelocity, delay, init_velocity );
	}

	delay = spawnArgs.GetFloat( "init_avelocityDelay", "0" );
	if ( delay == 0.0f ) {
		af.GetPhysics()->SetAngularVelocity( init_avelocity );
	} else {
		PostEventSec( &EV_SetAngularVelocity, delay, init_avelocity );
	}
}


/*
===============================================================================

  idAFEntity_WithAttachedHead

===============================================================================
*/

CLASS_DECLARATION( idAFEntity_Gibbable, idAFEntity_WithAttachedHead )
	EVENT( EV_Gib,				idAFEntity_WithAttachedHead::Event_Gib )
	EVENT( EV_Activate,			idAFEntity_WithAttachedHead::Event_Activate )
END_CLASS

/*
================
idAFEntity_WithAttachedHead::idAFEntity_WithAttachedHead
================
*/
idAFEntity_WithAttachedHead::idAFEntity_WithAttachedHead() {
	head = NULL;
}

/*
================
idAFEntity_WithAttachedHead::~idAFEntity_WithAttachedHead
================
*/
idAFEntity_WithAttachedHead::~idAFEntity_WithAttachedHead() {
	if ( head.GetEntity() ) {
		head.GetEntity()->ClearBody();
		head.GetEntity()->PostEventMS( &EV_Remove, 0 );
	}
}

/*
================
idAFEntity_WithAttachedHead::Spawn
================
*/
void idAFEntity_WithAttachedHead::Spawn( void ) {
	SetupHead();

	LoadAF();

	SetCombatModel();

	SetPhysics( af.GetPhysics() );

	af.GetPhysics()->PutToRest();
	if ( !spawnArgs.GetBool( "nodrop", "0" ) ) {
		af.GetPhysics()->Activate();
	}

	fl.takedamage = true;

	if ( head.GetEntity() ) {
		int anim = head.GetEntity()->GetAnimator()->GetAnim( "dead" );

		if ( anim ) {
			head.GetEntity()->GetAnimator()->SetFrame( ANIMCHANNEL_ALL, anim, 0, gameLocal.time, 0 );
		}
	}
}

/*
================
idAFEntity_WithAttachedHead::Save
================
*/
void idAFEntity_WithAttachedHead::Save( idSaveGame *savefile ) const {
	head.Save( savefile );
}

/*
================
idAFEntity_WithAttachedHead::Restore
================
*/
void idAFEntity_WithAttachedHead::Restore( idRestoreGame *savefile ) {
	head.Restore( savefile );
}

/*
================
idAFEntity_WithAttachedHead::SetupHead
================
*/
void idAFEntity_WithAttachedHead::SetupHead( void ) {
	idAFAttachment		*headEnt;
	idStr				jointName;
	const char			*headModel;
	jointHandle_t		joint;
	idVec3				origin;
	idMat3				axis;

	headModel = spawnArgs.GetString( "def_head", "" );
	if ( headModel[ 0 ] ) {
		jointName = spawnArgs.GetString( "head_joint" );
		joint = animator.GetJointHandle( jointName );
		if ( joint == INVALID_JOINT ) {
			gameLocal.Error( "Joint '%s' not found for 'head_joint' on '%s'", jointName.c_str(), name.c_str() );
		}
		if ( com_quake4 ) {
			// the head is an entityDef of its own there, that has the model
			const idDict *headDef = gameLocal.FindEntityDefDict( headModel, false );
			if ( headDef ) {
				headModel = headDef->GetString( "model", headModel );
			}
		}

		headEnt = static_cast<idAFAttachment *>( gameLocal.SpawnEntityType( idAFAttachment::Type, NULL ) );
		headEnt->SetName( va( "%s_head", name.c_str() ) );
		headEnt->SetBody( this, headModel, joint );
		headEnt->SetCombatModel();
		head = headEnt;

		idStr xSkin;
		if ( spawnArgs.GetString( "skin_head_xray", "", xSkin ) ) {
			headEnt->xraySkin = declManager->FindSkin( xSkin.c_str() );
			headEnt->UpdateModel();
		}
		animator.GetJointTransform( joint, gameLocal.time, origin, axis );
		origin = renderEntity.origin + origin * renderEntity.axis;
		headEnt->SetOrigin( origin );
		// Quake 4's heads are modelled from the joint they are on
		headEnt->SetAxis( com_quake4 ? axis * renderEntity.axis : renderEntity.axis );
		headEnt->BindToJoint( this, joint, true );
	}
}

/*
================
idAFEntity_WithAttachedHead::Think
================
*/
void idAFEntity_WithAttachedHead::Think( void ) {
	idAFEntity_Base::Think();
}

/*
================
idAFEntity_WithAttachedHead::LinkCombat
================
*/
void idAFEntity_WithAttachedHead::LinkCombat( void ) {
	idAFAttachment *headEnt;

	if ( fl.hidden ) {
		return;
	}

	if ( combatModel ) {
		combatModel->Link( gameLocal.clip, this, 0, renderEntity.origin, renderEntity.axis, modelDefHandle );
	}
	headEnt = head.GetEntity();
	if ( headEnt ) {
		headEnt->LinkCombat();
	}
}

/*
================
idAFEntity_WithAttachedHead::UnlinkCombat
================
*/
void idAFEntity_WithAttachedHead::UnlinkCombat( void ) {
	idAFAttachment *headEnt;

	if ( combatModel ) {
		combatModel->Unlink();
	}
	headEnt = head.GetEntity();
	if ( headEnt ) {
		headEnt->UnlinkCombat();
	}
}

/*
================
idAFEntity_WithAttachedHead::Hide
================
*/
void idAFEntity_WithAttachedHead::Hide( void ) {
	idAFEntity_Base::Hide();
	if ( head.GetEntity() ) {
		head.GetEntity()->Hide();
	}
	UnlinkCombat();
}

/*
================
idAFEntity_WithAttachedHead::Show
================
*/
void idAFEntity_WithAttachedHead::Show( void ) {
	idAFEntity_Base::Show();
	if ( head.GetEntity() ) {
		head.GetEntity()->Show();
	}
	LinkCombat();
}

/*
================
idAFEntity_WithAttachedHead::ProjectOverlay
================
*/
void idAFEntity_WithAttachedHead::ProjectOverlay( const idVec3 &origin, const idVec3 &dir, float size, const char *material ) {

	idEntity::ProjectOverlay( origin, dir, size, material );

	if ( head.GetEntity() ) {
		head.GetEntity()->ProjectOverlay( origin, dir, size, material );
	}
}

/*
============
idAFEntity_WithAttachedHead::Gib
============
*/
void idAFEntity_WithAttachedHead::Gib( const idVec3 &dir, const char *damageDefName ) {
	// only gib once
	if ( gibbed ) {
		return;
	}
	idAFEntity_Gibbable::Gib( dir, damageDefName );
	if ( head.GetEntity() ) {
		head.GetEntity()->Hide();
	}
}

/*
============
idAFEntity_WithAttachedHead::Event_Gib
============
*/
void idAFEntity_WithAttachedHead::Event_Gib( const char *damageDefName ) {
	Gib( idVec3( 0, 0, 1 ), damageDefName );
}

/*
================
idAFEntity_WithAttachedHead::Event_Activate
================
*/
void idAFEntity_WithAttachedHead::Event_Activate( idEntity *activator ) {
	float delay;
	idVec3 init_velocity, init_avelocity;

	Show();

	af.GetPhysics()->EnableImpact();
	af.GetPhysics()->Activate();

	spawnArgs.GetVector( "init_velocity", "0 0 0", init_velocity );
	spawnArgs.GetVector( "init_avelocity", "0 0 0", init_avelocity );

	delay = spawnArgs.GetFloat( "init_velocityDelay", "0" );
	if ( delay == 0.0f ) {
		af.GetPhysics()->SetLinearVelocity( init_velocity );
	} else {
		PostEventSec( &EV_SetLinearVelocity, delay, init_velocity );
	}

	delay = spawnArgs.GetFloat( "init_avelocityDelay", "0" );
	if ( delay == 0.0f ) {
		af.GetPhysics()->SetAngularVelocity( init_avelocity );
	} else {
		PostEventSec( &EV_SetAngularVelocity, delay, init_avelocity );
	}
}


/*
===============================================================================

  idAFEntity_Vehicle

===============================================================================
*/

CLASS_DECLARATION( idAFEntity_Base, idAFEntity_Vehicle )
END_CLASS

/*
================
idAFEntity_Vehicle::idAFEntity_Vehicle
================
*/
idAFEntity_Vehicle::idAFEntity_Vehicle( void ) {
	player				= NULL;
	eyesJoint			= INVALID_JOINT;
	steeringWheelJoint	= INVALID_JOINT;
	wheelRadius			= 0.0f;
	steerAngle			= 0.0f;
	steerSpeed			= 0.0f;
	dustSmoke			= NULL;
}

/*
================
idAFEntity_Vehicle::Spawn
================
*/
void idAFEntity_Vehicle::Spawn( void ) {
	const char *eyesJointName = spawnArgs.GetString( "eyesJoint", "eyes" );
	const char *steeringWheelJointName = spawnArgs.GetString( "steeringWheelJoint", "steeringWheel" );

	LoadAF();

	SetCombatModel();

	SetPhysics( af.GetPhysics() );

	fl.takedamage = true;

	if ( !eyesJointName[0] ) {
		gameLocal.Error( "idAFEntity_Vehicle '%s' no eyes joint specified", name.c_str() );
	}
	eyesJoint = animator.GetJointHandle( eyesJointName );
	if ( !steeringWheelJointName[0] ) {
		gameLocal.Error( "idAFEntity_Vehicle '%s' no steering wheel joint specified", name.c_str() );
	}
	steeringWheelJoint = animator.GetJointHandle( steeringWheelJointName );

	spawnArgs.GetFloat( "wheelRadius", "20", wheelRadius );
	spawnArgs.GetFloat( "steerSpeed", "5", steerSpeed );

	player = NULL;
	steerAngle = 0.0f;

	const char *smokeName = spawnArgs.GetString( "smoke_vehicle_dust", "muzzlesmoke" );
	if ( *smokeName != '\0' ) {
		dustSmoke = static_cast<const idDeclParticle *>( declManager->FindType( DECL_PARTICLE, smokeName ) );
	}
}

/*
================
idAFEntity_Vehicle::Use
================
*/
void idAFEntity_Vehicle::Use( idPlayer *other ) {
	idVec3 origin;
	idMat3 axis;

	if ( player ) {
		if ( player == other ) {
			other->Unbind();
			player = NULL;

			af.GetPhysics()->SetComeToRest( true );
		}
	}
	else {
		player = other;
		animator.GetJointTransform( eyesJoint, gameLocal.time, origin, axis );
		origin = renderEntity.origin + origin * renderEntity.axis;
		player->GetPhysics()->SetOrigin( origin );
		player->BindToBody( this, 0, true );

		af.GetPhysics()->SetComeToRest( false );
		af.GetPhysics()->Activate();
	}
}

/*
================
idAFEntity_Vehicle::GetSteerAngle
================
*/
float idAFEntity_Vehicle::GetSteerAngle( void ) {
	float idealSteerAngle, angleDelta;

	idealSteerAngle = player->usercmd.rightmove * ( 30.0f / 128.0f );
	angleDelta = idealSteerAngle - steerAngle;

	if ( angleDelta > steerSpeed ) {
		steerAngle += steerSpeed;
	} else if ( angleDelta < -steerSpeed ) {
		steerAngle -= steerSpeed;
	} else {
		steerAngle = idealSteerAngle;
	}

	return steerAngle;
}


/*
===============================================================================

  idAFEntity_VehicleSimple

===============================================================================
*/

CLASS_DECLARATION( idAFEntity_Vehicle, idAFEntity_VehicleSimple )
END_CLASS

/*
================
idAFEntity_VehicleSimple::idAFEntity_VehicleSimple
================
*/
idAFEntity_VehicleSimple::idAFEntity_VehicleSimple( void ) {
	int i;
	for ( i = 0; i < 4; i++ ) {
		suspension[i] = NULL;
	}
}

/*
================
idAFEntity_VehicleSimple::~idAFEntity_VehicleSimple
================
*/
idAFEntity_VehicleSimple::~idAFEntity_VehicleSimple( void ) {
	delete wheelModel;
	wheelModel = NULL;
}

/*
================
idAFEntity_VehicleSimple::Spawn
================
*/
void idAFEntity_VehicleSimple::Spawn( void ) {
	static const char *wheelJointKeys[] = {
		"wheelJointFrontLeft",
		"wheelJointFrontRight",
		"wheelJointRearLeft",
		"wheelJointRearRight"
	};
	static idVec3 wheelPoly[4] = { idVec3( 2, 2, 0 ), idVec3( 2, -2, 0 ), idVec3( -2, -2, 0 ), idVec3( -2, 2, 0 ) };

	int i;
	idVec3 origin;
	idMat3 axis;
	idTraceModel trm;

	trm.SetupPolygon( wheelPoly, 4 );
	trm.Translate( idVec3( 0, 0, -wheelRadius ) );
	wheelModel = new idClipModel( trm );

	for ( i = 0; i < 4; i++ ) {
		const char *wheelJointName = spawnArgs.GetString( wheelJointKeys[i], "" );
		if ( !wheelJointName[0] ) {
			gameLocal.Error( "idAFEntity_VehicleSimple '%s' no '%s' specified", name.c_str(), wheelJointKeys[i] );
		}
		wheelJoints[i] = animator.GetJointHandle( wheelJointName );
		if ( wheelJoints[i] == INVALID_JOINT ) {
			gameLocal.Error( "idAFEntity_VehicleSimple '%s' can't find wheel joint '%s'", name.c_str(), wheelJointName );
		}

		GetAnimator()->GetJointTransform( wheelJoints[i], 0, origin, axis );
		origin = renderEntity.origin + origin * renderEntity.axis;

		suspension[i] = new idAFConstraint_Suspension();
		suspension[i]->Setup( va( "suspension%d", i ), af.GetPhysics()->GetBody( 0 ), origin, af.GetPhysics()->GetAxis( 0 ), wheelModel );
		suspension[i]->SetSuspension(	g_vehicleSuspensionUp.GetFloat(),
										g_vehicleSuspensionDown.GetFloat(),
										g_vehicleSuspensionKCompress.GetFloat(),
										g_vehicleSuspensionDamping.GetFloat(),
										g_vehicleTireFriction.GetFloat() );

		af.GetPhysics()->AddConstraint( suspension[i] );
	}

	memset( wheelAngles, 0, sizeof( wheelAngles ) );
	BecomeActive( TH_THINK );
}

/*
================
idAFEntity_VehicleSimple::Think
================
*/
void idAFEntity_VehicleSimple::Think( void ) {
	int i;
	float force = 0.0f, velocity = 0.0f, steerAngle = 0.0f;
	idVec3 origin;
	idMat3 axis;
	idRotation wheelRotation, steerRotation;

	if ( thinkFlags & TH_THINK ) {

		if ( player ) {
			// capture the input from a player
			velocity = g_vehicleVelocity.GetFloat();
			if ( player->usercmd.forwardmove < 0 ) {
				velocity = -velocity;
			}
			force = idMath::Fabs( player->usercmd.forwardmove * g_vehicleForce.GetFloat() ) * (1.0f / 128.0f);
			steerAngle = GetSteerAngle();
		}

		// update the wheel motor force and steering
		for ( i = 0; i < 2; i++ ) {

			// front wheel drive
			if ( velocity != 0.0f ) {
				suspension[i]->EnableMotor( true );
			} else {
				suspension[i]->EnableMotor( false );
			}
			suspension[i]->SetMotorVelocity( velocity );
			suspension[i]->SetMotorForce( force );

			// update the wheel steering
			suspension[i]->SetSteerAngle( steerAngle );
		}

		// adjust wheel velocity for better steering because there are no differentials between the wheels
		if ( steerAngle < 0.0f ) {
			suspension[0]->SetMotorVelocity( velocity * 0.5f );
		} else if ( steerAngle > 0.0f ) {
			suspension[1]->SetMotorVelocity( velocity * 0.5f );
		}

		// update suspension with latest cvar settings
		for ( i = 0; i < 4; i++ ) {
			suspension[i]->SetSuspension(	g_vehicleSuspensionUp.GetFloat(),
											g_vehicleSuspensionDown.GetFloat(),
											g_vehicleSuspensionKCompress.GetFloat(),
											g_vehicleSuspensionDamping.GetFloat(),
											g_vehicleTireFriction.GetFloat() );
		}

		// run the physics
		RunPhysics();

		// move and rotate the wheels visually
		for ( i = 0; i < 4; i++ ) {
			idAFBody *body = af.GetPhysics()->GetBody( 0 );

			origin = suspension[i]->GetWheelOrigin();
			velocity = body->GetPointVelocity( origin ) * body->GetWorldAxis()[0];
			wheelAngles[i] += velocity * MS2SEC( gameLocal.msec ) / wheelRadius;

			// additional rotation about the wheel axis
			wheelRotation.SetAngle( RAD2DEG( wheelAngles[i] ) );
			wheelRotation.SetVec( 0, -1, 0 );

			if ( i < 2 ) {
				// rotate the wheel for steering
				steerRotation.SetAngle( steerAngle );
				steerRotation.SetVec( 0, 0, 1 );
				// set wheel rotation
				animator.SetJointAxis( wheelJoints[i], JOINTMOD_WORLD, wheelRotation.ToMat3() * steerRotation.ToMat3() );
			} else {
				// set wheel rotation
				animator.SetJointAxis( wheelJoints[i], JOINTMOD_WORLD, wheelRotation.ToMat3() );
			}

			// set wheel position for suspension
			origin = ( origin - renderEntity.origin ) * renderEntity.axis.Transpose();
			GetAnimator()->SetJointPos( wheelJoints[i], JOINTMOD_WORLD_OVERRIDE, origin );
		}
/*
		// spawn dust particle effects
		if ( force != 0.0f && !( gameLocal.framenum & 7 ) ) {
			int numContacts;
			idAFConstraint_Contact *contacts[2];
			for ( i = 0; i < 4; i++ ) {
				numContacts = af.GetPhysics()->GetBodyContactConstraints( wheels[i]->GetClipModel()->GetId(), contacts, 2 );
				for ( int j = 0; j < numContacts; j++ ) {
					gameLocal.smokeParticles->EmitSmoke( dustSmoke, gameLocal.time, gameLocal.random.RandomFloat(), contacts[j]->GetContact().point, contacts[j]->GetContact().normal.ToMat3() );
				}
			}
		}
*/
	}

	UpdateAnimation();
	if ( thinkFlags & TH_UPDATEVISUALS ) {
		Present();
		LinkCombat();
	}
}


/*
===============================================================================

  idAFEntity_VehicleFourWheels

===============================================================================
*/

CLASS_DECLARATION( idAFEntity_Vehicle, idAFEntity_VehicleFourWheels )
END_CLASS


/*
================
idAFEntity_VehicleFourWheels::idAFEntity_VehicleFourWheels
================
*/
idAFEntity_VehicleFourWheels::idAFEntity_VehicleFourWheels( void ) {
	int i;

	for ( i = 0; i < 4; i++ ) {
		wheels[i]		= NULL;
		wheelJoints[i]	= INVALID_JOINT;
		wheelAngles[i]	= 0.0f;
	}
	steering[0]			= NULL;
	steering[1]			= NULL;
}

/*
================
idAFEntity_VehicleFourWheels::Spawn
================
*/
void idAFEntity_VehicleFourWheels::Spawn( void ) {
	int i;
	static const char *wheelBodyKeys[] = {
		"wheelBodyFrontLeft",
		"wheelBodyFrontRight",
		"wheelBodyRearLeft",
		"wheelBodyRearRight"
	};
	static const char *wheelJointKeys[] = {
		"wheelJointFrontLeft",
		"wheelJointFrontRight",
		"wheelJointRearLeft",
		"wheelJointRearRight"
	};
	static const char *steeringHingeKeys[] = {
		"steeringHingeFrontLeft",
		"steeringHingeFrontRight",
	};

	const char *wheelBodyName, *wheelJointName, *steeringHingeName;

	for ( i = 0; i < 4; i++ ) {
		wheelBodyName = spawnArgs.GetString( wheelBodyKeys[i], "" );
		if ( !wheelBodyName[0] ) {
			gameLocal.Error( "idAFEntity_VehicleFourWheels '%s' no '%s' specified", name.c_str(), wheelBodyKeys[i] );
		}
		wheels[i] = af.GetPhysics()->GetBody( wheelBodyName );
		if ( !wheels[i] ) {
			gameLocal.Error( "idAFEntity_VehicleFourWheels '%s' can't find wheel body '%s'", name.c_str(), wheelBodyName );
		}
		wheelJointName = spawnArgs.GetString( wheelJointKeys[i], "" );
		if ( !wheelJointName[0] ) {
			gameLocal.Error( "idAFEntity_VehicleFourWheels '%s' no '%s' specified", name.c_str(), wheelJointKeys[i] );
		}
		wheelJoints[i] = animator.GetJointHandle( wheelJointName );
		if ( wheelJoints[i] == INVALID_JOINT ) {
			gameLocal.Error( "idAFEntity_VehicleFourWheels '%s' can't find wheel joint '%s'", name.c_str(), wheelJointName );
		}
	}

	for ( i = 0; i < 2; i++ ) {
		steeringHingeName = spawnArgs.GetString( steeringHingeKeys[i], "" );
		if ( !steeringHingeName[0] ) {
			gameLocal.Error( "idAFEntity_VehicleFourWheels '%s' no '%s' specified", name.c_str(), steeringHingeKeys[i] );
		}
		steering[i] = static_cast<idAFConstraint_Hinge *>(af.GetPhysics()->GetConstraint( steeringHingeName ));
		if ( !steering[i] ) {
			gameLocal.Error( "idAFEntity_VehicleFourWheels '%s': can't find steering hinge '%s'", name.c_str(), steeringHingeName );
		}
	}

	memset( wheelAngles, 0, sizeof( wheelAngles ) );
	BecomeActive( TH_THINK );
}

/*
================
idAFEntity_VehicleFourWheels::Think
================
*/
void idAFEntity_VehicleFourWheels::Think( void ) {
	int i;
	float force = 0.0f, velocity = 0.0f, steerAngle = 0.0f;
	idVec3 origin;
	idMat3 axis;
	idRotation rotation;

	if ( thinkFlags & TH_THINK ) {

		if ( player ) {
			// capture the input from a player
			velocity = g_vehicleVelocity.GetFloat();
			if ( player->usercmd.forwardmove < 0 ) {
				velocity = -velocity;
			}
			force = idMath::Fabs( player->usercmd.forwardmove * g_vehicleForce.GetFloat() ) * (1.0f / 128.0f);
			steerAngle = GetSteerAngle();
		}

		// update the wheel motor force
		for ( i = 0; i < 2; i++ ) {
			wheels[2+i]->SetContactMotorVelocity( velocity );
			wheels[2+i]->SetContactMotorForce( force );
		}

		// adjust wheel velocity for better steering because there are no differentials between the wheels
		if ( steerAngle < 0.0f ) {
			wheels[2]->SetContactMotorVelocity( velocity * 0.5f );
		}
		else if ( steerAngle > 0.0f ) {
			wheels[3]->SetContactMotorVelocity( velocity * 0.5f );
		}

		// update the wheel steering
		steering[0]->SetSteerAngle( steerAngle );
		steering[1]->SetSteerAngle( steerAngle );
		for ( i = 0; i < 2; i++ ) {
			steering[i]->SetSteerSpeed( 3.0f );
		}

		// update the steering wheel
		animator.GetJointTransform( steeringWheelJoint, gameLocal.time, origin, axis );
		rotation.SetVec( axis[2] );
		rotation.SetAngle( -steerAngle );
		animator.SetJointAxis( steeringWheelJoint, JOINTMOD_WORLD, rotation.ToMat3() );

		// run the physics
		RunPhysics();

		// rotate the wheels visually
		for ( i = 0; i < 4; i++ ) {
			if ( force == 0.0f ) {
				velocity = wheels[i]->GetLinearVelocity() * wheels[i]->GetWorldAxis()[0];
			}
			wheelAngles[i] += velocity * MS2SEC( gameLocal.msec ) / wheelRadius;
			// give the wheel joint an additional rotation about the wheel axis
			rotation.SetAngle( RAD2DEG( wheelAngles[i] ) );
			axis = af.GetPhysics()->GetAxis( 0 );
			rotation.SetVec( (wheels[i]->GetWorldAxis() * axis.Transpose())[2] );
			animator.SetJointAxis( wheelJoints[i], JOINTMOD_WORLD, rotation.ToMat3() );
		}

		// spawn dust particle effects
		if ( force != 0.0f && !( gameLocal.framenum & 7 ) ) {
			int numContacts;
			idAFConstraint_Contact *contacts[2];
			for ( i = 0; i < 4; i++ ) {
				numContacts = af.GetPhysics()->GetBodyContactConstraints( wheels[i]->GetClipModel()->GetId(), contacts, 2 );
				for ( int j = 0; j < numContacts; j++ ) {
					gameLocal.smokeParticles->EmitSmoke( dustSmoke, gameLocal.time, gameLocal.random.RandomFloat(), contacts[j]->GetContact().point, contacts[j]->GetContact().normal.ToMat3(), timeGroup /* D3XP */ );
				}
			}
		}
	}

	UpdateAnimation();
	if ( thinkFlags & TH_UPDATEVISUALS ) {
		Present();
		LinkCombat();
	}
}


/*
===============================================================================

  idAFEntity_VehicleSixWheels

===============================================================================
*/

CLASS_DECLARATION( idAFEntity_Vehicle, idAFEntity_VehicleSixWheels )
END_CLASS

	/*
================
idAFEntity_VehicleSixWheels::idAFEntity_VehicleSixWheels
================
*/
idAFEntity_VehicleSixWheels::idAFEntity_VehicleSixWheels( void ) {
	int i;

	for ( i = 0; i < 6; i++ ) {
		wheels[i]		= NULL;
		wheelJoints[i]	= INVALID_JOINT;
		wheelAngles[i]	= 0.0f;
	}
	steering[0]			= NULL;
	steering[1]			= NULL;
	steering[2]			= NULL;
	steering[3]			= NULL;
}

/*
================
idAFEntity_VehicleSixWheels::Spawn
================
*/
void idAFEntity_VehicleSixWheels::Spawn( void ) {
	int i;
	static const char *wheelBodyKeys[] = {
		"wheelBodyFrontLeft",
		"wheelBodyFrontRight",
		"wheelBodyMiddleLeft",
		"wheelBodyMiddleRight",
		"wheelBodyRearLeft",
		"wheelBodyRearRight"
	};
	static const char *wheelJointKeys[] = {
		"wheelJointFrontLeft",
		"wheelJointFrontRight",
		"wheelJointMiddleLeft",
		"wheelJointMiddleRight",
		"wheelJointRearLeft",
		"wheelJointRearRight"
	};
	static const char *steeringHingeKeys[] = {
		"steeringHingeFrontLeft",
		"steeringHingeFrontRight",
		"steeringHingeRearLeft",
		"steeringHingeRearRight"
	};

	const char *wheelBodyName, *wheelJointName, *steeringHingeName;

	for ( i = 0; i < 6; i++ ) {
		wheelBodyName = spawnArgs.GetString( wheelBodyKeys[i], "" );
		if ( !wheelBodyName[0] ) {
			gameLocal.Error( "idAFEntity_VehicleSixWheels '%s' no '%s' specified", name.c_str(), wheelBodyKeys[i] );
		}
		wheels[i] = af.GetPhysics()->GetBody( wheelBodyName );
		if ( !wheels[i] ) {
			gameLocal.Error( "idAFEntity_VehicleSixWheels '%s' can't find wheel body '%s'", name.c_str(), wheelBodyName );
		}
		wheelJointName = spawnArgs.GetString( wheelJointKeys[i], "" );
		if ( !wheelJointName[0] ) {
			gameLocal.Error( "idAFEntity_VehicleSixWheels '%s' no '%s' specified", name.c_str(), wheelJointKeys[i] );
		}
		wheelJoints[i] = animator.GetJointHandle( wheelJointName );
		if ( wheelJoints[i] == INVALID_JOINT ) {
			gameLocal.Error( "idAFEntity_VehicleSixWheels '%s' can't find wheel joint '%s'", name.c_str(), wheelJointName );
		}
	}

	for ( i = 0; i < 4; i++ ) {
		steeringHingeName = spawnArgs.GetString( steeringHingeKeys[i], "" );
		if ( !steeringHingeName[0] ) {
			gameLocal.Error( "idAFEntity_VehicleSixWheels '%s' no '%s' specified", name.c_str(), steeringHingeKeys[i] );
		}
		steering[i] = static_cast<idAFConstraint_Hinge *>(af.GetPhysics()->GetConstraint( steeringHingeName ));
		if ( !steering[i] ) {
			gameLocal.Error( "idAFEntity_VehicleSixWheels '%s': can't find steering hinge '%s'", name.c_str(), steeringHingeName );
		}
	}

	memset( wheelAngles, 0, sizeof( wheelAngles ) );
	BecomeActive( TH_THINK );
}

/*
================
idAFEntity_VehicleSixWheels::Think
================
*/
void idAFEntity_VehicleSixWheels::Think( void ) {
	int i;
	idVec3 origin;
	idMat3 axis;
	idRotation rotation;

	if ( thinkFlags & TH_THINK ) {

		if ( player ) {
			// capture the input from a player
			velocity = g_vehicleVelocity.GetFloat();
			if ( player->usercmd.forwardmove < 0 ) {
				velocity = -velocity;
			}
			force = idMath::Fabs( player->usercmd.forwardmove * g_vehicleForce.GetFloat() ) * (1.0f / 128.0f);
			steerAngle = GetSteerAngle();
		}

		// update the wheel motor force
		for ( i = 0; i < 6; i++ ) {
			wheels[i]->SetContactMotorVelocity( velocity );
			wheels[i]->SetContactMotorForce( force );
		}

		// adjust wheel velocity for better steering because there are no differentials between the wheels
		if ( steerAngle < 0.0f ) {
			for ( i = 0; i < 3; i++ ) {
				wheels[(i<<1)]->SetContactMotorVelocity( velocity * 0.5f );
			}
		}
		else if ( steerAngle > 0.0f ) {
			for ( i = 0; i < 3; i++ ) {
				wheels[1+(i<<1)]->SetContactMotorVelocity( velocity * 0.5f );
			}
		}

		// update the wheel steering
		steering[0]->SetSteerAngle( steerAngle );
		steering[1]->SetSteerAngle( steerAngle );
		steering[2]->SetSteerAngle( -steerAngle );
		steering[3]->SetSteerAngle( -steerAngle );
		for ( i = 0; i < 4; i++ ) {
			steering[i]->SetSteerSpeed( 3.0f );
		}

		// update the steering wheel
		animator.GetJointTransform( steeringWheelJoint, gameLocal.time, origin, axis );
		rotation.SetVec( axis[2] );
		rotation.SetAngle( -steerAngle );
		animator.SetJointAxis( steeringWheelJoint, JOINTMOD_WORLD, rotation.ToMat3() );

		// run the physics
		RunPhysics();

		// rotate the wheels visually
		for ( i = 0; i < 6; i++ ) {
			if ( force == 0.0f ) {
				velocity = wheels[i]->GetLinearVelocity() * wheels[i]->GetWorldAxis()[0];
			}
			wheelAngles[i] += velocity * MS2SEC( gameLocal.msec ) / wheelRadius;
			// give the wheel joint an additional rotation about the wheel axis
			rotation.SetAngle( RAD2DEG( wheelAngles[i] ) );
			axis = af.GetPhysics()->GetAxis( 0 );
			rotation.SetVec( (wheels[i]->GetWorldAxis() * axis.Transpose())[2] );
			animator.SetJointAxis( wheelJoints[i], JOINTMOD_WORLD, rotation.ToMat3() );
		}

		// spawn dust particle effects
		if ( force != 0.0f && !( gameLocal.framenum & 7 ) ) {
			int numContacts;
			idAFConstraint_Contact *contacts[2];
			for ( i = 0; i < 6; i++ ) {
				numContacts = af.GetPhysics()->GetBodyContactConstraints( wheels[i]->GetClipModel()->GetId(), contacts, 2 );
				for ( int j = 0; j < numContacts; j++ ) {
					gameLocal.smokeParticles->EmitSmoke( dustSmoke, gameLocal.time, gameLocal.random.RandomFloat(), contacts[j]->GetContact().point, contacts[j]->GetContact().normal.ToMat3(), timeGroup /* D3XP */ );
				}
			}
		}
	}

	UpdateAnimation();
	if ( thinkFlags & TH_UPDATEVISUALS ) {
		Present();
		LinkCombat();
	}
}

/*
===============================================================================

idAFEntity_VehicleAutomated

===============================================================================
*/
const idEventDef EV_Vehicle_setVelocity( "setVelocity", "f" );
const idEventDef EV_Vehicle_setTorque( "setTorque", "f" );
const idEventDef EV_Vehicle_setSteeringSpeed( "setSteeringSpeed", "f" );
const idEventDef EV_Vehicle_setWaypoint( "setWaypoint", "e" );

CLASS_DECLARATION( idAFEntity_VehicleSixWheels, idAFEntity_VehicleAutomated )
EVENT( EV_PostSpawn,				idAFEntity_VehicleAutomated::PostSpawn )
EVENT( EV_Vehicle_setVelocity,		idAFEntity_VehicleAutomated::Event_SetVelocity )
EVENT( EV_Vehicle_setTorque,		idAFEntity_VehicleAutomated::Event_SetTorque )
EVENT( EV_Vehicle_setSteeringSpeed,	idAFEntity_VehicleAutomated::Event_SetSteeringSpeed )
EVENT( EV_Vehicle_setWaypoint,		idAFEntity_VehicleAutomated::Event_SetWayPoint )
END_CLASS

/*
================
idAFEntity_VehicleAutomated::Spawn
================
*/
void idAFEntity_VehicleAutomated::Spawn( void ) {

	velocity = force = steerAngle = 0.f;
	currentSteering = steeringSpeed = 0.f;
	originHeight = 0.f;
	waypoint = NULL;

	spawnArgs.GetFloat( "velocity", "150", velocity );
	spawnArgs.GetFloat( "torque", "200000", force );
	spawnArgs.GetFloat( "steeringSpeed", "1", steeringSpeed );
	spawnArgs.GetFloat( "originHeight", "0", originHeight );

	PostEventMS( &EV_PostSpawn, 0 );
}

/*
================
idAFEntity_VehicleAutomated::PostSpawn
================
*/
void idAFEntity_VehicleAutomated::PostSpawn( void ) {

	if ( targets.Num() ) {
		waypoint = targets[0].GetEntity();
	}
}

/*
================
idAFEntity_VehicleAutomated::Event_SetVelocity
================
*/
void idAFEntity_VehicleAutomated::Event_SetVelocity( float _velocity ) {
	velocity = _velocity;
}

/*
================
idAFEntity_VehicleAutomated::Event_SetTorque
================
*/
void idAFEntity_VehicleAutomated::Event_SetTorque( float _torque ) {
	force = _torque;
}

/*
================
idAFEntity_VehicleAutomated::Event_SetSteeringSpeed
================
*/
void idAFEntity_VehicleAutomated::Event_SetSteeringSpeed( float _steeringSpeed ) {
	steeringSpeed = _steeringSpeed;
}

/*
================
idAFEntity_VehicleAutomated::Event_SetWayPoint
================
*/
void idAFEntity_VehicleAutomated::Event_SetWayPoint( idEntity *_waypoint ) {
	waypoint = _waypoint;
}

/*
================
idAFEntity_VehicleAutomated::Think
================
*/
#define	HIT_WAYPOINT_THRESHOLD	80.f

void idAFEntity_VehicleAutomated::Think( void ) {

	// If we don't have a waypoint, coast to a stop
	if ( !waypoint ) {
		velocity = force = steerAngle = 0.f;
		idAFEntity_VehicleSixWheels::Think();
		return;
	}

	idVec3 waypoint_origin, vehicle_origin;
	idVec3 travel_vector;
	float distance_from_waypoint;

	// Set up the vector from the vehicle origin, to the waypoint
	vehicle_origin = GetPhysics()->GetOrigin();
	vehicle_origin.z -= originHeight;

	waypoint_origin = waypoint->GetPhysics()->GetOrigin();

	travel_vector = waypoint_origin - vehicle_origin;
	distance_from_waypoint = travel_vector.Length();

	// Check if we've hit the waypoint (within a certain threshold)
	if ( distance_from_waypoint < HIT_WAYPOINT_THRESHOLD ) {
		idStr				callfunc;
		const function_t	*func;
		idThread			*thread;

		// Waypoints can call script functions
		waypoint->spawnArgs.GetString( "call", "", callfunc );
		if ( callfunc.Length() ) {
			func = gameLocal.program.FindFunction( callfunc );
			if ( func != NULL ) {
				thread = new idThread( func );
				thread->DelayedStart( 0 );
			}
		}

		// Get next waypoint
		if ( waypoint->targets.Num() ) {
			waypoint = waypoint->targets[0].GetEntity();
		} else {
			waypoint = NULL;
		}

		// We are switching waypoints, adjust steering next frame
		idAFEntity_VehicleSixWheels::Think();
		return;
	}

	idAngles vehicle_angles, travel_angles;

	// Get the angles we need to steer towards
	travel_angles = travel_vector.ToAngles().Normalize360();
	vehicle_angles = this->GetPhysics()->GetAxis().ToAngles().Normalize360();

	float	delta_yaw;

	// Get the shortest steering angle towards the travel angles
	delta_yaw = vehicle_angles.yaw - travel_angles.yaw;
	if ( idMath::Fabs( delta_yaw ) > 180.f ) {
		if ( delta_yaw > 0 ) {
			delta_yaw = delta_yaw - 360;
		} else {
			delta_yaw = delta_yaw + 360;
		}
	}

	// Maximum steering angle is 35 degrees
	delta_yaw = idMath::ClampFloat( -35.f, 35.f, delta_yaw );

	idealSteering = delta_yaw;

	// Adjust steering incrementally so it doesn't snap to the ideal angle
	if ( idMath::Fabs( (idealSteering - currentSteering) ) > steeringSpeed ) {
		if ( idealSteering > currentSteering ) {
			currentSteering += steeringSpeed;
		} else {
			currentSteering -= steeringSpeed;
		}
	} else {
		currentSteering = idealSteering;
	}

	// DEBUG
	if ( g_vehicleDebug.GetBool() ) {
		gameRenderWorld->DebugBounds( colorRed, idBounds(idVec3(-4,-4,-4),idVec3(4,4,4)), vehicle_origin );
		gameRenderWorld->DebugBounds( colorRed, idBounds(idVec3(-4,-4,-4),idVec3(4,4,4)), waypoint_origin );
		gameRenderWorld->DrawText( waypoint->name.c_str(), waypoint_origin + idVec3(0,0,16), 0.25f, colorYellow, gameLocal.GetLocalPlayer()->viewAxis );
		gameRenderWorld->DebugArrow( colorWhite, vehicle_origin, waypoint_origin, 12.f );
	}

	// Set the final steerAngle for the vehicle
	steerAngle = currentSteering;

	idAFEntity_VehicleSixWheels::Think();
}

/*
===============================================================================

  idAFEntity_SteamPipe

===============================================================================
*/

CLASS_DECLARATION( idAFEntity_Base, idAFEntity_SteamPipe )
END_CLASS


/*
================
idAFEntity_SteamPipe::idAFEntity_SteamPipe
================
*/
idAFEntity_SteamPipe::idAFEntity_SteamPipe( void ) {
	steamBody			= 0;
	steamForce			= 0.0f;
	steamUpForce		= 0.0f;
	steamModelDefHandle	= -1;
	memset( &steamRenderEntity, 0, sizeof( steamRenderEntity ) );
}

/*
================
idAFEntity_SteamPipe::~idAFEntity_SteamPipe
================
*/
idAFEntity_SteamPipe::~idAFEntity_SteamPipe( void ) {
	if ( steamModelDefHandle >= 0 ){
		gameRenderWorld->FreeEntityDef( steamModelDefHandle );
	}
}

/*
================
idAFEntity_SteamPipe::Save
================
*/
void idAFEntity_SteamPipe::Save( idSaveGame *savefile ) const {
}

/*
================
idAFEntity_SteamPipe::Restore
================
*/
void idAFEntity_SteamPipe::Restore( idRestoreGame *savefile ) {
	Spawn();
}

/*
================
idAFEntity_SteamPipe::Spawn
================
*/
void idAFEntity_SteamPipe::Spawn( void ) {
	idVec3 steamDir;
	const char *steamBodyName;

	LoadAF();

	SetCombatModel();

	SetPhysics( af.GetPhysics() );

	fl.takedamage = true;

	steamBodyName = spawnArgs.GetString( "steamBody", "" );
	steamForce = spawnArgs.GetFloat( "steamForce", "2000" );
	steamUpForce = spawnArgs.GetFloat( "steamUpForce", "10" );
	steamDir = af.GetPhysics()->GetAxis( steamBody )[2];
	steamBody = af.GetPhysics()->GetBodyId( steamBodyName );
	force.SetPosition( af.GetPhysics(), steamBody, af.GetPhysics()->GetOrigin( steamBody ) );
	force.SetForce( steamDir * -steamForce );

	InitSteamRenderEntity();

	BecomeActive( TH_THINK );
}

/*
================
idAFEntity_SteamPipe::InitSteamRenderEntity
================
*/
void idAFEntity_SteamPipe::InitSteamRenderEntity( void ) {
	const char	*temp;
	const idDeclModelDef *modelDef;

	memset( &steamRenderEntity, 0, sizeof( steamRenderEntity ) );
	steamRenderEntity.shaderParms[ SHADERPARM_RED ]		= 1.0f;
	steamRenderEntity.shaderParms[ SHADERPARM_GREEN ]	= 1.0f;
	steamRenderEntity.shaderParms[ SHADERPARM_BLUE ]	= 1.0f;
	modelDef = NULL;
	temp = spawnArgs.GetString ( "model_steam" );
	if ( *temp != '\0' ) {
		if ( !strstr( temp, "." ) ) {
			modelDef = static_cast<const idDeclModelDef *>( declManager->FindType( DECL_MODELDEF, temp, false ) );
			if ( modelDef ) {
				steamRenderEntity.hModel = modelDef->ModelHandle();
			}
		}

		if ( !steamRenderEntity.hModel ) {
			steamRenderEntity.hModel = renderModelManager->FindModel( temp );
		}

		if ( steamRenderEntity.hModel ) {
			steamRenderEntity.bounds = steamRenderEntity.hModel->Bounds( &steamRenderEntity );
		} else {
			steamRenderEntity.bounds.Zero();
		}
		steamRenderEntity.origin = af.GetPhysics()->GetOrigin( steamBody );
		steamRenderEntity.axis = af.GetPhysics()->GetAxis( steamBody );
		steamModelDefHandle = gameRenderWorld->AddEntityDef( &steamRenderEntity );
	}
}

/*
================
idAFEntity_SteamPipe::Think
================
*/
void idAFEntity_SteamPipe::Think( void ) {
	idVec3 steamDir;

	if ( thinkFlags & TH_THINK ) {
		steamDir.x = gameLocal.random.CRandomFloat() * steamForce;
		steamDir.y = gameLocal.random.CRandomFloat() * steamForce;
		steamDir.z = steamUpForce;
		force.SetForce( steamDir );
		force.Evaluate( gameLocal.time );
		//gameRenderWorld->DebugArrow( colorWhite, af.GetPhysics()->GetOrigin( steamBody ), af.GetPhysics()->GetOrigin( steamBody ) - 10.0f * steamDir, 4 );
	}

	if ( steamModelDefHandle >= 0 ){
		steamRenderEntity.origin = af.GetPhysics()->GetOrigin( steamBody );
		steamRenderEntity.axis = af.GetPhysics()->GetAxis( steamBody );
		gameRenderWorld->UpdateEntityDef( steamModelDefHandle, &steamRenderEntity );
	}

	idAFEntity_Base::Think();
}


/*
===============================================================================

  idAFEntity_ClawFourFingers

===============================================================================
*/

const idEventDef EV_SetFingerAngle( "setFingerAngle", "f" );
const idEventDef EV_StopFingers( "stopFingers" );

CLASS_DECLARATION( idAFEntity_Base, idAFEntity_ClawFourFingers )
	EVENT( EV_SetFingerAngle,		idAFEntity_ClawFourFingers::Event_SetFingerAngle )
	EVENT( EV_StopFingers,			idAFEntity_ClawFourFingers::Event_StopFingers )
END_CLASS

static const char *clawConstraintNames[] = {
	"claw1", "claw2", "claw3", "claw4"
};

/*
================
idAFEntity_ClawFourFingers::idAFEntity_ClawFourFingers
================
*/
idAFEntity_ClawFourFingers::idAFEntity_ClawFourFingers( void ) {
	fingers[0]	= NULL;
	fingers[1]	= NULL;
	fingers[2]	= NULL;
	fingers[3]	= NULL;
}

/*
================
idAFEntity_ClawFourFingers::Save
================
*/
void idAFEntity_ClawFourFingers::Save( idSaveGame *savefile ) const {
	int i;

	for ( i = 0; i < 4; i++ ) {
		fingers[i]->Save( savefile );
	}
}

/*
================
idAFEntity_ClawFourFingers::Restore
================
*/
void idAFEntity_ClawFourFingers::Restore( idRestoreGame *savefile ) {
	int i;

	for ( i = 0; i < 4; i++ ) {
		fingers[i] = static_cast<idAFConstraint_Hinge *>(af.GetPhysics()->GetConstraint( clawConstraintNames[i] ));
		fingers[i]->Restore( savefile );
	}

	SetCombatModel();
	LinkCombat();
}

/*
================
idAFEntity_ClawFourFingers::Spawn
================
*/
void idAFEntity_ClawFourFingers::Spawn( void ) {
	int i;

	LoadAF();

	SetCombatModel();

	af.GetPhysics()->LockWorldConstraints( true );
	af.GetPhysics()->SetForcePushable( true );
	SetPhysics( af.GetPhysics() );

	fl.takedamage = true;

	for ( i = 0; i < 4; i++ ) {
		fingers[i] = static_cast<idAFConstraint_Hinge *>(af.GetPhysics()->GetConstraint( clawConstraintNames[i] ));
		if ( !fingers[i] ) {
			gameLocal.Error( "idClaw_FourFingers '%s': can't find claw constraint '%s'", name.c_str(), clawConstraintNames[i] );
		}
	}
}

/*
================
idAFEntity_ClawFourFingers::Event_SetFingerAngle
================
*/
void idAFEntity_ClawFourFingers::Event_SetFingerAngle( float angle ) {
	int i;

	for ( i = 0; i < 4; i++ ) {
		fingers[i]->SetSteerAngle( angle );
		fingers[i]->SetSteerSpeed( 0.5f );
	}
	af.GetPhysics()->Activate();
}

/*
================
idAFEntity_ClawFourFingers::Event_StopFingers
================
*/
void idAFEntity_ClawFourFingers::Event_StopFingers( void ) {
	int i;

	for ( i = 0; i < 4; i++ ) {
		fingers[i]->SetSteerAngle( fingers[i]->GetAngle() );
	}
}


/*
===============================================================================

  editor support routines

===============================================================================
*/


/*
================
idGameEdit::AF_SpawnEntity
================
*/
bool idGameEdit::AF_SpawnEntity( const char *fileName ) {
	idDict args;
	idPlayer *player;
	idAFEntity_Generic *ent;
	const idDeclAF *af;
	idVec3 org;
	float yaw;

	player = gameLocal.GetLocalPlayer();
	if ( !player || !gameLocal.CheatsOk( false ) ) {
		return false;
	}

	af = static_cast<const idDeclAF *>( declManager->FindType( DECL_AF, fileName ) );
	if ( !af ) {
		return false;
	}

	yaw = player->viewAngles.yaw;
	args.Set( "angle", va( "%f", yaw + 180 ) );
	org = player->GetPhysics()->GetOrigin() + idAngles( 0, yaw, 0 ).ToForward() * 80 + idVec3( 0, 0, 1 );
	args.Set( "origin", org.ToString() );
	args.Set( "spawnclass", "idAFEntity_Generic" );
	if ( af->model[0] ) {
		args.Set( "model", af->model.c_str() );
	} else {
		args.Set( "model", fileName );
	}
	if ( af->skin[0] ) {
		args.Set( "skin", af->skin.c_str() );
	}
	args.Set( "articulatedFigure", fileName );
	args.Set( "nodrop", "1" );
	ent = static_cast<idAFEntity_Generic *>(gameLocal.SpawnEntityType( idAFEntity_Generic::Type, &args));

	// always update this entity
	ent->BecomeActive( TH_THINK );
	ent->KeepRunningPhysics();
	ent->fl.forcePhysicsUpdate = true;

	player->dragEntity.SetSelected( ent );

	return true;
}

/*
================
idGameEdit::AF_UpdateEntities
================
*/
void idGameEdit::AF_UpdateEntities( const char *fileName ) {
	idEntity *ent;
	idAFEntity_Base *af;
	idStr name;

	name = fileName;
	name.StripFileExtension();

	// reload any idAFEntity_Generic which uses the given articulated figure file
	for( ent = gameLocal.spawnedEntities.Next(); ent != NULL; ent = ent->spawnNode.Next() ) {
		if ( ent->IsType( idAFEntity_Base::Type ) ) {
			af = static_cast<idAFEntity_Base *>(ent);
			if ( name.Icmp( af->GetAFName() ) == 0 ) {
				af->LoadAF();
				af->GetAFPhysics()->PutToRest();
			}
		}
	}
}

/*
================
idGameEdit::AF_UndoChanges
================
*/
void idGameEdit::AF_UndoChanges( void ) {
	int i, c;
	idEntity *ent;
	idAFEntity_Base *af;
	idDeclAF *decl;

	c = declManager->GetNumDecls( DECL_AF );
	for ( i = 0; i < c; i++ ) {
		decl = static_cast<idDeclAF *>( const_cast<idDecl *>( declManager->DeclByIndex( DECL_AF, i, false ) ) );
		if ( !decl->modified ) {
			continue;
		}

		decl->Invalidate();
		declManager->FindType( DECL_AF, decl->GetName() );

		// reload all AF entities using the file
		for( ent = gameLocal.spawnedEntities.Next(); ent != NULL; ent = ent->spawnNode.Next() ) {
			if ( ent->IsType( idAFEntity_Base::Type ) ) {
				af = static_cast<idAFEntity_Base *>(ent);
				if ( idStr::Icmp( decl->GetName(), af->GetAFName() ) == 0 ) {
					af->LoadAF();
				}
			}
		}
	}
}

/*
================
GetJointTransform
================
*/
typedef struct {
	renderEntity_t *ent;
	const idMD5Joint *joints;
} jointTransformData_t;

static bool GetJointTransform( void *model, const idJointMat *frame, const char *jointName, idVec3 &origin, idMat3 &axis ) {
	int i;
	jointTransformData_t *data = reinterpret_cast<jointTransformData_t *>(model);

	for ( i = 0; i < data->ent->numJoints; i++ ) {
		if ( data->joints[i].name.Icmp( jointName ) == 0 ) {
			break;
		}
	}
	if ( i >= data->ent->numJoints ) {
		return false;
	}
	origin = frame[i].ToVec3();
	axis = frame[i].ToMat3();
	return true;
}

/*
================
GetArgString
================
*/
static const char *GetArgString( const idDict &args, const idDict *defArgs, const char *key ) {
	const char *s;

	s = args.GetString( key );
	if ( !s[0] && defArgs ) {
		s = defArgs->GetString( key );
	}
	return s;
}

/*
================
idGameEdit::AF_CreateMesh
================
*/
idRenderModel *idGameEdit::AF_CreateMesh( const idDict &args, idVec3 &meshOrigin, idMat3 &meshAxis, bool &poseIsSet ) {
	int i, jointNum;
	const idDeclAF *af;
	const idDeclAF_Body *fb;
	renderEntity_t ent;
	idVec3 origin, *bodyOrigin, *newBodyOrigin, *modifiedOrigin;
	idMat3 axis, *bodyAxis, *newBodyAxis, *modifiedAxis;
	declAFJointMod_t *jointMod;
	idAngles angles;
	const idDict *defArgs;
	const idKeyValue *arg;
	idStr name;
	jointTransformData_t data;
	const char *classname, *afName, *modelName;
	idRenderModel *md5;
	const idDeclModelDef *modelDef;
	const idMD5Anim *MD5anim;
	const idMD5Joint *MD5joint;
	const idMD5Joint *MD5joints;
	int numMD5joints;
	idJointMat *originalJoints;
	int parentNum;

	poseIsSet = false;
	meshOrigin.Zero();
	meshAxis.Identity();

	classname = args.GetString( "classname" );
	defArgs = gameLocal.FindEntityDefDict( classname );

	// get the articulated figure
	afName = GetArgString( args, defArgs, "articulatedFigure" );
	af = static_cast<const idDeclAF *>( declManager->FindType( DECL_AF, afName ) );
	if ( !af ) {
		return NULL;
	}

	// get the md5 model
	modelName = GetArgString( args, defArgs, "model" );
	modelDef = static_cast< const idDeclModelDef *>( declManager->FindType( DECL_MODELDEF, modelName, false ) );
	if ( !modelDef ) {
		return NULL;
	}

	// make sure model hasn't been purged
	if ( modelDef->ModelHandle() && !modelDef->ModelHandle()->IsLoaded() ) {
		modelDef->ModelHandle()->LoadModel();
	}

	// get the md5
	md5 = modelDef->ModelHandle();
	if ( !md5 || md5->IsDefaultModel() ) {
		return NULL;
	}

	// get the articulated figure pose anim
	int animNum = modelDef->GetAnim( "af_pose" );
	if ( !animNum ) {
		return NULL;
	}
	const idAnim *anim = modelDef->GetAnim( animNum );
	if ( !anim ) {
		return NULL;
	}
	MD5anim = anim->MD5Anim( 0 );
	MD5joints = md5->GetJoints();
	numMD5joints = md5->NumJoints();

	// setup a render entity
	memset( &ent, 0, sizeof( ent ) );
	ent.customSkin = modelDef->GetSkin();
	ent.bounds.Clear();
	ent.numJoints = numMD5joints;
	ent.joints = ( idJointMat * )_alloca16( ent.numJoints * sizeof( *ent.joints ) );

	// create animation from of the af_pose
	ANIM_CreateAnimFrame( md5, MD5anim, ent.numJoints, ent.joints, 1, modelDef->GetVisualOffset(), false );

	// buffers to store the initial origin and axis for each body
	bodyOrigin = (idVec3 *) _alloca16( af->bodies.Num() * sizeof( idVec3 ) );
	bodyAxis = (idMat3 *) _alloca16( af->bodies.Num() * sizeof( idMat3 ) );
	newBodyOrigin = (idVec3 *) _alloca16( af->bodies.Num() * sizeof( idVec3 ) );
	newBodyAxis = (idMat3 *) _alloca16( af->bodies.Num() * sizeof( idMat3 ) );

	// finish the AF positions
	data.ent = &ent;
	data.joints = MD5joints;
	af->Finish( GetJointTransform, ent.joints, &data );

	// get the initial origin and axis for each AF body
	for ( i = 0; i < af->bodies.Num(); i++ ) {
		fb = af->bodies[i];

		if ( fb->modelType == TRM_BONE ) {
			// axis of bone trace model
			axis[2] = fb->v2.ToVec3() - fb->v1.ToVec3();
			axis[2].Normalize();
			axis[2].NormalVectors( axis[0], axis[1] );
			axis[1] = -axis[1];
		} else {
			axis = fb->angles.ToMat3();
		}

		newBodyOrigin[i] = bodyOrigin[i] = fb->origin.ToVec3();
		newBodyAxis[i] = bodyAxis[i] = axis;
	}

	// get any new body transforms stored in the key/value pairs
	for ( arg = args.MatchPrefix( "body ", NULL ); arg; arg = args.MatchPrefix( "body ", arg ) ) {
		name = arg->GetKey();
		name.Strip( "body " );
		for ( i = 0; i < af->bodies.Num(); i++ ) {
			fb = af->bodies[i];
			if ( fb->name.Icmp( name ) == 0 ) {
				break;
			}
		}
		if ( i >= af->bodies.Num() ) {
			continue;
		}
		sscanf( arg->GetValue(), "%f %f %f %f %f %f", &origin.x, &origin.y, &origin.z, &angles.pitch, &angles.yaw, &angles.roll );

		if ( fb->jointName.Icmp( "origin" ) == 0 ) {
			meshAxis = bodyAxis[i].Transpose() * angles.ToMat3();
			meshOrigin = origin - bodyOrigin[i] * meshAxis;
			poseIsSet = true;
		} else {
			newBodyOrigin[i] = origin;
			newBodyAxis[i] = angles.ToMat3();
		}
	}

	// save the original joints
	originalJoints = ( idJointMat * )_alloca16( numMD5joints * sizeof( originalJoints[0] ) );
	memcpy( originalJoints, ent.joints, numMD5joints * sizeof( originalJoints[0] ) );

	// buffer to store the joint mods
	jointMod = (declAFJointMod_t *) _alloca16( numMD5joints * sizeof( declAFJointMod_t ) );
	memset( jointMod, -1, numMD5joints * sizeof( declAFJointMod_t ) );
	modifiedOrigin = (idVec3 *) _alloca16( numMD5joints * sizeof( idVec3 ) );
	memset( modifiedOrigin, 0, numMD5joints * sizeof( idVec3 ) );
	modifiedAxis = (idMat3 *) _alloca16( numMD5joints * sizeof( idMat3 ) );
	memset( modifiedAxis, 0, numMD5joints * sizeof( idMat3 ) );

	// get all the joint modifications
	for ( i = 0; i < af->bodies.Num(); i++ ) {
		fb = af->bodies[i];

		if ( fb->jointName.Icmp( "origin" ) == 0 ) {
			continue;
		}

		for ( jointNum = 0; jointNum < numMD5joints; jointNum++ ) {
			if ( MD5joints[jointNum].name.Icmp( fb->jointName ) == 0 ) {
				break;
			}
		}

		if ( jointNum >= 0 && jointNum < ent.numJoints ) {
			jointMod[ jointNum ] = fb->jointMod;
			modifiedAxis[ jointNum ] = ( bodyAxis[i] * originalJoints[jointNum].ToMat3().Transpose() ).Transpose() * ( newBodyAxis[i] * meshAxis.Transpose() );
			// FIXME: calculate correct modifiedOrigin
			modifiedOrigin[ jointNum ] = originalJoints[ jointNum ].ToVec3();
		}
	}

	// apply joint modifications to the skeleton
	MD5joint = MD5joints + 1;
	for( i = 1; i < numMD5joints; i++, MD5joint++ ) {

		parentNum = MD5joint->parent - MD5joints;
		idMat3 parentAxis = originalJoints[ parentNum ].ToMat3();
		idMat3 localm = originalJoints[i].ToMat3() * parentAxis.Transpose();
		idVec3 localt = ( originalJoints[i].ToVec3() - originalJoints[ parentNum ].ToVec3() ) * parentAxis.Transpose();

		switch( jointMod[i] ) {
			case DECLAF_JOINTMOD_ORIGIN: {
				ent.joints[ i ].SetRotation( localm * ent.joints[ parentNum ].ToMat3() );
				ent.joints[ i ].SetTranslation( modifiedOrigin[ i ] );
				break;
			}
			case DECLAF_JOINTMOD_AXIS: {
				ent.joints[ i ].SetRotation( modifiedAxis[ i ] );
				ent.joints[ i ].SetTranslation( ent.joints[ parentNum ].ToVec3() + localt * ent.joints[ parentNum ].ToMat3() );
				break;
			}
			case DECLAF_JOINTMOD_BOTH: {
				ent.joints[ i ].SetRotation( modifiedAxis[ i ] );
				ent.joints[ i ].SetTranslation( modifiedOrigin[ i ] );
				break;
			}
			default: {
				ent.joints[ i ].SetRotation( localm * ent.joints[ parentNum ].ToMat3() );
				ent.joints[ i ].SetTranslation( ent.joints[ parentNum ].ToVec3() + localt * ent.joints[ parentNum ].ToMat3() );
				break;
			}
		}
	}

	// instantiate a mesh using the joint information from the render entity
	return md5->InstantiateDynamicModel( &ent, NULL, NULL );
}

/*
===============================================================================
idHarvestable
===============================================================================
*/

const idEventDef EV_Harvest_SpawnHarvestTrigger( "<spawnHarvestTrigger>", NULL );

CLASS_DECLARATION( idEntity, idHarvestable )
EVENT( EV_Harvest_SpawnHarvestTrigger,	idHarvestable::Event_SpawnHarvestTrigger )
EVENT( EV_Touch,						idHarvestable::Event_Touch )
END_CLASS

idHarvestable::idHarvestable() {
	trigger = NULL;
	parentEnt = NULL;
}

idHarvestable::~idHarvestable() {
	if ( trigger ) {
		delete trigger;
		trigger = NULL;
	}
}

void idHarvestable::Spawn() {

	startTime = 0;

	spawnArgs.GetFloat( "triggersize", "120", triggersize );
	spawnArgs.GetFloat( "give_delay", "3", giveDelay);
	giveDelay *= 1000;
	given = false;

	removeDelay = spawnArgs.GetFloat( "remove_delay") * 1000.0f;

	fxFollowPlayer = spawnArgs.GetBool("fx_follow_player", "1");
	fxOrient = spawnArgs.GetString("fx_orient");


}

void idHarvestable::Init(idEntity* parent) {

	assert(parent);

	parentEnt = parent;

	GetPhysics()->SetOrigin( parent->GetPhysics()->GetOrigin() );
	this->Bind(parent, true);

	//Set the skin of the entity to the harvest skin
	idStr skin = parent->spawnArgs.GetString("skin_harvest", "");
	if(skin.Length()) {
		parent->SetSkin(declManager->FindSkin(skin.c_str()));
	}

	idEntity* head = NULL;
	if(parent->IsType(idActor::Type)) {
		idActor* withHead = (idActor*)parent;
		head = withHead->GetHeadEntity();
	}
	if(parent->IsType(idAFEntity_WithAttachedHead::Type)) {
		idAFEntity_WithAttachedHead* withHead = (idAFEntity_WithAttachedHead*)parent;
		head = withHead->head.GetEntity();
	}
	if(head) {
		idStr headskin = parent->spawnArgs.GetString("skin_harvest_head", "");
		if(headskin.Length()) {
			head->SetSkin(declManager->FindSkin(headskin.c_str()));
		}
	}

	idStr sound = parent->spawnArgs.GetString("harvest_sound");
	if(sound.Length() > 0) {
		 parent->StartSound( sound.c_str(), SND_CHANNEL_ANY, 0, false, NULL);
	}


	PostEventMS( &EV_Harvest_SpawnHarvestTrigger, 0 );
}

void idHarvestable::Save( idSaveGame *savefile ) const {
	savefile->WriteFloat( triggersize );
	savefile->WriteClipModel( trigger );
	savefile->WriteFloat( giveDelay );
	savefile->WriteFloat( removeDelay );
	savefile->WriteBool( given );

	player.Save( savefile );
	savefile->WriteInt( startTime );

	savefile->WriteBool( fxFollowPlayer );
	fx.Save( savefile );
	savefile->WriteString( fxOrient );

	parentEnt.Save(savefile);
}

void idHarvestable::Restore( idRestoreGame *savefile ) {
	savefile->ReadFloat( triggersize );
	savefile->ReadClipModel( trigger );
	savefile->ReadFloat( giveDelay );
	savefile->ReadFloat( removeDelay );
	savefile->ReadBool( given );

	player.Restore( savefile );
	savefile->ReadInt( startTime );

	savefile->ReadBool( fxFollowPlayer );
	fx.Restore( savefile );
	savefile->ReadString( fxOrient );

	parentEnt.Restore(savefile);
}

void idHarvestable::SetParent(idEntity* parent) {
	parentEnt = parent;
}

void idHarvestable::Think() {

	idEntity* parent = parentEnt.GetEntity();
	if(!parent) {
		return;
	}

	//Update the orientation of the box
	if(trigger && parent && !parent->GetPhysics()->IsAtRest()) {
		trigger->Link( gameLocal.clip, this, 0, parent->GetPhysics()->GetOrigin(), parent->GetPhysics()->GetAxis());
	}

	if(startTime && gameLocal.slow.time - startTime > giveDelay && ! given) {
		idPlayer *thePlayer = player.GetEntity();

		thePlayer->Give(spawnArgs.GetString("give_item"), spawnArgs.GetString("give_value"));
		thePlayer->harvest_lock = false;
		given = true;
	}

	if(startTime && gameLocal.slow.time - startTime > removeDelay) {
		parent->PostEventMS( &EV_Remove, 0 );
		PostEventMS( &EV_Remove, 0 );
	}

	if(fxFollowPlayer) {
		idEntityFx* fxEnt = fx.GetEntity();

		if(fxEnt) {
			idMat3 orientAxisLocal;
			if(GetFxOrientationAxis(orientAxisLocal)) {
				//gameRenderWorld->DebugAxis(fxEnt->GetPhysics()->GetOrigin(), orientAxisLocal);
				fxEnt->GetPhysics()->SetAxis(orientAxisLocal);
			}
		}
	}
}

/*
================
idAFEntity_Harvest::Gib
Called when the parent object has been gibbed.
================
*/
void idHarvestable::Gib() {
	//Stop any looping sound that was playing
	idEntity* parent = parentEnt.GetEntity();
	if(parent) {
		idStr sound = parent->spawnArgs.GetString("harvest_sound");
		if(sound.Length() > 0) {
			parent->StopSound(SND_CHANNEL_ANY, false);
		}
	}
}

/*
================
idAFEntity_Harvest::BeginBurn
================
*/
void idHarvestable::BeginBurn() {

	idEntity* parent = parentEnt.GetEntity();
	if(!parent) {
		return;
	}

	if(!spawnArgs.GetBool("burn")) {
		return;
	}


	//Switch Skins if the parent would like us to.
	idStr skin = parent->spawnArgs.GetString("skin_harvest_burn", "");
	if(skin.Length()) {
		parent->SetSkin(declManager->FindSkin(skin.c_str()));
	}
	parent->GetRenderEntity()->noShadow = true;
	parent->SetShaderParm( SHADERPARM_TIME_OF_DEATH, gameLocal.slow.time * 0.001f );

	idEntity* head = NULL;
	if(parent->IsType(idActor::Type)) {
		idActor* withHead = (idActor*)parent;
		head = withHead->GetHeadEntity();
	}
	if(parent->IsType(idAFEntity_WithAttachedHead::Type)) {
		idAFEntity_WithAttachedHead* withHead = (idAFEntity_WithAttachedHead*)parent;
		head = withHead->head.GetEntity();
	}
	if(head) {
		idStr headskin = parent->spawnArgs.GetString("skin_harvest_burn_head", "");
		if(headskin.Length()) {
			head->SetSkin(declManager->FindSkin(headskin.c_str()));
		}

		head->GetRenderEntity()->noShadow = true;
		head->SetShaderParm( SHADERPARM_TIME_OF_DEATH, gameLocal.slow.time * 0.001f );
	}



}

/*
================
idAFEntity_Harvest::BeginFX
================
*/
void idHarvestable::BeginFX() {
	if(strlen(spawnArgs.GetString("fx")) <= 0) {
		return;
	}

	idMat3* orientAxis = NULL;
	idMat3 orientAxisLocal;

	if(GetFxOrientationAxis(orientAxisLocal)) {
		orientAxis = &orientAxisLocal;
	}
	fx = idEntityFx::StartFx( spawnArgs.GetString("fx"), NULL, orientAxis, this, spawnArgs.GetBool("fx_bind") );
}

/*
================
idAFEntity_Harvest::CalcTriggerBounds
================
*/
void idHarvestable::CalcTriggerBounds( float size, idBounds &bounds ) {

	idEntity* parent = parentEnt.GetEntity();
	if(!parent) {
		return;
	}

	//Simple trigger bounds is the absolute bounds of the AF plus a defined size
	bounds = parent->GetPhysics()->GetAbsBounds();
	bounds.ExpandSelf(size);
	bounds[0] -= parent->GetPhysics()->GetOrigin();
	bounds[1] -= parent->GetPhysics()->GetOrigin();
}

bool idHarvestable::GetFxOrientationAxis(idMat3& mat) {

	idEntity* parent = parentEnt.GetEntity();
	if(!parent) {
		return false;
	}

	idPlayer *thePlayer = player.GetEntity();

	if(!fxOrient.Icmp("up")) {
		//Orient up
		idVec3 grav = parent->GetPhysics()->GetGravityNormal()*-1;
		idVec3 left, up;

		grav.OrthogonalBasis(left, up);
		idMat3 temp(left.x, left.y, left.z, up.x, up.y, up.z, grav.x, grav.y, grav.z);
		mat = temp;

		return true;

	} else if(!fxOrient.Icmp("weapon")) {
		//Orient the fx towards the muzzle of the weapon
		jointHandle_t	joint;
		idVec3	joint_origin;
		idMat3	joint_axis;

		joint = thePlayer->weapon.GetEntity()->GetAnimator()->GetJointHandle( spawnArgs.GetString("fx_weapon_joint") );
		if ( joint != INVALID_JOINT ) {
			thePlayer->weapon.GetEntity()->GetJointWorldTransform( joint, gameLocal.slow.time, joint_origin, joint_axis );
		} else {
			joint_origin = thePlayer->GetPhysics()->GetOrigin();
		}

		idVec3 toPlayer = joint_origin-parent->GetPhysics()->GetOrigin();
		toPlayer.NormalizeFast();

		idVec3 left, up;
		toPlayer.OrthogonalBasis(left, up);
		idMat3 temp(left.x, left.y, left.z, up.x, up.y, up.z, toPlayer.x, toPlayer.y, toPlayer.z);
		mat = temp;

		return true;

	} else if(!fxOrient.Icmp("player")) {
		//Orient the fx towards the eye of the player
		idVec3 eye = thePlayer->GetEyePosition();
		idVec3 toPlayer = eye-parent->GetPhysics()->GetOrigin();

		toPlayer.Normalize();

		idVec3 left, up;
		up.Set(0, 1, 0);
		left = toPlayer.Cross(up);
		up = left.Cross(toPlayer);


		//common->Printf("%.2f %.2f %.2f - %.2f %.2f %.2f - %.2f %.2f %.2f\n", toPlayer.x, toPlayer.y, toPlayer.z, left.x, left.y, left.z, up.x, up.y, up.z );

		idMat3 temp(left.x, left.y, left.z, up.x, up.y, up.z, toPlayer.x, toPlayer.y, toPlayer.z);

		mat = temp;

		return true;
	}

	//Returning false indicates that the orientation is not used;
	return false;
}

/*
================
idAFEntity_Harvest::Event_SpawnHarvestTrigger
================
*/
void idHarvestable::Event_SpawnHarvestTrigger( void ) {
	idBounds		bounds;

	idEntity* parent = parentEnt.GetEntity();
	if(!parent) {
		return;
	}

	CalcTriggerBounds( triggersize, bounds );

	// create a trigger clip model
	trigger = new idClipModel( idTraceModel( bounds ) );
	trigger->Link( gameLocal.clip, this, 255, parent->GetPhysics()->GetOrigin(), mat3_identity);
	trigger->SetContents( CONTENTS_TRIGGER );

	startTime = 0;
}

/*
================
idAFEntity_Harvest::Event_Touch
================
*/
void idHarvestable::Event_Touch( idEntity *other, trace_t *trace ) {

	idEntity* parent = parentEnt.GetEntity();
	if(!parent) {
		return;
	}
	if(parent->IsType(idAFEntity_Gibbable::Type)) {
		idAFEntity_Gibbable* gibParent = (idAFEntity_Gibbable*)parent;
		if(gibParent->IsGibbed())
			return;
	}


	if(!startTime && other && other->IsType(idPlayer::Type)) {
		idPlayer *thePlayer = static_cast<idPlayer *>(other);

		if(thePlayer->harvest_lock) {
			//Don't harvest if the player is in mid harvest
			return;
		}

		player = thePlayer;

		bool okToGive = true;
		idStr requiredWeapons = spawnArgs.GetString("required_weapons");

		if(requiredWeapons.Length() > 0) {
			idStr playerWeap = thePlayer->GetCurrentWeapon();
			if(playerWeap.Length() == 0 || requiredWeapons.Find(playerWeap, false) == -1) {
				okToGive = false;
			}
		}

		if(okToGive) {
			if(thePlayer->CanGive(spawnArgs.GetString("give_item"), spawnArgs.GetString("give_value"))) {

				startTime = gameLocal.slow.time;

				//Lock the player from harvesting to prevent multiple harvests when only one is needed
				thePlayer->harvest_lock = true;

				idWeapon* weap = (idWeapon*)thePlayer->weapon.GetEntity();
				if(weap) {
					//weap->PostEventMS(&EV_Weapon_State, 0, "Charge", 8);
					weap->ProcessEvent(&EV_Weapon_State, "Charge", 8);
				}

				BeginBurn();
				BeginFX();

				//Stop any looping sound that was playing
				idStr sound = parent->spawnArgs.GetString("harvest_sound");
				if(sound.Length() > 0) {
					parent->StopSound(SND_CHANNEL_ANY, false);
				}

				//Make the parent object non-solid
				parent->GetPhysics()->SetContents( 0 );
				parent->GetPhysics()->GetClipModel()->Unlink();

				//Turn of the trigger so it doesn't process twice
				trigger->SetContents( 0 );
			}
		}
	}
}


/*
===============================================================================

idAFEntity_Harvest

===============================================================================
*/

const idEventDef EV_Harvest_SpawnHarvestEntity( "<spawnHarvestEntity>", NULL );

CLASS_DECLARATION( idAFEntity_WithAttachedHead, idAFEntity_Harvest )
EVENT( EV_Harvest_SpawnHarvestEntity,	idAFEntity_Harvest::Event_SpawnHarvestEntity )
END_CLASS

/*
================
idAFEntity_Harvest::idAFEntity_Harvest
================
*/
idAFEntity_Harvest::idAFEntity_Harvest() {
	harvestEnt = NULL;
}

/*
================
idAFEntity_Harvest::~idAFEntity_Harvest
================
*/
idAFEntity_Harvest::~idAFEntity_Harvest() {

	if ( harvestEnt.GetEntity() ) {
		harvestEnt.GetEntity()->PostEventMS( &EV_Remove, 0 );
	}

}

/*
================
idAFEntity_Harvest::Save
================
*/
void idAFEntity_Harvest::Save( idSaveGame *savefile ) const {
	harvestEnt.Save(savefile);
}

/*
================
idAFEntity_Harvest::Restore
================
*/
void idAFEntity_Harvest::Restore( idRestoreGame *savefile ) {
	harvestEnt.Restore(savefile);
	//if(harvestEnt.GetEntity()) {
	//	harvestEnt.GetEntity()->SetParent(this);
	//}
}

/*
================
idAFEntity_Harvest::Spawn
================
*/
void idAFEntity_Harvest::Spawn( void ) {

	PostEventMS( &EV_Harvest_SpawnHarvestEntity, 0 );
}

/*
================
idAFEntity_Harvest::Think
================
*/
void idAFEntity_Harvest::Think( void ) {

	idAFEntity_WithAttachedHead::Think();

}

void idAFEntity_Harvest::Event_SpawnHarvestEntity( void ) {

	const idDict *harvestDef = gameLocal.FindEntityDefDict( spawnArgs.GetString("def_harvest_type"), false );
	if ( harvestDef ) {
		idEntity *temp;
		gameLocal.SpawnEntityDef( *harvestDef, &temp, false );
		harvestEnt = static_cast<idHarvestable *>(temp);
	}

	if(harvestEnt.GetEntity()) {
		//Let the harvest entity set itself up
		harvestEnt.GetEntity()->Init(this);
		harvestEnt.GetEntity()->BecomeActive( TH_THINK );
	}
}

void idAFEntity_Harvest::Gib( const idVec3 &dir, const char *damageDefName ) {
	if(harvestEnt.GetEntity()) {
		//Let the harvest ent know that we gibbed
		harvestEnt.GetEntity()->Gib();
	}
	idAFEntity_WithAttachedHead::Gib(dir, damageDefName);
}

/*
===============================================================================

	Quake 4's vehicles

===============================================================================
*/

// the same events as others respond to
const idEventDef EV_Vehicle_Lock( "lock", "d" );
const idEventDef EV_Vehicle_IsLocked( "isLocked", NULL, 'f' );
const idEventDef EV_Vehicle_EnableWeapon( "enableWeapon" );
const idEventDef EV_Vehicle_DisableWeapon( "disableWeapon" );
const idEventDef EV_Vehicle_EnableMovement( "enableMovement" );
const idEventDef EV_Vehicle_DisableMovement( "disableMovement" );
const idEventDef EV_Vehicle_ScriptedAnim( "scriptedAnim", "sfff" );
const idEventDef EV_Vehicle_ScriptedDone( "scriptedDone", NULL, 'd' );
const idEventDef EV_Vehicle_SetHealth( "setHealth", "f" );
const idEventDef EV_Vehicle_SetEnemy( "setEnemy", "E" );
const idEventDef EV_Vehicle_LookAt( "lookAt_q4", "E" );

const idEventDef EV_Quake4EnterVehicle( "enterVehicle", "E" );
const idEventDef EV_Quake4ExitVehicle( "exitVehicle", "f" );
const idEventDef EV_Quake4FireWeapon( "fireWeapon", "ff" );
const idEventDef EV_Quake4DriverStart( "<quake4DriverStart>", NULL );

const int	QUAKE4_VEHICLE_MASK		= CONTENTS_SOLID | CONTENTS_PLAYERCLIP | CONTENTS_VEHICLECLIP | CONTENTS_BODY;
const float	QUAKE4_VEHICLE_SIGHT	= 8192.0f;

CLASS_DECLARATION( idAnimatedEntity, idQuake4Vehicle )
	EVENT( EV_Vehicle_Lock,				idQuake4Vehicle::Event_Lock )
	EVENT( EV_Vehicle_IsLocked,			idQuake4Vehicle::Event_IsLocked )
	EVENT( EV_Vehicle_EnableWeapon,		idQuake4Vehicle::Event_EnableWeapon )
	EVENT( EV_Vehicle_DisableWeapon,		idQuake4Vehicle::Event_DisableWeapon )
	EVENT( EV_Vehicle_EnableMovement,		idQuake4Vehicle::Event_EnableMovement )
	EVENT( EV_Vehicle_DisableMovement,	idQuake4Vehicle::Event_DisableMovement )
	EVENT( EV_Vehicle_ScriptedAnim,				idQuake4Vehicle::Event_ScriptedAnim )
	EVENT( EV_Vehicle_ScriptedDone,				idQuake4Vehicle::Event_ScriptedDone )
	EVENT( EV_Vehicle_SetHealth,			idQuake4Vehicle::Event_SetHealth )
END_CLASS

idQuake4Vehicle::idQuake4Vehicle() {
	kind = VEHICLE_STATIC;
	combatModel = NULL;
	hud = NULL;
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		quake4VehicleSeat_t &seat = seats[ i ];
		seat.def = seat.yawDef = seat.pitchDef = seat.scripts = seat.lampDef = NULL;
		seat.eyeJoint = seat.driverJoint = seat.yawJoint = seat.pitchJoint = seat.lampJoint = INVALID_JOINT;
		seat.entered.Zero();
		seat.aim.Zero();
		seat.base.Identity();
		seat.yaw = seat.pitch = seat.yawBefore = seat.pitchBefore = 0.0f;
		seat.numGuns = seat.gun = 0;
		seat.pressed = 0;
	}
	locked = noWeapons = noMovement = powered = false;
	leaveTime = 0;
	steppedFrame = -1;
	drawTime = -1;
	crushTime = crashTime = 0;
	hitFrame = -1;
	hitDef = NULL;
	memset( &hull, 0, sizeof( hull ) );
	memset( &hullState, 0, sizeof( hullState ) );
	memset( &walkState, 0, sizeof( walkState ) );
	memset( &hover, 0, sizeof( hover ) );
	numPads = 0;
	padHeight = 0.0f;
	turnRate = 0.0f;
	hullYaw = 0.0f;
	hoverBounce = 0.0f;
	turning = 0.0f;
	scriptedAnim = 0;
	scriptedIdle = false;
	railPlace = railSpeed = 0.0f;
}

idQuake4Vehicle::~idQuake4Vehicle() {
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		if ( seats[ i ].rider.GetEntity() ) {
			Leave( seats[ i ].rider.GetEntity(), NULL, true );
		}
	}
	if ( gameLocal.quake4Effects ) {
		SetPowered( false );
	}
	delete combatModel;
	combatModel = NULL;
}

/*
================
What the definitions say. A savegame does not have it: it is read again.
================
*/
void idQuake4Vehicle::LoadGun( quake4VehicleGun_t &gun, const idDict *def ) {
	const idDict *shot = gameLocal.FindEntityDefDict( def->GetString( "def_projectile", def->GetString( "def_hitscan" ) ), false );

	gun.def = def;
	gun.works.gun_delay = SEC2MS( def->GetFloat( "firedelay", "0.1" ) );
	gun.works.gun_loads = def->GetInt( "ammopercharge" );
	gun.works.gun_charge_time = SEC2MS( def->GetFloat( "chargetime" ) );
	gun.works.gun_barrels = 0;
	for ( int i = 0; i < QUAKE4_VEHICLE_BARRELS; i++ ) {
		const jointHandle_t joint = animator.GetJointHandle( def->GetString( i ? va( "joint%d", i + 1 ) : "joint" ) );
		if ( joint != INVALID_JOINT ) {
			gun.barrels[ gun.works.gun_barrels++ ] = joint;
		}
	}
	gun.projectile.Clear();
	if ( shot ) {
		gun.projectile = *shot;
		if ( !shot->GetString( "spawnclass" )[ 0 ] || !idStr::Icmp( shot->GetString( "spawnclass" ), "rvHitScan" ) ) {
			idProjectile::MakeHitscan( gun.projectile );
		}
	}
}

void idQuake4Vehicle::LoadSeat( quake4VehicleSeat_t &seat, const idDict *def ) {
	seat.def = def;
	seat.eyeJoint = animator.GetJointHandle( def->GetString( "eyeJoint", spawnArgs.GetString( "joint_eyeOffset" ) ) );
	seat.driverJoint = animator.GetJointHandle( def->GetString( "driverJoint" ) );
	seat.numGuns = 0;

	// it looks that far from the way the eye's joint lies in the model
	idAngles base = def->GetAngles( "angles_offset" );
	const int anim = animator.GetAnim( spawnArgs.GetString( "anim", "idle" ) );
	idVec3 offset;
	idMat3 axis;
	if ( anim && seat.eyeJoint != INVALID_JOINT && def->FindKey( "angles_offset" )
			&& GetJointTransformForAnim( seat.eyeJoint, anim, 0, offset, axis ) && idMath::Fabs( axis[ 0 ].z ) < 0.5f ) {
		base.yaw += axis[ 0 ].ToYaw();
	}
	seat.base = base.ToMat3();

	for ( const idKeyValue *kv = def->MatchPrefix( "def_part" ); kv; kv = def->MatchPrefix( "def_part", kv ) ) {
		const idDict *part = gameLocal.FindEntityDefDict( kv->GetValue(), false );
		if ( !part ) {
			continue;
		}
		const char *what = part->GetString( "spawnclass" );
		const jointHandle_t joint = animator.GetJointHandle( part->GetString( "joint" ) );

		if ( !idStr::Icmp( what, "rvVehicleTurret" ) ) {
			// which way it turns: its limits say so, or else the key of the way
			const bool pitches = part->FindKey( "minpitch" ) || ( part->FindKey( "pitch" ) && !part->FindKey( "yaw" ) );
			if ( joint == INVALID_JOINT || !idStr::Icmp( part->GetString( "joint" ), "origin" ) ) {
				continue;		// the hull's own way
			}
			if ( pitches ) {
				seat.pitchDef = part;
				seat.pitchJoint = joint;
			} else {
				seat.yawDef = part;
				seat.yawJoint = joint;
			}
		} else if ( !idStr::Icmp( what, "rvVehicleWeapon" ) ) {
			if ( seat.numGuns < QUAKE4_VEHICLE_GUNS ) {
				LoadGun( seat.guns[ seat.numGuns++ ], part );
			}
		} else if ( !idStr::Icmp( what, "rvVehicleLight" ) ) {
			seat.lampDef = part;
			seat.lampJoint = joint;
		} else if ( !idStr::Icmp( what, "rvVehicleHoverpad" ) ) {
			if ( numPads < QUAKE4_VEHICLE_PADS ) {
				pads[ numPads++ ] = part->GetVector( "offset" );
				padHeight = part->GetFloat( "height", "16" );
			}
		} else if ( !idStr::Icmp( what, "rvVehicleUserAnimated" ) ) {
			seat.scripts = part;
		}
	}
}

void idQuake4Vehicle::LoadDefs( void ) {
	const idKeyValue *kv = NULL;
	const idDict *defs[ QUAKE4_VEHICLE_SEATS ] = { NULL, NULL };
	int num = 0;

	numPads = 0;
	// the driver's first, whatever the order
	defs[ 0 ] = gameLocal.FindEntityDefDict( spawnArgs.GetString( "def_position_driver" ), false );
	num = defs[ 0 ] ? 1 : 0;
	while ( ( kv = spawnArgs.MatchPrefix( "def_position", kv ) ) != NULL ) {
		if ( num < QUAKE4_VEHICLE_SEATS && kv->GetKey().Icmp( "def_position_driver" ) ) {
			defs[ num ] = gameLocal.FindEntityDefDict( kv->GetValue(), false );
			num += defs[ num ] ? 1 : 0;
		}
	}
	for ( int i = 0; i < num; i++ ) {
		LoadSeat( seats[ i ], defs[ i ] );
	}

	hull.hull_max = spawnArgs.GetFloat( "health" );
	hull.hull_rate = spawnArgs.GetFloat( "healthRegenRate" );
	hull.hull_wait = SEC2MS( spawnArgs.GetFloat( "healthRegenDelay" ) );
	hull.shield_max = spawnArgs.GetFloat( "shieldHealth" );
	const float regen = spawnArgs.GetFloat( "shieldRegenTime" );
	hull.shield_rate = regen > 0.0f ? hull.shield_max / regen : 0.0f;
	hull.shield_wait = SEC2MS( spawnArgs.GetFloat( "shieldRegenDelay" ) );

	hover.hover_speed = 620.0f;
	hover.hover_accel = 520.0f;
	hover.hover_turn = 110.0f;
	turnRate = spawnArgs.GetFloat( "turnRate", "120" );
	hoverBounce = spawnArgs.GetFloat( "bouncyness", "0.2" );
}

void idQuake4Vehicle::Spawn( void ) {
	const char *hudName = spawnArgs.GetString( "gui_hud" );

	LoadDefs();
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		quake4VehicleSeat_t &seat = seats[ i ];
		for ( int j = 0; j < seat.numGuns; j++ ) {
			quake4_vehicle_gun_init( &seat.guns[ j ].works, &seat.guns[ j ].state );
		}
		if ( seat.lampDef ) {
			idDict lamp;
			lamp.Set( "mtr_flashlight", seat.lampDef->GetString( "mtr_light" ) );
			lamp.Set( "flashlightColor", seat.lampDef->GetString( "color", "1 1 1" ) );
			lamp.Set( "flashlightRadius", seat.lampDef->GetString( "radius" ) );
			lamp.Set( "flashlightPointLight", seat.lampDef->GetString( "pointLight", "1" ) );
			lamp.Set( "flashlightTarget", seat.lampDef->GetString( "target" ) );
			lamp.Set( "flashlightUp", seat.lampDef->GetString( "up" ) );
			lamp.Set( "flashlightRight", seat.lampDef->GetString( "right" ) );
			seat.lamp.Setup( lamp );
			ShowMeshes( seat.lampDef->GetString( "flaresurface" ), false );
		}
	}
	quake4_vehicle_hull_init( &hull, &hullState );
	health = idMath::FtoiFast( Min( hull.hull_max, 1000000.0f ) );
	fl.takedamage = hull.hull_max > 0.0f && !spawnArgs.GetBool( "noDamage" );
	locked = spawnArgs.GetBool( "locked" );
	hullYaw = GetPhysics()->GetAxis().ToAngles().yaw;

	// a hud the player has as well shows the player's own things
	if ( hudName[ 0 ] && idStr::Icmpn( hudName, "guis/hud", 8 ) ) {
		hud = uiManager->FindGui( hudName, true, false, true );
	}

	if ( !idStr::Icmp( spawnArgs.GetString( "spawnclass" ), "rvVehicleWalker" ) ) {
		kind = VEHICLE_WALKER;
	} else if ( numPads ) {
		kind = VEHICLE_HOVER;
	}

	const int contents = spawnArgs.GetBool( "solid", "1" ) ? CONTENTS_BODY : 0;
	const idVec3 origin = GetPhysics()->GetOrigin();
	const idMat3 axis = GetPhysics()->GetAxis();
	idTraceModel trm;
	idBounds bounds;

	if ( kind != VEHICLE_STATIC ) {
		const idVec3 size = spawnArgs.GetVector( "size", "80 80 80" );
		bounds[ 0 ].Set( size.x * -0.5f, size.y * -0.5f, 0.0f );
		bounds[ 1 ].Set( size.x * 0.5f, size.y * 0.5f, size.z );
		if ( spawnArgs.FindKey( "mins" ) && spawnArgs.FindKey( "maxs" ) ) {
			bounds[ 0 ] = spawnArgs.GetVector( "mins" );
			bounds[ 1 ] = spawnArgs.GetVector( "maxs" );
		}
	}
	if ( kind == VEHICLE_WALKER ) {
		walkPhysics.SetSelf( this );
		walkPhysics.SetClipModel( new idClipModel( idTraceModel( bounds ) ), 0.02f );
		walkPhysics.SetMass( spawnArgs.GetFloat( "mass", "1800" ) );
		walkPhysics.SetMaxStepHeight( spawnArgs.GetFloat( "stepheight", "32" ) );
		walkPhysics.SetContents( contents );
		walkPhysics.SetClipMask( QUAKE4_VEHICLE_MASK );
		walkPhysics.SetGravity( gameLocal.GetGravity() );
		walkPhysics.SetOrigin( origin );
		walkPhysics.SetAxis( mat3_identity );
		SetPhysics( &walkPhysics );
		walkState.walk_state = QUAKE4_WALK_OFFLINE;
	} else if ( kind == VEHICLE_HOVER ) {
		if ( !collisionModelManager->TrmFromModel( spawnArgs.GetString( "clipmodel" ), trm ) ) {
			trm.SetupBox( bounds );
		}
		hoverPhysics.SetSelf( this );
		hoverPhysics.SetClipModel( new idClipModel( trm ), 0.0005f );
		hoverPhysics.SetMass( spawnArgs.GetFloat( "mass", "2500" ) );
		hoverPhysics.SetFriction( 0.05f, 0.6f, 0.1f );
		hoverPhysics.SetBouncyness( spawnArgs.GetFloat( "bouncyness", "0.2" ) );
		hoverPhysics.SetContents( contents );
		hoverPhysics.SetClipMask( QUAKE4_VEHICLE_MASK );
		hoverPhysics.SetGravity( gameLocal.GetGravity() );
		hoverPhysics.SetOrigin( origin );
		hoverPhysics.SetAxis( axis );
		SetPhysics( &hoverPhysics );
	} else {
		GetPhysics()->SetContents( contents ? CONTENTS_SOLID : 0 );
	}

	const char *animName = spawnArgs.GetString( "anim", kind == VEHICLE_WALKER ? "idle_offline" : "idle" );
	if ( animator.GetAnim( animName ) ) {
		if ( spawnArgs.FindKey( "frame" ) ) {
			animator.SetFrame( ANIMCHANNEL_ALL, animator.GetAnim( animName ), spawnArgs.GetInt( "frame" ), gameLocal.time, 0 );
		} else {
			animator.CycleAnim( ANIMCHANNEL_ALL, animator.GetAnim( animName ), gameLocal.time, 0 );
		}
	}
	BecomeActive( TH_THINK | TH_PHYSICS | TH_ANIMATE );
}

/*
================
idQuake4Vehicle::Save
================
*/
void idQuake4Vehicle::Save( idSaveGame *savefile ) const {
	savefile->WriteInt( kind );
	if ( kind == VEHICLE_HOVER ) {
		savefile->WriteStaticObject( hoverPhysics );
	} else if ( kind == VEHICLE_WALKER ) {
		savefile->WriteStaticObject( walkPhysics );
	}
	savefile->WriteUserInterface( hud, true );
	driver.Save( savefile );
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		const quake4VehicleSeat_t &seat = seats[ i ];

		seat.rider.Save( savefile );
		savefile->WriteVec3( seat.entered );
		savefile->WriteFloat( seat.yaw );
		savefile->WriteFloat( seat.pitch );
		savefile->WriteAngles( seat.aim );
		savefile->WriteInt( seat.gun );
		savefile->WriteInt( seat.pressed );
		for ( int j = 0; j < QUAKE4_VEHICLE_GUNS; j++ ) {
			const quake4_vehicle_gun_state_t none = { 0, 0, 0, 0 };
			savefile->Write( j < seat.numGuns ? &seat.guns[ j ].state : &none, sizeof( none ) );
		}
		savefile->WriteBool( seat.lampDef != NULL );
		if ( seat.lampDef ) {
			seat.lamp.Save( savefile );
		}
	}
	savefile->WriteBool( locked );
	savefile->WriteBool( noWeapons );
	savefile->WriteBool( noMovement );
	savefile->WriteBool( powered );
	savefile->WriteInt( leaveTime );
	savefile->WriteInt( crushTime );
	savefile->WriteInt( crashTime );
	savefile->Write( &hullState, sizeof( hullState ) );
	savefile->Write( &walkState, sizeof( walkState ) );
	savefile->WriteFloat( hullYaw );
	savefile->WriteFloat( turning );
	savefile->WriteInt( scriptedAnim );
	savefile->WriteBool( scriptedIdle );
	savefile->WriteFloat( railPlace );
	savefile->WriteFloat( railSpeed );
}

/*
================
idQuake4Vehicle::Restore
================
*/
void idQuake4Vehicle::Restore( idRestoreGame *savefile ) {
	int num;

	LoadDefs();
	savefile->ReadInt( num );
	kind = (vehicleKind_t)num;
	if ( kind == VEHICLE_HOVER ) {
		savefile->ReadStaticObject( hoverPhysics );
		RestorePhysics( &hoverPhysics );
	} else if ( kind == VEHICLE_WALKER ) {
		savefile->ReadStaticObject( walkPhysics );
		RestorePhysics( &walkPhysics );
	}
	savefile->ReadUserInterface( hud );
	driver.Restore( savefile );
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		quake4VehicleSeat_t &seat = seats[ i ];
		bool lamp;

		seat.rider.Restore( savefile );
		savefile->ReadVec3( seat.entered );
		savefile->ReadFloat( seat.yaw );
		savefile->ReadFloat( seat.pitch );
		seat.yawBefore = seat.yaw;
		seat.pitchBefore = seat.pitch;
		savefile->ReadAngles( seat.aim );
		savefile->ReadInt( seat.gun );
		savefile->ReadInt( seat.pressed );
		for ( int j = 0; j < QUAKE4_VEHICLE_GUNS; j++ ) {
			savefile->Read( &seat.guns[ j ].state, sizeof( seat.guns[ j ].state ) );
		}
		savefile->ReadBool( lamp );
		if ( lamp ) {
			seat.lamp.Restore( savefile );
		}
	}
	savefile->ReadBool( locked );
	savefile->ReadBool( noWeapons );
	savefile->ReadBool( noMovement );
	savefile->ReadBool( powered );
	savefile->ReadInt( leaveTime );
	savefile->ReadInt( crushTime );
	savefile->ReadInt( crashTime );
	savefile->Read( &hullState, sizeof( hullState ) );
	savefile->Read( &walkState, sizeof( walkState ) );
	savefile->ReadFloat( hullYaw );
	savefile->ReadFloat( turning );
	savefile->ReadInt( scriptedAnim );
	savefile->ReadBool( scriptedIdle );
	savefile->ReadFloat( railPlace );
	savefile->ReadFloat( railSpeed );
	LinkCombat();
}

/*
================
Where things are
================
*/
idMat3 idQuake4Vehicle::HullAxis( void ) const {
	return kind == VEHICLE_WALKER ? idAngles( 0.0f, hullYaw, 0.0f ).ToMat3() : GetPhysics()->GetAxis();
}

bool idQuake4Vehicle::GetPhysicsToVisualTransform( idVec3 &origin, idMat3 &axis ) {
	if ( kind != VEHICLE_WALKER ) {
		return false;
	}
	origin.Zero();
	axis = HullAxis();
	return true;
}

// what a rider's angles are from: the hull, on what stays where it is or is
// moved by something else, and the world on what the rider drives
idMat3 idQuake4Vehicle::Frame( const quake4VehicleSeat_t &seat ) const {
	if ( kind != VEHICLE_STATIC ) {
		return mat3_identity;
	}
	return seat.base * GetPhysics()->GetAxis();
}

quake4VehicleSeat_t *idQuake4Vehicle::SeatOf( const idActor *who ) {
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		if ( who && seats[ i ].rider.GetEntity() == who ) {
			return &seats[ i ];
		}
	}
	return NULL;
}

const quake4VehicleSeat_t *idQuake4Vehicle::SeatOf( const idActor *who ) const {
	return const_cast<idQuake4Vehicle *>( this )->SeatOf( who );
}

/*
================
idQuake4Vehicle::Between

A picture between two frames of the game: what the player sits in is drawn
as far on as the player's eye is, its guns and its steps too. The next frame
of the game poses it as it is there.
================
*/
void idQuake4Vehicle::Between( float frac, int time ) {
	if ( frac >= 1.0f && drawTime < 0 ) {
		return;
	}
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		const quake4VehicleSeat_t &seat = seats[ i ];
		if ( !seat.def ) {
			continue;
		}
		Pose( seat, seat.yaw - ( 1.0f - frac ) * idMath::AngleNormalize180( seat.yaw - seat.yawBefore ),
			seat.pitch - ( 1.0f - frac ) * idMath::AngleNormalize180( seat.pitch - seat.pitchBefore ) );
	}
	drawTime = frac < 1.0f ? time : -1;
	if ( modelDefHandle != -1 && !fl.hidden ) {
		gameRenderWorld->UpdateEntityDef( modelDefHandle, &renderEntity );
	}
}

bool idQuake4Vehicle::UpdateRenderEntity( renderEntity_s *renderEntity, const renderView_t *renderView ) {
	if ( drawTime < 0 ) {
		return idAnimatedEntity::UpdateRenderEntity( renderEntity, renderView );
	}
	return animator.CreateFrame( drawTime, false );
}

// How what the view turns with lies in the world
idMat3 idQuake4Vehicle::RiderFrame( const idActor *who ) const {
	const quake4VehicleSeat_t *seat = SeatOf( who );
	return seat ? Frame( *seat ) : mat3_identity;
}

void idQuake4Vehicle::RiderView( const idActor *who, idVec3 &origin, idMat3 &axis ) {
	const quake4VehicleSeat_t *seat = SeatOf( who );
	idMat3 joint;

	if ( !seat ) {
		return;
	}
	axis = seat->aim.ToMat3() * Frame( *seat );
	UpdateModelTransform();
	if ( seat->eyeJoint == INVALID_JOINT || !GetJointWorldTransform( seat->eyeJoint, gameLocal.time, origin, joint ) ) {
		origin = GetPhysics()->GetAbsBounds().GetCenter();
	}
	origin += seat->def->GetVector( "eyeOffset" ) * axis;
}

void idQuake4Vehicle::LimitAim( const idActor *who, idAngles &aim ) const {
	const quake4VehicleSeat_t *seat = SeatOf( who );

	if ( !seat ) {
		return;
	}
	aim.pitch = idMath::AngleNormalize180( aim.pitch );
	if ( seat->pitchDef ) {
		aim.pitch = quake4_vehicle_limit( aim.pitch, seat->pitchDef->GetFloat( "minpitch" ), seat->pitchDef->GetFloat( "maxpitch" ) );
	}
	aim.pitch = idMath::ClampFloat( -85.0f, 85.0f, aim.pitch );
	if ( kind != VEHICLE_STATIC ) {
		return;
	}
	if ( seat->yawDef ) {
		aim.yaw = quake4_vehicle_limit( aim.yaw, seat->yawDef->GetFloat( "minyaw" ), seat->yawDef->GetFloat( "maxyaw" ) );
		// one that is heavy to turn takes the eyes with it
		const float rate = seat->yawDef->GetFloat( "turnrate", "360" ) * MS2SEC( gameLocal.msecPrecise );
		aim.yaw = idMath::AngleNormalize180( seat->aim.yaw + quake4_vehicle_turn( seat->aim.yaw, aim.yaw, rate ) );
	}
	if ( seat->pitchDef ) {
		const float rate = seat->pitchDef->GetFloat( "turnrate", "360" ) * MS2SEC( gameLocal.msecPrecise );
		aim.pitch = seat->aim.pitch + quake4_vehicle_turn( seat->aim.pitch, aim.pitch, rate );
	}
}

/*
================
Getting in and out
================
*/
void idQuake4Vehicle::Call( const char *function ) {
	const function_t *func = function[ 0 ] ? gameLocal.program.FindFunction( function ) : NULL;

	if ( !func ) {
		return;
	}
	idThread *thread = new idThread();
	if ( func->type->NumParameters() > 0 ) {
		thread->CallFunction( this, func, true );
	} else {
		thread->CallFunction( func, false );
	}
	thread->DelayedStart( 0 );
}

bool idQuake4Vehicle::CanBeEntered( void ) const {
	if ( locked || fl.hidden || health == 0 || spawnArgs.GetFloat( "focusLength_enter", "80" ) <= 0.0f ) {
		return false;
	}
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		if ( seats[ i ].def && !seats[ i ].rider.GetEntity() && ( i || !driver.GetEntity() ) ) {
			return true;
		}
	}
	return false;
}

float idQuake4Vehicle::EnterDistance( void ) const {
	return idMath::ClampFloat( 110.0f, 160.0f, spawnArgs.GetFloat( "focusLength_enter", "110" ) );
}

bool idQuake4Vehicle::Enter( idActor *who, idQuake4Driver *newDriver, bool force ) {
	int num = -1;

	if ( newDriver ) {
		if ( driver.GetEntity() ) {
			return false;
		}
		driver = newDriver;
		seats[ 0 ].aim = kind == VEHICLE_STATIC ? ang_zero : idAngles( 0.0f, HullAxis().ToAngles().yaw, 0.0f );
		SetPowered( true );
		return true;
	}
	if ( locked && !force ) {
		return false;
	}
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS && num < 0; i++ ) {
		if ( seats[ i ].def && !seats[ i ].rider.GetEntity() && ( i || !driver.GetEntity() ) ) {
			num = i;
		}
	}
	if ( num < 0 || !who ) {
		return false;
	}

	quake4VehicleSeat_t &seat = seats[ num ];
	const idMat3 inHull = HullAxis().Transpose();

	seat.rider = who;
	who->quake4Riding = this;
	seat.entered = ( who->GetPhysics()->GetOrigin() - GetPhysics()->GetOrigin() ) * inHull;
	seat.aim = kind == VEHICLE_STATIC ? idAngles( seat.pitch, seat.yaw, 0.0f ) : idAngles( 0.0f, HullAxis().ToAngles().yaw + seat.yaw, 0.0f );
	leaveTime = 0;
	if ( num == 0 ) {
		SetPowered( true );
	}
	if ( who->IsType( idPlayer::Type ) ) {
		idPlayer *player = static_cast<idPlayer *>( who );
		player->SetViewAngles( seat.aim );
		if ( hud ) {
			hud->Activate( true, gameLocal.time );
			hud->SetStateBool( "vehicle_god", false );
			hud->SetStateInt( "vehicle_weapon", seat.gun + ( kind == VEHICLE_WALKER ? 2 : 0 ) );
			hud->HandleNamedEvent( "showWeapMsg" );
			hud->HandleNamedEvent( locked ? "hideExitmessage" : "showExitmessage" );
		}
		ShowCrosshair( player, seat );
	} else {
		if ( !seat.def->GetBool( "driverVisible" ) ) {
			who->Hide();
		}
		who->GetPhysics()->SetContents( 0 );
	}
	PlaceRiders();
	Call( spawnArgs.GetString( "enter_script", spawnArgs.GetString( "call_enter" ) ) );
	return true;
}

void idQuake4Vehicle::Leave( idActor *who, idQuake4Driver *oldDriver, bool force ) {
	if ( oldDriver ) {
		if ( driver.GetEntity() == oldDriver ) {
			driver = NULL;
			oldDriver->Left();
			SetPowered( seats[ 0 ].rider.GetEntity() != NULL );
		}
		return;
	}

	quake4VehicleSeat_t *seat = SeatOf( who );
	if ( !seat || ( locked && !force ) ) {
		return;
	}

	const idMat3 axis = HullAxis();
	const idVec3 origin = GetPhysics()->GetOrigin();
	const idBounds &room = spawnArgs.FindKey( "mins" ) ? GetPhysics()->GetBounds() : idBounds( idVec3( -64.0f, -64.0f, 0.0f ), idVec3( 64.0f, 64.0f, 128.0f ) );
	const float out = 24.0f;
	idVec3 places[ 6 ];
	idVec3 place = origin + seat->entered * axis;
	idMat3 view;
	idVec3 eye;
	trace_t tr;

	RiderView( who, eye, view );
	// from where it came, or beside it
	places[ 0 ] = seat->entered;
	places[ 1 ].Set( 0.0f, room[ 1 ].y + out, 8.0f );
	places[ 2 ].Set( 0.0f, room[ 0 ].y - out, 8.0f );
	places[ 3 ].Set( room[ 0 ].x - out, 0.0f, 8.0f );
	places[ 4 ].Set( room[ 1 ].x + out, 0.0f, 8.0f );
	places[ 5 ].Set( 0.0f, 0.0f, room[ 1 ].z + 1.0f );
	const idBounds body( idVec3( -16.0f, -16.0f, 1.0f ), idVec3( 16.0f, 16.0f, 74.0f ) );
	for ( int i = 0; i < 6; i++ ) {
		const idVec3 there = origin + places[ i ] * axis;
		// what is far from here was another place, before it moved
		if ( i == 0 && ( seat->entered.LengthSqr() > Square( 320.0f ) || kind == VEHICLE_WALKER ) ) {
			continue;
		}
		gameLocal.clip.TraceBounds( tr, there, there, body, MASK_PLAYERSOLID, who );
		if ( tr.fraction < 1.0f ) {
			continue;
		}
		gameLocal.clip.TracePoint( tr, GetPhysics()->GetAbsBounds().GetCenter(), there + idVec3( 0.0f, 0.0f, 40.0f ), CONTENTS_SOLID, this );
		if ( tr.fraction < 1.0f && i != 0 ) {
			continue;
		}
		place = there;
		break;
	}

	const int num = (int)( seat - seats );
	seat->rider = NULL;
	who->quake4Riding = NULL;
	seat->pressed = 0;
	seat->lamp.Turn( false );
	if ( seat->lampDef ) {
		ShowMeshes( seat->lampDef->GetString( "flaresurface" ), false );
	}
	leaveTime = 0;
	if ( num == 0 && !driver.GetEntity() ) {
		SetPowered( false );
	}
	who->GetPhysics()->SetOrigin( place );
	who->GetPhysics()->SetLinearVelocity( GetPhysics()->GetLinearVelocity() );
	if ( who->IsType( idPlayer::Type ) ) {
		idPlayer *player = static_cast<idPlayer *>( who );
		player->SetEyeHeight( pm_normalviewheight.GetFloat() );
		player->SetViewAngles( idAngles( 0.0f, view[ 0 ].ToYaw(), 0.0f ) );
		player->Quake4Crosshair( NULL );
	} else {
		who->Show();
		who->GetPhysics()->SetContents( CONTENTS_BODY );
	}
}

void idQuake4Vehicle::AskToLeave( idActor *who ) {
	const char *script = spawnArgs.GetString( "exit_script" );

	if ( locked || !SeatOf( who ) || leaveTime ) {
		if ( locked ) {
			StartSound( "snd_voiceNoExit", SND_CHANNEL_VOICE, 0, false, NULL );
			DisplayEvent( "warning_locked" );
		}
		return;
	}
	Call( script );
	const int delay = script[ 0 ] ? spawnArgs.GetInt( "exit_vehicle_delay" ) : 0;
	if ( delay > 0 ) {
		leaveTime = gameLocal.time + delay;
	} else {
		Leave( who, NULL, false );
	}
}

void idQuake4Vehicle::SetPowered( bool on ) {
	if ( on == powered ) {
		return;
	}
	powered = on;
	if ( !on && kind == VEHICLE_HOVER ) {
		// from here on it is a body that falls
		hoverPhysics.SetAngularVelocity( vec3_origin );
		hoverPhysics.Activate();
	}
	if ( !seats[ 0 ].def ) {
		return;
	}
	const char *loop = seats[ 0 ].def->GetString( "snd_loop" );
	if ( on && loop[ 0 ] ) {
		StartSoundShader( declManager->FindSound( loop ), SND_CHANNEL_BODY2, 0, false, NULL );
	} else if ( !on ) {
		StopSound( SND_CHANNEL_BODY2, false );
	}
	// what the pads blow up
	const idDict *pad = numPads ? gameLocal.FindEntityDefDict( seats[ 0 ].def->GetString( "def_part_hover_fl" ), false ) : NULL;
	const char *dust = pad ? pad->GetString( "fx_dust" ) : "";
	if ( dust[ 0 ] && gameLocal.quake4Effects ) {
		if ( on ) {
			for ( int i = 0; i < numPads; i++ ) {
				gameLocal.quake4Effects->PlayBound( dust, this, INVALID_JOINT, pads[ i ], idAngles( -90.0f, 0.0f, 0.0f ).ToMat3(), true );
			}
		} else {
			gameLocal.quake4Effects->Stop( this, dust );
		}
	}
	if ( on ) {
		BecomeActive( TH_THINK | TH_PHYSICS | TH_ANIMATE );
	}
}

/*
================
idQuake4Vehicle::PlaceRiders
================
*/
void idQuake4Vehicle::PlaceRiders( void ) {
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		quake4VehicleSeat_t &seat = seats[ i ];
		idActor *who = seat.rider.GetEntity();
		idVec3 origin;
		idMat3 axis;

		if ( !who ) {
			continue;
		}
		RiderView( who, origin, axis );
		if ( who->IsType( idPlayer::Type ) ) {
			// the eyes are where the player is, all else is out of the way
			who->SetEyeHeight( 0.0f );
			who->GetPhysics()->SetOrigin( origin );
		} else {
			idVec3 foot;
			idMat3 joint;
			if ( seat.driverJoint != INVALID_JOINT && GetJointWorldTransform( seat.driverJoint, gameLocal.time, foot, joint ) ) {
				origin = foot + seat.def->GetVector( "driverOffset" ) * axis;
			}
			who->GetPhysics()->SetOrigin( origin );
			who->viewAxis = idAngles( 0.0f, axis[ 0 ].ToYaw(), 0.0f ).ToMat3();
			who->UpdateVisuals();
		}
	}
}

/*
================
idQuake4Vehicle::Command

What whoever is in a seat wants
================
*/
void idQuake4Vehicle::Command( int num, quake4VehicleCommand_t &command ) {
	quake4VehicleSeat_t &seat = seats[ num ];
	idActor *who = seat.rider.GetEntity();

	command.forward = command.left = 0.0f;
	command.aim = seat.aim;
	command.hasAim = false;
	command.fire = -1;
	if ( who && who->IsType( idPlayer::Type ) ) {
		const idPlayer *player = static_cast<const idPlayer *>( who );
		const usercmd_t &cmd = player->usercmd;
		int pressed = 0;

		command.forward = idMath::ClampFloat( -1.0f, 1.0f, cmd.forwardmove / 127.0f );
		command.left = idMath::ClampFloat( -1.0f, 1.0f, -cmd.rightmove / 127.0f );
		command.aim = player->viewAngles;
		command.hasAim = true;
		if ( ( cmd.buttons & BUTTON_ATTACK ) && !gameLocal.inCinematic ) {
			command.fire = seat.gun;
			pressed |= 1;
		}
		pressed |= command.forward > 0.3f ? 2 : 0;
		pressed |= command.forward < -0.3f ? 4 : 0;
		if ( seat.scripts ) {
			static const char * const scripts[ 3 ] = { "attack_script", "forward_script", "back_script" };
			for ( int i = 0; i < 3; i++ ) {
				if ( ( pressed & ~seat.pressed ) & ( 1 << i ) ) {
					Call( seat.scripts->GetString( scripts[ i ] ) );
				}
			}
		}
		seat.pressed = pressed;
	} else if ( num == 0 && driver.GetEntity() ) {
		idVec3 eye;
		idMat3 joint;
		if ( seat.eyeJoint == INVALID_JOINT || !GetJointWorldTransform( seat.eyeJoint, gameLocal.time, eye, joint ) ) {
			eye = GetPhysics()->GetAbsBounds().GetCenter();
		}
		driver.GetEntity()->Command( this, eye, HullAxis().ToAngles().yaw, command );
		if ( !command.hasAim ) {
			command.aim = idAngles( 0.0f, HullAxis().ToAngles().yaw, 0.0f );
		}
		if ( kind == VEHICLE_STATIC ) {
			// it says where in the world
			command.aim = ( command.aim.ToMat3() * Frame( seat ).Transpose() ).ToAngles();
			command.aim.roll = 0.0f;
		}
	}
}

/*
================
idQuake4Vehicle::Turn

The turret's joints, for where a seat aims
================
*/
void idQuake4Vehicle::Turn( quake4VehicleSeat_t &seat, const quake4VehicleCommand_t &command ) {
	const float seconds = MS2SEC( gameLocal.msecPrecise );
	idAngles want = command.aim;

	seat.aim = command.aim;
	seat.yawBefore = seat.yaw;
	seat.pitchBefore = seat.pitch;
	if ( kind != VEHICLE_STATIC ) {
		// it says where in the world: here it is from the hull
		want = ( command.aim.ToMat3() * HullAxis().Transpose() )[ 0 ].ToAngles();
	}
	want.pitch = idMath::AngleNormalize180( want.pitch );
	if ( seat.yawDef ) {
		const float yaw = quake4_vehicle_limit( want.yaw, seat.yawDef->GetFloat( "minyaw" ), seat.yawDef->GetFloat( "maxyaw" ) );
		seat.yaw += quake4_vehicle_turn( seat.yaw, yaw, seat.yawDef->GetFloat( "turnrate", "360" ) * seconds );
	} else {
		// it has none of its own: a walker's cockpit is ahead of its legs
		seat.yaw = kind == VEHICLE_WALKER ? want.yaw : 0.0f;
	}
	if ( seat.pitchDef ) {
		const float pitch = quake4_vehicle_limit( want.pitch, seat.pitchDef->GetFloat( "minpitch" ), seat.pitchDef->GetFloat( "maxpitch" ) );
		if ( kind == VEHICLE_WALKER ) {
			seat.pitch = pitch;
		} else {
			seat.pitch += quake4_vehicle_turn( seat.pitch, pitch, seat.pitchDef->GetFloat( "turnrate", "360" ) * seconds );
		}
	}

	Pose( seat, seat.yaw, seat.pitch );
}

void idQuake4Vehicle::Pose( const quake4VehicleSeat_t &seat, float yawAngle, float pitchAngle ) {
	const idMat3 offset = kind == VEHICLE_STATIC ? seat.base : mat3_identity;
	const idMat3 yaw = offset.Transpose() * idAngles( 0.0f, yawAngle, 0.0f ).ToMat3() * offset;
	const idMat3 pitch = offset.Transpose() * idAngles( pitchAngle, 0.0f, 0.0f ).ToMat3() * offset;
	if ( seat.yawJoint != INVALID_JOINT ) {
		animator.SetJointAxis( seat.yawJoint, JOINTMOD_WORLD, yaw );
		if ( seat.pitchJoint != INVALID_JOINT ) {
			// it has been turned by the other already
			animator.SetJointAxis( seat.pitchJoint, JOINTMOD_WORLD, yaw.Transpose() * pitch * yaw );
		}
	} else if ( seat.pitchJoint != INVALID_JOINT ) {
		animator.SetJointAxis( seat.pitchJoint, JOINTMOD_WORLD, pitch * yaw );
	}
}

/*
================
idQuake4Vehicle::Fire
================
*/
void idQuake4Vehicle::Fire( quake4VehicleSeat_t &seat, int gunNum ) {
	int reload;

	if ( noWeapons || gunNum < 0 || gunNum >= seat.numGuns ) {
		return;
	}
	quake4VehicleGun_t &gun = seat.guns[ gunNum ];
	int barrel = quake4_vehicle_gun_fire( &gun.works, &gun.state, gameLocal.time, &reload );
	if ( barrel < 0 ) {
		return;
	}

	idActor *rider = seat.rider.GetEntity();
	idPlayer *player = rider && rider->IsType( idPlayer::Type ) ? static_cast<idPlayer *>( rider ) : NULL;
	const idMat3 aim = seat.aim.ToMat3() * Frame( seat );
	const bool all = gun.def->GetBool( "launchOnFrameCommand" );
	idVec3 eye, muzzle;
	idMat3 axis;
	trace_t tr;

	UpdateModelTransform();
	if ( seat.eyeJoint == INVALID_JOINT || !GetJointWorldTransform( seat.eyeJoint, gameLocal.time, eye, axis ) ) {
		eye = GetPhysics()->GetAbsBounds().GetCenter();
	}
	eye += seat.def->GetVector( "eyeOffset" ) * aim;
	const idVec3 distant = eye + aim[ 0 ] * QUAKE4_VEHICLE_SIGHT;
	gameLocal.clip.TracePoint( tr, eye, distant, MASK_SHOT_RENDERMODEL, this );
	idEntity *seen = tr.fraction < 1.0f ? gameLocal.entities[ tr.c.entityNum ] : NULL;

	// all of the barrels at once, where an animation has them fire one by one
	for ( int i = 0; i < ( all ? gun.works.gun_barrels : 1 ); i++, barrel = all ? i : barrel ) {
		if ( barrel >= gun.works.gun_barrels || !GetJointWorldTransform( gun.barrels[ barrel ], gameLocal.time, muzzle, axis ) ) {
			muzzle = eye;
		}
		// at what is in the crosshair, if that is not beside the gun
		idVec3 dir = tr.endpos - muzzle;
		if ( dir * aim[ 0 ] < 96.0f ) {
			dir = aim[ 0 ];
		}
		dir.Normalize();
		const float off = idMath::Sin( DEG2RAD( gun.def->GetFloat( "spread" ) ) * gameLocal.random.RandomFloat() );
		const float around = DEG2RAD( 360.0f ) * gameLocal.random.RandomFloat();
		dir += off * ( idMath::Cos( around ) * aim[ 1 ] + idMath::Sin( around ) * aim[ 2 ] );
		dir.Normalize();

		if ( gun.projectile.GetNumKeyVals() ) {
			idEntity *ent = NULL;
			gameLocal.SpawnEntityDef( gun.projectile, &ent, false );
			if ( ent && ent->IsType( idProjectile::Type ) ) {
				idProjectile *shot = static_cast<idProjectile *>( ent );
				idEntity *owner = rider ? static_cast<idEntity *>( rider ) : this;
				shot->Create( owner, muzzle, dir );
				// it comes out of the hull, and is the rider's
				shot->GetPhysics()->GetClipModel()->SetOwner( this );
				// with the speed of what the gun is on
				const idEntity *base = GetTeamMaster();
				shot->Launch( muzzle, dir, base && base != this ? base->GetPhysics()->GetLinearVelocity() : vec3_origin );
				if ( shot->IsType( idGuidedProjectile::Type ) && gun.def->GetBool( "lockScanning" )
						&& seen && seen->IsType( idActor::Type ) ) {
					static_cast<idGuidedProjectile *>( shot )->SetEnemy( seen );
				}
			} else {
				delete ent;
			}
		}
		const char *flash = gun.def->GetString( "fx_muzzleflash" );
		if ( flash[ 0 ] && gameLocal.quake4Effects ) {
			const idMat3 inHull = renderEntity.axis.Transpose();
			gameLocal.quake4Effects->PlayBound( flash, this, INVALID_JOINT, ( muzzle - renderEntity.origin ) * inHull, aim * inHull );
		}
	}

	const char *sound = gun.def->GetString( "snd_fire" );
	if ( sound[ 0 ] ) {
		StartSoundShader( declManager->FindSound( sound ), SND_CHANNEL_WEAPON, 0, false, NULL );
	}
	sound = reload ? gun.def->GetString( "snd_reload" ) : "";
	if ( sound[ 0 ] ) {
		StartSoundShader( declManager->FindSound( sound ), SND_CHANNEL_ITEM, 0, false, NULL );
	}
	const char *animName = gun.def->GetString( "anim" );
	if ( animName[ 0 ] && kind != VEHICLE_WALKER && animator.GetAnim( animName ) ) {
		animator.PlayAnim( ANIMCHANNEL_ALL, animator.GetAnim( animName ), gameLocal.time, 0 );
	}
	const idVec3 kick = gun.def->GetVector( "force" );
	if ( kind == VEHICLE_HOVER && kick != vec3_origin ) {
		// backwards, from where the gun is aimed
		hoverPhysics.SetLinearVelocity( hoverPhysics.GetLinearVelocity() + aim[ 0 ] * ( kick.x / hoverPhysics.GetMass() ) );
	}
	if ( player ) {
		player->playerView.WeaponFireFeedback( gun.def );
	}
}

/*
================
idQuake4Vehicle::Hover

A rigid body here is made for what falls and comes to rest: at a contact it
stops for the frame, and loses half of its speed. So while it has a driver
the hull is moved from here, on its pads and along what it touches.
================
*/
void idQuake4Vehicle::Hover( const quake4VehicleCommand_t &command ) {
	const float seconds = MS2SEC( gameLocal.msecPrecise );
	const float gravity = -gameLocal.GetGravity().z;
	const idVec3 up( 0.0f, 0.0f, 1.0f );
	const float inside = 32.0f;
	idMat3 axis = hoverPhysics.GetAxis();
	idVec3 origin = hoverPhysics.GetOrigin();
	idVec3 velocity = hoverPhysics.GetLinearVelocity();
	const float yaw = axis[ 0 ].ToYaw();
	const idMat3 flat = idAngles( 0.0f, yaw, 0.0f ).ToMat3();
	float places[ QUAKE4_VEHICLE_PADS ][ 2 ], heights[ QUAKE4_VEHICLE_PADS ], distances[ QUAKE4_VEHICLE_PADS ];
	float slope[ 2 ], along[ 2 ], push[ 2 ], lift = 0.0f;
	bool grounded[ QUAKE4_VEHICLE_PADS ];
	int touching = 0;

	// the ground under each pad, or as far as it reaches
	for ( int i = 0; i < numPads; i++ ) {
		const idVec3 pad = origin + pads[ i ] * axis;
		const float reach = padHeight * QUAKE4_VEHICLE_REACH;
		trace_t tr;

		// from inside of the hull, so not through a floor it touches
		gameLocal.clip.TracePoint( tr, pad + up * inside, pad - up * reach, CONTENTS_SOLID | CONTENTS_VEHICLECLIP, this );
		grounded[ i ] = tr.fraction < 1.0f;
		touching += grounded[ i ];
		distances[ i ] = tr.fraction < 1.0f ? tr.fraction * ( inside + reach ) - inside : reach;
		const idVec3 from = ( pad - origin ) * flat.Transpose();
		places[ i ][ 0 ] = from.x;
		places[ i ][ 1 ] = from.y;
		heights[ i ] = tr.endpos.z;
	}
	if ( touching && touching < numPads ) {
		// over an edge it stays level until its middle is
		trace_t tr;
		gameLocal.clip.TracePoint( tr, origin + up * inside, origin - up * ( padHeight * QUAKE4_VEHICLE_REACH ), CONTENTS_SOLID | CONTENTS_VEHICLECLIP, this );
		for ( int i = 0; tr.fraction < 1.0f && i < numPads; i++ ) {
			if ( !grounded[ i ] ) {
				heights[ i ] = tr.endpos.z;
				distances[ i ] = tr.fraction * ( inside + padHeight * QUAKE4_VEHICLE_REACH ) - inside;
			}
		}
	}
	quake4_vehicle_slope( places, heights, touching ? numPads : 0, slope );

	along[ 0 ] = velocity * flat[ 0 ];
	along[ 1 ] = velocity * flat[ 1 ];
	// on its way up a slope the ground comes up as well
	const float rise = velocity.z - ( slope[ 0 ] * along[ 0 ] + slope[ 1 ] * along[ 1 ] );
	for ( int i = 0; i < numPads; i++ ) {
		lift += quake4_vehicle_lift( distances[ i ], padHeight, rise, gravity ) / numPads;
	}
	velocity.z += ( lift - gravity ) * seconds;

	// drives as far as it has ground under it
	const float grip = numPads ? (float)touching / numPads : 0.0f;
	quake4_vehicle_drive( &hover, noMovement ? 0.0f : command.forward, noMovement ? 0.0f : command.left, along, seconds, push );
	velocity += ( flat[ 0 ] * push[ 0 ] + flat[ 1 ] * push[ 1 ] ) * ( grip * seconds );

	// the hull comes after the turret, while it drives
	const bool drives = !noMovement && ( command.forward != 0.0f || command.left != 0.0f );
	turning = quake4_vehicle_steer( &hover, drives ? idMath::AngleNormalize180( seats[ 0 ].aim.yaw - yaw ) : 0.0f, turning, seconds );

	// lies on the slope, and level in the air
	idVec3 top = up - flat[ 0 ] * slope[ 0 ] - flat[ 1 ] * slope[ 1 ];
	top.Normalize();
	top = axis[ 2 ] + ( top - axis[ 2 ] ) * Min( 1.0f, ( touching ? 7.0f : 1.5f ) * seconds );
	top.Normalize();
	idMat3 next;
	// up or down that slope, and still the same way seen from above: the least
	// turn here would add up with every frame
	next[ 0 ] = idAngles( 0.0f, yaw + turning * seconds, 0.0f ).ToForward();
	next[ 0 ].z = -( next[ 0 ].x * top.x + next[ 0 ].y * top.y ) / Max( 0.1f, top.z );
	next[ 0 ].Normalize();
	next[ 2 ] = top;
	next[ 1 ] = next[ 2 ].Cross( next[ 0 ] );

	hoverPhysics.UnlinkClip();
	const idClipModel *model = hoverPhysics.GetClipModel();
	// a level may have it stand a little into the floor, and a corner may
	// squeeze it by less than is seen: to where it is free, up or beside, by
	// as little as there is
	bool stuck = gameLocal.clip.Contents( origin, model, axis, QUAKE4_VEHICLE_MASK, this ) != 0;
	for ( float off = 0.25f; stuck && off <= 64.0f; off *= 2.0f ) {
		for ( int i = -1; stuck && i < ( off <= 16.0f ? 8 : 0 ); i++ ) {
			const idVec3 to = origin + ( i < 0 ? up : idAngles( 0.0f, 45.0f * i, 0.0f ).ToForward() ) * off;

			if ( !gameLocal.clip.Contents( to, model, axis, QUAKE4_VEHICLE_MASK, this ) ) {
				origin = to;
				stuck = false;
				if ( i < 0 ) {
					velocity.z = Max( velocity.z, 0.0f );
				}
			}
		}
	}
	if ( gameLocal.clip.Contents( origin, model, next, QUAKE4_VEHICLE_MASK, this ) ) {
		// a corner of it would be in something: a little higher may do, and
		// else it does not turn
		const idVec3 higher = origin + up * 4.0f;
		if ( !gameLocal.clip.Contents( higher, model, next, QUAKE4_VEHICLE_MASK, this ) ) {
			origin = higher;
			axis = next;
		} else {
			turning = 0.0f;
		}
	} else {
		axis = next;
	}

	// and goes along what it touches
	idVec3 rest = velocity * seconds;
	for ( int i = 0; i < 5 && rest.LengthSqr() > Square( 0.01f ); i++ ) {
		trace_t tr;

		gameLocal.clip.Translation( tr, origin, origin + rest, model, axis, QUAKE4_VEHICLE_MASK, this );
		origin = tr.endpos;
		if ( tr.fraction >= 1.0f ) {
			break;
		}
		idEntity *ent = gameLocal.entities[ tr.c.entityNum ];
		if ( ent && tr.c.entityNum != ENTITYNUM_WORLD ) {
			ent->ApplyImpulse( this, tr.c.id, tr.c.point, velocity * Min( 100.0f, ent->GetPhysics()->GetMass() ) );
		}
		Collide( tr, velocity );
		rest *= 1.0f - tr.fraction;
		rest -= tr.c.normal * ( rest * tr.c.normal - 0.03f );
		const float into = velocity * tr.c.normal;
		if ( into < 0.0f ) {
			velocity -= tr.c.normal * ( into * ( 1.0f + ( into < -200.0f ? hoverBounce : 0.0f ) ) );
		}
	}

	hoverPhysics.LinkClip();
	hoverPhysics.SetOrigin( origin );
	hoverPhysics.SetAxis( axis );
	hoverPhysics.SetLinearVelocity( velocity );
	UpdateVisuals();
}

/*
================
idQuake4Vehicle::Walk
================
*/
void idQuake4Vehicle::Walk( const quake4VehicleCommand_t &command ) {
	const float seconds = MS2SEC( gameLocal.msecPrecise );
	const int forward = noMovement ? 0 : ( command.forward > 0.25f ? 1 : ( command.forward < -0.25f ? -1 : 0 ) );
	const int left = noMovement ? 0 : ( command.left > 0.25f ? 1 : ( command.left < -0.25f ? -1 : 0 ) );
	const bool stands = walkState.walk_state != QUAKE4_WALK_OFFLINE && walkState.walk_state != QUAKE4_WALK_POWER_UP
		&& walkState.walk_state != QUAKE4_WALK_POWER_DOWN;
	const idAnimBlend *anim = animator.CurrentAnim( ANIMCHANNEL_ALL );
	idVec3 delta;
	float behind = 0.0f;

	if ( powered && stands && !scriptedAnim && !noMovement ) {
		behind = idMath::AngleNormalize180( seats[ 0 ].aim.yaw - hullYaw );
		// it turns while it walks, or once it is some way behind
		if ( walkState.walk_state != QUAKE4_WALK_STAND ) {
			hullYaw = idMath::AngleNormalize180( hullYaw + quake4_vehicle_turn( hullYaw, seats[ 0 ].aim.yaw, turnRate * seconds ) );
		}
	}

	if ( scriptedAnim ) {
		if ( scriptedAnim == 1 && anim->IsDone( gameLocal.time ) ) {
			scriptedAnim = 0;
			if ( scriptedIdle ) {
				walkState.walk_state = powered ? QUAKE4_WALK_STAND : QUAKE4_WALK_OFFLINE;
				Quake4PlayAnim( powered ? "idle" : "idle_offline", true );
			}
		}
	} else {
		quake4_vehicle_walk_anim_t next;

		quake4_vehicle_walk( &walkState, powered, forward, left, behind, anim->GetFrameNumber( gameLocal.time ),
			anim->IsDone( gameLocal.time ), &next );
		if ( next.anim_name && animator.GetAnim( next.anim_name ) ) {
			const int num = animator.GetAnim( next.anim_name );
			if ( next.anim_loops ) {
				animator.CycleAnim( ANIMCHANNEL_ALL, num, gameLocal.time, FRAME2MS( next.anim_blend ) );
			} else {
				animator.PlayAnim( ANIMCHANNEL_ALL, num, gameLocal.time, FRAME2MS( next.anim_blend ) );
			}
		}
	}

	animator.GetDelta( gameLocal.time - gameLocal.msec, gameLocal.time, delta );
	if ( !scriptedAnim && ( walkState.walk_state == QUAKE4_WALK_LEFT || walkState.walk_state == QUAKE4_WALK_RIGHT ) ) {
		// the def has it for a frame of a sixtieth of a second
		const float side = spawnArgs.GetVector( "strafe_delta", "0 0 2.8" ).z * 60.0f * seconds;
		delta.Set( 0.0f, walkState.walk_state == QUAKE4_WALK_LEFT ? side : -side, 0.0f );
	}
	if ( GetBindMaster() ) {
		return;
	}
	walkPhysics.Activate();
	walkPhysics.SetDelta( delta * HullAxis() );
}

/*
================
idQuake4Vehicle::Rail

One that goes to and fro along a spline
================
*/
void idQuake4Vehicle::Rail( const quake4VehicleCommand_t &command ) {
	const idEntity *path = gameLocal.FindEntity( spawnArgs.GetString( "spline_path" ) );
	const float seconds = MS2SEC( gameLocal.msecPrecise );

	if ( !path || !powered || GetBindMaster() ) {
		return;
	}
	idCurve_Spline<idVec3> *spline = path->GetSpline();
	if ( !spline ) {
		return;
	}
	// the way the rider wants to go, as far as that is along the rail
	const idVec3 out = spline->GetCurrentFirstDerivative( railPlace );
	const idMat3 view = idAngles( 0.0f, ( seats[ 0 ].aim.ToMat3() * Frame( seats[ 0 ] ) )[ 0 ].ToYaw(), 0.0f ).ToMat3();
	idVec3 rail = out;
	rail.Normalize();
	const float along = command.forward * ( view[ 0 ] * rail ) + command.left * ( view[ 1 ] * rail );
	const float want = noMovement ? 0.0f : idMath::ClampFloat( -1.0f, 1.0f, along ) * spawnArgs.GetFloat( "speed", "200" );
	const float most = ( want == 0.0f ? spawnArgs.GetFloat( "decel", "200" ) : spawnArgs.GetFloat( "accel", "100" ) ) * seconds;
	const float length = spline->GetTime( spline->GetNumValues() - 1 );
	const float each = out.Length();

	railSpeed += idMath::ClampFloat( -most, most, want - railSpeed );
	if ( railSpeed != 0.0f && each > 0.0f ) {
		railPlace += railSpeed * seconds / each;
		if ( railPlace <= 0.0f || railPlace >= length ) {
			railPlace = idMath::ClampFloat( 0.0f, length, railPlace );
			railSpeed = 0.0f;
		}
	}
	const idVec3 at = spline->GetCurrentValue( railPlace );
	if ( at != GetPhysics()->GetOrigin() ) {
		SetOrigin( at );
	}
	delete spline;
}

/*
================
Running into things
================
*/
void idQuake4Vehicle::Crush( idEntity *ent, const char *damageDefName ) {
	idActor *who = ent && ent->IsType( idActor::Type ) ? static_cast<idActor *>( ent ) : NULL;

	if ( !who || who->health <= 0 || SeatOf( who ) || who->team == spawnArgs.GetInt( "team" ) || gameLocal.time < crushTime || !damageDefName[ 0 ] || who->spawnArgs.GetBool( "ignore_vehicle_damage" ) ) {
		return;
	}
	crushTime = gameLocal.time + 200;
	idVec3 dir = who->GetPhysics()->GetOrigin() - GetPhysics()->GetOrigin();
	dir.z = 0.0f;
	dir.Normalize();
	idEntity *rider = seats[ 0 ].rider.GetEntity();
	// what is as hard as that hurts who drives into it, whatever becomes of it
	const float dent = who->spawnArgs.GetFloat( "vehicle_impact_damage" );
	who->Damage( this, rider ? rider : this, dir, damageDefName, who->spawnArgs.GetFloat( "vehicle_damage_scale", "1" ), INVALID_JOINT );
	if ( dent > 0.0f ) {
		Damage( who, who, -dir, "damage_gev_collision", dent, INVALID_JOINT );
	}
}

bool idQuake4Vehicle::Collide( const trace_t &collision, const idVec3 &velocity ) {
	const float speed = -( velocity * collision.c.normal );

	if ( kind == VEHICLE_HOVER ) {
		if ( velocity.LengthSqr() > Square( 120.0f ) ) {
			Crush( gameLocal.entities[ collision.c.entityNum ], spawnArgs.GetString( "def_crashDamage" ) );
		}
		if ( speed > spawnArgs.GetFloat( "crashSpeedSmall", "450" ) && gameLocal.time > crashTime ) {
			crashTime = gameLocal.time + 500;
			StartSound( speed > spawnArgs.GetFloat( "crashSpeedLarge", "850" ) ? "snd_crash_large"
				: ( speed > spawnArgs.GetFloat( "crashSpeedMedium", "650" ) ? "snd_crash_medium" : "snd_crash_small" ), SND_CHANNEL_ANY, 0, false, NULL );
		}
	}
	return false;
}

// the triggers a rider would touch have the size of the hull
void idQuake4Vehicle::TouchForRider( void ) {
	idClipModel *models[ MAX_GENTITIES ];
	idActor *who = seats[ 0 ].rider.GetEntity();

	if ( kind == VEHICLE_STATIC || !who || !who->IsType( idPlayer::Type ) || gameLocal.inCinematic ) {
		return;
	}
	const int num = gameLocal.clip.ClipModelsTouchingBounds( GetPhysics()->GetAbsBounds(), CONTENTS_TRIGGER, models, MAX_GENTITIES );
	for ( int i = 0; i < num; i++ ) {
		idEntity *ent = models[ i ]->GetEntity();
		if ( !ent || ( !ent->RespondsTo( EV_Touch ) && !ent->HasSignal( SIG_TOUCH ) ) ) {
			continue;
		}
		if ( !GetPhysics()->ClipContents( models[ i ] ) ) {
			continue;
		}
		trace_t trace;
		memset( &trace, 0, sizeof( trace ) );
		trace.endpos = GetPhysics()->GetOrigin();
		trace.endAxis = GetPhysics()->GetAxis();
		ent->Signal( SIG_TOUCH );
		ent->ProcessEvent( &EV_Touch, who, &trace );
		if ( !SeatOf( who ) ) {
			return;		// it took the rider out
		}
	}
}

/*
================
idQuake4Vehicle::Step

One frame. For who plays it runs in the player's own, so that nothing of
the controls is a frame late.
================
*/
void idQuake4Vehicle::Step( void ) {
	quake4VehicleCommand_t command, first;

	if ( steppedFrame == gameLocal.framenum ) {
		return;
	}
	steppedFrame = gameLocal.framenum;
	drawTime = -1;
	memset( &first, 0, sizeof( first ) );

	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		if ( !seats[ i ].def ) {
			continue;
		}
		Command( i, command );
		if ( i == 0 ) {
			first = command;
		}
		if ( seats[ i ].rider.GetEntity() || ( i == 0 && driver.GetEntity() ) ) {
			Turn( seats[ i ], command );
		}
		Fire( seats[ i ], command.fire );
	}

	if ( kind == VEHICLE_HOVER ) {
		if ( powered && !GetBindMaster() ) {
			Hover( first );
		}
	} else if ( kind == VEHICLE_WALKER ) {
		Walk( first );
	} else if ( spawnArgs.FindKey( "spline_path" ) ) {
		Rail( first );
	}
	if ( kind != VEHICLE_HOVER || !powered || GetBindMaster() ) {
		RunPhysics();
	}
	if ( kind == VEHICLE_WALKER && walkPhysics.GetSlideMoveEntity() ) {
		Crush( walkPhysics.GetSlideMoveEntity(), spawnArgs.GetString( "def_stompDamage" ) );
	}
	if ( quake4_vehicle_hull_mend( &hull, &hullState, gameLocal.time, MS2SEC( gameLocal.msecPrecise ) ) ) {
		StartSound( "snd_shieldRecharge", SND_CHANNEL_ITEM, 0, false, NULL );
	}
	if ( fl.takedamage ) {
		health = Max( 1, idMath::FtoiFast( Min( hullState.hull_health, 1000000.0f ) ) );
	}

	UpdateAnimation();
	Present();
	LinkCombat();
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		quake4VehicleSeat_t &seat = seats[ i ];
		if ( seat.lampDef && seat.lamp.IsOn() ) {
			idVec3 origin;
			idMat3 axis;
			if ( seat.lampJoint == INVALID_JOINT || !GetJointWorldTransform( seat.lampJoint, gameLocal.time, origin, axis ) ) {
				origin = GetPhysics()->GetAbsBounds().GetCenter();
			}
			axis = seat.aim.ToMat3() * Frame( seat );
			seat.lamp.Present( origin + seat.lampDef->GetVector( "offset" ) * axis, axis, fl.hidden );
		}
	}
	PlaceRiders();
	TouchForRider();
}

void idQuake4Vehicle::Think( void ) {
	const bool late = steppedFrame != gameLocal.framenum;

	Step();
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		idActor *who = seats[ i ].rider.GetEntity();
		if ( !who || !who->IsType( idPlayer::Type ) ) {
			continue;
		}
		idPlayer *player = static_cast<idPlayer *>( who );
		if ( late ) {
			// it was moved by something after the player had looked
			player->Quake4Look();
		}
		if ( leaveTime && gameLocal.time >= leaveTime ) {
			Leave( who, NULL, true );
		}
	}
}

// from the player's frame. What is bound goes after what it is bound to.
void idQuake4Vehicle::Drive( idPlayer *player ) {
	if ( !GetBindMaster() ) {
		Step();
	}
}

void idQuake4Vehicle::Hide( void ) {
	idAnimatedEntity::Hide();
	if ( combatModel ) {
		combatModel->Unlink();
	}
}

void idQuake4Vehicle::Show( void ) {
	idAnimatedEntity::Show();
	LinkCombat();
}

// what shots hit is what is seen
void idQuake4Vehicle::LinkCombat( void ) {
	if ( fl.hidden || modelDefHandle == -1 ) {
		return;
	}
	if ( !combatModel ) {
		combatModel = new idClipModel( modelDefHandle );
	}
	combatModel->Link( gameLocal.clip, this, 0, renderEntity.origin, renderEntity.axis, modelDefHandle );
}

/*
================
idQuake4Vehicle::Damage
================
*/
void idQuake4Vehicle::Damage( idEntity *inflictor, idEntity *attacker, const idVec3 &dir, const char *damageDefName, const float damageScale, const int location ) {
	const idDict *def = gameLocal.FindEntityDefDict( damageDefName, false );

	if ( !fl.takedamage || !def || hullState.hull_health <= 0.0f ) {
		return;
	}
	// a blast that has hit the rider as well is one blast
	if ( hitFrame == gameLocal.framenum && hitDef == def ) {
		return;
	}
	hitFrame = gameLocal.framenum;
	hitDef = def;
	if ( attacker && attacker->IsType( idPlayer::Type ) && SeatOf( static_cast<idActor *>( attacker ) ) ) {
		return;		// its own guns
	}

	const float amount = def->GetInt( "damage" ) * damageScale;
	if ( amount <= 0.0f ) {
		return;
	}
	const int result = quake4_vehicle_hull_damage( &hullState, amount, def->GetBool( "noShields" ), gameLocal.time );
	health = Max( 0, idMath::FtoiFast( hullState.hull_health ) );
	HudEvent( "vehicleHit" );
	DisplayEvent( "shot_static" );
	if ( result < 2 ) {
		const char *shield = spawnArgs.GetString( "fx_shield" );
		if ( shield[ 0 ] && gameLocal.quake4Effects ) {
			gameLocal.quake4Effects->PlayBound( shield, this, INVALID_JOINT, vec3_origin, mat3_identity );
		}
		if ( result == 1 ) {
			StartSound( "snd_shieldWarning", SND_CHANNEL_ITEM, 0, false, NULL );
		}
	} else if ( hullState.hull_health > 0.0f && hullState.hull_health <= spawnArgs.GetFloat( "lowhealth" )
			&& hullState.hull_health + amount > spawnArgs.GetFloat( "lowhealth" ) ) {
		StartSound( "snd_voiceLowHealth", SND_CHANNEL_VOICE, 0, false, NULL );
	}
	Call( spawnArgs.GetString( "script_damage" ) );
	if ( hullState.hull_health <= 0.0f ) {
		Explode( attacker );
	}
}

void idQuake4Vehicle::Explode( idEntity *attacker ) {
	const char *death = spawnArgs.GetString( "fx_death" );

	if ( death[ 0 ] && gameLocal.quake4Effects ) {
		gameLocal.quake4Effects->Play( death, GetPhysics()->GetOrigin(), HullAxis() );
	}
	fl.takedamage = false;
	SetPowered( false );
	GetPhysics()->SetContents( 0 );
	Call( spawnArgs.GetString( "exit_script" ) );
	for ( int i = 0; i < QUAKE4_VEHICLE_SEATS; i++ ) {
		idActor *who = seats[ i ].rider.GetEntity();
		if ( who ) {
			Leave( who, NULL, true );
			who->Damage( this, attacker, idVec3( 0.0f, 0.0f, 1.0f ), "damage_gib", 1.0f, INVALID_JOINT );
		}
	}
	if ( driver.GetEntity() ) {
		Leave( NULL, driver.GetEntity(), true );
	}
	Hide();
	PostEventMS( &EV_Remove, 100 );
}

/*
================
What who plays sees of it
================
*/
void idQuake4Vehicle::ShowCrosshair( idPlayer *player, const quake4VehicleSeat_t &seat ) const {
	player->Quake4Crosshair( seat.numGuns ? seat.guns[ seat.gun ].def->GetString( "mtr_crosshair" ) : "" );
}

void idQuake4Vehicle::DisplayEvent( const char *name ) {
	for ( int i = 0; i < MAX_RENDERENTITY_GUI; i++ ) {
		if ( renderEntity.gui[ i ] ) {
			renderEntity.gui[ i ]->HandleNamedEvent( name );
		}
	}
}

void idQuake4Vehicle::HudEvent( const char *name ) {
	if ( hud ) {
		hud->HandleNamedEvent( name );
	}
}

void idQuake4Vehicle::Impulse( idPlayer *player, int impulse ) {
	quake4VehicleSeat_t *seat = SeatOf( player );
	int gun;

	if ( !seat ) {
		return;
	}
	gun = seat->gun;
	switch ( impulse ) {
		case IMPULSE_14:
			gun++;
			break;
		case IMPULSE_15:
			gun--;
			break;
		case IMPULSE_40:
			AskToLeave( player );
			return;
		case IMPULSE_41:
			if ( seat->lampDef ) {
				seat->lamp.Turn( !seat->lamp.IsOn() );
				ShowMeshes( seat->lampDef->GetString( "flaresurface" ), seat->lamp.IsOn() );
				const char *sound = seat->lampDef->GetString( seat->lamp.IsOn() ? "snd_on" : "snd_off" );
				if ( sound[ 0 ] ) {
					StartSoundShader( declManager->FindSound( sound ), SND_CHANNEL_ANY, 0, false, NULL );
				}
			}
			return;
		default:
			if ( impulse >= IMPULSE_0 && impulse < IMPULSE_0 + seat->numGuns ) {
				gun = impulse - IMPULSE_0;
			}
			break;
	}
	if ( seat->numGuns < 2 ) {
		return;
	}
	gun = ( gun + seat->numGuns ) % seat->numGuns;
	if ( gun != seat->gun ) {
		seat->gun = gun;
		ShowCrosshair( player, *seat );
		if ( hud ) {
			hud->SetStateInt( "vehicle_weapon", gun + ( kind == VEHICLE_WALKER ? 2 : 0 ) );
			hud->HandleNamedEvent( "showWeapMsg" );
		}
	}
}

float idQuake4Vehicle::ZoomFov( const idPlayer *player ) const {
	const quake4VehicleSeat_t *seat = SeatOf( player );

	if ( !seat || !seat->numGuns || !( player->usercmd.buttons & BUTTON_ZOOM ) ) {
		return 0.0f;
	}
	return seat->guns[ seat->gun ].def->GetFloat( "zoomFov" );
}

void idQuake4Vehicle::DrawHud( idPlayer *player ) {
	const quake4VehicleSeat_t *seat = SeatOf( player );

	if ( !hud || !seat ) {
		return;
	}
	const bool lasts = hull.hull_max <= 0.0f || !fl.takedamage;
	const idEntity *guard = player->quake4Guard.GetEntity();
	hud->SetStateFloat( "vehicle_health", guard ? idMath::ClampFloat( 0.0f, 1.0f, (float)guard->health / Max( 1, guard->spawnArgs.GetInt( "health" ) ) ) : lasts ? 1.0f : idMath::ClampFloat( 0.0f, 1.0f, hullState.hull_health / hull.hull_max ) );
	hud->SetStateFloat( "vehicle_shield", hull.shield_max > 0.0f ? idMath::ClampFloat( 0.0f, 1.0f, hullState.hull_shield / hull.shield_max ) : 1.0f );
	hud->SetStateFloat( "vehicle_rotate", idMath::AngleNormalize180( HullAxis()[ 0 ].ToYaw() - seat->aim.yaw ) );
	hud->SetStateInt( "vehicle_weapon", seat->gun + ( kind == VEHICLE_WALKER ? 2 : 0 ) );
	if ( seat->numGuns ) {
		const quake4VehicleGun_t &gun = seat->guns[ seat->gun ];
		hud->SetStateFloat( "vehicle_weaponcharge", quake4_vehicle_gun_charge( &gun.works, &gun.state, gameLocal.time ) );
		hud->SetStateInt( "vehicle_weaponammo", gun.state.gun_left );
	}
	hud->StateChanged( gameLocal.realClientTime );
	hud->Redraw( gameLocal.realClientTime );
}

/*
================
Scripts
================
*/
void idQuake4Vehicle::Event_Lock( int on ) {
	locked = on != 0;
}

void idQuake4Vehicle::Event_IsLocked( void ) {
	idThread::ReturnFloat( locked ? 1.0f : 0.0f );
}

void idQuake4Vehicle::Event_EnableWeapon( void ) {
	noWeapons = false;
}

void idQuake4Vehicle::Event_DisableWeapon( void ) {
	noWeapons = true;
}

void idQuake4Vehicle::Event_EnableMovement( void ) {
	noMovement = false;
}

void idQuake4Vehicle::Event_DisableMovement( void ) {
	noMovement = true;
}

void idQuake4Vehicle::Event_ScriptedAnim( const char *animName, float blendFrames, float loop, float endWithIdle ) {
	const int anim = animator.GetAnim( animName );

	if ( !anim ) {
		gameLocal.DPrintf( "no '%s' for '%s' to play\n", animName, name.c_str() );
		return;
	}
	scriptedAnim = loop != 0.0f ? 2 : 1;
	scriptedIdle = endWithIdle != 0.0f;
	if ( loop != 0.0f ) {
		animator.CycleAnim( ANIMCHANNEL_ALL, anim, gameLocal.time, FRAME2MS( blendFrames ) );
	} else {
		animator.PlayAnim( ANIMCHANNEL_ALL, anim, gameLocal.time, FRAME2MS( blendFrames ) );
	}
	BecomeActive( TH_THINK | TH_ANIMATE );
}

void idQuake4Vehicle::Event_ScriptedDone( void ) {
	idThread::ReturnInt( scriptedAnim == 0 || animator.CurrentAnim( ANIMCHANNEL_ALL )->IsDone( gameLocal.time ) );
}

void idQuake4Vehicle::Event_SetHealth( float newHealth ) {
	hullState.hull_health = newHealth;
	fl.takedamage = newHealth > 0.0f && !spawnArgs.GetBool( "noDamage" );
	health = idMath::FtoiFast( Min( newHealth, 1000000.0f ) );
}

/*
===============================================================================

	func_vehicle_driver

===============================================================================
*/

CLASS_DECLARATION( idEntity, idQuake4Driver )
	EVENT( EV_Quake4DriverStart,	idQuake4Driver::Event_PostSpawn )
	EVENT( EV_Activate,				idQuake4Driver::Event_Activate )
	EVENT( EV_Quake4EnterVehicle,	idQuake4Driver::Event_EnterVehicle )
	EVENT( EV_Quake4ExitVehicle,	idQuake4Driver::Event_ExitVehicle )
	EVENT( EV_Quake4FireWeapon,		idQuake4Driver::Event_FireWeapon )
	EVENT( EV_Vehicle_LookAt,			idQuake4Driver::Event_LookAt )
	EVENT( EV_Vehicle_SetEnemy,				idQuake4Driver::Event_LookAt )
	EVENT( AI_ScriptedMove,			idQuake4Driver::Event_ScriptedMove )
	EVENT( EV_Vehicle_ScriptedDone,	idQuake4Driver::Event_ScriptedDone )
	EVENT( AI_ScriptedStop,			idQuake4Driver::Event_ScriptedStop )
END_CLASS

idQuake4Driver::idQuake4Driver() {
	fireGun = -1;
	fireUntil = 0;
}

void idQuake4Driver::Spawn( void ) {
	PostEventMS( &EV_Quake4DriverStart, 0 );
}

void idQuake4Driver::Save( idSaveGame *savefile ) const {
	vehicle.Save( savefile );
	place.Save( savefile );
	enemy.Save( savefile );
	savefile->WriteInt( fireGun );
	savefile->WriteInt( fireUntil );
}

void idQuake4Driver::Restore( idRestoreGame *savefile ) {
	vehicle.Restore( savefile );
	place.Restore( savefile );
	enemy.Restore( savefile );
	savefile->ReadInt( fireGun );
	savefile->ReadInt( fireUntil );
}

void idQuake4Driver::Left( void ) {
	vehicle = NULL;
}

void idQuake4Driver::Command( idQuake4Vehicle *in, const idVec3 &eye, float yaw, quake4VehicleCommand_t &command ) {
	idEntity *to = place.GetEntity();
	idEntity *at = enemy.GetEntity();

	if ( to ) {
		idVec3 way = to->GetPhysics()->GetOrigin() - in->GetPhysics()->GetOrigin();
		way.z = 0.0f;
		if ( way.LengthFast() < Max( 96.0f, to->spawnArgs.GetFloat( "min_distance", "128" ) ) ) {
			const bool leaves = to->spawnArgs.GetBool( "exit_vehicle" );
			place = to->targets.Num() ? to->targets[ gameLocal.random.RandomInt( to->targets.Num() ) ].GetEntity() : NULL;
			if ( leaves ) {
				in->Leave( NULL, this, true );
				return;
			}
		} else {
			const float off = idMath::AngleNormalize180( way.ToYaw() - yaw );
			// some of it even while it has yet to turn there, or it never would
			command.forward = to->spawnArgs.GetFloat( "throttle", "1" ) * ( idMath::Fabs( off ) < 60.0f ? 1.0f : 0.3f );
			command.aim = idAngles( 0.0f, way.ToYaw(), 0.0f );
			command.hasAim = true;
		}
	}
	if ( at ) {
		const idVec3 dir = at->GetPhysics()->GetAbsBounds().GetCenter() - eye;
		command.aim = dir.ToAngles();
		command.hasAim = true;
	}
	command.fire = gameLocal.time < fireUntil ? fireGun : -1;
}

void idQuake4Driver::Event_PostSpawn( void ) {
	for ( int i = 0; i < targets.Num(); i++ ) {
		if ( targets[ i ].GetEntity() && targets[ i ].GetEntity()->IsType( idQuake4Vehicle::Type ) ) {
			Event_EnterVehicle( targets[ i ].GetEntity() );
			return;
		}
	}
}

// what sets it off may be a place on its way
void idQuake4Driver::Event_Activate( idEntity *activator ) {
	for ( int i = 0; i < targets.Num(); i++ ) {
		if ( targets[ i ].GetEntity() && !targets[ i ].GetEntity()->IsType( idQuake4Vehicle::Type ) ) {
			place = targets[ i ].GetEntity();
			return;
		}
	}
}

void idQuake4Driver::Event_EnterVehicle( idEntity *ent ) {
	if ( !ent || !ent->IsType( idQuake4Vehicle::Type ) ) {
		return;
	}
	idQuake4Vehicle *into = static_cast<idQuake4Vehicle *>( ent );
	if ( vehicle.GetEntity() ) {
		vehicle.GetEntity()->Leave( NULL, this, true );
	}
	if ( into->Enter( NULL, this, true ) ) {
		vehicle = into;
	}
}

void idQuake4Driver::Event_ExitVehicle( float force ) {
	if ( vehicle.GetEntity() ) {
		vehicle.GetEntity()->Leave( NULL, this, true );
	}
}

void idQuake4Driver::Event_FireWeapon( float gun, float seconds ) {
	fireGun = idMath::FtoiFast( gun );
	fireUntil = gameLocal.time + Max( SEC2MS( seconds ), gameLocal.msec + 1 );
}

void idQuake4Driver::Event_LookAt( idEntity *ent ) {
	enemy = ent;
}

// a script sends it there, and it goes on from there as if something had set it off
void idQuake4Driver::Event_ScriptedMove( idEntity *dest, float minDist, float endWithIdle ) {
	place = dest;
}

void idQuake4Driver::Event_ScriptedDone( void ) {
	idThread::ReturnInt( !place.GetEntity() || !vehicle.GetEntity() );
}

void idQuake4Driver::Event_ScriptedStop( void ) {
	place = NULL;
}
