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

===========================================================================
*/

#ifndef __QUAKE4_VEHICLE_H__
#define __QUAKE4_VEHICLE_H__

/*
	Quake 4's vehicles, as far as they are numbers: how they hover, walk and
	turn, when their guns fire and what their shields hold off. Times are in
	milliseconds of the game's clock, lengths in its units, angles in degrees.

	The structs that change have no pointers and nothing but int and float: a
	savegame has them as they are.
*/

#ifdef __cplusplus
extern "C" {
#endif

/* The step from one angle to another, the short way around and no longer
 * than most */
float quake4_vehicle_turn( float from, float to, float most );

/* An angle within limits; no limits if they are the same */
float quake4_vehicle_limit( float angle, float least, float most );

/* A gun */
typedef struct {
	int		gun_delay;			/* from one shot to the next */
	int		gun_loads;			/* shots before it has to charge, 0 if it never has to */
	int		gun_charge_time;
	int		gun_barrels;
} quake4_vehicle_gun_t;

typedef struct {
	int		gun_next;
	int		gun_left;
	int		gun_charged;		/* when it is, or was, full again */
	int		gun_barrel;
} quake4_vehicle_gun_state_t;

void quake4_vehicle_gun_init( const quake4_vehicle_gun_t *gun, quake4_vehicle_gun_state_t *state );

/* The barrel that fires, or -1. reload is set to 1 with the last shot. */
int quake4_vehicle_gun_fire( const quake4_vehicle_gun_t *gun, quake4_vehicle_gun_state_t *state,
	int time, int *reload );

/* 0 to 1 */
float quake4_vehicle_gun_charge( const quake4_vehicle_gun_t *gun, const quake4_vehicle_gun_state_t *state, int time );

/* What it can take */
typedef struct {
	float	hull_max;
	float	hull_rate;			/* a second */
	int		hull_wait;			/* after it was hit */
	float	shield_max;
	float	shield_rate;
	int		shield_wait;
} quake4_vehicle_hull_t;

typedef struct {
	float	hull_health;
	float	hull_shield;
	int		hull_hit;			/* when it was, last */
} quake4_vehicle_hull_state_t;

void quake4_vehicle_hull_init( const quake4_vehicle_hull_t *hull, quake4_vehicle_hull_state_t *state );

/* 0: the shield held, 1: it is gone now, 2: the hull was hit */
int quake4_vehicle_hull_damage( quake4_vehicle_hull_state_t *state, float damage, int no_shield, int time );

/* Each frame. 1 when the shield begins to come back. */
int quake4_vehicle_hull_mend( const quake4_vehicle_hull_t *hull, quake4_vehicle_hull_state_t *state,
	int time, float seconds );

/* Hovering: each pad pushes up as a damped spring. The acceleration at a pad,
 * for how far it is off the ground, how fast it goes up, and gravity. */
#define QUAKE4_VEHICLE_REACH	2.5f	/* times the height it is to hover at */
float quake4_vehicle_lift( float distance, float height, float speed_up, float gravity );

typedef struct {
	float	hover_speed;		/* the most it drives */
	float	hover_accel;
	float	hover_turn;			/* degrees in a second */
} quake4_vehicle_hover_t;

/* forward, left: -1 to 1. velocity: along the hull and to its left. The
 * acceleration that gives is in the same directions. */
void quake4_vehicle_drive( const quake4_vehicle_hover_t *hover, float forward, float left, const float velocity[2],
	float seconds, float acceleration[2] );

/* How the ground lies under the pads: how much it rises for each unit ahead,
 * and to the left. Where they are is from the hull, seen from above. */
void quake4_vehicle_slope( float places[][2], const float *heights, int num, float slope[2] );

/* The rate to turn at next, for how many degrees there are to go: eased,
 * and slower the less there is. rate is what it is now. */
float quake4_vehicle_steer( const quake4_vehicle_hover_t *hover, float to_go, float rate, float seconds );

/* Walking: which animation comes next. A step is finished before it stands. */
typedef enum {
	QUAKE4_WALK_STAND,
	QUAKE4_WALK_START,
	QUAKE4_WALK_GO,
	QUAKE4_WALK_STOP,
	QUAKE4_WALK_BACK_START,
	QUAKE4_WALK_BACK,
	QUAKE4_WALK_BACK_STOP,
	QUAKE4_WALK_LEFT,
	QUAKE4_WALK_RIGHT,
	QUAKE4_WALK_TURN_LEFT,
	QUAKE4_WALK_TURN_RIGHT,
	QUAKE4_WALK_OFFLINE,
	QUAKE4_WALK_POWER_UP,
	QUAKE4_WALK_POWER_DOWN
} quake4_vehicle_walk_t;

typedef struct {
	int		walk_state;
	float	walk_frame;			/* the cycle's frame the last time */
} quake4_vehicle_walk_state_t;

typedef struct {
	const char	*anim_name;		/* NULL to go on as it was */
	int			anim_loops;
	int			anim_blend;		/* frames */
} quake4_vehicle_walk_anim_t;

/* powered: it has a driver. forward, left: -1, 0 or 1. turning: degrees the
 * hull has yet to turn. frame: that of the animation it is in, from 1.
 * done: the animation is over. */
void quake4_vehicle_walk( quake4_vehicle_walk_state_t *state, int powered, int forward, int left,
	float turning, float frame, int done, quake4_vehicle_walk_anim_t *anim );

#ifdef __cplusplus
}
#endif

#endif /* !__QUAKE4_VEHICLE_H__ */
