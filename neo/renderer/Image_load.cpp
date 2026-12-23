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

#ifdef BOOM3_VR_MULTIVIEW
#include "renderer/vr.h"
#endif

#ifdef HAVE_OPENGLES
#include "renderer/gles_compat.h"
#endif
#include "renderer/gl_caps.h"
#include "renderer/gles_pack.h"

#ifndef GL_TEXTURE_SWIZZLE_R
#define GL_TEXTURE_SWIZZLE_R	0x8E42
#define GL_TEXTURE_SWIZZLE_G	0x8E43
#define GL_TEXTURE_SWIZZLE_B	0x8E44
#define GL_TEXTURE_SWIZZLE_A	0x8E45
#endif
#ifndef GL_RED
#define GL_RED					0x1903
#endif
#ifndef GL_RG
#define GL_RG					0x8227
#endif
#ifndef GL_R8
#define GL_R8					0x8229
#define GL_RG8					0x822B
#endif
#ifndef GL_R16
#define GL_R16					0x822A
#define GL_RG16					0x822C
#endif

/*
PROBLEM: compressed textures may break the zero clamp rule!
*/

/*
================
Texture storage

The GLSL renderers allocate a generated image's levels at once with
glTexStorage2D, where the context has it and the format is a plain sized
one, and then fill them: one allocation for the whole chain, and a texture
the driver knows will not change shape.  An image re-specified later - the
scratch, cinematic and framebuffer-copy images - keeps glTexImage2D, and so
does ARB2.
================
*/
static int R_MipLevels( int width, int height ) {
	int levels = 1;
	while ( width > 1 || height > 1 ) {
		width = width > 1 ? width >> 1 : 1;
		height = height > 1 ? height >> 1 : 1;
		levels++;
	}
	return levels;
}

static bool R_UseStorage( const idImage *image ) {
	return glCaps.texStorage && R_GLSLRenderer() && !image->rgbaUpdates;
}

// one level: specified, or filled into storage allocated before
static void R_TexLevel( GLenum target, int level, GLenum internalFormat, int width, int height,
						GLenum format, const void *data, bool immutable ) {
	if ( immutable ) {
		qglTexSubImage2D( target, level, 0, 0, width, height, format, GL_UNSIGNED_BYTE, data );
	} else {
		qglTexImage2D( target, level, internalFormat, width, height, 0, format, GL_UNSIGNED_BYTE, data );
	}
}

#ifndef HAVE_OPENGLES
/*
================
Core-profile uploads

A desktop core profile has none of the alpha, luminance and intensity
formats.  Their channels go into R8 or RG8 instead, with a swizzle that
reads them back on every channel as the format did: the same texels, the
same filtering, at the same size.
================
*/
static bool R_CoreSwizzled( GLenum internalFormat, GLenum *coreFormat, GLint swizzle[4] ) {
	if ( !glCaps.core ) {
		return false;
	}
	switch ( internalFormat ) {
	case GL_INTENSITY8:
		*coreFormat = GL_R8;
		swizzle[0] = swizzle[1] = swizzle[2] = swizzle[3] = GL_RED;
		return true;
	case GL_LUMINANCE8:
		*coreFormat = GL_R8;
		swizzle[0] = swizzle[1] = swizzle[2] = GL_RED;
		swizzle[3] = GL_ONE;
		return true;
	case GL_ALPHA8:
		*coreFormat = GL_R8;
		swizzle[0] = swizzle[1] = swizzle[2] = GL_ZERO;
		swizzle[3] = GL_RED;
		return true;
	case GL_LUMINANCE8_ALPHA8:
		*coreFormat = GL_RG8;
		swizzle[0] = swizzle[1] = swizzle[2] = GL_RED;
		swizzle[3] = GL_GREEN;
		return true;
	}
	return false;
}

/*
================
R_StorageFormat

The sized format an image of internalFormat is stored in, or 0 when it
cannot have texture storage (compressed, paletted and the legacy formats
of a compatibility profile).
================
*/
static GLenum R_StorageFormat( GLenum internalFormat ) {
	GLenum coreFormat;
	GLint swizzle[4];
	if ( R_CoreSwizzled( internalFormat, &coreFormat, swizzle ) ) {
		return coreFormat;
	}
	if ( internalFormat == GL_RGBA8 || internalFormat == GL_RGB8 ) {
		return internalFormat;
	}
	return 0;
}

/*
================
R_TexImageRGBA

One level of a texture from RGBA bytes, as qglTexImage2D takes them with
format GL_RGBA, on core profiles in the swizzled form.
================
*/
static void R_TexImageRGBA( GLenum target, int level, GLenum internalFormat, int width, int height, const byte *rgba,
							bool immutable ) {
	GLenum coreFormat;
	GLint swizzle[4];
	if ( !R_CoreSwizzled( internalFormat, &coreFormat, swizzle ) ) {
		R_TexLevel( target, level, internalFormat, width, height, GL_RGBA, rgba, immutable );
		return;
	}
	// the channels the format kept: luminance or intensity from red,
	// alpha from alpha
	const int count = width * height;
	const int channels = coreFormat == GL_RG8 ? 2 : 1;
	byte *packed = (byte *)R_StaticAlloc( count * channels );
	int i;
	for ( i = 0; i < count; i++ ) {
		if ( internalFormat == GL_ALPHA8 ) {
			packed[i] = rgba[i * 4 + 3];
		} else if ( channels == 2 ) {
			packed[i * 2] = rgba[i * 4];
			packed[i * 2 + 1] = rgba[i * 4 + 3];
		} else {
			packed[i] = rgba[i * 4];
		}
	}
	GLint alignment = 4;
	qglGetIntegerv( GL_UNPACK_ALIGNMENT, &alignment );
	qglPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
	R_TexLevel( target, level, coreFormat, width, height, channels == 2 ? GL_RG : GL_RED, packed, immutable );
	qglPixelStorei( GL_UNPACK_ALIGNMENT, alignment );
	R_StaticFree( packed );
	if ( level == 0 ) {
		const GLenum bindTarget = target == GL_TEXTURE_2D ? GL_TEXTURE_2D : GL_TEXTURE_CUBE_MAP_EXT;
		qglTexParameteri( bindTarget, GL_TEXTURE_SWIZZLE_R, swizzle[0] );
		qglTexParameteri( bindTarget, GL_TEXTURE_SWIZZLE_G, swizzle[1] );
		qglTexParameteri( bindTarget, GL_TEXTURE_SWIZZLE_B, swizzle[2] );
		qglTexParameteri( bindTarget, GL_TEXTURE_SWIZZLE_A, swizzle[3] );
	}
}
#endif

#ifdef HAVE_OPENGLES
/*
================
GLES single-channel textures

A GLES build uploads every generated image as RGBA.  One whose channels
repeat - the light falloffs and projections, fog ramps and fonts mostly
are - goes up in one or two bytes a texel instead (gles_pack.h), sampling
back to the same values.  An image later sub-uploaded as RGBA, or tinted
per level for debugging, stays RGBA.
================
*/
#ifdef HAVE_OPENGLES3
#define GLES_PACK_SWIZZLE 1
#else
#define GLES_PACK_SWIZZLE 0
#endif

static gles_pack_t R_GLESPacking( const idImage *image, const byte *rgba, int count ) {
	if ( image->rgbaUpdates || globalImages->image_colorMipLevels.GetBool() ) {
		return GLES_PACK_RGBA;
	}
	return gles_pack_classify( rgba, count );
}

// the sized format a packing stores, for texture storage and the statistics
static GLenum R_GLESPackedFormat( gles_pack_t pack ) {
	if ( pack == GLES_PACK_RGBA ) {
		return GL_RGBA8;
	}
#ifdef HAVE_OPENGLES3
	return gles_pack_bytes( pack, 1 ) == 2 ? GL_RG8 : GL_R8;
#else
	switch ( pack ) {
	case GLES_PACK_L:	return GL_LUMINANCE8;
	case GLES_PACK_A0:	return GL_ALPHA8;
	default:			return GL_LUMINANCE8_ALPHA8;
	}
#endif
}

/*
================
R_GLESTexImage

One level from RGBA bytes, in the packing's format.  GLES 3 holds the
packings in R8 or RG8 read back through swizzles; GLES 2, without
swizzles, in luminance, alpha and luminance-alpha.
================
*/
static void R_GLESTexImage( GLenum target, int level, gles_pack_t pack, int width, int height, const byte *rgba,
							bool immutable ) {
	if ( pack == GLES_PACK_RGBA ) {
		R_TexLevel( target, level, GL_RGBA, width, height, GL_RGBA, rgba, immutable );
		return;
	}
	const int bytes = gles_pack_bytes( pack, GLES_PACK_SWIZZLE );
	GLenum format;
#ifdef HAVE_OPENGLES3
	format = bytes == 2 ? GL_RG : GL_RED;
#else
	if ( pack == GLES_PACK_L ) {
		format = GL_LUMINANCE;
	} else if ( pack == GLES_PACK_A0 ) {
		format = GL_ALPHA;
	} else {
		format = GL_LUMINANCE_ALPHA;
	}
#endif
	byte *packed = (byte *)R_StaticAlloc( width * height * bytes );
	gles_pack_texels( pack, GLES_PACK_SWIZZLE, rgba, width * height, packed );
	GLint alignment = 4;
	qglGetIntegerv( GL_UNPACK_ALIGNMENT, &alignment );
	qglPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
	R_TexLevel( target, level, GLES_PACK_SWIZZLE ? R_GLESPackedFormat( pack ) : format, width, height,
				format, packed, immutable );
	qglPixelStorei( GL_UNPACK_ALIGNMENT, alignment );
	R_StaticFree( packed );
#ifdef HAVE_OPENGLES3
	if ( level == 0 ) {
		static const GLint from[6] = { GL_ZERO, GL_ONE, GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA };
		int swizzle[4];
		gles_pack_swizzle( pack, swizzle );
		qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, from[swizzle[0]] );
		qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, from[swizzle[1]] );
		qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, from[swizzle[2]] );
		qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, from[swizzle[3]] );
	}
#endif
}
#endif

static bool FormatIsDXT(int internalFormat) {
#ifdef HAVE_OPENGLES
#ifdef HAVE_OPENGLES3
    switch(internalFormat) {
        case GL_COMPRESSED_RGB8_ETC2:
        case GL_COMPRESSED_RGBA8_ETC2_EAC:
        case GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2:
        case GL_COMPRESSED_R11_EAC:
        case GL_COMPRESSED_RG11_EAC:
            return true;
        default:
            return false;
    }
#else
    if (internalFormat == GL_ETC1_RGB8_OES)
        return true;
    return false;
#endif
#else
    // Desktop GL: S3TC + optional BPTC
    if ((internalFormat >= GL_COMPRESSED_RGB_S3TC_DXT1_EXT &&
         internalFormat <= GL_COMPRESSED_RGBA_S3TC_DXT5_EXT)
        || internalFormat == GL_COMPRESSED_RGBA_BPTC_UNORM
       )
    {
        return true;
    }
    return false;
#endif
}

#ifdef BOOM3_NATIVE_RENDERERS
// draw_vulkan.cpp: the images on the Vulkan device
bool R_VK_GenerateImage( idImage *image, const byte *rgba, int width, int height, bool preserveBorder );
bool R_VK_GenerateCubeImage( idImage *image, const byte *pic[6], int size );
bool R_VK_GenerateImageLevels( idImage *image, int format, int width, int height,
							   const byte *const *levels, const int *levelBytes, int numLevels );
bool R_VK_GenerateRampImage16( idImage *image, const unsigned short *pic, int width, int height, bool luminanceAlpha );
void R_VK_UploadScratch( idImage *image, const byte *data, int cols, int rows );
void R_VK_PurgeImage( idImage *image );
void R_VK_CopyFramebuffer( idImage *image, int x, int y, int width, int height, const int *rect );
void R_VK_CopyDepthbuffer( idImage *image, int x, int y, int width, int height );
void R_VK_UploadPrecompressed( idImage *image, const ddsFileHeader_t *header, const byte *data );
#endif

int MakePowerOfTwo( int num ) {
	int		pot;
	for (pot = 1 ; pot < num ; pot<<=1) {
	}
	return pot;
}

/*
================
R_CopySize

The size of a scene copy's texture: the scene's own where the GL takes
a non-power-of-two texture, else the next power of two.  A 4K scene
with 2x2 supersampling copies into 7680x4320 rather than 8192x8192, half
the memory and no padding to fill.
================
*/
int R_CopySize( int num ) {
	return glConfig.textureNonPowerOfTwoAvailable ? num : MakePowerOfTwo( num );
}

/*
================
BitsForInternalFormat

Used for determining memory utilization
================
*/
int idImage::BitsForInternalFormat( int internalFormat ) const {
#ifdef HAVE_OPENGLES
#ifdef HAVE_OPENGLES3
    switch (internalFormat) {
        case GL_R8:
        case GL_LUMINANCE8:
        case GL_ALPHA8:
			return 8;
        case GL_LUMINANCE8_ALPHA8:
			return 16;
        case GL_RG8:
			return 16;
        case GL_RGB8:
			return 24;
        case GL_RGBA8:
			return 32;

        case GL_COMPRESSED_RGB8_ETC2:
			return 4;
        case GL_COMPRESSED_RGBA8_ETC2_EAC:
			return 8;
        case GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2:
			return 4;
        case GL_COMPRESSED_R11_EAC:
			return 4;
        case GL_COMPRESSED_RG11_EAC:
			return 8;
        default:
            common->Error("BitsForInternalFormat: BAD FORMAT: %i", internalFormat);
    }
#else // GLES2
    switch (internalFormat) {
        case GL_LUMINANCE8:
			return 8;
        case GL_ALPHA8:
			return 8;
        case GL_LUMINANCE8_ALPHA8:
			return 16;
        case GL_RGB8:
			return 24;
        case GL_RGBA8:
			return 32;
        case GL_ETC1_RGB8_OES:
			return 4;
        default:
            common->Error("BitsForInternalFormat: BAD FORMAT: %i", internalFormat);
    }
#endif
#else // Desktop GL
	switch ( internalFormat ) {
	case GL_INTENSITY8:
	case 1:
		return 8;
	case 2:
	case GL_LUMINANCE8_ALPHA8:
		return 16;
	case 3:
		return 32;		// on some future hardware, this may actually be 24, but be conservative
	case 4:
		return 32;
	case GL_LUMINANCE8:
		return 8;
	case GL_ALPHA8:
		return 8;
	case GL_RGBA8:
		return 32;
	case GL_RGB8:
		return 32;		// on some future hardware, this may actually be 24, but be conservative
	case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
		return 4;
	case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
		return 4;
	case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
		return 8;
	case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
		return 8;
	case GL_COMPRESSED_RGBA_BPTC_UNORM:
		return 8;
	case GL_RGBA4:
		return 16;
	case GL_RGB5:
		return 16;
	case GL_COLOR_INDEX8_EXT:
		return 8;
	case GL_COLOR_INDEX:
		return 8;
	case GL_COMPRESSED_RGB_ARB:
		return 4;			// not sure
	case GL_COMPRESSED_RGBA_ARB:
		return 8;			// not sure
	default:
		common->Error( "R_BitsForInternalFormat: BAD FORMAT:%i", internalFormat );
	}
#endif
	return 0;
}

