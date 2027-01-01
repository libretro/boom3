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

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "quake4_fx.h"

#define QUAKE4FX_TURN        6.28318530717958647692f
#define QUAKE4FX_NODES       12        /* parts of a bolt */
#define QUAKE4FX_TRAIL_CAP   64        /* what one particle leaves behind */

/* ------------------------------------------------------------ random */

static unsigned quake4fx_mix( unsigned a, unsigned b )
{
   a ^= b + 0x9e3779b9u + ( a << 6 ) + ( a >> 2 );
   a ^= a >> 16;
   a *= 0x7feb352du;
   a ^= a >> 15;
   a *= 0x846ca68bu;
   a ^= a >> 16;
   return a ? a : 1u;
}

static float quake4fx_random( unsigned *state )
{
   unsigned x = *state;

   x ^= x << 13;
   x ^= x >> 17;
   x ^= x << 5;
   *state = x;
   return (float)( x >> 8 ) * ( 1.0f / 16777216.0f );
}

static float quake4fx_between( unsigned *state, const float *range )
{
   if ( range[0] == range[1] )
      return range[0];
   return range[0] + ( range[1] - range[0] ) * quake4fx_random( state );
}

float quake4fx_range( unsigned seed, const float *range )
{
   unsigned state = quake4fx_mix( seed, 77u );

   return quake4fx_between( &state, range );
}

/* ------------------------------------------------------------ vectors */

static float quake4fx_normalize( float *v )
{
   const float length = (float)sqrt( v[0] * v[0] + v[1] * v[1] + v[2] * v[2] );

   if ( length > 0.00001f )
   {
      v[0] /= length;
      v[1] /= length;
      v[2] /= length;
   }
   return length;
}

static void quake4fx_cross( const float *a, const float *b, float *out )
{
   out[0] = a[1] * b[2] - a[2] * b[1];
   out[1] = a[2] * b[0] - a[0] * b[2];
   out[2] = a[0] * b[1] - a[1] * b[0];
}

/* out of the space whose x, y and z are the rows of axis */
static void quake4fx_out( const float *axis, const float *v, float *out )
{
   int i;

   for ( i = 0; i < 3; i++ )
      out[i] = v[0] * axis[i] + v[1] * axis[3 + i] + v[2] * axis[6 + i];
}

static void quake4fx_in( const float *axis, const float *v, float *out )
{
   int i;

   for ( i = 0; i < 3; i++ )
      out[i] = v[0] * axis[i * 3] + v[1] * axis[i * 3 + 1] + v[2] * axis[i * 3 + 2];
}

static void quake4fx_frame( const float *x, float *axis )
{
   static const float up[3]   = { 0.0f, 0.0f, 1.0f };
   static const float side[3] = { 0.0f, 1.0f, 0.0f };

   memcpy( axis, x, 3 * sizeof( float ) );
   if ( x[2] > 0.99f || x[2] < -0.99f )
   {
      quake4fx_cross( x, side, axis + 6 );
      quake4fx_normalize( axis + 6 );
      quake4fx_cross( axis + 6, x, axis + 3 );
   }
   else
   {
      quake4fx_cross( up, x, axis + 3 );
      quake4fx_normalize( axis + 3 );
      quake4fx_cross( x, axis + 3, axis + 6 );
   }
}

/* turns, as parts of one, about y, z and x */
static void quake4fx_turned( const float *turns, float *axis )
{
   const float sp = (float)sin( turns[0] * QUAKE4FX_TURN ), cp = (float)cos( turns[0] * QUAKE4FX_TURN );
   const float sy = (float)sin( turns[1] * QUAKE4FX_TURN ), cy = (float)cos( turns[1] * QUAKE4FX_TURN );
   const float sr = (float)sin( turns[2] * QUAKE4FX_TURN ), cr = (float)cos( turns[2] * QUAKE4FX_TURN );

   axis[0] = cp * cy;
   axis[1] = cp * sy;
   axis[2] = -sp;
   axis[3] = sr * sp * cy - cr * sy;
   axis[4] = sr * sp * sy + cr * cy;
   axis[5] = sr * cp;
   axis[6] = cr * sp * cy + sr * sy;
   axis[7] = cr * sp * sy - sr * cy;
   axis[8] = cr * cp;
}

/* ------------------------------------------------------------ reading */

typedef struct quake4fx_reader_s
{
   const char *at;
   const char *end;
   char        token[128];
   int         quoted;
   const char *error;
} quake4fx_reader_t;

static int quake4fx_read( quake4fx_reader_t *r )
{
   int n = 0;

   r->token[0] = '\0';
   r->quoted   = 0;
   for ( ;; )
   {
      while ( r->at < r->end && ( (unsigned char)*r->at <= ' ' || *r->at == ',' ) )
         r->at++;
      if ( r->at + 1 < r->end && r->at[0] == '/' && r->at[1] == '/' )
      {
         while ( r->at < r->end && *r->at != '\n' )
            r->at++;
      }
      else if ( r->at + 1 < r->end && r->at[0] == '/' && r->at[1] == '*' )
      {
         r->at += 2;
         while ( r->at + 1 < r->end && !( r->at[0] == '*' && r->at[1] == '/' ) )
            r->at++;
         r->at += 2;
      }
      else
         break;
   }
   if ( r->at >= r->end )
      return 0;
   if ( *r->at == '{' || *r->at == '}' )
   {
      r->token[0] = *r->at++;
      r->token[1] = '\0';
      return 1;
   }
   if ( *r->at == '"' )
   {
      r->quoted = 1;
      r->at++;
      while ( r->at < r->end && *r->at != '"' )
      {
         if ( n < (int)sizeof( r->token ) - 1 )
            r->token[n++] = *r->at;
         r->at++;
      }
      r->at++;
   }
   else
   {
      while ( r->at < r->end && (unsigned char)*r->at > ' ' && *r->at != ',' && *r->at != '{' && *r->at != '}'
            && *r->at != '"' )
      {
         if ( n < (int)sizeof( r->token ) - 1 )
            r->token[n++] = *r->at;
         r->at++;
      }
   }
   r->token[n] = '\0';
   return 1;
}

static int quake4fx_is( const quake4fx_reader_t *r, const char *word )
{
   const char *a = r->token;

   while ( *a && *word )
   {
      const int ca = ( *a >= 'A' && *a <= 'Z' ) ? *a + 32 : *a;
      const int cb = ( *word >= 'A' && *word <= 'Z' ) ? *word + 32 : *word;

      if ( ca != cb )
         return 0;
      a++;
      word++;
   }
   return *a == *word;
}

static int quake4fx_open( quake4fx_reader_t *r )
{
   if ( quake4fx_read( r ) && r->token[0] == '{' && !r->quoted )
      return 1;
   r->error = "expected {";
   return 0;
}

/* the word after this one, left where it is */
static int quake4fx_is_number( quake4fx_reader_t *r )
{
   const char *at = r->at;

   while ( at < r->end && ( *at == ' ' || *at == '\t' || *at == ',' ) )
      at++;
   return at < r->end && ( ( *at >= '0' && *at <= '9' ) || *at == '-' || *at == '.' || *at == '+' );
}

static int quake4fx_numbers( quake4fx_reader_t *r, float *out, int max )
{
   int n = 0;

   while ( quake4fx_is_number( r ) && quake4fx_read( r ) )
   {
      if ( n < max )
         out[n++] = (float)atof( r->token );
   }
   return n;
}

static void quake4fx_read_range( quake4fx_reader_t *r, float *out )
{
   if ( quake4fx_numbers( r, out, 2 ) == 1 )
      out[1] = out[0];
}

static void quake4fx_read_name( quake4fx_reader_t *r, char *out, int size )
{
   int i;

   quake4fx_read( r );
   for ( i = 0; r->token[i] && i < size - 1; i++ )
      out[i] = r->token[i];
   out[i] = '\0';
}

/* leaves the rest of a block */
static void quake4fx_leave( quake4fx_reader_t *r )
{
   int depth = 1;

   while ( depth > 0 && quake4fx_read( r ) )
   {
      if ( !r->quoted && r->token[0] == '{' )
         depth++;
      else if ( !r->quoted && r->token[0] == '}' )
         depth--;
   }
   if ( depth > 0 )
      r->error = "a block has no end";
}

