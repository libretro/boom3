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
#include "Mover.h"
#include "Moveable.h"
#include "Misc.h"

#include "gamesys/SysCvar.h"
#include "Fx.h"
#include "Target.h"
#include "ai/AI.h"

/***********************************************************************

	AI Events

***********************************************************************/

const idEventDef AI_FindEnemy( "findEnemy", "d", 'e' );
const idEventDef AI_FindEnemyAI( "findEnemyAI", "d", 'e' );
const idEventDef AI_FindEnemyInCombatNodes( "findEnemyInCombatNodes", NULL, 'e' );
const idEventDef AI_ClosestReachableEnemyOfEntity( "closestReachableEnemyOfEntity", "E", 'e' );
const idEventDef AI_HeardSound( "heardSound", "d", 'e' );
const idEventDef AI_SetEnemy( "setEnemy", "E" );
const idEventDef AI_ClearEnemy( "clearEnemy" );
const idEventDef AI_MuzzleFlash( "muzzleFlash", "s" );
const idEventDef AI_CreateMissile( "createMissile", "s", 'e' );
const idEventDef AI_AttackMissile( "attackMissile", "s", 'e' );
const idEventDef AI_FireMissileAtTarget( "fireMissileAtTarget", "ss", 'e' );
const idEventDef AI_LaunchMissile( "launchMissile", "vv", 'e' );
const idEventDef AI_LaunchProjectile( "launchProjectile", "s" );
const idEventDef AI_AttackMelee( "attackMelee", "s", 'd' );
const idEventDef AI_DirectDamage( "directDamage", "es" );
const idEventDef AI_RadiusDamageFromJoint( "radiusDamageFromJoint", "ss" );
const idEventDef AI_BeginAttack( "attackBegin", "s" );
const idEventDef AI_EndAttack( "attackEnd" );
const idEventDef AI_MeleeAttackToJoint( "meleeAttackToJoint", "ss", 'd' );
const idEventDef AI_RandomPath( "randomPath", NULL, 'e' );
const idEventDef AI_CanBecomeSolid( "canBecomeSolid", NULL, 'f' );
const idEventDef AI_BecomeSolid( "becomeSolid" );
const idEventDef AI_BecomeRagdoll( "becomeRagdoll", NULL, 'd' );
const idEventDef AI_StopRagdoll( "stopRagdoll" );
const idEventDef AI_SetHealth( "setHealth", "f" );
const idEventDef AI_GetHealth( "getHealth", NULL, 'f' );
const idEventDef AI_AllowDamage( "allowDamage" );
const idEventDef AI_IgnoreDamage( "ignoreDamage" );
const idEventDef AI_GetCurrentYaw( "getCurrentYaw", NULL, 'f' );
const idEventDef AI_TurnTo( "turnTo", "f" );
const idEventDef AI_TurnToPos( "turnToPos", "v" );
const idEventDef AI_TurnToEntity( "turnToEntity", "E" );
const idEventDef AI_MoveStatus( "moveStatus", NULL, 'd' );
const idEventDef AI_StopMove( "stopMove" );
const idEventDef AI_MoveToCover( "moveToCover" );
const idEventDef AI_MoveToEnemy( "moveToEnemy" );
const idEventDef AI_MoveToEnemyHeight( "moveToEnemyHeight" );
const idEventDef AI_MoveOutOfRange( "moveOutOfRange", "ef" );
const idEventDef AI_MoveToAttackPosition( "moveToAttackPosition", "es" );
const idEventDef AI_Wander( "wander" );
const idEventDef AI_MoveToEntity( "moveToEntity", "e" );
const idEventDef AI_MoveToPosition( "moveToPosition", "v" );
const idEventDef AI_SlideTo( "slideTo", "vf" );
const idEventDef AI_FacingIdeal( "facingIdeal", NULL, 'd' );
const idEventDef AI_FaceEnemy( "faceEnemy" );
const idEventDef AI_FaceEntity( "faceEntity", "E" );
const idEventDef AI_GetCombatNode( "getCombatNode", NULL, 'e' );
const idEventDef AI_EnemyInCombatCone( "enemyInCombatCone", "Ed", 'd' );
const idEventDef AI_WaitMove( "waitMove" );
const idEventDef AI_GetJumpVelocity( "getJumpVelocity", "vff", 'v' );
const idEventDef AI_EntityInAttackCone( "entityInAttackCone", "E", 'd' );
const idEventDef AI_CanSeeEntity( "canSee", "E", 'd' );
const idEventDef AI_SetTalkTarget( "setTalkTarget", "E" );
const idEventDef AI_GetTalkTarget( "getTalkTarget", NULL, 'e' );
const idEventDef AI_SetTalkState( "setTalkState", "d" );
const idEventDef AI_EnemyRange( "enemyRange", NULL, 'f' );
const idEventDef AI_EnemyRange2D( "enemyRange2D", NULL, 'f' );
const idEventDef AI_GetEnemy( "getEnemy", NULL, 'e' );
const idEventDef AI_GetEnemyPos( "getEnemyPos", NULL, 'v' );
const idEventDef AI_GetEnemyEyePos( "getEnemyEyePos", NULL, 'v' );
const idEventDef AI_PredictEnemyPos( "predictEnemyPos", "f", 'v' );
const idEventDef AI_CanHitEnemy( "canHitEnemy", NULL, 'd' );
const idEventDef AI_CanHitEnemyFromAnim( "canHitEnemyFromAnim", "s", 'd' );
const idEventDef AI_CanHitEnemyFromJoint( "canHitEnemyFromJoint", "s", 'd' );
const idEventDef AI_EnemyPositionValid( "enemyPositionValid", NULL, 'd' );
const idEventDef AI_ChargeAttack( "chargeAttack", "s" );
const idEventDef AI_TestChargeAttack( "testChargeAttack", NULL, 'f' );
const idEventDef AI_TestMoveToPosition( "testMoveToPosition", "v", 'd' );
const idEventDef AI_TestAnimMoveTowardEnemy( "testAnimMoveTowardEnemy", "s", 'd' );
const idEventDef AI_TestAnimMove( "testAnimMove", "s", 'd' );
const idEventDef AI_TestMeleeAttack( "testMeleeAttack", NULL, 'd' );
const idEventDef AI_TestAnimAttack( "testAnimAttack", "s", 'd' );
const idEventDef AI_Shrivel( "shrivel", "f" );
const idEventDef AI_Burn( "burn" );
const idEventDef AI_ClearBurn( "clearBurn" );
const idEventDef AI_PreBurn( "preBurn" );
const idEventDef AI_SetSmokeVisibility( "setSmokeVisibility", "dd" );
const idEventDef AI_NumSmokeEmitters( "numSmokeEmitters", NULL, 'd' );
const idEventDef AI_WaitAction( "waitAction", "s" );
const idEventDef AI_StopThinking( "stopThinking" );
const idEventDef AI_GetTurnDelta( "getTurnDelta", NULL, 'f' );
const idEventDef AI_GetMoveType( "getMoveType", NULL, 'd' );
const idEventDef AI_SetMoveType( "setMoveType", "d" );
const idEventDef AI_SaveMove( "saveMove" );
const idEventDef AI_RestoreMove( "restoreMove" );
const idEventDef AI_AllowMovement( "allowMovement", "f" );
const idEventDef AI_JumpFrame( "<jumpframe>" );
const idEventDef AI_EnableClip( "enableClip" );
const idEventDef AI_DisableClip( "disableClip" );
const idEventDef AI_EnableGravity( "enableGravity" );
const idEventDef AI_DisableGravity( "disableGravity" );
const idEventDef AI_EnableAFPush( "enableAFPush" );
const idEventDef AI_DisableAFPush( "disableAFPush" );
const idEventDef AI_SetFlySpeed( "setFlySpeed", "f" );
const idEventDef AI_SetFlyOffset( "setFlyOffset", "d" );
const idEventDef AI_ClearFlyOffset( "clearFlyOffset" );
const idEventDef AI_GetClosestHiddenTarget( "getClosestHiddenTarget", "s", 'e' );
const idEventDef AI_GetRandomTarget( "getRandomTarget", "s", 'e' );
const idEventDef AI_TravelDistanceToPoint( "travelDistanceToPoint", "v", 'f' );
const idEventDef AI_TravelDistanceToEntity( "travelDistanceToEntity", "e", 'f' );
const idEventDef AI_TravelDistanceBetweenPoints( "travelDistanceBetweenPoints", "vv", 'f' );
const idEventDef AI_TravelDistanceBetweenEntities( "travelDistanceBetweenEntities", "ee", 'f' );
const idEventDef AI_LookAtEntity( "lookAt", "Ef" );
const idEventDef AI_LookAtEnemy( "lookAtEnemy", "f" );
const idEventDef AI_SetJointMod( "setBoneMod", "d" );
const idEventDef AI_ThrowMoveable( "throwMoveable" );
const idEventDef AI_ThrowAF( "throwAF" );
const idEventDef AI_RealKill( "<kill>" );
const idEventDef AI_Kill( "kill" );
const idEventDef AI_WakeOnFlashlight( "wakeOnFlashlight", "d" );
const idEventDef AI_LocateEnemy( "locateEnemy" );
const idEventDef AI_KickObstacles( "kickObstacles", "Ef" );
const idEventDef AI_GetObstacle( "getObstacle", NULL, 'e' );
const idEventDef AI_PushPointIntoAAS( "pushPointIntoAAS", "v", 'v' );
const idEventDef AI_GetTurnRate( "getTurnRate", NULL, 'f' );
const idEventDef AI_SetTurnRate( "setTurnRate", "f" );
const idEventDef AI_AnimTurn( "animTurn", "f" );
const idEventDef AI_AllowHiddenMovement( "allowHiddenMovement", "d" );
const idEventDef AI_TriggerParticles( "triggerParticles", "s" );
const idEventDef AI_FindActorsInBounds( "findActorsInBounds", "vv", 'e' );
const idEventDef AI_CanReachPosition( "canReachPosition", "v", 'd' );
const idEventDef AI_CanReachEntity( "canReachEntity", "E", 'd' );
const idEventDef AI_CanReachEnemy( "canReachEnemy", NULL, 'd' );
const idEventDef AI_GetReachableEntityPosition( "getReachableEntityPosition", "e", 'v' );
const idEventDef AI_MoveToPositionDirect( "moveToPositionDirect", "v" );
const idEventDef AI_AvoidObstacles( "avoidObstacles", "d" );
const idEventDef AI_TriggerFX( "triggerFX", "ss" );
const idEventDef AI_StartEmitter( "startEmitter", "sss", 'e' );
const idEventDef AI_GetEmitter( "getEmitter", "s", 'e' );
const idEventDef AI_StopEmitter( "stopEmitter", "s" );


// Quake 4's, and those its characters' script has of what the def says
const idEventDef AI_Quake4Action( "quake4Action", NULL, 's' );
const idEventDef AI_Quake4Lock( "lockEnemyOrigin" );
const idEventDef AI_Quake4Chain( "quake4Chain", "dd" );
const idEventDef AI_Quake4Burst( "quake4Burst", NULL, 'd' );
const idEventDef AI_Quake4PhaseIn( "<quake4PhaseIn>" );
const idEventDef AI_Quake4Strike( "<quake4Strike>", "ss" );
const idEventDef AI_Quake4Spew( "<quake4Spew>", "d" );
const idEventDef AI_Quake4Volley( "<quake4Volley>", "sd" );
const idEventDef AI_Quake4RechargeShields( "rechargeShields", "f", 'f' );
const idEventDef AI_Quake4JointCrawl( "jointCrawlEffect", "sf" );
const idEventDef AI_Quake4Reach( "quake4Reach", NULL, 'f' );
const idEventDef AI_Quake4Follow( "quake4Follow", NULL, 'd' );
const idEventDef AI_Quake4LookAt( "lookAt_q4", "E" );
const idEventDef AI_Quake4SetMoveSpeed( "setMoveSpeed", "f" );
const idEventDef AI_Quake4EnableMovement( "enableMovement" );
const idEventDef AI_Quake4DisableMovement( "disableMovement" );
const idEventDef AI_Quake4EnableTarget( "enableTarget" );
const idEventDef AI_Quake4DisableTarget( "disableTarget" );
const idEventDef AI_Quake4EnableHeal( "enableHeal" );
const idEventDef AI_Quake4DisableHeal( "disableHeal" );
const idEventDef AI_Quake4TakePatient( "takePatient", "e" );
const idEventDef AI_Quake4Heal( "quake4Heal", "d", 'd' );
const idEventDef AI_Quake4Pace( "quake4Pace", "d", 'd' );
const idEventDef AI_Quake4Flashlight( "flashlight", "d" );
const idEventDef AI_Quake4Prey( "quake4Prey", NULL, 'e' );
const idEventDef AI_Quake4Tether( "quake4Tether", NULL, 'd' );
const idEventDef AI_Quake4Order( "quake4Order", "d", 'd' );
const idEventDef AI_Quake4Cover( "quake4Cover", "d", 'd' );
const idEventDef AI_Quake4Hide( "quake4Hide", "d", 'd' );
const idEventDef AI_Quake4CoverAnim( "quake4CoverAnim", NULL, 's' );
const idEventDef AI_Quake4OrderAnim( "quake4OrderAnim", NULL, 's' );
const idEventDef AI_Quake4OrderMove( "quake4OrderMove" );
const idEventDef AI_Quake4Calm( "quake4Calm", NULL, 's' );
const idEventDef AI_ForcePosture( "forcePosture", "d" );
const idEventDef AI_SetPassivePrefix( "setPassivePrefix", "s" );
const idEventDef AI_Quake4OrderFace( "quake4OrderFace" );
const idEventDef AI_Quake4OrderNear( "quake4OrderNear", NULL, 'd' );
const idEventDef AI_Quake4OrderDone( "quake4OrderDone" );
const idEventDef AI_Quake4RunKey( "quake4RunKey", "s" );
const idEventDef AI_Quake4Boss( "quake4Boss", NULL, 's' );
const idEventDef AI_Quake4BossStep( "quake4BossStep", "d" );
const idEventDef AI_Quake4Air( "quake4Air", NULL, 'd' );
const idEventDef AI_Quake4SetNextAction( "setNextAction", "s", 'f' );
const idEventDef AI_Quake4EnablePatternMode( "enablePatternMode" );
const idEventDef AI_Quake4AllowMoreSpawns( "allowMoreSpawns" );
const idEventDef AI_Quake4ToggleCornerState( "toggleCornerState", "f" );
const idEventDef AI_Quake4Separate( "separate" );
const idEventDef AI_Quake4ForceWalkMode( "forceWalkMode" );
const idEventDef AI_Quake4ForceLanding( "forceLanding" );
const idEventDef AI_Quake4ForceTakeoff( "forceTakeoff" );
const idEventDef AI_Quake4AllowAutopilot( "allowAutopilot", "f" );
const idEventDef AI_Quake4SetBattleStage( "setBattleStage", "f" );
const idEventDef AI_Quake4IsTethered( "isTethered", NULL, 'f' );
const idEventDef AI_Quake4IsWithinTether( "isWithinTether", NULL, 'f' );
const idEventDef AI_Quake4DisableDamage( "disableDamage" );
const idEventDef AI_Quake4RemoveUpdateSpawner( "removeUpdateSpawner" );
const idEventDef AI_Quake4SetScript( "setScript", "ss" );
const idEventDef AI_ScriptedJumpDown( "scriptedJumpDown", "f" );
const idEventDef AI_ScriptedAction( "scriptedAction", "ef" );
const idEventDef AI_ScriptedAnim( "scriptedAnim", "sfff" );
const idEventDef AI_ScriptedMove( "scriptedMove", "eff" );
const idEventDef AI_ScriptedFace( "scriptedFace", "ef" );
const idEventDef AI_ScriptedStop( "scriptedStop" );
const idEventDef AI_Speak( "speak", "s" );
const idEventDef AI_SpeakRandom( "speakRandom", "s" );
const idEventDef AI_SetLeader( "setLeader", "E" );
const idEventDef AI_GetLeader( "getLeader", NULL, 'e' );
const idEventDef AI_BecomePassive( "becomePassive", "f" );
const idEventDef AI_BecomeAggressive( "becomeAggressive" );
const idEventDef AI_SetUndying( "setUndying", "f" );
const idEventDef AI_TakeDamage( "takeDamage", "f" );

CLASS_DECLARATION( idActor, idAI )
	EVENT( AI_Quake4Action,						idAI::Event_Quake4Action )
	EVENT( AI_Quake4Lock,					idAI::Quake4Lock )
	EVENT( AI_Quake4Cover,						idAI::Event_Quake4Cover )
	EVENT( AI_Quake4Hide,						idAI::Event_Quake4Hide )
	EVENT( AI_Quake4CoverAnim,					idAI::Event_Quake4CoverAnim )
	EVENT( AI_Quake4Chain,					idAI::Event_Quake4Chain )
	EVENT( AI_Quake4Burst,					idAI::Event_Quake4Burst )
	EVENT( EV_IsMoving,						idAI::Event_Quake4IsMoving )
	EVENT( AI_Quake4PhaseIn,				idAI::Event_Quake4PhaseIn )
	EVENT( AI_Quake4Strike,					idAI::Event_Quake4Strike )
	EVENT( AI_Quake4Spew,					idAI::Event_Quake4Spew )
	EVENT( AI_Quake4Volley,					idAI::Event_Quake4Volley )
	EVENT( AI_Quake4RechargeShields,		idAI::Event_Quake4RechargeShields )
	EVENT( AI_Quake4JointCrawl,				idAI::Event_Quake4JointCrawl )
	EVENT( AI_Quake4Reach,						idAI::Event_Quake4Reach )
	EVENT( AI_Quake4Follow,						idAI::Event_Quake4Follow )
	EVENT( AI_Quake4Tether,						idAI::Event_Quake4Tether )
	EVENT( AI_Quake4LookAt,				idAI::Event_Quake4LookAt )
	EVENT( AI_Quake4SetMoveSpeed,		idAI::Event_Quake4SetMoveSpeed )
	EVENT( AI_Quake4EnableMovement,		idAI::Event_Quake4EnableMovement )
	EVENT( AI_Quake4DisableMovement,		idAI::Event_Quake4DisableMovement )
	EVENT( AI_Quake4EnableTarget,		idAI::Event_Quake4EnableTarget )
	EVENT( AI_Quake4DisableTarget,		idAI::Event_Quake4DisableTarget )
	EVENT( AI_Quake4EnableHeal,			idAI::Event_Quake4EnableHeal )
	EVENT( AI_Quake4DisableHeal,			idAI::Event_Quake4DisableHeal )
	EVENT( AI_Quake4TakePatient,			idAI::Event_Quake4TakePatient )
	EVENT( AI_Quake4Heal,				idAI::Event_Quake4Heal )
	EVENT( AI_Quake4Pace,				idAI::Event_Quake4Pace )
	EVENT( AI_Quake4Flashlight,			idAI::Event_Quake4Flashlight )
	EVENT( AI_Quake4Prey,						idAI::Event_Quake4Prey )
	EVENT( AI_Quake4Order,						idAI::Event_Quake4Order )
	EVENT( AI_Quake4Boss,					idAI::Event_Quake4Boss )
	EVENT( AI_Quake4BossStep,				idAI::Event_Quake4BossStep )
	EVENT( AI_Quake4Air,					idAI::Event_Quake4Air )
	EVENT( AI_Quake4SetNextAction,			idAI::Event_Quake4SetNextAction )
	EVENT( AI_Quake4EnablePatternMode,		idAI::Event_Quake4EnablePatternMode )
	EVENT( AI_Quake4AllowMoreSpawns,		idAI::Event_Quake4AllowMoreSpawns )
	EVENT( AI_Quake4ToggleCornerState,		idAI::Event_Quake4ToggleCornerState )
	EVENT( AI_Quake4Separate,				idAI::Event_Quake4Separate )
	EVENT( AI_Quake4ForceWalkMode,			idAI::Event_Quake4ForceWalkMode )
	EVENT( AI_Quake4ForceLanding,			idAI::Event_Quake4ForceLanding )
	EVENT( AI_Quake4ForceTakeoff,			idAI::Event_Quake4ForceTakeoff )
	EVENT( AI_Quake4AllowAutopilot,			idAI::Event_Quake4AllowAutopilot )
	EVENT( AI_Quake4SetBattleStage,			idAI::Event_Quake4SetBattleStage )
	EVENT( AI_Quake4IsTethered,				idAI::Event_Quake4IsTethered )
	EVENT( AI_Quake4IsWithinTether,			idAI::Event_Quake4IsWithinTether )
	EVENT( AI_Quake4DisableDamage,			idAI::Event_Quake4DisableDamage )
	EVENT( AI_Quake4RemoveUpdateSpawner,	idAI::Event_Remove )
	EVENT( AI_Quake4SetScript,				idAI::Event_Quake4SetScript )
	EVENT( AI_ScriptedJumpDown,				idAI::Event_ScriptedJumpDown )
	EVENT( AI_ScriptedAction,				idAI::Event_ScriptedAction )
	EVENT( AI_Quake4OrderAnim,					idAI::Event_Quake4OrderAnim )
	EVENT( AI_Quake4OrderMove,					idAI::Event_Quake4OrderMove )
	EVENT( AI_Quake4Calm,						idAI::Event_Quake4Calm )
	EVENT( AI_ForcePosture,						idAI::Event_ForcePosture )
	EVENT( AI_SetPassivePrefix,					idAI::Event_SetPassivePrefix )
	EVENT( AI_Quake4OrderFace,					idAI::Event_Quake4OrderFace )
	EVENT( AI_Quake4OrderNear,					idAI::Event_Quake4OrderNear )
	EVENT( AI_Quake4OrderDone,					idAI::Event_Quake4OrderDone )
	EVENT( AI_Quake4RunKey,						idAI::Event_Quake4RunKey )
	EVENT( AI_ScriptedAnim,						idAI::Event_ScriptedAnim )
	EVENT( AI_ScriptedMove,						idAI::Event_ScriptedMove )
	EVENT( AI_ScriptedFace,						idAI::Event_ScriptedFace )
	EVENT( AI_ScriptedStop,						idAI::Event_ScriptedStop )
	EVENT( AI_Speak,							idAI::Event_Speak )
	EVENT( AI_SpeakRandom,						idAI::Event_SpeakRandom )
	EVENT( AI_SetLeader,						idAI::Event_SetLeader )
	EVENT( AI_GetLeader,						idAI::Event_GetLeader )
	EVENT( AI_BecomePassive,					idAI::Event_BecomePassive )
	EVENT( AI_BecomeAggressive,					idAI::Event_BecomeAggressive )
	EVENT( AI_SetUndying,						idAI::Event_SetUndying )
	EVENT( AI_TakeDamage,						idAI::Event_TakeDamage )
	EVENT( EV_Activate,							idAI::Event_Activate )
	EVENT( EV_Touch,							idAI::Event_Touch )
	EVENT( AI_FindEnemy,						idAI::Event_FindEnemy )
	EVENT( AI_FindEnemyAI,						idAI::Event_FindEnemyAI )
	EVENT( AI_FindEnemyInCombatNodes,			idAI::Event_FindEnemyInCombatNodes )
	EVENT( AI_ClosestReachableEnemyOfEntity,	idAI::Event_ClosestReachableEnemyOfEntity )
	EVENT( AI_HeardSound,						idAI::Event_HeardSound )
	EVENT( AI_SetEnemy,							idAI::Event_SetEnemy )
	EVENT( AI_ClearEnemy,						idAI::Event_ClearEnemy )
	EVENT( AI_MuzzleFlash,						idAI::Event_MuzzleFlash )
	EVENT( AI_CreateMissile,					idAI::Event_CreateMissile )
	EVENT( AI_AttackMissile,					idAI::Event_AttackMissile )
	EVENT( AI_FireMissileAtTarget,				idAI::Event_FireMissileAtTarget )
	EVENT( AI_LaunchMissile,					idAI::Event_LaunchMissile )
	EVENT( AI_LaunchProjectile,					idAI::Event_LaunchProjectile )
	EVENT( AI_AttackMelee,						idAI::Event_AttackMelee )
	EVENT( AI_DirectDamage,						idAI::Event_DirectDamage )
	EVENT( AI_RadiusDamageFromJoint,			idAI::Event_RadiusDamageFromJoint )
	EVENT( AI_BeginAttack,						idAI::Event_BeginAttack )
	EVENT( AI_EndAttack,						idAI::Event_EndAttack )
	EVENT( AI_MeleeAttackToJoint,				idAI::Event_MeleeAttackToJoint )
	EVENT( AI_RandomPath,						idAI::Event_RandomPath )
	EVENT( AI_CanBecomeSolid,					idAI::Event_CanBecomeSolid )
	EVENT( AI_BecomeSolid,						idAI::Event_BecomeSolid )
	EVENT( EV_BecomeNonSolid,					idAI::Event_BecomeNonSolid )
	EVENT( AI_BecomeRagdoll,					idAI::Event_BecomeRagdoll )
	EVENT( AI_StopRagdoll,						idAI::Event_StopRagdoll )
	EVENT( AI_SetHealth,						idAI::Event_SetHealth )
	EVENT( AI_GetHealth,						idAI::Event_GetHealth )
	EVENT( AI_AllowDamage,						idAI::Event_AllowDamage )
	EVENT( AI_IgnoreDamage,						idAI::Event_IgnoreDamage )
	EVENT( AI_GetCurrentYaw,					idAI::Event_GetCurrentYaw )
	EVENT( AI_TurnTo,							idAI::Event_TurnTo )
	EVENT( AI_TurnToPos,						idAI::Event_TurnToPos )
	EVENT( AI_TurnToEntity,						idAI::Event_TurnToEntity )
	EVENT( AI_MoveStatus,						idAI::Event_MoveStatus )
	EVENT( AI_StopMove,							idAI::Event_StopMove )
	EVENT( AI_MoveToCover,						idAI::Event_MoveToCover )
	EVENT( AI_MoveToEnemy,						idAI::Event_MoveToEnemy )
	EVENT( AI_MoveToEnemyHeight,				idAI::Event_MoveToEnemyHeight )
	EVENT( AI_MoveOutOfRange,					idAI::Event_MoveOutOfRange )
	EVENT( AI_MoveToAttackPosition,				idAI::Event_MoveToAttackPosition )
	EVENT( AI_Wander,							idAI::Event_Wander )
	EVENT( AI_MoveToEntity,						idAI::Event_MoveToEntity )
	EVENT( AI_MoveToPosition,					idAI::Event_MoveToPosition )
	EVENT( AI_SlideTo,							idAI::Event_SlideTo )
	EVENT( AI_FacingIdeal,						idAI::Event_FacingIdeal )
	EVENT( AI_FaceEnemy,						idAI::Event_FaceEnemy )
	EVENT( AI_FaceEntity,						idAI::Event_FaceEntity )
	EVENT( AI_WaitAction,						idAI::Event_WaitAction )
	EVENT( AI_GetCombatNode,					idAI::Event_GetCombatNode )
	EVENT( AI_EnemyInCombatCone,				idAI::Event_EnemyInCombatCone )
	EVENT( AI_WaitMove,							idAI::Event_WaitMove )
	EVENT( AI_GetJumpVelocity,					idAI::Event_GetJumpVelocity )
	EVENT( AI_EntityInAttackCone,				idAI::Event_EntityInAttackCone )
	EVENT( AI_CanSeeEntity,						idAI::Event_CanSeeEntity )
	EVENT( AI_SetTalkTarget,					idAI::Event_SetTalkTarget )
	EVENT( AI_GetTalkTarget,					idAI::Event_GetTalkTarget )
	EVENT( AI_SetTalkState,						idAI::Event_SetTalkState )
	EVENT( AI_EnemyRange,						idAI::Event_EnemyRange )
	EVENT( AI_EnemyRange2D,						idAI::Event_EnemyRange2D )
	EVENT( AI_GetEnemy,							idAI::Event_GetEnemy )
	EVENT( AI_GetEnemyPos,						idAI::Event_GetEnemyPos )
	EVENT( AI_GetEnemyEyePos,					idAI::Event_GetEnemyEyePos )
	EVENT( AI_PredictEnemyPos,					idAI::Event_PredictEnemyPos )
	EVENT( AI_CanHitEnemy,						idAI::Event_CanHitEnemy )
	EVENT( AI_CanHitEnemyFromAnim,				idAI::Event_CanHitEnemyFromAnim )
	EVENT( AI_CanHitEnemyFromJoint,				idAI::Event_CanHitEnemyFromJoint )
	EVENT( AI_EnemyPositionValid,				idAI::Event_EnemyPositionValid )
	EVENT( AI_ChargeAttack,						idAI::Event_ChargeAttack )
	EVENT( AI_TestChargeAttack,					idAI::Event_TestChargeAttack )
	EVENT( AI_TestAnimMoveTowardEnemy,			idAI::Event_TestAnimMoveTowardEnemy )
	EVENT( AI_TestAnimMove,						idAI::Event_TestAnimMove )
	EVENT( AI_TestMoveToPosition,				idAI::Event_TestMoveToPosition )
	EVENT( AI_TestMeleeAttack,					idAI::Event_TestMeleeAttack )
	EVENT( AI_TestAnimAttack,					idAI::Event_TestAnimAttack )
	EVENT( AI_Shrivel,							idAI::Event_Shrivel )
	EVENT( AI_Burn,								idAI::Event_Burn )
	EVENT( AI_PreBurn,							idAI::Event_PreBurn )
	EVENT( AI_SetSmokeVisibility,				idAI::Event_SetSmokeVisibility )
	EVENT( AI_NumSmokeEmitters,					idAI::Event_NumSmokeEmitters )
	EVENT( AI_ClearBurn,						idAI::Event_ClearBurn )
	EVENT( AI_StopThinking,						idAI::Event_StopThinking )
	EVENT( AI_GetTurnDelta,						idAI::Event_GetTurnDelta )
	EVENT( AI_GetMoveType,						idAI::Event_GetMoveType )
	EVENT( AI_SetMoveType,						idAI::Event_SetMoveType )
	EVENT( AI_SaveMove,							idAI::Event_SaveMove )
	EVENT( AI_RestoreMove,						idAI::Event_RestoreMove )
	EVENT( AI_AllowMovement,					idAI::Event_AllowMovement )
	EVENT( AI_JumpFrame,						idAI::Event_JumpFrame )
	EVENT( AI_EnableClip,						idAI::Event_EnableClip )
	EVENT( AI_DisableClip,						idAI::Event_DisableClip )
	EVENT( AI_EnableGravity,					idAI::Event_EnableGravity )
	EVENT( AI_DisableGravity,					idAI::Event_DisableGravity )
	EVENT( AI_EnableAFPush,						idAI::Event_EnableAFPush )
	EVENT( AI_DisableAFPush,					idAI::Event_DisableAFPush )
	EVENT( AI_SetFlySpeed,						idAI::Event_SetFlySpeed )
	EVENT( AI_SetFlyOffset,						idAI::Event_SetFlyOffset )
	EVENT( AI_ClearFlyOffset,					idAI::Event_ClearFlyOffset )
	EVENT( AI_GetClosestHiddenTarget,			idAI::Event_GetClosestHiddenTarget )
	EVENT( AI_GetRandomTarget,					idAI::Event_GetRandomTarget )
	EVENT( AI_TravelDistanceToPoint,			idAI::Event_TravelDistanceToPoint )
	EVENT( AI_TravelDistanceToEntity,			idAI::Event_TravelDistanceToEntity )
	EVENT( AI_TravelDistanceBetweenPoints,		idAI::Event_TravelDistanceBetweenPoints )
	EVENT( AI_TravelDistanceBetweenEntities,	idAI::Event_TravelDistanceBetweenEntities )
	EVENT( AI_LookAtEntity,						idAI::Event_LookAtEntity )
	EVENT( AI_LookAtEnemy,						idAI::Event_LookAtEnemy )
	EVENT( AI_SetJointMod,						idAI::Event_SetJointMod )
	EVENT( AI_ThrowMoveable,					idAI::Event_ThrowMoveable )
	EVENT( AI_ThrowAF,							idAI::Event_ThrowAF )
	EVENT( EV_GetAngles,						idAI::Event_GetAngles )
	EVENT( EV_SetAngles,						idAI::Event_SetAngles )
	EVENT( AI_RealKill,							idAI::Event_RealKill )
	EVENT( AI_Kill,								idAI::Event_Kill )
	EVENT( AI_WakeOnFlashlight,					idAI::Event_WakeOnFlashlight )
	EVENT( AI_LocateEnemy,						idAI::Event_LocateEnemy )
	EVENT( AI_KickObstacles,					idAI::Event_KickObstacles )
	EVENT( AI_GetObstacle,						idAI::Event_GetObstacle )
	EVENT( AI_PushPointIntoAAS,					idAI::Event_PushPointIntoAAS )
	EVENT( AI_GetTurnRate,						idAI::Event_GetTurnRate )
	EVENT( AI_SetTurnRate,						idAI::Event_SetTurnRate )
	EVENT( AI_AnimTurn,							idAI::Event_AnimTurn )
	EVENT( AI_AllowHiddenMovement,				idAI::Event_AllowHiddenMovement )
	EVENT( AI_TriggerParticles,					idAI::Event_TriggerParticles )
	EVENT( AI_FindActorsInBounds,				idAI::Event_FindActorsInBounds )
	EVENT( AI_CanReachPosition,					idAI::Event_CanReachPosition )
	EVENT( AI_CanReachEntity,					idAI::Event_CanReachEntity )
	EVENT( AI_CanReachEnemy,					idAI::Event_CanReachEnemy )
	EVENT( AI_GetReachableEntityPosition,		idAI::Event_GetReachableEntityPosition )
	EVENT( AI_MoveToPositionDirect,				idAI::Event_MoveToPositionDirect )
	EVENT( AI_AvoidObstacles,					idAI::Event_AvoidObstacles )
	EVENT( AI_TriggerFX,						idAI::Event_TriggerFX )
	EVENT( AI_StartEmitter,						idAI::Event_StartEmitter )
	EVENT( AI_GetEmitter,						idAI::Event_GetEmitter )
	EVENT( AI_StopEmitter,						idAI::Event_StopEmitter )
