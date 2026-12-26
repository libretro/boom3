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

#include "sys/platform.h"
#include "renderer/tr_local.h"

#include "renderer/Image.h"
#include "renderer/image_job.h"
#include "renderer/quake4_dds.h"

/*

all uncompressed
uncompressed normal maps

downsample images

16 meg Dynamic cache

Anisotropic texturing

Trilinear on all
Trilinear on normal maps, bilinear on others
Bilinear on all


Manager

->List
->Print
->Reload( bool force )

Anywhere that an image name is used (diffusemaps, bumpmaps, specularmaps, lights, etc),
an imageProgram can be specified.

This allows load time operations, like heightmap-to-normalmap conversion and image
composition, to be automatically handled in a way that supports timestamped reloads.

*/

/*
=================
R_HeightmapToNormalMap

The temporary memory of these operations is malloc's: the threads of the
work pool do them too, which the heap is not for. Without memory an
operation is left out.

it is not possible to convert a heightmap into a normal map
properly without knowing the texture coordinate stretching.
We can assume constant and equal ST vectors for walls, but not for characters.
=================
*/
static void R_HeightmapToNormalMap( byte *data, int width, int height, float scale ) {
	int		i, j;
	byte	*depth;

	scale = scale / 256;

	// copy and convert to grey scale
	j = width * height;
	depth = (byte *)malloc( j );
	if ( !depth ) {
		return;
	}
	for ( i = 0 ; i < j ; i++ ) {
		depth[i] = ( data[i*4] + data[i*4+1] + data[i*4+2] ) / 3;
	}

	idVec3	dir, dir2;
	for ( i = 0 ; i < height ; i++ ) {
		for ( j = 0 ; j < width ; j++ ) {
			int		d1, d2, d3, d4;
			int		a1, a3, a4;

			// FIXME: look at five points?

			// look at three points to estimate the gradient
			a1 = d1 = depth[ ( i * width + j ) ];
			d2 = depth[ ( i * width + ( ( j + 1 ) & ( width - 1 ) ) ) ];
			a3 = d3 = depth[ ( ( ( i + 1 ) & ( height - 1 ) ) * width + j ) ];
			a4 = d4 = depth[ ( ( ( i + 1 ) & ( height - 1 ) ) * width + ( ( j + 1 ) & ( width - 1 ) ) ) ];

			d2 -= d1;
			d3 -= d1;

			dir[0] = -d2 * scale;
			dir[1] = -d3 * scale;
			dir[2] = 1;
			dir.NormalizeFast();

			a1 -= a3;
			a4 -= a3;

			dir2[0] = -a4 * scale;
			dir2[1] = a1 * scale;
			dir2[2] = 1;
			dir2.NormalizeFast();

			dir += dir2;
			dir.NormalizeFast();

			a1 = ( i * width + j ) * 4;
			data[ a1 + 0 ] = (byte)(dir[0] * 127 + 128);
			data[ a1 + 1 ] = (byte)(dir[1] * 127 + 128);
			data[ a1 + 2 ] = (byte)(dir[2] * 127 + 128);
			data[ a1 + 3 ] = 255;
		}
	}


	free( depth );
}


/*
=================
R_ImageScale
=================
*/
static void R_ImageScale( byte *data, int width, int height, const float scale[4] ) {
	int		i, j;
	int		c;

	c = width * height * 4;

	for ( i = 0 ; i < c ; i++ ) {
		j = (byte)(data[i] * scale[i&3]);
		if ( j < 0 ) {
			j = 0;
		} else if ( j > 255 ) {
			j = 255;
		}
		data[i] = j;
	}
}

/*
=================
R_InvertAlpha
=================
*/
static void R_InvertAlpha( byte *data, int width, int height ) {
	int		i;
	int		c;

	c = width * height* 4;

	for ( i = 0 ; i < c ; i+=4 ) {
		data[i+3] = 255 - data[i+3];
	}
}

/*
=================
R_InvertColor
=================
*/
static void R_InvertColor( byte *data, int width, int height ) {
	int		i;
	int		c;

	c = width * height* 4;

	for ( i = 0 ; i < c ; i+=4 ) {
		data[i+0] = 255 - data[i+0];
		data[i+1] = 255 - data[i+1];
		data[i+2] = 255 - data[i+2];
	}
}