static void quake4fx_read_domain( quake4fx_reader_t *r, quake4fx_domain_t *d )
{
   static const char * const shapes[] = { "", "point", "line", "box", "sphere", "cylinder", "spiral" };
   float v[8];
   int   i, n = 0;

   memset( d, 0, sizeof( *d ) );
   if ( !quake4fx_open( r ) )
      return;
   while ( quake4fx_read( r ) )
   {
      if ( r->token[0] == '}' )
         break;
      if ( quake4fx_is( r, "surface" ) )
         d->flags |= QUAKE4FX_SURFACE;
      else if ( quake4fx_is( r, "linearSpacing" ) )
         d->flags |= QUAKE4FX_SPACED;
      else if ( quake4fx_is( r, "useEndOrigin" ) )
         d->flags |= QUAKE4FX_TO_END;
      else if ( quake4fx_is( r, "relative" ) )
         d->flags |= QUAKE4FX_RELATIVE;
      else if ( quake4fx_is( r, "attenuate" ) )
         d->flags |= QUAKE4FX_ATTENUATE;
      else
      {
         for ( i = QUAKE4FX_POINT; i <= QUAKE4FX_SPIRAL; i++ )
         {
            if ( quake4fx_is( r, shapes[i] ) )
            {
               d->shape = i;
               n        = quake4fx_numbers( r, v, 8 );
            }
         }
      }
   }
   if ( d->shape == QUAKE4FX_NONE || n == 0 )
   {
      d->shape = QUAKE4FX_NONE;
      return;
   }
   if ( d->shape == QUAKE4FX_SPIRAL && ( n & 1 ) )
      d->turn = v[--n];
   d->dims = d->shape == QUAKE4FX_POINT ? n : n / 2;
   if ( d->dims > 3 )
      d->dims = 3;
   if ( d->dims < 1 )
   {
      d->shape = QUAKE4FX_NONE;
      return;
   }
   for ( i = 0; i < d->dims; i++ )
   {
      d->lo[i] = v[i];
      d->hi[i] = d->shape == QUAKE4FX_POINT ? v[i] : v[n / 2 + i];
   }
}

static int quake4fx_property_of( const quake4fx_reader_t *r )
{
   static const char * const names[QUAKE4FX_PROPERTIES] =
      { "size", "tint", "fade", "rotate", "angle", "offset", "length" };
   int i;

   for ( i = 0; i < QUAKE4FX_PROPERTIES; i++ )
   {
      if ( quake4fx_is( r, names[i] ) )
         return i;
   }
   return -1;
}

static void quake4fx_read_envelope( quake4fx_reader_t *r, quake4fx_envelope_t *e )
{
   float v[6];
   int   n;

   if ( !quake4fx_open( r ) )
      return;
   while ( quake4fx_read( r ) && r->token[0] != '}' )
   {
      if ( quake4fx_is( r, "envelope" ) )
      {
         quake4fx_read_name( r, e->name, sizeof( e->name ) );
         e->used     = 1;
         e->count[0] = e->count[1] = 1.0f;
      }
      else if ( quake4fx_is( r, "count" ) || quake4fx_is( r, "rate" ) )
      {
         e->rate = quake4fx_is( r, "rate" );
         n       = quake4fx_numbers( r, v, 6 );
         if ( n > 0 )
         {
            e->count[0] = v[0];
            e->count[1] = ( n & 1 ) ? v[0] : v[n / 2];
         }
      }
      else if ( quake4fx_is( r, "offset" ) )
      {
         n = quake4fx_numbers( r, v, 6 );
         if ( n > 0 )
         {
            e->offset[0] = v[0];
            e->offset[1] = ( n & 1 ) ? v[0] : v[n / 2];
         }
      }
   }
}

/* start, motion or end */
static void quake4fx_read_values( quake4fx_reader_t *r, quake4fx_segment_t *s, int part )
{
   if ( !quake4fx_open( r ) )
      return;
   while ( !r->error && quake4fx_read( r ) && r->token[0] != '}' )
   {
      const int property = quake4fx_property_of( r );

      if ( property >= 0 && part == 0 )
         quake4fx_read_domain( r, &s->from[property] );
      else if ( property >= 0 && part == 1 )
         quake4fx_read_envelope( r, &s->envelope[property] );
      else if ( property >= 0 )
         quake4fx_read_domain( r, &s->to[property] );
      else if ( quake4fx_is( r, "position" ) )
         quake4fx_read_domain( r, &s->position );
      else if ( quake4fx_is( r, "velocity" ) )
         quake4fx_read_domain( r, &s->velocity );
      else if ( quake4fx_is( r, "acceleration" ) )
         quake4fx_read_domain( r, &s->acceleration );
      else if ( quake4fx_is( r, "friction" ) )
         quake4fx_read_domain( r, &s->friction );
      else if ( r->token[0] == '{' )
         quake4fx_leave( r );
   }
}

static void quake4fx_read_impact( quake4fx_reader_t *r, quake4fx_segment_t *s )
{
   float much = 0.0f;

   if ( !quake4fx_open( r ) )
      return;
   while ( !r->error && quake4fx_read( r ) && r->token[0] != '}' )
   {
      if ( quake4fx_is( r, "bounce" ) )
      {
         quake4fx_numbers( r, &much, 1 );
         s->bounce = much < 0.0f ? 0.0f : much > 0.95f ? 0.95f : much;
         s->lands  = 2;
      }
      else if ( quake4fx_is( r, "remove" ) )
      {
         quake4fx_numbers( r, &much, 1 );
         if ( much > 0.0f )
            s->lands = 1;
      }
      else if ( quake4fx_is( r, "effect" ) )
      {
         /* the first, where there is a choice */
         if ( s->splat[0] )
            quake4fx_read( r );
         else
            quake4fx_read_name( r, s->splat, sizeof( s->splat ) );
      }
      else if ( r->token[0] == '{' && !r->quoted )
         quake4fx_leave( r );
   }
}

static void quake4fx_read_particle( quake4fx_reader_t *r, quake4fx_segment_t *s )
{
   if ( !quake4fx_open( r ) )
      return;
   while ( !r->error && quake4fx_read( r ) && r->token[0] != '}' )
   {
      if ( quake4fx_is( r, "duration" ) )
         quake4fx_read_range( r, s->life );
      else if ( quake4fx_is( r, "material" ) )
         quake4fx_read_name( r, s->material, sizeof( s->material ) );
      else if ( quake4fx_is( r, "trailMaterial" ) )
         quake4fx_read_name( r, s->trailMaterial, sizeof( s->trailMaterial ) );
      else if ( quake4fx_is( r, "entityDef" ) )
      {
         /* a particle that has one draws all the same: only of debris it is
          * what is thrown */
         if ( s->particle == QUAKE4FX_DEBRIS )
            quake4fx_read_name( r, s->other, sizeof( s->other ) );
         else
            quake4fx_read( r );
      }
      else if ( quake4fx_is( r, "model" ) )
         quake4fx_read_name( r, s->other, sizeof( s->other ) );
      else if ( quake4fx_is( r, "gravity" ) )
         quake4fx_read_range( r, s->gravity );
      else if ( quake4fx_is( r, "blend" ) )
      {
         quake4fx_read( r );
         s->add = (char)quake4fx_is( r, "add" );
      }
      else if ( quake4fx_is( r, "generatedNormal" ) )
         s->normal = 1;
      else if ( quake4fx_is( r, "generatedOriginNormal" ) )
         s->normal = 2;
      else if ( quake4fx_is( r, "flipNormal" ) )
         s->flipNormal = 1;
      else if ( quake4fx_is( r, "generatedLine" ) )
         s->alongVelocity = 1;
      else if ( quake4fx_is( r, "shadows" ) )
         s->shadows = 1;
      else if ( quake4fx_is( r, "tiling" ) )
         quake4fx_numbers( r, &s->tiling, 1 );
      else if ( quake4fx_is( r, "trailType" ) )
      {
         quake4fx_read_name( r, s->trailName, sizeof( s->trailName ) );
         if ( quake4fx_is( r, "motion" ) )
         {
            s->motionTrail  = 1;
            s->trailName[0] = '\0';
         }
      }
      else if ( quake4fx_is( r, "trailTime" ) )
         quake4fx_read_range( r, s->trailTime );
      else if ( quake4fx_is( r, "trailCount" ) )
         quake4fx_read_range( r, s->trailCount );
      else if ( quake4fx_is( r, "fork" ) )
      {
         float fork = 0.0f;

         quake4fx_numbers( r, &fork, 1 );
         s->fork = (int)fork;
      }
      else if ( quake4fx_is( r, "jitterRate" ) )
         quake4fx_numbers( r, &s->jitterRate, 1 );
      else if ( quake4fx_is( r, "jitterSize" ) )
      {
         if ( quake4fx_numbers( r, s->jitterSize, 3 ) == 1 )
            s->jitterSize[1] = s->jitterSize[2] = s->jitterSize[0];
      }
      else if ( quake4fx_is( r, "jitterTable" ) )
      {
         quake4fx_read_name( r, s->jitterTable.name, sizeof( s->jitterTable.name ) );
         s->jitterTable.used = 1;
      }
      else if ( quake4fx_is( r, "start" ) )
         quake4fx_read_values( r, s, 0 );
      else if ( quake4fx_is( r, "motion" ) )
         quake4fx_read_values( r, s, 1 );
      else if ( quake4fx_is( r, "end" ) )
         quake4fx_read_values( r, s, 2 );
      else if ( quake4fx_is( r, "impact" ) )
         quake4fx_read_impact( r, s );
      else if ( r->token[0] == '{' && !r->quoted )
         quake4fx_leave( r );
   }
}

static int quake4fx_particle_of( const quake4fx_reader_t *r )
{
   static const char * const names[] = { "", "sprite", "oriented", "line", "electricity", "linked", "model",
      "debris", "light", "decal" };
   int i;

   for ( i = QUAKE4FX_SPRITE; i <= QUAKE4FX_DECAL; i++ )
   {
      if ( quake4fx_is( r, names[i] ) )
         return i;
   }
   return QUAKE4FX_NOTHING;
}

