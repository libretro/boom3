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

#ifndef __GAME_AFENTITY_H__
#define __GAME_AFENTITY_H__

#include "physics/Physics_AF.h"
#include "physics/Force_Constant.h"
#include "Entity.h"
#include "AF.h"
#include "physics/Physics_RigidBody.h"
#include "physics/Physics_Monster.h"
#include "Fx.h"
#include "quake4_vehicle.h"

/*
===============================================================================

idMultiModelAF

Entity using multiple separate visual models animated with a single
articulated figure. Only used for debugging!

===============================================================================
*/
const int GIB_DELAY = 200;  // only gib this often to keep performace hits when blowing up several mobs

class idMultiModelAF : public idEntity {
public:
	CLASS_PROTOTYPE( idMultiModelAF );

	void					Spawn( void );
							~idMultiModelAF( void );

	virtual void			Think( void );
	virtual void			Present( void );

protected:
	idPhysics_AF			physicsObj;

	void					SetModelForId( int id, const idStr &modelName );

private:
	idList<idRenderModel *>	modelHandles;
	idList<int>				modelDefHandles;
};


/*
===============================================================================

idChain

Chain hanging down from the ceiling. Only used for debugging!

===============================================================================
*/

class idChain : public idMultiModelAF {
public:
	CLASS_PROTOTYPE( idChain );

	void					Spawn( void );

protected:
	void					BuildChain( const idStr &name, const idVec3 &origin, float linkLength, float linkWidth, float density, int numLinks, bool bindToWorld = true );
};


/*
===============================================================================

idAFAttachment

===============================================================================
*/

class idAFAttachment : public idAnimatedEntity {
public:
	CLASS_PROTOTYPE( idAFAttachment );

							idAFAttachment( void );
	virtual					~idAFAttachment( void );

	void					Spawn( void );

	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

	void					SetBody( idEntity *bodyEnt, const char *headModel, jointHandle_t attachJoint );
	void					ClearBody( void );
	idEntity *				GetBody( void ) const;

	virtual void			Think( void );

	virtual void			Hide( void );
	virtual void			Show( void );

	void					PlayIdleAnim( int blendTime );

	virtual void			GetImpactInfo( idEntity *ent, int id, const idVec3 &point, impactInfo_t *info );
	virtual void			ApplyImpulse( idEntity *ent, int id, const idVec3 &point, const idVec3 &impulse );
	virtual void			AddForce( idEntity *ent, int id, const idVec3 &point, const idVec3 &force );

	virtual	void			Damage( idEntity *inflictor, idEntity *attacker, const idVec3 &dir, const char *damageDefName, const float damageScale, const int location );
	virtual void			AddDamageEffect( const trace_t &collision, const idVec3 &velocity, const char *damageDefName );

	void					SetCombatModel( void );
	idClipModel *			GetCombatModel( void ) const;
	virtual void			LinkCombat( void );
	virtual void			UnlinkCombat( void );

protected:
	idEntity *				body;
	idClipModel *			combatModel;	// render model for hit detection of head
	int						idleAnim;
	jointHandle_t			attachJoint;
};


/*
===============================================================================

idAFEntity_Base

===============================================================================
*/

class idAFEntity_Base : public idAnimatedEntity {
public:
	CLASS_PROTOTYPE( idAFEntity_Base );

							idAFEntity_Base( void );
	virtual					~idAFEntity_Base( void );

	void					Spawn( void );

	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

	virtual void			Think( void );
	virtual void			GetImpactInfo( idEntity *ent, int id, const idVec3 &point, impactInfo_t *info );
	virtual void			ApplyImpulse( idEntity *ent, int id, const idVec3 &point, const idVec3 &impulse );
	virtual void			AddForce( idEntity *ent, int id, const idVec3 &point, const idVec3 &force );
	virtual bool			Collide( const trace_t &collision, const idVec3 &velocity );
	virtual bool			GetPhysicsToVisualTransform( idVec3 &origin, idMat3 &axis );
	virtual bool			UpdateAnimationControllers( void );
	virtual void			FreeModelDef( void );