/*
=================
R_MakeIntensity

copy red to green, blue, and alpha
=================
*/
static void R_MakeIntensity( byte *data, int width, int height ) {
	int		i;
	int		c;

	c = width * height * 4;

	for ( i = 0 ; i < c ; i+=4 ) {
		data[i+1] =
		data[i+2] =
		data[i+3] = data[i];
	}
}

/*
=================
R_MakeAlpha

average RGB into alpha, then set RGB to white
=================
*/
static void R_MakeAlpha( byte *data, int width, int height ) {
	int		i;
	int		c;

	c = width * height * 4;

	for ( i = 0 ; i < c ; i+=4 ) {
		data[i+3] = ( data[i+0] + data[i+1] + data[i+2] ) / 3;
		data[i+0] =
		data[i+1] =
		data[i+2] = 255;
	}
}


/*
===================
R_AddNormalMaps

===================
*/
static void R_AddNormalMaps( byte *data1, int width1, int height1, const byte *data2, int width2, int height2 ) {
	int		i, j;
	byte	*newMap;

	// resample pic2 to the same size as pic1
	if ( width2 != width1 || height2 != height1 ) {
		newMap = (byte *)malloc( width1 * height1 * 4 );
		if ( !newMap ) {
			return;
		}
		R_Dropsample( newMap, data2, width2, height2, width1, height1 );
		data2 = newMap;
	} else {
		newMap = NULL;
	}

	// add the normal change from the second and renormalize
	for ( i = 0 ; i < height1 ; i++ ) {
		for ( j = 0 ; j < width1 ; j++ ) {
			byte	*d1;
			const byte *d2;
			idVec3	n;
			float   len;

			d1 = data1 + ( i * width1 + j ) * 4;
			d2 = data2 + ( i * width1 + j ) * 4;

			n[0] = ( d1[0] - 128 ) / 127.0;
			n[1] = ( d1[1] - 128 ) / 127.0;
			n[2] = ( d1[2] - 128 ) / 127.0;

			// There are some normal maps that blend to 0,0,0 at the edges
			// this screws up compression, so we try to correct that here by instead fading it to 0,0,1
			len = n.LengthFast();
			if ( len < 1.0f ) {
				n[2] = idMath::Sqrt(1.0 - (n[0]*n[0]) - (n[1]*n[1]));
			}

			n[0] += ( d2[0] - 128 ) / 127.0;
			n[1] += ( d2[1] - 128 ) / 127.0;
			n.Normalize();

			d1[0] = (byte)(n[0] * 127 + 128);
			d1[1] = (byte)(n[1] * 127 + 128);
			d1[2] = (byte)(n[2] * 127 + 128);
			d1[3] = 255;
		}
	}

	if ( newMap ) {
		free( newMap );
	}
}

/*
================
R_SmoothNormalMap
================
*/
static void R_SmoothNormalMap( byte *data, int width, int height ) {
	byte	*orig;
	int		i, j, k, l;
	idVec3	normal;
	byte	*out;
	static float	factors[3][3] = {
		{ 1, 1, 1 },
		{ 1, 1, 1 },
		{ 1, 1, 1 }
	};

	orig = (byte *)malloc( width * height * 4 );
	if ( !orig ) {
		return;
	}
	memcpy( orig, data, width * height * 4 );

	for ( i = 0 ; i < width ; i++ ) {
		for ( j = 0 ; j < height ; j++ ) {
			normal = vec3_origin;
			for ( k = -1 ; k < 2 ; k++ ) {
				for ( l = -1 ; l < 2 ; l++ ) {
					byte	*in;

					in = orig + ( ((j+l)&(height-1))*width + ((i+k)&(width-1)) ) * 4;

					// ignore 000 and -1 -1 -1
					if ( in[0] == 0 && in[1] == 0 && in[2] == 0 ) {
						continue;
					}
					if ( in[0] == 128 && in[1] == 128 && in[2] == 128 ) {
						continue;
					}

					normal[0] += factors[k+1][l+1] * ( in[0] - 128 );
					normal[1] += factors[k+1][l+1] * ( in[1] - 128 );
					normal[2] += factors[k+1][l+1] * ( in[2] - 128 );
				}
			}
			normal.Normalize();
			out = data + ( j * width + i ) * 4;
			out[0] = (byte)(128 + 127 * normal[0]);
			out[1] = (byte)(128 + 127 * normal[1]);
			out[2] = (byte)(128 + 127 * normal[2]);
		}
	}

	free( orig );
}