END_CLASS

/*
=====================
idAI::Event_Activate
=====================
*/
void idAI::Event_Activate( idEntity *activator ) {
	Activate( activator );
}

/*
=====================
idAI::Event_Touch
=====================
*/
void idAI::Event_Touch( idEntity *other, trace_t *trace ) {
	if ( !enemy.GetEntity() && !other->fl.notarget && ( ReactionTo( other ) & ATTACK_ON_ACTIVATE ) ) {
		Activate( other );
	}
	AI_PUSHED = true;
}

/*
=====================
idAI::Event_FindEnemy
=====================
*/
void idAI::Event_FindEnemy( int useFOV ) {
	int			i;
	idEntity	*ent;
	idActor		*actor;
	idActor		*nearest = NULL;
	float		best = 0.0f;

	if ( gameLocal.InPlayerPVS( this ) ) {
		for ( i = 0; i < gameLocal.numClients ; i++ ) {
			ent = gameLocal.entities[ i ];

			if ( !ent || !ent->IsType( idActor::Type ) ) {
				continue;
			}

			actor = static_cast<idActor *>( ent );
			if ( ( actor->health <= 0 ) || !( ReactionTo( actor ) & ATTACK_ON_SIGHT ) ) {
				continue;
			}

			if ( CanSee( actor, useFOV != 0 ) ) {
				// of several players not always the first
				const float away = gameLocal.coop ? ( actor->GetPhysics()->GetOrigin() - GetPhysics()->GetOrigin() ).LengthSqr() : 0.0f;
				if ( !nearest || away < best ) {
					nearest = actor;
					best = away;
				}
				if ( !gameLocal.coop ) {
					break;
				}
			}
		}
	}

	idThread::ReturnEntity( nearest );
}

/*
=====================
idAI::Event_FindEnemyAI
=====================
*/
void idAI::Event_FindEnemyAI( int useFOV ) {
	idEntity	*ent;
	idActor		*actor;
	idActor		*bestEnemy;
	float		bestDist;
	float		dist;
	idVec3		delta;
	pvsHandle_t pvs;

	pvs = gameLocal.pvs.SetupCurrentPVS( GetPVSAreas(), GetNumPVSAreas() );

	bestDist = idMath::INFINITY;
	bestEnemy = NULL;
	for ( ent = gameLocal.activeEntities.Next(); ent != NULL; ent = ent->activeNode.Next() ) {
		if ( ent->fl.hidden || ent->fl.isDormant || !ent->IsType( idActor::Type ) ) {
			continue;
		}

		actor = static_cast<idActor *>( ent );
		if ( ( actor->health <= 0 ) || !( ReactionTo( actor ) & ATTACK_ON_SIGHT ) ) {
			continue;
		}

		if ( !gameLocal.pvs.InCurrentPVS( pvs, actor->GetPVSAreas(), actor->GetNumPVSAreas() ) ) {
			continue;
		}

		delta = physicsObj.GetOrigin() - actor->GetPhysics()->GetOrigin();
		dist = delta.LengthSqr();
		if ( ( dist < bestDist ) && CanSee( actor, useFOV != 0 ) ) {
			bestDist = dist;
			bestEnemy = actor;
		}
	}

	gameLocal.pvs.FreeCurrentPVS( pvs );
	idThread::ReturnEntity( bestEnemy );
}

/*
=====================
idAI::Event_FindEnemyInCombatNodes
=====================
*/
void idAI::Event_FindEnemyInCombatNodes( void ) {
	int				i, j;
	idCombatNode	*node;
	idEntity		*ent;
	idEntity		*targetEnt;
	idActor			*actor;

	if ( !gameLocal.InPlayerPVS( this ) ) {
		// don't locate the player when we're not in his PVS
		idThread::ReturnEntity( NULL );
		return;
	}

	for ( i = 0; i < gameLocal.numClients ; i++ ) {
		ent = gameLocal.entities[ i ];

		if ( !ent || !ent->IsType( idActor::Type ) ) {
			continue;
		}

		actor = static_cast<idActor *>( ent );
		if ( ( actor->health <= 0 ) || !( ReactionTo( actor ) & ATTACK_ON_SIGHT ) ) {
			continue;
		}

		for( j = 0; j < targets.Num(); j++ ) {
			targetEnt = targets[ j ].GetEntity();
			if ( !targetEnt || !targetEnt->IsType( idCombatNode::Type ) ) {
				continue;
			}

			node = static_cast<idCombatNode *>( targetEnt );
			if ( !node->IsDisabled() && node->EntityInView( actor, actor->GetPhysics()->GetOrigin() ) ) {
				idThread::ReturnEntity( actor );
				return;
			}
		}
	}

	idThread::ReturnEntity( NULL );
}

/*
=====================
idAI::Event_ClosestReachableEnemyOfEntity
=====================
*/
void idAI::Event_ClosestReachableEnemyOfEntity( idEntity *team_mate ) {
	idActor *actor;
	idActor *ent;
	idActor	*bestEnt;
	float	bestDistSquared;
	float	distSquared;
	idVec3	delta;
	int		areaNum;
	int		enemyAreaNum;
	aasPath_t path;

	if ( !team_mate->IsType( idActor::Type ) ) {
		gameLocal.Error( "Entity '%s' is not an AI character or player", team_mate->GetName() );
	}

	actor = static_cast<idActor *>( team_mate );

	const idVec3 &origin = physicsObj.GetOrigin();
	areaNum = PointReachableAreaNum( origin );

	bestDistSquared = idMath::INFINITY;
	bestEnt = NULL;
	for( ent = actor->enemyList.Next(); ent != NULL; ent = ent->enemyNode.Next() ) {
		if ( ent->fl.hidden ) {
			continue;
		}
		delta = ent->GetPhysics()->GetOrigin() - origin;
		distSquared = delta.LengthSqr();
		if ( distSquared < bestDistSquared ) {
			const idVec3 &enemyPos = ent->GetPhysics()->GetOrigin();
			enemyAreaNum = PointReachableAreaNum( enemyPos );
			if ( ( areaNum != 0 ) && PathToGoal( path, areaNum, origin, enemyAreaNum, enemyPos ) ) {
				bestEnt = ent;
				bestDistSquared = distSquared;
			}
		}
	}

	idThread::ReturnEntity( bestEnt );
}

/*
=====================
idAI::Event_HeardSound
=====================
*/
void idAI::Event_HeardSound( int ignore_team ) {
	// check if we heard any sounds in the last frame
	idActor	*actor = gameLocal.GetAlertEntity();
	if ( actor && ( !ignore_team || ( ReactionTo( actor ) & ATTACK_ON_SIGHT ) ) && gameLocal.InPlayerPVS( this ) ) {
		idVec3 pos = actor->GetPhysics()->GetOrigin();
		idVec3 org = physicsObj.GetOrigin();
		float dist = ( pos - org ).LengthSqr();
		if ( dist < Square( AI_HEARING_RANGE ) ) {
			idThread::ReturnEntity( actor );
			return;
		}
	}

	idThread::ReturnEntity( NULL );
}

/*
=====================
idAI::Event_SetEnemy
=====================
*/
void idAI::Event_SetEnemy( idEntity *ent ) {
	if ( !ent ) {
		ClearEnemy();
	} else if ( com_quake4 && !ent->IsType( idActor::Type ) ) {
		// a place to shoot at, for shots its script leads
		ClearEnemy();
	} else if ( !ent->IsType( idActor::Type ) ) {
		gameLocal.Error( "'%s' is not an idActor (player or ai controlled character)", ent->name.c_str() );
	} else {
		SetEnemy( static_cast<idActor *>( ent ) );
	}
}

/*
=====================
idAI::Event_ClearEnemy
=====================
*/
void idAI::Event_ClearEnemy( void ) {
	ClearEnemy();
}

/*
=====================
idAI::Event_MuzzleFlash
=====================
*/
void idAI::Event_MuzzleFlash( const char *jointname ) {
	idVec3	muzzle;
	idMat3	axis;

	GetMuzzle( jointname, muzzle, axis );
	TriggerWeaponEffects( muzzle );
}

/*
=====================
idAI::Event_CreateMissile
=====================
*/
void idAI::Event_CreateMissile( const char *jointname ) {
	idVec3 muzzle;
	idMat3 axis;

	if ( !projectileDef ) {
		gameLocal.Warning( "%s (%s) doesn't have a projectile specified", name.c_str(), GetEntityDefName() );
		return idThread::ReturnEntity( NULL );
	}

	GetMuzzle( jointname, muzzle, axis );
	CreateProjectile( muzzle, viewAxis[ 0 ] * physicsObj.GetGravityAxis() );
	if ( projectile.GetEntity() ) {
		if ( !jointname || !jointname[ 0 ] ) {
			projectile.GetEntity()->Bind( this, true );
		} else {
			projectile.GetEntity()->BindToJoint( this, jointname, true );
		}
	}
	idThread::ReturnEntity( projectile.GetEntity() );
}

/*
=====================
idAI::Event_AttackMissile
=====================
*/
void idAI::Event_AttackMissile( const char *jointname ) {
	idProjectile *proj;

	proj = LaunchProjectile( jointname, enemy.GetEntity(), true );
	idThread::ReturnEntity( proj );
}

/*
=====================
idAI::Event_FireMissileAtTarget
=====================
*/
void idAI::Event_FireMissileAtTarget( const char *jointname, const char *targetname ) {
	idEntity		*aent;
	idProjectile	*proj;

	aent = gameLocal.FindEntity( targetname );
	if ( !aent ) {
		gameLocal.Warning( "Entity '%s' not found for 'fireMissileAtTarget'", targetname );
	}

	proj = LaunchProjectile( jointname, aent, false );
	idThread::ReturnEntity( proj );
}

/*
=====================
idAI::Event_LaunchMissile
=====================
*/
void idAI::Event_LaunchMissile( const idVec3 &org, const idAngles &ang ) {
	idVec3		start;
	trace_t		tr;
	idBounds	projBounds;
	const idClipModel *projClip;
	idMat3		axis;
	float		distance;

	if ( !projectileDef ) {
		gameLocal.Warning( "%s (%s) doesn't have a projectile specified", name.c_str(), GetEntityDefName() );
		idThread::ReturnEntity( NULL );
		return;
	}

	axis = ang.ToMat3();
	if ( !projectile.GetEntity() ) {
		CreateProjectile( org, axis[ 0 ] );
	}

	// make sure the projectile starts inside the monster bounding box
	const idBounds &ownerBounds = physicsObj.GetAbsBounds();
	projClip = projectile.GetEntity()->GetPhysics()->GetClipModel();
	projBounds = projClip->GetBounds().Rotate( projClip->GetAxis() );

	// check if the owner bounds is bigger than the projectile bounds
	if ( ( ( ownerBounds[1][0] - ownerBounds[0][0] ) > ( projBounds[1][0] - projBounds[0][0] ) ) &&
		( ( ownerBounds[1][1] - ownerBounds[0][1] ) > ( projBounds[1][1] - projBounds[0][1] ) ) &&
		( ( ownerBounds[1][2] - ownerBounds[0][2] ) > ( projBounds[1][2] - projBounds[0][2] ) ) ) {
		if ( (ownerBounds - projBounds).RayIntersection( org, viewAxis[ 0 ], distance ) ) {
			start = org + distance * viewAxis[ 0 ];
		} else {
			start = ownerBounds.GetCenter();
		}
	} else {
		// projectile bounds bigger than the owner bounds, so just start it from the center
		start = ownerBounds.GetCenter();
	}

	gameLocal.clip.Translation( tr, start, org, projClip, projClip->GetAxis(), MASK_SHOT_RENDERMODEL, this );

	// launch the projectile
	idThread::ReturnEntity( projectile.GetEntity() );
	projectile.GetEntity()->Launch( tr.endpos, axis[ 0 ], vec3_origin );
	projectile = NULL;

	TriggerWeaponEffects( tr.endpos );

	lastAttackTime = gameLocal.time;
}

/*
=====================
idAI::Event_LaunchProjectile
=====================
*/
void idAI::Event_LaunchProjectile( const char *entityDefName ) {
	idVec3				muzzle, start, dir;
	const idDict		*projDef;
	idMat3				axis;
	const idClipModel	*projClip;
	idBounds			projBounds;
	trace_t				tr;
	idEntity			*ent;
	const char			*clsname;
	float				distance;
	idProjectile		*proj = NULL;

	projDef = gameLocal.FindEntityDefDict( entityDefName );

	gameLocal.SpawnEntityDef( *projDef, &ent, false );
	if ( !ent ) {
		clsname = projectileDef->GetString( "classname" );
		gameLocal.Error( "Could not spawn entityDef '%s'", clsname );
	}

	if ( !ent->IsType( idProjectile::Type ) ) {
		clsname = ent->GetClassname();
		gameLocal.Error( "'%s' is not an idProjectile", clsname );
	}
	proj = ( idProjectile * )ent;

	GetMuzzle( "pistol", muzzle, axis );
	proj->Create( this, muzzle, axis[0] );

	// make sure the projectile starts inside the monster bounding box
	const idBounds &ownerBounds = physicsObj.GetAbsBounds();
	projClip = proj->GetPhysics()->GetClipModel();
	projBounds = projClip->GetBounds().Rotate( projClip->GetAxis() );
	if ( (ownerBounds - projBounds).RayIntersection( muzzle, viewAxis[ 0 ], distance ) ) {
		start = muzzle + distance * viewAxis[ 0 ];
	} else {
		start = ownerBounds.GetCenter();
	}
	gameLocal.clip.Translation( tr, start, muzzle, projClip, projClip->GetAxis(), MASK_SHOT_RENDERMODEL, this );
	muzzle = tr.endpos;

	GetAimDir( muzzle, enemy.GetEntity(), this, dir );

	proj->Launch( muzzle, dir, vec3_origin );

	TriggerWeaponEffects( muzzle );
}

/*
=====================
idAI::Event_AttackMelee
=====================
*/
void idAI::Event_AttackMelee( const char *meleeDefName ) {
	bool hit;

	hit = AttackMelee( meleeDefName );
	idThread::ReturnInt( hit );
}

/*
=====================
idAI::Event_DirectDamage
=====================
*/
void idAI::Event_DirectDamage( idEntity *damageTarget, const char *damageDefName ) {
	DirectDamage( damageDefName, damageTarget );
}

/*
=====================
idAI::Event_RadiusDamageFromJoint
=====================
*/
void idAI::Event_RadiusDamageFromJoint( const char *jointname, const char *damageDefName ) {
	jointHandle_t joint;
	idVec3 org;
	idMat3 axis;

	if ( !jointname || !jointname[ 0 ] ) {
		org = physicsObj.GetOrigin();
	} else {
		joint = animator.GetJointHandle( jointname );
		if ( joint == INVALID_JOINT ) {
			gameLocal.Error( "Unknown joint '%s' on %s", jointname, GetEntityDefName() );
		}
		GetJointWorldTransform( joint, gameLocal.time, org, axis );
	}

	gameLocal.RadiusDamage( org, this, this, this, this, damageDefName );
}

/*
=====================
idAI::Event_RandomPath
=====================
*/
void idAI::Event_RandomPath( void ) {
	idPathCorner *path;

	path = idPathCorner::RandomPath( this, NULL );
	idThread::ReturnEntity( path );
}

/*
=====================
idAI::Event_BeginAttack
=====================
*/
void idAI::Event_BeginAttack( const char *name ) {
	BeginAttack( name );
}

/*
=====================
idAI::Event_EndAttack
=====================
*/
void idAI::Event_EndAttack( void ) {
	EndAttack();
}

/*
=====================
idAI::Event_MeleeAttackToJoint
=====================
*/
void idAI::Event_MeleeAttackToJoint( const char *jointname, const char *meleeDefName ) {
	jointHandle_t	joint;
	idVec3			start;
	idVec3			end;
	idMat3			axis;
	trace_t			trace;
	idEntity		*hitEnt;

	joint = animator.GetJointHandle( jointname );
	if ( joint == INVALID_JOINT ) {
		gameLocal.Error( "Unknown joint '%s' on %s", jointname, GetEntityDefName() );
	}
	animator.GetJointTransform( joint, gameLocal.time, end, axis );
	end = physicsObj.GetOrigin() + ( end + modelOffset ) * viewAxis * physicsObj.GetGravityAxis();
	start = GetEyePosition();

	if ( ai_debugMove.GetBool() ) {
		gameRenderWorld->DebugLine( colorYellow, start, end, gameLocal.msec );
	}

	gameLocal.clip.TranslationEntities( trace, start, end, NULL, mat3_identity, MASK_SHOT_BOUNDINGBOX, this );
	if ( trace.fraction < 1.0f ) {
		hitEnt = gameLocal.GetTraceEntity( trace );
		if ( hitEnt && hitEnt->IsType( idActor::Type ) ) {
			DirectDamage( meleeDefName, hitEnt );
			idThread::ReturnInt( true );
			return;
		}
	}

	idThread::ReturnInt( false );
}

/*
=====================
idAI::Event_CanBecomeSolid
=====================
*/
void idAI::Event_CanBecomeSolid( void ) {
	int			i;
	int			num;
	bool		returnValue = true;
	idEntity *	hit;
	idClipModel *cm;
	idClipModel *clipModels[ MAX_GENTITIES ];

	num = gameLocal.clip.ClipModelsTouchingBounds( physicsObj.GetAbsBounds(), MASK_MONSTERSOLID, clipModels, MAX_GENTITIES );
	for ( i = 0; i < num; i++ ) {
		cm = clipModels[ i ];

		// don't check render entities
		if ( cm->IsRenderModel() ) {
			continue;
		}

		hit = cm->GetEntity();
		if ( ( hit == this ) || !hit->fl.takedamage ) {
			continue;
		}

		if ( (spawnClearMoveables && hit->IsType( idMoveable::Type )) || (hit->IsType( idBarrel::Type ) || hit->IsType( idExplodingBarrel::Type) ) ) {
			idVec3 push;
			push = hit->GetPhysics()->GetOrigin() - GetPhysics()->GetOrigin();
			push.z = 30.f;
			push.NormalizeFast();
			if ( (idMath::Fabs(push.x) < 0.15f) && (idMath::Fabs(push.y) < 0.15f) ) {
				push.x = 10.f; push.y = 10.f; push.z = 15.f;
				push.NormalizeFast();
			}
			push *= 300.f;
			hit->GetPhysics()->SetLinearVelocity( push );
		}

		if ( physicsObj.ClipContents( cm ) )
			returnValue = false;
	}

	idThread::ReturnFloat( returnValue );
}

/*
=====================
idAI::Event_BecomeSolid
=====================
*/
void idAI::Event_BecomeSolid( void ) {
	physicsObj.EnableClip();
	if ( spawnArgs.GetBool( "big_monster" ) ) {
		physicsObj.SetContents( 0 );
	} else if ( use_combat_bbox ) {
		physicsObj.SetContents( CONTENTS_BODY|CONTENTS_SOLID );
	} else {
		physicsObj.SetContents( CONTENTS_BODY );
	}
	physicsObj.GetClipModel()->Link( gameLocal.clip );
	fl.takedamage = !spawnArgs.GetBool( "noDamage" );
}

/*
=====================
idAI::Event_BecomeNonSolid
=====================
*/
void idAI::Event_BecomeNonSolid( void ) {
	fl.takedamage = false;
	physicsObj.SetContents( 0 );
	physicsObj.GetClipModel()->Unlink();
}

/*
=====================
idAI::Event_BecomeRagdoll
=====================
*/
void idAI::Event_BecomeRagdoll( void ) {
	bool result;

	result = StartRagdoll();
	idThread::ReturnInt( result );
}

/*
=====================
idAI::Event_StopRagdoll
=====================
*/
void idAI::Event_StopRagdoll( void ) {
	StopRagdoll();

	// set back the monster physics
	SetPhysics( &physicsObj );
}

/*
=====================
idAI::Event_SetHealth
=====================
*/
void idAI::Event_SetHealth( float newHealth ) {
	health = newHealth;
	fl.takedamage = true;
	if ( health > 0 ) {
		AI_DEAD = false;
	} else {
		AI_DEAD = true;
	}
}

/*
=====================
idAI::Event_GetHealth
=====================
*/
void idAI::Event_GetHealth( void ) {
	idThread::ReturnFloat( health );
}

/*
=====================
idAI::Event_AllowDamage
=====================
*/
void idAI::Event_AllowDamage( void ) {
	fl.takedamage = true;
}

/*
=====================
idAI::Event_IgnoreDamage
=====================
*/
void idAI::Event_IgnoreDamage( void ) {
	fl.takedamage = false;
}

/*
=====================
idAI::Event_GetCurrentYaw
=====================
*/
void idAI::Event_GetCurrentYaw( void ) {
	idThread::ReturnFloat( current_yaw );
}

/*
=====================
idAI::Event_TurnTo
=====================
*/
void idAI::Event_TurnTo( float angle ) {
	TurnToward( angle );
}

/*
=====================
idAI::Event_TurnToPos
=====================
*/
void idAI::Event_TurnToPos( const idVec3 &pos ) {
	TurnToward( pos );
}

/*
=====================
idAI::Event_TurnToEntity
=====================
*/
void idAI::Event_TurnToEntity( idEntity *ent ) {
	if ( ent ) {
		TurnToward( ent->GetPhysics()->GetOrigin() );
	}
}

/*
=====================
idAI::Event_MoveStatus
=====================
*/
void idAI::Event_MoveStatus( void ) {
	idThread::ReturnInt( move.moveStatus );
}

/*
=====================
idAI::Event_StopMove
=====================
*/
void idAI::Event_StopMove( void ) {
	StopMove( MOVE_STATUS_DONE );
}

/*
=====================
idAI::Event_MoveToCover
=====================
*/
void idAI::Event_MoveToCover( void ) {
	idActor *enemyEnt = enemy.GetEntity();

	StopMove( MOVE_STATUS_DEST_NOT_FOUND );
	if ( !enemyEnt || !MoveToCover( enemyEnt, lastVisibleEnemyPos ) ) {
		return;
	}
}

/*
=====================
idAI::Event_MoveToEnemy
=====================
*/
void idAI::Event_MoveToEnemy( void ) {
	StopMove( MOVE_STATUS_DEST_NOT_FOUND );
	if ( !enemy.GetEntity() || !MoveToEnemy() ) {
		return;
	}
}

/*
=====================
idAI::Event_MoveToEnemyHeight
=====================
*/
void idAI::Event_MoveToEnemyHeight( void ) {
	StopMove( MOVE_STATUS_DEST_NOT_FOUND );
	MoveToEnemyHeight();
}

/*
=====================
idAI::Event_MoveOutOfRange
=====================
*/
void idAI::Event_MoveOutOfRange( idEntity *entity, float range ) {
	StopMove( MOVE_STATUS_DEST_NOT_FOUND );
	MoveOutOfRange( entity, range );
}

/*
=====================
idAI::Event_MoveToAttackPosition
=====================
*/
void idAI::Event_MoveToAttackPosition( idEntity *entity, const char *attack_anim ) {
	int anim;

	StopMove( MOVE_STATUS_DEST_NOT_FOUND );

	anim = GetAnim( ANIMCHANNEL_LEGS, attack_anim );
	if ( !anim ) {
		gameLocal.Error( "Unknown anim '%s'", attack_anim );
	}

	MoveToAttackPosition( entity, anim );
}

/*
=====================
idAI::Event_MoveToEntity
=====================
*/
void idAI::Event_MoveToEntity( idEntity *ent ) {
	StopMove( MOVE_STATUS_DEST_NOT_FOUND );
	if ( ent ) {
		MoveToEntity( ent );
	}
}

/*
=====================
idAI::Event_MoveToPosition
=====================
*/
void idAI::Event_MoveToPosition( const idVec3 &pos ) {
	StopMove( MOVE_STATUS_DONE );
	MoveToPosition( pos );
}

/*
=====================
idAI::Event_SlideTo
=====================
*/
void idAI::Event_SlideTo( const idVec3 &pos, float time ) {
	SlideToPosition( pos, time );
}
/*
=====================
idAI::Event_Wander
=====================
*/
void idAI::Event_Wander( void ) {
	WanderAround();
}

/*
=====================
idAI::Event_FacingIdeal
=====================
*/
void idAI::Event_FacingIdeal( void ) {
	bool facing = FacingIdeal();
	idThread::ReturnInt( facing );
}

/*
=====================
idAI::Event_FaceEnemy
=====================
*/
void idAI::Event_FaceEnemy( void ) {
	FaceEnemy();
}

/*
=====================
idAI::Event_FaceEntity
=====================
*/
void idAI::Event_FaceEntity( idEntity *ent ) {
	FaceEntity( ent );
}

/*
=====================
idAI::Event_WaitAction
=====================
*/
void idAI::Event_WaitAction( const char *waitForState ) {
	if ( idThread::BeginMultiFrameEvent( this, &AI_WaitAction ) ) {
		SetWaitState( waitForState );
	}

	if ( !WaitState() ) {
		idThread::EndMultiFrameEvent( this, &AI_WaitAction );
	}
}