	virtual bool			LoadAF( void );
	bool					IsActiveAF( void ) const { return af.IsActive(); }
	const char *			GetAFName( void ) const { return af.GetName(); }
	idPhysics_AF *			GetAFPhysics( void ) { return af.GetPhysics(); }

	void					SetCombatModel( void );
	idClipModel *			GetCombatModel( void ) const;
							// contents of combatModel can be set to 0 or re-enabled (mp)
	void					SetCombatContents( bool enable );
	virtual void			LinkCombat( void );
	virtual void			UnlinkCombat( void );

	int						BodyForClipModelId( int id ) const;

	void					SaveState( idDict &args ) const;
	void					LoadState( const idDict &args );

	void					AddBindConstraints( void );
	void					RemoveBindConstraints( void );

	virtual void			ShowEditingDialog( void );

	static void				DropAFs( idEntity *ent, const char *type, idList<idEntity *> *list );

protected:
	idAF					af;				// articulated figure
	idClipModel *			combatModel;	// render model for hit detection
	int						combatModelContents;
	idVec3					spawnOrigin;	// spawn origin
	idMat3					spawnAxis;		// rotation axis used when spawned
	int						nextSoundTime;	// next time this can make a sound

	void					Event_SetConstraintPosition( const char *name, const idVec3 &pos );
};

/*
===============================================================================

idAFEntity_Gibbable

===============================================================================
*/

extern const idEventDef		EV_Gib;
extern const idEventDef		EV_Gibbed;

class idAFEntity_Gibbable : public idAFEntity_Base {
public:
	CLASS_PROTOTYPE( idAFEntity_Gibbable );

							idAFEntity_Gibbable( void );
							~idAFEntity_Gibbable( void );

	void					Spawn( void );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );
	virtual void			Present( void );
	virtual	void			Damage( idEntity *inflictor, idEntity *attacker, const idVec3 &dir, const char *damageDefName, const float damageScale, const int location );
	void					SetThrown( bool isThrown );
	virtual bool			Collide( const trace_t &collision, const idVec3 &velocity );
	virtual void			SpawnGibs( const idVec3 &dir, const char *damageDefName );

	bool					IsGibbed() { return gibbed; };

protected:
	idRenderModel *			skeletonModel;
	int						skeletonModelDefHandle;
	bool					gibbed;

	bool					wasThrown;

	virtual void			Gib( const idVec3 &dir, const char *damageDefName );
	void					InitSkeletonModel( void );

	void					Event_Gib( const char *damageDefName );
};

/*
===============================================================================

	idAFEntity_Generic

===============================================================================
*/

class idAFEntity_Generic : public idAFEntity_Gibbable {
public:
	CLASS_PROTOTYPE( idAFEntity_Generic );

							idAFEntity_Generic( void );
							~idAFEntity_Generic( void );

	void					Spawn( void );

	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

	virtual void			Think( void );
	void					KeepRunningPhysics( void ) { keepRunningPhysics = true; }

private:
	void					Event_Activate( idEntity *activator );

	bool					keepRunningPhysics;
};


/*
===============================================================================

idAFEntity_WithAttachedHead

===============================================================================
*/

class idAFEntity_WithAttachedHead : public idAFEntity_Gibbable {
public:
	CLASS_PROTOTYPE( idAFEntity_WithAttachedHead );

							idAFEntity_WithAttachedHead();
							~idAFEntity_WithAttachedHead();

	void					Spawn( void );

	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

	void					SetupHead( void );

	virtual void			Think( void );

	virtual void			Hide( void );
	virtual void			Show( void );
	virtual void			ProjectOverlay( const idVec3 &origin, const idVec3 &dir, float size, const char *material );