static void quake4fx_read_segment( quake4fx_reader_t *r, quake4fx_segment_t *s )
{
   if ( !quake4fx_open( r ) )
      return;
   while ( !r->error && quake4fx_read( r ) && r->token[0] != '}' )
   {
      const int particle = quake4fx_particle_of( r );

      if ( particle != QUAKE4FX_NOTHING )
      {
         s->particle = particle;
         quake4fx_read_particle( r, s );
      }
      else if ( quake4fx_is( r, "start" ) )
         quake4fx_read_range( r, s->start );
      else if ( quake4fx_is( r, "duration" ) )
         quake4fx_read_range( r, s->duration );
      else if ( quake4fx_is( r, "count" ) )
         quake4fx_read_range( r, s->count );
      else if ( quake4fx_is( r, "density" ) )
      {
         quake4fx_read_range( r, s->count );
         s->isDensity = 1;
      }
      else if ( quake4fx_is( r, "particleCap" ) )
      {
         float cap = 0.0f;

         quake4fx_numbers( r, &cap, 1 );
         s->cap = (int)cap;
      }
      else if ( quake4fx_is( r, "locked" ) )
         s->locked = 1;
      else if ( quake4fx_is( r, "constant" ) )
         s->constant = 1;
      else if ( quake4fx_is( r, "attenuateEmitter" ) )
         s->attenuates = 1;
      else if ( quake4fx_is( r, "attenuation" ) )
         quake4fx_read_range( r, s->attenuation );
      else if ( quake4fx_is( r, "scale" ) || quake4fx_is( r, "volume" ) )
         quake4fx_read_range( r, s->scale );
      else if ( quake4fx_is( r, "soundShader" ) || quake4fx_is( r, "effect" ) )
         quake4fx_read_name( r, s->other, sizeof( s->other ) );
      else if ( r->token[0] == '{' && !r->quoted )
         quake4fx_leave( r );
   }
}

static void quake4fx_default( quake4fx_domain_t *d, float value )
{
   int i;

   if ( d->shape == QUAKE4FX_NONE )
   {
      d->shape = QUAKE4FX_POINT;
      d->dims  = 1;
      d->lo[0] = value;
      d->hi[0] = value;
   }
   for ( i = d->dims; i < 3; i++ )
   {
      d->lo[i] = d->lo[0];
      d->hi[i] = d->hi[0];
   }
}

/* what one particle of a segment draws */
static int quake4fx_quads_each( const quake4fx_segment_t *s )
{
   switch ( s->particle )
   {
      case QUAKE4FX_SPRITE:
      case QUAKE4FX_ORIENTED:
      case QUAKE4FX_LINE_PARTICLE:
      case QUAKE4FX_LINKED:
      case QUAKE4FX_MODEL:
         return 1;
      case QUAKE4FX_ELECTRICITY:
         return QUAKE4FX_NODES + s->fork * ( QUAKE4FX_NODES / 2 );
      default:
         break;
   }
   return 0;
}

static float quake4fx_clamp_count( float count )
{
   return count > (float)QUAKE4FX_MAX_QUADS ? (float)QUAKE4FX_MAX_QUADS : count;
}

/* the most of a segment's particles there are at once */
static float quake4fx_most( const quake4fx_def_t *def, const quake4fx_segment_t *s, float after )
{
   const float life = s->life[1] + after;
   float       most;

   if ( s->isDensity )
      return (float)( s->cap > 0 ? s->cap : 512 );
   if ( s->kind == QUAKE4FX_SPAWNER )
      most = ( s->count[1] + 1.0f ) * ( s->constant ? 1.0f : 2.0f + (float)floor( life / def->period ) );
   else
      most = s->count[1] * ( life + s->duration[1] ) + 2.0f;
   return quake4fx_clamp_count( most );
}

static void quake4fx_finish( quake4fx_def_t *def )
{
   float spawned = 0.0f;
   int   i, j;

   for ( i = 0; i < def->numSegments; i++ )
   {
      quake4fx_segment_t *s = &def->segments[i];
      float               end = 0.0f;

      /* (more are not drawn, and each is worked out for every picture) */
      s->count[0] = quake4fx_clamp_count( s->count[0] );
      s->count[1] = quake4fx_clamp_count( s->count[1] );
      if ( s->life[1] < 0.002f )
         s->life[0] = s->life[1] = 0.002f;
      if ( s->kind == QUAKE4FX_EMITTER || s->kind == QUAKE4FX_DELAY || s->kind == QUAKE4FX_SHAKE )
         end = s->start[1] + s->duration[1];
      else if ( s->kind == QUAKE4FX_LIGHT_SEGMENT )
         end = s->start[1] + s->life[1];
      else
         end = s->start[1];
      if ( end > def->period && s->kind != QUAKE4FX_SHAKE )
         def->period = end;
      if ( s->kind != QUAKE4FX_LIGHT_SEGMENT )
         end += s->life[1];
      if ( end > def->length )
         def->length = end;
      if ( s->kind == QUAKE4FX_SPAWNER && s->start[1] + s->life[1] > spawned )
         spawned = s->start[1] + s->life[1];

      quake4fx_default( &s->from[QUAKE4FX_SIZE], 1.0f );
      quake4fx_default( &s->from[QUAKE4FX_TINT], 1.0f );
      quake4fx_default( &s->from[QUAKE4FX_FADE], 1.0f );
      quake4fx_default( &s->to[QUAKE4FX_SIZE], 0.0f );
      s->trailOf = -1;
      if ( s->motionTrail && s->trailMaterial[0] == '\0' )
         strcpy( s->trailMaterial, "gfx/effects/particles_shapes/motionblur" );
   }
   if ( def->period < 0.05f )
      def->period = spawned > 0.05f ? spawned : 0.05f;

   for ( i = 0; i < def->numSegments; i++ )
   {
      quake4fx_segment_t *s = &def->segments[i];

      if ( s->kind != QUAKE4FX_SPAWNER && s->kind != QUAKE4FX_EMITTER )
         continue;
      s->quads = (int)quake4fx_clamp_count( quake4fx_most( def, s, 0.0f ) * (float)quake4fx_quads_each( s ) );
      if ( s->motionTrail )
      {
         if ( s->trailCount[1] < 1.0f )
            s->trailCount[0] = s->trailCount[1] = 1.0f;
         if ( s->trailCount[1] > 16.0f )
            s->trailCount[1] = 16.0f;
         s->trailQuads = (int)quake4fx_clamp_count( quake4fx_most( def, s, 0.0f ) * s->trailCount[1] );
      }
      if ( s->trailName[0] == '\0' )
         continue;
      for ( j = 0; j < def->numSegments; j++ )
      {
         quake4fx_segment_t *t = &def->segments[j];

         if ( t->kind == QUAKE4FX_TRAIL && strcmp( t->name, s->trailName ) == 0 )
         {
            float each = t->count[1] * ( t->life[1] < s->life[1] ? t->life[1] : s->life[1] ) + 1.0f;

            if ( each > (float)QUAKE4FX_TRAIL_CAP )
               each = (float)QUAKE4FX_TRAIL_CAP;
            s->trailOf = j;
            t->quads   = (int)quake4fx_clamp_count( (float)t->quads + each * quake4fx_most( def, s, t->life[1] ) );
            if ( s->start[1] + s->duration[1] + s->life[1] + t->life[1] > def->length )
               def->length = s->start[1] + s->duration[1] + s->life[1] + t->life[1];
         }
      }
   }
}