/*
=====================
idAI::Event_GetCombatNode
=====================
*/
void idAI::Event_GetCombatNode( void ) {
	int				i;
	float			dist;
	idEntity		*targetEnt;
	idCombatNode	*node;
	float			bestDist;
	idCombatNode	*bestNode;
	idActor			*enemyEnt = enemy.GetEntity();

	if ( !targets.Num() ) {
		// no combat nodes
		idThread::ReturnEntity( NULL );
		return;
	}

	if ( !enemyEnt || !EnemyPositionValid() ) {
		// don't return a combat node if we don't have an enemy or
		// if we can see he's not in the last place we saw him

		if ( team == 0 ) {
			// find the closest attack node to the player
			bestNode = NULL;
			const idVec3 &myPos = physicsObj.GetOrigin();
			const idVec3 &playerPos = gameLocal.GetLocalPlayer()->GetPhysics()->GetOrigin();

			bestDist = ( myPos - playerPos ).LengthSqr();

			for( i = 0; i < targets.Num(); i++ ) {
				targetEnt = targets[ i ].GetEntity();
				if ( !targetEnt || !targetEnt->IsType( idCombatNode::Type ) ) {
					continue;
				}

				node = static_cast<idCombatNode *>( targetEnt );
				if ( !node->IsDisabled() ) {
					idVec3 org = node->GetPhysics()->GetOrigin();
					dist = ( playerPos - org ).LengthSqr();
					if ( dist < bestDist ) {
						bestNode = node;
						bestDist = dist;
					}
				}
			}

			idThread::ReturnEntity( bestNode );
			return;
		}

		idThread::ReturnEntity( NULL );
		return;
	}

	// find the closest attack node that can see our enemy and is closer than our enemy
	bestNode = NULL;
	const idVec3 &myPos = physicsObj.GetOrigin();
	bestDist = ( myPos - lastVisibleEnemyPos ).LengthSqr();
	for( i = 0; i < targets.Num(); i++ ) {
		targetEnt = targets[ i ].GetEntity();
		if ( !targetEnt || !targetEnt->IsType( idCombatNode::Type ) ) {
			continue;
		}

		node = static_cast<idCombatNode *>( targetEnt );
		if ( !node->IsDisabled() && node->EntityInView( enemyEnt, lastVisibleEnemyPos ) ) {
			idVec3 org = node->GetPhysics()->GetOrigin();
			dist = ( myPos - org ).LengthSqr();
			if ( dist < bestDist ) {
				bestNode = node;
				bestDist = dist;
			}
		}
	}

	idThread::ReturnEntity( bestNode );
}

/*
=====================
idAI::Event_EnemyInCombatCone
=====================
*/
void idAI::Event_EnemyInCombatCone( idEntity *ent, int use_current_enemy_location ) {
	idCombatNode	*node;
	bool			result;
	idActor			*enemyEnt = enemy.GetEntity();

	if ( !targets.Num() ) {
		// no combat nodes
		idThread::ReturnInt( false );
		return;
	}

	if ( !enemyEnt ) {
		// have to have an enemy
		idThread::ReturnInt( false );
		return;
	}

	if ( !ent || !ent->IsType( idCombatNode::Type ) ) {
		// not a combat node
		idThread::ReturnInt( false );
		return;
	}

	//Allow the level designers define attack nodes that the enemy should never leave.
	//This is different that the turrent type combat nodes because they can play an animation
	if(ent->spawnArgs.GetBool("neverLeave", "0")) {
		idThread::ReturnInt( true );
		return;
	}

	node = static_cast<idCombatNode *>( ent );
	if ( use_current_enemy_location ) {
		const idVec3 &pos = enemyEnt->GetPhysics()->GetOrigin();
		result = node->EntityInView( enemyEnt, pos );
	} else {
		result = node->EntityInView( enemyEnt, lastVisibleEnemyPos );
	}

	idThread::ReturnInt( result );
}

/*
=====================
idAI::Event_WaitMove
=====================
*/
void idAI::Event_WaitMove( void ) {
	idThread::BeginMultiFrameEvent( this, &AI_WaitMove );

	if ( MoveDone() ) {
		idThread::EndMultiFrameEvent( this, &AI_WaitMove );
	}
}

/*
=====================
idAI::Event_GetJumpVelocity
=====================
*/
void idAI::Event_GetJumpVelocity( const idVec3 &pos, float speed, float max_height ) {
	idVec3 start;
	idVec3 end;
	idVec3 dir;
	float dist;
	bool result;
	idEntity *enemyEnt = enemy.GetEntity();

	if ( !enemyEnt ) {
		idThread::ReturnVector( vec3_zero );
		return;
	}

	if ( speed <= 0.0f ) {
		gameLocal.Error( "Invalid speed.  speed must be > 0." );
	}

	start = physicsObj.GetOrigin();
	end = pos;
	dir = end - start;
	dist = dir.Normalize();
	if ( dist > 16.0f ) {
		dist -= 16.0f;
		end -= dir * 16.0f;
	}

	result = PredictTrajectory( start, end, speed, physicsObj.GetGravity(), physicsObj.GetClipModel(), MASK_MONSTERSOLID, max_height, this, enemyEnt, ai_debugMove.GetBool() ? 4000 : 0, dir );
	if ( result ) {
		idThread::ReturnVector( dir * speed );
	} else {
		idThread::ReturnVector( vec3_zero );
	}
}

/*
=====================
idAI::Event_EntityInAttackCone
=====================
*/
void idAI::Event_EntityInAttackCone( idEntity *ent ) {
	float	attack_cone;
	idVec3	delta;
	float	yaw;
	float	relYaw;

	if ( !ent ) {
		idThread::ReturnInt( false );
		return;
	}

	delta = ent->GetPhysics()->GetOrigin() - GetEyePosition();

	// get our gravity normal
	const idVec3 &gravityDir = GetPhysics()->GetGravityNormal();

	// infinite vertical vision, so project it onto our orientation plane
	delta -= gravityDir * ( gravityDir * delta );

	delta.Normalize();
	yaw = delta.ToYaw();

	attack_cone = spawnArgs.GetFloat( "attack_cone", "70" );
	relYaw = idMath::AngleNormalize180( ideal_yaw - yaw );
	if ( idMath::Fabs( relYaw ) < ( attack_cone * 0.5f ) ) {
		idThread::ReturnInt( true );
	} else {
		idThread::ReturnInt( false );
	}
}

/*
=====================
idAI::Event_CanSeeEntity
=====================
*/
void idAI::Event_CanSeeEntity( idEntity *ent ) {
	if ( !ent ) {
		idThread::ReturnInt( false );
		return;
	}

	bool cansee = CanSee( ent, false );
	idThread::ReturnInt( cansee );
}

/*
=====================
idAI::Event_SetTalkTarget
=====================
*/
void idAI::Event_SetTalkTarget( idEntity *target ) {
	if ( target && !target->IsType( idActor::Type ) ) {
		gameLocal.Error( "Cannot set talk target to '%s'.  Not a character or player.", target->GetName() );
	}
	talkTarget = static_cast<idActor *>( target );
	if ( target ) {
		AI_TALK = true;
	} else {
		AI_TALK = false;
	}
}

/*
=====================
idAI::Event_GetTalkTarget
=====================
*/
void idAI::Event_GetTalkTarget( void ) {
	idThread::ReturnEntity( talkTarget.GetEntity() );
}

/*
================
idAI::Event_SetTalkState
================
*/
void idAI::Event_SetTalkState( int state ) {
	if ( com_quake4 ) {
		// it has two more: 3 has it follow whoever speaks to it, or stop, and
		// 5 is another kind of busy
		quake4Mind.mind_follows = state == 3;
		state = state < 3 ? state : state == 3 ? TALK_OK : TALK_BUSY;
	}
	if ( ( state < 0 ) || ( state >= NUM_TALK_STATES ) ) {
		gameLocal.Error( "Invalid talk state (%d)", state );
	}

	talk_state = static_cast<talkState_t>( state );
}

/*
=====================
idAI::Event_EnemyRange
=====================
*/
void idAI::Event_EnemyRange( void ) {
	float dist;
	idActor *enemyEnt = enemy.GetEntity();

	if ( enemyEnt ) {
		dist = ( enemyEnt->GetPhysics()->GetOrigin() - GetPhysics()->GetOrigin() ).Length();
	} else {
		// Just some really high number
		dist = idMath::INFINITY;
	}

	idThread::ReturnFloat( dist );
}

/*
=====================
idAI::Event_EnemyRange2D
=====================
*/
void idAI::Event_EnemyRange2D( void ) {
	float dist;
	idActor *enemyEnt = enemy.GetEntity();

	if ( enemyEnt ) {
		dist = ( enemyEnt->GetPhysics()->GetOrigin().ToVec2() - GetPhysics()->GetOrigin().ToVec2() ).Length();
	} else {
		// Just some really high number
		dist = idMath::INFINITY;
	}

	idThread::ReturnFloat( dist );
}

/*
=====================
idAI::Event_GetEnemy
=====================
*/
void idAI::Event_GetEnemy( void ) {
	idThread::ReturnEntity( enemy.GetEntity() );
}

/*
=====================
idAI::Event_GetEnemyPos
=====================
*/
void idAI::Event_GetEnemyPos( void ) {
	idThread::ReturnVector( lastVisibleEnemyPos );
}

/*
=====================
idAI::Event_GetEnemyEyePos
=====================
*/
void idAI::Event_GetEnemyEyePos( void ) {
	idThread::ReturnVector( lastVisibleEnemyPos + lastVisibleEnemyEyeOffset );
}

/*
=====================
idAI::Event_PredictEnemyPos
=====================
*/
void idAI::Event_PredictEnemyPos( float time ) {
	predictedPath_t path;
	idActor *enemyEnt = enemy.GetEntity();

	// if no enemy set
	if ( !enemyEnt ) {
		idThread::ReturnVector( physicsObj.GetOrigin() );
		return;
	}

	// predict the enemy movement
	idAI::PredictPath( enemyEnt, aas, lastVisibleEnemyPos, enemyEnt->GetPhysics()->GetLinearVelocity(), SEC2MS( time ), SEC2MS( time ), ( move.moveType == MOVETYPE_FLY ) ? SE_BLOCKED : ( SE_BLOCKED | SE_ENTER_LEDGE_AREA ), path );

	idThread::ReturnVector( path.endPos );
}

/*
=====================
idAI::Event_CanHitEnemy
=====================
*/
void idAI::Event_CanHitEnemy( void ) {
	trace_t	tr;
	idEntity *hit;

	idActor *enemyEnt = enemy.GetEntity();
	if ( !AI_ENEMY_VISIBLE || !enemyEnt ) {
		idThread::ReturnInt( false );
		return;
	}

	// don't check twice per frame
	if ( gameLocal.time == lastHitCheckTime ) {
		idThread::ReturnInt( lastHitCheckResult );
		return;
	}

	lastHitCheckTime = gameLocal.time;

	idVec3 toPos = enemyEnt->GetEyePosition();
	idVec3 eye = GetEyePosition();
	idVec3 dir;

	// expand the ray out as far as possible so we can detect anything behind the enemy
	dir = toPos - eye;
	dir.Normalize();
	toPos = eye + dir * MAX_WORLD_SIZE;
	gameLocal.clip.TracePoint( tr, eye, toPos, MASK_SHOT_BOUNDINGBOX, this );
	hit = gameLocal.GetTraceEntity( tr );
	if ( tr.fraction >= 1.0f || ( hit == enemyEnt ) ) {
		lastHitCheckResult = true;
	} else if ( ( tr.fraction < 1.0f ) && ( hit->IsType( idAI::Type ) ) &&
		( static_cast<idAI *>( hit )->team != team ) ) {
		lastHitCheckResult = true;
	} else {
		lastHitCheckResult = false;
	}

	idThread::ReturnInt( lastHitCheckResult );
}

/*
=====================
idAI::Event_CanHitEnemyFromAnim
=====================
*/
void idAI::Event_CanHitEnemyFromAnim( const char *animname ) {
	int		anim;
	idVec3	dir;
	idVec3	local_dir;
	idVec3	fromPos;
	idMat3	axis;
	idVec3	start;
	trace_t	tr;
	float	distance;

	idActor *enemyEnt = enemy.GetEntity();
	if ( !AI_ENEMY_VISIBLE || !enemyEnt ) {
		idThread::ReturnInt( false );
		return;
	}

	anim = GetAnim( ANIMCHANNEL_LEGS, animname );
	if ( !anim ) {
		idThread::ReturnInt( false );
		return;
	}

	// just do a ray test if close enough
	if ( enemyEnt->GetPhysics()->GetAbsBounds().IntersectsBounds( physicsObj.GetAbsBounds().Expand( 16.0f ) ) ) {
		Event_CanHitEnemy();
		return;
	}

	// calculate the world transform of the launch position
	const idVec3 &org = physicsObj.GetOrigin();
	dir = lastVisibleEnemyPos - org;
	physicsObj.GetGravityAxis().ProjectVector( dir, local_dir );
	local_dir.z = 0.0f;
	local_dir.ToVec2().Normalize();
	axis = local_dir.ToMat3();
	fromPos = physicsObj.GetOrigin() + missileLaunchOffset[ anim ] * axis;

	if ( projectileClipModel == NULL ) {
		CreateProjectileClipModel();
	}

	// check if the owner bounds is bigger than the projectile bounds
	const idBounds &ownerBounds = physicsObj.GetAbsBounds();
	const idBounds &projBounds = projectileClipModel->GetBounds();
	if ( ( ( ownerBounds[1][0] - ownerBounds[0][0] ) > ( projBounds[1][0] - projBounds[0][0] ) ) &&
		( ( ownerBounds[1][1] - ownerBounds[0][1] ) > ( projBounds[1][1] - projBounds[0][1] ) ) &&
		( ( ownerBounds[1][2] - ownerBounds[0][2] ) > ( projBounds[1][2] - projBounds[0][2] ) ) ) {
		if ( (ownerBounds - projBounds).RayIntersection( org, viewAxis[ 0 ], distance ) ) {
			start = org + distance * viewAxis[ 0 ];
		} else {
			start = ownerBounds.GetCenter();
		}
	} else {
		// projectile bounds bigger than the owner bounds, so just start it from the center
		start = ownerBounds.GetCenter();
	}

	gameLocal.clip.Translation( tr, start, fromPos, projectileClipModel, mat3_identity, MASK_SHOT_RENDERMODEL, this );
	fromPos = tr.endpos;

	if ( GetAimDir( fromPos, enemy.GetEntity(), this, dir ) ) {
		idThread::ReturnInt( true );
	} else {
		idThread::ReturnInt( false );
	}
}

/*
=====================
idAI::Event_CanHitEnemyFromJoint
=====================
*/
void idAI::Event_CanHitEnemyFromJoint( const char *jointname ) {
	trace_t	tr;
	idVec3	muzzle;
	idMat3	axis;
	idVec3	start;
	float	distance;

	idActor *enemyEnt = enemy.GetEntity();
	if ( !AI_ENEMY_VISIBLE || !enemyEnt ) {
		idThread::ReturnInt( false );
		return;
	}

	// don't check twice per frame
	if ( gameLocal.time == lastHitCheckTime ) {
		idThread::ReturnInt( lastHitCheckResult );
		return;
	}

	lastHitCheckTime = gameLocal.time;

	const idVec3 &org = physicsObj.GetOrigin();
	idVec3 toPos = enemyEnt->GetEyePosition();
	jointHandle_t joint = animator.GetJointHandle( jointname );
	if ( joint == INVALID_JOINT ) {
		gameLocal.Error( "Unknown joint '%s' on %s", jointname, GetEntityDefName() );
	}
	animator.GetJointTransform( joint, gameLocal.time, muzzle, axis );
	muzzle = org + ( muzzle + modelOffset ) * viewAxis * physicsObj.GetGravityAxis();

	if ( projectileClipModel == NULL ) {
		CreateProjectileClipModel();
	}

	// check if the owner bounds is bigger than the projectile bounds
	const idBounds &ownerBounds = physicsObj.GetAbsBounds();
	const idBounds &projBounds = projectileClipModel->GetBounds();
	if ( ( ( ownerBounds[1][0] - ownerBounds[0][0] ) > ( projBounds[1][0] - projBounds[0][0] ) ) &&
		( ( ownerBounds[1][1] - ownerBounds[0][1] ) > ( projBounds[1][1] - projBounds[0][1] ) ) &&
		( ( ownerBounds[1][2] - ownerBounds[0][2] ) > ( projBounds[1][2] - projBounds[0][2] ) ) ) {
		if ( (ownerBounds - projBounds).RayIntersection( org, viewAxis[ 0 ], distance ) ) {
			start = org + distance * viewAxis[ 0 ];
		} else {
			start = ownerBounds.GetCenter();
		}
	} else {
		// projectile bounds bigger than the owner bounds, so just start it from the center
		start = ownerBounds.GetCenter();
	}

	gameLocal.clip.Translation( tr, start, muzzle, projectileClipModel, mat3_identity, MASK_SHOT_BOUNDINGBOX, this );
	muzzle = tr.endpos;

	gameLocal.clip.Translation( tr, muzzle, toPos, projectileClipModel, mat3_identity, MASK_SHOT_BOUNDINGBOX, this );
	if ( tr.fraction >= 1.0f || ( gameLocal.GetTraceEntity( tr ) == enemyEnt ) ) {
		lastHitCheckResult = true;
	} else {
		lastHitCheckResult = false;
	}

	idThread::ReturnInt( lastHitCheckResult );
}

/*
=====================
idAI::Event_EnemyPositionValid
=====================
*/
void idAI::Event_EnemyPositionValid( void ) {
	bool result;

	result = EnemyPositionValid();
	idThread::ReturnInt( result );
}

/*
=====================
idAI::Event_ChargeAttack
=====================
*/
void idAI::Event_ChargeAttack( const char *damageDef ) {
	idActor *enemyEnt = enemy.GetEntity();

	StopMove( MOVE_STATUS_DEST_NOT_FOUND );
	if ( enemyEnt ) {
		idVec3 enemyOrg;

		if ( move.moveType == MOVETYPE_FLY ) {
			// position destination so that we're in the enemy's view
			enemyOrg = enemyEnt->GetEyePosition();
			enemyOrg -= enemyEnt->GetPhysics()->GetGravityNormal() * fly_offset;
		} else {
			enemyOrg = enemyEnt->GetPhysics()->GetOrigin();
		}

		BeginAttack( damageDef );
		DirectMoveToPosition( enemyOrg );
		TurnToward( enemyOrg );
	}
}

/*
=====================
idAI::Event_TestChargeAttack
=====================
*/
void idAI::Event_TestChargeAttack( void ) {
	idActor *enemyEnt = enemy.GetEntity();
	predictedPath_t path;
	idVec3 end;

	if ( !enemyEnt ) {
		idThread::ReturnFloat( 0.0f );
		return;
	}

	if ( move.moveType == MOVETYPE_FLY ) {
		// position destination so that we're in the enemy's view
		end = enemyEnt->GetEyePosition();
		end -= enemyEnt->GetPhysics()->GetGravityNormal() * fly_offset;
	} else {
		end = enemyEnt->GetPhysics()->GetOrigin();
	}

	idAI::PredictPath( this, aas, physicsObj.GetOrigin(), end - physicsObj.GetOrigin(), 1000, 1000, ( move.moveType == MOVETYPE_FLY ) ? SE_BLOCKED : ( SE_ENTER_OBSTACLE | SE_BLOCKED | SE_ENTER_LEDGE_AREA ), path );

	if ( ai_debugMove.GetBool() ) {
		gameRenderWorld->DebugLine( colorGreen, physicsObj.GetOrigin(), end, gameLocal.msec );
		gameRenderWorld->DebugBounds( path.endEvent == 0 ? colorYellow : colorRed, physicsObj.GetBounds(), end, gameLocal.msec );
	}

	if ( ( path.endEvent == 0 ) || ( path.blockingEntity == enemyEnt ) ) {
		idVec3 delta = end - physicsObj.GetOrigin();
		float time = delta.LengthFast();
		idThread::ReturnFloat( time );
	} else {
		idThread::ReturnFloat( 0.0f );
	}
}

/*
=====================
idAI::Event_TestAnimMoveTowardEnemy
=====================
*/
void idAI::Event_TestAnimMoveTowardEnemy( const char *animname ) {
	int				anim;
	predictedPath_t path;
	idVec3			moveVec;
	float			yaw;
	idVec3			delta;
	idActor			*enemyEnt;

	enemyEnt = enemy.GetEntity();
	if ( !enemyEnt ) {
		idThread::ReturnInt( false );
		return;
	}

	anim = GetAnim( ANIMCHANNEL_LEGS, animname );
	if ( !anim ) {
		gameLocal.DWarning( "missing '%s' animation on '%s' (%s)", animname, name.c_str(), GetEntityDefName() );
		idThread::ReturnInt( false );
		return;
	}

	delta = enemyEnt->GetPhysics()->GetOrigin() - physicsObj.GetOrigin();
	yaw = delta.ToYaw();

	moveVec = animator.TotalMovementDelta( anim ) * idAngles( 0.0f, yaw, 0.0f ).ToMat3() * physicsObj.GetGravityAxis();
	idAI::PredictPath( this, aas, physicsObj.GetOrigin(), moveVec, 1000, 1000, ( move.moveType == MOVETYPE_FLY ) ? SE_BLOCKED : ( SE_ENTER_OBSTACLE | SE_BLOCKED | SE_ENTER_LEDGE_AREA ), path );

	if ( ai_debugMove.GetBool() ) {
		gameRenderWorld->DebugLine( colorGreen, physicsObj.GetOrigin(), physicsObj.GetOrigin() + moveVec, gameLocal.msec );
		gameRenderWorld->DebugBounds( path.endEvent == 0 ? colorYellow : colorRed, physicsObj.GetBounds(), physicsObj.GetOrigin() + moveVec, gameLocal.msec );
	}

	idThread::ReturnInt( path.endEvent == 0 );
}

/*
=====================
idAI::Event_TestAnimMove
=====================
*/
void idAI::Event_TestAnimMove( const char *animname ) {
	int				anim;
	predictedPath_t path;
	idVec3			moveVec;

	anim = GetAnim( ANIMCHANNEL_LEGS, animname );
	if ( !anim ) {
		gameLocal.DWarning( "missing '%s' animation on '%s' (%s)", animname, name.c_str(), GetEntityDefName() );
		idThread::ReturnInt( false );
		return;
	}

	moveVec = animator.TotalMovementDelta( anim ) * idAngles( 0.0f, ideal_yaw, 0.0f ).ToMat3() * physicsObj.GetGravityAxis();
	idAI::PredictPath( this, aas, physicsObj.GetOrigin(), moveVec, 1000, 1000, ( move.moveType == MOVETYPE_FLY ) ? SE_BLOCKED : ( SE_ENTER_OBSTACLE | SE_BLOCKED | SE_ENTER_LEDGE_AREA ), path );

	if ( ai_debugMove.GetBool() ) {
		gameRenderWorld->DebugLine( colorGreen, physicsObj.GetOrigin(), physicsObj.GetOrigin() + moveVec, gameLocal.msec );
		gameRenderWorld->DebugBounds( path.endEvent == 0 ? colorYellow : colorRed, physicsObj.GetBounds(), physicsObj.GetOrigin() + moveVec, gameLocal.msec );
	}

	idThread::ReturnInt( path.endEvent == 0 );
}

/*
=====================
idAI::Event_TestMoveToPosition
=====================
*/
void idAI::Event_TestMoveToPosition( const idVec3 &position ) {
	predictedPath_t path;

	idAI::PredictPath( this, aas, physicsObj.GetOrigin(), position - physicsObj.GetOrigin(), 1000, 1000, ( move.moveType == MOVETYPE_FLY ) ? SE_BLOCKED : ( SE_ENTER_OBSTACLE | SE_BLOCKED | SE_ENTER_LEDGE_AREA ), path );

	if ( ai_debugMove.GetBool() ) {
		gameRenderWorld->DebugLine( colorGreen, physicsObj.GetOrigin(), position, gameLocal.msec );
		gameRenderWorld->DebugBounds( colorYellow, physicsObj.GetBounds(), position, gameLocal.msec );
		if ( path.endEvent ) {
			gameRenderWorld->DebugBounds( colorRed, physicsObj.GetBounds(), path.endPos, gameLocal.msec );
		}
	}

	idThread::ReturnInt( path.endEvent == 0 );
}

/*
=====================
idAI::Event_TestMeleeAttack
=====================
*/
void idAI::Event_TestMeleeAttack( void ) {
	bool result = TestMelee();
	idThread::ReturnInt( result );
}

/*
=====================
idAI::Event_TestAnimAttack
=====================
*/
void idAI::Event_TestAnimAttack( const char *animname ) {
	int				anim;
	predictedPath_t path;

	anim = GetAnim( ANIMCHANNEL_LEGS, animname );
	if ( !anim ) {
		gameLocal.DWarning( "missing '%s' animation on '%s' (%s)", animname, name.c_str(), GetEntityDefName() );
		idThread::ReturnInt( false );
		return;
	}

	idAI::PredictPath( this, aas, physicsObj.GetOrigin(), animator.TotalMovementDelta( anim ), 1000, 1000, ( move.moveType == MOVETYPE_FLY ) ? SE_BLOCKED : ( SE_ENTER_OBSTACLE | SE_BLOCKED | SE_ENTER_LEDGE_AREA ), path );

	idThread::ReturnInt( path.blockingEntity && ( path.blockingEntity == enemy.GetEntity() ) );
}

/*
=====================
idAI::Event_Shrivel
=====================
*/
void idAI::Event_Shrivel( float shrivel_time ) {
	float t;

	if ( idThread::BeginMultiFrameEvent( this, &AI_Shrivel ) ) {
		if ( shrivel_time <= 0.0f ) {
			idThread::EndMultiFrameEvent( this, &AI_Shrivel );
			return;
		}

		shrivel_rate = 0.001f / shrivel_time;
		shrivel_start = gameLocal.time;
	}

	t = ( gameLocal.time - shrivel_start ) * shrivel_rate;
	if ( t > 0.25f ) {
		renderEntity.noShadow = true;
	}
	if ( t > 1.0f ) {
		t = 1.0f;
		idThread::EndMultiFrameEvent( this, &AI_Shrivel );
	}

	renderEntity.shaderParms[ SHADERPARM_MD5_SKINSCALE ] = 1.0f - t * 0.5f;
	UpdateVisuals();
}

/*
=====================
idAI::Event_PreBurn
=====================
*/
void idAI::Event_PreBurn( void ) {
	// No grabbing after the burn has started!
	noGrab = true;
	// for now this just turns shadows off
	renderEntity.noShadow = true;
}

/*
=====================
idAI::Event_Burn
=====================
*/
void idAI::Event_Burn( void ) {
	renderEntity.shaderParms[ SHADERPARM_TIME_OF_DEATH ] = gameLocal.time * 0.001f;
	SpawnParticles( "smoke_burnParticleSystem" );
	UpdateVisuals();
}

/*
=====================
idAI::Event_ClearBurn
=====================
*/
void idAI::Event_ClearBurn( void ) {
	renderEntity.noShadow = spawnArgs.GetBool( "noshadows" );
	renderEntity.shaderParms[ SHADERPARM_TIME_OF_DEATH ] = 0.0f;
	UpdateVisuals();
}

/*
=====================
idAI::Event_SetSmokeVisibility
=====================
*/
void idAI::Event_SetSmokeVisibility( int num, int on ) {
	int i;
	int time;

	if ( num >= particles.Num() ) {
		gameLocal.Warning( "Particle #%d out of range (%d particles) on entity '%s'", num, particles.Num(), name.c_str() );
		return;
	}

	if ( on != 0 ) {
		time = gameLocal.time;
		BecomeActive( TH_UPDATEPARTICLES );
	} else {
		time = 0;
	}

	if ( num >= 0 ) {
		particles[ num ].time = time;
	} else {
		for ( i = 0; i < particles.Num(); i++ ) {
			particles[ i ].time = time;
		}
	}

	UpdateVisuals();
}

/*
=====================
idAI::Event_NumSmokeEmitters
=====================
*/
void idAI::Event_NumSmokeEmitters( void ) {
	idThread::ReturnInt( particles.Num() );
}

/*
=====================
idAI::Event_StopThinking
=====================
*/
void idAI::Event_StopThinking( void ) {
	BecomeInactive( TH_THINK );
	idThread *thread = idThread::CurrentThread();
	if ( thread ) {
		thread->DoneProcessing();
	}
}

/*
=====================
idAI::Event_GetTurnDelta
=====================
*/
void idAI::Event_GetTurnDelta( void ) {
	float amount;

	if ( turnRate ) {
		amount = idMath::AngleNormalize180( ideal_yaw - current_yaw );
		idThread::ReturnFloat( amount );
	} else {
		idThread::ReturnFloat( 0.0f );
	}
}

/*
=====================
idAI::Event_GetMoveType
=====================
*/
void idAI::Event_GetMoveType( void ) {
	idThread::ReturnInt( move.moveType );
}

/*
=====================
idAI::Event_SetMoveTypes
=====================
*/
void idAI::Event_SetMoveType( int moveType ) {
	if ( ( moveType < 0 ) || ( moveType >= NUM_MOVETYPES ) ) {
		gameLocal.Error( "Invalid movetype %d", moveType );
	}

	move.moveType = static_cast<moveType_t>( moveType );
	if ( move.moveType == MOVETYPE_FLY ) {
		travelFlags = TFL_WALK|TFL_AIR|TFL_FLY;
	} else {
		travelFlags = TFL_WALK|TFL_AIR;
	}
}

/*
=====================
idAI::Event_SaveMove
=====================
*/
void idAI::Event_SaveMove( void ) {
	savedMove = move;
}

/*
=====================
idAI::Event_RestoreMove
=====================
*/
void idAI::Event_RestoreMove( void ) {
	idVec3 goalPos;
	idVec3 dest;

	switch( savedMove.moveCommand ) {
	case MOVE_NONE :
		StopMove( savedMove.moveStatus );
		break;

	case MOVE_FACE_ENEMY :
		FaceEnemy();
		break;

	case MOVE_FACE_ENTITY :
		FaceEntity( savedMove.goalEntity.GetEntity() );
		break;

	case MOVE_TO_ENEMY :
		MoveToEnemy();
		break;

	case MOVE_TO_ENEMYHEIGHT :
		MoveToEnemyHeight();
		break;

	case MOVE_TO_ENTITY :
		MoveToEntity( savedMove.goalEntity.GetEntity() );
		break;

	case MOVE_OUT_OF_RANGE :
		MoveOutOfRange( savedMove.goalEntity.GetEntity(), savedMove.range );
		break;

	case MOVE_TO_ATTACK_POSITION :
		MoveToAttackPosition( savedMove.goalEntity.GetEntity(), savedMove.anim );
		break;

	case MOVE_TO_COVER :
		MoveToCover( savedMove.goalEntity.GetEntity(), lastVisibleEnemyPos );
		break;

	case MOVE_TO_POSITION :
		MoveToPosition( savedMove.moveDest );
		break;

	case MOVE_TO_POSITION_DIRECT :
		DirectMoveToPosition( savedMove.moveDest );
		break;

	case MOVE_SLIDE_TO_POSITION :
		SlideToPosition( savedMove.moveDest, savedMove.duration );
		break;

	case MOVE_WANDER :
		WanderAround();
		break;
	}

	if ( GetMovePos( goalPos ) ) {
		CheckObstacleAvoidance( goalPos, dest );
	}
}