/*
==================
UploadCompressedNormalMap

Create a 256 color palette to be used by compressed normal maps
==================
*/
void idImage::UploadCompressedNormalMap( int width, int height, const byte *rgba, int mipLevel ) {
	byte	*normals;
	const byte	*in;
	byte	*out;
	int		i, j;
	int		x, y, z;
	int		row;

	// OpenGL's pixel packing rule
	row = width < 4 ? 4 : width;

	normals = (byte *)_alloca( row * height );
	if ( !normals ) {
		common->Error( "R_UploadCompressedNormalMap: _alloca failed" );
	}

	in = rgba;
	out = normals;
	for ( i = 0 ; i < height ; i++, out += row, in += width * 4 ) {
		for ( j = 0 ; j < width ; j++ ) {
			x = in[ j * 4 + 0 ];
			y = in[ j * 4 + 1 ];
			z = in[ j * 4 + 2 ];

			int c;
			if ( x == 128 && y == 128 && z == 128 ) {
				// the "nullnormal" color
				c = 255;
			} else {
				c = ( globalImages->originalToCompressed[x] << 4 ) | globalImages->originalToCompressed[y];
				if ( c == 255 ) {
					c = 254;	// don't use the nullnormal color
				}
			}
			out[j] = c;
		}
	}

	if ( mipLevel == 0 ) {
		// Optionally write out the paletized normal map to a .tga
		if ( globalImages->image_writeNormalTGAPalletized.GetBool() ) {
			char filename[MAX_IMAGE_NAME];
			ImageProgramStringToCompressedFileName( imgName, filename );
			char *ext = strrchr(filename, '.');
			if ( ext ) {
				strcpy(ext, "_pal.tga");
				R_WritePalTGA( filename, normals, globalImages->compressedPalette, width, height);
			}
		}
	}

	if ( glConfig.sharedTexturePaletteAvailable ) {
		qglTexImage2D( GL_TEXTURE_2D,
					mipLevel,
					GL_COLOR_INDEX8_EXT,
					width,
					height,
					0,
					GL_COLOR_INDEX,
					GL_UNSIGNED_BYTE,
					normals );
	}
}


//=======================================================================


static byte	mipBlendColors[16][4] = {
	{0,0,0,0},
	{255,0,0,128},
	{0,255,0,128},
	{0,0,255,128},
	{255,0,0,128},
	{0,255,0,128},
	{0,0,255,128},
	{255,0,0,128},
	{0,255,0,128},
	{0,0,255,128},
	{255,0,0,128},
	{0,255,0,128},
	{0,0,255,128},
	{255,0,0,128},
	{0,255,0,128},
	{0,0,255,128},
};

/*
===============
SelectInternalFormat

This may need to scan six cube map images
===============
*/
GLenum idImage::SelectInternalFormat( const byte **dataPtrs, int numDataPtrs, int width, int height,
									 textureDepth_t minimumDepth ) const {
	int		i, c;
	const byte	*scan;
	int		aOr, aAnd;
	int		rgbDiffer, rgbaDiffer;

	// TODO: or always use BC7 if available? do textures take longer to load then?
	//       would look better at least...
	const bool useBC7compression = glConfig.bptcTextureCompressionAvailable
						&& globalImages->image_useCompression.GetInteger() == 2;

	// determine if the rgb channels are all the same
	// and if either all rgb or all alpha are 255
	c = width*height;

	// a pixel is taken as one word: the compiler can do many of those at once.
	// Only which bits are set in all or any, and whether there is a difference
	// between neighbouring channels, counts, whatever way round the word is.
	unsigned int all = 0xffffffff, any = 0, differ = 0;
	for ( int side = 0 ; side < numDataPtrs ; side++ ) {
		scan = dataPtrs[side];
		for ( i = 0; i < c; i++ ) {
			unsigned int p;
			memcpy( &p, scan + i * 4, 4 );
			all &= p;
			any |= p;
			differ |= p ^ ( ( p << 8 ) | ( p >> 24 ) );
		}
	}
	byte allBytes[4], anyBytes[4], differBytes[4];
	memcpy( allBytes, &all, 4 );
	memcpy( anyBytes, &any, 4 );
	memcpy( differBytes, &differ, 4 );
	aOr = anyBytes[3];
	aAnd = allBytes[3];
#ifdef MSB_FIRST
	// each byte of differ is its channel against the next
	rgbDiffer = differBytes[0] | differBytes[1];
#else
	// against the one before
	rgbDiffer = differBytes[1] | differBytes[2];
#endif
	rgbaDiffer = differ != 0;

	// we assume that all 0 implies that the alpha channel isn't needed,
	// because some tools will spit out 32 bit images with a 0 alpha instead
	// of 255 alpha, but if the alpha actually is referenced, there will be
	// different behavior in the compressed vs uncompressed states.
	bool needAlpha;
	if ( aAnd == 255 || aOr == 0 ) {
		needAlpha = false;
	} else {
		needAlpha = true;
	}

	// catch normal maps first
	if ( minimumDepth == TD_BUMP ) {
		// DG: put the glConfig.sharedTexturePaletteAvailable check first because nowadays it's usually false
		if ( glConfig.sharedTexturePaletteAvailable && globalImages->image_useCompression.GetBool() && globalImages->image_useNormalCompression.GetInteger() == 1 ) {
			// image_useNormalCompression should only be set to 1 on nv_10 and nv_20 paths
			return GL_COLOR_INDEX8_EXT;
		} else if ( globalImages->image_useCompression.GetBool() && globalImages->image_useNormalCompression.GetInteger() && glConfig.textureCompressionAvailable ) {
			if ( useBC7compression ) {
				return GL_COMPRESSED_RGBA_BPTC_UNORM;
			} else {
				// image_useNormalCompression == 2 uses rxgb format which produces really good quality for medium settings
				return GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
			}
		} else {
			// we always need the alpha channel for bump maps for swizzling
			return GL_RGBA8;
		}
	}

	// allow a complete override of image compression with a cvar
	if ( !globalImages->image_useCompression.GetBool() ) {
		minimumDepth = TD_HIGH_QUALITY;
	}

	if ( minimumDepth == TD_SPECULAR ) {
		// we are assuming that any alpha channel is unintentional
		if ( glConfig.textureCompressionAvailable ) {
			return useBC7compression ? GL_COMPRESSED_RGBA_BPTC_UNORM : GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
		} else {
			return GL_RGB5;
		}
	}
	if ( minimumDepth == TD_DIFFUSE ) {
		// we might intentionally have an alpha channel for alpha tested textures
		if ( glConfig.textureCompressionAvailable ) {
			if ( useBC7compression ) {
				return GL_COMPRESSED_RGBA_BPTC_UNORM;
			}
			if ( !needAlpha ) {
				return GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
			} else {
				return GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
			}
		} else if ( ( aAnd == 255 || aOr == 0 ) ) {
			return GL_RGB5;
		} else {
			return GL_RGBA4;
		}
	}

	// there will probably be some drivers that don't
	// correctly handle the intensity/alpha/luminance/luminance+alpha
	// formats, so provide a fallback that only uses the rgb/rgba formats
	if ( !globalImages->image_useAllFormats.GetBool() ) {
		// pretend rgb is varying and inconsistant, which
		// prevents any of the more compact forms
		rgbDiffer = 1;
		rgbaDiffer = 1;
	}

	// cases without alpha
	if ( !needAlpha ) {
		if ( minimumDepth == TD_HIGH_QUALITY ) {
			return GL_RGB8;			// four bytes
		}
		if ( glConfig.textureCompressionAvailable ) {
			return useBC7compression ? GL_COMPRESSED_RGBA_BPTC_UNORM    // 1byte/pixel
			                         : GL_COMPRESSED_RGB_S3TC_DXT1_EXT; // half byte
		}
		return GL_RGB5;			// two bytes
	}

	// cases with alpha
	if ( !rgbaDiffer ) {
		if ( minimumDepth != TD_HIGH_QUALITY && glConfig.textureCompressionAvailable ) {
			return useBC7compression ? GL_COMPRESSED_RGBA_BPTC_UNORM : GL_COMPRESSED_RGBA_S3TC_DXT3_EXT; // one byte
		}
		return GL_INTENSITY8;	// single byte for all channels
	}

	if ( minimumDepth == TD_HIGH_QUALITY ) {
		return GL_RGBA8;	// four bytes
	}
	if ( glConfig.textureCompressionAvailable ) {
		return useBC7compression ? GL_COMPRESSED_RGBA_BPTC_UNORM : GL_COMPRESSED_RGBA_S3TC_DXT3_EXT; // one byte
	}
	if ( !rgbDiffer ) {
		return GL_LUMINANCE8_ALPHA8;	// two bytes, max quality
	}
	return GL_RGBA4;	// two bytes
}

/*
==================
SetImageFilterAndRepeat
==================
*/
void idImage::SetImageFilterAndRepeat() const {
	// set the minimize / maximize filtering
	switch( filter ) {
	case TF_DEFAULT:
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, globalImages->textureMinFilter );
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, globalImages->textureMaxFilter );
		break;
	case TF_LINEAR:
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		break;
	case TF_NEAREST:
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		break;
	default:
		common->FatalError( "R_CreateImage: bad texture filter" );
	}

	if ( glConfig.anisotropicAvailable ) {
		// only do aniso filtering on mip mapped images
		if ( filter == TF_DEFAULT ) {
			qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, globalImages->textureAnisotropy );
		} else {
			qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 1 );
		}
	}
	if ( glConfig.textureLODBiasAvailable ) {
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS_EXT, globalImages->textureLODBias );
	}

	// set the wrap/clamp modes
	switch( repeat ) {
	case TR_REPEAT:
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
		break;
	case TR_CLAMP_TO_BORDER:
#ifdef HAVE_OPENGLES
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
#else
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER );
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER );
#endif
		break;
	case TR_CLAMP_TO_ZERO:
	case TR_CLAMP_TO_ZERO_ALPHA:
	case TR_CLAMP:
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		break;
	default:
		common->FatalError( "R_CreateImage: bad texture repeat" );
	}
}

/*
================
idImage::Downsize
helper function that takes the current width/height and might make them smaller
================
*/
void idImage::GetDownsize( int &scaled_width, int &scaled_height ) const {
	int size = 0;

	// perform optional picmip operation to save texture memory
	if ( depth == TD_SPECULAR && globalImages->image_downSizeSpecular.GetInteger() ) {
		size = globalImages->image_downSizeSpecularLimit.GetInteger();
		if ( size == 0 ) {
			size = 64;
		}
	} else if ( depth == TD_BUMP && globalImages->image_downSizeBump.GetInteger() ) {
		size = globalImages->image_downSizeBumpLimit.GetInteger();
		if ( size == 0 ) {
			size = 64;
		}
	} else if ( ( allowDownSize || globalImages->image_forceDownSize.GetBool() ) && globalImages->image_downSize.GetInteger() ) {
		size = globalImages->image_downSizeLimit.GetInteger();
		if ( size == 0 ) {
			size = 256;
		}
	}

	if ( size > 0 ) {
		while ( scaled_width > size || scaled_height > size ) {
			if ( scaled_width > 1 ) {
				scaled_width >>= 1;
			}
			if ( scaled_height > 1 ) {
				scaled_height >>= 1;
			}
		}
	}

	// clamp to minimum size
	if ( scaled_width < 1 ) {
		scaled_width = 1;
	}
	if ( scaled_height < 1 ) {
		scaled_height = 1;
	}

	// clamp size to the hardware specific upper limit
	// scale both axis down equally so we don't have to
	// deal with a half mip resampling
	// This causes a 512*256 texture to sample down to
	// 256*128 on a voodoo3, even though it could be 256*256
	while ( scaled_width > glConfig.maxTextureSize
		|| scaled_height > glConfig.maxTextureSize ) {
		scaled_width >>= 1;
		scaled_height >>= 1;
	}
}