/*
===================
R_ImageAdd

===================
*/
static void R_ImageAdd( byte *data1, int width1, int height1, const byte *data2, int width2, int height2 ) {
	int		i, j;
	int		c;
	byte	*newMap;

	// resample pic2 to the same size as pic1
	if ( width2 != width1 || height2 != height1 ) {
		newMap = (byte *)malloc( width1 * height1 * 4 );
		if ( !newMap ) {
			return;
		}
		R_Dropsample( newMap, data2, width2, height2, width1, height1 );
		data2 = newMap;
	} else {
		newMap = NULL;
	}


	c = width1 * height1 * 4;

	for ( i = 0 ; i < c ; i++ ) {
		j = data1[i] + data2[i];
		if ( j > 255 ) {
			j = 255;
		}
		data1[i] = j;
	}

	if ( newMap ) {
		free( newMap );
	}
}


// we build a canonical token form of the image program here; the buffer is
// passed down through the (recursive) parse so no shared static state is
// touched - this keeps R_LoadImageProgram safe to run from a worker thread.

/*
===================
AppendToken
===================
*/
static void AppendToken( char *parseBuffer, idToken &token ) {
	// add a leading space if not at the beginning
	if ( parseBuffer[0] ) {
		idStr::Append( parseBuffer, MAX_IMAGE_NAME, " " );
	}
	idStr::Append( parseBuffer, MAX_IMAGE_NAME, token.c_str() );
}

/*
===================
MatchAndAppendToken
===================
*/
static void MatchAndAppendToken( idLexer &src, char *parseBuffer, const char *match ) {
	if ( !src.ExpectTokenString( match ) ) {
		return;
	}
	// a matched token won't need a leading space
	idStr::Append( parseBuffer, MAX_IMAGE_NAME, match );
}

/*
===================
imageProgram_t

What R_ParseImageProgram_r comes by, put down as a list of operations for
the work pool instead of done. ok goes when it cannot be.
===================
*/
typedef struct {
	imageop_t	*ops;
	int			num;
	int			bytes;		// of the files
	bool		bump;
	bool		ok;
} imageProgram_t;

static imageop_t *R_RecordOp( imageProgram_t *program, int type, float a = 0.0f, float b = 0.0f, float c = 0.0f, float d = 0.0f ) {
	if ( program->num == IMAGEJOB_MAX_OPS ) {
		program->ok = false;
		return NULL;
	}
	imageop_t *op = &program->ops[ program->num++ ];
	op->op = type;
	op->zip = NULL;
	op->index = 0;
	op->arg[0] = a;
	op->arg[1] = b;
	op->arg[2] = c;
	op->arg[3] = d;
	if ( type == IMAGEOP_HEIGHTMAP || type == IMAGEOP_ADDNORMALS || type == IMAGEOP_SMOOTHNORMALS ) {
		program->bump = true;
	}
	return op;
}

static void R_RecordLoad( imageProgram_t *program, const char *cname ) {
	// R_LoadImage's naming
	idStr name = cname;
	name.DefaultFileExtension( ".tga" );
	name.ToLower();

	int len = name.Length();
	struct rzip_s *pak;
	int index;
	if ( !program->ok || len < 5 || idStr::Icmp( name.c_str() + len - 4, ".tga" )
			|| fileSystem->LocatePakFile( name, &pak, &index ) != 1 ) {
		program->ok = false;
		return;
	}
	imageop_t *op = R_RecordOp( program, IMAGEOP_LOAD );
	if ( op ) {
		op->zip = pak;
		op->index = index;
		program->bytes += (int)rzip_entry_at( pak, index )->uncompressedSize;
	}
}

/*
===================
R_RunImageOp

imagejob_t's runOp, on whichever thread
===================
*/
static void R_RunImageOp( const imageop_t *op, byte *pic, int width, int height, const byte *pic2, int width2, int height2 ) {
	switch ( op->op ) {
	case IMAGEOP_HEIGHTMAP:
		R_HeightmapToNormalMap( pic, width, height, op->arg[0] );
		break;
	case IMAGEOP_ADDNORMALS:
		R_AddNormalMaps( pic, width, height, pic2, width2, height2 );
		break;
	case IMAGEOP_ADD:
		R_ImageAdd( pic, width, height, pic2, width2, height2 );
		break;
	case IMAGEOP_SMOOTHNORMALS:
		R_SmoothNormalMap( pic, width, height );
		break;
	case IMAGEOP_SCALE:
		R_ImageScale( pic, width, height, op->arg );
		break;
	case IMAGEOP_INVERTALPHA:
		R_InvertAlpha( pic, width, height );
		break;
	case IMAGEOP_INVERTCOLOR:
		R_InvertColor( pic, width, height );
		break;
	case IMAGEOP_MAKEINTENSITY:
		R_MakeIntensity( pic, width, height );
		break;
	case IMAGEOP_MAKEALPHA:
		R_MakeAlpha( pic, width, height );
		break;
	}
}