quake4fx_def_t *quake4fx_parse( const char *text, int length, char *name, int nameSize,
      char *error, int errorSize )
{
   static const char * const kinds[] = { "spawner", "emitter", "trail", "sound", "light", "decal", "shake",
      "doubleVision", "effect", "delay" };
   quake4fx_reader_t r;
   quake4fx_def_t   *def;
   const char       *begin;
   int               pass, count, i;

   memset( &r, 0, sizeof( r ) );
   r.at  = text;
   r.end = text + length;
   if ( error && errorSize > 0 )
      error[0] = '\0';
   if ( !quake4fx_read( &r ) || !quake4fx_is( &r, "effect" ) )
      r.error = "is no effect";
   if ( !r.error )
   {
      quake4fx_read_name( &r, name, nameSize );
      quake4fx_open( &r );
   }
   begin = r.at;

   def = (quake4fx_def_t*)calloc( 1, sizeof( *def ) );
   if ( !def )
      return NULL;

   /* counted first, then read */
   for ( pass = 0; pass < 2 && !r.error; pass++ )
   {
      r.at  = begin;
      count = 0;
      while ( !r.error && quake4fx_read( &r ) && r.token[0] != '}' )
      {
         int kind = -1;

         if ( quake4fx_is( &r, "size" ) )
         {
            quake4fx_numbers( &r, &def->size, 1 );
            continue;
         }
         for ( i = 0; i < (int)( sizeof( kinds ) / sizeof( kinds[0] ) ); i++ )
         {
            if ( quake4fx_is( &r, kinds[i] ) )
               kind = i;
         }
         if ( kind < 0 )
         {
            if ( r.token[0] == '{' && !r.quoted )
               quake4fx_leave( &r );
            continue;
         }
         if ( pass == 0 )
         {
            quake4fx_read( &r );
            if ( quake4fx_open( &r ) )
               quake4fx_leave( &r );
         }
         else if ( count >= def->numSegments )
         {
            /* a block that ends elsewhere than it seemed to */
            r.error = "is broken";
            break;
         }
         else
         {
            quake4fx_segment_t *s = &def->segments[count];

            s->kind     = kind;
            s->scale[0] = s->scale[1] = 1.0f;
            quake4fx_read_name( &r, s->name, sizeof( s->name ) );
            quake4fx_read_segment( &r, s );
         }
         count++;
      }
      if ( !r.error && r.token[0] != '}' )
         r.error = "has no end";
      if ( pass == 0 && !r.error && count > 0 )
      {
         def->segments = (quake4fx_segment_t*)calloc( (size_t)count, sizeof( *def->segments ) );
         if ( !def->segments )
            r.error = "out of memory";
         def->numSegments = count;
      }
   }
   if ( r.error )
   {
      if ( error && errorSize > 0 )
      {
         strncpy( error, r.error, (size_t)errorSize - 1 );
         error[errorSize - 1] = '\0';
      }
      quake4fx_free( def );
      return NULL;
   }
   quake4fx_finish( def );
   return def;
}

void quake4fx_free( quake4fx_def_t *def )
{
   if ( def )
   {
      free( def->segments );
      free( def );
   }
}

/* ------------------------------------------------------------ particles */

#define QUAKE4FX_LEGS  4               /* and where it is after so many it stays */
#define QUAKE4FX_NEVER 1.0e30f

/* the way of a particle from where it bounced on, in the effect's space */
typedef struct quake4fx_leg_s
{
   float age;
   float position[3];
   float velocity[3];
} quake4fx_leg_t;

typedef struct quake4fx_one_s
{
   const quake4fx_segment_t *segment;
   float born;                         /* the effect's age then */
   float life;
   float position[3];
   float velocity[3];
   float acceleration[3];
   float friction;
   float gravity;
   float frame[9];                     /* about the way it faces */
   float from[QUAKE4FX_PROPERTIES][3];
   float to[QUAKE4FX_PROPERTIES][3];
   float count[QUAKE4FX_PROPERTIES];
   float offset[QUAKE4FX_PROPERTIES];
   float turn[9];                      /* from where it was born to the effect's space now */
   float move[3];
   int   moved;
   int   numLegs;
   float rest;                         /* the age it lies still from */
   float gone;                         /* the age it landed at, for good */
   float pull[3];                      /* on it after a bounce, in the effect's space */
   quake4fx_leg_t legs[QUAKE4FX_LEGS];
   unsigned seed;
} quake4fx_one_t;

static void quake4fx_sample( const quake4fx_domain_t *d, unsigned *state, float along, const float *end,
      float *out, float *normal )
{
   float a, b;
   int   i;

   if ( normal )
   {
      normal[0] = 1.0f;
      normal[1] = normal[2] = 0.0f;
   }
   switch ( d->shape )
   {
      case QUAKE4FX_POINT:
         memcpy( out, d->lo, 3 * sizeof( float ) );
         return;
      case QUAKE4FX_LINE:
         a = ( d->flags & QUAKE4FX_SPACED ) ? along : quake4fx_random( state );
         for ( i = 0; i < 3; i++ )
         {
            const float hi = d->hi[i] + ( ( d->flags & QUAKE4FX_TO_END ) && end ? end[i] : 0.0f );

            out[i] = d->lo[i] + ( hi - d->lo[i] ) * a;
         }
         return;
      case QUAKE4FX_BOX:
         for ( i = 0; i < d->dims; i++ )
            out[i] = d->lo[i] + ( d->hi[i] - d->lo[i] ) * quake4fx_random( state );
         for ( ; i < 3; i++ )
            out[i] = out[0];
         if ( normal && ( d->flags & QUAKE4FX_SURFACE ) )
         {
            i      = (int)( quake4fx_random( state ) * 5.99f );
            out[i >> 1] = ( i & 1 ) ? d->hi[i >> 1] : d->lo[i >> 1];
            normal[0]   = 0.0f;
            normal[i >> 1] = ( i & 1 ) ? 1.0f : -1.0f;
         }
         return;
      case QUAKE4FX_SPHERE:
      {
         float dir[3];

         dir[2] = quake4fx_random( state ) * 2.0f - 1.0f;
         a      = ( ( d->flags & QUAKE4FX_SPACED ) ? along : quake4fx_random( state ) ) * QUAKE4FX_TURN;
         b      = (float)sqrt( 1.0f - dir[2] * dir[2] );
         dir[0] = (float)cos( a ) * b;
         dir[1] = (float)sin( a ) * b;
         b      = ( d->flags & QUAKE4FX_SURFACE ) ? 1.0f : (float)pow( quake4fx_random( state ), 1.0 / 3.0 );
         for ( i = 0; i < 3; i++ )
            out[i] = ( d->lo[i] + d->hi[i] ) * 0.5f + ( d->hi[i] - d->lo[i] ) * 0.5f * dir[i] * b;
         if ( normal )
            memcpy( normal, dir, sizeof( dir ) );
         return;
      }
      case QUAKE4FX_CYLINDER:
         a      = ( ( d->flags & QUAKE4FX_SPACED ) ? along : quake4fx_random( state ) ) * QUAKE4FX_TURN;
         b      = ( d->flags & QUAKE4FX_SURFACE ) ? 1.0f : (float)sqrt( quake4fx_random( state ) );
         out[0] = d->lo[0] + ( d->hi[0] - d->lo[0] ) * quake4fx_random( state );
         out[1] = ( d->lo[1] + d->hi[1] ) * 0.5f + ( d->hi[1] - d->lo[1] ) * 0.5f * (float)cos( a ) * b;
         out[2] = ( d->lo[2] + d->hi[2] ) * 0.5f + ( d->hi[2] - d->lo[2] ) * 0.5f * (float)sin( a ) * b;
         if ( normal )
         {
            normal[0] = 0.0f;
            normal[1] = (float)cos( a );
            normal[2] = (float)sin( a );
         }
         return;
      case QUAKE4FX_SPIRAL:
         a      = ( d->flags & QUAKE4FX_SPACED ) ? along : quake4fx_random( state );
         out[0] = d->lo[0] + ( d->hi[0] + ( ( d->flags & QUAKE4FX_TO_END ) && end ? end[0] : 0.0f ) - d->lo[0] ) * a;
         b      = d->turn != 0.0f ? out[0] / d->turn * QUAKE4FX_TURN : a * QUAKE4FX_TURN;
         a      = d->lo[1] + ( d->hi[1] - d->lo[1] ) * quake4fx_random( state );
         out[1] = (float)cos( b ) * a - (float)sin( b ) * d->lo[2];
         out[2] = (float)sin( b ) * a + (float)cos( b ) * d->lo[2];
         if ( normal )
         {
            normal[0] = 0.0f;
            normal[1] = (float)cos( b );
            normal[2] = (float)sin( b );
         }
         return;
      default:
         break;
   }
   out[0] = out[1] = out[2] = 0.0f;
}

/* where the effect was at an age, in between of the places that are known */
static void quake4fx_place( const quake4fx_view_t *view, float age, quake4fx_place_t *out )
{
   const float time = view->now.time - ( view->age - age );
   int         lo   = 0, hi = view->numPlaces, i;

   *out = view->now;
   if ( view->numPlaces == 0 || time >= view->now.time )
      return;
   while ( lo < hi )
   {
      const int mid = ( lo + hi ) >> 1;

      if ( view->places[mid].time <= time )
         lo = mid + 1;
      else
         hi = mid;
   }
   if ( lo == 0 )
   {
      *out = view->places[0];
      return;
   }
   {
      const quake4fx_place_t *a    = &view->places[lo - 1];
      const quake4fx_place_t *b    = lo < view->numPlaces ? &view->places[lo] : &view->now;
      const float             span = b->time - a->time;
      const float             part = span > 0.0f ? ( time - a->time ) / span : 0.0f;

      *out = *a;
      for ( i = 0; i < 3; i++ )
         out->origin[i] = a->origin[i] + ( b->origin[i] - a->origin[i] ) * part;
   }
}

static void quake4fx_normal_frame( const quake4fx_segment_t *s, const float *position, const float *shape,
      float *frame )
{
   float n[3];

   n[0] = 1.0f;
   n[1] = n[2] = 0.0f;
   if ( s->normal == 1 )
      memcpy( n, shape, sizeof( n ) );
   else if ( s->normal == 2 )
   {
      memcpy( n, position, sizeof( n ) );
      if ( quake4fx_normalize( n ) <= 0.00001f )
      {
         n[0] = 1.0f;
         n[1] = n[2] = 0.0f;
      }
   }
   if ( s->flipNormal )
   {
      n[0] = -n[0];
      n[1] = -n[1];
      n[2] = -n[2];
   }
   quake4fx_frame( n, frame );
}