/*
=====================
idAI::Event_AllowMovement
=====================
*/
void idAI::Event_AllowMovement( float flag ) {
	allowMove = ( flag != 0.0f );
}

/*
=====================
idAI::Event_JumpFrame
=====================
*/
void idAI::Event_JumpFrame( void ) {
	AI_JUMP = true;
}

/*
=====================
idAI::Event_EnableClip
=====================
*/
void idAI::Event_EnableClip( void ) {
	physicsObj.SetClipMask( MASK_MONSTERSOLID );
	disableGravity = false;
}

/*
=====================
idAI::Event_DisableClip
=====================
*/
void idAI::Event_DisableClip( void ) {
	physicsObj.SetClipMask( 0 );
	disableGravity = true;
}

/*
=====================
idAI::Event_EnableGravity
=====================
*/
void idAI::Event_EnableGravity( void ) {
	disableGravity = false;
}

/*
=====================
idAI::Event_DisableGravity
=====================
*/
void idAI::Event_DisableGravity( void ) {
	disableGravity = true;
}

/*
=====================
idAI::Event_EnableAFPush
=====================
*/
void idAI::Event_EnableAFPush( void ) {
	af_push_moveables = true;
}

/*
=====================
idAI::Event_DisableAFPush
=====================
*/
void idAI::Event_DisableAFPush( void ) {
	af_push_moveables = false;
}

/*
=====================
idAI::Event_SetFlySpeed
=====================
*/
void idAI::Event_SetFlySpeed( float speed ) {
	if ( move.speed == fly_speed ) {
		move.speed = speed;
	}
	fly_speed = speed;
}

/*
================
idAI::Event_SetFlyOffset
================
*/
void idAI::Event_SetFlyOffset( int offset ) {
	fly_offset = offset;
}

/*
================
idAI::Event_ClearFlyOffset
================
*/
void idAI::Event_ClearFlyOffset( void ) {
	spawnArgs.GetInt( "fly_offset",	"0", fly_offset );
}

/*
=====================
idAI::Event_GetClosestHiddenTarget
=====================
*/
void idAI::Event_GetClosestHiddenTarget( const char *type ) {
	int	i;
	idEntity *ent;
	idEntity *bestEnt;
	float time;
	float bestTime;
	const idVec3 &org = physicsObj.GetOrigin();
	idActor *enemyEnt = enemy.GetEntity();

	if ( !enemyEnt ) {
		// no enemy to hide from
		idThread::ReturnEntity( NULL );
		return;
	}

	if ( targets.Num() == 1 ) {
		ent = targets[ 0 ].GetEntity();
		if ( ent && idStr::Cmp( ent->GetEntityDefName(), type ) == 0 ) {
			if ( !EntityCanSeePos( enemyEnt, lastVisibleEnemyPos, ent->GetPhysics()->GetOrigin() ) ) {
				idThread::ReturnEntity( ent );
				return;
			}
		}
		idThread::ReturnEntity( NULL );
		return;
	}

	bestEnt = NULL;
	bestTime = idMath::INFINITY;
	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent && idStr::Cmp( ent->GetEntityDefName(), type ) == 0 ) {
			const idVec3 &destOrg = ent->GetPhysics()->GetOrigin();
			time = TravelDistance( org, destOrg );
			if ( ( time >= 0.0f ) && ( time < bestTime ) ) {
				if ( !EntityCanSeePos( enemyEnt, lastVisibleEnemyPos, destOrg ) ) {
					bestEnt = ent;
					bestTime = time;
				}
			}
		}
	}
	idThread::ReturnEntity( bestEnt );
}

/*
=====================
idAI::Event_GetRandomTarget
=====================
*/
void idAI::Event_GetRandomTarget( const char *type ) {
	int	i;
	int	num;
	int which;
	idEntity *ent;
	idEntity *ents[ MAX_GENTITIES ];

	num = 0;
	for( i = 0; i < targets.Num(); i++ ) {
		ent = targets[ i ].GetEntity();
		if ( ent && idStr::Cmp( ent->GetEntityDefName(), type ) == 0 ) {
			ents[ num++ ] = ent;
			if ( num >= MAX_GENTITIES ) {
				break;
			}
		}
	}

	if ( !num ) {
		idThread::ReturnEntity( NULL );
		return;
	}

	which = gameLocal.random.RandomInt( num );
	idThread::ReturnEntity( ents[ which ] );
}

/*
================
idAI::Event_TravelDistanceToPoint
================
*/
void idAI::Event_TravelDistanceToPoint( const idVec3 &pos ) {
	float time;

	time = TravelDistance( physicsObj.GetOrigin(), pos );
	idThread::ReturnFloat( time );
}

/*
================
idAI::Event_TravelDistanceToEntity
================
*/
void idAI::Event_TravelDistanceToEntity( idEntity *ent ) {
	float time;

	time = TravelDistance( physicsObj.GetOrigin(), ent->GetPhysics()->GetOrigin() );
	idThread::ReturnFloat( time );
}

/*
================
idAI::Event_TravelDistanceBetweenPoints
================
*/
void idAI::Event_TravelDistanceBetweenPoints( const idVec3 &source, const idVec3 &dest ) {
	float time;

	time = TravelDistance( source, dest );
	idThread::ReturnFloat( time );
}

/*
================
idAI::Event_TravelDistanceBetweenEntities
================
*/
void idAI::Event_TravelDistanceBetweenEntities( idEntity *source, idEntity *dest ) {
	float time;

	assert( source );
	assert( dest );
	time = TravelDistance( source->GetPhysics()->GetOrigin(), dest->GetPhysics()->GetOrigin() );
	idThread::ReturnFloat( time );
}

/*
=====================
idAI::Event_LookAtEntity
=====================
*/
void idAI::Event_LookAtEntity( idEntity *ent, float duration ) {
	if ( ent == this ) {
		ent = NULL;
	}

	if ( ( ent != focusEntity.GetEntity() ) || ( focusTime < gameLocal.time ) ) {
		focusEntity	= ent;
		alignHeadTime = gameLocal.time;
		forceAlignHeadTime = gameLocal.time + SEC2MS( 1 );
		blink_time = 0;
	}

	focusTime = gameLocal.time + SEC2MS( duration );
}

/*
=====================
idAI::Event_LookAtEnemy
=====================
*/
void idAI::Event_LookAtEnemy( float duration ) {
	idActor *enemyEnt;

	enemyEnt = enemy.GetEntity();
	if ( ( enemyEnt != focusEntity.GetEntity() ) || ( focusTime < gameLocal.time ) ) {
		focusEntity	= enemyEnt;
		alignHeadTime = gameLocal.time;
		forceAlignHeadTime = gameLocal.time + SEC2MS( 1 );
		blink_time = 0;
	}

	focusTime = gameLocal.time + SEC2MS( duration );
}

/*
===============
idAI::Event_SetJointMod
===============
*/
void idAI::Event_SetJointMod( int allow ) {
	allowJointMod = ( allow != 0 );
}

/*
================
idAI::Event_ThrowMoveable
================
*/
void idAI::Event_ThrowMoveable( void ) {
	idEntity *ent;
	idEntity *moveable = NULL;

	for ( ent = GetNextTeamEntity(); ent != NULL; ent = ent->GetNextTeamEntity() ) {
		if ( ent->GetBindMaster() == this && ent->IsType( idMoveable::Type ) ) {
			moveable = ent;
			break;
		}
	}
	if ( moveable ) {
		moveable->Unbind();
		moveable->PostEventMS( &EV_SetOwner, 200, 0 );
	}
}

/*
================
idAI::Event_ThrowAF
================
*/
void idAI::Event_ThrowAF( void ) {
	idEntity *ent;
	idEntity *af = NULL;

	for ( ent = GetNextTeamEntity(); ent != NULL; ent = ent->GetNextTeamEntity() ) {
		if ( ent->GetBindMaster() == this && ent->IsType( idAFEntity_Base::Type ) ) {
			af = ent;
			break;
		}
	}
	if ( af ) {
		af->Unbind();
		af->PostEventMS( &EV_SetOwner, 200, 0 );
	}
}

/*
================
idAI::Event_SetAngles
================
*/
void idAI::Event_SetAngles( idAngles const &ang ) {
	current_yaw = ang.yaw;
	viewAxis = idAngles( 0, current_yaw, 0 ).ToMat3();
}

/*
================
idAI::Event_GetAngles
================
*/
void idAI::Event_GetAngles( void ) {
	idThread::ReturnVector( idVec3( 0.0f, current_yaw, 0.0f ) );
}

/*
================
idAI::Event_RealKill
================
*/
void idAI::Event_RealKill( void ) {
	health = 0;

	if ( af.IsLoaded() ) {
		// clear impacts
		af.Rest();

		// physics is turned off by calling af.Rest()
		BecomeActive( TH_PHYSICS );
	}

	Killed( this, this, 0, vec3_zero, INVALID_JOINT );
}

/*
================
idAI::Event_Kill
================
*/
void idAI::Event_Kill( void ) {
	PostEventMS( &AI_RealKill, 0 );
}

/*
================
idAI::Event_WakeOnFlashlight
================
*/
void idAI::Event_WakeOnFlashlight( int enable ) {
	wakeOnFlashlight = ( enable != 0 );
}

/*
================
idAI::Event_LocateEnemy
================
*/
void idAI::Event_LocateEnemy( void ) {
	idActor *enemyEnt;
	int areaNum;

	enemyEnt = enemy.GetEntity();
	if ( !enemyEnt ) {
		return;
	}

	enemyEnt->GetAASLocation( aas, lastReachableEnemyPos, areaNum );
	SetEnemyPosition();
	UpdateEnemyPosition();
}

/*
================
idAI::Event_KickObstacles
================
*/
void idAI::Event_KickObstacles( idEntity *kickEnt, float force ) {
	idVec3 dir;
	idEntity *obEnt;

	if ( kickEnt ) {
		obEnt = kickEnt;
	} else {
		obEnt = move.obstacle.GetEntity();
	}

	if ( obEnt ) {
		dir = obEnt->GetPhysics()->GetOrigin() - physicsObj.GetOrigin();
		dir.Normalize();
	} else {
		dir = viewAxis[ 0 ];
	}
	KickObstacles( dir, force, obEnt );
}

/*
================
idAI::Event_GetObstacle
================
*/
void idAI::Event_GetObstacle( void ) {
	idThread::ReturnEntity( move.obstacle.GetEntity() );
}

/*
================
idAI::Event_PushPointIntoAAS
================
*/
void idAI::Event_PushPointIntoAAS( const idVec3 &pos ) {
	int		areaNum;
	idVec3	newPos;

	areaNum = PointReachableAreaNum( pos );
	if ( areaNum ) {
		newPos = pos;
		aas->PushPointIntoAreaNum( areaNum, newPos );
		idThread::ReturnVector( newPos );
	} else {
		idThread::ReturnVector( pos );
	}
}


/*
================
idAI::Event_GetTurnRate
================
*/
void idAI::Event_GetTurnRate( void ) {
	idThread::ReturnFloat( turnRate );
}

/*
================
idAI::Event_SetTurnRate
================
*/
void idAI::Event_SetTurnRate( float rate ) {
	turnRate = rate;
}

/*
================
idAI::Event_AnimTurn
================
*/
void idAI::Event_AnimTurn( float angles ) {
	turnVel = 0.0f;
	anim_turn_angles = angles;
	if ( angles ) {
		anim_turn_yaw = current_yaw;
		anim_turn_amount = idMath::Fabs( idMath::AngleNormalize180( current_yaw - ideal_yaw ) );
		if ( anim_turn_amount > anim_turn_angles ) {
			anim_turn_amount = anim_turn_angles;
		}
	} else {
		anim_turn_amount = 0.0f;
		animator.CurrentAnim( ANIMCHANNEL_LEGS )->SetSyncedAnimWeight( 0, 1.0f );
		animator.CurrentAnim( ANIMCHANNEL_LEGS )->SetSyncedAnimWeight( 1, 0.0f );
		animator.CurrentAnim( ANIMCHANNEL_TORSO )->SetSyncedAnimWeight( 0, 1.0f );
		animator.CurrentAnim( ANIMCHANNEL_TORSO )->SetSyncedAnimWeight( 1, 0.0f );
	}
}

/*
================
idAI::Event_AllowHiddenMovement
================
*/
void idAI::Event_AllowHiddenMovement( int enable ) {
	allowHiddenMovement = ( enable != 0 );
}

/*
================
idAI::Event_TriggerParticles
================
*/
void idAI::Event_TriggerParticles( const char *jointName ) {
	TriggerParticles( jointName );
}

/*
=====================
idAI::Event_FindActorsInBounds
=====================
*/
void idAI::Event_FindActorsInBounds( const idVec3 &mins, const idVec3 &maxs ) {
	idEntity *	ent;
	idEntity *	entityList[ MAX_GENTITIES ];
	int			numListedEntities;
	int			i;

	numListedEntities = gameLocal.clip.EntitiesTouchingBounds( idBounds( mins, maxs ), CONTENTS_BODY, entityList, MAX_GENTITIES );
	for( i = 0; i < numListedEntities; i++ ) {
		ent = entityList[ i ];
		if ( ent != this && !ent->IsHidden() && ( ent->health > 0 ) && ent->IsType( idActor::Type ) ) {
			idThread::ReturnEntity( ent );
			return;
		}
	}

	idThread::ReturnEntity( NULL );
}

/*
================
idAI::Event_CanReachPosition
================
*/
void idAI::Event_CanReachPosition( const idVec3 &pos ) {
	aasPath_t	path;
	int			toAreaNum;
	int			areaNum;

	toAreaNum = PointReachableAreaNum( pos );
	areaNum	= PointReachableAreaNum( physicsObj.GetOrigin() );
	if ( !toAreaNum || !PathToGoal( path, areaNum, physicsObj.GetOrigin(), toAreaNum, pos ) ) {
		idThread::ReturnInt( false );
	} else {
		idThread::ReturnInt( true );
	}
}

/*
================
idAI::Event_CanReachEntity
================
*/
void idAI::Event_CanReachEntity( idEntity *ent ) {
	aasPath_t	path;
	int			toAreaNum;
	int			areaNum;
	idVec3		pos;

	if ( !ent ) {
		idThread::ReturnInt( false );
		return;
	}

	if ( move.moveType != MOVETYPE_FLY ) {
		if ( !ent->GetFloorPos( 64.0f, pos ) ) {
			idThread::ReturnInt( false );
			return;
		}
		if ( ent->IsType( idActor::Type ) && static_cast<idActor *>( ent )->OnLadder() ) {
			idThread::ReturnInt( false );
			return;
		}
	} else {
		pos = ent->GetPhysics()->GetOrigin();
	}

	toAreaNum = PointReachableAreaNum( pos );
	if ( !toAreaNum ) {
		idThread::ReturnInt( false );
		return;
	}

	const idVec3 &org = physicsObj.GetOrigin();
	areaNum	= PointReachableAreaNum( org );
	if ( !toAreaNum || !PathToGoal( path, areaNum, org, toAreaNum, pos ) ) {
		idThread::ReturnInt( false );
	} else {
		idThread::ReturnInt( true );
	}
}

/*
================
idAI::Event_CanReachEnemy
================
*/
void idAI::Event_CanReachEnemy( void ) {
	aasPath_t	path;
	int			toAreaNum;
	int			areaNum;
	idVec3		pos;
	idActor		*enemyEnt;

	enemyEnt = enemy.GetEntity();
	if ( !enemyEnt ) {
		idThread::ReturnInt( false );
		return;
	}

	if ( move.moveType != MOVETYPE_FLY ) {
		if ( enemyEnt->OnLadder() ) {
			idThread::ReturnInt( false );
			return;
		}
		enemyEnt->GetAASLocation( aas, pos, toAreaNum );
	}  else {
		pos = enemyEnt->GetPhysics()->GetOrigin();
		toAreaNum = PointReachableAreaNum( pos );
	}

	if ( !toAreaNum ) {
		idThread::ReturnInt( false );
		return;
	}

	const idVec3 &org = physicsObj.GetOrigin();
	areaNum	= PointReachableAreaNum( org );
	if ( !PathToGoal( path, areaNum, org, toAreaNum, pos ) ) {
		idThread::ReturnInt( false );
	} else {
		idThread::ReturnInt( true );
	}
}

/*
================
idAI::Event_GetReachableEntityPosition
================
*/
void idAI::Event_GetReachableEntityPosition( idEntity *ent ) {
	int		toAreaNum;
	idVec3	pos;

	if ( move.moveType != MOVETYPE_FLY ) {
		if ( !ent->GetFloorPos( 64.0f, pos ) ) {
			// NOTE: not a good way to return 'false'
			return idThread::ReturnVector( vec3_zero );
		}
		if ( ent->IsType( idActor::Type ) && static_cast<idActor *>( ent )->OnLadder() ) {
			// NOTE: not a good way to return 'false'
			return idThread::ReturnVector( vec3_zero );
		}
	} else {
		pos = ent->GetPhysics()->GetOrigin();
	}

	if ( aas ) {
		toAreaNum = PointReachableAreaNum( pos );
		aas->PushPointIntoAreaNum( toAreaNum, pos );
	}

	idThread::ReturnVector( pos );
}

/*
================
idAI::Event_MoveToPositionDirect
================
*/
void idAI::Event_MoveToPositionDirect( const idVec3 &pos ) {
	StopMove( MOVE_STATUS_DONE );
	DirectMoveToPosition( pos );
}

/*
================
idAI::Event_AvoidObstacles
================
*/
void idAI::Event_AvoidObstacles( int ignore) {
	ignore_obstacles = (ignore == 1) ? false : true;
}

/*
================
idAI::Event_TriggerFX
================
*/
void idAI::Event_TriggerFX( const char* joint, const char* fx ) {
	TriggerFX(joint, fx);
}

void idAI::Event_StartEmitter( const char* name, const char* joint, const char* particle ) {
	idEntity *ent = StartEmitter(name, joint, particle);
	idThread::ReturnEntity(ent);
}

void idAI::Event_GetEmitter( const char* name ) {
	idThread::ReturnEntity(GetEmitter(name));
}

void idAI::Event_StopEmitter( const char* name ) {
	StopEmitter(name);
}

/*
===============================================================================

	Quake 4's characters. What one does next is chosen in quake4_ai.c, and
	carried out by the script object "quake4_actor".

===============================================================================
*/

/*
=====================
idAI::Quake4Init
=====================
*/
void idAI::Quake4Init( void ) {

	quake4_ai_init( &quake4Mind, gameLocal.random.RandomInt( 32768 ) + entityNumber );
	quake4Mind.mind_passive = spawnArgs.GetBool( "passive" );
	quake4CalmPrefix = "relaxed";
	quake4Mind.heal_enabled = spawnArgs.FindKey( "healAmt" ) != NULL && !spawnArgs.GetBool( "disableHeal" );
	ShowMeshes( spawnArgs.GetString( "flashlight_flaresurf" ), false );
	if ( spawnArgs.GetString( "lipsync_talk_primary" )[ 0 ] ) {
		talk_state = TALK_OK;
	}
	quake4Mind.mind_undying = spawnArgs.GetBool( "undying" );
	if ( spawnArgs.GetBool( "healthRegenEnabled" ) ) {
		quake4Mind.regen_rate = Max( 1, spawnArgs.GetInt( "healthRegen", "2" ) );
	}
	quake4Mind.mind_shield.shield_most = spawnArgs.GetFloat( "shieldHealth", spawnArgs.GetString( "requestRecharge" )[ 0 ] ? "3000" : "0" );
	quake4Mind.mind_shield.shield_left = quake4Mind.mind_shield.shield_most;
	if ( spawnArgs.GetString( "fx_landing" )[ 0 ] ) {
		// comes from high up
		fl.neverDormant = true;
	}
	if ( !spawnArgs.GetString( "use_aas" )[ 0 ] ) {
		// has no way to go: on its wall, or in its hall
		quake4Mind.move_none = 1;
		quake4Mind.burst_least = spawnArgs.GetInt( "minShots" );
		quake4Mind.burst_most = spawnArgs.GetInt( "maxShots" );
		if ( spawnArgs.GetBool( "static" ) || spawnArgs.GetBool( "noTurn" ) ) {
			move.moveType = MOVETYPE_STATIC;
		}
	}
	if ( spawnArgs.GetBool( "noTurn" ) ) {
		turnRate = 0.0f;
	}
	if ( spawnArgs.GetBool( "action_whipAttack" ) ) {
		Quake4ReadWhips();
	}
	Quake4ReadActions();
}

// an attack is an animation, one of several, or one that has a begin and an end
bool idAI::Quake4HasAct( const char *animName ) const {
	return animator.HasAnim( animName ) || animator.HasAnim( va( "%s1", animName ) ) || animator.HasAnim( va( "%s_start", animName ) )
		|| animator.HasAnim( va( "%s_preshoot", animName ) );
}

/*
=====================
idAI::Quake4HasRoom

Whether an animation that moves it ends where it can stand, and where it is
allowed to be. One in the air whose animation only leans over gets a push.
=====================
*/
bool idAI::Quake4HasRoom( const char *animName, float yaw, float pushSpeed ) {
	const idQuake4Tether *tether = static_cast<const idQuake4Tether *>( quake4Tether.GetEntity() );
	predictedPath_t path;
	int anim = GetAnim( ANIMCHANNEL_TORSO, animName );

	if ( !anim ) {
		anim = GetAnim( ANIMCHANNEL_TORSO, va( "%s1", animName ) );
	}
	if ( !anim ) {
		return false;
	}
	idVec3 moveVec = animator.TotalMovementDelta( anim ) * idAngles( 0.0f, yaw, 0.0f ).ToMat3() * physicsObj.GetGravityAxis();
	idVec3 push( 0.0f, 0.0f, 0.0f );
	if ( moveVec.LengthSqr() < 1.0f && ( move.moveType != MOVETYPE_FLY || pushSpeed <= 0.0f ) ) {
		return false;
	}
	if ( move.moveType == MOVETYPE_FLY && pushSpeed > 0.0f ) {
		push = idAngles( 0.0f, yaw + ( idStr::FindText( animName, "right", false ) >= 0 ? -90.0f : 90.0f ), 0.0f ).ToForward() * pushSpeed;
		moveVec = push * 0.5f;
	}
	if ( tether && tether->Out( physicsObj.GetOrigin() ) <= 0.0f && tether->Out( physicsObj.GetOrigin() + moveVec ) > 0.0f ) {
		return false;
	}
	idAI::PredictPath( this, aas, physicsObj.GetOrigin(), moveVec, 1000, 1000, ( move.moveType == MOVETYPE_FLY ) ? SE_BLOCKED : ( SE_ENTER_OBSTACLE | SE_BLOCKED | SE_ENTER_LEDGE_AREA ), path );
	// up against something at the very end is no harm
	if ( path.endEvent != 0 && ( path.endEvent != SE_BLOCKED || ( path.endPos - physicsObj.GetOrigin() ).LengthSqr() < Square( 0.75f ) * moveVec.LengthSqr() ) ) {
		return false;
	}
	if ( pushSpeed > 0.0f ) {
		physicsObj.SetLinearVelocity( physicsObj.GetLinearVelocity() + push );
	}
	return true;
}

/*
=====================
idAI::Quake4Evade

The animation to get out of the way with: to the other side where there is no
room on the one, none where there is no room at all
=====================
*/
const char *idAI::Quake4Evade( int action ) {
	const idStr key = va( "action_%s", quake4_ai_action_name( action ) );
	const char *ways[ 3 ];
	const char *swap;
	const float pushSpeed = spawnArgs.GetFloat( idStr::Icmp( key, "action_strafe" ) ? "evade_speed" : "strafe_speed", idStr::Icmp( key, "action_strafe" ) ? "0" : spawnArgs.GetString( "strafeSpeed", "0" ) );
	const float yaw = ( enemy.GetEntity()->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).ToYaw();
	int i;

	ways[ 0 ] = spawnArgs.GetString( key + "_anim" );
	ways[ 1 ] = spawnArgs.GetString( key + "_anim2" );
	ways[ 2 ] = "";
	if ( !idStr::Icmp( key, "action_evadeLeft" ) ) {
		ways[ 2 ] = spawnArgs.GetString( "action_evadeRight_anim" );
	} else if ( !idStr::Icmp( key, "action_sidestepLeft" ) ) {
		ways[ 2 ] = spawnArgs.GetString( "action_sidestepRight_anim" );
	}
	for ( i = 0; i < 2; i++ ) {
		// either is as good
		if ( ways[ i + 1 ][ 0 ] && gameLocal.random.RandomFloat() < 0.5f ) {
			swap = ways[ 0 ];
			ways[ 0 ] = ways[ i + 1 ];
			ways[ i + 1 ] = swap;
		}
	}
	for ( i = 0; i < 3; i++ ) {
		if ( ways[ i ][ 0 ] && Quake4HasRoom( ways[ i ], yaw, pushSpeed ) ) {
			return ways[ i ];
		}
	}
	return "";
}

/*
=====================
idAI::Quake4Gun

The gun of an action that is no animation: it fires it while it flies about.
Bombs are its grenades.
=====================
*/
idStr idAI::Quake4Gun( int action ) const {
	idStr gun = quake4_ai_action_name( action );

	if ( quake4_ai_action_kind( action ) != QUAKE4_AI_RANGED && quake4_ai_action_kind( action ) != QUAKE4_AI_SPECIAL ) {
		return "";
	}
	gun.StripTrailing( "Attack" );
	if ( gun == "grenade" && !spawnArgs.GetBool( "action_grenadeAttack" ) ) {
		gun = "bomb";
	}
	if ( spawnArgs.GetInt( gun + "_maxShots" ) <= 0 || !spawnArgs.GetString( va( "def_attack_%s", gun.c_str() ) )[ 0 ] ) {
		return "";
	}
	return gun;
}

/*
=====================
idAI::Event_Quake4Volley

One shot of those, and the next one later
=====================
*/
void idAI::Event_Quake4Volley( const char *gun, int left ) {
	const idStr what = gun;
	const int joints = spawnArgs.GetInt( va( "num_%s_joints", gun ) );

	if ( health <= 0 || AI_DEAD || IsHidden() || !enemy.GetEntity() || quake4Mind.order_active ) {
		return;
	}
	if ( AI_ENEMY_VISIBLE ) {
		// from one barrel after the other
		const idStr joint = spawnArgs.GetString( joints > 0 ? va( "joint_%s%d", what.c_str(), left % joints + 1 ) : va( "joint_%s", what.c_str() ), "origin" );
		Quake4Attack( what, joint, true );
		StartSound( va( "snd_%s_fire", what.c_str() ), SND_CHANNEL_WEAPON, 0, false, NULL );
	}
	if ( left > 1 ) {
		PostEventSec( &AI_Quake4Volley, Max( 0.05f, spawnArgs.GetFloat( what + "_fire_rate", "0.2" ) ), what.c_str(), left - 1 );
	}
}

/*
=====================
idAI::Quake4Blast

A blade that comes down on the ground, and what runs along that from there:
as many as leave no gap where it is made to reach
=====================
*/
void idAI::Quake4Blast( bool bursts ) {
	const jointHandle_t joint = animator.GetJointHandle( "end_spike" );
	const idDict *def = gameLocal.FindEntityDefDict( spawnArgs.GetString( "def_attack_spike" ), false );
	trace_t ground;
	idVec3 place;
	idMat3 axis;

	if ( health <= 0 || AI_DEAD || IsHidden() || joint == INVALID_JOINT || !GetJointWorldTransform( joint, gameLocal.time, place, axis ) ) {
		return;
	}
	place.z = physicsObj.GetOrigin().z;
	gameLocal.clip.TracePoint( ground, place + idVec3( 0.0f, 0.0f, 32.0f ), place - idVec3( 0.0f, 0.0f, 64.0f ), CONTENTS_SOLID, this );
	if ( !bursts ) {
		if ( ground.fraction < 1.0f && spawnArgs.GetString( "fx_ground_impact" )[ 0 ] ) {
			gameLocal.quake4Effects->Play( spawnArgs.GetString( "fx_ground_impact" ), ground.endpos, ground.c.normal.ToMat3() );
		}
		return;
	}
	if ( !def ) {
		return;
	}
	const float yaw = viewAxis[ 0 ].ToYaw();
	// not each other's obstacles
	idDict args = *def;
	args.SetBool( "no_contents", true );
	for ( int i = -4; i <= 4; i++ ) {
		const idVec3 dir = idAngles( 0.0f, yaw + i * 10.0f, 0.0f ).ToForward();
		idEntity *ent = NULL;
		gameLocal.SpawnEntityDef( args, &ent, false );
		if ( !ent || !ent->IsType( idProjectile::Type ) ) {
			delete ent;
			return;
		}
		idProjectile *shot = static_cast<idProjectile *>( ent );
		const idVec3 from = ground.endpos + idVec3( 0.0f, 0.0f, 20.0f );
		shot->Create( this, from, dir );
		shot->Launch( from, dir, vec3_origin );
	}
	lastAttackTime = gameLocal.time;
}

/*
=====================
idAI::Quake4PhaseOut

Is gone for a moment, and back somewhere around its enemy: where it can stand,
get to him from, and is allowed to be, or else where it was
=====================
*/
void idAI::Quake4PhaseOut( void ) {
	if ( health <= 0 || AI_DEAD || IsHidden() || quake4Mind.order_active || !enemy.GetEntity() || GetBindMaster() ) {
		return;
	}
	gameLocal.quake4Effects->Play( spawnArgs.GetString( "fx_phase" ), physicsObj.GetAbsBounds().GetCenter(), mat3_identity );
	Hide();
	PostEventSec( &AI_Quake4PhaseIn, 0.75f );
}

