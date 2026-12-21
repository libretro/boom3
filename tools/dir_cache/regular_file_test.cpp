/*
   FS_IsRegularFile decides whether a path a searchpath probe resolved to is
   something the engine may open.  It stands in for the stat guard the probe
   path used to make inline, so it has to answer the same way that guard did
   for every kind of thing a directory can hold - and in particular it must
   keep saying no to a directory, which is the case the guard existed for.
*/
#include "sys/platform.h"
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "regular_file.inc"

static int failures = 0;

static void expect( const char *what, const char *path, bool got, bool want ) {
	if ( got != want ) {
		printf( "FAIL %-22s %-28s got %s want %s\n", what, path, got ? "regular" : "not-regular", want ? "regular" : "not-regular" );
		failures++;
	} else {
		printf( "ok   %-22s %-28s %s\n", what, path, got ? "regular" : "not-regular" );
	}
}

int main( void ) {
	char dir[] = "/tmp/boom3_fsregular_XXXXXX";
	char path[512];
	FILE *f;

	if ( !mkdtemp( dir ) ) {
		printf( "mkdtemp failed\n" );
		return 1;
	}

	/* a regular file */
	snprintf( path, sizeof(path), "%s/plain.tga", dir );
	f = fopen( path, "wb" );
	if ( !f ) { printf( "cannot create %s\n", path ); return 1; }
	fputc( 'x', f );
	fclose( f );
	expect( "regular file", path, FS_IsRegularFile( path ), true );

	/* a directory: the case the guard exists for */
	snprintf( path, sizeof(path), "%s/subdir", dir );
	if ( mkdir( path, 0700 ) ) { printf( "cannot mkdir %s\n", path ); return 1; }
	expect( "directory", path, FS_IsRegularFile( path ), false );

	/* the temp directory itself */
	expect( "directory (root)", dir, FS_IsRegularFile( dir ), false );

	/* a symlink to a file follows through to the file */
	{
		char target[512];
		snprintf( target, sizeof(target), "%s/plain.tga", dir );
		snprintf( path, sizeof(path), "%s/link_to_file", dir );
		if ( symlink( target, path ) == 0 ) {
			expect( "symlink to file", path, FS_IsRegularFile( path ), true );
		} else {
			printf( "skip symlink to file (symlink unavailable)\n" );
		}
	}

	/* a symlink to a directory is still a directory */
	{
		char target[512];
		snprintf( target, sizeof(target), "%s/subdir", dir );
		snprintf( path, sizeof(path), "%s/link_to_dir", dir );
		if ( symlink( target, path ) == 0 ) {
			expect( "symlink to directory", path, FS_IsRegularFile( path ), false );
		} else {
			printf( "skip symlink to directory (symlink unavailable)\n" );
		}
	}

	/* a fifo: not regular, and the reason the check comes before the open */
	snprintf( path, sizeof(path), "%s/fifo", dir );
	if ( mkfifo( path, 0600 ) == 0 ) {
		expect( "fifo", path, FS_IsRegularFile( path ), false );
	} else {
		printf( "skip fifo (mkfifo unavailable)\n" );
	}

	/* nothing there at all: left for the open to report, as before */
	snprintf( path, sizeof(path), "%s/absent.tga", dir );
	expect( "missing", path, FS_IsRegularFile( path ), true );

	/* a broken symlink stats as missing, so the same answer */
	{
		snprintf( path, sizeof(path), "%s/dangling", dir );
		if ( symlink( "/nonexistent/boom3/target", path ) == 0 ) {
			expect( "dangling symlink", path, FS_IsRegularFile( path ), true );
		} else {
			printf( "skip dangling symlink\n" );
		}
	}

	/* tidy up */
	{
		char cmd[640];
		snprintf( cmd, sizeof(cmd), "rm -rf '%s'", dir );
		if ( system( cmd ) ) { /* best effort */ }
	}

	printf( "%s\n", failures ? "FAILED" : "all cases agree" );
	return failures ? 1 : 0;
}
