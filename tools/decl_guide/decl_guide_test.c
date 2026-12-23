/* Material templates (neo/framework/decl_guide.c) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "framework/decl_guide.h"

static int failures;

static const char guides[] =
	"// a comment with guide wrong( A ) { } in it\n"
	"guide plain( TextureParm )\n{\n\tdiffusemap textures/TextureParm_d /* } */\n}\n"
	"guide two(A_parm, \"B_parm\")\r\n{\r\n\t{ map A_parm.tga }\r\n\trgb B_parm\r\n}\r\n"
	"inlineGuide burn( Image ) { { map Image if parm7 } }\n"
	"guide nested( Image ) { noShadows inlineGuide burn( Image ) }\n"
	"guide round( Image ) { inlineGuide round( Image ) }\n"
	"guide plain( TextureParm ) { map TextureParm }\n";

static void expect_text( const char *what, char *got, size_t length, const char *want )
{
	if ( want ? !got || length != strlen( want ) || memcmp( got, want, length ) : got != NULL ) {
		printf( "FAIL %s: '%.*s', not '%s'\n", what, got ? (int)length : 0, got ? got : "", want ? want : "(none)" );
		failures++;
	}
	free( got );
}

static void call( const char *text, const char *want, size_t wantUsed )
{
	size_t length = 0;
	size_t used = 0;
	char *got = decl_guide_call( text, strlen( text ), &used, &length );

	if ( used != wantUsed ) {
		printf( "FAIL %s: %lu of it used, not %lu\n", text, (unsigned long)used, (unsigned long)wantUsed );
		failures++;
	}
	expect_text( text, got, length, want );
}

static void fill( const char *text, const char *want )
{
	size_t length = 0;
	char *got = decl_guide_fill( text, strlen( text ), &length );

	expect_text( text, got, length, want );
}

int main( void )
{
	size_t i;
	const int count = decl_guide_add_file( guides, sizeof( guides ) - 1 );

	if ( count != 6 ) {
		printf( "FAIL: %d guides, not 6\n", count );
		failures++;
	}
	/* the later of two counts, and a parameter is replaced inside a word */
	call( "plain( \"rock/a\" ) rest", "{ map rock/a }", 17 );
	call( "PLAIN(x)", "{ map x }", 8 );
	call( "two( wall, sinTable[ time * 2 ] )", "{\r\n\t{ map wall.tga }\r\n\trgb sinTable[ time * 2 ]\r\n}", 33 );
	call( "two( wall, f( 1, 2 ) )", "{\r\n\t{ map wall.tga }\r\n\trgb f( 1, 2 )\r\n}", 22 );
	call( "nested( x )", "{ noShadows  { map x if parm7 }  }", 11 );
	call( "two( wall ) x", NULL, 11 );
	call( "unknown( a, b ) x", NULL, 15 );
	call( "plain", NULL, 5 );
	call( "plain( a", NULL, 5 );
	fill( "{ map a }", NULL );
	fill( "{ map a inlineGuide burn( b ) twoSided }", "{ map a  { map b if parm7 }  twoSided }" );
	fill( "{ inlineGuide unknown( b ) twoSided }", "{  twoSided }" );
	fill( "{ // inlineGuide burn( b )\n}", NULL );
	fill( "{ inlineGuide round( a ) }", "{                  }" );
	fill( "{ inlineGuide", "{ " );

	/* cut short anywhere */
	for ( i = 0; i < sizeof( guides ); i++ ) {
		char *part = (char *)malloc( i + 1 );
		size_t used, length;
		memcpy( part, guides, i );
		part[i] = '\0';
		decl_guide_free_all();
		decl_guide_add_file( part, i );
		free( decl_guide_fill( part, i, &length ) );
		free( decl_guide_call( part, i, &used, &length ) );
		free( part );
	}
	decl_guide_free_all();
	if ( !failures ) {
		printf( "decl_guide: ok\n" );
	}
	return failures != 0;
}