	virtual void			LinkCombat( void );
	virtual void			UnlinkCombat( void );

protected:
	virtual void			Gib( const idVec3 &dir, const char *damageDefName );

public:
	idEntityPtr<idAFAttachment>	head;

	void					Event_Gib( const char *damageDefName );
	void					Event_Activate( idEntity *activator );
};


/*
===============================================================================

idAFEntity_Vehicle

===============================================================================
*/

class idAFEntity_Vehicle : public idAFEntity_Base {
public:
	CLASS_PROTOTYPE( idAFEntity_Vehicle );

							idAFEntity_Vehicle( void );

	void					Spawn( void );
	void					Use( idPlayer *player );

protected:
	idPlayer *				player;
	jointHandle_t			eyesJoint;
	jointHandle_t			steeringWheelJoint;
	float					wheelRadius;
	float					steerAngle;
	float					steerSpeed;
	const idDeclParticle *	dustSmoke;

	float					GetSteerAngle( void );
};


/*
===============================================================================

idAFEntity_VehicleSimple

===============================================================================
*/

class idAFEntity_VehicleSimple : public idAFEntity_Vehicle {
public:
	CLASS_PROTOTYPE( idAFEntity_VehicleSimple );

							idAFEntity_VehicleSimple( void );
							~idAFEntity_VehicleSimple( void );

	void					Spawn( void );
	virtual void			Think( void );

protected:
	idClipModel *			wheelModel;
	idAFConstraint_Suspension *	suspension[4];
	jointHandle_t			wheelJoints[4];
	float					wheelAngles[4];
};


/*
===============================================================================

idAFEntity_VehicleFourWheels

===============================================================================
*/

class idAFEntity_VehicleFourWheels : public idAFEntity_Vehicle {
public:
	CLASS_PROTOTYPE( idAFEntity_VehicleFourWheels );

							idAFEntity_VehicleFourWheels( void );

	void					Spawn( void );
	virtual void			Think( void );

protected:
	idAFBody *				wheels[4];
	idAFConstraint_Hinge *	steering[2];
	jointHandle_t			wheelJoints[4];
	float					wheelAngles[4];
};


/*
===============================================================================

idAFEntity_VehicleSixWheels

===============================================================================
*/

class idAFEntity_VehicleSixWheels : public idAFEntity_Vehicle {
public:
	CLASS_PROTOTYPE( idAFEntity_VehicleSixWheels );

							idAFEntity_VehicleSixWheels( void );

	void					Spawn( void );
	virtual void			Think( void );

	float					force;
	float					velocity;
	float					steerAngle;

private:
	idAFBody *				wheels[6];
	idAFConstraint_Hinge *	steering[4];
	jointHandle_t			wheelJoints[6];
	float					wheelAngles[6];
};

/*
===============================================================================

idAFEntity_VehicleAutomated

===============================================================================
*/

class idAFEntity_VehicleAutomated : public idAFEntity_VehicleSixWheels {
public:
	CLASS_PROTOTYPE( idAFEntity_VehicleAutomated );

	void					Spawn( void );
	void					PostSpawn( void );
	virtual void			Think( void );

private:

	idEntity	*waypoint;
	float		steeringSpeed;
	float		currentSteering;
	float		idealSteering;
	float		originHeight;

	void		Event_SetVelocity( float _velocity );
	void		Event_SetTorque( float _torque );
	void		Event_SetSteeringSpeed( float _steeringSpeed );
	void		Event_SetWayPoint( idEntity *_waypoint );
};

/*
===============================================================================

idAFEntity_SteamPipe

===============================================================================
*/

class idAFEntity_SteamPipe : public idAFEntity_Base {
public:
	CLASS_PROTOTYPE( idAFEntity_SteamPipe );

							idAFEntity_SteamPipe( void );
							~idAFEntity_SteamPipe( void );

	void					Spawn( void );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