/*
===================
R_ParseImageProgram_r

If pic is NULL, the timestamps will be filled in, but no image will be generated
If both pic and timestamps are NULL, it will just advance past it, which can be
used to parse an image program from a text stream.
===================
*/
// set for the length of R_PrefetchImageProgram's parse: the leaf images
// are handed to R_PrefetchImage instead of being skipped
static bool prefetchingImageProgram = false;

static bool R_ParseImageProgram_r( idLexer &src, char *parseBuffer, byte **pic, int *width, int *height,
								  ID_TIME_T *timestamps, textureDepth_t *depth, imageProgram_t *program = NULL ) {
	idToken		token;
	float		scale;
	ID_TIME_T		timestamp;

	src.ReadToken( &token );
	AppendToken( parseBuffer, token );

	if ( !token.Icmp( "heightmap" ) ) {
		MatchAndAppendToken( src, parseBuffer, "(" );

		if ( !R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth, program ) ) {
			return false;
		}

		MatchAndAppendToken( src, parseBuffer, "," );

		src.ReadToken( &token );
		AppendToken( parseBuffer, token );
		scale = token.GetFloatValue();

		// process it
		if ( pic ) {
			R_HeightmapToNormalMap( *pic, *width, *height, scale );
			if ( depth ) {
				*depth = TD_BUMP;
			}
		} else if ( program ) {
			R_RecordOp( program, IMAGEOP_HEIGHTMAP, scale );
		}

		MatchAndAppendToken( src, parseBuffer, ")" );
		return true;
	}

	if ( !token.Icmp( "addnormals" ) ) {
		byte	*pic2 = NULL;
		int		width2, height2;

		MatchAndAppendToken( src, parseBuffer, "(" );

		if ( !R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth, program ) ) {
			return false;
		}

		MatchAndAppendToken( src, parseBuffer, "," );

		if ( !R_ParseImageProgram_r( src, parseBuffer, pic ? &pic2 : NULL, &width2, &height2, timestamps, depth, program ) ) {
			if ( pic ) {
				R_StaticFree( *pic );
				*pic = NULL;
			}
			return false;
		}

		// process it
		if ( pic ) {
			R_AddNormalMaps( *pic, *width, *height, pic2, width2, height2 );
			R_StaticFree( pic2 );
			if ( depth ) {
				*depth = TD_BUMP;
			}
		} else if ( program ) {
			R_RecordOp( program, IMAGEOP_ADDNORMALS );
		}

		MatchAndAppendToken( src, parseBuffer, ")" );
		return true;
	}

	// Quake 4's downsize( image, times ) is for memory's sake: all of it is kept
	if ( !token.Icmp( "downsize" ) ) {
		MatchAndAppendToken( src, parseBuffer, "(" );
		if ( !R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth, program ) ) {
			return false;
		}
		MatchAndAppendToken( src, parseBuffer, "," );
		src.ReadToken( &token );
		AppendToken( parseBuffer, token );
		MatchAndAppendToken( src, parseBuffer, ")" );
		return true;
	}

	if ( !token.Icmp( "smoothnormals" ) ) {
		MatchAndAppendToken( src, parseBuffer, "(" );

		if ( !R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth, program ) ) {
			return false;
		}

		if ( pic ) {
			R_SmoothNormalMap( *pic, *width, *height );
			if ( depth ) {
				*depth = TD_BUMP;
			}
		} else if ( program ) {
			R_RecordOp( program, IMAGEOP_SMOOTHNORMALS );
		}

		MatchAndAppendToken( src, parseBuffer, ")" );
		return true;
	}

	if ( !token.Icmp( "add" ) ) {
		byte	*pic2 = NULL;
		int		width2, height2;

		MatchAndAppendToken( src, parseBuffer, "(" );

		if ( !R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth, program ) ) {
			return false;
		}

		MatchAndAppendToken( src, parseBuffer, "," );

		if ( !R_ParseImageProgram_r( src, parseBuffer, pic ? &pic2 : NULL, &width2, &height2, timestamps, depth, program ) ) {
			if ( pic ) {
				R_StaticFree( *pic );
				*pic = NULL;
			}
			return false;
		}

		// process it
		if ( pic ) {
			R_ImageAdd( *pic, *width, *height, pic2, width2, height2 );
			R_StaticFree( pic2 );
		} else if ( program ) {
			R_RecordOp( program, IMAGEOP_ADD );
		}

		MatchAndAppendToken( src, parseBuffer, ")" );
		return true;
	}

	if ( !token.Icmp( "scale" ) ) {
		float	scale[4];
		int		i;

		MatchAndAppendToken( src, parseBuffer, "(" );

		R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth, program );

		for ( i = 0 ; i < 4 ; i++ ) {
			MatchAndAppendToken( src, parseBuffer, "," );
			src.ReadToken( &token );
			AppendToken( parseBuffer, token );
			scale[i] = token.GetFloatValue();
		}

		// process it
		if ( pic ) {
			R_ImageScale( *pic, *width, *height, scale );
		} else if ( program ) {
			R_RecordOp( program, IMAGEOP_SCALE, scale[0], scale[1], scale[2], scale[3] );
		}

		MatchAndAppendToken( src, parseBuffer, ")" );
		return true;
	}

	if ( !token.Icmp( "invertAlpha" ) ) {
		MatchAndAppendToken( src, parseBuffer, "(" );

		R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth, program );

		// process it
		if ( pic ) {
			R_InvertAlpha( *pic, *width, *height );
		} else if ( program ) {
			R_RecordOp( program, IMAGEOP_INVERTALPHA );
		}

		MatchAndAppendToken( src, parseBuffer, ")" );
		return true;
	}

	if ( !token.Icmp( "invertColor" ) ) {
		MatchAndAppendToken( src, parseBuffer, "(" );

		R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth, program );

		// process it
		if ( pic ) {
			R_InvertColor( *pic, *width, *height );
		} else if ( program ) {
			R_RecordOp( program, IMAGEOP_INVERTCOLOR );
		}

		MatchAndAppendToken( src, parseBuffer, ")" );
		return true;
	}

	if ( !token.Icmp( "makeIntensity" ) ) {
		MatchAndAppendToken( src, parseBuffer, "(" );

		R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth, program );

		// process it
		if ( pic ) {
			R_MakeIntensity( *pic, *width, *height );
		} else if ( program ) {
			R_RecordOp( program, IMAGEOP_MAKEINTENSITY );
		}

		MatchAndAppendToken( src, parseBuffer, ")" );
		return true;
	}

	if ( !token.Icmp( "makeAlpha" ) ) {
		MatchAndAppendToken( src, parseBuffer, "(" );

		R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth, program );

		// process it
		if ( pic ) {
			R_MakeAlpha( *pic, *width, *height );
		} else if ( program ) {
			R_RecordOp( program, IMAGEOP_MAKEALPHA );
		}

		MatchAndAppendToken( src, parseBuffer, ")" );
		return true;
	}

	// if we are just parsing instead of loading or checking,
	// don't do the R_LoadImage
	if ( !timestamps && !pic ) {
		if ( program ) {
			R_RecordLoad( program, token.c_str() );
		}
		if ( prefetchingImageProgram ) {
			R_PrefetchImage( token.c_str() );
		}
		return true;
	}

	// load it as an image
	R_LoadImage( token.c_str(), pic, width, height, &timestamp, true );

	if ( timestamp == FILE_NOT_FOUND_TIMESTAMP ) {
		return false;
	}

	// add this to the timestamp
	if ( timestamps ) {
		if ( timestamp > *timestamps ) {
			*timestamps = timestamp;
		}
	}

	return true;
}


