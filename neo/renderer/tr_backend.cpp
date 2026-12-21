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

#include "renderer/VertexCache.h"
#include "renderer/tr_local.h"
#include "renderer/gl_caps.h"
#ifdef BOOM3_VR_MULTIVIEW
#include "renderer/vr.h"
#endif

static idCVar r_fillWindowAlphaChan( "r_fillWindowAlphaChan", "-1", CVAR_SYSTEM | CVAR_NOCHEAT | CVAR_ARCHIVE, "Make sure alpha channel of windows default framebuffer is completely opaque at the end of each frame. Needed at least when using Wayland with older drivers.\n 1: do this, 0: don't do it, -1: let dhewm3 decide (default)" );

frameData_t		*frameData;
backEndState_t	backEnd;

#ifdef HAVE_OPENGLES
#include "renderer/gles_compat.h"
#endif

/*
======================
RB_SetDefaultGLState

This should initialize all GL state that any part of the entire program
may touch, including the editor.
======================
*/
void RB_SetDefaultGLState( void ) {
	int		i;

	qglClearDepth( 1.0f );
	qglColor4f (1,1,1,1);

	// the vertex array is always enabled
	qglEnableClientState( GL_VERTEX_ARRAY );
	qglEnableClientState( GL_TEXTURE_COORD_ARRAY );
	qglDisableClientState( GL_COLOR_ARRAY );

	//
	// make sure our GL state vector is set correctly
	//
	memset( &backEnd.glState, 0, sizeof( backEnd.glState ) );
	backEnd.glState.forceGlState = true;

	qglColorMask( 1, 1, 1, 1 );

	qglEnable( GL_DEPTH_TEST );
	qglEnable( GL_BLEND );
	qglEnable( GL_SCISSOR_TEST );
	qglEnable( GL_CULL_FACE );
	qglDisable( GL_LIGHTING );
	qglDisable( GL_LINE_STIPPLE );
	qglDisable( GL_STENCIL_TEST );

	qglPolygonMode (GL_FRONT_AND_BACK, GL_FILL);
	qglDepthMask( GL_TRUE );
	qglDepthFunc( GL_ALWAYS );

	qglCullFace( GL_FRONT_AND_BACK );
	qglShadeModel( GL_SMOOTH );

	if ( r_useScissor.GetBool() ) {
		qglScissor( 0, 0, glConfig.vidWidth, glConfig.vidHeight );
	}

#ifdef BOOM3_GLSL_RENDERERS
	backEnd.glState.currentTexture = -1;  // Force texture unit to be reset
#endif

	for ( i = glConfig.maxTextureUnits - 1 ; i >= 0 ; i-- ) {
		GL_SelectTexture( i );

		// object linear texgen is our default
		qglTexGenf( GL_S, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR );
		qglTexGenf( GL_T, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR );
		qglTexGenf( GL_R, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR );
		qglTexGenf( GL_Q, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR );

		GL_TexEnv( GL_MODULATE );
		qglDisable( GL_TEXTURE_2D );
		if ( glConfig.texture3DAvailable ) {
			qglDisable( GL_TEXTURE_3D );
		}
		if ( glConfig.cubeMapAvailable ) {
			qglDisable( GL_TEXTURE_CUBE_MAP_EXT );
		}
	}
}




//=============================================================================



#ifdef BOOM3_GLSL_RENDERERS
/*
====================
GL_UniformChanged

The GLSL backends set most uniforms per draw from values that repeat - the
light, view and colour constants of one surface's stages, the identity
texture matrix restored after every stage that moved it.  Uniforms persist
in their program, so an upload of the value already there changes nothing
and is skipped.
====================
*/
bool GL_UniformChanged( shaderProgram_t *program, int locationOffset, const float *value, int count ) {
	const int first = (int)offsetof( shaderProgram_t, glColor );
	const int slot = ( locationOffset - first ) / (int)sizeof( GLint );
	unsigned int bit;
	if ( program == NULL || slot < 0 || slot >= 25 || count > 16 ) {
		return true;
	}
	bit = 1u << slot;
	if ( ( program->uniformCacheValid & bit )
			&& memcmp( program->uniformCache[slot], value, count * sizeof( float ) ) == 0 ) {
		return false;
	}
	memcpy( program->uniformCache[slot], value, count * sizeof( float ) );
	program->uniformCacheValid |= bit;
	return true;
}
#endif