	virtual void			Think( void );

private:
	int						steamBody;
	float					steamForce;
	float					steamUpForce;
	idForce_Constant		force;
	renderEntity_t			steamRenderEntity;
	qhandle_t				steamModelDefHandle;

	void					InitSteamRenderEntity( void );
};


/*
===============================================================================

idAFEntity_ClawFourFingers

===============================================================================
*/

class idAFEntity_ClawFourFingers : public idAFEntity_Base {
public:
	CLASS_PROTOTYPE( idAFEntity_ClawFourFingers );

							idAFEntity_ClawFourFingers( void );

	void					Spawn( void );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

private:
	idAFConstraint_Hinge *	fingers[4];

	void					Event_SetFingerAngle( float angle );
	void					Event_StopFingers( void );
};

/**
* idHarvestable contains all of the code required to turn an entity into a harvestable
* entity. The entity must create an instance of this class and call the appropriate
* interface methods at the correct time.
*/
class idHarvestable : public idEntity {
public:
	CLASS_PROTOTYPE( idHarvestable );

	idHarvestable();
	~idHarvestable();

	void				Spawn();
	void				Init(idEntity* parent);
	void				Save( idSaveGame *savefile ) const;
	void				Restore( idRestoreGame *savefile );

	void				SetParent(idEntity* parent);

	void				Think();
	void				Gib();

protected:
	idEntityPtr<idEntity>	parentEnt;
	float					triggersize;
	idClipModel *			trigger;
	float					giveDelay;
	float					removeDelay;
	bool					given;

	idEntityPtr<idPlayer>	player;
	int						startTime;

	bool					fxFollowPlayer;
	idEntityPtr<idEntityFx>	fx;
	idStr					fxOrient;

protected:
	void					BeginBurn();
	void					BeginFX();
	void					CalcTriggerBounds( float size, idBounds &bounds );

	bool					GetFxOrientationAxis(idMat3& mat);

	void					Event_SpawnHarvestTrigger( void );
	void					Event_Touch( idEntity *other, trace_t *trace );
} ;


/*
===============================================================================

idAFEntity_Harvest

===============================================================================
*/



class idAFEntity_Harvest : public idAFEntity_WithAttachedHead {
public:
	CLASS_PROTOTYPE( idAFEntity_Harvest );

	idAFEntity_Harvest();
	~idAFEntity_Harvest();

	void					Spawn( void );

	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

	virtual void			Think( void );

	virtual void			Gib( const idVec3 &dir, const char *damageDefName );

protected:
	idEntityPtr<idHarvestable>	harvestEnt;
protected:
	void					Event_SpawnHarvestEntity( void );

};

/*
===============================================================================

	Quake 4's vehicles

	What moves, turns and fires, and when, is in quake4_vehicle.c. Here is what
	of that is in the world: a hull that is animated, and seats in it. What a
	seat has (turrets, guns, a lamp, hover pads) its definition says, part by
	part.

	Who rides in one is where the vehicle puts it, and has no weight or bounds
	of its own; who plays sees and aims from the seat.

===============================================================================
*/

const int QUAKE4_VEHICLE_SEATS		= 2;
const int QUAKE4_VEHICLE_GUNS		= 3;
const int QUAKE4_VEHICLE_BARRELS	= 6;
const int QUAKE4_VEHICLE_PADS		= 4;

// what a rider, or a driver, wants
typedef struct {
	float					forward;		// -1 to 1
	float					left;
	idAngles				aim;
	bool					hasAim;
	int						fire;			// a gun, or -1
} quake4VehicleCommand_t;

typedef struct {
	const idDict *			def;
	quake4_vehicle_gun_t	works;
	quake4_vehicle_gun_state_t	state;
	jointHandle_t			barrels[ QUAKE4_VEHICLE_BARRELS ];
	idDict					projectile;
} quake4VehicleGun_t;

