/*
   FS_SplitPath takes a path apart into its directory and its last component
   into the caller's buffer, standing in for the two idStr the probe path
   used to build for every lookup.  It has to split exactly the way
   idStr::StripFilename + StripTrailing and idStr::StripPath did, so this
   runs both over the same paths and compares.
*/
#include "sys/platform.h"
#include "idlib/Str.h"
#include <stdio.h>
static const int MAX_OSPATH = (FILENAME_MAX < 32000) ? FILENAME_MAX : 32000;  /* framework/FileSystem.h */
#include <stdio.h>
#include <string.h>

#include "split.inc"

static int failures = 0;

static void check( const char *path ) {
	char dir[ MAX_OSPATH ];
	const char *name;

	// what the idStr pair produced
	idStr wantDir( path );
	wantDir.StripFilename();
	wantDir.StripTrailing( PATHSEPERATOR_CHAR );
	idStr wantName( path );
	wantName.StripPath();

	name = FS_SplitPath( path, dir, sizeof( dir ) );
	if ( !name ) {
		// only legitimate when the directory would not fit
		if ( wantDir.Length() < (int)sizeof( dir ) ) {
			printf( "FAIL  %-40s refused a split that fits\n", path );
			failures++;
		}
		return;
	}

	if ( wantDir.Cmp( dir ) || wantName.Cmp( name ) ) {
		printf( "FAIL  %-40s dir '%s' vs '%s'   name '%s' vs '%s'\n",
				path, dir, wantDir.c_str(), name, wantName.c_str() );
		failures++;
	}
}

int main( void ) {
	static const char *cases[] = {
		"base/textures/rock.tga",
		"/usr/share/doom3/base/pak000.pk4",
		"rock.tga",
		"",
		"/",
		"//",
		"///",
		"a/",
		"a//",
		"a///b.tga",
		"/a",
		"./rock.tga",
		"../base/rock.tga",
		"base/",
		"base//",
		"base//rock.tga",
		"/a/b/c/d/e/f/g.tga",
		".",
		"..",
		"a.tga/",
		"dir with spaces/file name.tga",
		"UPPER/MiXeD.TGA",
		"base\\textures\\rock.tga",
		"base\\",
		"\\",
		"base/sub\\rock.tga",
	};
	int i;

	for ( i = 0; i < (int)(sizeof(cases)/sizeof(cases[0])); i++ ) {
		check( cases[i] );
	}

	// every prefix and suffix of a long path, to catch an off-by-one at a
	// separator wherever one can fall
	{
		const char *p = "/a/bb//ccc/dddd/e.tga";
		char buf[64];
		int n = (int)strlen( p );
		int s, e;
		for ( s = 0; s <= n; s++ ) {
			for ( e = s; e <= n; e++ ) {
				memcpy( buf, p + s, e - s );
				buf[e - s] = '\0';
				check( buf );
			}
		}
	}

	// a directory longer than the buffer: refused, not overrun
	{
		char big[ MAX_OSPATH * 2 ];
		char dir[ MAX_OSPATH ];
		const char *name;
		memset( big, 'x', sizeof( big ) - 12 );
		memcpy( big + sizeof( big ) - 12, "/leaf.tga", 10 );
		big[ sizeof( big ) - 2 ] = '\0';
		name = FS_SplitPath( big, dir, sizeof( dir ) );
		if ( name != NULL ) {
			printf( "FAIL  oversized directory was not refused\n" );
			failures++;
		} else {
			printf( "ok    oversized directory refused\n" );
		}
	}

	printf( "%s\n", failures ? "FAILED" : "splits agree with the idStr pair" );
	return failures ? 1 : 0;
}