/*
===================
R_PrefetchImageProgram

Asks the filesystem to start reading the image files this program will
load, without loading anything.
===================
*/
void R_PrefetchImageProgram( const char *name ) {
	idLexer src;
	char	parseBuffer[MAX_IMAGE_NAME];

	src.LoadMemory( name, strlen(name), name );
	src.SetFlags( LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS | LEXFL_ALLOWPATHNAMES );

	parseBuffer[0] = 0;
	prefetchingImageProgram = true;
	R_ParseImageProgram_r( src, parseBuffer, NULL, NULL, NULL, NULL, NULL );
	prefetchingImageProgram = false;

	src.FreeSource();
}

/*
===================
R_MakeImageJob

Makes the program a job for the work pool. False if it is not one that
can be; bytes gets the size of its files, bump whether what it gives is a
normal map.
===================
*/
bool R_MakeImageJob( const char *name, imagejob_t *job, int *bytes, bool *bump ) {
	idLexer src;
	char	parseBuffer[MAX_IMAGE_NAME];
	imageProgram_t program;

	program.ops = job->ops;
	program.num = 0;
	program.bytes = 0;
	program.bump = false;
	program.ok = true;

	src.LoadMemory( name, strlen(name), name );
	src.SetFlags( LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS | LEXFL_ALLOWPATHNAMES );

	parseBuffer[0] = 0;
	R_ParseImageProgram_r( src, parseBuffer, NULL, NULL, NULL, NULL, NULL, &program );
	src.FreeSource();

	job->work.run = imagejob_run;
	job->runOp = R_RunImageOp;
	job->numOps = program.num;
	job->ok = 0;
	job->pic = NULL;
	*bytes = program.bytes;
	*bump = program.bump;
	return program.ok && program.num > 0;
}