typedef struct {
	const idDict *			def;			// NULL if there is no such seat
	idEntityPtr<idActor>	rider;
	idVec3					entered;		// where the rider came from, as the hull sees it
	jointHandle_t			eyeJoint;
	idMat3					base;			// how a seat that does not drive looks out
	jointHandle_t			driverJoint;
	jointHandle_t			yawJoint;
	jointHandle_t			pitchJoint;
	const idDict *			yawDef;
	const idDict *			pitchDef;
	const idDict *			scripts;
	float					yaw;			// of the turret, from the hull
	float					pitch;
	float					yawBefore;		// a frame ago, for the pictures between
	float					pitchBefore;
	idAngles				aim;			// what the rider looks at
	int						numGuns;
	int						gun;			// the one in use
	quake4VehicleGun_t		guns[ QUAKE4_VEHICLE_GUNS ];
	const idDict *			lampDef;
	jointHandle_t			lampJoint;
	idQuake4Lamp			lamp;
	int						pressed;		// for the scripts: 1 attack, 2 forward, 4 back
} quake4VehicleSeat_t;

class idQuake4Driver;

extern const idEventDef EV_Quake4EnterVehicle;
extern const idEventDef EV_Quake4ExitVehicle;

class idQuake4Vehicle : public idAnimatedEntity {
public:
	CLASS_PROTOTYPE( idQuake4Vehicle );

							idQuake4Vehicle();
							~idQuake4Vehicle();

	void					Spawn( void );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

	virtual void			Think( void );
	virtual void			Hide( void );
	virtual void			Show( void );
	virtual void			Damage( idEntity *inflictor, idEntity *attacker, const idVec3 &dir, const char *damageDefName, const float damageScale, const int location );
	virtual bool			Collide( const trace_t &collision, const idVec3 &velocity );
	virtual bool			GetPhysicsToVisualTransform( idVec3 &origin, idMat3 &axis );

	bool					Enter( idActor *who, idQuake4Driver *driver, bool force );
	void					Leave( idActor *who, idQuake4Driver *driver, bool force );
	// who rides asks to get out: a script may have to say something first
	void					AskToLeave( idActor *who );

	// what who plays has to do with it
	bool					CanBeEntered( void ) const;
	float					EnterDistance( void ) const;
	void					Drive( idPlayer *player );
	void					RiderView( const idActor *who, idVec3 &origin, idMat3 &axis );
	idMat3					RiderFrame( const idActor *who ) const;
	void					Between( float frac, int time );
	virtual bool			UpdateRenderEntity( renderEntity_s *renderEntity, const renderView_t *renderView );
	void					LimitAim( const idActor *who, idAngles &aim ) const;
	void					Impulse( idPlayer *player, int impulse );
	bool					OwnHud( void ) const { return hud != NULL; }
	void					DrawHud( idPlayer *player );
	void					HudEvent( const char *name );
	void					DisplayEvent( const char *name );	// its screen inside
	idUserInterface *		Hud( void ) const { return hud; }
	float					ZoomFov( const idPlayer *player ) const;
	bool					Shields( void ) const { return kind != VEHICLE_STATIC && fl.takedamage; }

private:
	typedef enum {
		VEHICLE_STATIC,			// a gun, a seat on something that moves
		VEHICLE_HOVER,
		VEHICLE_WALKER
	} vehicleKind_t;

	vehicleKind_t			kind;
	idPhysics_RigidBody		hoverPhysics;
	idPhysics_Monster		walkPhysics;
	idClipModel *			combatModel;
	idUserInterface *		hud;
	quake4VehicleSeat_t		seats[ QUAKE4_VEHICLE_SEATS ];
	idEntityPtr<idQuake4Driver>	driver;

	bool					locked;
	bool					noWeapons;
	bool					noMovement;
	bool					powered;
	int						leaveTime;
	int						steppedFrame;
	int						drawTime;		// of a picture between two frames, or -1
	int						crushTime;
	int						crashTime;
	int						hitFrame;		// the last that hit it, so none does twice
	const idDict *			hitDef;