/*
====================
GL_SelectTexture
====================
*/
void GL_SelectTexture( int unit ) {
	if ( backEnd.glState.currenttmu == unit ) {
		return;
	}

	if ( unit < 0 || unit >= MAX_MULTITEXTURE_UNITS
			|| ( unit >= glConfig.maxTextureUnits && unit >= glConfig.maxTextureImageUnits ) ) {
		common->Warning( "GL_SelectTexture: unit = %i", unit );
		return;
	}

#ifdef HAVE_OPENGLES
	qglActiveTexture( GL_TEXTURE0 + unit );
#else
	qglActiveTextureARB( GL_TEXTURE0_ARB + unit );
	qglClientActiveTextureARB( GL_TEXTURE0_ARB + unit );
#endif

	backEnd.glState.currenttmu = unit;
}


/*
====================
GL_Cull

This handles the flipping needed when the view being
rendered is a mirored view.
====================
*/
void GL_Cull( int cullType ) {
	if ( backEnd.glState.faceCulling == cullType ) {
		return;
	}

	if ( cullType == CT_TWO_SIDED ) {
		qglDisable( GL_CULL_FACE );
	} else  {
		if ( backEnd.glState.faceCulling == CT_TWO_SIDED ) {
			qglEnable( GL_CULL_FACE );
		}

		if ( cullType == CT_BACK_SIDED ) {
			if ( backEnd.viewDef->isMirror ) {
				qglCullFace( GL_FRONT );
			} else {
				qglCullFace( GL_BACK );
			}
		} else {
			if ( backEnd.viewDef->isMirror ) {
				qglCullFace( GL_BACK );
			} else {
				qglCullFace( GL_FRONT );
			}
		}
	}

	backEnd.glState.faceCulling = cullType;
}

/*
====================
GL_TexEnv
====================
*/
void GL_TexEnv( int env ) {
	tmu_t	*tmu;

	tmu = &backEnd.glState.tmu[backEnd.glState.currenttmu];
	if ( env == tmu->texEnv ) {
		return;
	}

	tmu->texEnv = env;

	switch ( env ) {
	case GL_COMBINE_EXT:
	case GL_MODULATE:
	case GL_REPLACE:
	case GL_DECAL:
	case GL_ADD:
		qglTexEnvi( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, env );
		break;
	default:
		common->Error( "GL_TexEnv: invalid env '%d' passed\n", env );
		break;
	}
}

/*
=================
GL_ClearStateDelta

Clears the state delta bits, so the next GL_State
will set every item
=================
*/
void GL_ClearStateDelta( void ) {
	backEnd.glState.forceGlState = true;
}