/*
================
GenerateImage

The alpha channel bytes should be 255 if you don't
want the channel.

We need a material characteristic to ask for specific texture modes.

Designed limitations of flexibility:

No support for texture borders.

No support for texture border color.

No support for texture environment colors or GL_BLEND or GL_DECAL
texture environments, because the automatic optimization to single
or dual component textures makes those modes potentially undefined.

No non-power-of-two images.

No palettized textures.

There is no way to specify separate wrap/clamp values for S and T

There is no way to specify explicit mip map levels

================
*/
/*
================
idImage::GenerateRampImage16

Uploads a single-channel ramp at 16 bits per texel.

The generated lookup ramps - the specular falloff in particular - end
up as GL_INTENSITY8 through the normal path, because SelectInternalFormat
sees four equal channels and picks the one-byte format.  Eight bits is
enough while the value is displayed directly; it is not once the value
is multiplied.  The HDR specular boost scales this ramp by two or three
before anything else touches it, and expansion scales it again, so the
1/255 step becomes a visible stair on a smooth highlight - the banding
and crawl that shows on curved, normal-mapped surfaces.

Measured on a real driver, sampling the same curve back out of the
texture: worst error against the analytic curve is 0.003783 at 8 bits
and 0.000008 at 16, and at a 3x boost the 8-bit error alone is 1.1% of
output.

Desktop only.  GLES has no INTENSITY format and the 8-bit path is left
alone there.  If the driver refuses the upload the caller falls back,
so this can only improve precision, never remove the image.
================
*/
bool idImage::GenerateRampImage16( const unsigned short *pic, int width, int height,
								   textureFilter_t filterParm, textureRepeat_t repeatParm,
								   bool luminanceAlpha ) {
#ifdef HAVE_OPENGLES
	return false;
#else
	PurgeImage();

	filter = filterParm;
	allowDownSize = false;
	repeat = repeatParm;
	depth = TD_HIGH_QUALITY;
	type = TT_2D;

	/* The same guard GenerateImage has, and leaving it out is what
	 * crashed at startup: the intrinsic images are created through
	 * ImageFromFunction long before R_InitOpenGL, and with image_preload
	 * set the generator runs immediately.  With no rendering context the
	 * qgl entry points are still NULL, so the first call is a jump to
	 * address zero - which is why it landed during decl initialisation,
	 * nowhere near the renderer.
	 *
	 * Returning false rather than true matters as much: the caller then
	 * builds the 8-bit table, which fills in the parms the same way
	 * GenerateImage does when it returns here, so a shader matching the
	 * image before OpenGL starts still finds it.  Once there is a
	 * context, the ramp is 16-bit as intended. */
	if ( !glConfig.isInitialized ) {
		return false;
	}

	uploadHeight = height;
	uploadWidth = width;

#ifdef BOOM3_NATIVE_RENDERERS
	if ( R_NativeRenderer() ) {
		return R_VK_GenerateRampImage16( this, pic, width, height, luminanceAlpha );
	}
#endif

	/* Two shapes are needed.  A single-channel ramp reads back on every
	 * channel, which is what the specular falloff wants.  A fog ramp
	 * carries white in colour and the falloff in alpha, so it needs a
	 * second channel - luminance-alpha, with the luminance left at full
	 * scale exactly as the byte version writes 255 into r, g and b. */
	internalFormat = luminanceAlpha ? GL_LUMINANCE16_ALPHA16 : GL_INTENSITY16;

	qglGenTextures( 1, &texnum );
	Bind();

	while ( qglGetError() != GL_NO_ERROR ) {
	}

#ifndef HAVE_OPENGLES
	if ( glCaps.core ) {
		// the same channels in R16 / RG16, read back as the formats did
		const GLint l = GL_RED, a = luminanceAlpha ? GL_GREEN : GL_RED;
		qglTexImage2D( GL_TEXTURE_2D, 0, luminanceAlpha ? GL_RG16 : GL_R16, width, height, 0,
					   luminanceAlpha ? GL_RG : GL_RED, GL_UNSIGNED_SHORT, pic );
		qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, l );
		qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, l );
		qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, l );
		qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, a );
	} else
#endif
	qglTexImage2D( GL_TEXTURE_2D, 0, internalFormat, width, height, 0,
				   luminanceAlpha ? GL_LUMINANCE_ALPHA : GL_LUMINANCE,
				   GL_UNSIGNED_SHORT, pic );

	if ( qglGetError() != GL_NO_ERROR ) {
		// driver would not take it; the caller regenerates at 8 bits
		PurgeImage();
		return false;
	}

	qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );

	SetImageFilterAndRepeat();

	return true;
#endif
}

void idImage::GenerateImage( const byte *pic, int width, int height,
					   textureFilter_t filterParm, bool allowDownSizeParm,
					   textureRepeat_t repeatParm, textureDepth_t depthParm ) {
	bool	preserveBorder;
	byte		*scaledBuffer;
	int			scaled_width, scaled_height;
	byte		*shrunk;

	PurgeImage();

	filter = filterParm;
	allowDownSize = allowDownSizeParm;
	repeat = repeatParm;
	depth = depthParm;

	// if we don't have a rendering context, just return after we
	// have filled in the parms.  We must have the values set, or
	// an image match from a shader before OpenGL starts would miss
	// the generated texture
	if ( !glConfig.isInitialized ) {
		return;
	}

	// don't let mip mapping smear the texture into the clamped border
	if ( repeat == TR_CLAMP_TO_ZERO ) {
		preserveBorder = true;
	} else {
		preserveBorder = false;
	}

	// make sure it is a power of 2
	scaled_width = MakePowerOfTwo( width );
	scaled_height = MakePowerOfTwo( height );

	if ( scaled_width != width || scaled_height != height ) {
		common->Error( "R_CreateImage: not a power of 2 image" );
	}

	// Optionally modify our width/height based on options/hardware
	GetDownsize( scaled_width, scaled_height );

	scaledBuffer = NULL;

	// generate the texture number
	qglGenTextures( 1, &texnum );

	// select proper internal format before we resample
#ifdef HAVE_OPENGLES
    internalFormat = GL_RGBA;  // GLES2: always upload uncompressed RGBA
#else
    internalFormat = SelectInternalFormat( &pic, 1, width, height, depth );
#endif

	// copy or resample data as appropriate for first MIP level
	if ( ( scaled_width == width ) && ( scaled_height == height ) ) {
		// we must copy even if unchanged, because the border zeroing
		// would otherwise modify const data
		scaledBuffer = (byte *)R_StaticAlloc( sizeof( unsigned ) * scaled_width * scaled_height );
		memcpy (scaledBuffer, pic, width*height*4);
	} else {
		// resample down as needed (FIXME: this doesn't seem like it resamples anymore!)
		// scaledBuffer = R_ResampleTexture( pic, width, height, width >>= 1, height >>= 1 );
		scaledBuffer = R_MipMap( pic, width, height, preserveBorder );
		width >>= 1;
		height >>= 1;
		if ( width < 1 ) {
			width = 1;
		}
		if ( height < 1 ) {
			height = 1;
		}

		while ( width > scaled_width || height > scaled_height ) {
			shrunk = R_MipMap( scaledBuffer, width, height, preserveBorder );
			R_StaticFree( scaledBuffer );
			scaledBuffer = shrunk;

			width >>= 1;
			height >>= 1;
			if ( width < 1 ) {
				width = 1;
			}
			if ( height < 1 ) {
				height = 1;
			}
		}

		// one might have shrunk down below the target size
		scaled_width = width;
		scaled_height = height;
	}

	uploadHeight = scaled_height;
	uploadWidth = scaled_width;
	type = TT_2D;

	// zero the border if desired, allowing clamped projection textures
	// even after picmip resampling or careless artists.
	if ( repeat == TR_CLAMP_TO_ZERO ) {
		byte	rgba[4];

		rgba[0] = rgba[1] = rgba[2] = 0;
		rgba[3] = 255;
		R_SetBorderTexels( (byte *)scaledBuffer, width, height, rgba );
	}
	if ( repeat == TR_CLAMP_TO_ZERO_ALPHA ) {
		byte	rgba[4];

		rgba[0] = rgba[1] = rgba[2] = 255;
		rgba[3] = 0;
		R_SetBorderTexels( (byte *)scaledBuffer, width, height, rgba );
	}

	if ( generatorFunction == NULL && ( (depth == TD_BUMP && globalImages->image_writeNormalTGA.GetBool()) || (depth != TD_BUMP && globalImages->image_writeTGA.GetBool()) ) ) {
		// Optionally write out the texture to a .tga
		char filename[MAX_IMAGE_NAME];
		ImageProgramStringToCompressedFileName( imgName, filename );
		char *ext = strrchr(filename, '.');
		if ( ext ) {
			strcpy( ext, ".tga" );
			// swap the red/alpha for the write
			/*
			if ( depth == TD_BUMP ) {
				for ( int i = 0; i < scaled_width * scaled_height * 4; i += 4 ) {
					scaledBuffer[ i ] = scaledBuffer[ i + 3 ];
					scaledBuffer[ i + 3 ] = 0;
				}
			}
			*/
			R_WriteTGA( filename, scaledBuffer, scaled_width, scaled_height, false );

			// put it back
			/*
			if ( depth == TD_BUMP ) {
				for ( int i = 0; i < scaled_width * scaled_height * 4; i += 4 ) {
					scaledBuffer[ i + 3 ] = scaledBuffer[ i ];
					scaledBuffer[ i ] = 0;
				}
			}
			*/
		}
	}

	// swap the red and alpha for rxgb support
	// do this even on tga normal maps so we only have to use
	// one fragment program
	// if the image is precompressed ( either in palletized mode or true rxgb mode )
	// then it is loaded above and the swap never happens here
	if ( depth == TD_BUMP && globalImages->image_useNormalCompression.GetInteger() != 1 ) {
		for ( int i = 0; i < scaled_width * scaled_height * 4; i += 4 ) {
			scaledBuffer[ i + 3 ] = scaledBuffer[ i ];
			scaledBuffer[ i ] = 0;
		}
	}
#ifdef BOOM3_NATIVE_RENDERERS
	if ( R_NativeRenderer() ) {
		R_VK_GenerateImage( this, scaledBuffer, scaled_width, scaled_height, preserveBorder );
		R_StaticFree( scaledBuffer );
		return;
	}
#endif
	// upload the main image level
	Bind();


#ifdef HAVE_OPENGLES
	// the levels below keep the base level's channel relation
	const gles_pack_t pack = R_GLESPacking( this, scaledBuffer, scaled_width * scaled_height );
	internalFormat = R_GLESPackedFormat( pack );
	const GLenum storageFormat = R_UseStorage( this ) ? (GLenum)internalFormat : 0;
#else
	const GLenum storageFormat = R_UseStorage( this ) && internalFormat != GL_COLOR_INDEX8_EXT
		? R_StorageFormat( internalFormat ) : 0;
#endif
	if ( storageFormat ) {
		glCaps.TexStorage2D( GL_TEXTURE_2D, R_MipLevels( scaled_width, scaled_height ), storageFormat,
							 scaled_width, scaled_height );
	}
	immutable = storageFormat != 0;

	if ( internalFormat == GL_COLOR_INDEX8_EXT ) {
		/*
		if ( depth == TD_BUMP ) {
			for ( int i = 0; i < scaled_width * scaled_height * 4; i += 4 ) {
				scaledBuffer[ i ] = scaledBuffer[ i + 3 ];
				scaledBuffer[ i + 3 ] = 0;
			}
		}
		*/
		UploadCompressedNormalMap( scaled_width, scaled_height, scaledBuffer, 0 );
	} else {
#ifdef HAVE_OPENGLES
		R_GLESTexImage( GL_TEXTURE_2D, 0, pack, scaled_width, scaled_height, scaledBuffer, immutable );
#else
		R_TexImageRGBA( GL_TEXTURE_2D, 0, internalFormat, scaled_width, scaled_height, scaledBuffer, immutable );
#endif
	}

	// create and upload the mip map levels, which we do in all cases, even if we don't think they are needed
	int		miplevel;

	miplevel = 0;
	while ( scaled_width > 1 || scaled_height > 1 ) {
		// preserve the border after mip map unless repeating
		shrunk = R_MipMap( scaledBuffer, scaled_width, scaled_height, preserveBorder );
		R_StaticFree( scaledBuffer );
		scaledBuffer = shrunk;

		scaled_width >>= 1;
		scaled_height >>= 1;
		if ( scaled_width < 1 ) {
			scaled_width = 1;
		}
		if ( scaled_height < 1 ) {
			scaled_height = 1;
		}
		miplevel++;

		// this is a visualization tool that shades each mip map
		// level with a different color so you can see the
		// rasterizer's texture level selection algorithm
		// Changing the color doesn't help with lumminance/alpha/intensity formats...
		if ( depth == TD_DIFFUSE && globalImages->image_colorMipLevels.GetBool() ) {
			R_BlendOverTexture( (byte *)scaledBuffer, scaled_width * scaled_height, mipBlendColors[miplevel] );
		}

		// upload the mip map
		if ( internalFormat == GL_COLOR_INDEX8_EXT ) {
			UploadCompressedNormalMap( scaled_width, scaled_height, scaledBuffer, miplevel );
		} else {
#ifdef HAVE_OPENGLES
			R_GLESTexImage( GL_TEXTURE_2D, miplevel, pack, scaled_width, scaled_height, scaledBuffer, immutable );
#else
			R_TexImageRGBA( GL_TEXTURE_2D, miplevel, internalFormat, scaled_width, scaled_height, scaledBuffer, immutable );
#endif
		}
	}

	if ( scaledBuffer != 0 ) {
		R_StaticFree( scaledBuffer );
	}

	SetImageFilterAndRepeat();

	// see if we messed anything up
	GL_CheckErrors();
}