void idAI::Event_Quake4PhaseIn( void ) {
	const idActor *foe = enemy.GetEntity();
	const idQuake4Tether *tether = static_cast<const idQuake4Tether *>( quake4Tether.GetEntity() );
	const idBounds &bounds = physicsObj.GetBounds();

	if ( health <= 0 || AI_DEAD || !IsHidden() ) {
		return;
	}
	if ( foe && aas ) {
		const idVec3 him = foe->GetPhysics()->GetOrigin();
		const int hisArea = PointReachableAreaNum( him );
		for ( int i = 0; i < 12 && hisArea; i++ ) {
			const idVec3 way = idAngles( 0.0f, gameLocal.random.RandomFloat() * 360.0f, 0.0f ).ToForward();
			idVec3 place = him + way * ( 160.0f + 200.0f * gameLocal.random.RandomFloat() );
			idReachability *reach;
			trace_t tr;
			int travel;
			const int area = PointReachableAreaNum( place );

			if ( !area ) {
				continue;
			}
			aas->PushPointIntoAreaNum( area, place );
			place.z += CM_CLIP_EPSILON;
			if ( ( place - him ).LengthSqr() < Square( 128.0f ) || ( tether && tether->Out( place ) > 0.0f )
					|| ( area != hisArea && !aas->RouteToGoalArea( area, place, hisArea, travelFlags, travel, &reach ) ) ) {
				continue;
			}
			gameLocal.clip.TraceBounds( tr, place, place, bounds, MASK_MONSTERSOLID, this );
			if ( tr.fraction < 1.0f ) {
				continue;
			}
			// not behind a wall
			gameLocal.clip.TracePoint( tr, place + idVec3( 0.0f, 0.0f, 48.0f ), him + idVec3( 0.0f, 0.0f, 48.0f ), CONTENTS_SOLID, foe );
			if ( tr.fraction < 1.0f ) {
				continue;
			}
			physicsObj.SetOrigin( place );
			physicsObj.SetLinearVelocity( vec3_origin );
			break;
		}
		TurnToward( him );
		current_yaw = ideal_yaw;
		viewAxis = idAngles( 0.0f, current_yaw, 0.0f ).ToMat3();
	}
	Show();
	UpdateVisuals();
	gameLocal.quake4Effects->Play( spawnArgs.GetString( "fx_phase" ), physicsObj.GetAbsBounds().GetCenter(), mat3_identity );
	StartSound( "snd_button", SND_CHANNEL_BODY, 0, false, NULL );
}

/*
=====================
idAI::Quake4Frame

What its animations ask its script object for, and is done here
=====================
*/
bool idAI::Quake4Frame( const char *what ) {
	if ( !idStr::Icmp( what, "Frame_BansheeAttack" ) ) {
		const char *def = spawnArgs.GetString( "def_banshee_damage" );
		const float range = spawnArgs.GetFloat( "action_bansheeAttack_maxRange", "180" );
		for ( idEntity *ent = gameLocal.activeEntities.Next(); def[ 0 ] && ent != NULL; ent = ent->activeNode.Next() ) {
			if ( ent == this || !ent->IsType( idActor::Type ) || static_cast<idActor *>( ent )->team == team || ent->health <= 0 || ent->IsHidden() ) {
				continue;
			}
			idVec3 way = ent->GetPhysics()->GetOrigin() - physicsObj.GetOrigin();
			if ( way.Normalize() <= range + 32.0f && CanSee( ent, false ) ) {
				ent->Damage( this, this, way, def, 1.0f, INVALID_JOINT );
			}
		}
		return true;
	}
	if ( !idStr::Icmp( what, "Frame_ChargeGroundImpact" ) || !idStr::Icmp( what, "Frame_DoBlastAttack" ) ) {
		Quake4Blast( !idStr::Icmp( what, "Frame_DoBlastAttack" ) );
		return true;
	}
	if ( !idStr::Icmp( what, "Frame_PhaseOut" ) ) {
		Quake4PhaseOut();
		return true;
	}
	if ( !idStr::Icmp( what, "Frame_StartVomit" ) ) {
		// 27 frames of an animation
		Event_Quake4Spew( (int)( 1.1f / Max( 0.05f, spawnArgs.GetFloat( "attack_vomit_rate", "0.1" ) ) ) );
		return true;
	}
	if ( !idStr::Icmp( what, "Frame_StopVomit" ) ) {
		CancelEvents( &AI_Quake4Spew );
		return true;
	}
	return !idStr::Icmp( what, "Frame_EndBansheeAttack" ) || !idStr::Icmp( what, "Frame_Peek" ) || !idStr::Icmp( what, "Frame_PhaseIn" );
}

void idAI::Event_Quake4Spew( int left ) {
	if ( health <= 0 || AI_DEAD || AI_PAIN || IsHidden() ) {
		return;
	}
	const char *mouth = spawnArgs.GetString( "joint_vomitMuzzle", "origin" );
	const jointHandle_t joint = animator.GetJointHandle( mouth );
	if ( gameLocal.quake4Effects && joint != INVALID_JOINT && spawnArgs.GetString( "fx_vomit_muzzle" )[ 0 ] ) {
		gameLocal.quake4Effects->PlayBound( spawnArgs.GetString( "fx_vomit_muzzle" ), this, joint, vec3_origin, mat3_identity );
	}
	Quake4Attack( "vomit", mouth );
	if ( left > 1 ) {
		PostEventSec( &AI_Quake4Spew, Max( 0.05f, spawnArgs.GetFloat( "attack_vomit_rate", "0.1" ) ), left - 1 );
	}
}

/*
=====================
idAI::Quake4BacksOff

A hover tank that can shoot from afar does not let its enemy come near: it
gives way while it shoots, slower than he can run. Who walks comes at him then,
and its def says so
=====================
*/
bool idAI::Quake4BacksOff( idVec3 &vel ) {
	static const float turns[] = { 0.0f, 45.0f, -45.0f, 90.0f, -90.0f };
	const idActor *foe = enemy.GetEntity();
	float least = 0.0f;

	if ( !foe || !AI_ENEMY_VISIBLE || move.moveCommand >= NUM_NONMOVING_COMMANDS || quake4Mind.order_active || quake4Mind.move_none
			|| quake4Leader.GetEntity() || GetBindMaster() || spawnArgs.GetFloat( "aggressiveRange" ) > 0.0f ) {
		return false;
	}
	sscanf( spawnArgs.GetString( "attackRange" ), "%f", &least );
	idVec3 away = physicsObj.GetOrigin() - foe->GetPhysics()->GetOrigin();
	const float lacks = least - away.LengthFast();
	away.z = 0.0f;
	if ( lacks <= 0.0f || away.Normalize() < 16.0f ) {
		return false;
	}
	const idQuake4Tether *tether = static_cast<const idQuake4Tether *>( quake4Tether.GetEntity() );
	const float speed = Min( fly_speed * 0.25f, lacks * 2.0f );
	const float near_goal = 1.0f - idMath::Exp( -3.0f * MS2SEC( gameLocal.msecPrecise ) );
	for ( int i = 0; i < 5; i++ ) {
		const idVec3 way = idAngles( 0.0f, away.ToYaw() + turns[ i ], 0.0f ).ToForward();
		const idVec3 place = physicsObj.GetOrigin() + way * Max( 48.0f, speed * 0.4f );
		trace_t tr;
		if ( tether && tether->Out( place ) > 0.0f ) {
			continue;
		}
		gameLocal.clip.Translation( tr, physicsObj.GetOrigin(), place, physicsObj.GetClipModel(), mat3_identity, MASK_MONSTERSOLID, this );
		if ( tr.fraction == 1.0f ) {
			vel.x += ( way.x * speed - vel.x ) * near_goal;
			vel.y += ( way.y * speed - vel.y ) * near_goal;
			return true;
		}
	}
	return false;
}

/*
=====================
idAI::Quake4Circle

What flies goes around its enemy for a while, now and then, and straight to
where it last saw him where it has no other way
=====================
*/
void idAI::Quake4Circle( idVec3 &vel ) {
	const idActor *foe = enemy.GetEntity();

	if ( Quake4BacksOff( vel ) ) {
		return;
	}
	if ( !foe || move.moveCommand >= NUM_NONMOVING_COMMANDS || quake4Mind.order_active || quake4Mind.move_none
			|| !spawnArgs.GetBool( "action_circleStrafe" ) ) {
		return;
	}
	const idQuake4Tether *tether = static_cast<const idQuake4Tether *>( quake4Tether.GetEntity() );
	const float near_goal = 1.0f - idMath::Exp( -3.0f * MS2SEC( gameLocal.msecPrecise ) );
	if ( !AI_ENEMY_VISIBLE ) {
		idVec3 there = lastVisibleEnemyPos + idVec3( 0.0f, 0.0f, spawnArgs.GetFloat( "fly_offset", "64" ) ) - physicsObj.GetOrigin();
		const float far_off = there.Normalize();
		const float pace = Min( fly_speed * 0.6f, far_off * 2.0f );
		// over what is in the way
		for ( int i = 0; i < 2; i++, there.Set( 0.0f, 0.0f, 1.0f ) ) {
			trace_t tr;
			const idVec3 place = physicsObj.GetOrigin() + there * Min( far_off, 160.0f );
			if ( far_off < 32.0f || ( tether && tether->Out( place ) > 0.0f ) ) {
				continue;
			}
			gameLocal.clip.Translation( tr, physicsObj.GetOrigin(), place, physicsObj.GetClipModel(), mat3_identity, MASK_MONSTERSOLID, this );
			if ( tr.fraction == 1.0f ) {
				vel += ( there * pace - vel ) * near_goal;
				return;
			}
		}
		return;
	}
	const int way = quake4_ai_circle( gameLocal.time, entityNumber, SEC2MS( spawnArgs.GetFloat( "action_circleStrafe_rate", "4" ) ) );
	idVec3 to = foe->GetPhysics()->GetOrigin() - physicsObj.GetOrigin();
	const float distance = to.LengthFast();
	if ( !way || distance < spawnArgs.GetFloat( "action_circleStrafe_minRange" ) || distance > spawnArgs.GetFloat( "action_circleStrafe_maxRange", "1000" ) ) {
		return;
	}
	to.z = 0.0f;
	if ( to.Normalize() < 16.0f ) {
		return;
	}
	const float speed = spawnArgs.GetFloat( "circle_strafe_speed", va( "%f", fly_speed ) );
	idVec3 aside( -to.y * way, to.x * way, 0.0f );
	for ( int i = 0; i < 2; i++, aside = -aside ) {
		trace_t tr;
		const idVec3 place = physicsObj.GetOrigin() + aside * Max( 48.0f, speed * 0.4f );
		if ( tether && tether->Out( place ) > 0.0f ) {
			continue;
		}
		gameLocal.clip.Translation( tr, physicsObj.GetOrigin(), place, physicsObj.GetClipModel(), mat3_identity, MASK_MONSTERSOLID, this );
		if ( tr.fraction < 1.0f ) {
			continue;
		}
		vel.x += ( aside.x * speed - vel.x ) * near_goal;
		vel.y += ( aside.y * speed - vel.y ) * near_goal;
		return;
	}
}

/*
=====================
idAI::Quake4ReadActions

What its keys say it can do, also when a script changes one
=====================
*/
void idAI::Quake4ReadActions( void ) {
	const char *actionName;

	quake4Mind.timer_delay[ QUAKE4_AI_SPECIAL ] = SEC2MS( spawnArgs.GetFloat( "actionTimer_specialAttack_rate" ) );
	quake4Mind.timer_delay[ QUAKE4_AI_RANGED ] = SEC2MS( spawnArgs.GetFloat( "actionTimer_rangedAttack_rate" ) );
	quake4Mind.timer_delay[ QUAKE4_AI_EVADE ] = SEC2MS( spawnArgs.GetFloat( "actionTimer_evade_rate" ) );
	for ( int i = 0; ( actionName = quake4_ai_action_name( i ) ) != NULL; i++ ) {
		idStr key = va( "action_%s", actionName );
		const int ready = quake4_ai_state( &quake4Mind, i )->action_ready;
		idStr anim = spawnArgs.GetString( key + "_anim" );

		quake4_ai_state( &quake4Mind, i )->action_enabled = 0;
		if ( !idStr::Icmp( Quake4Gun( i ), "bomb" ) ) {
			key = "action_bombAttack";
		}
		if ( !spawnArgs.GetBool( key ) ) {
			continue;
		}
		if ( !anim.Length() && quake4_ai_action_kind( i ) == QUAKE4_AI_EVADE ) {
			// the hover tank has them under their usual names; what has none
			// flies, and must not shoot instead
			if ( idStr::Icmp( actionName, "strafe" ) || !Quake4HasAct( "evade_left" ) || !Quake4HasAct( "evade_right" ) ) {
				continue;
			}
			anim = "evade_left";
			spawnArgs.Set( key + "_anim", anim );
			spawnArgs.Set( key + "_anim2", "evade_right" );
		} else if ( !anim.Length() && quake4_ai_action_anim( i ) && Quake4HasAct( quake4_ai_action_anim( i ) ) ) {
			anim = quake4_ai_action_anim( i );
			spawnArgs.Set( key + "_anim", anim );
		} else if ( !anim.Length() && !idStr::Icmp( actionName, "blasterAttack" ) && Quake4HasAct( "blaster_1" ) ) {
			anim = "blaster_1";
			spawnArgs.Set( key + "_anim", anim );
			spawnArgs.Set( key + "_anim2", Quake4HasAct( "blaster_2" ) ? "blaster_2" : "" );
		} else if ( !anim.Length() && !idStr::Icmp( actionName, "chargeAttack" ) && animator.HasAnim( "ground_strike" ) ) {
			anim = "ground_strike";
			spawnArgs.Set( key + "_anim", anim );
		} else if ( !idStr::Icmp( actionName, "jumpBack" ) && !Quake4HasAct( anim ) && animator.HasAnim( "backoff" ) ) {
			anim = "backoff";
			spawnArgs.Set( key + "_anim", anim );
		} else if ( !anim.Length() && !idStr::Icmp( actionName, "rocketAttack" ) && animator.HasAnim( "rocket_range_attack" ) ) {
			anim = "rocket_range_attack";
			spawnArgs.Set( key + "_anim", anim );
		} else if ( !anim.Length() ) {
			// one of a turret's guns, or one of several
			anim = idStr::Icmp( actionName, "whipAttack" ) ? ( animator.HasAnim( "range_attack" ) ? "range_attack" : "range_attack_top" ) : ( animator.HasAnim( "attack_all_whips" ) ? "attack_all_whips" : "attack1b" );
			spawnArgs.Set( key + "_anim", anim );
		}
		if ( !idStr::Icmp( actionName, "sprayAttack" ) && !Quake4HasAct( anim ) && animator.HasAnim( "sprayleft_sweep" ) ) {
			// from one side to the other
			anim = "sprayleft_sweep";
			spawnArgs.Set( key + "_anim", anim );
			spawnArgs.Set( key + "_anim2", "sprayright_sweep" );
		}
		if ( !Quake4HasAct( anim ) && !Quake4Gun( i ).Length() ) {
			continue;
		}
		float rate = spawnArgs.GetFloat( key + "_rate" );
		if ( rate <= 0.0f && !idStr::Icmp( actionName, "rangedAttack" ) ) {
			rate = spawnArgs.GetFloat( "actionTimer_rangedAttack_rate" );
		}
		float range = spawnArgs.GetFloat( key + "_maxRange", "-1" );
		if ( quake4Mind.burst_most && range >= 0.0f ) {
			// levels say it for this one
			range = Max( range, spawnArgs.GetFloat( "action_rangedAttack_maxRange" ) );
		}
		quake4_ai_enable( &quake4Mind, i, spawnArgs.GetFloat( key + "_minRange" ), range, rate, spawnArgs.GetFloat( key + "_chance", idStr::Icmp( actionName, "rollAttack" ) ? "0" : "0.25" ) );
		quake4_ai_state( &quake4Mind, i )->action_ready = ready;
	}
}

/*
=====================
idAI::Quake4ReadWhips

Something too big to turn has a blow for each place in front of it. Where
that is follows from its animations, and is kept with its keys.
=====================
*/
static const char * const quake4Whips[] = { "attack1b", "attack2b", "attack3b", "attack4b", "attack5", "attack5l", "attack5r" };

void idAI::Quake4ReadWhips( void ) {
	const jointHandle_t joints[ 2 ] = { animator.GetJointHandle( spawnArgs.GetString( "joint_rightchain" ) ), animator.GetJointHandle( spawnArgs.GetString( "joint_leftchain" ) ) };

	for ( int i = 0; i < (int)( sizeof( quake4Whips ) / sizeof( quake4Whips[ 0 ] ) ); i++ ) {
		const int anim = animator.GetAnim( quake4Whips[ i ] );
		idVec3 best;
		float lowest = idMath::INFINITY;

		if ( !anim ) {
			continue;
		}
		// the chain comes down in these frames
		for ( int frame = 16; frame <= 20; frame += 4 ) {
			animator.SetFrame( ANIMCHANNEL_ALL, anim, frame, gameLocal.time, 0 );
			animator.ForceUpdate();
			for ( int j = 0; j < 2; j++ ) {
				idVec3 at;
				idMat3 axis;
				if ( joints[ j ] != INVALID_JOINT && animator.GetJointTransform( joints[ j ], gameLocal.time, at, axis ) && at.z < lowest ) {
					lowest = at.z;
					best = at;
				}
			}
		}
		spawnArgs.SetVector( va( "quake4_whip%d", i ), best );
	}
	animator.ClearAllAnims( gameLocal.time, 0 );
}

const char *idAI::Quake4Whip( const idVec3 &where ) const {
	const idVec3 at = ( where - physicsObj.GetOrigin() ) * viewAxis.Transpose();
	const char *name = quake4Whips[ 0 ];
	float least = idMath::INFINITY;

	for ( int i = 0; i < (int)( sizeof( quake4Whips ) / sizeof( quake4Whips[ 0 ] ) ); i++ ) {
		idVec3 hits;
		if ( spawnArgs.GetVector( va( "quake4_whip%d", i ), "0 0 0", hits ) ) {
			const float away = ( hits - at ).ToVec2().LengthSqr();
			if ( away < least ) {
				least = away;
				name = quake4Whips[ i ];
			}
		}
	}
	return name;
}

/*
=====================
idAI::Quake4Pain

Whether a hit is enough to make it drop what it does. All of a shotgun's are
one, and it is left alone for a while after.
=====================
*/
bool idAI::Quake4Pain( idEntity *inflictor, idEntity *attacker, int damage, const idVec3 &dir, int location ) {
	if ( quake4HitTime != gameLocal.time ) {
		quake4HitTime = gameLocal.time;
		quake4HitSum = 0;
	}
	quake4HitSum += damage;

	const int flinch = spawnArgs.GetBool( "nopain" ) ? 0 : quake4_ai_flinch( quake4HitSum, spawnArgs.GetInt( "painThreshold", "1" ), spawnArgs.GetInt( "painThresholdBig" ) );
	if ( !flinch || ( quake4Mind.action_doing > 0
			&& spawnArgs.GetBool( va( "action_%s_nopain", quake4_ai_action_name( quake4Mind.action_doing - 1 ) ) ) ) ) {
		return false;
	}
	if ( !idActor::Pain( inflictor, attacker, quake4HitSum, dir, location ) ) {
		return false;
	}
	if ( flinch == 2 && animator.HasAnim( "pain_big" ) ) {
		painAnim = "pain_big";
	}
	const float pause = spawnArgs.GetFloat( "actionTimer_pain_rate" );
	if ( pause > 0.0f ) {
		// from the end of it on
		const int anim = GetAnim( ANIMCHANNEL_TORSO, painAnim );
		painTime = gameLocal.time + ( anim ? animator.AnimLength( anim ) : 0 ) + SEC2MS( pause );
	}
	return true;
}

/*
=====================
idAI::Quake4Split

Some come apart at the waist before they are dead: the legs fall over and are
the one that was killed, the rest of it goes on as somebody else
=====================
*/
bool idAI::Quake4Split( idEntity *inflictor, idEntity *attacker, int damage, const idVec3 &dir, int location ) {
	const int least = spawnArgs.GetInt( "split_health" );
	const char *torso = spawnArgs.GetString( "def_torso" );
	const char *legs = spawnArgs.GetString( "ragdoll_legs" );

	if ( least <= 0 || health <= 0 || health > least || AI_DEAD || !torso[ 0 ] || !legs[ 0 ] || !idStr::Icmp( torso, GetEntityDefName() )
			|| af.IsActive() || IsHidden() || quake4Mind.mind_undying || quake4Mind.order_active ) {
		return false;
	}

	idActor *foe = enemy.GetEntity();
	idEntity *ent = NULL;
	idDict args;
	if ( !foe && attacker && attacker->IsType( idActor::Type ) && ( ReactionTo( attacker ) & ATTACK_ON_DAMAGE ) ) {
		foe = static_cast<idActor *>( attacker );
	}
	args.Set( "classname", torso );
	args.SetVector( "origin", physicsObj.GetOrigin() );
	args.SetFloat( "angle", viewAxis[ 0 ].ToYaw() );
	args.SetInt( "team", team );

	// what is left standing
	spawnArgs.Set( "ragdoll", legs );
	// from nothing, as a save loads it: parts that both have would stay in the
	// order of the whole body, and a save is read in that of the legs
	idPhysics_AF *figure = af.GetPhysics();
	for ( int i = figure->GetNumConstraints() - 1; i >= 0; i-- ) {
		figure->DeleteConstraint( i );
	}
	for ( int i = figure->GetNumBodies() - 1; i >= 0; i-- ) {
		figure->DeleteBody( i );
	}
	LoadAF();
	SetSkin( declManager->FindSkin( spawnArgs.GetString( "skin_legs" ), false ) );
	const jointHandle_t waist = animator.GetJointHandle( "waist" );
	if ( waist != INVALID_JOINT ) {
		gameLocal.quake4Effects->PlayBound( spawnArgs.GetString( "fx_bloody_explosion" ), this, waist, vec3_origin, mat3_identity );
	}
	idEntity *tether = quake4Tether.GetEntity();
	health = 0;
	Killed( inflictor, attacker, damage, dir, location );

	if ( gameLocal.SpawnEntityDef( args, &ent ) && ent && ent->IsType( idAI::Type ) ) {
		idAI *rest = static_cast<idAI *>( ent );
		if ( tether ) {
			rest->Quake4SetTether( tether );
		}
		if ( foe && foe->health > 0 ) {
			rest->SetEnemy( foe );
		}
	}
	return true;
}

/*
=====================
idAI::Quake4PartHit

The arms, legs and tanks of a harvester come off by themselves. What is left of
each stays with its keys. It has animations for walking without one of its
legs, but not two. True where it is to stumble over that.
=====================
*/
bool idAI::Quake4PartHit( int damage, int location ) {
	const char *zone = GetDamageGroup( location );

	if ( health <= 0 || !zone[ 0 ] ) {
		return false;
	}
	for ( int i = 0; ; i++ ) {
		const idStr where = spawnArgs.GetString( va( "part_%d_location", i ) );
		if ( !where.Length() ) {
			return false;
		}
		const bool leg = !where.Icmpn( "leg", 3 );
		const int left = spawnArgs.GetInt( va( "part_%d_health", i ) );
		if ( where.Icmp( zone ) || left <= 0 || ( leg && animPrefix.Length() ) ) {
			continue;
		}
		spawnArgs.SetInt( va( "part_%d_health", i ), left - damage );
		if ( left > damage ) {
			return false;
		}

		const bool right = where.Find( "right" ) >= 0;
		const char *kind = leg ? "leg" : ( !where.Icmpn( "arm", 3 ) ? "arm" : "tank" );
		const idStr surface = spawnArgs.GetString( va( "part_%d_surf", i ) );
		const jointHandle_t joint = animator.GetJointHandle( spawnArgs.GetString( va( "part_%d_joint", i ) ) );
		// and what of it can be hit
		ShowMeshes( surface + " " + surface + "_collision", false );
		if ( joint != INVALID_JOINT ) {
			gameLocal.quake4Effects->PlayBound( spawnArgs.GetString( va( "fx_destroy_part_%s", kind ) ), this, joint, vec3_origin, mat3_identity );
			gameLocal.quake4Effects->PlayBound( spawnArgs.GetString( va( "fx_destroy_part_trail_%s", kind ) ), this, joint, vec3_origin, mat3_identity, true );
		}
		if ( leg ) {
			const bool front = where.Find( "front" ) >= 0;
			animPrefix = front ? ( right ? "dmg_frt" : "dmg_flt" ) : ( right ? "dmg_brt" : "dmg_blt" );
			// the leg itself has the number of its surface
			const char *piece = spawnArgs.GetString( va( "def_leg_part%c", surface.Length() ? surface[ surface.Length() - 1 ] : '0' ) );
			idVec3 origin;
			idMat3 axis;
			if ( piece[ 0 ] && joint != INVALID_JOINT && GetJointWorldTransform( joint, gameLocal.time, origin, axis ) ) {
				idDict args;
				idEntity *ent = NULL;
				args.Set( "classname", piece );
				args.SetVector( "origin", origin );
				args.SetMatrix( "rotation", viewAxis );
				if ( gameLocal.SpawnEntityDef( args, &ent ) && ent ) {
					ent->GetPhysics()->SetLinearVelocity( viewAxis[ 1 ] * ( right ? -150.0f : 150.0f ) + idVec3( 0.0f, 0.0f, 150.0f ) );
				}
			}
		} else if ( !where.Icmpn( "arm", 3 ) ) {
			spawnArgs.Set( va( "quake4_lost_%s", spawnArgs.GetString( right ? "joint_muzzle_right_arm" : "joint_muzzle_left_arm" ) ), "1" );
			if ( Quake4Lost( spawnArgs.GetString( "joint_muzzle_right_arm" ) ) && Quake4Lost( spawnArgs.GetString( "joint_muzzle_left_arm" ) ) ) {
				spawnArgs.Set( "action_rangedAttack", "0" );
				spawnArgs.Set( "action_sprayAttack", "0" );
			}
		} else {
			spawnArgs.Set( right ? "quake4_lost_r_hopper_muzzle_flash" : "quake4_lost_l_hopper_muzzle_flash", "1" );
			if ( Quake4Lost( "r_hopper_muzzle_flash" ) && Quake4Lost( "l_hopper_muzzle_flash" ) ) {
				spawnArgs.Set( "action_rocketAttack", "0" );
			}
		}
		Quake4ReadActions();
		EndAttack();
		if ( leg ) {
			painAnim = "damaged";
		}
		return leg;
	}
}

/*
=====================
idAI::Quake4Aside

What is as big as a harvester is slow to turn, and has something for each side
=====================
*/
const char *idAI::Quake4Aside( int action ) {
	const char *what = quake4_ai_action_name( action );
	const idVec3 at = ( enemy.GetEntity()->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ) * viewAxis.Transpose();
	const float side = idMath::AngleNormalize180( RAD2DEG( idMath::ATan( at.y, at.x ) ) );	// left is above 0
	static const char * const whips[ 3 ] = { "joint_whip_left", "joint_whip_right", "joint_whip_center" };

	if ( !idStr::Icmp( what, "whipAttack" ) ) {
		const int one = side > 45.0f ? 0 : ( side < -45.0f ? 1 : ( gameLocal.random.RandomFloat() < 0.5f ? 2 : 3 ) );
		for ( int i = 0; i < 3; i++ ) {
			if ( one == i || one == 3 ) {
				// they are furthest out in the 16th frame
				PostEventSec( &AI_Quake4Strike, 16.0f / 24.0f, "whip", spawnArgs.GetString( whips[ i ] ) );
			}
		}
		return one == 0 ? "attack_left_whip" : ( one == 1 ? "attack_right_whip" : ( one == 2 ? "attack_front_whip" : "attack_all_whips" ) );
	}
	if ( !idStr::Icmp( what, "rocketAttack" ) ) {
		PostEventSec( &AI_Quake4Strike, 0.3f, "rocket", "l_hopper_muzzle_flash" );
		PostEventSec( &AI_Quake4Strike, 0.8f, "rocket", "r_hopper_muzzle_flash" );
		return spawnArgs.GetString( "action_rocketAttack_anim" );
	}
	if ( !idStr::Icmp( what, "rangedAttack" ) ) {
		const char *way = side > 20.0f ? "fire_left" : ( side < -20.0f ? "fire_right" : "fire_forward" );
		return Quake4HasAct( way ) ? way : spawnArgs.GetString( "action_rangedAttack_anim" );
	}
	if ( !idStr::Icmp( what, "meleeAttack" ) ) {
		const bool right = animPrefix.Icmp( "dmg_frt" ) && ( side < 0.0f || !animPrefix.Icmp( "dmg_flt" ) );
		if ( idMath::Fabs( side ) > 40.0f && right == ( side < 0.0f ) ) {
			return right ? "attack_rleg_fw_rt" : "attack_lleg_fw_lt";
		}
		if ( gameLocal.random.RandomFloat() < 0.5f ) {
			return right ? "attack_rleg_fw" : "attack_lleg_fw";
		}
		return right ? "attack_rleg_fw2" : "attack_lleg_fw2";
	}
	return spawnArgs.GetString( va( "action_%s_anim", what ) );
}