/*
====================
GL_State

This routine is responsible for setting the most commonly changed state
====================
*/
void GL_State( int stateBits ) {
	int	diff;

	if ( !r_useStateCaching.GetBool() || backEnd.glState.forceGlState ) {
		// make sure everything is set all the time, so we
		// can see if our delta checking is screwing up
		diff = -1;
		backEnd.glState.forceGlState = false;
	} else {
		diff = stateBits ^ backEnd.glState.glStateBits;
		if ( !diff ) {
			return;
		}
	}

	//
	// check depthFunc bits
	//
	if ( diff & ( GLS_DEPTHFUNC_EQUAL | GLS_DEPTHFUNC_LESS | GLS_DEPTHFUNC_ALWAYS ) ) {
		if ( stateBits & GLS_DEPTHFUNC_EQUAL ) {
			qglDepthFunc( GL_EQUAL );
		} else if ( stateBits & GLS_DEPTHFUNC_ALWAYS ) {
			qglDepthFunc( GL_ALWAYS );
		} else {
			qglDepthFunc( GL_LEQUAL );
		}
	}


	//
	// check blend bits
	//
	if ( diff & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS ) ) {
		GLenum srcFactor, dstFactor;

		switch ( stateBits & GLS_SRCBLEND_BITS ) {
		case GLS_SRCBLEND_ZERO:
			srcFactor = GL_ZERO;
			break;
		case GLS_SRCBLEND_ONE:
			srcFactor = GL_ONE;
			break;
		case GLS_SRCBLEND_DST_COLOR:
			srcFactor = GL_DST_COLOR;
			break;
		case GLS_SRCBLEND_ONE_MINUS_DST_COLOR:
			srcFactor = GL_ONE_MINUS_DST_COLOR;
			break;
		case GLS_SRCBLEND_SRC_ALPHA:
			srcFactor = GL_SRC_ALPHA;
			break;
		case GLS_SRCBLEND_ONE_MINUS_SRC_ALPHA:
			srcFactor = GL_ONE_MINUS_SRC_ALPHA;
			break;
		case GLS_SRCBLEND_DST_ALPHA:
			srcFactor = GL_DST_ALPHA;
			break;
		case GLS_SRCBLEND_ONE_MINUS_DST_ALPHA:
			srcFactor = GL_ONE_MINUS_DST_ALPHA;
			break;
		case GLS_SRCBLEND_ALPHA_SATURATE:
			srcFactor = GL_SRC_ALPHA_SATURATE;
			break;
		default:
			srcFactor = GL_ONE;		// to get warning to shut up
			common->Error( "GL_State: invalid src blend state bits\n" );
			break;
		}

		switch ( stateBits & GLS_DSTBLEND_BITS ) {
		case GLS_DSTBLEND_ZERO:
			dstFactor = GL_ZERO;
			break;
		case GLS_DSTBLEND_ONE:
			dstFactor = GL_ONE;
			break;
		case GLS_DSTBLEND_SRC_COLOR:
			dstFactor = GL_SRC_COLOR;
			break;
		case GLS_DSTBLEND_ONE_MINUS_SRC_COLOR:
			dstFactor = GL_ONE_MINUS_SRC_COLOR;
			break;
		case GLS_DSTBLEND_SRC_ALPHA:
			dstFactor = GL_SRC_ALPHA;
			break;
		case GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA:
			dstFactor = GL_ONE_MINUS_SRC_ALPHA;
			break;
		case GLS_DSTBLEND_DST_ALPHA:
			dstFactor = GL_DST_ALPHA;
			break;
		case GLS_DSTBLEND_ONE_MINUS_DST_ALPHA:
			dstFactor = GL_ONE_MINUS_DST_ALPHA;
			break;
		default:
			dstFactor = GL_ONE;		// to get warning to shut up
			common->Error( "GL_State: invalid dst blend state bits\n" );
			break;
		}

		if ( backEnd.glState.lowResBlend ) {
			/* the half resolution particles keep what remains of the
			   scene behind them in alpha: the colour's destination
			   factor, applied to it alone */
			glBlendFuncSeparate( srcFactor, dstFactor, GL_ZERO, dstFactor );
		} else {
			qglBlendFunc( srcFactor, dstFactor );
		}
	}

	//
	// check depthmask
	//
	if ( diff & GLS_DEPTHMASK ) {
		if ( stateBits & GLS_DEPTHMASK ) {
			qglDepthMask( GL_FALSE );
		} else {
			qglDepthMask( GL_TRUE );
		}
	}

	// check colormask
	if ( diff & (GLS_REDMASK|GLS_GREENMASK|GLS_BLUEMASK|GLS_ALPHAMASK) ) {
		GLboolean		r, g, b, a;
		r = ( stateBits & GLS_REDMASK ) ? 0 : 1;
		g = ( stateBits & GLS_GREENMASK ) ? 0 : 1;
		b = ( stateBits & GLS_BLUEMASK ) ? 0 : 1;
		a = ( ( stateBits & GLS_ALPHAMASK ) && !backEnd.glState.lowResBlend ) ? 0 : 1;
		qglColorMask( r, g, b, a );
	}

	// fill/line mode, and the fixed-function alpha test the GLSL
	// renderers do in their shaders
#ifdef BOOM3_ARB2_RENDERER
	if ( R_GLSLRenderer() ) {
		backEnd.glState.glStateBits = stateBits;
		return;
	}
	if ( diff & GLS_POLYMODE_LINE ) {
		if ( stateBits & GLS_POLYMODE_LINE ) {
			qglPolygonMode( GL_FRONT_AND_BACK, GL_LINE );
		} else {
			qglPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
		}
	}

	// alpha test
	if ( diff & GLS_ATEST_BITS ) {
		switch ( stateBits & GLS_ATEST_BITS ) {
		case 0:
			qglDisable( GL_ALPHA_TEST );
			break;
		case GLS_ATEST_EQ_255:
			qglEnable( GL_ALPHA_TEST );
			qglAlphaFunc( GL_EQUAL, 1 );
			break;
		case GLS_ATEST_LT_128:
			qglEnable( GL_ALPHA_TEST );
			qglAlphaFunc( GL_LESS, 0.5 );
			break;
		case GLS_ATEST_GE_128:
			qglEnable( GL_ALPHA_TEST );
			qglAlphaFunc( GL_GEQUAL, 0.5 );
			break;
		default:
			assert( 0 );
			break;
		}
	}