/*
===================
R_Quake4DemoImage

The file the demo of Quake 4 has an image or an image program in. False if
there is none; fileName, of MAX_IMAGE_NAME, is as it was then.
===================
*/
bool R_Quake4DemoImage( const char *name, char *fileName ) {
	char	found[MAX_IMAGE_NAME];

	for ( int place = 0; place < 2; place++ ) {
		if ( quake4_dds_name( name, place, found, sizeof( found ) ) && fileSystem->ReadFile( found, NULL, NULL ) > 0 ) {
			strcpy( fileName, found );
			return true;
		}
	}
	return false;
}

/*
===================
R_LoadQuake4DemoImage

R_LoadImageProgram, from that file
===================
*/
static bool R_LoadQuake4DemoImage( const char *name, byte **pic, int *width, int *height, ID_TIME_T *timestamps, textureDepth_t *depth ) {
	char		fileName[MAX_IMAGE_NAME];
	ID_TIME_T	timestamp = FILE_NOT_FOUND_TIMESTAMP;
	byte		*data = NULL;
	int			w, h;

	if ( !R_Quake4DemoImage( name, fileName ) ) {
		return false;
	}
	const int length = fileSystem->ReadFile( fileName, pic ? (void **)&data : NULL, &timestamp );
	if ( length <= 0 || timestamp == FILE_NOT_FOUND_TIMESTAMP ) {
		return false;
	}
	if ( pic ) {
		const bool good = quake4_dds_size( data, length, &w, &h ) != 0;
		if ( good ) {
			*pic = (byte *)R_StaticAlloc( w * h * 4 );
			quake4_dds_rgba( data, w, h, *pic );
			if ( width ) {
				*width = w;
			}
			if ( height ) {
				*height = h;
			}
		}
		fileSystem->FreeFile( data );
		if ( !good ) {
			return false;
		}
	}
	if ( timestamps ) {
		*timestamps = timestamp;
	}
	if ( depth && ( !idStr::Icmpn( name, "addnormals", 10 ) || !idStr::Icmpn( name, "heightmap", 9 ) || !idStr::Icmpn( name, "smoothnormals", 13 ) ) ) {
		*depth = TD_BUMP;
	}
	return true;
}

/*
===================
R_LoadImageProgram
===================
*/
void R_LoadImageProgram( const char *name, byte **pic, int *width, int *height, ID_TIME_T *timestamps, textureDepth_t *depth ) {
	idLexer src;
	char	parseBuffer[MAX_IMAGE_NAME];

	if ( globalImages->quake4Demo && R_LoadQuake4DemoImage( name, pic, width, height, timestamps, depth ) ) {
		return;
	}

	src.LoadMemory( name, strlen(name), name );
	src.SetFlags( LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS | LEXFL_ALLOWPATHNAMES );

	parseBuffer[0] = 0;
	if ( timestamps ) {
		*timestamps = 0;
	}

	R_ParseImageProgram_r( src, parseBuffer, pic, width, height, timestamps, depth );

	src.FreeSource();
}

/*
===================
R_ParsePastImageProgram
===================
*/
const char *R_ParsePastImageProgram( idLexer &src ) {
	// main-thread material parser only; a static return buffer is fine here
	// (the worker decode path uses R_LoadImageProgram, which has its own local).
	static char parseBuffer[MAX_IMAGE_NAME];
	parseBuffer[0] = 0;
	R_ParseImageProgram_r( src, parseBuffer, NULL, NULL, NULL, NULL, NULL );
	return parseBuffer;
}