void idAI::Event_Quake4Strike( const char *attack, const char *jointName ) {
	const idStr what = attack;
	const idStr from = jointName;
	const jointHandle_t joint = animator.GetJointHandle( from );
	idVec3 origin;
	idMat3 axis;

	if ( health <= 0 || AI_DEAD || IsHidden() || Quake4Lost( from ) || joint == INVALID_JOINT ) {
		return;
	}
	if ( what != "whip" ) {
		Quake4PlayEffect( "fx_rocket_muzzleflash", from, false );
		Quake4Attack( what, from );
		return;
	}
	const idDict *def = gameLocal.FindEntityDefDict( spawnArgs.GetString( "def_attack_whip" ), false );
	if ( def && GetJointWorldTransform( joint, gameLocal.time, origin, axis ) ) {
		trace_t ground;
		gameLocal.RadiusDamage( origin, this, this, this, this, def->GetString( "def_splash_damage" ) );
		gameLocal.clip.TracePoint( ground, origin + idVec3( 0.0f, 0.0f, 64.0f ), origin - idVec3( 0.0f, 0.0f, 128.0f ), CONTENTS_SOLID, this );
		if ( ground.fraction < 1.0f && def->GetString( "fx_impact" )[ 0 ] ) {
			gameLocal.quake4Effects->Play( def->GetString( "fx_impact" ), ground.endpos, ground.c.normal.ToMat3() );
		}
	}
}

/*
=====================
idAI::Quake4WeaponHit

Some carry a gun that can be shot off them. How much of it is left stays with
its keys, and so does that it has none.
=====================
*/
typedef struct {
	const char *lose_zone;
	const char *lose_health;
	const char *lose_action;
	const char *lose_burst;		// the effect of it, and what stays of it
	const char *lose_trail;
} quake4AiLose_t;

static const quake4AiLose_t quake4AiLoses[] = {
	{ "gun",			"railgunHealth",		"action_railgunAttack",	"fx_railgun_explode",	"fx_railgun_burn" },
	{ "flamethrower",	"flamethrowerHealth",	"action_flameThrower",	"fx_destroy_arm",		"fx_destroy_arm_trail" }
};

void idAI::Quake4WeaponHit( int damage, int location ) {
	const char *zone = GetDamageGroup( location );

	for ( int i = 0; i < (int)( sizeof( quake4AiLoses ) / sizeof( quake4AiLoses[ 0 ] ) ); i++ ) {
		const quake4AiLose_t &lose = quake4AiLoses[ i ];
		const int left = spawnArgs.GetInt( lose.lose_health );
		if ( left <= 0 || idStr::Icmp( zone, lose.lose_zone ) ) {
			continue;
		}
		spawnArgs.SetInt( lose.lose_health, left - damage );
		if ( left > damage ) {
			return;
		}
		spawnArgs.Set( lose.lose_action, "0" );
		Quake4ReadActions();
		EndAttack();
		if ( animator.HasAnim( "damage_idle" ) ) {
			animPrefix = "damage";
		}
		const jointHandle_t joint = (jointHandle_t)location;
		gameLocal.quake4Effects->PlayBound( spawnArgs.GetString( lose.lose_burst ), this, joint, vec3_origin, mat3_identity );
		gameLocal.quake4Effects->PlayBound( spawnArgs.GetString( lose.lose_trail ), this, joint, vec3_origin, mat3_identity, true );
		Quake4RunKey( "script_postWeaponDestroyed" );
		return;
	}
}

/*
=====================
idAI::Quake4Shielded
=====================
*/
int idAI::Quake4Shielded( int damage, const idDict &damageDef, const idVec3 &dir ) {
	quake4_ai_shield_t &shield = quake4Mind.mind_shield;
	const char *effect;

	if ( shield.shield_most <= 0.0f || damageDef.GetBool( "ignoreShields" ) || health <= 0 ) {
		return damage;
	}
	const quake4_ai_shield_hit_t hit = quake4_ai_shield_hit( &shield, &damage );
	if ( hit != QUAKE4_AI_SHIELD_NONE ) {
		effect = spawnArgs.GetString( hit == QUAKE4_AI_SHIELD_BROKE ? "fx_shieldBreak" : "fx_shieldHit" );
		if ( effect[ 0 ] ) {
			gameLocal.quake4Effects->Play( effect, physicsObj.GetAbsBounds().GetCenter(), dir.LengthSqr() > 0.01f ? ( -dir ).ToMat3() : mat3_identity );
		}
		if ( hit == QUAKE4_AI_SHIELD_BROKE ) {
			StartSound( "snd_disable_shields", SND_CHANNEL_ANY, 0, false, NULL );
		}
	}
	// its level brings it to where it gets a new one
	switch ( quake4_ai_shield_asks( &shield ) ) {
		case 1:
			Event_Quake4RunKey( "requestZoneMove" );
			break;
		case 2:
			Event_Quake4RunKey( "requestRecharge" );
			break;
	}
	return damage;
}

void idAI::Event_Quake4RechargeShields( float amount ) {
	quake4_ai_shield_t &shield = quake4Mind.mind_shield;

	if ( shield.shield_left <= 0.0f ) {
		StartSound( "snd_enable_shields", SND_CHANNEL_ANY, 0, false, NULL );
	}
	idThread::ReturnFloat( health > 0 && quake4_ai_shield_charge( &shield, amount, MS2SEC( gameLocal.msecPrecise ) ) ? 1.0f : 0.0f );
}

/*
=====================
idAI::Event_Quake4JointCrawl

An effect that goes down its limbs, again and again
=====================
*/
void idAI::Event_Quake4JointCrawl( const char *effectKey, float seconds ) {
	quake4CrawlEffect = spawnArgs.GetString( effectKey );
	quake4Mind.crawl_joint = -1;
	quake4Mind.crawl_next = gameLocal.time;
	quake4Mind.crawl_until = quake4CrawlEffect.Length() ? gameLocal.time + SEC2MS( seconds ) : 0;
}

void idAI::Quake4Crawl( void ) {
	while ( quake4Mind.crawl_until && gameLocal.time >= quake4Mind.crawl_next ) {
		if ( gameLocal.time >= quake4Mind.crawl_until || animator.NumJoints() <= 1 ) {
			quake4Mind.crawl_until = 0;
			break;
		}
		if ( quake4Mind.crawl_joint > 0 ) {
			const idMD5Joint *joints = renderEntity.hModel->GetJoints();
			const idMD5Joint *parent = joints[ quake4Mind.crawl_joint ].parent;
			quake4Mind.crawl_joint = parent ? (int)( parent - joints ) : 0;
		}
		if ( quake4Mind.crawl_joint <= 0 ) {
			quake4Mind.crawl_joint = 1 + gameLocal.random.RandomInt( animator.NumJoints() - 1 );
		}
		gameLocal.quake4Effects->PlayBound( quake4CrawlEffect, this, (jointHandle_t)quake4Mind.crawl_joint, vec3_origin, mat3_identity );
		quake4Mind.crawl_next += 100;
	}
}

void idAI::Quake4Lock( void ) {
	idActor *target = enemy.GetEntity();

	if ( target ) {
		idVec3 chest, eyes;
		target->GetAIAimTargets( AI_ENEMY_VISIBLE ? target->GetPhysics()->GetOrigin() : lastVisibleEnemyPos, chest, eyes );
		memcpy( quake4Mind.lock_place, chest.ToFloatPtr(), sizeof( quake4Mind.lock_place ) );
		quake4Mind.lock_until = gameLocal.time + 1000;
	}
}

/*
=====================
idAI::Event_Quake4Chain

The end of a chain goes to where its enemy was, or comes back
=====================
*/
void idAI::Event_Quake4Chain( int left, int out ) {
	const jointHandle_t joint = animator.GetJointHandle( spawnArgs.GetString( left ? "joint_leftchain" : "joint_rightchain" ) );

	if ( joint == INVALID_JOINT ) {
		return;
	}
	if ( out && gameLocal.time < quake4Mind.lock_until ) {
		const idVec3 place( quake4Mind.lock_place[ 0 ], quake4Mind.lock_place[ 1 ], quake4Mind.lock_place[ 2 ] );
		animator.SetJointPos( joint, JOINTMOD_WORLD_OVERRIDE, ( place - renderEntity.origin ) * renderEntity.axis.Transpose() );
	} else {
		animator.ClearJoint( joint );
	}
}

void idAI::Event_Quake4Burst( void ) {
	idThread::ReturnInt( quake4_ai_burst( &quake4Mind ) );
}

/*
=====================
idAI::Quake4Attack

One shot or blow of an attack: "def_attack_<name>" says what it is
=====================
*/
void idAI::Quake4Attack( const char *attackName, const char *jointName, bool aims ) {
	const char *defName = spawnArgs.GetString( va( "def_attack_%s", attackName ) );
	const idDict *def = defName[ 0 ] ? gameLocal.FindEntityDefDict( defName, false ) : NULL;
	idEntity *ent;
	idVec3 muzzle, dir;
	idMat3 axis = viewAxis;
	if ( !def || ( health <= 0 ) || Quake4Lost( jointName ) ) {
		return;
	}
	if ( !jointName[ 0 ] ) {
		AttackMelee( defName );
		return;
	}

	idDict args = *def;
	idVec3 along( 0.0f, 0.0f, 0.0f );
	if ( spawnArgs.GetBool( va( "attack_%s_traceToNextJoint", attackName ) ) ) {
		// a claw: from this joint to the one after it, and no further
		const jointHandle_t from = animator.GetJointHandle( jointName );
		const jointHandle_t next = from != INVALID_JOINT ? animator.GetFirstChild( from ) : INVALID_JOINT;
		idVec3 begin, end;
		idMat3 unused;
		if ( next != INVALID_JOINT && GetJointWorldTransform( from, gameLocal.time, begin, unused ) && GetJointWorldTransform( next, gameLocal.time, end, unused ) ) {
			along = end - begin;
			args.SetFloat( "range", along.Normalize() + 16.0f );
		}
	}
	if ( !args.GetString( "spawnclass" )[ 0 ] || !idStr::Icmp( args.GetString( "spawnclass" ), "rvHitScan" ) ) {
		idProjectile::MakeHitscan( args );
	}
	if ( !idStr::Icmp( args.GetString( "spawnclass" ), "rvSpawnerProjectile" ) && !args.GetString( "spawner" )[ 0 ] ) {
		// what comes out of it is its own to count
		const idStr own = name + "_spawner";
		if ( !gameLocal.FindEntity( own ) ) {
			idDict spawner;
			spawner.Set( "classname", spawnArgs.GetString( "def_spawner" ) );
			spawner.Set( "name", own );
			spawner.SetVector( "origin", physicsObj.GetOrigin() );
			gameLocal.SpawnEntityDef( spawner );
		}
		args.Set( "spawner", own );
	}
	if ( animator.GetJointHandle( jointName ) == INVALID_JOINT ) {
		jointName = "";
	}
	GetMuzzle( jointName, muzzle, axis );

	if ( args.FindKey( "speed" ) && args.GetFloat( "speed" ) <= 0.0f && args.GetString( "def_damage" )[ 0 ] ) {
		// not a shot: something on it that comes down there, or where its
		// chain has gone
		if ( gameLocal.time < quake4Mind.lock_until ) {
			muzzle.Set( quake4Mind.lock_place[ 0 ], quake4Mind.lock_place[ 1 ], quake4Mind.lock_place[ 2 ] );
		}
		idEntity *list[ MAX_GENTITIES ];
		const idBounds around = idBounds( muzzle ).Expand( 48.0f );
		const int num = gameLocal.clip.EntitiesTouchingBounds( around, MASK_SHOT_BOUNDINGBOX, list, MAX_GENTITIES );
		trace_t ground;
		for ( int i = 0; i < num; i++ ) {
			if ( list[ i ] != this && list[ i ]->fl.takedamage ) {
				idVec3 away = list[ i ]->GetPhysics()->GetAbsBounds().GetCenter() - physicsObj.GetOrigin();
				away.z = 0.0f;
				away.Normalize();
				list[ i ]->Damage( this, this, away, args.GetString( "def_damage" ), 1.0f, INVALID_JOINT );
			}
		}
		gameLocal.clip.TracePoint( ground, muzzle + idVec3( 0.0f, 0.0f, 64.0f ), muzzle - idVec3( 0.0f, 0.0f, 128.0f ), CONTENTS_SOLID, this );
		if ( ground.fraction < 1.0f && args.GetString( "fx_impact" )[ 0 ] ) {
			gameLocal.quake4Effects->Play( args.GetString( "fx_impact" ), ground.endpos, ground.c.normal.ToMat3() );
		}
		return;
	}

	idActor *target = enemy.GetEntity();
	dir = axis[ 0 ];
	if ( target && ( aims || !spawnArgs.GetBool( va( "attack_%s_lockToJoint", attackName ) ) ) ) {
		idVec3 chest, eyes;
		target->GetAIAimTargets( AI_ENEMY_VISIBLE ? target->GetPhysics()->GetOrigin() : lastVisibleEnemyPos, chest, eyes );
		if ( gameLocal.time < quake4Mind.lock_until ) {
			chest.Set( quake4Mind.lock_place[ 0 ], quake4Mind.lock_place[ 1 ], quake4Mind.lock_place[ 2 ] );
		}
		dir = chest - muzzle;
		dir.Normalize();
	}
	if ( along != vec3_origin ) {
		// as wide as it is: a body that it comes down on is hit, wherever the
		// middle of the claw goes
		const idBounds wide = idBounds( vec3_origin ).Expand( 0.5f * args.GetFloat( "trace_size" ) );
		trace_t claw;
		dir = along;
		gameLocal.clip.TraceBounds( claw, muzzle, muzzle + dir * args.GetFloat( "range" ), wide, MASK_SHOT_BOUNDINGBOX, this );
		idEntity *struck = claw.fraction < 1.0f ? gameLocal.entities[ claw.c.entityNum ] : NULL;
		if ( struck && struck->IsType( idActor::Type ) && struck->fl.takedamage ) {
			struck->Damage( this, this, viewAxis[ 0 ], args.GetString( "def_damage" ), 1.0f, INVALID_JOINT );
			if ( args.GetString( "fx_impact_flesh" )[ 0 ] ) {
				gameLocal.quake4Effects->Play( args.GetString( "fx_impact_flesh" ), claw.endpos, claw.c.normal.ToMat3() );
			}
			lastAttackTime = gameLocal.time;
			return;
		}
	}
	// how many degrees it can be off by
	const float off = idMath::Sin( DEG2RAD( spawnArgs.GetFloat( va( "attack_%s_accuracy", attackName ), "2" )
		+ spawnArgs.GetFloat( va( "attack_%s_spread", attackName ) ) ) );
	dir += off * idVec3( gameLocal.random.CRandomFloat(), gameLocal.random.CRandomFloat(), gameLocal.random.CRandomFloat() );
	dir.Normalize();

	gameLocal.SpawnEntityDef( args, &ent, false );
	if ( !ent || !ent->IsType( idProjectile::Type ) ) {
		delete ent;
		return;
	}
	// from inside of it, so not through a wall it stands against
	trace_t tr;
	idProjectile *shot = static_cast<idProjectile *>( ent );
	const idVec3 center = physicsObj.GetAbsBounds().GetCenter();
	shot->Create( this, muzzle, dir );
	gameLocal.clip.Translation( tr, center, muzzle, shot->GetPhysics()->GetClipModel(), shot->GetPhysics()->GetClipModel()->GetAxis(), MASK_SHOT_RENDERMODEL, this );
	shot->Launch( tr.endpos, dir, vec3_origin );
	const char *flash = spawnArgs.GetString( va( "fx_%s_flash", attackName ), spawnArgs.GetString( va( "fx_%s_muzzleflash", attackName ), spawnArgs.GetString( "fx_muzzleflash" ) ) );
	if ( flash[ 0 ] ) {
		gameLocal.quake4Effects->PlayBound( flash, this, animator.GetJointHandle( jointName ), vec3_origin, mat3_identity );
	}
	TriggerWeaponEffects( tr.endpos );
	lastAttackTime = gameLocal.time;
}

/*
=====================
idAI::Quake4Line

One of the lines it has for something: the key as it is, or with a number. Not
those of a longer key that begins the same
=====================
*/
const char *idAI::Quake4Line( const char *key ) const {
	const int length = idStr::Length( key );
	const char *line = "";
	int count = 0;

	for ( const idKeyValue *kv = spawnArgs.MatchPrefix( key ); kv; kv = spawnArgs.MatchPrefix( key, kv ) ) {
		const char *end = kv->GetKey().c_str() + length;
		if ( *end == '_' ) {
			end++;
		}
		while ( *end >= '0' && *end <= '9' ) {
			end++;
		}
		if ( *end || !kv->GetValue().Length() ) {
			continue;
		}
		if ( gameLocal.random.RandomInt( ++count ) == 0 ) {
			line = kv->GetValue();
		}
	}
	return line;
}

// Somebody of its own near it does, or has only just stopped
bool idAI::Quake4OthersSpeak( void ) const {
	for ( idEntity *ent = gameLocal.activeEntities.Next(); ent; ent = ent->activeNode.Next() ) {
		if ( ent == this || !ent->IsType( idAI::Type ) ) {
			continue;
		}
		const idAI *other = static_cast<idAI *>( ent );
		if ( other->team == team && gameLocal.time < other->quake4Mind.mind_speak_end + 1000
				&& ( other->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).LengthSqr() < Square( 1000.0f ) ) {
			return true;
		}
	}
	return false;
}

/*
=====================
idAI::Quake4Says

What it says of itself about what goes on. Not in a scene, not over what it or
another one says already, and not each time
=====================
*/
bool idAI::Quake4Says( const char *key, float chance ) {
	if ( !com_quake4 || AI_DEAD || health <= 0 || IsHidden() || gameLocal.inCinematic
			|| quake4Mind.order_kind != QUAKE4_AI_ORDER_NONE || gameLocal.time < quake4Mind.mind_speak_end + 1500 ) {
		return false;
	}
	if ( !spawnArgs.MatchPrefix( key ) || ( chance < 1.0f && gameLocal.random.RandomFloat() >= chance ) || Quake4OthersSpeak() ) {
		return false;
	}
	const char *line = Quake4Line( key );
	if ( !line[ 0 ] ) {
		return false;
	}
	Quake4Speak( line );
	return true;
}

/*
=====================
idAI::Quake4Mourned

It was killed: what the others there have to say about that
=====================
*/
void idAI::Quake4Mourned( idEntity *attacker ) {
	const bool byPlayer = attacker && attacker->IsType( idPlayer::Type );
	const int side = attacker && attacker->IsType( idActor::Type ) ? static_cast<idActor *>( attacker )->team : team;
	idAI *mate = NULL, *witness = NULL;
	float mateAway = Square( 800.0f ), witnessAway = Square( 1200.0f );

	for ( idEntity *ent = gameLocal.activeEntities.Next(); ent; ent = ent->activeNode.Next() ) {
		if ( ent == this || !ent->IsType( idAI::Type ) ) {
			continue;
		}
		idAI *other = static_cast<idAI *>( ent );
		const float away = ( other->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).LengthSqr();
		if ( other->health <= 0 || other->IsHidden() ) {
			continue;
		}
		if ( other->team == team ) {
			if ( away < mateAway && other->spawnArgs.MatchPrefix( "lipsync_mandown" ) ) {
				mate = other;
				mateAway = away;
			}
		} else if ( other->team == side && away < witnessAway && other->spawnArgs.MatchPrefix( "lipsync_niceshot" ) ) {
			witness = other;
			witnessAway = away;
		}
	}
	if ( mate ) {
		if ( byPlayer && side == team ) {
			mate->Quake4Says( "lipsync_traitor", 1.0f );
		} else {
			mate->Quake4Says( "lipsync_mandown", mate->spawnArgs.GetFloat( "announceRate", "0.3" ) );
		}
	}
	if ( side == team ) {
		return;
	}
	idActor *foe = enemy.GetEntity();
	const bool saved = foe && foe != attacker && foe->team == side;
	if ( byPlayer ) {
		if ( saved && foe->IsType( idAI::Type ) && static_cast<idAI *>( foe )->Quake4Says( "lipsync_thanks", foe->spawnArgs.GetFloat( "announceRate", "0.3" ) ) ) {
			return;
		}
		if ( witness ) {
			witness->Quake4Says( "lipsync_niceshot", witness->spawnArgs.GetFloat( "announceRate", "0.3" ) );
		}
	} else if ( attacker->IsType( idAI::Type ) ) {
		static_cast<idAI *>( attacker )->Quake4Says( saved ? "lipsync_watchit" : "lipsync_victory", attacker->spawnArgs.GetFloat( "announceRate", "0.3" ) );
	}
}

/*
=====================
idAI::Quake4Stared

A marine asks a player who keeps standing in front of him what he wants
=====================
*/
void idAI::Quake4Stared( void ) {
	const idPlayer *player = gameLocal.GetLocalPlayer();

	// he looks at one who comes that close, unless he has something else to look at
	if ( player && player->team == team && !AI_DEAD && !enemy.GetEntity() && !gameLocal.inCinematic
			&& spawnArgs.GetBool( "lookAtPlayer" )
			&& ( gameLocal.time >= focusTime || focusEntity.GetEntity() == player )
			&& ( player->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).LengthSqr() < Square( spawnArgs.GetFloat( "focus_range", "128" ) ) ) {
		Event_LookAtEntity( gameLocal.GetLocalPlayer(), 0.5f );
	}

	if ( !player || player->team != team || AI_DEAD || enemy.GetEntity() || !spawnArgs.MatchPrefix( "lipsync_canihelpyou" ) ) {
		return;
	}
	idVec3 way = player->GetPhysics()->GetOrigin() - physicsObj.GetOrigin();
	const float distance = way.Normalize();
	if ( distance > 96.0f || way * viewAxis[ 0 ] < 0.7f || way * player->viewAxis[ 0 ] > -0.7f
			|| player->GetPhysics()->GetLinearVelocity().LengthSqr() > Square( 20.0f ) || gameLocal.time < quake4Mind.mind_speak_end ) {
		quake4Mind.rush_said = Max( quake4Mind.rush_said, gameLocal.time + 5000 );
	} else if ( gameLocal.time >= quake4Mind.rush_said ) {
		quake4Mind.rush_said = gameLocal.time + 15000;
		Quake4Says( "lipsync_canihelpyou", 1.0f );
	}
}

/*
=====================
idAI::Quake4Speak

A line is a sound of the name of its lip movements, or a key of the def
that has it
=====================
*/
void idAI::Quake4Speak( const char *speech ) {
	const idSoundShader *shader;
	int length;

	quake4Mind.mind_speak_end = gameLocal.time + 500;
	if ( !idStr::Icmpn( speech, "lipsync_", 8 ) && !spawnArgs.FindKey( speech ) ) {
		speech = Quake4Line( speech );
	} else {
		speech = spawnArgs.GetString( speech, speech );
	}
	if ( !speech[ 0 ] ) {
		return;
	}
	shader = declManager->FindSound( speech, false );
	if ( !shader ) {
		return;
	}
	idEntity *mouth = head.GetEntity() ? static_cast<idEntity *>( head.GetEntity() ) : this;
	mouth->StartSoundShader( shader, SND_CHANNEL_VOICE, 0, false, &length );
	quake4Mind.mind_speak_end = gameLocal.time + length;
}

/*
=====================
idAI::Quake4Talk

The player speaks to it
=====================
*/
void idAI::Quake4Talk( void ) {
	const int count = quake4Mind.mind_talked++;
	const char *speech = "";

	if ( quake4Mind.mind_follows ) {
		quake4Leader = quake4Leader.GetEntity() ? NULL : static_cast<idEntity *>( gameLocal.GetLocalPlayer() );
	}

	const idPlayer *player = gameLocal.GetLocalPlayer();
	if ( quake4Mind.heal_enabled && player && Quake4HealTo( true ) != Quake4HealFrom() ) {
		if ( enemy.GetEntity() ) {
			Quake4Says( "lipsync_heal_busy", 1.0f );
		}
		quake4Mind.heal_asked = 1;
		quake4Mind.heal_ready = 0;
		return;
	}

	if ( gameLocal.time < quake4Mind.mind_speak_end ) {
		return;
	}
	if ( talk_state == TALK_BUSY ) {
		quake4Mind.mind_talked--;	// that was no talk
		Quake4Says( "lipsync_busy", 1.0f );
		return;
	}
	if ( quake4Mind.heal_enabled && Quake4Says( "lipsync_heal_noheal", 1.0f ) ) {
		return;
	}
	const char *gesture = "";

	if ( count == 0 ) {
		speech = spawnArgs.GetString( "lipsync_talk_primary" );
		gesture = spawnArgs.GetString( "anim_talk_primary" );
	} else if ( count == 1 ) {
		speech = spawnArgs.GetString( "lipsync_talk_secondary" );
		gesture = spawnArgs.GetString( "anim_talk_secondary" );
	}
	for ( int i = 0; !speech[ 0 ] && i < 3; i++ ) {
		speech = spawnArgs.GetString( va( "lipsync_talk_loop%d", ( count + i ) % 3 + 1 ) );
		gesture = spawnArgs.GetString( va( "anim_talk_loop%d", ( count + i ) % 3 + 1 ) );
	}
	Quake4Speak( speech );

	// what it does meanwhile. Some name what is no animation
	if ( !gesture[ 0 ] || !animator.HasAnim( gesture ) ) {
		gesture = spawnArgs.GetString( "anim_talk" );
	}
	if ( speech[ 0 ] && gesture[ 0 ] && animator.HasAnim( gesture ) && quake4Mind.order_kind == QUAKE4_AI_ORDER_NONE && !enemy.GetEntity() ) {
		Quake4Order( QUAKE4_AI_ORDER_ANIM, this, gesture, false, true, 4.0f, 0.0f );
		quake4Mind.order_until = quake4Mind.mind_speak_end;
	}
}

/*
=====================
idAI::Quake4Order

What a script says goes before what it would do
=====================
*/
void idAI::Quake4Order( quake4_ai_order_t kind, idEntity *ent, const char *animName, bool loop, bool endWithIdle, float blendFrames, float distance ) {
	if ( AI_DEAD ) {
		return;
	}
	Quake4OutOfThrough();
	quake4Mind.cover_place = 0;
	quake4_ai_order( &quake4Mind, kind, loop, endWithIdle, idMath::FtoiFast( blendFrames ), distance );
	quake4Mind.mind_boss.beam_kind = 0;
	quake4OrderEnt = ent;
	quake4OrderAnim = animName;
	if ( !torsoAnim.state.Length() ) {
		// has not had its first turn yet: its init looks for this
		return;
	}
	SetState( kind == QUAKE4_AI_ORDER_NONE ? "state_Idle" : "state_Ordered" );
}

void idAI::Event_Quake4Action( void ) {
	const idActor *target = enemy.GetEntity();
	if ( target && !IsHidden() && spawnArgs.GetInt( "health_rageThreshold" ) > 0 && Quake4Rages() ) {
		quake4Burst = 0;
		idThread::ReturnString( "anger" );
		return;
	}
	int action = -1;
	const int walkUntil = quake4Mind.mind_boss.boss_walk_until;
	if ( walkUntil && ( gameLocal.time >= walkUntil || Quake4InTether() || quake4Mind.move_none || gameLocal.time < quake4Mind.tether_retry ) ) {
		quake4Mind.mind_boss.boss_walk_until = 0;
	}
	const idEntity *tether = ( quake4Burst > 0 && AI_ENEMY_VISIBLE ) || Quake4InTether() || quake4Mind.move_none || gameLocal.time < quake4Mind.tether_retry ? NULL : quake4Tether.GetEntity();
	const int hold = quake4Mind.mind_boss.boss_walk_until ? 3000 : tether && tether->spawnArgs.GetBool( "forceRun" ) ? 2000 : 0;
	if ( target && gameLocal.time < quake4Mind.tether_act + hold
			&& ( target->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).LengthSqr() > Square( 128.0f ) ) {
		// told to be somewhere else, it does not stay to fight, only does
		// something now and then
		target = NULL;
	}
	if ( target && !quake4Mind.mind_boss.boss_pattern && !IsHidden() && gameLocal.time >= quake4SeenTime ) {
		// between the two of them, not their centers
		const float range = ( target->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).LengthFast()
			- 0.5f * ( target->GetPhysics()->GetBounds()[ 1 ].x + physicsObj.GetBounds()[ 1 ].x );
		if ( quake4Burst > 0 && AI_ENEMY_VISIBLE && !AI_PAIN && quake4_ai_state( &quake4Mind, quake4BurstAction )->action_enabled ) {
			// goes on with its burst
			quake4Burst--;
			action = quake4BurstAction;
			quake4Mind.action_doing = action + 1;
		} else {
			action = quake4_ai_choose( &quake4Mind, gameLocal.time, range, AI_ENEMY_VISIBLE, AI_DAMAGE );
			quake4Burst = 0;
			const int most = spawnArgs.GetInt( "maxShots" );
			if ( action >= 0 && most > 1 && !idStr::Icmp( quake4_ai_action_name( action ), "rangedAttack" ) && spawnArgs.GetString( "use_aas" )[ 0 ] ) {
				const int least = Max( 1, spawnArgs.GetInt( "minShots" ) );
				quake4Burst = least + gameLocal.random.RandomInt( Max( 0, most - least ) + 1 ) - 1;
				quake4BurstAction = action;
			}
		}
		AI_DAMAGE = false;
	}
	if ( action >= 0 ) {
		quake4Mind.tether_act = gameLocal.time;
	}
	if ( action >= 0 && animator.HasAnim( "attack_all_whips" ) ) {
		idThread::ReturnString( Quake4Aside( action ) );
		return;
	}
	if ( action >= 0 && !idStr::Icmp( quake4_ai_action_name( action ), "whipAttack" ) ) {
		// where it is now: whoever goes on is not hit
		Quake4Lock();
		quake4Mind.lock_until = gameLocal.time + 1500;
		idThread::ReturnString( Quake4Whip( target->GetPhysics()->GetOrigin() ) );
		return;
	}
	if ( action >= 0 && quake4_ai_action_kind( action ) == QUAKE4_AI_EVADE && idStr::Icmp( quake4_ai_action_name( action ), "angry" ) ) {
		const char *way = Quake4Evade( action );
		idThread::ReturnString( way );
		return;
	}
	if ( action >= 0 && ( !idStr::Icmp( quake4_ai_action_name( action ), "sprayAttack" ) || !idStr::Icmp( quake4_ai_action_name( action ), "blasterAttack" ) ) ) {
		const char *other = spawnArgs.GetString( va( "action_%s_anim2", quake4_ai_action_name( action ) ) );
		if ( other[ 0 ] && gameLocal.random.RandomFloat() < 0.5f ) {
			idThread::ReturnString( other );
			return;
		}
	}
	const idStr gun = action >= 0 ? Quake4Gun( action ) : idStr( "" );
	if ( gun.Length() && !Quake4HasAct( spawnArgs.GetString( va( "action_%s_anim", quake4_ai_action_name( action ) ) ) ) ) {
		const int least = Max( 1, spawnArgs.GetInt( gun + "_minShots" ) );
		const int shots = least + gameLocal.random.RandomInt( Max( 0, spawnArgs.GetInt( gun + "_maxShots" ) - least ) + 1 );
		quake4_ai_volley( &quake4Mind, action, gameLocal.time, SEC2MS( shots * spawnArgs.GetFloat( gun + "_fire_rate", "0.2" ) ) );
		Event_Quake4Volley( gun, shots );
		idThread::ReturnString( "" );
		return;
	}
	idThread::ReturnString( action >= 0 ? spawnArgs.GetString( va( "action_%s_anim", quake4_ai_action_name( action ) ) ) : "" );
}