#endif

	backEnd.glState.glStateBits = stateBits;
}




/*
============================================================================

RENDER BACK END THREAD FUNCTIONS

============================================================================
*/

/*
=============
RB_SetGL2D

This is not used by the normal game paths, just by some tools
=============
*/
void RB_SetGL2D( void ) {
	// set 2D virtual screen size
	qglViewport( 0, 0, glConfig.vidWidth, glConfig.vidHeight );
	if ( r_useScissor.GetBool() ) {
		qglScissor( 0, 0, glConfig.vidWidth, glConfig.vidHeight );
	}
	qglMatrixMode( GL_PROJECTION );
	qglLoadIdentity();
	qglOrtho( 0, 640, 480, 0, 0, 1 );		// always assume 640x480 virtual coordinates
	qglMatrixMode( GL_MODELVIEW );
	qglLoadIdentity();

	GL_State( GLS_DEPTHFUNC_ALWAYS |
			  GLS_SRCBLEND_SRC_ALPHA |
			  GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA );

	GL_Cull( CT_TWO_SIDED );

	qglDisable( GL_DEPTH_TEST );
	qglDisable( GL_STENCIL_TEST );
}



bool RB_FrameClearsColor( void ) {
	return r_clear.GetFloat() || idStr::Length( r_clear.GetString() ) != 1 || r_lockSurfaces.GetBool()
		|| r_singleArea.GetBool() || r_showOverDraw.GetBool();
}

/*
=============
RB_SetBuffer

=============
*/
static void	RB_SetBuffer( const void *data ) {
	const setBufferCommand_t	*cmd;

	// see which draw buffer we want to render the frame to

	cmd = (const setBufferCommand_t *)data;

	backEnd.frameCount = cmd->frameCount;
	// clear screen for debugging
	// automatically enable this with several other debug tools
	// that might leave unrendered portions of the screen
	if ( RB_FrameClearsColor() ) {
		float c[3];
		if ( sscanf( r_clear.GetString(), "%f %f %f", &c[0], &c[1], &c[2] ) == 3 ) {
			qglClearColor( c[0], c[1], c[2], 1 );
		} else if ( r_clear.GetInteger() == 2 ) {
			qglClearColor( 0.0f, 0.0f,  0.0f, 1.0f );
		} else if ( r_showOverDraw.GetBool() ) {
			qglClearColor( 1.0f, 1.0f, 1.0f, 1.0f );
		} else {
			qglClearColor( 0.4f, 0.0f, 0.25f, 1.0f );
		}
		qglClear( GL_COLOR_BUFFER_BIT );
	}
}

/*
===============
RB_ShowImages

Draw all the images to the screen, on top of whatever
was there.  This is used to test for texture thrashing.
===============
*/
void RB_ShowImages( void ) {
	int		i;
	idImage	*image;
	float	x, y, w, h;
	int		start, end;

	RB_SetGL2D();

	start = Core_Milliseconds();

	for ( i = 0 ; i < globalImages->images.Num() ; i++ ) {
		image = globalImages->images[i];

		if ( image->texnum == idImage::TEXTURE_NOT_LOADED && image->partialImage == NULL ) {
			continue;
		}

		w = glConfig.vidWidth / 20;
		h = glConfig.vidHeight / 15;
		x = i % 20 * w;
		y = i / 20 * h;

		// show in proportional size in mode 2
		if ( r_showImages.GetInteger() == 2 ) {
			w *= image->uploadWidth / 512.0f;
			h *= image->uploadHeight / 512.0f;
		}

		image->Bind();
		qglBegin (GL_QUADS);
		qglTexCoord2f( 0, 0 );
		qglVertex2f( x, y );
		qglTexCoord2f( 1, 0 );
		qglVertex2f( x + w, y );
		qglTexCoord2f( 1, 1 );
		qglVertex2f( x + w, y + h );
		qglTexCoord2f( 0, 1 );
		qglVertex2f( x, y + h );
		qglEnd();
	}

	end = Core_Milliseconds();
	common->Printf( "%i msec to draw all images\n", end - start );
}