/* a way in the space it was born in, to one in the effect's */
static void quake4fx_way( const quake4fx_one_t *one, const float *v, float *out )
{
   if ( one->moved )
      quake4fx_out( one->turn, v, out );
   else
      memcpy( out, v, 3 * sizeof( float ) );
}

/* When what is so high over something, and goes up so fast, is down on it */
static float quake4fx_down( float height, float speed, float pull )
{
   float root;

   if ( fabs( pull ) < 0.01f )
      return speed < -0.01f ? -height / speed : QUAKE4FX_NEVER;
   root = speed * speed - 2.0f * pull * height;
   if ( root < 0.0f || ( pull > 0.0f && speed >= 0.0f ) )
      return QUAKE4FX_NEVER;
   return ( -speed - (float)sqrt( root ) ) / pull;
}

static float quake4fx_dot( const float *a, const float *b )
{
   return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/* Where it comes down, and how it goes on. All of it follows from how it was
 * born and from the floor, so it is the same at any age. */
static void quake4fx_land( const quake4fx_view_t *view, quake4fx_one_t *one )
{
   const quake4fx_floor_t *ground = view->floor;
   float                   up[3], at[3], way[3];
   float                   height, speed, pulls, age, when = 0.0f;
   int                     cell = 4, i, pass;

   for ( i = 0; i < 3; i++ )
      up[i] = view->now.axis[i * 3 + 2];
   quake4fx_way( one, one->position, at );
   quake4fx_way( one, one->velocity, way );
   quake4fx_way( one, one->acceleration, one->pull );
   for ( i = 0; i < 3; i++ )
   {
      if ( one->moved )
         at[i] += one->move[i];
      one->pull[i] += view->gravity[i] * one->gravity;
   }
   speed = quake4fx_dot( way, up );
   pulls = quake4fx_dot( one->pull, up );

   /* the floor is not as high everywhere: that where it would come down */
   for ( pass = 0; pass < 2; pass++ )
   {
      float there[3], world[3];

      if ( ground->height[cell] <= QUAKE4FX_NO_FLOOR )
         return;
      height = quake4fx_dot( at, up ) + view->now.origin[2] - ground->height[cell];
      if ( height < -2.0f )
         return;
      when = quake4fx_down( height > 0.0f ? height : 0.0f, speed, pulls );
      if ( when > one->life )
         return;
      if ( pass )
         break;
      for ( i = 0; i < 3; i++ )
         there[i] = at[i] + way[i] * when + one->pull[i] * 0.5f * when * when;
      quake4fx_out( view->now.axis, there, world );
      cell = 0;
      for ( i = 0; i < 2; i++ )
      {
         const float off = world[i] + view->now.origin[i] - ground->origin[i];

         cell += ( off < -0.5f * ground->step ? 0 : off > 0.5f * ground->step ? 2 : 1 ) * ( i ? 3 : 1 );
      }
   }
   if ( when < 0.0f )
      when = 0.0f;
   if ( one->segment->lands == 1 )
   {
      one->gone = when;
      return;
   }

   for ( age = when; one->numLegs < QUAKE4FX_LEGS; age += when )
   {
      quake4fx_leg_t *leg = &one->legs[one->numLegs++];
      float           off;

      for ( i = 0; i < 3; i++ )
      {
         at[i]  += way[i] * when + one->pull[i] * 0.5f * when * when;
         way[i] += one->pull[i] * when;
      }
      speed = quake4fx_dot( way, up );
      off   = -speed * one->segment->bounce;
      /* and it rubs on the floor */
      for ( i = 0; i < 3; i++ )
         way[i] = ( way[i] - up[i] * speed ) * 0.7f + up[i] * off;
      leg->age = age;
      memcpy( leg->position, at, sizeof( at ) );
      if ( pulls < 0.0f && ( off < 20.0f || one->numLegs == QUAKE4FX_LEGS ) )
      {
         memset( leg->velocity, 0, sizeof( leg->velocity ) );
         one->rest = age;
         return;
      }
      memcpy( leg->velocity, way, sizeof( way ) );
      when = quake4fx_down( 0.0f, off, pulls );
      if ( age + when > one->life )
         return;
   }
}

static void quake4fx_make( const quake4fx_view_t *view, const quake4fx_segment_t *s, unsigned seed,
      float along, float born, quake4fx_one_t *one )
{
   float shape[3], v[3];
   int   i, j;

   one->segment  = s;
   one->seed     = seed;
   one->born     = born;
   one->life     = quake4fx_between( &seed, s->life );
   one->gravity  = quake4fx_between( &seed, s->gravity );
   one->moved    = 0;
   one->numLegs  = 0;
   one->rest     = QUAKE4FX_NEVER;
   one->gone     = QUAKE4FX_NEVER;
   one->friction = 0.0f;
   quake4fx_sample( &s->position, &seed, along, view->end, one->position, shape );
   quake4fx_normal_frame( s, one->position, shape, one->frame );

   memset( one->velocity, 0, sizeof( one->velocity ) );
   memset( one->acceleration, 0, sizeof( one->acceleration ) );
   if ( s->velocity.shape )
   {
      quake4fx_sample( &s->velocity, &seed, along, NULL, v, NULL );
      quake4fx_out( one->frame, v, one->velocity );
   }
   if ( s->acceleration.shape )
   {
      quake4fx_sample( &s->acceleration, &seed, along, NULL, v, NULL );
      quake4fx_out( one->frame, v, one->acceleration );
   }
   if ( s->friction.shape )
   {
      quake4fx_sample( &s->friction, &seed, along, NULL, v, NULL );
      one->friction = v[0] > 0.0f ? v[0] : 0.0f;
   }

   for ( i = 0; i < QUAKE4FX_PROPERTIES; i++ )
   {
      const quake4fx_envelope_t *e = &s->envelope[i];

      if ( !s->from[i].shape && !e->used )
      {
         memset( one->from[i], 0, sizeof( one->from[i] ) );
         continue;
      }
      quake4fx_sample( &s->from[i], &seed, along, NULL, one->from[i], NULL );
      if ( i == QUAKE4FX_LENGTH && ( s->from[i].flags & QUAKE4FX_TO_END ) )
      {
         for ( j = 0; j < 3; j++ )
            one->from[i][j] += view->end[j] - one->position[j];
      }
      if ( s->from[i].flags & QUAKE4FX_ATTENUATE )
      {
         for ( j = 0; j < 3; j++ )
            one->from[i][j] *= view->strength;
      }
      if ( !e->used )
         continue;
      one->count[i]  = quake4fx_between( &seed, e->count );
      one->offset[i] = quake4fx_between( &seed, e->offset );
      quake4fx_sample( &s->to[i], &seed, along, NULL, one->to[i], NULL );
      if ( i == QUAKE4FX_LENGTH && ( s->to[i].flags & QUAKE4FX_TO_END ) )
      {
         for ( j = 0; j < 3; j++ )
            one->to[i][j] += view->end[j] - one->position[j];
      }
      for ( j = 0; j < 3; j++ )
      {
         if ( s->to[i].flags & QUAKE4FX_ATTENUATE )
            one->to[i][j] *= view->strength;
         if ( s->to[i].flags & QUAKE4FX_RELATIVE )
            one->to[i][j] += one->from[i][j];
      }
   }

   if ( !s->locked && view->numPlaces > 0 )
   {
      quake4fx_place_t place;
      float            d[3];

      quake4fx_place( view, born, &place );
      for ( i = 0; i < 3; i++ )
         d[i] = place.origin[i] - view->now.origin[i];
      quake4fx_in( view->now.axis, d, one->move );
      for ( i = 0; i < 3; i++ )
         quake4fx_in( view->now.axis, place.axis + i * 3, one->turn + i * 3 );
      one->moved = 1;
   }
   if ( s->lands && s->kind != QUAKE4FX_TRAIL && view->floor && view->floor->known && one->friction <= 0.0f )
      quake4fx_land( view, one );
}

static void quake4fx_value( const quake4fx_view_t *view, const quake4fx_one_t *one, int property, float age,
      float *out )
{
   const quake4fx_envelope_t *e = &one->segment->envelope[property];
   float x, w;
   int   i;

   memcpy( out, one->from[property], 3 * sizeof( float ) );
   if ( !e->used )
      return;
   x = ( e->rate ? age : age / one->life ) * one->count[property] + one->offset[property];
   w = e->table ? view->table( e->table, x ) : x;
   for ( i = 0; i < 3; i++ )
      out[i] += ( one->to[property][i] - out[i] ) * w;
}

static void quake4fx_position( const quake4fx_view_t *view, const quake4fx_one_t *one, float age, float *out )
{
   const quake4fx_segment_t *s = one->segment;
   const quake4fx_leg_t     *leg = NULL;
   float p[3];
   float t = age;
   int   i;

   for ( i = 0; i < one->numLegs && age >= one->legs[i].age; i++ )
      leg = &one->legs[i];
   if ( one->friction > 0.0f )
      t = ( 1.0f - (float)exp( -one->friction * age ) ) / one->friction;
   for ( i = 0; i < 3; i++ )
      p[i] = leg ? 0.0f : one->position[i] + one->velocity[i] * t + one->acceleration[i] * 0.5f * age * age;
   if ( s->from[QUAKE4FX_OFFSET].shape || s->envelope[QUAKE4FX_OFFSET].used )
   {
      float offset[3], turns[3], axis[9], v[3];

      quake4fx_value( view, one, QUAKE4FX_OFFSET, age, offset );
      if ( s->from[QUAKE4FX_ANGLE].shape || s->envelope[QUAKE4FX_ANGLE].used )
      {
         quake4fx_value( view, one, QUAKE4FX_ANGLE, age, turns );
         quake4fx_turned( turns, axis );
         quake4fx_out( axis, offset, v );
         memcpy( offset, v, sizeof( v ) );
      }
      for ( i = 0; i < 3; i++ )
         p[i] += offset[i];
   }
   quake4fx_way( one, p, out );
   if ( leg )
   {
      t = age - leg->age;
      for ( i = 0; i < 3; i++ )
         out[i] += leg->position[i] + leg->velocity[i] * t
            + ( age < one->rest ? one->pull[i] * 0.5f * t * t : 0.0f );
      return;
   }
   for ( i = 0; i < 3; i++ )
   {
      if ( one->moved )
         out[i] += one->move[i];
      out[i] += view->gravity[i] * one->gravity * 0.5f * age * age;
   }
}

/* ------------------------------------------------------------ quads */

typedef struct quake4fx_canvas_s
{
   const quake4fx_view_t    *view;
   const quake4fx_segment_t *draws;             /* that of the particles drawn */
   quake4fx_vertex_t        *verts;
   int                       numQuads;
   int                       maxQuads;
   int                       add;
   int                       trail;
   float                     previous[3];       /* a linked one's */
   int                       linked;
   quake4fx_solid_t         *solids;
   float                    *landed;            /* asks where they landed, and draws none */
   float                     before;
} quake4fx_canvas_t;

static void quake4fx_color( const quake4fx_canvas_t *c, const quake4fx_one_t *one, float age, unsigned char *out )
{
   float tint[3], fade[3], v;
   int   i;

   quake4fx_value( c->view, one, QUAKE4FX_TINT, age, tint );
   quake4fx_value( c->view, one, QUAKE4FX_FADE, age, fade );
   fade[0] *= c->view->color[3];
   if ( fade[0] < 0.0f )
      fade[0] = 0.0f;
   if ( fade[0] > 1.0f )
      fade[0] = 1.0f;
   for ( i = 0; i < 3; i++ )
   {
      v = tint[i] * c->view->color[i] * ( c->add ? fade[0] : 1.0f );
      v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
      out[i] = (unsigned char)( v * 255.0f + 0.5f );
   }
   out[3] = (unsigned char)( fade[0] * 255.0f + 0.5f );
}

static void quake4fx_quad( quake4fx_canvas_t *c, const float *middle, const float *left, const float *up,
      const unsigned char *color )
{
   quake4fx_vertex_t *v;
   int                i, j;

   if ( c->numQuads >= c->maxQuads )
      return;
   v = c->verts + 4 * c->numQuads++;
   for ( i = 0; i < 4; i++ )
   {
      const float l = ( i & 1 ) ? 1.0f : -1.0f;
      const float u = ( i & 2 ) ? -1.0f : 1.0f;

      for ( j = 0; j < 3; j++ )
         v[i].xyz[j] = middle[j] + left[j] * l + up[j] * u;
      v[i].st[0] = ( i & 1 ) ? 1.0f : 0.0f;
      v[i].st[1] = ( i & 2 ) ? 1.0f : 0.0f;
      memcpy( v[i].color, color, 4 );
   }
}

/* a line of some width that has its side to the eye */
static void quake4fx_ribbon( quake4fx_canvas_t *c, const float *from, const float *to, float width0, float width1,
      float s0, float s1, int across, const unsigned char *color0, const unsigned char *color1 )
{
   quake4fx_vertex_t *v;
   float              way[3], eye[3], side[3];
   int                i, j;

   if ( c->numQuads >= c->maxQuads )
      return;
   for ( j = 0; j < 3; j++ )
   {
      way[j] = to[j] - from[j];
      eye[j] = c->view->eye[j] - from[j];
   }
   quake4fx_cross( way, eye, side );
   if ( quake4fx_normalize( side ) <= 0.00001f )
      return;
   v = c->verts + 4 * c->numQuads++;
   for ( i = 0; i < 4; i++ )
   {
      const float *p     = ( i & 1 ) ? to : from;
      const float  width = ( ( i & 2 ) ? -1.0f : 1.0f ) * ( ( i & 1 ) ? width1 : width0 );
      const float  s     = ( i & 1 ) ? s1 : s0;
      const float  t     = ( i & 2 ) ? 1.0f : 0.0f;

      for ( j = 0; j < 3; j++ )
         v[i].xyz[j] = p[j] + side[j] * width;
      v[i].st[0] = across ? t : s;
      v[i].st[1] = across ? s : t;
      memcpy( v[i].color, ( i & 1 ) ? color1 : color0, 4 );
   }
}

static void quake4fx_bolt( quake4fx_canvas_t *c, const quake4fx_one_t *one, const float *from, const float *way,
      float width, float age, const unsigned char *color )
{
   const quake4fx_segment_t *s = one->segment;
   float    nodes[QUAKE4FX_NODES + 1][3], axis[9], dir[3], v[3], w[3];
   unsigned state;
   int      i, j, f;

   memcpy( dir, way, sizeof( dir ) );
   if ( quake4fx_normalize( dir ) <= 0.00001f )
      return;
   quake4fx_frame( dir, axis );
   state = quake4fx_mix( one->seed, (unsigned)( age / ( s->jitterRate > 0.001f ? s->jitterRate : 0.016f ) ) );
   for ( i = 0; i <= QUAKE4FX_NODES; i++ )
   {
      const float part = (float)i / QUAKE4FX_NODES;
      const float much = !s->jitterTable.used ? ( i == 0 || i == QUAKE4FX_NODES ? 0.0f : 1.0f )
         : s->jitterTable.table ? c->view->table( s->jitterTable.table, part ) : 1.0f;

      for ( j = 0; j < 3; j++ )
         v[j] = ( quake4fx_random( &state ) * 2.0f - 1.0f ) * s->jitterSize[j] * much;
      quake4fx_out( axis, v, w );
      for ( j = 0; j < 3; j++ )
         nodes[i][j] = from[j] + way[j] * part + w[j];
      if ( i > 0 )
         quake4fx_ribbon( c, nodes[i - 1], nodes[i], width, width, (float)( i - 1 ) / QUAKE4FX_NODES, part, 0,
               color, color );
   }
   for ( f = 0; f < s->fork; f++ )
   {
      float at[3], next[3], off[3];
      int   node = 1 + (int)( quake4fx_random( &state ) * ( QUAKE4FX_NODES - 2 ) );

      memcpy( at, nodes[node], sizeof( at ) );
      off[0] = 0.0f;
      off[1] = ( quake4fx_random( &state ) * 2.0f - 1.0f ) * s->jitterSize[1];
      off[2] = ( quake4fx_random( &state ) * 2.0f - 1.0f ) * s->jitterSize[2];
      for ( i = 0; i < QUAKE4FX_NODES / 2; i++ )
      {
         for ( j = 0; j < 3; j++ )
            v[j] = off[j] + ( quake4fx_random( &state ) * 2.0f - 1.0f ) * s->jitterSize[j] * 0.5f;
         quake4fx_out( axis, v, w );
         for ( j = 0; j < 3; j++ )
            next[j] = at[j] + way[j] / QUAKE4FX_NODES + w[j];
         quake4fx_ribbon( c, at, next, width * 0.5f, width * 0.5f, 0.5f + (float)i / QUAKE4FX_NODES,
               0.5f + (float)( i + 1 ) / QUAKE4FX_NODES, 0, color, color );
         memcpy( at, next, sizeof( at ) );
      }
   }
}

static void quake4fx_draw_one( quake4fx_canvas_t *c, const quake4fx_one_t *one, float age )
{
   const quake4fx_segment_t *s    = one->segment;
   const quake4fx_view_t    *view = c->view;
   unsigned char             color[4];
   float                     p[3], size[3], turns[3], v[3], w[3];
   int                       i;

   if ( age < 0.0f || age > one->life || age >= one->gone )
   {
      c->linked = 0;
      return;
   }
   quake4fx_color( c, one, age, color );
   if ( !( color[0] | color[1] | color[2] ) && c->add )
      return;
   if ( color[3] == 0 )
      return;
   quake4fx_value( view, one, QUAKE4FX_SIZE, age, size );
   quake4fx_position( view, one, age, p );

   if ( c->trail )
   {
      const float   time  = s->trailTime[1] > age ? age : s->trailTime[1];
      const int     parts = (int)s->trailCount[1];
      unsigned char next[4];
      float         q[3];

      for ( i = 0; i < parts && time > 0.001f; i++ )
      {
         const float along = (float)( i + 1 ) / (float)parts;
         int         j;

         quake4fx_position( view, one, age - time * along, q );
         for ( j = 0; j < 4; j++ )
            next[j] = color[j];
         quake4fx_ribbon( c, p, q, size[0], size[0], (float)i / (float)parts, along, 1, color, next );
         memcpy( p, q, sizeof( p ) );
      }
      return;
   }

   switch ( s->particle )
   {
      case QUAKE4FX_SPRITE:
      {
         float sine, cosine;

         quake4fx_value( view, one, QUAKE4FX_ROTATE, age < one->rest ? age : one->rest, turns );
         sine   = (float)sin( turns[0] * QUAKE4FX_TURN );
         cosine = (float)cos( turns[0] * QUAKE4FX_TURN );
         for ( i = 0; i < 3; i++ )
         {
            v[i] = ( view->left[i] * cosine + view->up[i] * sine ) * size[0];
            w[i] = ( view->up[i] * cosine - view->left[i] * sine ) * size[1];
         }
         quake4fx_quad( c, p, v, w, color );
         break;
      }
      case QUAKE4FX_ORIENTED:
      {
         float axis[9], left[3], up[3];

         quake4fx_value( view, one, QUAKE4FX_ROTATE, age < one->rest ? age : one->rest, turns );
         if ( s->from[QUAKE4FX_ROTATE].dims == 1 )
         {
            turns[2] = turns[0];
            turns[0] = turns[1] = 0.0f;
         }
         quake4fx_turned( turns, axis );
         quake4fx_out( one->frame, axis + 3, v );
         quake4fx_way( one, v, left );
         quake4fx_out( one->frame, axis + 6, v );
         quake4fx_way( one, v, up );
         for ( i = 0; i < 3; i++ )
         {
            left[i] *= -size[0];
            up[i]   *= size[1];
         }
         quake4fx_quad( c, p, left, up, color );
         break;
      }
      case QUAKE4FX_LINE_PARTICLE:
      case QUAKE4FX_ELECTRICITY:
      {
         float length[3], to[3], tiles;

         quake4fx_value( view, one, QUAKE4FX_LENGTH, age, length );
         if ( s->alongVelocity )
         {
            const float much = (float)sqrt( length[0] * length[0] + length[1] * length[1] + length[2] * length[2] );

            quake4fx_position( view, one, age + 0.01f, v );
            for ( i = 0; i < 3; i++ )
               w[i] = v[i] - p[i];
            quake4fx_normalize( w );
            for ( i = 0; i < 3; i++ )
               w[i] *= much;
         }
         else
         {
            if ( s->from[QUAKE4FX_LENGTH].flags & QUAKE4FX_TO_END )
               memcpy( v, length, sizeof( v ) );
            else
               quake4fx_out( one->frame, length, v );
            quake4fx_way( one, v, w );
         }
         if ( s->particle == QUAKE4FX_ELECTRICITY )
         {
            quake4fx_bolt( c, one, p, w, size[0], age, color );
            break;
         }
         for ( i = 0; i < 3; i++ )
            to[i] = p[i] + w[i];
         tiles = s->tiling > 0.0f ? quake4fx_normalize( w ) / s->tiling : 1.0f;
         quake4fx_ribbon( c, p, to, size[0], size[0], 0.0f, tiles, 0, color, color );
         break;
      }
      case QUAKE4FX_LINKED:
         if ( c->linked )
            quake4fx_ribbon( c, c->previous, p, size[0], size[0], (float)( c->linked - 1 ), (float)c->linked, 0,
                  color, color );
         memcpy( c->previous, p, sizeof( p ) );
         c->linked++;
         break;
      case QUAKE4FX_MODEL:
         if ( c->solids && c->numQuads < c->maxQuads )
         {
            quake4fx_solid_t *solid = &c->solids[c->numQuads++];
            float             axis[9];

            quake4fx_value( view, one, QUAKE4FX_ROTATE, age < one->rest ? age : one->rest, turns );
            quake4fx_turned( turns, axis );
            for ( i = 0; i < 3; i++ )
            {
               quake4fx_out( one->frame, axis + i * 3, v );
               quake4fx_way( one, v, solid->axis + i * 3 );
               solid->origin[i] = p[i];
               solid->size[i]   = size[i];
            }
            memcpy( solid->color, color, sizeof( color ) );
         }
         break;
      default:
         break;
   }
}

/* those a particle left behind it */
static void quake4fx_draw_left( quake4fx_canvas_t *c, const quake4fx_one_t *parent, float age )
{
   const quake4fx_segment_t *s    = c->draws;
   const float               rate = s->count[1];
   int                       i, last;

   if ( rate <= 0.0f || age < 0.0f )
      return;
   i    = (int)ceil( ( age - s->life[1] ) * rate );
   last = (int)floor( ( age < parent->life ? age : parent->life ) * rate );
   if ( parent->gone * rate < (float)last )
      last = (int)( parent->gone * rate );
   if ( i < 0 )
      i = 0;
   if ( last - i > QUAKE4FX_TRAIL_CAP )
      i = last - QUAKE4FX_TRAIL_CAP;
   for ( ; i <= last; i++ )
   {
      const float    left = (float)i / rate;
      quake4fx_one_t one;
      float          p[3];
      int            j;

      quake4fx_make( c->view, s, quake4fx_mix( parent->seed, 1000u + (unsigned)i ), 0.0f,
            parent->born + left, &one );
      quake4fx_position( c->view, parent, left, p );
      /* where its parent was is in the effect's space already */
      one.moved = 0;
      for ( j = 0; j < 3; j++ )
         one.position[j] += p[j];
      quake4fx_draw_one( c, &one, age - left );
   }
}

static float quake4fx_length_of( const quake4fx_domain_t *d, const float *end )
{
   float v[3];
   int   i;

   for ( i = 0; i < 3; i++ )
      v[i] = d->hi[i] - d->lo[i] + ( ( d->flags & QUAKE4FX_TO_END ) ? end[i] : 0.0f );
   return (float)sqrt( v[0] * v[0] + v[1] * v[1] + v[2] * v[2] );
}

/* each particle of a segment that is there, or was not long ago */
static void quake4fx_each( quake4fx_canvas_t *c, int segment, float after )
{
   const quake4fx_view_t    *view = c->view;
   const quake4fx_def_t     *def  = view->def;
   const quake4fx_segment_t *s    = &def->segments[segment];
   const float               most = s->life[1] + after;
   int                       cycle = 0, last = 0;

   if ( s->constant && view->loop )
   {
      if ( view->stopped >= 0.0f && view->age >= view->stopped )
         return;
   }
   else if ( view->loop )
   {
      last  = (int)( view->age / def->period );
      cycle = (int)( ( view->age - ( s->start[1] + s->duration[1] + most ) ) / def->period );
      if ( cycle < 0 )
         cycle = 0;
   }
   for ( ; cycle <= last; cycle++ )
   {
      unsigned state = quake4fx_mix( quake4fx_mix( view->seed, (unsigned)segment ), (unsigned)cycle );
      const unsigned seed  = state;
      const float    start = (float)cycle * def->period + quake4fx_between( &state, s->start );
      float          count = quake4fx_between( &state, s->count );
      const float    lasts = quake4fx_between( &state, s->duration );
      int            i, total, stop;

      if ( view->age < start )
         continue;
      if ( c->numQuads >= c->maxQuads )
         break;
      if ( s->isDensity )
      {
         count *= quake4fx_length_of( &s->position, view->end ) * ( 1.0f / 100.0f );
         if ( count > (float)( s->cap > 0 ? s->cap : 512 ) )
            count = (float)( s->cap > 0 ? s->cap : 512 );
      }
      if ( s->attenuates && s->attenuation[1] > 0.0f )
      {
         const float far1 = (float)sqrt( view->eye[0] * view->eye[0] + view->eye[1] * view->eye[1]
               + view->eye[2] * view->eye[2] );

         if ( far1 >= s->attenuation[1] )
            continue;
         if ( far1 > s->attenuation[0] )
            count *= ( s->attenuation[1] - far1 ) / ( s->attenuation[1] - s->attenuation[0] );
      }
      if ( s->kind == QUAKE4FX_EMITTER )
      {
         total = (int)( count * lasts + quake4fx_random( &state ) );
         i     = (int)( ( view->age - start - most ) * count );
      }
      else
      {
         total = (int)( count + quake4fx_random( &state ) );
         i     = 0;
      }
      if ( i < 0 )
         i = 0;
      c->linked = 0;
      /* what lives as good as for ever does not get to be more and more */
      stop = total - i > QUAKE4FX_MAX_QUADS * 4 ? i + QUAKE4FX_MAX_QUADS * 4 : total;
      for ( ; i < stop && c->numQuads < c->maxQuads; i++ )
      {
         const float    born = s->kind == QUAKE4FX_EMITTER ? start + (float)i / count : start;
         quake4fx_one_t one;
         float          age = view->age - born;

         if ( age < 0.0f )
            break;
         if ( view->stopped >= 0.0f && born > view->stopped )
            break;
         if ( age > most && !( s->constant && view->loop ) )
            continue;
         quake4fx_make( view, s, quake4fx_mix( seed, 16u + (unsigned)i ),
               total > 1 ? (float)i / (float)( total - 1 ) : 0.0f, born, &one );
         if ( s->constant && view->loop )
            age = (float)fmod( age, one.life );
         if ( c->landed )
         {
            if ( one.gone <= one.life && born + one.gone > c->before && born + one.gone <= view->age )
               quake4fx_position( view, &one, one.gone, c->landed + 3 * c->numQuads++ );
         }
         else if ( c->draws != s )
            quake4fx_draw_left( c, &one, age );
         else
            quake4fx_draw_one( c, &one, age );
      }
   }
}

int quake4fx_draw( const quake4fx_view_t *view, int segment, int trail, int add,
      quake4fx_vertex_t *verts, int maxQuads )
{
   const quake4fx_segment_t *s = &view->def->segments[segment];
   quake4fx_canvas_t         c;
   int                       i;

   c.view     = view;
   c.draws    = s;
   c.verts    = verts;
   c.numQuads = 0;
   c.maxQuads = maxQuads;
   c.add      = add;
   c.trail    = trail;
   c.linked   = 0;
   c.solids   = NULL;
   c.landed   = NULL;
   c.before   = 0.0f;
   if ( s->kind == QUAKE4FX_TRAIL )
   {
      for ( i = 0; i < view->def->numSegments; i++ )
      {
         if ( view->def->segments[i].trailOf == segment )
            quake4fx_each( &c, i, s->life[1] );
      }
   }
   else if ( s->kind == QUAKE4FX_SPAWNER || s->kind == QUAKE4FX_EMITTER )
      quake4fx_each( &c, segment, 0.0f );
   return c.numQuads;
}

int quake4fx_solids( const quake4fx_view_t *view, int segment, int add, quake4fx_solid_t *solids, int most )
{
   const quake4fx_segment_t *s = &view->def->segments[segment];
   quake4fx_canvas_t         c;

   if ( s->particle != QUAKE4FX_MODEL || ( s->kind != QUAKE4FX_SPAWNER && s->kind != QUAKE4FX_EMITTER ) )
      return 0;
   memset( &c, 0, sizeof( c ) );
   c.view     = view;
   c.draws    = s;
   c.maxQuads = most;
   c.add      = add;
   c.solids   = solids;
   quake4fx_each( &c, segment, 0.0f );
   return c.numQuads;
}

/* -------------------------------------------- where it lands, what it throws */

int quake4fx_landed( const quake4fx_view_t *view, int segment, float before, float now,
      float *places, int most )
{
   const quake4fx_segment_t *s    = &view->def->segments[segment];
   quake4fx_view_t           then = *view;
   quake4fx_canvas_t         c;

   if ( s->lands != 1 || ( s->kind != QUAKE4FX_SPAWNER && s->kind != QUAKE4FX_EMITTER ) )
      return 0;
   then.age = now;
   memset( &c, 0, sizeof( c ) );
   c.view     = &then;
   c.draws    = s;
   c.maxQuads = most;
   c.landed   = places;
   c.before   = before;
   quake4fx_each( &c, segment, 0.05f );
   return c.numQuads;
}

int quake4fx_throws( const quake4fx_view_t *view, int segment, float before, float now,
      quake4fx_thrown_t *thrown, int most )
{
   const quake4fx_def_t     *def = view->def;
   const quake4fx_segment_t *s   = &def->segments[segment];
   int                       cycle, last, i, j, num = 0;

   if ( s->particle != QUAKE4FX_DEBRIS || ( s->kind != QUAKE4FX_SPAWNER && s->kind != QUAKE4FX_EMITTER ) || now < 0.0f )
      return 0;
   last  = view->loop && def->period > 0.0f ? (int)( now / def->period ) : 0;
   cycle = view->loop && last > 0 ? last - 1 : 0;
   for ( ; cycle <= last; cycle++ )
   {
      unsigned       state = quake4fx_mix( quake4fx_mix( view->seed, (unsigned)segment ), (unsigned)cycle );
      const unsigned seed  = state;
      const float    start = (float)cycle * def->period + quake4fx_between( &state, s->start );
      const float    count = quake4fx_between( &state, s->count );
      const float    lasts = quake4fx_between( &state, s->duration );
      const int      total = (int)( ( s->kind == QUAKE4FX_EMITTER ? count * lasts : count ) + quake4fx_random( &state ) );

      for ( i = 0; i < total && num < most; i++ )
      {
         const float        born = s->kind == QUAKE4FX_EMITTER ? start + (float)i / count : start;
         quake4fx_thrown_t *out  = &thrown[num];
         quake4fx_one_t     one;

         if ( born <= before )
            continue;
         if ( born > now )
            break;
         quake4fx_make( view, s, quake4fx_mix( seed, 16u + (unsigned)i ),
               total > 1 ? (float)i / (float)( total - 1 ) : 0.0f, born, &one );
         out->born    = born;
         out->life    = one.life;
         out->gravity = one.gravity;
         for ( j = 0; j < 3; j++ )
         {
            out->origin[j]   = one.position[j];
            out->velocity[j] = one.velocity[j];
            out->spin[j]     = s->envelope[QUAKE4FX_ROTATE].used && one.life > 0.0f
               ? ( one.to[QUAKE4FX_ROTATE][j] - one.from[QUAKE4FX_ROTATE][j] ) / one.life : 0.0f;
         }
         num++;
      }
   }
   return num;
}

/* ------------------------------------------------------------ the rest */

int quake4fx_state( const quake4fx_view_t *view, int segment, quake4fx_state_t *state )
{
   const quake4fx_segment_t *s     = &view->def->segments[segment];
   const int                 cycle = view->loop && !s->constant ? (int)( view->age / view->def->period ) : 0;
   unsigned                  seed  = quake4fx_mix( quake4fx_mix( view->seed, (unsigned)segment ), (unsigned)cycle );
   quake4fx_one_t            one;
   float                     start, age, fade[3], turns[3];
   int                       i;

   start = (float)cycle * view->def->period + quake4fx_between( &seed, s->start );
   age   = view->age - start;
   if ( age < 0.0f )
      return 0;
   if ( view->stopped >= 0.0f && ( start > view->stopped || s->constant ) )
      return 0;
   quake4fx_make( view, s, quake4fx_mix( seed, 16u ), 0.0f, start, &one );
   if ( s->constant && view->loop )
      age = (float)fmod( age, one.life );
   if ( age > one.life )
      return 0;
   quake4fx_position( view, &one, age, state->origin );
   quake4fx_value( view, &one, QUAKE4FX_SIZE, age, state->size );
   quake4fx_value( view, &one, QUAKE4FX_TINT, age, state->tint );
   quake4fx_value( view, &one, QUAKE4FX_FADE, age, fade );
   quake4fx_value( view, &one, QUAKE4FX_ROTATE, age, turns );
   state->rotate = turns[0];
   for ( i = 0; i < 3; i++ )
   {
      state->tint[i] *= fade[0] * view->color[i] * view->color[3];
      if ( state->tint[i] < 0.0f )
         state->tint[i] = 0.0f;
   }
   return 1;
}

float quake4fx_depth( const quake4fx_segment_t *segment )
{
   const quake4fx_domain_t *from = &segment->from[QUAKE4FX_SIZE];
   const quake4fx_domain_t *to   = &segment->to[QUAKE4FX_SIZE];
   float                    most = 0.0f;
   int                      i;

   if ( segment->particle != QUAKE4FX_SPRITE )
      return -1.0f;
   for ( i = 0; i < 2; i++ )
   {
      const float first = from->hi[i] > from->lo[i] ? from->hi[i] : from->lo[i];
      float       last  = first;

      if ( segment->envelope[QUAKE4FX_SIZE].used && to->shape != QUAKE4FX_NONE )
      {
         last = to->hi[i] > to->lo[i] ? to->hi[i] : to->lo[i];
         if ( to->flags & QUAKE4FX_RELATIVE )
            last += first;
      }
      if ( first > most )
         most = first;
      if ( last > most )
         most = last;
   }
   most *= 0.8f;
   if ( most < 0.8f )
      return 0.0f;
   /* it is seen that far through a wall, so not all of a big cloud's */
   return most < QUAKE4FX_DEPTH ? most : QUAKE4FX_DEPTH;
}

float quake4fx_begins( const quake4fx_def_t *def, unsigned seed, int loop, int segment,
      float before, float now )
{
   const quake4fx_segment_t *s     = &def->segments[segment];
   int                       cycle = loop && !s->constant && now > 0.0f ? (int)( now / def->period ) : 0;
   int                       tries;

   for ( tries = 0; tries < 2 && cycle >= 0; tries++, cycle-- )
   {
      unsigned    state = quake4fx_mix( quake4fx_mix( seed, (unsigned)segment ), (unsigned)cycle );
      const float at    = (float)cycle * def->period + quake4fx_between( &state, s->start );

      if ( at > before && at <= now )
         return at;
   }
   return -1.0f;
}