/*
=====================
idAI::Quake4Cover

The place it fights from, or is on its way to
=====================
*/
const quake4_cover_t *idAI::Quake4Cover( void ) const {
	const idList<quake4_cover_t> *covers = aas ? aas->GetQuake4Covers() : NULL;

	return covers && quake4Mind.cover_place > 0 && quake4Mind.cover_place <= covers->Num() ? &( *covers )[ quake4Mind.cover_place - 1 ] : NULL;
}

// Leaning out there, it would have its enemy before it
bool idAI::Quake4CoverShows( const quake4_cover_t &cover, int side ) const {
	const idActor *foe = enemy.GetEntity();
	trace_t trace;
	idVec3 eye;

	if ( !foe || !( cover.cover_flags & side ) ) {
		return false;
	}
	quake4_cover_eye( &cover, side, eye.ToFloatPtr() );
	gameLocal.clip.TracePoint( trace, eye, foe->GetEyePosition(), MASK_SHOT_BOUNDINGBOX, this );
	return trace.fraction >= 1.0f || gameLocal.GetTraceEntity( trace ) == foe;
}

/*
=====================
idAI::Quake4FindCover

The best few of all places, and of those the first it can get to and shoot from
=====================
*/
bool idAI::Quake4FindCover( void ) {
	const idActor *foe = enemy.GetEntity();
	const idList<quake4_cover_t> *covers = aas ? aas->GetQuake4Covers() : NULL;
	const idQuake4Tether *tether = static_cast<const idQuake4Tether *>( quake4Tether.GetEntity() );
	const idEntity *leader = quake4Leader.GetEntity();
	const idVec3 &org = physicsObj.GetOrigin();
	int best[ 4 ], count = 0;
	float costs[ 4 ];
	float least = 300.0f, most = 1000.0f;

	if ( !foe || !covers || !covers->Num() || quake4Mind.move_none || quake4Riding.GetEntity() ) {
		return false;
	}
	sscanf( spawnArgs.GetString( "attackRange" ), "%f %f", &least, &most );
	for ( int i = 0; i < covers->Num(); i++ ) {
		const quake4_cover_t &cover = ( *covers )[ i ];
		const idVec3 place( cover.cover_origin[ 0 ], cover.cover_origin[ 1 ], cover.cover_origin[ 2 ] );
		const float cost = quake4_cover_cost( &cover, org.ToFloatPtr(), foe->GetPhysics()->GetOrigin().ToFloatPtr(), least, most );
		int at = count;

		if ( cost < 0.0f || ( count == 4 && cost >= costs[ 3 ] ) || ( tether && tether->Out( place ) > 0.0f )
				|| ( leader && ( place - leader->GetPhysics()->GetOrigin() ).LengthSqr() > Square( 500.0f ) ) ) {
			continue;
		}
		if ( count < 4 ) {
			count++;
		} else {
			at = 3;
		}
		while ( at > 0 && costs[ at - 1 ] > cost ) {
			costs[ at ] = costs[ at - 1 ];
			best[ at ] = best[ at - 1 ];
			at--;
		}
		costs[ at ] = cost;
		best[ at ] = i;
	}
	for ( int i = 0; i < count; i++ ) {
		const quake4_cover_t &cover = ( *covers )[ best[ i ] ];
		const idVec3 place( cover.cover_origin[ 0 ], cover.cover_origin[ 1 ], cover.cover_origin[ 2 ] );
		int side = QUAKE4_COVER_LEFT;
		bool taken = false;

		while ( side <= QUAKE4_COVER_OVER && ( !Quake4CoverShows( cover, side ) || !animator.HasAnim( va( "%s_idle", quake4_cover_anim( &cover, side ) ) ) ) ) {
			side <<= 1;
		}
		if ( side > QUAKE4_COVER_OVER ) {
			continue;
		}
		for ( idEntity *ent = gameLocal.activeEntities.Next(); ent && !taken; ent = ent->activeNode.Next() ) {
			if ( ent == this || !ent->IsType( idAI::Type ) || static_cast<idAI *>( ent )->health <= 0 ) {
				continue;
			}
			const quake4_cover_t *other = static_cast<idAI *>( ent )->Quake4Cover();
			taken = ( other && ( idVec3( other->cover_origin[ 0 ], other->cover_origin[ 1 ], other->cover_origin[ 2 ] ) - place ).LengthSqr() < Square( 56.0f ) )
				|| ( ent->GetPhysics()->GetOrigin() - place ).LengthSqr() < Square( 40.0f );
		}
		if ( taken || !MoveToPosition( place ) ) {
			continue;
		}
		quake4Mind.cover_place = best[ i ] + 1;
		quake4Mind.cover_side = side;
		quake4Mind.cover_until = gameLocal.time + 8000;
		return true;
	}
	return false;
}

void idAI::Event_Quake4Cover( int step ) {
	const idActor *foe = enemy.GetEntity();
	const quake4_cover_t *cover = Quake4Cover();
	int result = 0;

	if ( step == 0 ) {
		// one more reason to is that it was hit
		if ( spawnArgs.GetBool( "tactical_cover" ) && gameLocal.time >= quake4Mind.cover_next && foe ) {
			quake4Mind.cover_next = gameLocal.time + 1500 + gameLocal.random.RandomInt( 1000 );
			result = Quake4FindCover();
			if ( result ) {
				Quake4Says( "lipsync_cover", spawnArgs.GetFloat( "announceRate", "0.3" ) );
			}
		}
	} else if ( cover ) {
		const idVec3 place( cover->cover_origin[ 0 ], cover->cover_origin[ 1 ], cover->cover_origin[ 2 ] );
		const idVec3 to( place - physicsObj.GetOrigin() );
		const idQuake4Tether *tether = static_cast<const idQuake4Tether *>( quake4Tether.GetEntity() );
		const idEntity *leader = quake4Leader.GetEntity();

		switch ( step ) {
			case 1:		// it still makes sense
				result = foe && gameLocal.time < quake4Mind.cover_until && !( tether && tether->Out( place ) > 0.0f )
					&& !( leader && ( place - leader->GetPhysics()->GetOrigin() ).LengthSqr() > Square( 700.0f ) )
					&& quake4_cover_holds( cover, foe->GetPhysics()->GetOrigin().ToFloatPtr(), 0.6f * spawnArgs.GetFloat( "aggressiveRange", "300" ) );
				break;
			case 2:		// it is there
				if ( to.ToVec2().LengthSqr() < Square( 48.0f ) && idMath::Fabs( to.z ) < 48.0f ) {
					StopMove( MOVE_STATUS_DONE );
					TurnToward( RAD2DEG( idMath::ATan( cover->cover_normal[ 1 ], cover->cover_normal[ 0 ] ) ) );
					quake4Mind.cover_until = gameLocal.time + 10000 + gameLocal.random.RandomInt( 12000 );
					quake4Mind.cover_seen = gameLocal.time;
					result = 1;
				}
				break;
			case 3:		// it can shoot from there, or another side of it is the better one now
				result = Quake4CoverShows( *cover, quake4Mind.cover_side );
				if ( result ) {
					quake4Mind.cover_seen = gameLocal.time;
				} else if ( gameLocal.time > quake4Mind.cover_seen + 6000 ) {
					quake4Mind.cover_until = 0;
				}
				break;
			default:
				quake4Mind.cover_place = 0;
				quake4Mind.cover_next = gameLocal.time + 4000 + gameLocal.random.RandomInt( 4000 );
				break;
		}
	}
	idThread::ReturnInt( result );
}

void idAI::Event_Quake4CoverAnim( void ) {
	const quake4_cover_t *cover = Quake4Cover();
	idThread::ReturnString( cover ? quake4_cover_anim( cover, quake4Mind.cover_side ) : "" );
}

// behind something it flinches there, and does not get up for it
void idAI::Event_GetPainAnim( void ) {
	const quake4_cover_t *cover = Quake4Cover();

	if ( cover && quake4Mind.cover_until > gameLocal.time && move.moveCommand == MOVE_NONE ) {
		const char *hurt = va( "%s_pain", quake4_cover_anim( cover, quake4Mind.cover_side ) );
		if ( animator.HasAnim( hurt ) ) {
			idThread::ReturnString( hurt );
			return;
		}
	}
	idThread::ReturnString( painAnim.Length() ? painAnim.c_str() : "pain" );
}

// How near it goes to its enemy, by what its def says of the way it fights
float idAI::Quake4Stand( void ) const {
	const idActor *foe = enemy.GetEntity();
	float least = 0.0f, most = 0.0f;

	if ( spawnArgs.GetBool( "forceRush" ) ) {
		return 0.0f;	// it goes on until they touch
	}
	sscanf( spawnArgs.GetString( "attackRange" ), "%f %f", &least, &most );
	// one that has cover to fight from does not run at anybody
	return quake4_ai_stand( spawnArgs.GetBool( "tactical_ranged", "1" ), spawnArgs.GetBool( "tactical_rush" ) && !spawnArgs.GetBool( "tactical_cover" ),
		foe ? ( foe->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).LengthFast() : idMath::INFINITY,
		spawnArgs.GetFloat( "aggressiveRange" ), most, 0.75f * quake4_ai_reach( &quake4Mind ) );
}

void idAI::Event_Quake4Reach( void ) {
	const float stand = Quake4Stand();

	if ( stand <= 0.0f && gameLocal.time >= quake4Mind.rush_said && AI_ENEMY_VISIBLE && spawnArgs.GetBool( "tactical_rush" ) ) {
		quake4Mind.rush_said = gameLocal.time + 8000;
		Quake4Says( spawnArgs.MatchPrefix( "lipsync_rush" ) ? "lipsync_rush" : "lipsync_moveup", spawnArgs.GetFloat( "announceRate", "0.3" ) );
	} else if ( stand > 0.0f && gameLocal.time >= quake4Mind.rush_said && AI_ENEMY_VISIBLE && enemy.GetEntity() ) {
		// it comes closer, maybe from where its enemy does not look
		const idActor *foe = enemy.GetEntity();
		idVec3 way = physicsObj.GetOrigin() - foe->GetPhysics()->GetOrigin();
		if ( way.Normalize() > stand ) {
			const bool aside = way * foe->viewAxis[ 0 ] < 0.5f && spawnArgs.MatchPrefix( "lipsync_flank" );
			quake4Mind.rush_said = gameLocal.time + 8000;
			Quake4Says( aside ? "lipsync_flank" : "lipsync_moveup", spawnArgs.GetFloat( "announceRate", "0.3" ) );
		}
	}
	idThread::ReturnFloat( stand );
}

/*
=====================
idAASQuake4Hidden

The nearest place with something between it and its enemy
=====================
*/
class idAASQuake4Hidden : public idAASCallback {
public:
	idAASQuake4Hidden( const idAI *_self, const idActor *_foe, float _least, float _most ) : self( _self ), foe( _foe ), least( _least ), most( _most ), traces( 24 ) {}

	virtual bool TestArea( const idAAS *aas, int areaNum ) {
		const idVec3 place = aas->AreaCenter( areaNum );
		trace_t trace;

		if ( traces <= 0 || ( place - self->GetPhysics()->GetOrigin() ).LengthSqr() > Square( most )
				|| ( place - foe->GetPhysics()->GetOrigin() ).LengthSqr() < Square( least ) ) {
			return false;
		}
		traces--;
		gameLocal.clip.TracePoint( trace, place + self->EyeOffset(), foe->GetEyePosition(), MASK_SOLID | CONTENTS_OPAQUE, self );
		return trace.fraction < 1.0f && trace.c.entityNum != foe->entityNumber;
	}

private:
	const idAI *			self;
	const idActor *			foe;
	float					least;
	float					most;
	int						traces;		// so many and no more at a time
};

/*
=====================
idAI::Event_Quake4Hide

Out of its enemy's sight for a while. 0 is whether to, 1 whether to go on
=====================
*/
void idAI::Event_Quake4Hide( int step ) {
	const idActor *foe = enemy.GetEntity();
	float least = 150.0f, most = 750.0f;
	int result = 0;

	if ( step == 1 ) {
		idThread::ReturnInt( foe && gameLocal.time < quake4Mind.hide_until );
		return;
	}
	if ( foe && gameLocal.time >= quake4Mind.hide_next && spawnArgs.GetBool( "tactical_hide" ) && aas && move.moveType != MOVETYPE_FLY && !quake4Mind.move_none
			&& !quake4Tether.GetEntity() && !quake4Leader.GetEntity()
			&& quake4_ai_hides( AI_ENEMY_VISIBLE, AI_DEST_UNREACHABLE && quake4_ai_reach( &quake4Mind ) <= 0.0f, health, spawnArgs.GetInt( "health" ) ) ) {
		quake4Mind.hide_next = gameLocal.time + 12000 + gameLocal.random.RandomInt( 8000 );
		sscanf( spawnArgs.GetString( "hideRange" ), "%f %f", &least, &most );
		idAASQuake4Hidden hidden( this, foe, least, most );
		aasGoal_t goal;
		const idVec3 &org = physicsObj.GetOrigin();
		if ( aas->FindNearestGoal( goal, PointReachableAreaNum( org ), org, foe->GetPhysics()->GetOrigin(), travelFlags, NULL, 0, hidden )
				&& MoveToPosition( goal.origin ) && move.moveStatus == MOVE_STATUS_MOVING ) {
			quake4Mind.hide_until = gameLocal.time + 6000;
			result = 1;
		}
	}
	idThread::ReturnInt( result );
}

/*
=====================
idAI::Event_Quake4Follow

Stays near who leads it: 0 where it is, 1 walks there, 2 runs
=====================
*/
void idAI::Event_Quake4LookAt( idEntity *ent ) {
	// until it is told to look elsewhere
	Event_LookAtEntity( ent, ent ? 100000.0f : 0.0f );
}

void idAI::Event_Quake4SetMoveSpeed( float pace ) {
	quake4Mind.move_pace = idMath::FtoiFast( pace );
}

void idAI::Event_Quake4EnableMovement( void ) {
	quake4Mind.move_none = 0;
}

void idAI::Event_Quake4DisableMovement( void ) {
	quake4Mind.move_none = 1;
	StopMove( MOVE_STATUS_DONE );
}

// whether enemies go for it
void idAI::Event_Quake4EnableTarget( void ) {
	fl.notarget = false;
}

void idAI::Event_Quake4DisableTarget( void ) {
	fl.notarget = true;
}

void idAI::Event_Quake4EnableHeal( void ) {
	quake4Mind.heal_enabled = 1;
}

void idAI::Event_Quake4DisableHeal( void ) {
	quake4Mind.heal_enabled = 0;
	quake4Mind.heal_asked = 0;
}

void idAI::Event_Quake4TakePatient( idEntity *patient ) {
	quake4Mind.heal_asked = 1;
	quake4Mind.heal_ready = 0;
}

// what it would make of the player's health
int idAI::Quake4HealTo( bool asked ) const {
	const idPlayer *player = gameLocal.GetLocalPlayer();

	if ( !player || player->health <= 0 ) {
		return Quake4HealFrom();
	}
	const bool strogg = player->spawnArgs.GetBool( "strogg" );
	return quake4_ai_heal_to( Quake4HealFrom(), spawnArgs.GetBool( "tech" ) ? player->inventory.maxarmor : player->inventory.maxHealth,
		spawnArgs.GetInt( strogg ? "minStroggHeal" : "minMarineHeal", "35" ),
		spawnArgs.GetInt( strogg ? "maxStroggHeal" : "maxMarineHeal", strogg ? "100" : "75" ), spawnArgs.GetInt( "healAmt", "50" ), asked );
}

// A medic is there for the player's health, a tech for the armor
int idAI::Quake4HealFrom( void ) const {
	const idPlayer *player = gameLocal.GetLocalPlayer();

	if ( !player ) {
		return 0;
	}
	return spawnArgs.GetBool( "tech" ) ? player->inventory.armor : player->health;
}

/*
=====================
idAI::Event_Quake4Heal

The steps of a medic: 0 is whether there is something to do, 1 that it goes to
the player, and is 0 on its way, 1 there and 2 if it can not, 2 that it heals
=====================
*/
void idAI::Event_Quake4Heal( int step ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	int result = 0;

	if ( !player || !spawnArgs.FindKey( "healAmt" ) ) {
		idThread::ReturnInt( step == 1 ? 2 : 0 );
		return;
	}
	const float away = ( player->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).LengthFast();
	const bool asked = quake4Mind.heal_asked != 0;

	switch ( step ) {
		case 0:
			if ( away >= 90.0f && spawnArgs.GetBool( "stationary" ) ) {
				// one has to come to it
				if ( away < 640.0f && quake4Mind.heal_enabled && !enemy.GetEntity() && gameLocal.time >= quake4Mind.mind_speak_end + 10000
						&& Quake4HealTo( true ) != Quake4HealFrom() && CanSee( player, false ) ) {
					Quake4Says( spawnArgs.GetBool( "tech" ) ? "lipsync_call_player_tech" : "lipsync_call_player", 1.0f );
				}
				break;
			}
			if ( ( quake4Mind.heal_enabled || asked ) && gameLocal.time >= quake4Mind.heal_ready
					&& ( asked || ( !spawnArgs.GetBool( "noAutoHeal" ) && away < spawnArgs.GetFloat( "patientRange", "640" ) && CanSee( player, false ) ) )
					&& Quake4HealTo( asked ) != Quake4HealFrom() ) {
				quake4Mind.heal_until = gameLocal.time + 8000;
				result = 1;
			} else {
				quake4Mind.heal_asked = 0;
			}
			break;
		case 1:
			if ( away < 90.0f ) {
				StopMove( MOVE_STATUS_DONE );
				FaceEntity( player );
				if ( gameLocal.time >= quake4Mind.mind_speak_end ) {
					Event_SpeakRandom( "lipsync_heal_start" );
				}
				result = 1;
			} else if ( gameLocal.time > quake4Mind.heal_until || quake4Mind.move_none || player->health <= 0 ) {
				StopMove( MOVE_STATUS_DONE );
				quake4Mind.heal_ready = gameLocal.time + 5000;
				quake4Mind.heal_asked = 0;
				result = 2;
			} else if ( move.moveCommand != MOVE_TO_ENTITY || AI_MOVE_DONE ) {
				MoveToEntity( player );
			}
			break;
		case 2:
			if ( away < 160.0f && player->health > 0 ) {
				if ( spawnArgs.GetBool( "tech" ) ) {
					player->inventory.armor = Quake4HealTo( true );
					StartSound( "snd_tech_tool_repair", SND_CHANNEL_ITEM, 0, false, NULL );
				} else {
					player->health = Quake4HealTo( true );
					StartSound( "snd_med_gun_heal", SND_CHANNEL_ITEM, 0, false, NULL );
				}
				result = 1;
			}
			quake4Mind.heal_asked = 0;
			quake4Mind.heal_ready = gameLocal.time + 3000 + SEC2MS( spawnArgs.GetFloat( "healWait" ) );
			break;
		default:
			break;
	}
	idThread::ReturnInt( result );
}

// a script can have it that it always runs, or walks
void idAI::Event_Quake4Pace( int pace ) {
	if ( pace > 0 && quake4Mind.move_pace ) {
		pace = quake4Mind.move_pace == 1 ? 2 : 1;
	}
	idThread::ReturnInt( pace );
}

void idAI::Event_Quake4Flashlight( int on ) {
	if ( !quake4Lamp.Works() ) {
		quake4Lamp.Setup( spawnArgs );
	}
	quake4Lamp.Turn( on != 0 );
	ShowMeshes( spawnArgs.GetString( "flashlight_flaresurf" ), on != 0 );
	gameLocal.quake4Effects->Stop( this, spawnArgs.GetString( "fx_flashlight", "none" ) );
	if ( on ) {
		Quake4PlayEffect( "fx_flashlight", spawnArgs.GetString( "joint_flashlight" ), true );
	}
	StartSound( "snd_flashlight", SND_CHANNEL_ITEM, 0, false, NULL );
}

void idAI::Event_Quake4Prey( void ) {
	idPlayer *player = gameLocal.GetLocalPlayer();

	idThread::ReturnEntity( quake4Hunts && player && player->health > 0 && !player->fl.notarget && ( ReactionTo( player ) & ATTACK_ON_SIGHT ) ? player : NULL );
}

void idAI::Quake4SetTether( idEntity *tether ) {
	const bool clear = tether && tether->IsType( idQuake4Tether::Type ) && static_cast<idQuake4Tether *>( tether )->Tether().tether_kind == QUAKE4_AI_TETHER_NONE;

	quake4Tether = clear ? NULL : tether;
	if ( quake4Mind.tether_going ) {
		quake4Mind.tether_going = 0;
		StopMove( MOVE_STATUS_DONE );
	}
	quake4Mind.tether_retry = 0;
	quake4Mind.tether_met = 0;
	quake4Mind.tether_act = gameLocal.time;
	quake4Mind.mind_boss.boss_walk_until = quake4Tether.GetEntity() ? gameLocal.time + 10000 : 0;
	if ( !tether ) {
		return;
	}
	if ( tether->spawnArgs.GetBool( "becomeAggressive" ) ) {
		Quake4SetPassive( false );
	} else if ( tether->spawnArgs.GetBool( "becomePassive" ) ) {
		Quake4SetPassive( true );
	}
}

void idAI::Quake4SetPassive( bool passive ) {
	quake4Mind.mind_passive = passive;
	if ( passive ) {
		ClearEnemy();
	} else if ( com_quake4 && health > 0 && !IsHidden() && !enemy.GetEntity() ) {
		// who its level says was not to be gone for before
		Quake4Woken();
	}
}

void idAI::Quake4Enter( void ) {
	if ( IsHidden() && health > 0 && quake4Mind.order_active ) {
		Event_BecomeSolid();
		Show();
	}
}

bool idAI::Quake4InTether( void ) const {
	const idEntity *tether = quake4Tether.GetEntity();

	return !tether || static_cast<const idQuake4Tether *>( tether )->Out( physicsObj.GetOrigin() ) <= 0.0f;
}

/*
=====================
idAI::Quake4FlyTo

Where one that flies was told to go: the place itself if nothing is in
between, or the next on its way
=====================
*/
bool idAI::Quake4FlyTo( idVec3 &place ) {
	const idEntity *goal = quake4Mind.order_kind == QUAKE4_AI_ORDER_MOVE && quake4Mind.order_active ? quake4OrderEnt.GetEntity()
		: ( quake4Mind.tether_going ? quake4Tether.GetEntity() : NULL );
	trace_t tr;

	if ( !goal || move.moveCommand <= MOVE_NONE || move.moveCommand == MOVE_FACE_ENEMY || move.moveCommand == MOVE_FACE_ENTITY ) {
		return false;
	}
	place = goal->GetPhysics()->GetOrigin();
	gameLocal.clip.Translation( tr, physicsObj.GetOrigin(), place, physicsObj.GetClipModel(), mat3_identity, MASK_SOLID, this );
	if ( tr.fraction < 1.0f && ( tr.endpos - place ).LengthSqr() > Square( 32.0f ) ) {
		idVec3 next;
		if ( GetMovePos( next ) ) {
			place = next;
		}
	}
	return true;
}

bool idAI::Quake4MetTether( void ) const {
	return quake4Tether.GetEntity() ? Quake4InTether() : gameLocal.time < quake4Mind.tether_met;
}

/*
=====================
idAASQuake4Sight

A place in the tether its enemy can be seen from
=====================
*/
class idAASQuake4Sight : public idAASCallback {
public:
	idAASQuake4Sight( const idAI *_self, const idActor *_foe, const idQuake4Tether *_tether ) : self( _self ), foe( _foe ), tether( _tether ), traces( 24 ) {}

	virtual bool TestArea( const idAAS *aas, int areaNum ) {
		const idVec3 place = aas->AreaCenter( areaNum );
		trace_t trace;
		if ( traces <= 0 || tether->Out( place ) > -8.0f || ( place - self->GetPhysics()->GetOrigin() ).LengthSqr() < Square( 48.0f ) ) {
			return false;
		}
		traces--;
		gameLocal.clip.TracePoint( trace, place + self->EyeOffset(), foe->GetEyePosition(), MASK_SOLID | CONTENTS_OPAQUE, self );
		return trace.fraction >= 1.0f || trace.c.entityNum == foe->entityNumber;
	}

private:
	const idAI *			self;
	const idActor *			foe;
	const idQuake4Tether *	tether;
	int						traces;		// so many and no more at a time
};

/*
=====================
idAI::Quake4FliesIn

Routes lead over floors only, and the middle of a tether can be past the edge of
a roof. Who flies goes straight there, as far as it is let, if that is in it
=====================
*/
bool idAI::Quake4FliesIn( const idQuake4Tether *tether ) {
	const idVec3 &org = physicsObj.GetOrigin();
	idVec3 way = tether->GetPhysics()->GetOrigin() - org;
	const float length = way.Normalize();
	trace_t tr;

	if ( move.moveType != MOVETYPE_FLY ) {
		return false;
	}
	gameLocal.clip.Translation( tr, org, org + way * length, physicsObj.GetClipModel(), physicsObj.GetClipModel()->GetAxis(), MASK_MONSTERSOLID, this );
	const idVec3 place = tr.fraction < 1.0f ? tr.endpos - way * 8.0f : tr.endpos;
	return tether->Out( place ) <= 0.0f && DirectMoveToPosition( place );
}

/*
=====================
idAI::Event_Quake4Tether

0 where it can do as it likes, 1 and 2 while it walks or runs to where it is
to be, 3 if it is there and what it is after is not
=====================
*/
void idAI::Event_Quake4Tether( void ) {
	const idEntity *ent = quake4Tether.GetEntity();

	if ( !ent || quake4Mind.move_none ) {
		idThread::ReturnInt( 0 );
		return;
	}

	const quake4_ai_tether_t &tether = static_cast<const idQuake4Tether *>( ent )->Tether();
	const float out = static_cast<const idQuake4Tether *>( ent )->Out( physicsObj.GetOrigin() );
	const float well = tether.tether_kind == QUAKE4_AI_TETHER_RADIUS ? -0.5f * tether.tether_range : -24.0f;

	if ( quake4Mind.tether_going ) {
		if ( ( quake4Mind.tether_going == 3 ? AI_ENEMY_VISIBLE || !enemy.GetEntity() : out <= well ) || AI_MOVE_DONE || AI_DEST_UNREACHABLE ) {
			if ( AI_DEST_UNREACHABLE ) {
				quake4Mind.tether_retry = gameLocal.time + 1000;
			}
			quake4Mind.tether_going = 0;
			StopMove( MOVE_STATUS_DONE );
			if ( out <= 0.0f && ( ent->spawnArgs.GetBool( "autoBreak" ) || ent->spawnArgs.GetBool( "tetherautobreak" ) ) ) {
				quake4Tether = NULL;
				quake4Mind.tether_met = gameLocal.time + 1000;
			}
		}
	} else if ( out > 0.0f && gameLocal.time >= quake4Mind.tether_retry ) {
		if ( MoveToPosition( ent->GetPhysics()->GetOrigin() ) || Quake4FliesIn( static_cast<const idQuake4Tether *>( ent ) ) ) {
			quake4Mind.tether_going = !ent->spawnArgs.GetBool( "forceWalk" ) && ( ent->spawnArgs.GetBool( "forceRun" ) || enemy.GetEntity() || out > 300.0f ) ? 2 : 1;
		} else {
			quake4Mind.tether_retry = gameLocal.time + 1000;
		}
	}
	if ( quake4Mind.tether_going ) {
		idThread::ReturnInt( quake4Mind.tether_going == 1 ? 1 : 2 );
		return;
	}
	const idActor *foe = enemy.GetEntity();
	if ( !foe || static_cast<const idQuake4Tether *>( ent )->Out( foe->GetPhysics()->GetOrigin() ) <= 0.0f ) {
		idThread::ReturnInt( 0 );
		return;
	}
	// it does not wait behind a wall for who does not come: now and then it
	// goes where it sees him. When is told by the clock, for each another time
	const int mine = entityNumber * 397;
	if ( !AI_ENEMY_VISIBLE && aas && move.moveType != MOVETYPE_FLY && out <= 0.0f && ( gameLocal.time + mine ) / 3000 != ( gameLocal.previousTime + mine ) / 3000
			&& ( foe->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).LengthSqr() < Square( 2048.0f ) ) {
		idAASQuake4Sight sight( this, foe, static_cast<const idQuake4Tether *>( ent ) );
		aasGoal_t goal;
		const idVec3 &org = physicsObj.GetOrigin();
		if ( aas->FindNearestGoal( goal, PointReachableAreaNum( org ), org, foe->GetPhysics()->GetOrigin(), travelFlags, NULL, 0, sight ) && MoveToPosition( goal.origin ) ) {
			quake4Mind.tether_going = 3;
			idThread::ReturnInt( 2 );
			return;
		}
	}
	idThread::ReturnInt( 3 );
}

void idAI::Event_Quake4IsMoving( void ) {
	idThread::ReturnInt( AI_FORWARD && !AI_MOVE_DONE );
}