/*
=============
RB_SwapBuffers

=============
*/
const void	RB_SwapBuffers( const void *data ) {
	// texture swapping test
	if ( r_showImages.GetInteger() != 0 ) {
		RB_ShowImages();
	}


	int fillAlpha = r_fillWindowAlphaChan.GetInteger();
	if (fillAlpha == 1)
	{
		// make sure the whole alpha chan of the (default) framebuffer is opaque.
		// at least Wayland needs this, see also the big comment in GLimp_Init()
		// TODO/FIXME - is this obsolete now?

		bool blendEnabled = qglIsEnabled( GL_BLEND );
		if ( !blendEnabled )
			qglEnable( GL_BLEND );

		// TODO: GL_DEPTH_TEST ? (should be disabled, if it needs changing at all)

		bool scissorEnabled = qglIsEnabled( GL_SCISSOR_TEST );
		if( scissorEnabled )
			qglDisable( GL_SCISSOR_TEST );

		bool tex2Denabled = qglIsEnabled( GL_TEXTURE_2D );
		if( tex2Denabled )
			qglDisable( GL_TEXTURE_2D );

		qglDisable( GL_VERTEX_PROGRAM_ARB );
		qglDisable( GL_FRAGMENT_PROGRAM_ARB );

		qglBlendEquation( GL_FUNC_ADD );

		qglBlendFunc( GL_ONE, GL_ONE );

		// setup transform matrices so we can easily/reliably draw a fullscreen quad
		qglMatrixMode( GL_MODELVIEW );
		qglPushMatrix();
		qglLoadIdentity();

		qglMatrixMode( GL_PROJECTION );
		qglPushMatrix();
		qglLoadIdentity();
		qglOrtho( 0, 1, 0, 1, -1, 1 );

		// draw screen-sized quad with color (0.0, 0.0, 0.0, 1.0)
		const float x=0, y=0, w=1, h=1;
		qglColor4f( 0.0f, 0.0f, 0.0f, 1.0f );

		qglBegin( GL_QUADS );
			qglVertex2f( x,   y   ); // ( 0,0 );
			qglVertex2f( x,   y+h ); // ( 0,1 );
			qglVertex2f( x+w, y+h ); // ( 1,1 );
			qglVertex2f( x+w, y   ); // ( 1,0 );
		qglEnd();

		// restore previous transform matrix states
		qglPopMatrix(); // for projection
		qglMatrixMode( GL_MODELVIEW );
		qglPopMatrix(); // for modelview

		// restore default or previous states
		qglBlendEquation( GL_FUNC_ADD );
		if ( !blendEnabled )
			qglDisable( GL_BLEND );
		if( tex2Denabled )
			qglEnable( GL_TEXTURE_2D );
		if( scissorEnabled )
			qglEnable( GL_SCISSOR_TEST );
	}

	// don't flip if drawing to front buffer
	if ( !r_frontBuffer.GetBool() ) {
		GLimp_SwapBuffers();
	}
}

/*
=============
RB_CaptureRender

Part of the current framebuffer into a pixel pack buffer, with a fence
behind it; RB_CapturesPoll takes it when the fence says so, without
waiting. A context without pack buffers or fences reads here, as the
old code did, and the file still goes out in the background.
=============
*/
#define RB_MAX_CAPTURES 4
#define RB_GL_PIXEL_PACK_BUFFER 0x88EB
#define RB_GL_STREAM_READ 0x88E1
#define RB_GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define RB_GL_ALREADY_SIGNALED 0x911A
#define RB_GL_CONDITION_SATISFIED 0x911C
#define RB_GL_MAP_READ_BIT 0x0001

typedef struct {
	GLuint			pbo;
	gl_caps_sync_t	fence;
	int				width, height;
	char			fileName[MAX_OSPATH];
} rbCapture_t;

static rbCapture_t rbCaptures[RB_MAX_CAPTURES];

