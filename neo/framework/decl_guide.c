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

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "framework/decl_guide.h"

#define GUIDE_MAX_PARMS		32
#define GUIDE_MAX_DEPTH		8		/* of guides in a guide's text */

typedef struct guide_span_s {
	const char	*text;
	size_t		length;
} guide_span_t;

typedef struct guide_s {
	struct guide_s	*next;
	guide_span_t	name;
	guide_span_t	body;		/* between the braces */
	guide_span_t	parms[GUIDE_MAX_PARMS];
	int				numParms;
} guide_t;

/* the text of a file, which its guides point into */
typedef struct guide_file_s {
	struct guide_file_s	*next;
	char				text[1];
} guide_file_t;

typedef struct guide_out_s {
	char	*text;
	size_t	length;
	size_t	size;
	int		failed;
} guide_out_t;

static guide_t		*guide_list;
static guide_file_t	*guide_files;

static int guide_punctuation( char c )
{
	return c == '(' || c == ')' || c == '{' || c == '}' || c == ',';
}

/* The next word from at on, past space and comments: a quoted string
 * without its quotes, one of the characters above, or anything up to space
 * or one of those. Where it ends, or 0 at the end of the text. */
static size_t guide_word( const char *text, size_t length, size_t at, guide_span_t *word )
{
	size_t start;

	for ( ; ; ) {
		while ( at < length && isspace( (unsigned char)text[at] ) ) {
			at++;
		}
		if ( at + 1 < length && text[at] == '/' && text[at + 1] == '/' ) {
			while ( at < length && text[at] != '\n' ) {
				at++;
			}
		} else if ( at + 1 < length && text[at] == '/' && text[at + 1] == '*' ) {
			at += 2;
			while ( at + 1 < length && ( text[at] != '*' || text[at + 1] != '/' ) ) {
				at++;
			}
			at += 2;
		} else {
			break;
		}
	}
	if ( at >= length ) {
		return 0;
	}
	start = at;
	if ( text[at] == '"' ) {
		start = ++at;
		while ( at < length && text[at] != '"' && text[at] != '\n' ) {
			at++;
		}
		word->text = text + start;
		word->length = at - start;
		return at < length && text[at] == '"' ? at + 1 : at;
	}
	if ( guide_punctuation( text[at] ) ) {
		at++;
	} else {
		while ( at < length && !isspace( (unsigned char)text[at] ) && !guide_punctuation( text[at] ) && text[at] != '"'
				&& ( text[at] != '/' || at + 1 >= length || ( text[at + 1] != '/' && text[at + 1] != '*' ) ) ) {
			at++;
		}
	}
	word->text = text + start;
	word->length = at - start;
	return at;
}

static int guide_is( const guide_span_t *word, const char *what )
{
	size_t i;

	for ( i = 0; i < word->length; i++ ) {
		if ( !what[i] || tolower( (unsigned char)word->text[i] ) != tolower( (unsigned char)what[i] ) ) {
			return 0;
		}
	}
	return !what[i];
}

static int guide_same( const guide_span_t *a, const guide_span_t *b )
{
	size_t i;

	if ( a->length != b->length ) {
		return 0;
	}
	for ( i = 0; i < a->length; i++ ) {
		if ( tolower( (unsigned char)a->text[i] ) != tolower( (unsigned char)b->text[i] ) ) {
			return 0;
		}
	}
	return 1;
}

/* "( a, b, c )" from at on. Each is what is between two commas, brackets
 * of its own included. Returns where the list ends, or 0. */
static size_t guide_list_parse( const char *text, size_t length, size_t at, guide_span_t *list, int *numList )
{
	guide_span_t word;
	const char *first = NULL;
	const char *last = NULL;
	int depth = 0;

	*numList = 0;
	at = guide_word( text, length, at, &word );
	if ( !at || !guide_is( &word, "(" ) ) {
		return 0;
	}
	while ( ( at = guide_word( text, length, at, &word ) ) != 0 ) {
		const int closed = !depth && guide_is( &word, ")" );

		if ( closed || ( !depth && guide_is( &word, "," ) ) ) {
			if ( first ) {
				if ( *numList == GUIDE_MAX_PARMS ) {
					return 0;
				}
				list[*numList].text = first;
				list[*numList].length = (size_t)( last - first );
				( *numList )++;
				first = NULL;
			}
			if ( closed ) {
				return at;
			}
			continue;
		}
		if ( guide_is( &word, "(" ) ) {
			depth++;
		} else if ( guide_is( &word, ")" ) ) {
			depth--;
		}
		if ( !first ) {
			first = word.text;
		}
		last = word.text + word.length;
	}
	return 0;
}

/* where the section that starts with the '{' before at ends, past its '}' */
static size_t guide_section_end( const char *text, size_t length, size_t at )
{
	guide_span_t word;
	int depth = 1;

	while ( depth && ( at = guide_word( text, length, at, &word ) ) != 0 ) {
		if ( guide_is( &word, "{" ) ) {
			depth++;
		} else if ( guide_is( &word, "}" ) ) {
			depth--;
		}
	}
	return at;
}

