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

#ifndef QUAKE4_FX_H
#define QUAKE4_FX_H

/*
================
Quake 4's effects

An effect (*.fx) is a list of segments: some spawn particles, some play a
sound, light, mark or shake. Everything a particle does follows from its
age, so nothing of it is kept: an effect that runs is a definition, a seed
and the time it began, and a frame is worked out from those.

Lengths are in the engine's units, times in seconds. An effect's own space
has x the way it points.
================
*/

#ifdef __cplusplus
extern "C" {
#endif

#define QUAKE4FX_NAME        96
#define QUAKE4FX_MAX_QUADS   2048     /* of one segment */
#define QUAKE4FX_DEPTH       48.0f    /* the most quake4fx_depth says */

/* where a value lies */
enum quake4fx_shape
{
   QUAKE4FX_NONE = 0,
   QUAKE4FX_POINT,
   QUAKE4FX_LINE,
   QUAKE4FX_BOX,
   QUAKE4FX_SPHERE,
   QUAKE4FX_CYLINDER,
   QUAKE4FX_SPIRAL
};

#define QUAKE4FX_SURFACE     1        /* on the shape, not in it */
#define QUAKE4FX_SPACED      2        /* one after the other along it */
#define QUAKE4FX_TO_END      4        /* as far as where the effect ends */
#define QUAKE4FX_RELATIVE    8        /* to what it began with */
#define QUAKE4FX_ATTENUATE   16       /* less of it as the effect is let down */

typedef struct quake4fx_domain_s
{
   float lo[3];
   float hi[3];
   float turn;                        /* a spiral's length of one turn */
   int   shape;
   int   dims;
   int   flags;
} quake4fx_domain_t;

/* how a value goes from its start to its end */
typedef struct quake4fx_envelope_s
{
   char        name[48];              /* a table of the materials' */
   const void *table;                 /* whoever loads it puts it here */
   float       count[2];
   float       offset[2];
   int         used;
   int         rate;                  /* count is in a second, not in a life */
} quake4fx_envelope_t;

enum quake4fx_property
{
   QUAKE4FX_SIZE = 0,
   QUAKE4FX_TINT,
   QUAKE4FX_FADE,
   QUAKE4FX_ROTATE,
   QUAKE4FX_ANGLE,
   QUAKE4FX_OFFSET,
   QUAKE4FX_LENGTH,
   QUAKE4FX_PROPERTIES
};

enum quake4fx_particle
{
   QUAKE4FX_NOTHING = 0,
   QUAKE4FX_SPRITE,
   QUAKE4FX_ORIENTED,
   QUAKE4FX_LINE_PARTICLE,
   QUAKE4FX_ELECTRICITY,
   QUAKE4FX_LINKED,
   QUAKE4FX_MODEL,
   QUAKE4FX_DEBRIS,
   QUAKE4FX_LIGHT,
   QUAKE4FX_DECAL
};

enum quake4fx_kind
{
   QUAKE4FX_SPAWNER = 0,              /* all of them at once */
   QUAKE4FX_EMITTER,                  /* so many in a second */
   QUAKE4FX_TRAIL,                    /* left behind by other particles */
   QUAKE4FX_SOUND,
   QUAKE4FX_LIGHT_SEGMENT,
   QUAKE4FX_DECAL_SEGMENT,
   QUAKE4FX_SHAKE,
   QUAKE4FX_DOUBLE_VISION,
   QUAKE4FX_EFFECT,
   QUAKE4FX_DELAY
};

typedef struct quake4fx_segment_s
{
   char                name[48];
   char                material[QUAKE4FX_NAME];
   char                trailMaterial[QUAKE4FX_NAME];
   char                other[QUAKE4FX_NAME];    /* sound, effect, model or entity def */
   char                splat[QUAKE4FX_NAME];    /* the effect where one of it lands */
   char                trailName[48];
   float               start[2];
   float               duration[2];
   float               count[2];                /* or a density, in a unit of length */
   float               life[2];
   float               gravity[2];
   float               trailTime[2];
   float               trailCount[2];
   float               attenuation[2];
   float               scale[2];
   float               jitterSize[3];
   float               jitterRate;
   quake4fx_envelope_t jitterTable;             /* how far along the bolt */
   float               tiling;
   float               bounce;                  /* what is left of its speed */
   quake4fx_domain_t   position;
   quake4fx_domain_t   velocity;
   quake4fx_domain_t   acceleration;
   quake4fx_domain_t   friction;
   quake4fx_domain_t   from[QUAKE4FX_PROPERTIES];
   quake4fx_domain_t   to[QUAKE4FX_PROPERTIES];
   quake4fx_envelope_t envelope[QUAKE4FX_PROPERTIES];
   int                 kind;
   int                 particle;
   int                 fork;
   int                 cap;
   int                 trailOf;                 /* the segment whose particles leave this one's, or -1 */
   int                 quads;                   /* the most it draws */
   int                 trailQuads;
   char                locked;                  /* goes where the effect goes */
   char                constant;                /* there as long as the effect is */
   char                isDensity;
   char                attenuates;              /* fewer with the distance to the eye */
   char                add;                     /* fades to black, not to nothing */
   char                normal;                  /* 1: from its shape, 2: from the effect's origin */
   char                flipNormal;
   char                alongVelocity;
   char                motionTrail;
   char                shadows;
   char                lands;                   /* 1 is gone where it lands, 2 bounces */
} quake4fx_segment_t;

typedef struct quake4fx_def_s
{
   quake4fx_segment_t *segments;
   int                 numSegments;
   float               size;                    /* a radius that holds it */
   float               period;                  /* a loop's */
   float               length;                  /* until the last of it is gone */
} quake4fx_def_t;

/* where the effect was, for the particles that do not go with it */
typedef struct quake4fx_place_s
{
   float time;
   float origin[3];
   float axis[9];                               /* its x, y and z in the world */
} quake4fx_place_t;

#define QUAKE4FX_NO_FLOOR    -1.0e30f

/* How high the floor is about an effect, in the world: three by three places,
 * those of the lowest x and y first. Who knows the world fills it in, and it is
 * the same again for the same place. */
typedef struct quake4fx_floor_s
{
   float origin[3];                             /* of the one in the middle */
   float step;
   float height[9];                             /* or QUAKE4FX_NO_FLOOR */
   int   known;
} quake4fx_floor_t;

/* an effect that runs, as the game keeps it for the renderer */
typedef struct quake4fx_run_s
{
   const quake4fx_place_t *places;
   const quake4fx_floor_t *floor;               /* NULL for one that falls through */
   int                     numPlaces;
   int                     loop;
   unsigned                seed;
   float                   began;               /* times of the view's clock */
   float                   stopped;             /* 0 while it runs */
   float                   strength;
   float                   color[4];
   float                   end[3];              /* in the world */
} quake4fx_run_t;

typedef struct quake4fx_vertex_s
{
   float         xyz[3];
   float         st[2];
   unsigned char color[4];
} quake4fx_vertex_t;

/* one that runs, seen from somewhere: everything is in the effect's space,
 * but the places, which are in the world */
typedef struct quake4fx_view_s
{
   const quake4fx_def_t   *def;
   float                 (*table)( const void *table, float x );
   const quake4fx_place_t *places;              /* the oldest first */
   const quake4fx_floor_t *floor;               /* NULL if it is not known */
   int                     numPlaces;
   quake4fx_place_t        now;
   float                   age;                 /* since it began */
   float                   stopped;             /* the age it was stopped at, or below 0 */
   float                   strength;            /* what attenuates is times this */
   float                   end[3];
   float                   gravity[3];
   float                   eye[3];
   float                   left[3];
   float                   up[3];
   float                   color[4];
   unsigned                seed;
   int                     loop;
} quake4fx_view_t;

/* what a light, or a mark on a wall, looks like now */
typedef struct quake4fx_state_s
{
   float origin[3];
   float size[3];
   float tint[3];
   float rotate;
} quake4fx_state_t;

/* NULL, with a word on why in error, if the text is no effect.  The name of
 * the effect is left in name. */
quake4fx_def_t *quake4fx_parse( const char *text, int length, char *name, int nameSize,
      char *error, int errorSize );
void quake4fx_free( quake4fx_def_t *def );

/* The quads of a segment, four vertexes each in the order 0 1 2 3 of a strip
 * (0 1 / 2 3).  trail asks for its particles' motion trails instead.  add is
 * whether what draws them adds, and so fades by going black. */
int quake4fx_draw( const quake4fx_view_t *view, int segment, int trail, int add,
      quake4fx_vertex_t *verts, int maxQuads );

#define QUAKE4FX_MAX_MODELS  64      /* of one segment */

/* a particle that has a shape of its own, in the effect's space */
typedef struct quake4fx_solid_s
{
   float         origin[3];
   float         axis[9];                       /* its x, y and z */
   float         size[3];
   unsigned char color[4];
} quake4fx_solid_t;

/* those of a segment that there are now; how many */
int quake4fx_solids( const quake4fx_view_t *view, int segment, int add, quake4fx_solid_t *solids, int most );

/* a piece of debris, as it is thrown: in the effect's space */
typedef struct quake4fx_thrown_s
{
   float origin[3];
   float velocity[3];
   float spin[3];                               /* turns in a second */
   float born;
   float life;
   float gravity;                               /* times the world's */
} quake4fx_thrown_t;

/* what a segment throws after one time and until another; how many */
int quake4fx_throws( const quake4fx_view_t *view, int segment, float before, float now,
      quake4fx_thrown_t *thrown, int most );

/* Where particles of a segment that are gone where they land did so, after one
 * time and until another: in the effect's space. How many. */
int quake4fx_landed( const quake4fx_view_t *view, int segment, float before, float now,
      float *places, int most );

/* 0 if there is none at this time */
int quake4fx_state( const quake4fx_view_t *view, int segment, quake4fx_state_t *state );

/* A time when a segment does what it does (a sound begins, a mark is made)
 * after the age before and not after the age now, or -1. */
float quake4fx_begins( const quake4fx_def_t *def, unsigned seed, int loop, int segment,
      float before, float now );

float quake4fx_range( unsigned seed, const float *range );

/* How deep the particles of a segment are, for those that face the eye and
 * are to fade where they go into a wall: 0 if too small for it to show, -1
 * for what is not to fade. */
float quake4fx_depth( const quake4fx_segment_t *segment );

#ifdef __cplusplus
}
#endif

#endif