void RB_CaptureRender( const void *data ) {
	const captureRenderCommand_t *cmd = (const captureRenderCommand_t *)data;
	const int bytes = cmd->width * cmd->height * 4;
	rbCapture_t *c = NULL;
	int i;

	if ( cmd->width <= 0 || cmd->height <= 0 ) {
		return;
	}
	if ( glCaps.FenceSync && glCaps.ClientWaitSync && glCaps.DeleteSync && glCaps.MapBufferRange && glCaps.UnmapBuffer ) {
		for ( i = 0; i < RB_MAX_CAPTURES; i++ ) {
			if ( !rbCaptures[i].fence ) {
				c = &rbCaptures[i];
				break;
			}
		}
	}
#ifdef BOOM3_VR_MULTIVIEW
	// the camera's view went to the eye target; the 2D since may have
	// left the UI target bound
	if ( VR_Active() ) {
		VR_BeginSceneRead();
	}
#endif
	if ( c ) {
		if ( !c->pbo ) {
			qglGenBuffersARB( 1, &c->pbo );
		}
		qglBindBufferARB( RB_GL_PIXEL_PACK_BUFFER, c->pbo );
		qglBufferDataARB( RB_GL_PIXEL_PACK_BUFFER, bytes, NULL, RB_GL_STREAM_READ );
		qglReadPixels( cmd->x, cmd->y, cmd->width, cmd->height, GL_RGBA, GL_UNSIGNED_BYTE, NULL );
		qglBindBufferARB( RB_GL_PIXEL_PACK_BUFFER, 0 );
		c->fence = glCaps.FenceSync( RB_GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
		c->width = cmd->width;
		c->height = cmd->height;
		idStr::Copynz( c->fileName, cmd->fileName, sizeof( c->fileName ) );
		if ( !c->fence ) {
			// no fence to wait on: read it now
			qglBindBufferARB( RB_GL_PIXEL_PACK_BUFFER, c->pbo );
			{
				const byte *p = (const byte *)glCaps.MapBufferRange( RB_GL_PIXEL_PACK_BUFFER, 0, bytes, RB_GL_MAP_READ_BIT );
				if ( p ) {
					R_CaptureDeliver( p, c->width, c->height, c->width * 4, false, R_CaptureRowRGBA8, c->fileName );
					glCaps.UnmapBuffer( RB_GL_PIXEL_PACK_BUFFER );
				}
			}
			qglBindBufferARB( RB_GL_PIXEL_PACK_BUFFER, 0 );
		}
	} else {
		// no fence: the read is waited for here, into the file's own rows,
		// which come from the bottom as the read's do
		byte *tga = R_CaptureFile( cmd->width, cmd->height );
		byte *rows = tga + 18;
		qglReadPixels( cmd->x, cmd->y, cmd->width, cmd->height, GL_RGBA, GL_UNSIGNED_BYTE, rows );
		for ( i = 0; i < cmd->height; i++ ) {
			R_CaptureRowRGBA8( rows + (size_t)i * cmd->width * 4, rows + (size_t)i * cmd->width * 4, cmd->width );
		}
		R_CaptureSend( tga, cmd->width, cmd->height, cmd->fileName );
	}
#ifdef BOOM3_VR_MULTIVIEW
	if ( VR_Active() ) {
		VR_EndLayerRead();
	}
#endif
}

/*
=============
RB_CapturesPoll

Each frame: the captures whose fence has signalled are read and
delivered; a zero timeout, so one that has not is left for the next
frame.
=============
*/
void RB_CapturesPoll( void ) {
	int i;
	for ( i = 0; i < RB_MAX_CAPTURES; i++ ) {
		rbCapture_t *c = &rbCaptures[i];
		GLenum state;
		if ( !c->fence ) {
			continue;
		}
		state = glCaps.ClientWaitSync( c->fence, 0, 0 );
		if ( state != RB_GL_ALREADY_SIGNALED && state != RB_GL_CONDITION_SATISFIED ) {
			continue;
		}
		glCaps.DeleteSync( c->fence );
		c->fence = NULL;
		qglBindBufferARB( RB_GL_PIXEL_PACK_BUFFER, c->pbo );
		{
			const int bytes = c->width * c->height * 4;
			const byte *p = (const byte *)glCaps.MapBufferRange( RB_GL_PIXEL_PACK_BUFFER, 0, bytes, RB_GL_MAP_READ_BIT );
			if ( p ) {
				R_CaptureDeliver( p, c->width, c->height, c->width * 4, false, R_CaptureRowRGBA8, c->fileName );
				glCaps.UnmapBuffer( RB_GL_PIXEL_PACK_BUFFER );
			}
		}
		qglBindBufferARB( RB_GL_PIXEL_PACK_BUFFER, 0 );
	}
}

/*
=============
RB_CopyRender

Copy part of the current framebuffer to an image
=============
*/
const void	RB_CopyRender( const void *data ) {
	const copyRenderCommand_t	*cmd;

	cmd = (const copyRenderCommand_t *)data;

	if ( r_skipCopyTexture.GetBool() ) {
		return;
	}

	if (cmd->image) {
		cmd->image->CopyFramebuffer( cmd->x, cmd->y, cmd->imageWidth, cmd->imageHeight, false );
	}
}

/*
====================
RB_ExecuteBackEndCommands

This function will be called syncronously if running without
smp extensions, or asyncronously by another thread.
====================
*/
int		backEndStartTime, backEndFinishTime;
#ifdef BOOM3_VULKAN_RENDERER
void RB_VK_ExecuteBackEndCommands( const emptyCommand_t *cmds );
#endif
#ifdef BOOM3_D3D11_RENDERER
void RB_D3D11_ExecuteBackEndCommands( const emptyCommand_t *cmds );
#endif
#ifdef BOOM3_D3D12_RENDERER
void RB_D3D12_ExecuteBackEndCommands( const emptyCommand_t *cmds );
#endif
#ifdef BOOM3_DEKO3D_RENDERER
void RB_DK3D_ExecuteBackEndCommands( const emptyCommand_t *cmds );
#endif
void RB_ExecuteBackEndCommands( const emptyCommand_t *cmds ) {
	int	c_draw3d = 0, c_draw2d = 0, c_setBuffers = 0, c_swapBuffers = 0, c_copyRenders = 0;

	if ( cmds->commandId == RC_NOP && !cmds->next ) {
		return;
	}

	RB_MarkAlphaUnread( cmds );

	// A renderer with an API of its own takes the whole command stream: the
	// GL path below it calls no GL for it, and the present is the backend's.
#ifdef BOOM3_VULKAN_RENDERER
	if ( R_VulkanRenderer() ) {
		RB_VK_ExecuteBackEndCommands( cmds );
		return;
	}
#endif
#ifdef BOOM3_D3D11_RENDERER
	if ( R_D3D11Renderer() ) {
		RB_D3D11_ExecuteBackEndCommands( cmds );
		return;
	}
#endif
#ifdef BOOM3_D3D12_RENDERER
	if ( R_D3D12Renderer() ) {
		RB_D3D12_ExecuteBackEndCommands( cmds );
		return;
	}
#endif
#ifdef BOOM3_DEKO3D_RENDERER
	if ( R_Deko3DRenderer() ) {
		RB_DK3D_ExecuteBackEndCommands( cmds );
		return;
	}
#endif

	backEndStartTime = Core_Milliseconds();

	// needed for editor rendering
	RB_SetDefaultGLState();

	// the frontend, and the libretro frontend between frames, may have
	// bound other buffers since the last backend run
	vertexCache.InvalidateBindings();

	// upload any image loads that have completed
	globalImages->CompleteBackgroundImageLoads();

	// and take the captures whose read back is done
	RB_CapturesPoll();

	for ( ; cmds ; cmds = (const emptyCommand_t *)cmds->next ) {
		switch ( cmds->commandId ) {
		case RC_NOP:
			break;
		case RC_DRAW_VIEW:
			RB_DrawView( cmds );
			if ( ((const drawSurfsCommand_t *)cmds)->viewDef->viewEntitys ) {
				c_draw3d++;
			}
			else {
				c_draw2d++;
			}
			break;
		case RC_SET_BUFFER:
			RB_SetBuffer( cmds );
			c_setBuffers++;
			break;
		case RC_SWAP_BUFFERS:
			RB_SwapBuffers( cmds );
			c_swapBuffers++;
			break;
		case RC_COPY_RENDER:
			RB_CopyRender( cmds );
			c_copyRenders++;
			break;
		case RC_CAPTURE_RENDER:
			RB_CaptureRender( cmds );
			break;
		default:
			common->Error( "RB_ExecuteBackEndCommands: bad commandId" );
			break;
		}
	}

	// go back to the default texture so the editor doesn't mess up a bound image
	qglBindTexture( GL_TEXTURE_2D, 0 );
	backEnd.glState.tmu[0].current2DMap = -1;

	// stop rendering on this thread
	backEndFinishTime = Core_Milliseconds();
	backEnd.pc.msec = backEndFinishTime - backEndStartTime;
}