int decl_guide_add_file( const char *text, size_t length )
{
	guide_file_t *file = (guide_file_t *)malloc( sizeof( *file ) + length );
	guide_span_t word;
	size_t at = 0;
	int count = 0;

	if ( !file ) {
		return 0;
	}
	memcpy( file->text, text, length );
	file->text[length] = '\0';
	file->next = guide_files;
	guide_files = file;
	text = file->text;

	while ( ( at = guide_word( text, length, at, &word ) ) != 0 ) {
		guide_t *guide;
		size_t start;

		if ( !guide_is( &word, "guide" ) && !guide_is( &word, "inlineGuide" ) ) {
			continue;
		}
		guide = (guide_t *)malloc( sizeof( *guide ) );
		if ( !guide ) {
			break;
		}
		at = guide_word( text, length, at, &guide->name );
		if ( at ) {
			at = guide_list_parse( text, length, at, guide->parms, &guide->numParms );
		}
		if ( at ) {
			at = guide_word( text, length, at, &word );
		}
		if ( !at || !guide_is( &word, "{" ) ) {
			free( guide );
			break;
		}
		start = at;
		at = guide_section_end( text, length, at );
		if ( !at ) {
			free( guide );
			break;
		}
		guide->body.text = text + start;
		guide->body.length = at - 1 - start;
		guide->next = guide_list;		/* a later one of the same name counts */
		guide_list = guide;
		count++;
	}
	return count;
}

void decl_guide_free_all( void )
{
	while ( guide_list ) {
		guide_t *next = guide_list->next;
		free( guide_list );
		guide_list = next;
	}
	while ( guide_files ) {
		guide_file_t *next = guide_files->next;
		free( guide_files );
		guide_files = next;
	}
}

static void guide_put( guide_out_t *out, const char *text, size_t length )
{
	if ( out->failed ) {
		return;
	}
	if ( out->length + length + 1 > out->size ) {
		size_t size = ( out->length + length + 1 ) * 2;
		char *grown = (char *)realloc( out->text, size );
		if ( !grown ) {
			out->failed = 1;
			return;
		}
		out->text = grown;
		out->size = size;
	}
	memcpy( out->text + out->length, text, length );
	out->length += length;
	out->text[out->length] = '\0';
}

/* a guide's text with the arguments in the place of its parameters */
static void guide_put_body( guide_out_t *out, const guide_t *guide, const guide_span_t *args )
{
	const char *text = guide->body.text;
	const size_t length = guide->body.length;
	size_t from = 0;
	size_t at = 0;

	while ( at < length ) {
		int i;

		for ( i = 0; i < guide->numParms; i++ ) {
			const guide_span_t *parm = &guide->parms[i];
			if ( parm->length && parm->length <= length - at && !memcmp( text + at, parm->text, parm->length ) ) {
				break;
			}
		}
		if ( i == guide->numParms ) {
			at++;
			continue;
		}
		guide_put( out, text + from, at - from );
		guide_put( out, args[i].text, args[i].length );
		at += guide->parms[i].length;
		from = at;
	}
	guide_put( out, text + from, at - from );
}

/* the call at text, and its guide if the arguments fit one */
static const guide_t *guide_call_parse( const char *text, size_t length, size_t *used, guide_span_t *args )
{
	const guide_t *guide;
	guide_span_t name;
	size_t end;
	int numArgs;

	*used = guide_word( text, length, 0, &name );
	if ( !*used ) {
		*used = length;
		return NULL;
	}
	end = guide_list_parse( text, length, *used, args, &numArgs );
	if ( !end ) {
		return NULL;
	}
	*used = end;
	for ( guide = guide_list; guide; guide = guide->next ) {
		if ( guide->numParms == numArgs && guide_same( &guide->name, &name ) ) {
			return guide;
		}
	}
	return NULL;
}

static int guide_fill( guide_out_t *out, const char *text, size_t length, int depth )
{
	guide_span_t args[GUIDE_MAX_PARMS];
	guide_span_t word;
	size_t from = 0;
	size_t at = 0;
	int filled = 0;

	while ( ( at = guide_word( text, length, at, &word ) ) != 0 ) {
		const guide_t *guide;
		size_t used;

		if ( !guide_is( &word, "inlineGuide" ) ) {
			continue;
		}
		filled++;
		guide_put( out, text + from, (size_t)( word.text - text ) - from );
		guide = guide_call_parse( text + at, length - at, &used, args );
		at += used;
		from = at;
		if ( guide && depth < GUIDE_MAX_DEPTH ) {
			guide_out_t body;

			memset( &body, 0, sizeof( body ) );
			guide_put_body( &body, guide, args );
			if ( body.text ) {
				guide_fill( out, body.text, body.length, depth + 1 );
			}
			out->failed |= body.failed;
			free( body.text );
		}
	}
	guide_put( out, text + from, length - from );
	return filled;
}

static char *guide_finish( guide_out_t *out, size_t *outLength )
{
	if ( out->failed ) {
		free( out->text );
		return NULL;
	}
	*outLength = out->length;
	return out->text;
}

char *decl_guide_fill( const char *text, size_t length, size_t *outLength )
{
	guide_out_t out;

	memset( &out, 0, sizeof( out ) );
	if ( !guide_fill( &out, text, length, 0 ) ) {
		free( out.text );
		return NULL;
	}
	return guide_finish( &out, outLength );
}

char *decl_guide_call( const char *text, size_t length, size_t *used, size_t *outLength )
{
	guide_span_t args[GUIDE_MAX_PARMS];
	const guide_t *guide = guide_call_parse( text, length, used, args );
	guide_out_t body;
	guide_out_t out;

	if ( !guide ) {
		return NULL;
	}
	memset( &body, 0, sizeof( body ) );
	memset( &out, 0, sizeof( out ) );
	guide_put( &body, "{", 1 );
	guide_put_body( &body, guide, args );
	guide_put( &body, "}", 1 );
	if ( body.text ) {
		guide_fill( &out, body.text, body.length, 0 );
	}
	out.failed |= body.failed;
	free( body.text );
	return guide_finish( &out, outLength );
}
