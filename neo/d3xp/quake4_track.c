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
#include <string.h>

#include "quake4_track.h"

static float quake4_track_clamp( float x, float least, float most ) {
	return x < least ? least : ( x > most ? most : x );
}

static float quake4_track_unit( float v[3] ) {
	const float length = (float)sqrt( v[0] * v[0] + v[1] * v[1] + v[2] * v[2] );
	int i;

	if ( length > 0.0f ) {
		for ( i = 0; i < 3; i++ ) {
			v[i] /= length;
		}
	}
	return length;
}

/*
================
Where
================
*/
float quake4_track_measure( quake4_track_point_t *points, int num ) {
	int i, j;

	for ( i = 0; i < num; i++ ) {
		const quake4_track_point_t *a = &points[i > 0 ? i - 1 : i];
		const quake4_track_point_t *b = &points[i < num - 1 ? i + 1 : i];
		float before[3], after[3], most, least;

		for ( j = 0; j < 3; j++ ) {
			before[j] = points[i].point_pos[j] - a->point_pos[j];
			after[j] = b->point_pos[j] - points[i].point_pos[j];
		}
		most = quake4_track_unit( before );
		least = quake4_track_unit( after );
		/* that of a circle through the three */
		for ( j = 0; j < 3; j++ ) {
			points[i].point_dir[j] = i == 0 ? after[j] : ( i == num - 1 ? before[j]
				: before[j] * least + after[j] * most );
		}
		if ( quake4_track_unit( points[i].point_dir ) <= 0.0f ) {
			points[i].point_dir[0] = 1.0f;
		}
	}
	for ( i = 0; i < num; i++ ) {
		float step[3], length, bend = 0.0f;

		if ( i == 0 ) {
			points[i].point_at = 0.0f;
			continue;
		}
		for ( j = 0; j < 3; j++ ) {
			const float turn = points[i].point_dir[j] - points[i - 1].point_dir[j];
			step[j] = points[i].point_pos[j] - points[i - 1].point_pos[j];
			bend += turn * turn;
		}
		/* an arc is longer than what goes straight across */
		length = quake4_track_unit( step ) * ( 1.0f + quake4_track_clamp( bend, 0.0f, 1.0f ) / 24.0f );
		points[i].point_at = points[i - 1].point_at + length;
	}
	return num > 0 ? points[num - 1].point_at : 0.0f;
}

void quake4_track_at( const quake4_track_point_t *points, int num, float at, float pos[3], float dir[3] ) {
	int low = 0, high = num - 1, i;
	const quake4_track_point_t *a, *b;
	float length, x, x2, x3;

	if ( num < 1 ) {
		memset( pos, 0, 3 * sizeof( pos[0] ) );
		memset( dir, 0, 3 * sizeof( dir[0] ) );
		return;
	}
	at = quake4_track_clamp( at, 0.0f, points[num - 1].point_at );
	while ( high - low > 1 ) {
		const int middle = ( low + high ) / 2;
		if ( points[middle].point_at <= at ) {
			low = middle;
		} else {
			high = middle;
		}
	}
	a = &points[low];
	b = &points[high];
	length = b->point_at - a->point_at;
	x = length > 0.0f ? ( at - a->point_at ) / length : 0.0f;
	x2 = x * x;
	x3 = x2 * x;
	for ( i = 0; i < 3; i++ ) {
		const float way = b->point_pos[i] - a->point_pos[i];

		pos[i] = a->point_pos[i] + ( 3.0f * x2 - 2.0f * x3 ) * way
			+ length * ( ( x3 - 2.0f * x2 + x ) * a->point_dir[i] + ( x3 - x2 ) * b->point_dir[i] );
		dir[i] = length > 0.0f ? 6.0f * ( x - x2 ) * way / length + ( 3.0f * x2 - 4.0f * x + 1.0f ) * a->point_dir[i]
			+ ( 3.0f * x2 - 2.0f * x ) * b->point_dir[i] : a->point_dir[i];
	}
	quake4_track_unit( dir );
}

/*
================
How fast
================
*/

/* how far it is until the speed it wants, and then on at that */
static float quake4_track_ease( float *speed, float want, float rate, float seconds ) {
	const float from = *speed;
	const float change = want - from;
	const float time = rate > 0.0f ? (float)fabs( change ) / rate : 0.0f;

	if ( time <= seconds ) {
		*speed = want;
		return ( from + want ) * 0.5f * time + want * ( seconds - time );
	}
	*speed = from + ( change > 0.0f ? rate : -rate ) * seconds;
	return ( from + *speed ) * 0.5f * seconds;
}