void idAI::Event_Quake4Follow( void ) {
	if ( spawnArgs.GetString( "leader" )[ 0 ] ) {
		// whoever its level says, once
		quake4Leader = gameLocal.FindEntity( spawnArgs.GetString( "leader" ) );
		if ( quake4Leader.GetEntity() ) {
			spawnArgs.Set( "leader", "" );
		}
	}
	idEntity *leader = quake4Leader.GetEntity();
	int pace = 0;

	const idEntity *tether = quake4Tether.GetEntity();
	if ( leader && tether && static_cast<const idQuake4Tether *>( tether )->Out( leader->GetPhysics()->GetOrigin() ) > 0.0f ) {
		// its place comes first, or it goes to and fro between the two
		if ( AI_FORWARD ) {
			StopMove( MOVE_STATUS_DONE );
		}
		leader = NULL;
	}

	if ( leader && !quake4Mind.order_active && !quake4Mind.move_none ) {
		const float distance = ( leader->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).LengthFast();
		float least = 110.0f, most = 200.0f;

		// how close it comes, and how far it lets him go first
		sscanf( spawnArgs.GetString( "followRange" ), "%f %f", &least, &most );
		if ( distance > ( AI_FORWARD ? least : most ) ) {
			pace = distance > 300.0f ? 2 : 1;
			MoveToEntity( leader );
		} else if ( AI_FORWARD ) {
			StopMove( MOVE_STATUS_DONE );
		}
	}
	idThread::ReturnInt( pace );
}

void idAI::Event_Quake4Order( int which ) {
	const int values[] = { quake4Mind.order_kind, quake4Mind.order_loop, quake4Mind.order_end_idle, quake4Mind.order_blend, quake4Mind.mind_passive, gameLocal.time < quake4Mind.order_until };

	idThread::ReturnInt( which >= 0 && which < 6 ? values[ which ] : 0 );
}

void idAI::Event_Quake4OrderAnim( void ) {
	idThread::ReturnString( quake4OrderAnim );
}

void idAI::Event_Quake4Calm( void ) {
	idThread::ReturnString( quake4CalmPrefix );
}

void idAI::Event_ForcePosture( int posture ) {
	static const char * const prefixes[] = { "relaxed", "unarmed", "at_attention" };

	quake4CalmPrefix = posture >= 7 && posture <= 9 ? prefixes[ posture - 7 ] : "relaxed";
}

void idAI::Event_SetPassivePrefix( const char *animNamePrefix ) {
	quake4CalmPrefix = animNamePrefix;
}

// is at something that a level told it to do, and that comes to an end
bool idAI::Quake4HasOrder( void ) const {
	return com_quake4 && health > 0 && !fl.hidden && ( ( quake4Mind.order_active && !quake4Mind.order_loop ) || !Quake4InTether() );
}

void idAI::Event_Quake4OrderMove( void ) {
	quake4Mind.tether_going = 0;
	MoveToEntity( quake4OrderEnt.GetEntity() );
}

void idAI::Event_Quake4OrderFace( void ) {
	if ( quake4Mind.order_kind == QUAKE4_AI_ORDER_JUMP ) {
		const idEntity *mark = quake4OrderEnt.GetEntity();
		if ( mark ) {
			// a window it goes through can be no wider than it is
			idVec3 to = mark->GetPhysics()->GetOrigin();
			to.z = physicsObj.GetOrigin().z;
			if ( ( to - physicsObj.GetOrigin() ).LengthFast() < 32.0f ) {
				SlideToPosition( to, 0.2f );
			}
		}
		TurnToward( quake4Mind.order_distance );
		return;
	}
	FaceEntity( quake4OrderEnt.GetEntity() );
}

void idAI::Event_Quake4OrderNear( void ) {
	const idEntity *ent = quake4OrderEnt.GetEntity();
	float reach = Max( quake4Mind.order_distance, 24.0f );

	if ( move.moveType == MOVETYPE_FLY && gameLocal.time > move.startTime + 1000 && physicsObj.GetLinearVelocity().LengthSqr() < Square( 8.0f ) ) {
		// what it is sent to is in a wall, as far as it is concerned
		reach += physicsObj.GetBounds()[ 1 ].x;
	}
	idThread::ReturnInt( !ent || AI_MOVE_DONE || ( ent->GetPhysics()->GetOrigin() - physicsObj.GetOrigin() ).LengthFast() < reach );
}

void idAI::Event_Quake4OrderDone( void ) {
	Quake4OutOfThrough();
	quake4_ai_order_done( &quake4Mind );
}

// The script a level begins it with runs once, when it is there: one that is
// hidden at first jumps out, or calls for others, only when it comes out
void idAI::Quake4Begins( void ) {
	if ( spawnArgs.GetString( "script_init" )[ 0 ] && !spawnArgs.GetBool( "quake4_begun" ) ) {
		spawnArgs.SetBool( "quake4_begun", true );
		PostEventMS( &AI_Quake4RunKey, 0, "script_init" );
	}
}

void idAI::Event_Quake4RunKey( const char *keyName ) {
	Quake4RunKey( keyName );
}

// the number of the thread it runs in, or 0
int idAI::Quake4RunKey( const char *keyName ) {
	const char *funcname = spawnArgs.GetString( keyName );
	const function_t *func = funcname[ 0 ] ? gameLocal.program.FindFunction( funcname ) : NULL;

	if ( !func && funcname[ 0 ] ) {
		// a def has the name alone: it is where those are that the level gives it
		static const char * const others[] = { "script_init", "script_death" };
		for ( int i = 0; i < 2 && !func; i++ ) {
			idStr where = spawnArgs.GetString( others[ i ] );
			const int end = where.Find( "::" );
			if ( end > 0 ) {
				func = gameLocal.program.FindFunction( where.Left( end + 2 ) + funcname );
			}
		}
	}
	if ( func ) {
		idThread *thread = new idThread();
		// levels end one by its name
		thread->SetThreadName( func->Name() );
		if ( func->type->NumParameters() == 1 ) {
			thread->CallFunction( this, func, false );
		} else {
			thread->CallFunction( func, false );
		}
		thread->DelayedStart( 0 );
		return thread->GetThreadNum();
	}
	return 0;
}

void idAI::Event_ScriptedAnim( const char *animName, float blendFrames, float loop, float endWithIdle ) {
	if ( !animator.HasAnim( animName ) ) {
		gameLocal.DPrintf( "no '%s' for '%s' to play\n", animName, name.c_str() );
		return;
	}
	Quake4ComeOut();
	Quake4Order( QUAKE4_AI_ORDER_ANIM, NULL, animName, loop != 0.0f, endWithIdle != 0.0f, blendFrames, 0.0f );
	if ( quake4Mind.order_active && !loop && physicsObj.GetClipMask()
			&& gameLocal.clip.Contents( physicsObj.GetOrigin(), physicsObj.GetClipModel(), mat3_identity, CONTENTS_SOLID | CONTENTS_MONSTERCLIP, this ) ) {
		// where characters are not to go, that it comes out of
		quake4Mind.order_through = physicsObj.GetClipMask();
		physicsObj.SetClipMask( 0 );
	}
}

void idAI::Quake4OutOfThrough( void ) {
	if ( quake4Mind.order_through ) {
		physicsObj.SetClipMask( quake4Mind.order_through );
		quake4Mind.order_through = 0;
	}
}

// being told what to do is what one waited for that a level had hidden
void idAI::Quake4ComeOut( void ) {
	if ( IsHidden() && health > 0 && spawnArgs.GetBool( "hide" ) ) {
		Event_BecomeSolid();
		Show();
	}
}

void idAI::Event_ScriptedMove( idEntity *ent, float minDist, float endWithIdle ) {
	Quake4ComeOut();
	Quake4Order( QUAKE4_AI_ORDER_MOVE, ent, "", false, endWithIdle != 0.0f, 0.0f, minDist );
}

void idAI::Event_ScriptedFace( idEntity *ent, float endWithIdle ) {
	Quake4Order( QUAKE4_AI_ORDER_FACE, ent, "", false, endWithIdle != 0.0f, 0.0f, 0.0f );
}

void idAI::Event_ScriptedJumpDown( float yaw ) {
	if ( animator.HasAnim( "jumpdown_start" ) ) {
		// the place it was sent to before is the one to jump from
		Quake4Order( QUAKE4_AI_ORDER_JUMP, quake4OrderEnt.GetEntity(), "jumpdown", false, true, 0.0f, yaw );
	}
}

// what a place says is to be done there, for as long as it says
void idAI::Event_ScriptedAction( idEntity *ent, float endWithIdle ) {
	const char *action = ent ? ent->spawnArgs.GetString( "action" ) : "";

	if ( action[ 0 ] && animator.HasAnim( action ) ) {
		Quake4Order( QUAKE4_AI_ORDER_ANIM, ent, action, false, endWithIdle != 0.0f, 4.0f, 0.0f );
		quake4Mind.order_until = gameLocal.time + SEC2MS( ent->spawnArgs.GetFloat( "duration" ) );
	}
}

void idAI::Event_ScriptedStop( void ) {
	Quake4Order( QUAKE4_AI_ORDER_NONE, NULL, "", false, false, 0.0f, 0.0f );
}

void idAI::Event_ScriptedDone( void ) {
	if ( quake4Mind.order_active && quake4Mind.order_loop == 0 ) {
		idThread::ReturnInt( 0 );
	} else if ( quake4Mind.order_kind == QUAKE4_AI_ORDER_NONE ) {
		idEntity::Event_ScriptedDone();
	} else {
		quake4Mind.order_kind = QUAKE4_AI_ORDER_NONE;
		idThread::ReturnInt( 1 );
	}
}

void idAI::Event_SpeakRandom( const char *speech ) {
	const char *one = "";

	if ( spawnArgs.GetBool( "tech" ) && !idStr::Icmpn( speech, "lipsync_heal_", 13 ) ) {
		one = Quake4Line( va( "%s_tech", speech ) );
	}
	if ( !one[ 0 ] ) {
		one = Quake4Line( speech );
	}
	if ( one[ 0 ] ) {
		Quake4Speak( one );
	}
}

void idAI::Event_Speak( const char *speech ) {
	Quake4Speak( speech );
}

void idAI::Event_IsSpeaking( void ) {
	idThread::ReturnInt( gameLocal.time < quake4Mind.mind_speak_end );
}

void idAI::Event_SetLeader( idEntity *ent ) {
	quake4Leader = ent;
}

void idAI::Event_GetLeader( void ) {
	idThread::ReturnEntity( quake4Leader.GetEntity() );
}

void idAI::Event_BecomePassive( float ignoreEnemies ) {
	quake4Mind.mind_passive = 1;
	ClearEnemy();
}

void idAI::Event_BecomeAggressive( void ) {
	Quake4SetPassive( false );
}

void idAI::Event_SetUndying( float yes ) {
	quake4Mind.mind_undying = yes != 0.0f;
}

void idAI::Event_TakeDamage( float yes ) {
	fl.takedamage = yes != 0.0f;
}

/*
===============================================================================

	Its bosses, that a level has go through a fight one move after another.
	Which is next is chosen in quake4_ai.c.

===============================================================================
*/

void idAI::Event_Quake4Boss( void ) {
	quake4_ai_move_t next = QUAKE4_AI_MOVE_NONE;

	if ( quake4Mind.mind_boss.boss_walk_until && ( Quake4InTether() || quake4Mind.move_none ) ) {
		quake4Mind.mind_boss.boss_walk_until = 0;
	}
	if ( health > 0 && !IsHidden() ) {
		next = quake4_ai_boss_take( &quake4Mind.mind_boss, gameLocal.time );
	}
	idThread::ReturnString( quake4_ai_boss_anim( next ) );
}

void idAI::Event_Quake4Air( void ) {
	idThread::ReturnInt( quake4Mind.mind_boss.boss_air );
}

void idAI::Event_Quake4SetNextAction( const char *action ) {
	quake4_ai_boss_t &boss = quake4Mind.mind_boss;
	bool accepted = false;

	if ( health <= 0 || boss.boss_form == 1 ) {
		idThread::ReturnFloat( 0.0f );
		return;
	}
	if ( boss.boss_thread ) {
		if ( idThread::GetThread( boss.boss_thread ) ) {
			idThread::ReturnFloat( 0.0f );
			return;
		}
		// the level is through with it, and may have left it as it was
		boss.boss_thread = 0;
		boss.boss_busy = 0;
		if ( quake4Mind.order_kind != QUAKE4_AI_ORDER_NONE && ( quake4Mind.order_loop || !quake4Mind.order_active ) ) {
			Quake4Order( QUAKE4_AI_ORDER_NONE, NULL, "", false, false, 0.0f, 0.0f );
		}
	}
	if ( !quake4Mind.order_active ) {
		accepted = quake4_ai_boss_ask( &boss, action ) != 0;
	}
	idThread::ReturnFloat( accepted ? 1.0f : 0.0f );
}

void idAI::Event_Quake4EnablePatternMode( void ) {
	quake4Mind.mind_boss.boss_pattern = 1;
	quake4Hunts = true;
}

void idAI::Event_Quake4AllowMoreSpawns( void ) {
	quake4Mind.mind_boss.boss_spawns = animator.HasAnim( quake4_ai_boss_anim( QUAKE4_AI_MOVE_SPAWN ) );
}

void idAI::Event_Quake4ToggleCornerState( float cornered ) {
	quake4Mind.mind_boss.boss_cornered = cornered != 0.0f && spawnArgs.GetString( "script_teleport" )[ 0 ] != '\0';
}

void idAI::Event_Quake4ForceTakeoff( void ) {
	if ( !quake4Mind.mind_boss.boss_air ) {
		quake4Mind.mind_boss.boss_flight = QUAKE4_AI_MOVE_TAKEOFF;
	}
	quake4Hunts = true;
}

void idAI::Event_Quake4ForceLanding( void ) {
	if ( quake4Mind.mind_boss.boss_air ) {
		quake4Mind.mind_boss.boss_flight = QUAKE4_AI_MOVE_LAND;
	}
}

void idAI::Event_Quake4ForceWalkMode( void ) {
	quake4Mind.mind_boss.boss_flight = 0;
	Quake4SetAir( false );
}

// no level lets it: they all say when it is to fly and when not
void idAI::Event_Quake4AllowAutopilot( float allow ) {
	quake4Hunts = true;
}

void idAI::Event_Quake4SetBattleStage( float stage ) {
	quake4Mind.mind_boss.boss_stage = idMath::FtoiFast( stage );
}

void idAI::Event_Quake4IsTethered( void ) {
	idThread::ReturnFloat( quake4Tether.GetEntity() ? 1.0f : 0.0f );
}

void idAI::Event_Quake4IsWithinTether( void ) {
	idThread::ReturnFloat( Quake4InTether() ? 1.0f : 0.0f );
}

void idAI::Event_Quake4SetScript( const char *when, const char *function ) {
	spawnArgs.Set( va( "script_%s", when ), function );
}

void idAI::Event_Quake4DisableDamage( void ) {
	fl.takedamage = false;
}

void idAI::Quake4SetAir( bool air ) {
	quake4Mind.mind_boss.boss_air = air;
	StopMove( MOVE_STATUS_DONE );
	Event_SetMoveType( air ? MOVETYPE_FLY : MOVETYPE_ANIM );
	physicsObj.SetLinearVelocity( vec3_zero );
	if ( air ) {
		StartSound( "snd_fly", SND_CHANNEL_AMBIENT, 0, false, NULL );
	} else {
		StopSound( SND_CHANNEL_AMBIENT, false );
	}
}

/*
=====================
idAI::Quake4Falls

One whose legs come off does not die with them, and one the story has the
better of the player does not either
=====================
*/
bool idAI::Quake4Falls( void ) {
	quake4_ai_boss_t &boss = quake4Mind.mind_boss;

	if ( !boss.boss_pattern || boss.boss_form || !spawnArgs.GetString( "surface_legs" )[ 0 ] ) {
		return false;
	}
	boss.boss_form = 1;
	boss.boss_next = 0;
	boss.boss_spawns = 0;
	boss.boss_cornered = 0;
	boss.beam_kind = 0;
	quake4_ai_order( &quake4Mind, QUAKE4_AI_ORDER_NONE, 0, 0, 0, 0.0f );
	StopSound( SND_CHANNEL_VOICE, false );
	StopMove( MOVE_STATUS_DONE );
	fl.takedamage = false;
	Quake4RunKey( "script_death" );
	if ( spawnArgs.GetBool( "junior" ) ) {
		// its level looks for this
		health = 0;
		SetState( "state_Win" );
	} else {
		health = 1;
		SetState( "state_Down" );
	}
	return true;
}

void idAI::Event_Quake4Separate( void ) {
	if ( quake4Mind.mind_boss.boss_form == 1 ) {
		SetState( "state_Rise" );
	}
}

// what it stood on stays there
void idAI::Quake4LeaveLegs( void ) {
	const char *surface = spawnArgs.GetString( "surface_legs" );
	const idStr legsClass = va( "%s_legs", spawnArgs.GetString( "classname" ) );
	idEntity *legs = NULL;

	ShowMeshes( surface, false );
	if ( gameLocal.FindEntityDefDict( legsClass, false ) ) {
		idDict args;
		args.Set( "classname", legsClass );
		args.SetVector( "origin", physicsObj.GetOrigin() );
		args.SetFloat( "angle", current_yaw );
		args.Set( "anim", "idle" );
		gameLocal.SpawnEntityDef( args, &legs );
	}
	if ( legs ) {
		legs->GetPhysics()->SetContents( 0 );
		legs->fl.takedamage = false;
		spawnArgs.Set( "legs_name", legs->name );
	}
}

void idAI::Event_Quake4BossStep( int step ) {
	quake4_ai_boss_t &boss = quake4Mind.mind_boss;

	switch ( step ) {
		case 1:
			boss.boss_thread = Quake4RunKey( "script_recharge" );
			break;
		case 2:
		case 3:
			Quake4SetAir( step == 2 );
			if ( step == 2 && !Quake4InTether() ) {
				// was sent somewhere while it rose: there first
				quake4Mind.tether_act = gameLocal.time;
				boss.boss_walk_until = gameLocal.time + 10000;
			}
			break;
		case 4:
			boss.wave_start = gameLocal.time;
			boss.wave_hit = 0;
			memcpy( boss.wave_origin, physicsObj.GetOrigin().ToFloatPtr(), sizeof( boss.wave_origin ) );
			gameLocal.quake4Effects->Play( spawnArgs.GetString( "fx_stomp_wave" ), physicsObj.GetOrigin(), idVec3( 0.0f, 0.0f, 1.0f ).ToMat3() );
			gameLocal.quake4Effects->Play( spawnArgs.GetString( "fx_camshake" ), physicsObj.GetOrigin(), mat3_identity );
			break;
		case 5:
		case 6:
			boss.beam_kind = step - 4;
			boss.beam_until = gameLocal.time + 6000;
			boss.beam_next = gameLocal.time;
			boss.beam_yaw = current_yaw;
			if ( step == 5 ) {
				// comes from beside whoever it is after
				boss.beam_yaw += gameLocal.random.RandomInt( 2 ) ? 45.0f : -45.0f;
			}
			Quake4PlayEffect( "fx_sweep_muzzle", "claw_muzzle", false );
			StartSound( "snd_laser_start", SND_CHANNEL_WEAPON, 0, false, NULL );
			break;
		case 7:
			if ( boss.beam_kind ) {
				StartSound( "snd_laser_end", SND_CHANNEL_WEAPON, 0, false, NULL );
			}
			boss.beam_kind = 0;
			break;
		case 8:
			Event_BecomeNonSolid();
			Hide();
			if ( !Quake4RunKey( "script_teleport" ) ) {
				Event_BecomeSolid();
				Show();
			}
			break;
		case 9:
			Quake4LeaveLegs();
			boss.boss_form = 2;
			Quake4SetAir( true );
			fl.takedamage = true;
			Quake4RunKey( "script_init" );
			break;
		case 10:
			Quake4PlayEffect( "fx_burn_particles", spawnArgs.GetString( "joint_chestOffset", "chest" ), false );
			Quake4PlayEffect( "fx_burn_particles_chest", spawnArgs.GetString( "joint_chestOffset", "chest" ), false );
			break;
		default:
			break;
	}
}

/*
=====================
idAI::Quake4Boss

Every frame, while there is a beam or a wave of it
=====================
*/
void idAI::Quake4Boss( void ) {
	quake4_ai_boss_t &boss = quake4Mind.mind_boss;

	if ( boss.wave_start ) {
		const idVec3 from( boss.wave_origin[ 0 ], boss.wave_origin[ 1 ], boss.wave_origin[ 2 ] );
		for ( int i = 0; i < gameLocal.numClients && i < 32; i++ ) {
			idEntity *ent = gameLocal.entities[ i ];
			if ( !ent || !ent->IsType( idPlayer::Type ) || ent->health <= 0 || ( boss.wave_hit & ( 1 << i ) ) || !ent->GetPhysics()->HasGroundContacts() ) {
				continue;
			}
			idVec3 way = ent->GetPhysics()->GetOrigin() - from;
			const float up = way.z;
			way.z = 0.0f;
			if ( idMath::Fabs( up ) < 64.0f && quake4_ai_wave_under( boss.wave_start, gameLocal.time, way.Normalize() ) ) {
				boss.wave_hit |= 1 << i;
				ent->Damage( this, this, way, spawnArgs.GetString( "def_makron_stomp_damage", "damage_monster_base" ), 1.0f, INVALID_JOINT );
			}
		}
		if ( quake4_ai_wave_over( boss.wave_start, gameLocal.time ) ) {
			boss.wave_start = 0;
		}
	}

	if ( !boss.beam_kind ) {
		return;
	}
	idVec3 muzzle;
	idMat3 axis;
	const jointHandle_t joint = animator.GetJointHandle( "claw_muzzle" );
	if ( gameLocal.time >= boss.beam_until || health <= 0 || IsHidden() || !GetJointWorldTransform( joint, gameLocal.time, muzzle, axis ) ) {
		boss.beam_kind = 0;
		return;
	}
	const idActor *target = enemy.GetEntity();
	idVec3 way = viewAxis[ 0 ];
	if ( target ) {
		way = target->GetPhysics()->GetAbsBounds().GetCenter() - muzzle;
	}
	const float down = way.ToAngles().pitch;
	if ( boss.beam_kind == 1 ) {
		// all of it turns, and not as fast as one can run
		boss.beam_yaw = quake4_ai_turn( boss.beam_yaw, way.ToYaw(), 40.0f * MS2SEC( gameLocal.msecPrecise ) );
		current_yaw = ideal_yaw = idMath::AngleNormalize180( boss.beam_yaw );
	} else {
		boss.beam_yaw = axis[ 0 ].ToYaw();
	}
	const idVec3 dir = idAngles( down, boss.beam_yaw, 0.0f ).ToForward();
	trace_t tr;
	gameLocal.clip.TracePoint( tr, muzzle, muzzle + dir * 4096.0f, MASK_SHOT_RENDERMODEL, this );
	if ( !gameLocal.quake4Effects->IsPlaying( boss.beam_effect ) ) {
		boss.beam_effect = gameLocal.quake4Effects->PlayBound( spawnArgs.GetString( "fx_sweep_fly" ), this, joint, vec3_origin, mat3_identity, true );
		gameLocal.quake4Effects->Aim( boss.beam_effect );
	}
	gameLocal.quake4Effects->SetEnd( boss.beam_effect, tr.endpos );
	gameLocal.quake4Effects->Keep( boss.beam_effect, 100 );
	while ( gameLocal.time >= boss.beam_next ) {
		boss.beam_next += 200;
		if ( tr.fraction >= 1.0f ) {
			continue;
		}
		gameLocal.quake4Effects->Play( spawnArgs.GetString( "fx_sweep_impact" ), tr.endpos, tr.c.normal.ToMat3() );
		idEntity *hit = gameLocal.entities[ tr.c.entityNum ];
		if ( hit && hit->fl.takedamage ) {
			hit->Damage( this, this, dir, spawnArgs.GetString( "def_makron_sweep_damage", "damage_lightninggun" ), 1.0f, INVALID_JOINT );
		}
	}
}

/*
=====================
idAI::Quake4Woken

Activated: it goes for who its level says, or for the player without having
seen him
=====================
*/
void idAI::Quake4Woken( void ) {
	idEntity *foe = spawnArgs.GetString( "enemy" )[ 0 ] ? gameLocal.FindEntity( spawnArgs.GetString( "enemy" ) ) : NULL;

	if ( quake4Mind.mind_passive ) {
		return;
	}
	if ( spawnArgs.GetBool( "forceEnemy" ) ) {
		quake4Hunts = true;
	}
	if ( foe && foe->IsType( idActor::Type ) && foe->health > 0 && ( ReactionTo( foe ) & ATTACK_ON_SIGHT ) ) {
		SetEnemy( static_cast<idActor *>( foe ) );
	}
}

/*
=====================
idAI::Quake4Weld

A repair bot at work, with a laser on each arm. The animation swings the arms,
and its def still says when they shot, if only in a comment
=====================
*/
void idAI::Quake4Weld( void ) {
	static const struct {
		const char *	joint;
		int				frames[ 5 ];
	} arms[ 2 ] = {
		{ "L_fx", { 16, 24, 32, 38, 46 } },
		{ "R_fx", { 20, 28, 34, 42, 50 } }
	};
	const char *beam = spawnArgs.GetString( "fx_repair" );
	idAnimBlend *anim = animator.CurrentAnim( ANIMCHANNEL_TORSO );

	// another that inherits from it has a hose
	if ( !beam[ 0 ] || IsHidden() || health <= 0 || spawnArgs.GetString( "fx_spray" )[ 0 ] || idStr::Icmp( anim->AnimName(), "repair" ) ) {
		return;
	}

	const int now = anim->AnimTime( gameLocal.time );
	const int before = anim->AnimTime( gameLocal.previousTime );
	for ( int i = 0; i < 2; i++ ) {
		const jointHandle_t joint = animator.GetJointHandle( arms[ i ].joint );
		const int first = FRAME2MS( arms[ i ].frames[ 0 ] );
		const int last = FRAME2MS( arms[ i ].frames[ 4 ] );
		idVec3 from;
		idMat3 axis;

		if ( now < first || now > last + 100 || !GetJointWorldTransform( joint, gameLocal.time, from, axis ) ) {
			continue;
		}

		trace_t tr;
		gameLocal.clip.TracePoint( tr, from, from + axis[ 0 ] * spawnArgs.GetFloat( "repairEffectDist", "128" ), MASK_SHOT_RENDERMODEL, this );
		int effect = gameLocal.quake4Effects->Playing( beam, this, joint );
		if ( !effect ) {
			effect = gameLocal.quake4Effects->PlayBound( beam, this, joint, vec3_origin, mat3_identity, true );
			gameLocal.quake4Effects->Aim( effect );
		}
		gameLocal.quake4Effects->SetEnd( effect, tr.endpos );
		gameLocal.quake4Effects->Keep( effect, 50 );
		for ( int f = 0; f < 5 && tr.fraction < 1.0f; f++ ) {
			const int at = FRAME2MS( arms[ i ].frames[ f ] );
			if ( now >= at && before < at ) {
				gameLocal.quake4Effects->Play( spawnArgs.GetString( "fx_repair_impact" ), tr.endpos, tr.c.normal.ToMat3() );
			}
		}
	}
}

/*
=====================
idAI::Quake4Rages

Badly hurt, a grunt has had enough: it roars, once, and from then on comes at
its enemy with its fists and no longer stands off to shoot, as long as there is
a way. True when it is time to roar
=====================
*/
bool idAI::Quake4Rages( void ) {
	const int least = spawnArgs.GetInt( "health_rageThreshold" );
	const bool raged = spawnArgs.GetBool( "quake4_raged" );

	if ( !raged && ( health > least || quake4Mind.move_none ) ) {
		return false;
	}
	const int mine = entityNumber * 397;
	if ( !raged || ( gameLocal.time + mine ) / 500 != ( gameLocal.previousTime + mine ) / 500 ) {
		bool comes = aas && !quake4Mind.move_none && !quake4Tether.GetEntity();
		if ( comes ) {
			const idVec3 &org = physicsObj.GetOrigin();
			const int goalArea = PointReachableAreaNum( lastReachableEnemyPos );
			aasPath_t path;
			comes = goalArea && PathToGoal( path, PointReachableAreaNum( org ), org, goalArea, lastReachableEnemyPos );
		}
		for ( int i = 0; i < QUAKE4_AI_ACTIONS; i++ ) {
			const char *name = quake4_ai_action_name( i );
			if ( ( quake4_ai_action_kind( i ) == QUAKE4_AI_RANGED || !idStr::Icmp( name, "railgunAttack" ) ) && spawnArgs.GetBool( va( "action_%s", name ) ) ) {
				quake4_ai_state( &quake4Mind, i )->action_enabled = !comes;
			}
		}
	}
	if ( raged ) {
		return false;
	}
	spawnArgs.Set( "quake4_raged", "1" );
	return true;
}

/*
=====================
idAI::Quake4Regenerate
=====================
*/
void idAI::Quake4Regenerate( void ) {
	const int most = spawnArgs.GetInt( "health" );

	if ( gameLocal.time < quake4Mind.regen_next ) {
		return;
	}
	quake4Mind.regen_next = gameLocal.time + 1000;
	if ( health > 0 && health < most ) {
		health = Min( most, health + quake4Mind.regen_rate );
	}
}

// the mission does not go on without some of them
void idAI::Quake4MissionLost( void ) {
	idDict args;

	if ( !spawnArgs.GetString( "objectivetitle_failed" )[ 0 ] ) {
		return;
	}
	args.Set( "objectivetitle", spawnArgs.GetString( "objectivetitle_failed" ) );
	args.Set( "objectivetext", spawnArgs.GetString( "objectivetext_failed" ) );
	idEntity *failure = gameLocal.SpawnEntityType( idQuake4Failure::Type, &args );
	if ( failure ) {
		failure->ProcessEvent( &EV_Activate, this );
	}
}
