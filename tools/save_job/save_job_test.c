/* See the Makefile. save_job_test <folder> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <encodings/crc32.h>

#include "framework/save_job.h"

static int failures;

static void check( int ok, const char *what )
{
	if ( !ok ) {
		printf( "FAILED: %s\n", what );
		failures++;
	}
}

static RFILE *open_write( const char *path )
{
	return filestream_open( path, RETRO_VFS_FILE_ACCESS_WRITE, RETRO_VFS_FILE_ACCESS_HINT_NONE );
}

static int run( savejob_t *job, const char *save, const char *text, const void *data, size_t size )
{
	memset( job, 0, sizeof( *job ) );
	job->save_file = open_write( save );
	job->save_text_file = open_write( text );
	if ( !job->save_file || !job->save_text_file ) {
		if ( job->save_file ) {
			filestream_close( job->save_file );
		}
		if ( job->save_text_file ) {
			filestream_close( job->save_text_file );
		}
		return 0;
	}
	job->save_data = data;
	job->save_size = size;
	strcpy( job->save_text, "\"name\"\n\"map\"\n\"\"\n60\n" );
	savejob_run( &job->work, 1 );
	check( !job->save_file && !job->save_text_file, "the handles are given up" );
	return 1;
}

int main( int argc, char **argv )
{
	static const size_t sizes[] = { 1, 4096, 1024 * 1024, 1024 * 1024 + 1, 5 * 1024 * 1024 + 77 };
	static savejob_t job;
	char save[512], text[512], want[256], sum[32];
	const char *dir = argc > 1 ? argv[1] : ".";
	size_t most = sizes[4], i;
	unsigned char *data = (unsigned char *)malloc( most );

	if ( !data ) {
		return 1;
	}
	for ( i = 0; i < most; i++ ) {
		data[i] = (unsigned char)( ( i * 2654435761u ) >> 13 );
	}
	sprintf( save, "%.400s/t.save", dir );
	sprintf( text, "%.400s/t.txt", dir );

	for ( i = 0; i < sizeof( sizes ) / sizeof( sizes[0] ); i++ ) {
		void *back = NULL;
		int64_t len = 0;

		check( run( &job, save, text, data, sizes[i] ), "opens" );
		check( job.save_ok, "says it is written" );
		check( filestream_read_file( save, &back, &len ) && len == (int64_t)sizes[i]
				&& !memcmp( back, data, sizes[i] ), "the save is what was in memory" );
		free( back );
		back = NULL;
		savejob_sum( sum, sizes[i], (unsigned)encoding_crc32( 0, data, sizes[i] ) );
		sprintf( want, "\"name\"\n\"map\"\n\"\"\n60\n\"%s\"\n", sum );
		check( filestream_read_file( text, &back, &len ) && len == (int64_t)strlen( want )
				&& !memcmp( back, want, strlen( want ) ), "the lines beside it end in its sum" );
		free( back );
	}

	/* a disk that is full, where there is one to be had */
	if ( run( &job, "/dev/full", text, data, most ) ) {
		check( !job.save_ok, "a save that does not fit is told" );
	}
	free( data );
	printf( failures ? "save_job: %d failures\n" : "save_job: ok\n", failures );
	return failures != 0;
}