float quake4_track_step( float *speed, float want, float accel, float decel, float left, float seconds ) {
	float gone;

	if ( want < 0.0f ) {
		want = 0.0f;
	}
	if ( left >= 0.0f && decel > 0.0f && want > 0.0f ) {
		/* what it can have here and still stand at the end */
		const float brake = (float)sqrt( 2.0f * decel * left );
		float next = *speed;
		const float ahead = quake4_track_ease( &next, want, want > *speed ? accel : decel, seconds );

		if ( next > brake || ahead + next * next / ( 2.0f * decel ) > left ) {
			/* it is time to: v * v / 2 left takes it there, whatever the frames */
			const float rate = left > 0.0f ? *speed * *speed / ( 2.0f * left ) : 0.0f;

			if ( rate <= 0.0f || *speed <= rate * seconds ) {
				*speed = 0.0f;
				return left;
			}
			gone = ( *speed - 0.5f * rate * seconds ) * seconds;
			*speed -= rate * seconds;
			return gone < left ? gone : left;
		}
	}
	gone = quake4_track_ease( speed, want, want > *speed ? accel : decel, seconds );
	if ( left >= 0.0f && gone >= left ) {
		*speed = 0.0f;
		return left;
	}
	return gone;
}

float quake4_track_beside( float ahead, float other_speed, float most ) {
	return quake4_track_clamp( other_speed + ahead * 0.5f, 0.0f, most );
}

float quake4_track_behind( float distance, float other_speed, float want, float stand, float slow ) {
	float most;

	if ( distance >= slow || slow <= stand ) {
		return want;
	}
	most = other_speed * quake4_track_clamp( distance / stand, 0.0f, 1.0f )
		+ ( want > other_speed ? want - other_speed : 0.0f ) * quake4_track_clamp( ( distance - stand ) / ( slow - stand ), 0.0f, 1.0f );
	return most < want ? most : want;
}

/*
================
Where to
================
*/
static int quake4_track_same( const char *a, const char *b, int num ) {
	int i;

	for ( i = 0; i < num; i++ ) {
		const int x = a[i] >= 'A' && a[i] <= 'Z' ? a[i] + 'a' - 'A' : a[i];
		const int y = b[i] >= 'A' && b[i] <= 'Z' ? b[i] + 'a' - 'A' : b[i];
		if ( x != y ) {
			return 0;
		}
	}
	return 1;
}

int quake4_track_named( const char *name, const char *ideal ) {
	const char *end = strrchr( name, '_' );
	const int length = (int)strlen( ideal );
	const int num = end ? (int)( end - name ) : (int)strlen( name );

	if ( !length || num < length || !quake4_track_same( name + num - length, ideal, length ) ) {
		return 0;
	}
	return num == length || ( num >= length + 2 && quake4_track_same( name + num - length - 2, "to", 2 ) );
}

int quake4_track_next( const quake4_track_node_t *nodes, int num, int from ) {
	short queue[QUAKE4_TRACK_MOST], first[QUAKE4_TRACK_MOST];
	int head = 0, tail = 0, i;

	if ( from < 0 || from >= num || num > QUAKE4_TRACK_MOST ) {
		return -1;
	}
	for ( i = 0; i < num; i++ ) {
		first[i] = -1;
	}
	for ( i = 0; i < QUAKE4_TRACK_WAYS; i++ ) {
		const int way = nodes[from].node_way[i];
		if ( way >= 0 && way < num && nodes[way].node_open && first[way] < 0 ) {
			first[way] = (short)way;
			queue[tail++] = (short)way;
		}
	}
	while ( head < tail ) {
		const int at = queue[head++];

		if ( nodes[at].node_goal ) {
			return first[at];
		}
		for ( i = 0; i < QUAKE4_TRACK_WAYS; i++ ) {
			const int way = nodes[at].node_way[i];
			if ( way >= 0 && way < num && nodes[way].node_open && first[way] < 0 ) {
				first[way] = first[at];
				queue[tail++] = (short)way;
			}
		}
	}
	return tail ? queue[0] : -1;
}