/*
==================
Generate3DImage
==================
*/
void idImage::Generate3DImage( const byte *pic, int width, int height, int picDepth,
					   textureFilter_t filterParm, bool allowDownSizeParm,
					   textureRepeat_t repeatParm, textureDepth_t minDepthParm ) {
	int			scaled_width, scaled_height, scaled_depth;

	PurgeImage();

	filter = filterParm;
	allowDownSize = allowDownSizeParm;
	repeat = repeatParm;
	depth = minDepthParm;

	// if we don't have a rendering context, just return after we
	// have filled in the parms.  We must have the values set, or
	// an image match from a shader before OpenGL starts would miss
	// the generated texture
	if ( !glConfig.isInitialized ) {
		return;
	}

	// make sure it is a power of 2
	scaled_width = MakePowerOfTwo( width );
	scaled_height = MakePowerOfTwo( height );
	scaled_depth = MakePowerOfTwo( picDepth );
	if ( scaled_width != width || scaled_height != height || scaled_depth != picDepth ) {
		common->Error( "R_Create3DImage: not a power of 2 image" );
	}

	// FIXME: allow picmip here

	// generate the texture number
	qglGenTextures( 1, &texnum );

	// select proper internal format before we resample
	// this function doesn't need to know it is 3D, so just make it very "tall"
#ifdef HAVE_OPENGLES
    internalFormat = GL_RGBA;  // GLES2: always upload uncompressed RGBA
#else
    internalFormat = SelectInternalFormat( &pic, 1, width, height * picDepth, minDepthParm );
#endif

	uploadHeight = scaled_height;
	uploadWidth = scaled_width;
	uploadDepth = scaled_depth;


	type = TT_3D;

	// upload the main image level
	Bind();

	qglTexImage3D(GL_TEXTURE_3D, 0, internalFormat, scaled_width, scaled_height, scaled_depth,
		0, GL_RGBA, GL_UNSIGNED_BYTE, pic );

	// create and upload the mip map levels
	int		miplevel;
	byte	*scaledBuffer, *shrunk;

	scaledBuffer = (byte *)R_StaticAlloc( scaled_width * scaled_height * scaled_depth * 4 );
	memcpy( scaledBuffer, pic, scaled_width * scaled_height * scaled_depth * 4 );
	miplevel = 0;
	while ( scaled_width > 1 || scaled_height > 1 || scaled_depth > 1 ) {
		// preserve the border after mip map unless repeating
		shrunk = R_MipMap3D( scaledBuffer, scaled_width, scaled_height, scaled_depth,
			(bool)(repeat != TR_REPEAT) );
		R_StaticFree( scaledBuffer );
		scaledBuffer = shrunk;

		scaled_width >>= 1;
		scaled_height >>= 1;
		scaled_depth >>= 1;
		if ( scaled_width < 1 ) {
			scaled_width = 1;
		}
		if ( scaled_height < 1 ) {
			scaled_height = 1;
		}
		if ( scaled_depth < 1 ) {
			scaled_depth = 1;
		}
		miplevel++;

		// upload the mip map
		qglTexImage3D(GL_TEXTURE_3D, miplevel, internalFormat, scaled_width, scaled_height, scaled_depth,
			0, GL_RGBA, GL_UNSIGNED_BYTE, scaledBuffer );
	}
	R_StaticFree( scaledBuffer );

	// set the minimize / maximize filtering
	switch( filter ) {
	case TF_DEFAULT:
		qglTexParameterf(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, globalImages->textureMinFilter );
		qglTexParameterf(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, globalImages->textureMaxFilter );
		break;
	case TF_LINEAR:
		qglTexParameterf(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		qglTexParameterf(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		break;
	case TF_NEAREST:
		qglTexParameterf(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		qglTexParameterf(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		break;
	default:
		common->FatalError( "R_CreateImage: bad texture filter" );
	}

	// set the wrap/clamp modes
	switch( repeat ) {
	case TR_REPEAT:
		qglTexParameterf( GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT );
		qglTexParameterf( GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT );
		qglTexParameterf( GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT );
		break;
	case TR_CLAMP_TO_BORDER:
		qglTexParameterf( GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER );
		qglTexParameterf( GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER );
		break;
	case TR_CLAMP_TO_ZERO:
	case TR_CLAMP_TO_ZERO_ALPHA:
	case TR_CLAMP:
		qglTexParameterf( GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		qglTexParameterf( GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		qglTexParameterf( GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE );
		break;
	default:
		common->FatalError( "R_CreateImage: bad texture repeat" );
	}

	// see if we messed anything up
	GL_CheckErrors();
}


/*
====================
GenerateCubeImage

Non-square cube sides are not allowed
====================
*/
void idImage::GenerateCubeImage( const byte *pic[6], int size,
					   textureFilter_t filterParm, bool allowDownSizeParm,
					   textureDepth_t depthParm ) {
	int			scaled_width, scaled_height;
	int			width, height;
	int			i;

	PurgeImage();

	filter = filterParm;
	allowDownSize = allowDownSizeParm;
	depth = depthParm;

	type = TT_CUBIC;

	// if we don't have a rendering context, just return after we
	// have filled in the parms.  We must have the values set, or
	// an image match from a shader before OpenGL starts would miss
	// the generated texture
	if ( !glConfig.isInitialized ) {
		return;
	}

	if ( ! glConfig.cubeMapAvailable ) {
		return;
	}

	width = height = size;

	// generate the texture number
	qglGenTextures( 1, &texnum );

	// select proper internal format before we resample
#ifdef HAVE_OPENGLES
    internalFormat = GL_RGBA;  // GLES2: always upload uncompressed RGBA
#else
	internalFormat = SelectInternalFormat( pic, 6, width, height, depth );
#endif

	// don't bother with downsample for now
	scaled_width = width;
	scaled_height = height;

	uploadHeight = scaled_height;
	uploadWidth = scaled_width;

#ifdef BOOM3_NATIVE_RENDERERS
	if ( R_NativeRenderer() ) {
		R_VK_GenerateCubeImage( this, pic, size );
		return;
	}
#endif
	Bind();

	// no other clamp mode makes sense
	qglTexParameteri(GL_TEXTURE_CUBE_MAP_EXT, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	qglTexParameteri(GL_TEXTURE_CUBE_MAP_EXT, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	// set the minimize / maximize filtering
	switch( filter ) {
	case TF_DEFAULT:
		qglTexParameterf(GL_TEXTURE_CUBE_MAP_EXT, GL_TEXTURE_MIN_FILTER, globalImages->textureMinFilter );
		qglTexParameterf(GL_TEXTURE_CUBE_MAP_EXT, GL_TEXTURE_MAG_FILTER, globalImages->textureMaxFilter );
		break;
	case TF_LINEAR:
		qglTexParameterf(GL_TEXTURE_CUBE_MAP_EXT, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		qglTexParameterf(GL_TEXTURE_CUBE_MAP_EXT, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		break;
	case TF_NEAREST:
		qglTexParameterf(GL_TEXTURE_CUBE_MAP_EXT, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		qglTexParameterf(GL_TEXTURE_CUBE_MAP_EXT, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		break;
	default:
		common->FatalError( "R_CreateImage: bad texture filter" );
	}

	// every level allocated up front where the format allows it
#ifdef HAVE_OPENGLES
	const GLenum storageFormat = R_UseStorage( this ) ? GL_RGBA8 : 0;
#else
	const GLenum storageFormat = R_UseStorage( this ) ? R_StorageFormat( internalFormat ) : 0;
#endif
	if ( storageFormat ) {
		glCaps.TexStorage2D( GL_TEXTURE_CUBE_MAP_EXT, R_MipLevels( scaled_width, scaled_height ), storageFormat,
							 scaled_width, scaled_height );
	}
	immutable = storageFormat != 0;

	// upload the base level
	// FIXME: support GL_COLOR_INDEX8_EXT?
	for ( i = 0 ; i < 6 ; i++ ) {
#ifdef HAVE_OPENGLES
		R_TexLevel( GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT+i, 0, internalFormat, scaled_width, scaled_height,
			GL_RGBA, pic[i], immutable );
#else
		R_TexImageRGBA( GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT+i, 0, internalFormat, scaled_width, scaled_height, pic[i],
			immutable );
#endif
	}


	// create and upload the mip map levels
	int		miplevel;
	byte	*shrunk[6];

	for ( i = 0 ; i < 6 ; i++ ) {
		shrunk[i] = R_MipMap( pic[i], scaled_width, scaled_height, false );
	}

	miplevel = 1;
	while ( scaled_width > 1 ) {
		for ( i = 0 ; i < 6 ; i++ ) {
			byte	*shrunken;

#ifdef HAVE_OPENGLES
			R_TexLevel( GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT+i, miplevel, internalFormat,
				scaled_width / 2, scaled_height / 2, GL_RGBA, shrunk[i], immutable );
#else
			R_TexImageRGBA( GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT+i, miplevel, internalFormat,
				scaled_width / 2, scaled_height / 2, shrunk[i], immutable );
#endif

			if ( scaled_width > 2 ) {
				shrunken = R_MipMap( shrunk[i], scaled_width/2, scaled_height/2, false );
			} else {
				shrunken = NULL;
			}

			R_StaticFree( shrunk[i] );
			shrunk[i] = shrunken;
		}

		scaled_width >>= 1;
		scaled_height >>= 1;
		miplevel++;
	}

	// see if we messed anything up
	GL_CheckErrors();
}


/*
================
ImageProgramStringToFileCompressedFileName
================
*/
void idImage::ImageProgramStringToCompressedFileName( const char *imageProg, char *fileName ) const {
	const char	*s;
	char	*f;

	strcpy( fileName, "dds/" );
	f = fileName + strlen( fileName );

	int depth = 0;

	// convert all illegal characters to underscores
	// this could conceivably produce a duplicated mapping, but we aren't going to worry about it
	for ( s = imageProg ; *s ; s++ ) {
		if ( *s == '/' || *s == '\\' || *s == '(') {
			if ( depth < 4 ) {
				*f = '/';
				depth ++;
			} else {
				*f = ' ';
			}
			f++;
		} else if ( *s == '<' || *s == '>' || *s == ':' || *s == '|' || *s == '"' || *s == '.' ) {
			*f = '_';
			f++;
		} else if ( *s == ' ' && *(f-1) == '/' ) {	// ignore a space right after a slash
		} else if ( *s == ')' || *s == ',' ) {		// always ignore these
		} else {
			*f = *s;
			f++;
		}
	}
	*f++ = 0;
	strcat( fileName, ".dds" );
}

/*
==================
NumLevelsForImageSize
==================
*/
int	idImage::NumLevelsForImageSize( int width, int height ) const {
	int	numLevels = 1;

	while ( width > 1 || height > 1 ) {
		numLevels++;
		width >>= 1;
		height >>= 1;
	}

	return numLevels;
}

/*
================
WritePrecompressedImage

When we are happy with our source data, we can write out precompressed
versions of everything to speed future load times.
================
*/
void idImage::WritePrecompressedImage() {

	// Always write the precompressed image if we're making a build
	if ( !com_makingBuild.GetBool() ) {
		if ( !globalImages->image_writePrecompressedTextures.GetBool() || !globalImages->image_usePrecompressedTextures.GetBool() ) {
			return;
		}
	}

	if ( !glConfig.isInitialized ) {
		return;
	}

#ifdef HAVE_OPENGLES
    // glGetTexImage / glGetCompressedTexImage do not exist in GLES2.
    return;
#endif

	char filename[MAX_IMAGE_NAME];
	ImageProgramStringToCompressedFileName( imgName, filename );



	int numLevels = NumLevelsForImageSize( uploadWidth, uploadHeight );
	if ( numLevels > MAX_TEXTURE_LEVELS ) {
		common->Warning( "R_WritePrecompressedImage: level > MAX_TEXTURE_LEVELS for image %s", filename );
		return;
	}

	// glGetTexImage only supports a small subset of all the available internal formats
	// We have to use BGRA because DDS is a windows based format
	int altInternalFormat = 0;
	int bitSize = 0;
	switch ( internalFormat ) {
		case GL_COLOR_INDEX8_EXT:
		case GL_COLOR_INDEX:
			// this will not work with dds viewers but we need it in this format to save disk
			// load speed ( i.e. size )
			altInternalFormat = GL_COLOR_INDEX;
			bitSize = 24;
		break;
		case 1:
		case GL_INTENSITY8:
		case GL_LUMINANCE8:
		case 3:
		case GL_RGB8:
			altInternalFormat = GL_BGR_EXT;
			bitSize = 24;
		break;
		case GL_LUMINANCE8_ALPHA8:
		case 4:
		case GL_RGBA8:
			altInternalFormat = GL_BGRA_EXT;
			bitSize = 32;
		break;
		case GL_ALPHA8:
			altInternalFormat = GL_ALPHA;
			bitSize = 8;
		break;
		default:
			if ( FormatIsDXT( internalFormat ) ) {
				altInternalFormat = internalFormat;
			} else {
				common->Warning("Unknown or unsupported format for %s", filename);
				return;
			}
	}

	if ( globalImages->image_useOffLineCompression.GetBool() && FormatIsDXT( altInternalFormat ) ) {
		idStr outFile = fileSystem->RelativePathToOSPath( filename, "fs_basepath" );
		idStr inFile = outFile;
		inFile.StripFileExtension();
		inFile.SetFileExtension( "tga" );

		idStr format;
		if ( depth == TD_BUMP ) {
			format = "RXGB +red 0.0 +green 0.5 +blue 0.5";
		} else {
#ifdef HAVE_OPENGLES3
			// Map desktop DXT formats to ETC2 equivalents
			switch ( altInternalFormat ) {
				case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
					format = "ETC2_RGB";
					break;
				case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
					format = "ETC2_RGBA1"; // 1-bit alpha
					break;
				case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
				case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
					format = "ETC2_RGBA8";
					break;
				default:
					format = "RGBA8"; // fallback uncompressed
					break;
			}
#elif defined(HAVE_OPENGLES2)
			// GLES2 only supports ETC1 (RGB only, no alpha)
			switch ( altInternalFormat ) {
				case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
				case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
				case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
				case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
					format = "ETC1_RGB";
					break;
				default:
					format = "RGB8"; // fallback uncompressed
					break;
			}
#else
			// Desktop GL: keep original DXT formats
			switch ( altInternalFormat ) {
				case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
					format = "DXT1";
					break;
				case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
					format = "DXT1 -alpha_threshold";
					break;
				case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
					format = "DXT3";
					break;
				case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
					format = "DXT5";
					break;
			}
#endif
		}
		globalImages->AddDDSCommand( va( "z:/d3xp/compressonator/thecompressonator -convert \"%s\" \"%s\" %s -mipmaps\n", inFile.c_str(), outFile.c_str(), format.c_str() ) );
		return;
	}


	ddsFileHeader_t header;
	memset( &header, 0, sizeof(header) );
	header.dwSize = sizeof(header);
	header.dwFlags = DDSF_CAPS | DDSF_PIXELFORMAT | DDSF_WIDTH | DDSF_HEIGHT;
	header.dwHeight = uploadHeight;
	header.dwWidth = uploadWidth;

	if ( FormatIsDXT( altInternalFormat ) ) {
		// size (in bytes) of the compressed base image
		header.dwFlags |= DDSF_LINEARSIZE;
		header.dwPitchOrLinearSize = ( ( uploadWidth + 3 ) / 4 ) * ( ( uploadHeight + 3 ) / 4 )*
			(altInternalFormat <= GL_COMPRESSED_RGBA_S3TC_DXT1_EXT ? 8 : 16);
	}
	else {
		// 4 Byte aligned line width (from nv_dds)
		header.dwFlags |= DDSF_PITCH;
		header.dwPitchOrLinearSize = ( ( uploadWidth * bitSize + 31 ) & -32 ) >> 3;
	}

	header.dwCaps1 = DDSF_TEXTURE;

	if ( numLevels > 1 ) {
		header.dwMipMapCount = numLevels;
		header.dwFlags |= DDSF_MIPMAPCOUNT;
		header.dwCaps1 |= DDSF_MIPMAP | DDSF_COMPLEX;
	}

	header.ddspf.dwSize = sizeof(header.ddspf);
	if ( FormatIsDXT( altInternalFormat ) ) {
		header.ddspf.dwFlags = DDSF_FOURCC;

#ifdef HAVE_OPENGLES3
		// GLES3: use ETC2 formats
		switch ( altInternalFormat ) {
			case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
				header.ddspf.dwFourCC = DDS_MAKEFOURCC('E','T','C','2'); // ETC2_RGB
				break;
			case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
				header.ddspf.dwFlags |= DDSF_ALPHAPIXELS;
				header.ddspf.dwFourCC = DDS_MAKEFOURCC('E','T','C','2'); // ETC2_RGB + 1-bit alpha
				break;
			case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
			case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
				header.ddspf.dwFourCC = DDS_MAKEFOURCC('E','T','C','A'); // ETC2_RGBA8
				break;
			default:
				header.ddspf.dwFlags = 0; // fallback to uncompressed
				break;
		}
#elif defined(HAVE_OPENGLES2)
		// GLES2: only ETC1 (RGB only, alpha ignored)
		switch ( altInternalFormat ) {
			case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
			case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
			case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
			case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
				header.ddspf.dwFourCC = DDS_MAKEFOURCC('E','T','C','1');
				header.ddspf.dwFlags &= ~DDSF_ALPHAPIXELS; // no alpha in ETC1
				break;
			default:
				header.ddspf.dwFlags = 0; // fallback to uncompressed
				break;
		}
#else
		// Desktop GL: keep original DXT/BC7
		switch ( altInternalFormat ) {
			case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
				header.ddspf.dwFourCC = DDS_MAKEFOURCC('D','X','T','1');
				break;
			case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
				header.ddspf.dwFlags |= DDSF_ALPHAPIXELS;
				header.ddspf.dwFourCC = DDS_MAKEFOURCC('D','X','T','1');
				break;
			case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
				header.ddspf.dwFourCC = DDS_MAKEFOURCC('D','X','T','3');
				break;
			case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
				header.ddspf.dwFourCC = DDS_MAKEFOURCC('D','X','T','5');
				break;
			case GL_COMPRESSED_RGBA_BPTC_UNORM:
				header.ddspf.dwFourCC = DDS_MAKEFOURCC('B','C','7','0');
				break;
		}
#endif
	} else {
		header.ddspf.dwFlags = ( internalFormat == GL_COLOR_INDEX8_EXT ) ? DDSF_RGB | DDSF_ID_INDEXCOLOR : DDSF_RGB;
		header.ddspf.dwRGBBitCount = bitSize;
		switch ( altInternalFormat ) {
		case GL_BGRA_EXT:
		case GL_LUMINANCE_ALPHA:
			header.ddspf.dwFlags |= DDSF_ALPHAPIXELS;
			header.ddspf.dwABitMask = 0xFF000000;
			// Fall through
		case GL_BGR_EXT:
		case GL_LUMINANCE:
		case GL_COLOR_INDEX:
			header.ddspf.dwRBitMask = 0x00FF0000;
			header.ddspf.dwGBitMask = 0x0000FF00;
			header.ddspf.dwBBitMask = 0x000000FF;
			break;
		case GL_ALPHA:
			header.ddspf.dwFlags = DDSF_ALPHAPIXELS;
			header.ddspf.dwABitMask = 0xFF000000;
			break;
		default:
			common->Warning( "Unknown or unsupported format for %s", filename );
			return;
		}
	}

	idFile *f = fileSystem->OpenFileWrite( filename );
	if ( f == NULL ) {
		common->Warning( "Could not open %s trying to write precompressed image", filename );
		return;
	}
	common->Printf( "Writing precompressed image: %s\n", filename );

	f->Write( "DDS ", 4 );
	f->Write( &header, sizeof(header) );

	// bind to the image so we can read back the contents
	Bind();

	qglPixelStorei( GL_PACK_ALIGNMENT, 1 );	// otherwise small rows get padded to 32 bits

	int uw = uploadWidth;
	int uh = uploadHeight;

	// Will be allocated first time through the loop
	byte *data = NULL;

	for ( int level = 0 ; level < numLevels ; level++ ) {

		int size = 0;
		if ( FormatIsDXT( altInternalFormat ) ) {
			size = ( ( uw + 3 ) / 4 ) * ( ( uh + 3 ) / 4 ) *
				(altInternalFormat <= GL_COMPRESSED_RGBA_S3TC_DXT1_EXT ? 8 : 16);
		} else {
			size = uw * uh * (bitSize / 8);
		}

		if (data == NULL) {
			data = (byte *)R_StaticAlloc( size );
		}

		if ( FormatIsDXT( altInternalFormat ) ) {
			qglGetCompressedTexImageARB( GL_TEXTURE_2D, level, data );
		} else {
			qglGetTexImage( GL_TEXTURE_2D, level, altInternalFormat, GL_UNSIGNED_BYTE, data );
		}

		f->Write( data, size );

		uw /= 2;
		uh /= 2;
		if (uw < 1) {
			uw = 1;
		}
		if (uh < 1) {
			uh = 1;
		}
	}

	if (data != NULL) {
		R_StaticFree( data );
	}

	fileSystem->CloseFile( f );
}

/*
================
ShouldImageBePartialCached

Returns true if there is a precompressed image, and it is large enough
to be worth caching
================
*/
bool idImage::ShouldImageBePartialCached() {
	if ( !glConfig.textureCompressionAvailable ) {
		return false;
	}

	if ( !globalImages->image_useCache.GetBool() ) {
		return false;
	}

	// the allowDownSize flag does double-duty as don't-partial-load
	if ( !allowDownSize ) {
		return false;
	}

	if ( globalImages->image_cacheMinK.GetInteger() <= 0 ) {
		return false;
	}

	// if we are doing a copyFiles, make sure the original images are referenced
	if ( fileSystem->PerformingCopyFiles() ) {
		return false;
	}

	char	filename[MAX_IMAGE_NAME];
	ImageProgramStringToCompressedFileName( imgName, filename );

	// get the file timestamp
	fileSystem->ReadFile( filename, NULL, &timestamp );

	if ( timestamp == FILE_NOT_FOUND_TIMESTAMP ) {
		return false;
	}

	// open it and get the file size
	idFile *f;

	f = fileSystem->OpenFileRead( filename );
	if ( !f ) {
		return false;
	}

	int	len = f->Length();
	fileSystem->CloseFile( f );

	if ( len <= globalImages->image_cacheMinK.GetInteger() * 1024 ) {
		return false;
	}

	// we do want to do a partial load
	return true;
}

/*
================
CheckPrecompressedImage

If fullLoad is false, only the small mip levels of the image will be loaded
================
*/
bool idImage::CheckPrecompressedImage( bool fullLoad )
{
	ID_TIME_T precompTimestamp;
	char filename[MAX_IMAGE_NAME];

	if ( !WantsPrecompressedImage() )
		return false;

	ImageProgramStringToCompressedFileName( imgName, filename );

	// One ReadFile for the timestamp and the data, where there used to be
	// a timestamp query, an open and a read: it is the call a prefetch of
	// this file answers, and it is one walk of the search paths, not two.
	byte *data = NULL;
	int len = fileSystem->ReadFile( filename, (void **)&data, &precompTimestamp );

	if ( precompTimestamp == FILE_NOT_FOUND_TIMESTAMP || !data )
		return false;

	if ( !generatorFunction && timestamp != FILE_NOT_FOUND_TIMESTAMP )
	{
		// The image has changed after being precompressed
		if ( precompTimestamp < timestamp ) {
			fileSystem->FreeFile( data );
			return false;
		}
	}

	timestamp = precompTimestamp;

	if ( len < (int)( sizeof( ddsFileHeader_t ) + 4 ) ) { // +4 for the magic 'DDS ' fourcc at the beginning
		fileSystem->FreeFile( data );
		return false;
	}

#ifdef MSB_FIRST
	unsigned int magic = D3_Swap32( *(unsigned int *)data );
#else
	unsigned int magic = ( *(unsigned int *)data );
#endif
	ddsFileHeader_t	*_header = (ddsFileHeader_t *)(data + 4);
#ifdef MSB_FIRST
	int ddspf_dwFlags = D3_Swap32( _header->ddspf.dwFlags );
	unsigned int ddspf_dwFourCC = D3_Swap32( _header->ddspf.dwFourCC );
#else
	int ddspf_dwFlags =  _header->ddspf.dwFlags;
	unsigned int ddspf_dwFourCC = _header->ddspf.dwFourCC;
#endif

	if ( magic != DDS_MAKEFOURCC('D', 'D', 'S', ' ')) {
		common->Printf( "CheckPrecompressedImage( %s ): magic != 'DDS '\n", imgName.c_str() );
		fileSystem->FreeFile( data );
		return false;
	}

	// if we don't support color index textures, we must load the full image
	// should we just expand the 256 color image to 32 bit for upload?
	if ( (ddspf_dwFlags & DDSF_ID_INDEXCOLOR) && !glConfig.sharedTexturePaletteAvailable ) {
		fileSystem->FreeFile( data );
		return false;
	}

	// DG: same if this is a BC7 (BPTC) texture but the GPU doesn't support that
	//     or if it uses the additional DX10 header and is *not* a BC7 texture
	bool isBC7 = false;
	if ( ddspf_dwFourCC == DDS_MAKEFOURCC( 'D', 'X', '1', '0' ) ) {
		ddsDXT10addHeader_t *dx10Header = (ddsDXT10addHeader_t *)( data + 4 + sizeof(ddsFileHeader_t) );
#ifdef MSB_FIRST
		unsigned int dxgiFormat = D3_Swap32( dx10Header->dxgiFormat );
#else
		unsigned int dxgiFormat = dx10Header->dxgiFormat;
#endif
		if ( dxgiFormat == 98 )
			isBC7 = true;
		else
		{
			common->Warning( "Image file '%s' has unsupported dxgiFormat %d - dhewm3 only supports DXGI_FORMAT_BC7_UNORM (98)!",
			                 filename, dxgiFormat);
			fileSystem->FreeFile( data );
			return false;
		}
	} else if ( ddspf_dwFourCC == DDS_MAKEFOURCC( 'B', 'C', '7', '0' )
	           || ddspf_dwFourCC == DDS_MAKEFOURCC( 'B', 'C', '7', 'L' ) )
	{
		isBC7 = true;
	}
	if ( isBC7 && !glConfig.bptcTextureCompressionAvailable ) {
		fileSystem->FreeFile( data );
		return false;
	}
	if ( glConfig.bptcTextureCompressionAvailable
	    && globalImages->image_usePrecompressedTextures.GetInteger() == 2 )
	{
		// only high quality compressed textures, i.e. BC7 (BPTC), are welcome
		// or uncompressed ones (that have no FOURCC flag set)
		if ( !isBC7 && (ddspf_dwFlags & DDSF_FOURCC) != 0 ) {
			fileSystem->FreeFile( data );
			return false;
		}
	}

	// upload all the levels
	UploadPrecompressedImage( data, len );

	fileSystem->FreeFile( data );

	return true;
}

/*
================
WantsPrecompressedImage

The conditions on a precompressed load that need no file.
================
*/
bool idImage::WantsPrecompressedImage() const
{
	if ( !glConfig.isInitialized || !glConfig.textureCompressionAvailable )
		return false;

	// if we are doing a copyFiles, make sure the
	// original images are referenced
	if ( fileSystem->PerformingCopyFiles() )
		return false;

	if ( depth == TD_BUMP && globalImages->image_useNormalCompression.GetInteger() != 2 )
		return false;

	// god i love last minute hacks :-)
	if ( com_machineSpec.GetInteger() >= 1 && imgName.Icmpn( "lights/", 7 ) == 0 )
		return false;

	return true;
}

/*
================
StartDecode

Makes loading this image a job of the work pool's. False if it cannot be
one: an image that is there, or is no image program of TGA files in paks,
or has a precompressed file.
================
*/
bool idImage::StartDecode( imageDecode_t *d )
{
	if ( texnum != TEXTURE_NOT_LOADED || generatorFunction || isPartialImage || partialImage || cubeFiles != CF_2D )
		return false;

	if ( globalImages->image_usePrecompressedTextures.GetBool() && WantsPrecompressedImage() ) {
		char filename[MAX_IMAGE_NAME];
		struct rzip_s *pak;
		int index;
		ImageProgramStringToCompressedFileName( imgName, filename );
		if ( fileSystem->LocatePakFile( filename, &pak, &index ) >= 0 )
			return false;
	}

	if ( !R_MakeImageJob( imgName, &d->job, &d->fileBytes, &d->bump ) )
		return false;

	d->image = this;
	d->wasDepth = depth;
	// a 24 bit file becomes a 32 bit image
	d->bytes = d->fileBytes + d->fileBytes / 3;
	return true;
}

/*
================
UploadDecode

The rest of ActuallyLoadImage for a job that is done. False if the job
failed or no longer is what the image needs.
================
*/
bool idImage::UploadDecode( imageDecode_t *d )
{
	if ( !d->job.ok || d->wasDepth != depth || texnum != TEXTURE_NOT_LOADED )
		return false;

	decodedImageData_t data;
	data.pic = d->job.pic;
	data.fromPool = true;
	data.width = d->job.width;
	data.height = d->job.height;
	data.timestamp = 0;		// a pak's files have none
	data.depth = d->bump ? TD_BUMP : depth;
	d->job.pic = NULL;
	fileSystem->AddToReadCount( d->fileBytes );
	UploadImageData( data );
	return true;
}

/*
================
PrefetchFiles

Starts the background read of the files ActuallyLoadImage will ask for:
the precompressed file if that is what it will load, the source images
of the image program otherwise. Loads nothing.
================
*/
void idImage::PrefetchFiles()
{
	if ( texnum != TEXTURE_NOT_LOADED || generatorFunction || isPartialImage || cubeFiles != CF_2D )
		return;

	if ( globalImages->image_usePrecompressedTextures.GetBool() && WantsPrecompressedImage() ) {
		char filename[MAX_IMAGE_NAME];
		ImageProgramStringToCompressedFileName( imgName, filename );
		if ( fileSystem->PrefetchFile( filename ) )
			return;
	}

	R_PrefetchImageProgram( imgName );
}

/*
===================
UploadPrecompressedImage

This can be called by the front end during nromal loading,
or by the backend after a background read of the file
has completed
===================
*/
void idImage::UploadPrecompressedImage( byte *data, int len ) {
	ddsFileHeader_t	*header = (ddsFileHeader_t *)(data + 4);

	// ( not byte swapping dwReserved1 dwReserved2 )
#ifdef MSB_FIRST
	header->dwSize = D3_Swap32( header->dwSize );
	header->dwFlags = D3_Swap32( header->dwFlags );
	header->dwHeight = D3_Swap32( header->dwHeight );
	header->dwWidth = D3_Swap32( header->dwWidth );
	header->dwPitchOrLinearSize = D3_Swap32( header->dwPitchOrLinearSize );
	header->dwDepth = D3_Swap32( header->dwDepth );
	header->dwMipMapCount = D3_Swap32( header->dwMipMapCount );
	header->dwCaps1 = D3_Swap32( header->dwCaps1 );
	header->dwCaps2 = D3_Swap32( header->dwCaps2 );

	header->ddspf.dwSize = D3_Swap32( header->ddspf.dwSize );
	header->ddspf.dwFlags = D3_Swap32( header->ddspf.dwFlags );
	header->ddspf.dwFourCC = D3_Swap32( header->ddspf.dwFourCC );
	header->ddspf.dwRGBBitCount = D3_Swap32( header->ddspf.dwRGBBitCount );
	header->ddspf.dwRBitMask = D3_Swap32( header->ddspf.dwRBitMask );
	header->ddspf.dwGBitMask = D3_Swap32( header->ddspf.dwGBitMask );
	header->ddspf.dwBBitMask = D3_Swap32( header->ddspf.dwBBitMask );
	header->ddspf.dwABitMask = D3_Swap32( header->ddspf.dwABitMask );
#endif

	// generate the texture number
	qglGenTextures( 1, &texnum );

	int externalFormat = 0;

	precompressedFile = true;

	uploadWidth = header->dwWidth;
	uploadHeight = header->dwHeight;
	size_t additionalHeaderOffset = 0; // used if the DDS has a DDS_HEADER_DXT10
#ifdef BOOM3_NATIVE_RENDERERS
	if ( R_NativeRenderer() ) {
		R_VK_UploadPrecompressed( this, header, data );
		return;
	}
#endif
	if ( header->ddspf.dwFlags & DDSF_FOURCC ) {
#ifdef HAVE_OPENGLES3
		switch ( header->ddspf.dwFourCC ) {
			case DDS_MAKEFOURCC('D','X','T','1'):
				if ( header->ddspf.dwFlags & DDSF_ALPHAPIXELS ) {
					internalFormat = GL_COMPRESSED_RGBA_ETC2_EAC; // 1-bit alpha, GLES3
				} else {
					internalFormat = GL_COMPRESSED_RGB8_ETC2; // GLES3
				}
				break;
			case DDS_MAKEFOURCC('D','X','T','3'):
			case DDS_MAKEFOURCC('D','X','T','5'):
			case DDS_MAKEFOURCC('R','X','G','B'):
				internalFormat = GL_COMPRESSED_RGBA8_ETC2_EAC; // full alpha, GLES3
				break;
			default:
				common->Warning("Invalid compressed internal format for GLES3\n");
				return;
		}
#elif defined(HAVE_OPENGLES2)
		// GLES2: only ETC1 (RGB), alpha ignored
		switch ( header->ddspf.dwFourCC ) {
			case DDS_MAKEFOURCC('D','X','T','1'):
			case DDS_MAKEFOURCC('D','X','T','3'):
			case DDS_MAKEFOURCC('D','X','T','5'):
			case DDS_MAKEFOURCC('R','X','G','B'):
				internalFormat = GL_ETC1_RGB8_OES;
				break;
			default:
				common->Warning("Invalid compressed internal format for GLES2\n");
				return;
		}
#else
		// Desktop GL: original DXT/BC7 logic
		switch ( header->ddspf.dwFourCC ) {
			case DDS_MAKEFOURCC('D','X','T','1'):
				if ( header->ddspf.dwFlags & DDSF_ALPHAPIXELS ) {
					internalFormat = GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
				} else {
					internalFormat = GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
				}
				break;
			case DDS_MAKEFOURCC('D','X','T','3'):
				internalFormat = GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
				break;
			case DDS_MAKEFOURCC('D','X','T','5'):
			case DDS_MAKEFOURCC('R','X','G','B'):
				internalFormat = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
				break;
			case DDS_MAKEFOURCC('B','C','7','0'):
			case DDS_MAKEFOURCC('B','C','7','L'):
				internalFormat = GL_COMPRESSED_RGBA_BPTC_UNORM;
				break;
			case DDS_MAKEFOURCC('D','X','1','0'):
				additionalHeaderOffset = 20;
				internalFormat = GL_COMPRESSED_RGBA_BPTC_UNORM;
				break;
			default:
				common->Warning("Invalid compressed internal format\n");
				return;
		}
#endif
	} else if ( ( header->ddspf.dwFlags & DDSF_RGBA ) && header->ddspf.dwRGBBitCount == 32 ) {
		externalFormat = GL_BGRA_EXT;
		internalFormat = GL_RGBA8;
	} else if ( ( header->ddspf.dwFlags & DDSF_RGB ) && header->ddspf.dwRGBBitCount == 32 ) {
		externalFormat = GL_BGRA_EXT;
		internalFormat = GL_RGBA8;
	} else if ( ( header->ddspf.dwFlags & DDSF_RGB ) && header->ddspf.dwRGBBitCount == 24 ) {
		if ( header->ddspf.dwFlags & DDSF_ID_INDEXCOLOR ) {
			externalFormat = GL_COLOR_INDEX;
			internalFormat = GL_COLOR_INDEX8_EXT;
		} else {
			externalFormat = GL_BGR_EXT;
			internalFormat = GL_RGB8;
		}
	} else if ( header->ddspf.dwRGBBitCount == 8 ) {
		externalFormat = GL_ALPHA;
		internalFormat = GL_ALPHA8;
	} else {
		common->Warning( "Invalid uncompressed internal format\n" );
		return;
	}

	type = TT_2D;			// FIXME: we may want to support pre-compressed cube maps in the future

	Bind();

	int numMipmaps = 1;
	if ( header->dwFlags & DDSF_MIPMAPCOUNT ) {
		numMipmaps = header->dwMipMapCount;
	}

	int uw = uploadWidth;
	int uh = uploadHeight;
	int lastUW = uw, lastUH = uh;

	// We may skip some mip maps if we are downsizing
	int skipMip = 0;
	GetDownsize( uploadWidth, uploadHeight );

	byte *imagedata = data + sizeof(ddsFileHeader_t) + 4 + additionalHeaderOffset;

	for ( int i = 0 ; i < numMipmaps; i++ ) {
		int size = 0;
		if ( FormatIsDXT( internalFormat ) ) {
			size = ( ( uw + 3 ) / 4 ) * ( ( uh + 3 ) / 4 ) *
				(internalFormat <= GL_COMPRESSED_RGBA_S3TC_DXT1_EXT ? 8 : 16);
		} else {
			size = uw * uh * (header->ddspf.dwRGBBitCount / 8);
		}

		if ( uw > uploadWidth || uh > uploadHeight ) {
			skipMip++;
		} else {
			if ( FormatIsDXT( internalFormat ) ) {
				qglCompressedTexImage2DARB( GL_TEXTURE_2D, i - skipMip, internalFormat, uw, uh, 0, size, imagedata );
			} else {
#ifdef HAVE_OPENGLES
				qglTexImage2D( GL_TEXTURE_2D, i - skipMip, GLES2_INTERNAL_FMT(internalFormat), uw, uh, 0, GLES2_INTERNAL_FMT(externalFormat), GL_UNSIGNED_BYTE, imagedata );
#else
				if ( glCaps.core && internalFormat == GL_ALPHA8 ) {
					// one byte a texel, read back as alpha
					GLint alignment = 4;
					qglGetIntegerv( GL_UNPACK_ALIGNMENT, &alignment );
					qglPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
					qglTexImage2D( GL_TEXTURE_2D, i - skipMip, GL_R8, uw, uh, 0, GL_RED, GL_UNSIGNED_BYTE, imagedata );
					qglPixelStorei( GL_UNPACK_ALIGNMENT, alignment );
					qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_ZERO );
					qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, GL_ZERO );
					qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_ZERO );
					qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_RED );
				} else {
					qglTexImage2D( GL_TEXTURE_2D, i - skipMip, internalFormat, uw, uh, 0, externalFormat, GL_UNSIGNED_BYTE, imagedata );
				}
#endif
			}
		}
		lastUW = uw;
		lastUH = uh;

		imagedata += size;
		uw /= 2;
		uh /= 2;
		if (uw < 1) {
			uw = 1;
		}
		if (uh < 1) {
			uh = 1;
		}
	}
	// in case the mipmap chain is incomplete (doesn't go down to 1x1 pixel)
	// the texture may be shown as black unless GL_TEXTURE_MAX_LEVEL is set accordingly
	if ( lastUW > 1 || lastUH > 1 ) {
		numMipmaps -= skipMip;
		if ( numMipmaps == 1 ) {
			// if there is only one mipmap, just don't use mipmapping for this texture
			if ( filter == TF_DEFAULT ) {
				filter = TF_LINEAR;
			}
		} else {
#ifdef GL_TEXTURE_MAX_LEVEL
			qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, numMipmaps - 1 );
#endif
		}
	}

	SetImageFilterAndRepeat();
}

/*
===============
ActuallyLoadImage

Absolutely every image goes through this path
On exit, the idImage will have a valid OpenGL texture number that can be bound
===============
*/
void	idImage::ActuallyLoadImage( bool checkForPrecompressed, bool fromBackEnd ) {
	int		width;

	// this is the ONLY place generatorFunction will ever be called
	if ( generatorFunction ) {
		generatorFunction( this );
		return;
	}

	// if we are a partial image, we are only going to load from a compressed file
	if ( isPartialImage ) {
		if ( CheckPrecompressedImage( false ) ) {
			return;
		}
		// this is an error -- the partial image failed to load
		MakeDefault();
		return;
	}

	//
	// load the image from disk
	//
	if ( cubeFiles != CF_2D ) {
		byte	*pics[6];

		// we don't check for pre-compressed cube images currently
		R_LoadCubeImages( imgName, cubeFiles, pics, &width, &timestamp );

		if ( pics[0] == NULL ) {
			common->Warning( "Couldn't load cube image: %s", imgName.c_str() );
			MakeDefault();
			return;
		}

		GenerateCubeImage( (const byte **)pics, width, filter, allowDownSize, depth );
		precompressedFile = false;

		for ( int i = 0 ; i < 6 ; i++ ) {
			if ( pics[i] ) {
				R_StaticFree( pics[i] );
			}
		}
	} else {
		// 2D image: split into decode (CPU/file) + upload (GL)
		decodedImageData_t d;
		if ( !DecodeImageData( checkForPrecompressed, d ) ) {
			// decode handled the outcome itself (precompressed hit, or a
			// load failure that already called MakeDefault)
			return;
		}
		UploadImageData( d );
	}
}

/*
===============
idImage::DecodeImageData

The CPU/file-only half of a 2D image load: checks for a precompressed
version, otherwise loads and decodes the image program into out.pic
(R_StaticAlloc'd) plus dimensions/depth, and computes the dup-check hash.

Returns true if there is decoded data in 'out' that still needs a GL
upload (via UploadImageData). Returns false if the load was fully handled
here - a precompressed image was uploaded directly, or the load failed and
MakeDefault() was called.
===============
*/
bool idImage::DecodeImageData( bool checkForPrecompressed, decodedImageData_t &out ) {
	out.pic = NULL;
	out.width = 0;
	out.height = 0;
	out.timestamp = timestamp;
	out.depth = depth;

	// see if we have a pre-generated image file that is
	// already image processed and compressed
	if ( checkForPrecompressed && globalImages->image_usePrecompressedTextures.GetBool() ) {
		if ( CheckPrecompressedImage( true ) ) {
			// we got the precompressed image
			return false;
		}
		// fall through to load the normal image
	}

	if ( !DecodeImageDataWorker( out ) ) {
		// genuine load failure (not a precompressed hit): substitute the
		// default image. DecodeImageDataWorker() does not do this itself, so
		// fall back here, otherwise the image is left unloaded and renders
		// as garbage/white.
		common->Warning( "Couldn't load image: %s", imgName.c_str() );
		MakeDefault();
		return false;
	}

	return true;
}

/*
===============
idImage::DecodeImageDataWorker

The pure decode: R_LoadImageProgram plus the dup-check hash, into out.
Does no GL work and does not call CheckPrecompressed or MakeDefault.
Returns true if out holds decoded pixels; false if the decode failed (the
caller handles the failure with MakeDefault).
===============
*/
bool idImage::DecodeImageDataWorker( decodedImageData_t &out ) {
	out.pic = NULL;
	out.fromPool = false;
	out.width = 0;
	out.height = 0;
	out.timestamp = timestamp;
	out.depth = depth;

	R_LoadImageProgram( imgName, &out.pic, &out.width, &out.height, &out.timestamp, &out.depth );

	if ( out.pic == NULL ) {
		return false;
	}

	return true;
}

/*
===============
idImage::UploadImageData

The GL half of a 2D image load: uploads the decoded pixels, frees the
decode buffer, and writes out the precompressed version if needed. Must
run on the main (GL context) thread.
===============
*/
void idImage::UploadImageData( decodedImageData_t &in ) {
	GenerateImage( in.pic, in.width, in.height, filter, allowDownSize, repeat, in.depth );
	timestamp = in.timestamp;
	precompressedFile = false;

	if ( in.fromPool ) {
		free( in.pic );
	} else {
		R_StaticFree( in.pic );
	}
	in.pic = NULL;

	// write out the precompressed version of this file if needed
	WritePrecompressedImage();
}

//=========================================================================================================

/*
===============
PurgeImage
===============
*/
void idImage::PurgeImage() {
#ifdef BOOM3_NATIVE_RENDERERS
	if ( R_NativeRenderer() ) {
		R_VK_PurgeImage( this );
	} else
#endif
	if ( texnum != TEXTURE_NOT_LOADED ) {
		qglDeleteTextures( 1, &texnum );	// this should be the ONLY place it is ever called!
		texnum = TEXTURE_NOT_LOADED;
	}
	immutable = false;

	// clear all the current binding caches, so the next bind will do a real one
	for ( int i = 0 ; i < MAX_MULTITEXTURE_UNITS ; i++ ) {
		backEnd.glState.tmu[i].current2DMap = -1;
		backEnd.glState.tmu[i].current3DMap = -1;
		backEnd.glState.tmu[i].currentCubeMap = -1;
	}
}

/*
==============
Bind

Automatically enables 2D mapping, cube mapping, or 3D texturing if needed
==============
*/
void idImage::Touch() {
	// if this is an image that we are caching, move it to the front of the LRU chain
	if ( partialImage ) {
		if ( cacheUsageNext ) {
			// unlink from old position
			cacheUsageNext->cacheUsagePrev = cacheUsagePrev;
			cacheUsagePrev->cacheUsageNext = cacheUsageNext;
		}
		// link in at the head of the list
		cacheUsageNext = globalImages->cacheLRU.cacheUsageNext;
		cacheUsagePrev = &globalImages->cacheLRU;

		cacheUsageNext->cacheUsagePrev = this;
		cacheUsagePrev->cacheUsageNext = this;
	}

	// load the image if necessary (FIXME: not SMP safe!)
	if ( texnum == TEXTURE_NOT_LOADED ) {
		if ( partialImage ) {
			// if we have a partial image, go ahead and use that
			this->partialImage->Touch();

			// start a background load of the full thing if it isn't already in the queue
			if ( !backgroundLoadInProgress ) {
				StartBackgroundImageLoad();
			}
			return;
		}

		// load the image on demand here, which isn't our normal game operating mode
		ActuallyLoadImage( true, true );	// check for precompressed, load is from back end
	}
	frameUsed = backEnd.frameCount;
}

void idImage::Bind() {
	Touch();
	if ( texnum == TEXTURE_NOT_LOADED && partialImage ) {
		this->partialImage->Bind();
		return;
	}


	// bump our statistic counters
	frameUsed = backEnd.frameCount;
	bindCount++;

	tmu_t			*tmu = &backEnd.glState.tmu[backEnd.glState.currenttmu];

	// enable or disable apropriate texture modes
	if ( tmu->textureType != type && ( backEnd.glState.currenttmu <	glConfig.maxTextureUnits ) ) {
#ifdef BOOM3_GLSL_RENDERERS
		if ( R_GLSLRenderer() ) {
			// the unit's other target is unbound, so its cache goes with it
			if ( tmu->textureType == TT_CUBIC ) {
				qglBindTexture( GL_TEXTURE_CUBE_MAP_EXT, 0 );
				tmu->currentCubeMap = -1;
			} else if ( tmu->textureType == TT_2D ) {
				qglBindTexture( GL_TEXTURE_2D, 0 );
				tmu->current2DMap = -1;
			}
#ifndef HAVE_OPENGLES2
			else if ( tmu->textureType == TT_3D ) {
				qglBindTexture( GL_TEXTURE_3D, 0 );
				tmu->current3DMap = -1;
			}
#endif
		}
#endif
#ifdef BOOM3_ARB2_RENDERER
		if ( R_GLSLRenderer() ) {
		} else if ( tmu->textureType == TT_CUBIC ) {
			qglDisable( GL_TEXTURE_CUBE_MAP_EXT );
		} else if ( tmu->textureType == TT_3D ) {
			qglDisable( GL_TEXTURE_3D );
		} else if ( tmu->textureType == TT_2D ) {
			qglDisable( GL_TEXTURE_2D );
		}

		if ( R_GLSLRenderer() ) {
		} else if ( type == TT_CUBIC ) {
			qglEnable( GL_TEXTURE_CUBE_MAP_EXT );
		} else if ( type == TT_3D ) {
			qglEnable( GL_TEXTURE_3D );
		} else if ( type == TT_2D ) {
			qglEnable( GL_TEXTURE_2D );
		}
#endif
		tmu->textureType = type;
	}

	// bind the texture
	if ( type == TT_2D ) {
		if ( tmu->current2DMap != texnum ) {
			tmu->current2DMap = texnum;
			qglBindTexture( GL_TEXTURE_2D, texnum );
		}
	} else if ( type == TT_CUBIC ) {
		if ( tmu->currentCubeMap != texnum ) {
			tmu->currentCubeMap = texnum;
			qglBindTexture( GL_TEXTURE_CUBE_MAP_EXT, texnum );
		}
	}
#ifndef HAVE_OPENGLES2
	else if ( type == TT_3D ) {
		if ( tmu->current3DMap != texnum ) {
			tmu->current3DMap = texnum;
			qglBindTexture( GL_TEXTURE_3D, texnum );
		}
	}
#endif

	if ( com_purgeAll.GetBool() ) {
		GLclampf priority = 1.0f;
		qglPrioritizeTextures( 1, &texnum, &priority );
	}
}

/*
==============
BindFragment

Fragment programs explicitly say which type of map they want, so we don't need to
do any enable / disable changes
==============
*/
void idImage::BindFragment() {
	// if this is an image that we are caching, move it to the front of the LRU chain
	if ( partialImage ) {
		if ( cacheUsageNext ) {
			// unlink from old position
			cacheUsageNext->cacheUsagePrev = cacheUsagePrev;
			cacheUsagePrev->cacheUsageNext = cacheUsageNext;
		}
		// link in at the head of the list
		cacheUsageNext = globalImages->cacheLRU.cacheUsageNext;
		cacheUsagePrev = &globalImages->cacheLRU;

		cacheUsageNext->cacheUsagePrev = this;
		cacheUsagePrev->cacheUsageNext = this;
	}

	// load the image if necessary (FIXME: not SMP safe!)
	if ( texnum == TEXTURE_NOT_LOADED ) {
		if ( partialImage ) {
			// if we have a partial image, go ahead and use that
			this->partialImage->BindFragment();

			// start a background load of the full thing if it isn't already in the queue
			if ( !backgroundLoadInProgress ) {
				StartBackgroundImageLoad();
			}
			return;
		}

		// load the image on demand here, which isn't our normal game operating mode
		ActuallyLoadImage( true, true );	// check for precompressed, load is from back end
	}


	// bump our statistic counters
	frameUsed = backEnd.frameCount;
	bindCount++;

	// bind the texture
	if ( type == TT_2D ) {
		qglBindTexture( GL_TEXTURE_2D, texnum );
	} else if ( type == TT_RECT ) {
		qglBindTexture( GL_TEXTURE_RECTANGLE_NV, texnum );
	} else if ( type == TT_CUBIC ) {
		qglBindTexture( GL_TEXTURE_CUBE_MAP_EXT, texnum );
#ifndef HAVE_OPENGLES2
	} else if ( type == TT_3D ) {
		qglBindTexture( GL_TEXTURE_3D, texnum );
#endif
	}
}


#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif

/*
====================
R_CurrentRenderCopyFormat

_currentRender feeds heat haze, glass warp and every SS_POST_PROCESS
material. A copy narrower than the scene target re-quantizes the whole
frame mid-render no matter how deep that target is, and on a float scene
it also clamps to [0,1] - destroying exactly the overbright range
doom_hdr_true_blend exists to preserve, the moment a refraction material
samples the scene.

Returns the internal format the copy should be allocated with, and fills
in a format/type pair legal for it. The pixel data at these call sites is
either NULL or immediately overwritten by a CopyTexSubImage, so the pair
only has to be accepted, not honoured.

fallbackInternal is the historical value for the call site, returned
unchanged whenever 30-bit HDR is not active, so the 24-bit path allocates
exactly what it always did.
====================
*/
static GLenum R_CurrentRenderCopyFormat( GLenum fallbackInternal, GLenum *format, GLenum *type ) {
	extern bool hdr_output_active;
	extern bool hdr_fp16_scene;
	extern bool hdr_fp32_scene;

	*format = GL_RGBA;
	*type   = GL_UNSIGNED_BYTE;

	if ( !hdr_output_active ) {
		return fallbackInternal;
	}
	if ( hdr_fp32_scene ) {
		*type = GL_FLOAT;
		return 0x8814;                  /* GL_RGBA32F */
	}
	if ( hdr_fp16_scene ) {
		*type = 0x140B;                 /* GL_HALF_FLOAT */
		return 0x881A;                  /* GL_RGBA16F */
	}
	*type = 0x8368;                     /* GL_UNSIGNED_INT_2_10_10_10_REV */
	return 0x8059;                      /* GL_RGB10_A2 */
}

/*
====================
CopyFramebuffer
====================
*/
void idImage::CopyFramebuffer( int x, int y, int imageWidth, int imageHeight, bool useOversizedBuffer,
		const int *rect ) {
#ifdef BOOM3_NATIVE_RENDERERS
	if ( R_NativeRenderer() ) {
		R_VK_CopyFramebuffer( this, x, y, imageWidth, imageHeight, rect );
		return;
	}
#endif
	const int sceneWidth = imageWidth;
	const int sceneHeight = imageHeight;
	Bind();

	/* the game's cvar, found once it exists rather than looked up by name
	 * on every capture */
	static idCVar *lowresFullscreenFX = NULL;
	if ( lowresFullscreenFX == NULL ) {
		lowresFullscreenFX = cvarSystem->Find( "g_lowresFullscreenFX" );
	}
	if ( lowresFullscreenFX != NULL && lowresFullscreenFX->GetBool() ) {
		imageWidth = 512;
		imageHeight = 512;
	}

	// the copy's size: the scene's, or the next power of two
	int	potWidth, potHeight;

	potWidth = R_CopySize( imageWidth );
	potHeight = R_CopySize( imageHeight );

#ifndef HAVE_OPENGLES
	GetDownsize( imageWidth, imageHeight );
	GetDownsize( potWidth, potHeight );

	/*
	   The read buffer is per-framebuffer state, and GL_BACK is only a
	   legal value for the default framebuffer. Under libretro the core
	   never renders to the default framebuffer - it draws into the
	   frontend's hw_render target, or into the HDR scene target - so
	   this call raised GL_INVALID_OPERATION on every _currentRender
	   capture.

	   The pixels were still correct: a non-default framebuffer's read
	   buffer defaults to GL_COLOR_ATTACHMENT0 and the failed call left
	   it there. But a permanently set error flag masks real errors for
	   anything downstream that checks glGetError, and debug contexts
	   spam on it. Ask for the attachment when an FBO is bound and
	   GL_BACK only when one is not.
	*/
	{
		/* the core knows what it bound; asking GL is a round trip that
		 * syncs threaded drivers on every capture */
		const GLuint boundFbo = GLimp_ViewFramebuffer();
		qglReadBuffer( boundFbo ? GL_COLOR_ATTACHMENT0 : GL_BACK );
	}
#endif

	/*
	   In VR, _currentRender holds both eyes stacked, the left one at the
	   bottom and the right one starting exactly halfway up; the
	   post-process programs add half the texture's height for the right
	   eye. Other copies (mirrors, remote cameras) are of a subview drawn
	   the same into both layers, so one layer serves them.
	*/
	int layers = 1;
	int layer;
	int needHeight;
	bool whole = false;
#ifdef BOOM3_VR_MULTIVIEW
	if ( VR_Active() && this == globalImages->currentRenderImage ) {
		layers = 2;
	}
#endif
	needHeight = potHeight * layers;

	// only resize if the current dimensions can't hold it at all,
	// otherwise subview renderings could thrash this; stacked eyes also
	// need an even height
	if ( ( useOversizedBuffer && ( uploadWidth < potWidth || uploadHeight < needHeight || ( layers > 1 && ( uploadHeight & 1 ) ) ) )
		|| ( !useOversizedBuffer && ( uploadWidth != potWidth || uploadHeight != needHeight ) ) ) {
		uploadWidth = potWidth;
		uploadHeight = needHeight;

		if ( potWidth == imageWidth && potHeight == imageHeight ) {
			/*
			   allocated by the first layer's CopyTexImage2D below, which
			   takes the format from the framebuffer: the whole texture
			   tall, the part above the left eye filled by the right
			   eye's copy
			*/
			whole = true;
		} else {
			// a power-of-two texture larger than the scene, filled by the
			// CopyTexSubImage below; it has to follow the scene depth for
			// the same reason the other branch does
			GLenum	copyFormat, copyType, copyInternal;
			copyInternal = R_CurrentRenderCopyFormat( GL_RGB, &copyFormat, &copyType );
			qglTexImage2D( GL_TEXTURE_2D, 0, copyInternal, potWidth, uploadHeight, 0,
					copyFormat, copyType, NULL );
		}
	}

	for ( layer = 0; layer < layers; layer++ ) {
#ifdef BOOM3_VR_MULTIVIEW
		// reads from a multiview target go through one of its layers
		if ( VR_Active() ) {
			VR_BeginLayerRead( layer );
		}
		if ( layer > 0 ) {
			const int dstY = uploadHeight / 2;
			VR_CopyLayerRead( texnum, x, y, imageWidth, imageHeight, 0, dstY );
			// if the image isn't a full power of two, duplicate an extra row and/or column to fix bilerps
			if ( imageWidth != potWidth ) {
				VR_CopyLayerRead( texnum, x+imageWidth-1, y, 1, imageHeight, imageWidth, dstY );
			}
			if ( imageHeight != potHeight ) {
				VR_CopyLayerRead( texnum, x, y+imageHeight-1, imageWidth, 1, 0, dstY+imageHeight );
			}
			VR_EndLayerRead();
			continue;
		}
#endif

		if ( whole ) {
			GLenum	copyFormat, copyType, copyInternal;
#ifdef HAVE_OPENGLES
			copyInternal = R_CurrentRenderCopyFormat( GL_RGBA, &copyFormat, &copyType );
#else
			copyInternal = R_CurrentRenderCopyFormat( GL_RGB8, &copyFormat, &copyType );
#endif
			qglCopyTexImage2D( GL_TEXTURE_2D, 0, copyInternal, x, y, imageWidth, uploadHeight, 0 );
		} else if ( rect && layers == 1 && imageWidth == sceneWidth && imageHeight == sceneHeight
				&& imageWidth == potWidth && imageHeight == potHeight ) {
			// the part that will be read, where it was read from; the rest
			// keeps what it held
			if ( rect[2] > 0 && rect[3] > 0 ) {
				qglCopyTexSubImage2D( GL_TEXTURE_2D, 0, rect[0], rect[1], x + rect[0], y + rect[1], rect[2], rect[3] );
			}
		} else {
			// otherwise, just subimage upload it so that drivers can tell we are going to be changing
			// it and don't try and do a texture compression or some other silliness
			qglCopyTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, x, y, imageWidth, imageHeight );
		}

		// if the image isn't a full power of two, duplicate an extra row and/or column to fix bilerps
		if ( imageWidth != potWidth ) {
			qglCopyTexSubImage2D( GL_TEXTURE_2D, 0, imageWidth, 0, x+imageWidth-1, y, 1, imageHeight );
		}
		if ( imageHeight != potHeight ) {
			qglCopyTexSubImage2D( GL_TEXTURE_2D, 0, 0, imageHeight, x, y+imageHeight-1, imageWidth, 1 );
		}

#ifdef BOOM3_VR_MULTIVIEW
		if ( VR_Active() ) {
			VR_EndLayerRead();
		}
#endif
	}

	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );

	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );

	backEnd.c_copyFrameBuffer++;
}

/*
====================
CopyDepthbuffer

This should just be part of copyFramebuffer once we have a proper image type field
====================
*/
void idImage::CopyDepthbuffer( int x, int y, int imageWidth, int imageHeight, bool useOversizedBuffer, bool copyPixels )
{
#ifdef BOOM3_NATIVE_RENDERERS
	if ( R_NativeRenderer() ) {
		if ( copyPixels ) {
			R_VK_CopyDepthbuffer( this, x, y, imageWidth, imageHeight );
		}
		return;
	}
#endif
	// the copy's size: the scene's, or the next power of two
	int	potWidth, potHeight;

	potWidth = R_CopySize( imageWidth );
	potHeight = R_CopySize( imageHeight );
	GetDownsize( imageWidth, imageHeight );
	GetDownsize( potWidth, potHeight );
	/* No read buffer to set: a depth copy reads the depth buffer whatever
	 * it is, and GL_BACK is an error on the framebuffer objects the core
	 * draws into.  No copy: the size (which the program environment
	 * reports) moves exactly as a copy would move it, nothing else. */
	if ( !copyPixels ) {
		if ( ( useOversizedBuffer && ( uploadWidth < potWidth || uploadHeight < potHeight ) ) || ( !useOversizedBuffer && ( uploadWidth != potWidth || uploadHeight != potHeight ) ) ) {
			this->Bind();
			uploadWidth = potWidth;
			uploadHeight = potHeight;
#ifdef GL_DEPTH_COMPONENT24_ARB
			qglTexImage2D( GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24_ARB, potWidth, potHeight, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_BYTE, NULL );
#elif defined(GL_DEPTH_COMPONENT24_OES)
			qglTexImage2D( GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24_OES, potWidth, potHeight, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_BYTE, NULL);
#else
			qglTexImage2D( GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, potWidth, potHeight, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_BYTE, NULL );
#endif
		}
		return;
	}
	this->Bind();
	// only resize if the current dimensions can't hold it at all,
	// otherwise subview renderings could thrash this
	if ( ( useOversizedBuffer && ( uploadWidth < potWidth || uploadHeight < potHeight ) ) || ( !useOversizedBuffer && ( uploadWidth != potWidth || uploadHeight != potHeight ) ) )
	{
		uploadWidth = potWidth;
		uploadHeight = potHeight;
		// This bit runs once only at map start, because it tests whether the image is too small to hold the screen.
		// It resizes the texture to a power of two that can hold the screen,
		// and then subsequent captures to the texture put the depth component into the RGB channels
#ifdef GL_DEPTH_COMPONENT24_ARB
		qglTexImage2D( GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24_ARB, potWidth, potHeight, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_BYTE, NULL );
#elif defined(GL_DEPTH_COMPONENT24_OES)
		qglTexImage2D( GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24_OES, potWidth, potHeight, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_BYTE, NULL);
#else
		qglTexImage2D( GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, potWidth, potHeight, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_BYTE, NULL );
#endif
		qglCopyTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, x, y, imageWidth, imageHeight );

	} else {
		// otherwise, just subimage upload it so that drivers can tell we are going to be changing
		// it and don't try and do a texture compression or some other silliness
		qglCopyTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, x, y, imageWidth, imageHeight );
	}

	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );

	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
}

/*
=============
RespecifiableStorage

A texture allocated with immutable storage cannot be specified again; an
image about to be, a cube map reused as the scratch cube, gets a fresh
texture name first, bound.
=============
*/
void idImage::RespecifiableStorage() {
	if ( !immutable ) {
		return;
	}
	PurgeImage();
	qglGenTextures( 1, &texnum );
	immutable = false;
	uploadWidth = uploadHeight = -1;
	Bind();
}

/*
=============
RB_UploadScratchImage

if rows = cols * 6, assume it is a cube map animation
=============
*/
void idImage::UploadScratch( const byte *data, int cols, int rows ) {
	int			i;

#ifdef BOOM3_NATIVE_RENDERERS
	if ( R_NativeRenderer() ) {
		R_VK_UploadScratch( this, data, cols, rows );
		return;
	}
#endif

	// if rows = cols * 6, assume it is a cube map animation
	if ( rows == cols * 6 ) {
		if ( type != TT_CUBIC ) {
			type = TT_CUBIC;
			uploadWidth = -1;	// for a non-sub upload
		}

		Bind();
		RespecifiableStorage();

		rows /= 6;
		// if the scratchImage isn't in the format we want, specify it as a new texture
		if ( cols != uploadWidth || rows != uploadHeight ) {
			uploadWidth = cols;
			uploadHeight = rows;

			// upload the base level
			for ( i = 0 ; i < 6 ; i++ ) {
#ifdef HAVE_OPENGLES
				qglTexImage2D( GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT+i, 0, GL_RGBA, cols, rows, 0,
				GL_RGBA, GL_UNSIGNED_BYTE, data + cols*rows*4*i );
#else
				qglTexImage2D( GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT+i, 0, GL_RGB8, cols, rows, 0,
					GL_RGBA, GL_UNSIGNED_BYTE, data + cols*rows*4*i );
#endif
			}
		} else {
			// otherwise, just subimage upload it so that drivers can tell we are going to be changing
			// it and don't try and do a texture compression
			for ( i = 0 ; i < 6 ; i++ ) {
				qglTexSubImage2D( GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT+i, 0, 0, 0, cols, rows,
					GL_RGBA, GL_UNSIGNED_BYTE, data + cols*rows*4*i );
			}
		}
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		// no other clamp mode makes sense
		qglTexParameteri(GL_TEXTURE_CUBE_MAP_EXT, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		qglTexParameteri(GL_TEXTURE_CUBE_MAP_EXT, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	} else {
		// otherwise, it is a 2D image
		if ( type != TT_2D ) {
			type = TT_2D;
			uploadWidth = -1;	// for a non-sub upload
		}

		Bind();
		RespecifiableStorage();

		// if the scratchImage isn't in the format we want, specify it as a new texture
		if ( cols != uploadWidth || rows != uploadHeight ) {
			uploadWidth = cols;
			uploadHeight = rows;
#ifdef HAVE_OPENGLES
			qglTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, cols, rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, data );
#else
			qglTexImage2D( GL_TEXTURE_2D, 0, GL_RGB8, cols, rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, data );
#endif
		} else {
			// otherwise, just subimage upload it so that drivers can tell we are going to be changing
			// it and don't try and do a texture compression
			qglTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, cols, rows, GL_RGBA, GL_UNSIGNED_BYTE, data );
		}
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		// these probably should be clamp, but we have a lot of issues with editor
		// geometry coming out with texcoords slightly off one side, resulting in
		// a smear across the entire polygon
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
		qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
	}
}


void idImage::SetClassification( int tag ) {
	classification = tag;
}

/*
==================
StorageSize
==================
*/
int idImage::StorageSize() const {
	int		baseSize;

	if ( texnum == TEXTURE_NOT_LOADED ) {
		return 0;
	}

	switch ( type ) {
	default:
	case TT_2D:
		baseSize = uploadWidth*uploadHeight;
		break;
	case TT_3D:
		baseSize = uploadWidth*uploadHeight*uploadDepth;
		break;
	case TT_CUBIC:
		baseSize = 6 * uploadWidth*uploadHeight;
		break;
	}

	baseSize *= BitsForInternalFormat( internalFormat );

	baseSize /= 8;

	// account for mip mapping
	baseSize = baseSize * 4 / 3;

	return baseSize;
}

/*
==================
Print
==================
*/
void idImage::Print() const {
	if ( precompressedFile ) {
		common->Printf( "P" );
	} else if ( generatorFunction ) {
		common->Printf( "F" );
	} else {
		common->Printf( " " );
	}

	switch ( type ) {
	case TT_2D:
		common->Printf( " " );
		break;
	case TT_3D:
		common->Printf( "3" );
		break;
	case TT_CUBIC:
		common->Printf( "C" );
		break;
	case TT_RECT:
		common->Printf( "R" );
		break;
	default:
		common->Printf( "<BAD TYPE:%i>", type );
		break;
	}

	common->Printf( "%4i %4i ",	uploadWidth, uploadHeight );

	switch( filter ) {
	case TF_DEFAULT:
		common->Printf( "dflt " );
		break;
	case TF_LINEAR:
		common->Printf( "linr " );
		break;
	case TF_NEAREST:
		common->Printf( "nrst " );
		break;
	default:
		common->Printf( "<BAD FILTER:%i>", filter );
		break;
	}

	switch ( internalFormat ) {
#ifdef HAVE_OPENGLES3
	case GL_ETC1_RGB8_OES:
		common->Printf( "ETC1  " );
		break;
	case GL_COMPRESSED_RGB8_ETC2:
		common->Printf( "ETC2  " );
		break;
	case GL_COMPRESSED_RGBA8_ETC2_EAC:
		common->Printf( "ETC2A " );
		break;
#elif defined(HAVE_OPENGLES2)
	case GL_ETC1_RGB8_OES:
		common->Printf( "ETC1  " );
		break;
#else
	case GL_INTENSITY8:
	case 1:
		common->Printf( "I     " );
		break;
	case 2:
	case GL_LUMINANCE8_ALPHA8:
		common->Printf( "LA    " );
		break;
	case 3:
		common->Printf( "RGB   " );
		break;
	case 4:
		common->Printf( "RGBA  " );
		break;
	case GL_LUMINANCE8:
		common->Printf( "L     " );
		break;
	case GL_ALPHA8:
		common->Printf( "A     " );
		break;
	case GL_RGBA8:
		common->Printf( "RGBA8 " );
		break;
	case GL_RGB8:
		common->Printf( "RGB8  " );
		break;
	case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
		common->Printf( "DXT1  " );
		break;
	case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
		common->Printf( "DXT1A " );
		break;
	case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
		common->Printf( "DXT3  " );
		break;
	case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
		common->Printf( "DXT5  " );
		break;
	case GL_COMPRESSED_RGBA_BPTC_UNORM:
		common->Printf( "BC7  " );
		break;
	case GL_RGBA4:
		common->Printf( "RGBA4 " );
		break;
	case GL_RGB5:
		common->Printf( "RGB5  " );
		break;
	case GL_COLOR_INDEX8_EXT:
		common->Printf( "CI8   " );
		break;
	case GL_COLOR_INDEX:
		common->Printf( "CI    " );
		break;
	case GL_COMPRESSED_RGB_ARB:
		common->Printf( "RGBC  " );
		break;
	case GL_COMPRESSED_RGBA_ARB:
		common->Printf( "RGBAC " );
		break;
	case 0:
		common->Printf( "      " );
		break;
#endif
	default:
		common->Printf( "<BAD FORMAT:%i>", internalFormat );
		break;
	}

	switch ( repeat ) {
	case TR_REPEAT:
		common->Printf( "rept " );
		break;
	case TR_CLAMP_TO_ZERO:
		common->Printf( "zero " );
		break;
	case TR_CLAMP_TO_ZERO_ALPHA:
		common->Printf( "azro " );
		break;
	case TR_CLAMP:
		common->Printf( "clmp " );
		break;
	default:
		common->Printf( "<BAD REPEAT:%i>", repeat );
		break;
	}

	common->Printf( "%4ik ", StorageSize() / 1024 );

	common->Printf( " %s\n", imgName.c_str() );
}