	quake4_vehicle_hull_t	hull;
	quake4_vehicle_hull_state_t	hullState;
	quake4_vehicle_walk_state_t	walkState;
	quake4_vehicle_hover_t	hover;
	idVec3					pads[ QUAKE4_VEHICLE_PADS ];
	int						numPads;
	float					padHeight;
	float					turnRate;
	float					hoverBounce;
	float					turning;		// a hovering one, degrees a second
	float					hullYaw;		// of a walker, whose physics do not turn
	int						scriptedAnim;	// 1 plays one, 2 loops one
	bool					scriptedIdle;
	float					railPlace;		// along a spline, for what is on one
	float					railSpeed;

	void					LoadDefs( void );
	void					LoadSeat( quake4VehicleSeat_t &seat, const idDict *def );
	void					LoadGun( quake4VehicleGun_t &gun, const idDict *def );
	quake4VehicleSeat_t *	SeatOf( const idActor *who );
	const quake4VehicleSeat_t *	SeatOf( const idActor *who ) const;
	idMat3					Frame( const quake4VehicleSeat_t &seat ) const;
	idMat3					HullAxis( void ) const;

	void					Step( void );
	void					Command( int seat, quake4VehicleCommand_t &command );
	void					Pose( const quake4VehicleSeat_t &seat, float yawAngle, float pitchAngle );
	void					Turn( quake4VehicleSeat_t &seat, const quake4VehicleCommand_t &command );
	void					Fire( quake4VehicleSeat_t &seat, int gunNum );
	void					Hover( const quake4VehicleCommand_t &command );
	void					Walk( const quake4VehicleCommand_t &command );
	void					Rail( const quake4VehicleCommand_t &command );
	void					Crush( idEntity *ent, const char *damageDefName );
	void					TouchForRider( void );
	void					PlaceRiders( void );
	void					SetPowered( bool on );
	void					Call( const char *function );
	void					ShowCrosshair( idPlayer *player, const quake4VehicleSeat_t &seat ) const;
	void					Explode( idEntity *attacker );
	void					LinkCombat( void );
	void					ReadDecls( idRestoreGame *savefile );

	void					Event_Lock( int on );
	void					Event_IsLocked( void );
	void					Event_EnableWeapon( void );
	void					Event_DisableWeapon( void );
	void					Event_EnableMovement( void );
	void					Event_DisableMovement( void );
	void					Event_ScriptedAnim( const char *animName, float blendFrames, float loop, float endWithIdle );
	void					Event_ScriptedDone( void );
	void					Event_SetHealth( float newHealth );
};

/*
===============================================================================

	func_vehicle_driver: one that is not seen, and drives as a level says

===============================================================================
*/

class idQuake4Driver : public idEntity {
public:
	CLASS_PROTOTYPE( idQuake4Driver );

							idQuake4Driver();

	void					Spawn( void );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

	void					Command( idQuake4Vehicle *vehicle, const idVec3 &eye, float yaw, quake4VehicleCommand_t &command );
	void					Left( void );

private:
	idEntityPtr<idQuake4Vehicle>	vehicle;
	idEntityPtr<idEntity>	place;			// where it goes
	idEntityPtr<idEntity>	enemy;
	int						fireGun;
	int						fireUntil;

	void					Event_PostSpawn( void );
	void					Event_Activate( idEntity *activator );
	void					Event_EnterVehicle( idEntity *ent );
	void					Event_ExitVehicle( float force );
	void					Event_FireWeapon( float gun, float seconds );
	void					Event_LookAt( idEntity *ent );
	void					Event_ScriptedMove( idEntity *dest, float minDist, float endWithIdle );
	void					Event_ScriptedDone( void );
	void					Event_ScriptedStop( void );
};

#endif /* !__GAME_AFENTITY_H__ */
