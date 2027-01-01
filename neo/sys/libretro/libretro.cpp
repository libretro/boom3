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

extern "C" {
#include "../libretro-common/include/libretro.h"
#include "../libretro-common/include/retro_dirent.h"
#include "../libretro-common/include/features/features_cpu.h"
#include "../libretro-common/include/file/file_path.h"
#include "../libretro-common/include/net/net_compat.h"
#include "../libretro-common/include/net/net_socket.h"
}

#include "../libretro-common/include/glsym/glsym.h"
#include "glsm/glsm.h"
/* before the idlib headers: retro_atomic.h reaches <atomic>, and Str.h's
 * strcmp macros break libc++'s <cstring> */
#include "../libretro-common/include/retro_atomic.h"

#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>

#include "sys/platform.h"
#include "framework/Common.h"
#include "framework/Licensee.h"
#include "framework/FileSystem.h"
#include "framework/KeyInput.h"
#include "framework/Session_local.h"
#include "renderer/ModelManager.h"
#include "renderer/VertexCache.h"
#include "renderer/tr_local.h"
#include "renderer/aces2_jmh.h"
#include "renderer/aces2_arb.h"
#include "renderer/filmic_contrast.h"
#include "renderer/filmic_desat.h"
#include "sys/libretro/retro_public.h"
#include "sys/libretro/link_port.h"
#include "sys/sys_local.h"
#include "sound/snd_local.h"

#include "libretro_core_options.h"
#include "renderer/gl_caps.h"
#include "renderer/glsl_translate.h"
#ifdef BOOM3_VULKAN_RENDERER
#include "../libretro-common/include/libretro_vulkan.h"
#endif
#ifdef BOOM3_NATIVE_RENDERERS
/* the backend interface every native renderer is drawn through, and the
 * display transform's constants in the layout its shaders read */
#include "renderer/vk/vk_backend.h"
#include "renderer/vk/vk_hdr_block.h"
#endif
#ifdef BOOM3_NATIVE_DISPATCH
#include "renderer/native_dispatch.h"
#endif
#ifdef BOOM3_D3D9_RENDERER
#include "../libretro-common/include/libretro_d3d9.h"
#include "renderer/d3d9/d3d9_backend.h"
#endif
#ifdef BOOM3_D3D11_RENDERER
#include "../libretro-common/include/libretro_d3d11.h"
#include "renderer/d3d11/d3d11_backend.h"
#endif
#ifdef BOOM3_D3D12_RENDERER
#include "../libretro-common/include/libretro_d3d12.h"
#include "renderer/d3d12/d3d12_backend.h"
#endif
#ifdef BOOM3_DEKO3D_RENDERER
#include "../libretro-common/include/libretro_deko3d.h"
#include "renderer/deko3d/deko3d_backend.h"
#endif
#ifdef BOOM3_METAL_RENDERER
#include "../libretro-common/include/libretro_metal.h"
#include "renderer/metal/metal_backend.h"
#endif
static bool lr_vulkan( void );
static bool lr_d3d11( void );
static bool lr_d3d12( void );
static bool lr_deko3d( void );
static bool lr_d3d9( void );
static bool lr_metal( void );
static bool lr_native( void );
#define LR_VULKAN() lr_vulkan()
#define LR_D3D11()  lr_d3d11()
#define LR_D3D12()  lr_d3d12()
#define LR_DEKO3D() lr_deko3d()
#define LR_D3D9()   lr_d3d9()
#define LR_METAL()  lr_metal()
#define LR_NATIVE() lr_native()

/* the frontend's HDR state, queried on retro_run's thread (hdr_fe_query) */
typedef struct hdr_frontend {
	float paperWhite, maxNits;
	unsigned gamutMode;
	/* the display, when the frontend knows it (GET_DISPLAY_METADATA):
	 * its primaries as CIE xy, red green blue white, and its peak */
	bool displayKnown;
	double displayPrims[8];
	float displayPeak;
} hdr_frontend_t;
static hdr_frontend_t hdr_fe;
static void hdr_fe_query( hdr_frontend_t *fe );
#ifdef BOOM3_NATIVE_RENDERERS
static void vk_present( void );
#endif

#include <locale.h>

/*
The HDR, supersample and VR present passes come in two forms: GLSL, which
the GLES builds and a desktop core running a GLSL renderer draw with, and
ARB programs with fixed function, which the ARB2 renderer's context draws
with.  A desktop core with the GLSL renderers has both and picks by the
renderer running.
*/
#if defined(HAVE_OPENGLES)
#define LR_GLSL_PASSES
#elif defined(BOOM3_GLSL_RENDERERS)
#define LR_GLSL_PASSES
#define LR_ARB_PASSES
#else
#define LR_ARB_PASSES
#endif
#if defined(LR_GLSL_PASSES) && defined(LR_ARB_PASSES)
#define LR_GLSL()	R_GLSLRenderer()
#elif defined(LR_GLSL_PASSES)
#define LR_GLSL()	true
#else
#define LR_GLSL()	false
#endif

/* The present passes' geometry, in a buffer of this context's: a core
 * profile draws from buffers only.  A full-screen triangle at 0, the quad
 * strip after it.  Zeroed with the context. */
static GLuint lr_present_vbo;
static void lr_present_geometry( bool quad ) {
	static const GLfloat verts[14] = {
		-1.0f, -1.0f,  3.0f, -1.0f,  -1.0f, 3.0f,
		-1.0f, -1.0f,  1.0f, -1.0f,  -1.0f, 1.0f,  1.0f, 1.0f
	};
	if ( !lr_present_vbo ) {
		glGenBuffers( 1, &lr_present_vbo );
		glBindBuffer( GL_ARRAY_BUFFER, lr_present_vbo );
		glBufferData( GL_ARRAY_BUFFER, sizeof( verts ), verts, GL_STATIC_DRAW );
	} else {
		glBindBuffer( GL_ARRAY_BUFFER, lr_present_vbo );
	}
	glEnableVertexAttribArray( 0 );
	glVertexAttribPointer( 0, 2, GL_FLOAT, GL_FALSE, 0, (const void *)( quad ? 6 * sizeof( GLfloat ) : 0 ) );
}

#ifndef HAVE_OPENGLES
#ifndef GL_TEXTURE_SWIZZLE_R
#define GL_TEXTURE_SWIZZLE_R	0x8E42
#define GL_TEXTURE_SWIZZLE_G	0x8E43
#define GL_TEXTURE_SWIZZLE_B	0x8E44
#define GL_TEXTURE_SWIZZLE_A	0x8E45
#endif
#ifndef GL_R16
#define GL_R16					0x822A
#endif
/* A one-channel lookup table on a core profile, which has no luminance
 * format: sixteen bits in red, read back on every channel. */
static void lr_lut_r16( GLsizei w, const unsigned short *v ) {
	glTexImage2D( GL_TEXTURE_2D, 0, GL_R16, w, 1, 0, GL_RED, GL_UNSIGNED_SHORT, v );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_RED );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, GL_RED );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE );
}
#endif

#include "glsm/glsm.h"

#if defined(BOOM3_VR)
#include "renderer/vr.h"
bool vr_user_enable = false;
bool vr_active = false;
static unsigned vr_eye_w, vr_eye_h;
#endif

#ifndef GL_RGB10_A2
#define GL_RGB10_A2 0x8059
#endif
#ifndef GL_UNSIGNED_INT_2_10_10_10_REV
/* absent from GLES2 headers (it is a GLES3 enum) - the only place the
   HDR module referenced a GL identifier its oldest target does not
   define, which broke every GLES platform build while all desktop GL
   targets passed. Runtime is unaffected either way: GLES2 has no
   10-bit color-renderable format, so the scene FBO comes back
   incomplete and the HDR pass disables itself with a log line. */
#define GL_UNSIGNED_INT_2_10_10_10_REV 0x8368
#endif
#ifndef GL_DEPTH24_STENCIL8
#define GL_DEPTH24_STENCIL8 0x88F0
#endif
#ifndef GL_DEPTH_STENCIL_ATTACHMENT
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#endif

#define RETRO_AUDIO_BUFFER_SIZE 2048
/* Output sample rate, chosen once at startup from the doom_sound_samplerate
   core option. retro_get_system_av_info() is queried once, so it cannot change
   afterwards. 44100 is what Doom 3's assets are authored at. */
#define SAMPLE_RATE_DEFAULT	44100
static unsigned sample_rate = SAMPLE_RATE_DEFAULT;
#define SAMPLE_RATE		(sample_rate)

/* Largest number of output frames per retro_run. No ring buffer: every
 * retro_run mixes exactly the frames it outputs and hands them straight to
 * the frontend, so the per-call demand is simply sampleRate / framerate and
 * the audio latency is one video frame regardless of rate.
 *
 * That demand is bounded by three values that live in three different files:
 *
 *   AUDIO_MIN_FRAMERATE   30      here, the clamp in update_variables()
 *   AUDIO_MAX_SAMPLERATE  96000   snd_SetSampleRate() in snd_system.cpp
 *   MIXBUFFER_SAMPLES     4096    idlib/math/Simd.h, sizes fixed arrays
 *
 * The worst case is 96000/30 = 3200 frames, which fits in 4096 with room to
 * spare - but nothing tied the three together, and the frames > MAX_FRAME_
 * SAMPLES clamp below silently DROPS audio rather than failing if they ever
 * stop fitting. Lowering the framerate floor to 20, or adding a 192kHz
 * option, would quietly break playback. Assert the relationship instead. */
#define AUDIO_MIN_FRAMERATE   30
#define AUDIO_MAX_SAMPLERATE  96000
#define MAX_FRAME_SAMPLES     MIXBUFFER_SAMPLES

/* If this fires, either raise MIXBUFFER_SAMPLES in idlib/math/Simd.h (it
 * sizes fixed arrays, several on the stack - check the cost), or keep the
 * framerate floor and sample-rate ceiling where they are. */
typedef char audio_frame_budget_fits[
	( AUDIO_MAX_SAMPLERATE / AUDIO_MIN_FRAMERATE <= MAX_FRAME_SAMPLES ) ? 1 : -1 ];
#define BUFFER_SIZE 	32768

#define RETRO_DEVICE_MODERN  RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_ANALOG, 2)
#define RETRO_DEVICE_JOYPAD_ALT  RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 1)

bool first_boot = true;
int invert_y_axis = 1;

bool initial_resolution_set = false;
static bool libretro_shared_context = false;

int framerate = 60;
/* doom_framerate "auto", and doom_unlocked_framerate "fixed" (the simulation
 * tick is then the frame rate, which only a restart may move) */
static bool framerate_auto = false;
static bool framerate_fixed_tick = false;
int scr_width = 1920, scr_height = 1080;

char g_rom_dir[1024], g_pak_path[1024], g_save_dir[1024];

char *BUILD_DATADIR;
static char g_write_dir[1024];	// where the game directories that are written to are

extern struct retro_hw_render_callback hw_render;

#include <vfs/vfs_hybrid.h>
#include "disc.h"

/* retail default.cfg sets these Win32-era cvars; register them as inert
   so every boot doesn't print "Unknown command" twice */
static idCVar in_mouse( "in_mouse", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "legacy, unused" );
static idCVar m_strafe( "m_strafe", "0.25", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "legacy, unused" );

/* 30-bit / HDR10 output state; the implementation lives above
   GLimp_SwapBuffers, the full design comment with it. */
bool          hdr_output_active = false;   /* chosen at load, needs restart; read by draw_arb2 */
/* The second half of the split: hdr_output_active means the scene
 * pipeline - FP16 scene, curves, every enhancement - and this means the
 * PQ/HDR10 encode specifically.  24bit-tonemapped runs the first
 * without the second: the same composite, ending in a gamma 1/2.4
 * encode to the stock 24-bit surface instead of PQ to the HDR10 one. */
static bool   hdr_pq_output = false;
/* scRGB: the composite ends in linear Rec.709 at 1.0 = 80 nits into an
 * FP16 surface - no transfer curve, no dither.  hdr_pq_output is true
 * with it: the frontend's HDR contract applies to both HDR surfaces. */
static bool   hdr_scrgb_output = false;
/* scRGB was accepted at load.  The two above follow what the frontend
 * shows after that: see hdr_scrgb_follow. */
static bool   hdr_scrgb_accepted = false;
/* the three ends of the composite: outEnc.x in the shaders */
#define HDR_ENC_GAMMA  0.0f
#define HDR_ENC_PQ     1.0f
#define HDR_ENC_LINEAR 2.0f
static float hdr_out_enc( void ) {
	return hdr_scrgb_output ? HDR_ENC_LINEAR : hdr_pq_output ? HDR_ENC_PQ : HDR_ENC_GAMMA;
}
static float hdr_out_lsb( void ) {
	return hdr_scrgb_output ? 0.0f : hdr_pq_output ? 1.0f / 1023.0f : 1.0f / 255.0f;
}
/* the composite's output scale: PQ takes nits/10000, scRGB nits/80, the
 * SDR surface its own 1.0 */
static float hdr_out_scale( float nits ) {
	return hdr_scrgb_output ? nits / 80.0f : hdr_pq_output ? nits / 10000.0f : 1.0f;
}
/* Chromaticities as the CTL lays them out: red, green, blue, white. */
static const double hdr_prims[3][8] = {
	{ 0.640, 0.330, 0.300, 0.600, 0.150, 0.060, 0.3127, 0.3290 },  /* Rec.709 */
	{ 0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.3127, 0.3290 },  /* P3-D65  */
	{ 0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127, 0.3290 }   /* Rec.2020 */
};
#define HDR_PRIMS_709  hdr_prims[0]
#define HDR_PRIMS_P3   hdr_prims[1]
#define HDR_PRIMS_2020 hdr_prims[2]
int           r_specularFalloffShape = 0;  /* 0 original hard-knee quadratic, 1 tailed power; read by Image_init */
float         hdr_particle_gain = 1.0f;  /* particle-stage scale in HDR mode; read by draw_common and draw_gles2 */
float         hdr_emissive_gain = 1.0f;  /* additive-stage scale in HDR mode; read by draw_common and draw_gles2 */
float         hdr_specular_gain = 2.0f;    /* interaction specular scale in HDR mode; read by draw_arb2 */
float         hdr_scene_encode_scale = 1.0f; /* 0.5 = one gamma-domain stop of scene headroom; read by the render backend */
bool          hdr_fp16_scene = false;      /* FP16 scene target: per-pass quantization gone */
bool          hdr_fp32_scene = false;      /* FP32 scene target: full-float accumulation for extreme translucent stacking */
bool          hdr_luma_clamp = false;      /* luminance-aware highlight blending in the clamped epilogue; live-switchable */
bool          hdr_unbounded_blend = true;  /* unclamped epilogue on float targets: true multi-pass accumulation past 1.0 */
enum {
	/* Scalar curves: one channel at a time.  Numbered below the RGB
	   block so both backends can tell the two kinds apart with a single
	   comparison. */
	HDR_ROLLOFF_REINHARD  = 0,
	HDR_ROLLOFF_ACES      = 1,
	HDR_ROLLOFF_HEJL      = 2,
	HDR_ROLLOFF_GT        = 3,
	HDR_ROLLOFF_HABLE     = 4,
	HDR_ROLLOFF_LOTTES    = 5,
	HDR_ROLLOFF_DRAGO     = 6,
	HDR_ROLLOFF_UNREAL    = 7,
	HDR_ROLLOFF_FILMICALU = 8,
	HDR_ROLLOFF_RPLAIN    = 9,
	HDR_ROLLOFF_REXT      = 10,
	HDR_ROLLOFF_EXPO      = 11,
	HDR_ROLLOFF_HABLE2017 = 12,
	HDR_ROLLOFF_ACES2     = 13,
	HDR_ROLLOFF_TUMBLIN   = 14,
	HDR_ROLLOFF_WARD      = 15,
	HDR_ROLLOFF_SCHLICK   = 16,
	HDR_ROLLOFF_DEVLIN    = 17,
	HDR_ROLLOFF_FILMICLOG = 18,

	/* RGB operators: the result of one channel depends on the other
	   two, so these run once per pixel rather than three times. */
	HDR_ROLLOFF_JODIE     = 19,
	HDR_ROLLOFF_ACESFIT   = 20,
	HDR_ROLLOFF_NEUTRAL   = 21,
	HDR_ROLLOFF_AGX       = 22,
	HDR_ROLLOFF_ACES2FULL = 23
};

/* Filmic Log is an RGB operator too: its desaturation cube couples the
 * channels, so it cannot be evaluated one at a time.  It already sat
 * immediately below this boundary, so it joins the block without
 * renumbering anything else. */
#define HDR_ROLLOFF_FIRST_RGB HDR_ROLLOFF_FILMICLOG
static int    hdr_rolloff_mode  = HDR_ROLLOFF_REINHARD;   /* live-switchable */
/* GT's toe and shoulder, live-switchable.  The published defaults are
 * 0.22 and 0.4; every other constant in the curve is derived from them,
 * so they are solved once per present rather than baked into the
 * shaders the way they used to be. */
/* Peak nits the frontend reports; the ACES 2.0 tables are solved for it.
 * Declared with the shared HDR state rather than beside the rest of the
 * ACES 2.0 resources, because it is written on the common path and read
 * on the desktop one - put it with the resources and the GLES build
 * compiles the writer without the declaration. */
/* ACES 2.0's GLSL uniform locations.  With the shared HDR state rather
 * than with the rest of the ACES 2.0 resources: the GLSL program is
 * built on both backends' paths, so a GLES build compiles the lookup
 * and the setter without ever seeing a desktop-only declaration. */
static GLuint hdr_aces2_lut;
static int    hdr_aces2_loc[11];
static int    hdr_aces2_loc_lut = -1;
static bool   hdr_aces2_warned_expand = false;
/* Which gamut ACES 2.0 compresses toward: 0 Rec.709, 1 P3-D65,
 * 2 Rec.2020.  The compression's whole job is to land colour on a
 * boundary, so the boundary wants to be the display's - aiming at
 * Rec.2020 on a P3 panel means it stops pulling colour in while the
 * panel is still going to clip, and P3 covers only 72% of Rec.2020. */
static int    hdr_aces2_gamut = 3;        /* 0 Rec.709, 1 P3-D65, 2 Rec.2020, 3 the display's */
static bool   hdr_aces2_display_valid;    /* hdr_aces2_display_prims hold a display */
static double hdr_aces2_display_prims[8];
/* Top of the Filmic Log encode, in stops above mid grey.  Blender's 4 is
 * sized for footage where 1.0 is a nominal white; this engine's scene
 * runs past it. */
static float  hdr_filmiclog_maxev = 4.026068811f;
/* Which of Sobotka's seven contrast curves to use, 0 = Very Low.  The
 * table is uploaded once and rebuilt when this changes. */
static int    hdr_filmiclog_contrast = 3;   /* Base */
/* Peak the tables were solved for, and the flag that they need rebuilding.
 * With the shared state because the option parser writes it and the
 * desktop resource path reads it. */
static float  hdr_aces2_peak = 0.0f;
/* The frontend's paper white, as a multiplier on the scene.  ACES 2.0
 * decides output luminance itself, so a brightness control has to act on
 * what it is looking at rather than on what it produced - scaling the
 * output would just undo its calibration. */
static float  hdr_aces2_exposure = 1.0f;
static double hdr_aces2_scales[4];
static aces2Params_t *hdr_aces2_params;

/* The GLSL twin of hdr_aces2_set_env.  Same values, and the same
 * column/row distinction: glUniformMatrix3fv reads column-major, and
 * the appearance matrices are applied on the CPU as row-vector times
 * matrix, so they go in transposed and the shader multiplies M * v. */
/* Filmic Log's three derived terms: the encode scale, the pivot where
 * mid grey lands, and the normalisation that pins scene 1.0 to 1.0.
 * All three move together when the range option changes, which is why
 * they are solved in one place rather than spelled out per backend. */
static GLuint hdr_filmic_lut;
static GLuint hdr_filmic_desat;
static void hdr_tex_delete( GLuint *tex );

/* Filmic's curve as a 256-entry texture on unit 3 - the same unit the
 * ACES 2.0 tables use, which is safe because the two modes are never
 * selected at once.  Sixteen bits where the driver takes it, eight
 * where it does not; the curve's own resampling error is 0.00026, so
 * eight bits at 0.0039 is what sets the floor there. */
static bool hdr_filmic_build( void ) {
	static unsigned short lut16[256];
	static unsigned char  lut8[256];
	int i;

	if ( hdr_filmic_lut ) {
		return true;
	}
	for ( i = 0; i < 256; i++ ) {
		double v = filmic_contrast_tables[
				( hdr_filmiclog_contrast < 0 || hdr_filmiclog_contrast > 6 )
					? 3 : hdr_filmiclog_contrast ][i];
		if ( v < 0.0 ) v = 0.0;
		if ( v > 1.0 ) v = 1.0;
		lut16[i] = (unsigned short)( v * 65535.0 + 0.5 );
		lut8[i]  = (unsigned char)( v * 255.0 + 0.5 );
	}
#ifdef BOOM3_NATIVE_RENDERERS
	if ( LR_NATIVE() ) {
		if ( !hdr_filmic_desat ) {
			/* the atlas's RGB rows as RGBA, the format every device takes */
			static unsigned short desat4[FILMIC_DESAT_W * FILMIC_DESAT_H * 4];
			int k;
			for ( k = 0; k < FILMIC_DESAT_W * FILMIC_DESAT_H; k++ ) {
				desat4[k * 4 + 0] = filmic_desat[k * 3 + 0];
				desat4[k * 4 + 1] = filmic_desat[k * 3 + 1];
				desat4[k * 4 + 2] = filmic_desat[k * 3 + 2];
				desat4[k * 4 + 3] = 65535;
			}
			hdr_filmic_desat = vkb_image_create( FILMIC_DESAT_W, FILMIC_DESAT_H, 1, 0, VKB_FORMAT_RGBA16,
					VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0 );
			if ( !hdr_filmic_desat ) {
				return false;
			}
			vkb_image_upload( hdr_filmic_desat, 0, 0, desat4, sizeof( desat4 ) );
		}
		hdr_filmic_lut = vkb_image_create( 256, 1, 1, 0, VKB_FORMAT_I16, VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0 );
		if ( !hdr_filmic_lut ) {
			hdr_tex_delete( &hdr_filmic_desat );
			return false;
		}
		vkb_image_upload( hdr_filmic_lut, 0, 0, lut16, sizeof( lut16 ) );
		return true;
	}
#endif

	/* The desaturation atlas: the cube's blue slices side by side, so this
	 * needs no 3D texture and works on GLES2 as well.  It does not depend
	 * on the contrast, so a contrast change, which rebuilds the curve,
	 * keeps the atlas already made. */
	if ( !hdr_filmic_desat ) {
		glGenTextures( 1, &hdr_filmic_desat );
		glActiveTexture( GL_TEXTURE4 );
		glBindTexture( GL_TEXTURE_2D, hdr_filmic_desat );
		/* A row of this atlas is 1089 texels of RGB - 6534 bytes at sixteen
		 * bits, 3267 at eight - and neither is a multiple of four, which is
		 * what GL_UNPACK_ALIGNMENT defaults to.  Left at four, every row
		 * after the first is read two or three bytes off, so the cube
		 * arrives sheared and returns arbitrary colours.  The curve texture
		 * never hit this: its rows are 512 and 256 bytes. */
		glPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
		while ( glGetError() != GL_NO_ERROR ) {
		}
	#ifndef HAVE_OPENGLES
		glTexImage2D( GL_TEXTURE_2D, 0, GL_RGB16, FILMIC_DESAT_W, FILMIC_DESAT_H, 0,
					  GL_RGB, GL_UNSIGNED_SHORT, filmic_desat );
		if ( glGetError() != GL_NO_ERROR )
	#endif
		{
			/* eight bits where sixteen is unavailable; the cube's own step is
			 * 1/32, so a byte still resolves it comfortably */
			static unsigned char desat8[FILMIC_DESAT_W * FILMIC_DESAT_H * 3];
			int k;
			for ( k = 0; k < FILMIC_DESAT_W * FILMIC_DESAT_H * 3; k++ ) {
				desat8[k] = (unsigned char)( filmic_desat[k] >> 8 );
			}
			while ( glGetError() != GL_NO_ERROR ) {
			}
			glTexImage2D( GL_TEXTURE_2D, 0, GL_RGB, FILMIC_DESAT_W, FILMIC_DESAT_H, 0,
						  GL_RGB, GL_UNSIGNED_BYTE, desat8 );
			if ( glGetError() != GL_NO_ERROR ) {
				glDeleteTextures( 1, &hdr_filmic_desat );
				hdr_filmic_desat = 0;
				glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
				glActiveTexture( GL_TEXTURE0 );
				return false;
			}
		}
		/* linear across red and green, and the blue mix is done in the
		 * shader - clamping stops a slice bleeding into its neighbour */
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
		glActiveTexture( GL_TEXTURE0 );
	}

	glGenTextures( 1, &hdr_filmic_lut );
	glActiveTexture( GL_TEXTURE3 );
	glBindTexture( GL_TEXTURE_2D, hdr_filmic_lut );
	while ( glGetError() != GL_NO_ERROR ) {
	}
#ifndef HAVE_OPENGLES
	if ( glCaps.core ) {
		lr_lut_r16( 256, lut16 );
	} else {
		glTexImage2D( GL_TEXTURE_2D, 0, GL_LUMINANCE16, 256, 1, 0,
					  GL_LUMINANCE, GL_UNSIGNED_SHORT, lut16 );
	}
	if ( glGetError() != GL_NO_ERROR )
#endif
	{
		while ( glGetError() != GL_NO_ERROR ) {
		}
		glTexImage2D( GL_TEXTURE_2D, 0, GL_LUMINANCE, 256, 1, 0,
					  GL_LUMINANCE, GL_UNSIGNED_BYTE, lut8 );
		if ( glGetError() != GL_NO_ERROR ) {
			glDeleteTextures( 1, &hdr_filmic_lut );
			hdr_filmic_lut = 0;
			if ( hdr_filmic_desat ) {
				glDeleteTextures( 1, &hdr_filmic_desat );
				hdr_filmic_desat = 0;
			}
			glActiveTexture( GL_TEXTURE0 );
			return false;
		}
	}
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	glActiveTexture( GL_TEXTURE0 );
	return true;
}

/*
================
hdr_filmiclog_terms

Two terms, both of which move with the range option.

out[0] is the rescale applied after the desaturation cube.  The cube has
to see the 25-stop space it was built in, always, so the range cannot act
on the encode - it acts here, taking 25 stops back down to the window the
contrast curve expects.  25/16.5 for the default four stops, which is the
1.5151515 that used to be hardcoded.

out[1] is the normalisation that pins scene 1.0 to 1.0.  It is read off
the real contrast curve rather than from the sigmoid that stood in for it
before the curve landed - the sigmoid's 1.785 against the curve's 1.602,
which is why scene 1.0 has been arriving at 1.11 rather than 1.0.
================
*/
static void hdr_filmiclog_terms( float out[2] ) {
	const double mn = -12.4739312;
	const double span = hdr_filmiclog_maxev - mn;
	const double atOne = ( 0.0 - mn ) / span;
	const double pos = atOne * (double)( FILMIC_CURVE_SIZE - 1 );
	const int    i = (int)pos < FILMIC_CURVE_SIZE - 2
					? (int)pos : FILMIC_CURVE_SIZE - 2;
	const double f = pos - (double)i;
	const float *tab = filmic_contrast_tables[
			( hdr_filmiclog_contrast < 0 || hdr_filmiclog_contrast > 6 )
				? 3 : hdr_filmiclog_contrast ];
	const double c = tab[i] + ( tab[i+1] - tab[i] ) * f;

	out[0] = (float)( 25.0 / span );
	out[1] = (float)( 1.0 / pow( c > 1e-6 ? c : 1e-6, 2.2 ) );
}

static float hdr_filmiclog_norm( void ) {
	float t[2];
	hdr_filmiclog_terms( t );
	return t[1];
}

#ifdef LR_GLSL_PASSES
static void hdr_aces2_set_uniforms( void ) {
	const aces2Params_t *p = hdr_aces2_params;
	float m[9];
	int i;

	if ( !p ) {
		return;
	}
	#define A2_MAT( loc, src ) do { \
			for ( i = 0; i < 9; i++ ) m[i] = (float)(src)[i]; \
			if ( hdr_aces2_loc[loc] >= 0 ) \
				glUniformMatrix3fv( hdr_aces2_loc[loc], 1, GL_FALSE, m ); \
		} while ( 0 )
	A2_MAT( 0, p->input.RGB_to_CAM16_c );
	A2_MAT( 1, p->input.cone_to_Aab );
	A2_MAT( 2, p->limit.Aab_to_cone );
	A2_MAT( 3, p->limit.CAM16_c_to_RGB );
	#undef A2_MAT
	if ( hdr_aces2_loc[4] >= 0 )
		glUniform4f( hdr_aces2_loc[4], (float)p->input.F_L_n, (float)p->input.cz,
			(float)p->input.inv_cz, (float)p->input.A_w_J );
	if ( hdr_aces2_loc[5] >= 0 )
		glUniform4f( hdr_aces2_loc[5], (float)p->limit.F_L_n, (float)p->limit.cz,
			(float)p->limit.inv_cz, (float)p->limit.A_w_J );
	if ( hdr_aces2_loc[6] >= 0 )
		glUniform4f( hdr_aces2_loc[6], (float)p->ts.m_2, (float)p->ts.s_2,
			(float)p->ts.g, (float)p->ts.t_1 );
	if ( hdr_aces2_loc[7] >= 0 )
		glUniform4f( hdr_aces2_loc[7], (float)p->chroma.limit_J_max,
			(float)p->chroma.model_gamma_inv, (float)p->chroma.sat, (float)p->chroma.sat_thr );
	if ( hdr_aces2_loc[8] >= 0 )
		glUniform4f( hdr_aces2_loc[8], (float)p->chroma.compr,
			(float)p->chroma.chroma_compress_scale, (float)p->gamut.mid_J,
			(float)p->gamut.focus_dist );
	if ( hdr_aces2_loc[9] >= 0 )
		glUniform4f( hdr_aces2_loc[9], (float)p->gamut.lower_hull_gamma_inv,
			(float)p->ts.forward_limit, 0.5f / (float)ACES2_LUT_WIDTH,
			hdr_aces2_exposure );
	if ( hdr_aces2_loc[10] >= 0 )
		glUniform4f( hdr_aces2_loc[10], (float)hdr_aces2_scales[0],
			(float)hdr_aces2_scales[1], (float)hdr_aces2_scales[2],
			(float)hdr_aces2_scales[3] );
	glUniform1i( hdr_aces2_loc_lut, 3 );
}
#endif /* HAVE_OPENGLES */


/* 0 means take the frontend's reported peak; anything else overrides it.
 * ACES 2.0's tone scale is parameterised by this and rebuilds when it
 * moves, so it is the one runtime variable that retargets the whole
 * transform from an SDR display to a 10000 nit one. */
static float  hdr_aces2_gui[ACES2_GUI_LUT_SIZE];
static bool   hdr_aces2_gui_ready = false;
static GLuint hdr_aces2_gui_tex = 0;
static float  hdr_peak_override = 0.0f;
static bool   hdr_peak_display;           /* doom_hdr_peak "display": the panel's reported peak */
static float  hdr_aces2_wanted_peak = 1000.0f;
static float  hdr_gt_toe        = 0.22f;
static float  hdr_gt_shoulder   = 0.40f;
static int    hdr_expand_mode   = 0;       /* 0 none, 1 per-channel inverse tonemap, 2 hue-preserving; live-switchable */

static GLuint hdr_fbo, hdr_tex, hdr_depth, hdr_prog;
/* The scene drawn into the frontend's own framebuffer and transformed in
 * place: scRGB, whose surface is a float texture that can hold the
 * linear scene, on a context with a texture barrier (ARB or NV), which
 * lets the composite read the texel it writes.  No scene target. */
static bool   hdr_inplace;
static GLuint hdr_inplace_tex;
static void ( *hdr_texture_barrier )( void );
static int    hdr_texture_barrier_probed;
static GLint  hdr_loc_tex, hdr_loc_mat, hdr_loc_parms;
static GLint  hdr_loc_bloomT, hdr_loc_bloomW, hdr_loc_bloomAmt, hdr_loc_encScale;
static GLint  hdr_loc_hal = -1;
static GLint  hdr_loc_ca = -1;
static GLint  hdr_loc_ssaa = -1;
static GLint  hdr_loc_hldesat = -1;
static GLint  hdr_loc_outenc = -1;
static GLint  hdr_loc_film = -1;
static GLint  hdr_loc_film_lut = -1;
static GLint  hdr_loc_film_desat = -1;
static GLint  hdr_loc_frame;
static GLint  hdr_loc_expand;
static GLint  hdr_loc_aces;
static GLint  hdr_loc_gt;
static unsigned hdr_frame_counter;
static GLint  hdr_bright_loc_enc;
static int    hdr_w, hdr_h;
static bool   hdr_warned_sdr, hdr_warned_narrow;
/* Halation: the red-orange bleed film gets around a bright area, from
 * light scattering off the backing behind the emulsion.  0 off.
 * With the shared HDR state rather than beside the ARB program cache,
 * because the option parser and the GLSL path both read it and neither
 * is compiled on the ARB-only side. */
static int    hdr_halation = 0;
/* Transverse chromatic aberration; 0 off.  Baked into the program with
 * the halation tint, so both share the cache key below. */
static int    hdr_chroma_ab = 0;
/* Supersampled scene with a tone-weighted resolve; 1 off, 2 = 2x2.
 * Baked into the composite with the halation tint and CA, sharing the
 * cache key: the resolve is the one place HDR and antialiasing meet,
 * and a linear average there lets a single hot sample dominate the
 * mean, which is why MSAA-style resolves fall apart under HDR. */
static int    hdr_ssaa = 1;
/* doom_particle_resolution: 0 full, 1 half, 2 auto.  Auto is half where
 * a layer of particles costs the most to blend: a supersampled scene,
 * and the floating point scene of the scene pipeline. */
static int    particle_resolution_opt = 2;
static void particle_resolution_apply( void ) {
	extern int r_particleHalfRes;
	r_particleHalfRes = particle_resolution_opt == 2
		? ( hdr_ssaa > 1 || hdr_output_active ) : particle_resolution_opt;
}
/* AgX look: 0 default, 1 Punchy - a post-transform contrast/saturation
 * grade applied only under the AgX curve, spliced at program build. */
static int    hdr_agx_look = 0;
/* Highlight hue preservation, for the curves that have none of their
 * own.  Per-channel clipping slides a saturated highlight toward
 * whichever channel survives longest; mixing toward an achromatic peak
 * by the amount that peak was compressed desaturates it along its own
 * hue instead.  The construction is the one Khronos PBR Neutral uses
 * internally, which is why it is skipped under Neutral, ACES 2.0 full
 * and AgX - they already do it, and the option surface hides the row
 * for exactly those three rather than offering a control that would do
 * nothing. */
static int    hdr_hl_desat = 0;
/* ACES 2.0 surround: 0 dark, 1 dim (the reference and prior baked
 * value), 2 average.  A change re-solves the tables. */
static int    hdr_aces2_surround = 1;
/* Bloom selection: classic keeps the measured 0.70/0.25 bright pass;
 * curve-knee derives the threshold from the active transform's own
 * knee - Neutral's 0.76 start of compression, GT's solved S0 - so
 * bloom picks exactly the pixels the curve will compress.  Curves
 * without a clean knee keep 0.70, and the option text names the two
 * that have one.  The bright pass and the curve read the same decoded
 * linear domain, which is what makes the number transplantable; with
 * dynamic-range expansion active the mapping is approximate, since
 * expansion sits between them. */
static int    hdr_bloom_select = 0;
static float  hdr_gt_s0_last = 0.55f;
static float hdr_bright_threshold( void ) {
	if ( hdr_bloom_select == 1 ) {
		if ( hdr_rolloff_mode == HDR_ROLLOFF_NEUTRAL )
			return 0.76f;
		if ( hdr_rolloff_mode == HDR_ROLLOFF_GT )
			return hdr_gt_s0_last;
	}
	return 0.70f;
}
/* Test seam: when non-negative, uploaded as env[10].xy in place of the
 * computed half-texel offsets.  The harness's --ssaa case uses it to
 * run the same spliced program as its own linear control - offsets at
 * zero make all four taps land between the texels, which under
 * GL_LINEAR is the driver's box average. */
static volatile float hdr_ssaa_env_override = -1.0f;
/* The 24-bit supersample target.  Without HDR there is no scene target
 * at all - the engine renders straight into the frontend framebuffer -
 * so supersampling needs one of its own: RGBA8 with the same depth
 * attachment the HDR target carries.  The resolve is a single LINEAR
 * tap at the 2x2 centre, which is the exact box average, and for
 * display-referred 24-bit content the box is the correct resolve - the
 * Karis weighting exists to stop linear-light hot samples dominating a
 * mean, which is a problem 24-bit content cannot have. */
static GLuint ldr_fbo = 0, ldr_tex = 0, ldr_depth = 0;

/*
   The scene targets' depth and stencil.  On desktop GL a texture, so soft
   particles can read the depth in place behind a texture barrier rather
   than from a copy; on GLES, where nothing permits that, a renderbuffer.
   Attached to the framebuffer bound for drawing.
*/
static GLuint scene_depth_attach( int w, int h ) {
	GLuint name = 0;
#ifdef HAVE_OPENGLES
	glGenRenderbuffers( 1, &name );
	glBindRenderbuffer( GL_RENDERBUFFER, name );
	glRenderbufferStorage( GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h );
	glFramebufferRenderbuffer( RARCH_GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
			GL_RENDERBUFFER, name );
#else
	glGenTextures( 1, &name );
	glBindTexture( GL_TEXTURE_2D, name );
	glTexImage2D( GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, w, h, 0, GL_DEPTH_STENCIL,
			GL_UNSIGNED_INT_24_8, NULL );
	/* sampled one texel per pixel, as the copy it stands in for */
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	glFramebufferTexture2D( RARCH_GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
			GL_TEXTURE_2D, name, 0 );
#endif
	return name;
}

static void scene_depth_delete( GLuint *name ) {
	if ( *name == 0 )
		return;
#ifdef HAVE_OPENGLES
	glDeleteRenderbuffers( 1, name );
#else
	glDeleteTextures( 1, name );
#endif
	*name = 0;
}
static int    ldr_w = 0, ldr_h = 0;
#ifdef LR_GLSL_PASSES
static GLuint ldr_prog = 0;
static GLint  ldr_loc_tex = -1;
#endif
static float  hdr_bloom_amount = 1.0f;      /* 0 = off; live-switchable */

/* bloom chain: two bands (1/4-res tight core, 1/16-res wide haze),
   each with a ping-pong pair for the separable blur */
static GLuint hdr_bloom_fbo[4], hdr_bloom_tex[4];   /* [0,1]=1/4 A/B, [2,3]=1/16 A/B */
/* Convolution bloom pyramid: level 0 at 1/4, halving to 1/128. Separate from
   the two-band buffers above so switching the option needs no reallocation. */
#define HDR_CONV_MAX 6
static GLuint hdr_conv_fbo[HDR_CONV_MAX], hdr_conv_tex[HDR_CONV_MAX];
#ifdef BOOM3_NATIVE_RENDERERS
/* the Vulkan renderer's bloom bands: the backend's target images */
static unsigned vk_conv_tex[HDR_CONV_MAX];
static unsigned vk_bloom_tex[4];   /* [0,1] 1/4 A/B, [2,3] 1/16 A/B */
static int vk_bloom_w, vk_bloom_h, vk_bloom_format = -1;
#endif
static GLuint hdr_prog_down, hdr_prog_down_karis, hdr_prog_up;
static GLint  hdr_down_k_loc_texel = -1;
#ifdef LR_ARB_PASSES
static GLuint hdr_arb_vp, hdr_arb_down, hdr_arb_down_karis, hdr_arb_up;
static GLuint hdr_arb_bright, hdr_arb_blur;
static GLuint hdr_arb_comp0, hdr_arb_comp1, hdr_arb_comp2;  /* no bloom, one band, two bands */
static int    hdr_arb_comp_mode = -1;   /* roll-off curve baked into the pair above */
static int    hdr_arb_comp_halation = -1;
static int    hdr_arb_comp_chroma = -1;
static int    hdr_arb_comp_ssaa = -1;
static int    hdr_arb_comp_agxlook = -1;
static int    hdr_arb_comp_desat = -1;
static int    hdr_arb_comp_pqout = -1;  /* halation tint baked in with it */
static int    hdr_arb_comp_expand = -1; /* whether the expansion block is in it */

/* Every program in the chain is loaded.  On this build there is no other
   chain to run, so this is a load-state flag rather than a path
   selector - the dispatch below is not conditional. */
static bool   hdr_arb_pyramid;
#endif
static GLint  hdr_down_loc_texel, hdr_up_loc_texel, hdr_up_loc_radius;
static GLint  hdr_loc_bandW;
static bool   hdr_bloom_convolution;   /* live-switchable */
/* Firefly limiter knee for the bright pass: 1 caps every extraction below
 * 1, smaller lets brightness through.  See doom_hdr_bloom_range. */
static float  hdr_bloom_firefly_knee = 1.0f;
static GLuint hdr_prog_bright, hdr_prog_blur;
/* bloom is optional: either of these disables it without disabling the
   HDR pass itself. Kept apart so a resize that rebuilds the targets
   cannot resurrect a program that failed to link. */
static bool   hdr_bloom_prog_bad, hdr_bloom_tex_bad;
static GLint  hdr_bright_loc_thresh, hdr_blur_loc_dir, hdr_bright_loc_texel;
static GLint  hdr_bright_loc_knee;
static GLint  hdr_bright_loc_ffknee = -1;
static void hdr_bind_scene( void );
static void hdr_present( GLuint dstFbo );
static void ldr_destroy_target( void );
static void ssaa_apply( int want );
extern bool ssaa_push_cvar;

#ifdef HAVE_OPENGLES
/* Tell a tiled GPU that attachments of the bound framebuffer hold nothing
 * anyone will read, so it neither writes them out at the end of the pass
 * nor loads them back at the start of the next one.  fbo is the bound
 * framebuffer's name, which decides the attachment enums (0 is the
 * default framebuffer).  GLES 2 needs EXT_discard_framebuffer. */
#ifndef HAVE_OPENGLES3
static int gles_discard_supported = -1;
#endif

static void gles_invalidate( GLuint fbo, bool color, bool depthStencil ) {
	GLenum att[3];
	GLsizei n = 0;
#ifdef HAVE_OPENGLES3
	if ( color )        att[n++] = fbo ? GL_COLOR_ATTACHMENT0 : GL_COLOR;
	if ( depthStencil ) {
		att[n++] = fbo ? GL_DEPTH_ATTACHMENT : GL_DEPTH;
		att[n++] = fbo ? GL_STENCIL_ATTACHMENT : GL_STENCIL;
	}
	if ( n )
		glInvalidateFramebuffer( GL_FRAMEBUFFER, n, att );
#else
	if ( gles_discard_supported < 0 ) {
		const char *ext = (const char *)glGetString( GL_EXTENSIONS );
		gles_discard_supported = glDiscardFramebufferEXT && ext
			&& strstr( ext, "GL_EXT_discard_framebuffer" ) != NULL;
	}
	if ( !gles_discard_supported )
		return;
	if ( color )        att[n++] = fbo ? GL_COLOR_ATTACHMENT0 : GL_COLOR_EXT;
	if ( depthStencil ) {
		att[n++] = fbo ? GL_DEPTH_ATTACHMENT : GL_DEPTH_EXT;
		att[n++] = fbo ? GL_STENCIL_ATTACHMENT : GL_STENCIL_EXT;
	}
	if ( n )
		glDiscardFramebufferEXT( GL_FRAMEBUFFER, n, att );
#endif
}
#endif

/* The framebuffer the renderer draws its views into, for
 * GLimp_EndView3D: the frontend's, a core scene target, or a VR target. */
static GLuint core_view_fbo;

static retro_log_printf_t log_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_t audio_cb;
retro_audio_sample_batch_t audio_batch_cb;
retro_environment_t environ_cb;

/* The game's own quit: the frontend is asked to close the content, and
 * its unload shuts the engine down through retro_unload_game.  Asked once;
 * the frames until then run as before. */
static bool quit_requested;

void LibRetro_RequestShutdown( void )
{
	if ( quit_requested || !environ_cb )
		return;
	quit_requested = environ_cb( RETRO_ENVIRONMENT_SHUTDOWN, NULL );
	if ( !quit_requested && log_cb )
		log_cb( RETRO_LOG_WARN, "[boom3] quit: the frontend does not close content on request\n" );
}

/* A fatal error: the engine is left as it stands until the frontend
 * unloads the game, which it is asked to do and told why.  Until then no
 * frame of the game runs. */
static bool game_failed;
/* and one while it was shut down: what is left of it cannot start again */
static bool engine_broken;

static void game_fail( const char *error )
{
	char text[512];
	size_t len;

	if ( game_failed )
		return;
	game_failed = true;
	snprintf( text, sizeof( text ), "The game had to stop: %s", error );
	idStr::RemoveColors( text );
	for ( len = strlen( text ); len && ( text[len - 1] == '\n' || text[len - 1] == ' ' ); )
		text[--len] = '\0';
	if ( log_cb )
		log_cb( RETRO_LOG_ERROR, "[boom3] %s\n", text );
	if ( environ_cb ) {
		struct retro_message msg = { text, 600 };
		environ_cb( RETRO_ENVIRONMENT_SET_MESSAGE, &msg );
	}
	LibRetro_RequestShutdown();
}
static retro_input_poll_t poll_cb;
static retro_input_state_t input_cb;
retro_perf_get_time_usec_t perf_get_time_usec = NULL;

int64_t Core_RealMicroseconds( void ) {
	return perf_get_time_usec ? (int64_t)perf_get_time_usec() : 0;
}
static bool libretro_supports_bitmasks = false;

static void audio_upload_frame(void);

#define MAX_PADS 1
/* the first port is a RetroPad until the frontend says otherwise */
static unsigned doom_devices[MAX_PADS] = { RETRO_DEVICE_JOYPAD };

// System analog stick range is -0x8000 to 0x8000
#define ANALOG_RANGE 0x8000
// Default deadzone: 15%
static int analog_deadzone = (int)(0.15f * ANALOG_RANGE);

#define GP_MAXBINDS 32


extern void Key_Event(int button, int val);
extern void Mouse_Event(int x, int y);

/* What the frontend's input was a frame ago, which the events are made from
 * the changes of.  A savestate has it too: what is held in it and is not any
 * more is let go of the frame after it was restored. */
static struct {
   uint32_t pad;          /* bit 15 = R3, so keep it unsigned/wide */
   bool     mouse[5];
   bool     kb[256];
   bool     kb_shift;
   float    look_mouse[2]; /* too small a part of a turn to be made yet: x, y */
   float    look_stick[2];
} input_seen;

typedef struct {
   struct retro_input_descriptor desc[GP_MAXBINDS];
   struct {
      char *key;
      char *com;
   } bind[GP_MAXBINDS];
} gp_layout_t;

/* Keyboard/mouse mode. Keyboard and mouse are polled unconditionally in
 * Sys_SetKeys()/Sys_SetMouse() regardless of the selected device, so this
 * mode only has to switch the joypad path off: an empty descriptor table
 * clears the frontend's remap list and the empty bind table releases all
 * JOY_* binds via gp_layout_set_bind(). */
static gp_layout_t kb_mouse = {
   {
      { 0 },
   },
   {
      { 0 },
   },
};

static const int kb_mouse_keys[5] = {
    K_MOUSE1, K_MOUSE2, K_MOUSE3, K_MOUSE4, K_MOUSE5
};

static float mouse_sensitivity = 3.0f;

extern void Char_Event(int c);

#ifdef BOOM3_VR
/* ============ VR ============ */
static idCVar vr_scale( "vr_scale", "39.37", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "Doom units per metre" );
static idCVar vr_uiDistance( "vr_uiDistance", "1.5", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "metres to the head-locked HUD/menu screen" );
static idCVar vr_uiWidth( "vr_uiWidth", "1.5", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "metres wide of the HUD/menu screen" );

static struct retro_vr_eye_state vr_eye[2] = {
	{ { -0.032f, 0, 0 }, { 0, 0, 0, 1 }, { 1, 1, 1, 1 } },
	{ {  0.032f, 0, 0 }, { 0, 0, 0, 1 }, { 1, 1, 1, 1 } } };
static struct retro_vr_controller_poses vr_hands;   /* this frame's, cleared without */
/* The menu or a loading screen is up: the frame is the UI alone, sent as a
 * screen the frontend places in the world, not as the head-tracked eyes.
 * Decided once a frame, before the map, so the map and the frame agree. */
static bool   vr_screen_mode;
static bool   vr_recenter_req = true;
static idVec3 vr_ref_pos;     /* Doom axes, metres */
static float  vr_ref_yaw;
static GLuint vr_fbo[3], vr_tex[3], vr_rbo;   /* 0 left, 1 right, 2 UI */
/* bit i: vr_fbo[i] holds last frame's picture, retired at present, and is
 * cleared by its first bind this frame (or by vr_present when nothing drew
 * into it) - a clear at the end of a frame is a pass a tiled GPU writes out
 * in full and loads back for the next one */
static unsigned vr_need_clear;
static unsigned vr_tgt_w, vr_tgt_h;           /* the eye size they were made at */
static bool   vr_targets_bad;
#endif

/* The pad layouts.  Every one reaches everything the game asks a player
 * to do - fire, reload, the flashlight, jump, crouch, sprint, zoom, both
 * weapon directions, the artifact or soul cube, the PDA, the menu and a
 * quick save - with the left stick moving and the right one looking.
 * There is no quick load: a bind is still live while the PDA is open, and
 * one slip of the thumb there would throw the game back.  Loading is in
 * the menu.
 * JOY_BTN_SOUTH/EAST/WEST/NORTH are the RetroPad's B/A/Y/X and
 * JOY_BTN_BACK its Select.  Start is sent as ESCAPE, which the game and
 * its menus already answer to. */
/* triggers as on a current shooter: aim on the left, sprint on the stick */
gp_layout_t modern = {
   {
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "Quick Save" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "Center View" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "Previous Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "Next Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "Jump" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "Crouch" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Reload" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Flashlight" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L,      "Previous Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R,      "Next Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2,     "Zoom" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2,     "Fire" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3,     "Sprint" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3,     "Artifact / Soul Cube" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "PDA" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Menu" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_X, "Strafe" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_Y, "Move" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Turn" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Look" },
      { 0 },
   },
   {
      { "JOY_DPAD_UP",       "savegame quick"   },
      { "JOY_DPAD_DOWN",     "_impulse18"       },
      { "JOY_DPAD_LEFT",     "_impulse15"       },
      { "JOY_DPAD_RIGHT",    "_impulse14"       },
      { "JOY_BTN_SOUTH",     "_moveUp"          },
      { "JOY_BTN_EAST",      "_moveDown"        },
      { "JOY_BTN_WEST",      "_impulse13"       },
      { "JOY_BTN_NORTH",     "_impulse41"       },
      { "JOY_BTN_LSHOULDER", "_impulse15"       },
      { "JOY_BTN_RSHOULDER", "_impulse14"       },
      { "JOY_TRIGGER1",      "_zoom"            },
      { "JOY_TRIGGER2",      "_attack"          },
      { "JOY_BTN_LSTICK",    "_speed"           },
      { "JOY_BTN_RSTICK",    "_impulse42"       },
      { "JOY_BTN_BACK",      "_impulse19"       },
      { 0 },
   },
};

/* the default: sprint and fire on the triggers, weapons on the shoulders */
gp_layout_t classic = {
   {
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "Quick Save" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "Center View" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "Previous Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "Next Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "Jump" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "Crouch" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Reload" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Flashlight" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L,      "Previous Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R,      "Next Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2,     "Sprint" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2,     "Fire" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3,     "Artifact / Soul Cube" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3,     "Zoom" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "PDA" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Menu" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_X, "Strafe" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_Y, "Move" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Turn" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Look" },
      { 0 },
   },
   {
      { "JOY_DPAD_UP",       "savegame quick"   },
      { "JOY_DPAD_DOWN",     "_impulse18"       },
      { "JOY_DPAD_LEFT",     "_impulse15"       },
      { "JOY_DPAD_RIGHT",    "_impulse14"       },
      { "JOY_BTN_SOUTH",     "_moveUp"          },
      { "JOY_BTN_EAST",      "_moveDown"        },
      { "JOY_BTN_WEST",      "_impulse13"       },
      { "JOY_BTN_NORTH",     "_impulse41"       },
      { "JOY_BTN_LSHOULDER", "_impulse15"       },
      { "JOY_BTN_RSHOULDER", "_impulse14"       },
      { "JOY_TRIGGER1",      "_speed"           },
      { "JOY_TRIGGER2",      "_attack"          },
      { "JOY_BTN_LSTICK",    "_impulse42"       },
      { "JOY_BTN_RSTICK",    "_zoom"            },
      { "JOY_BTN_BACK",      "_impulse19"       },
      { 0 },
   },
};

/* for a pad whose shoulder buttons are the comfortable pair: fire and
 * sprint on them, the weapons on the triggers */
gp_layout_t classic_alt = {
   {
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "Quick Save" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "Center View" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "Previous Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "Next Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "Jump" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "Crouch" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Reload" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Flashlight" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L,      "Sprint" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R,      "Fire" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2,     "Previous Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2,     "Next Weapon" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3,     "Artifact / Soul Cube" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3,     "Zoom" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "PDA" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Menu" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_X, "Strafe" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_Y, "Move" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Turn" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Look" },
      { 0 },
   },
   {
      { "JOY_DPAD_UP",       "savegame quick"   },
      { "JOY_DPAD_DOWN",     "_impulse18"       },
      { "JOY_DPAD_LEFT",     "_impulse15"       },
      { "JOY_DPAD_RIGHT",    "_impulse14"       },
      { "JOY_BTN_SOUTH",     "_moveUp"          },
      { "JOY_BTN_EAST",      "_moveDown"        },
      { "JOY_BTN_WEST",      "_impulse13"       },
      { "JOY_BTN_NORTH",     "_impulse41"       },
      { "JOY_BTN_LSHOULDER", "_speed"           },
      { "JOY_BTN_RSHOULDER", "_attack"          },
      { "JOY_TRIGGER1",      "_impulse15"       },
      { "JOY_TRIGGER2",      "_impulse14"       },
      { "JOY_BTN_LSTICK",    "_impulse42"       },
      { "JOY_BTN_RSTICK",    "_zoom"            },
      { "JOY_BTN_BACK",      "_impulse19"       },
      { 0 },
   },
};

#ifdef BOOM3_VR
/* Doom3Quest's defaults, for the headset's controllers as RetroArch hands
 * them over (Touch: right A/B are B/A, left X/Y are Y/X, grips L/R,
 * triggers L2/R2). The right stick turns and changes weapon: vr_stick(). */
gp_layout_t vr_quest = {
   {
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,  "D-Pad Left" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,    "D-Pad Up" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,  "D-Pad Down" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-Pad Right" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,     "Crouch" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,     "Jump" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,     "PDA" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,     "Artifact / Soul Cube" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R,     "Reload" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2,    "Run" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2,    "Fire" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3,    "Flashlight" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT,"Show Scores" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Menu" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Turn" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Previous / Next Weapon" },
      { 0 },
   },
   {
      { "JOY_DPAD_LEFT",     "_moveLeft"   },
      { "JOY_DPAD_RIGHT",    "_moveRight"  },
      { "JOY_DPAD_DOWN",     "_back"       },
      { "JOY_DPAD_UP",       "_forward"    },
      { "JOY_BTN_SOUTH",     "_moveDown"   },  // B (right A) = Crouch
      { "JOY_BTN_EAST",      "_moveUp"     },  // A (right B) = Jump
      { "JOY_BTN_WEST",      "_impulse19"  },  // Y (left X) = PDA
      { "JOY_BTN_NORTH",     "_impulse42"  },  // X (left Y) = Artifact / Soul Cube
      { "JOY_BTN_RSHOULDER", "_impulse13"  },  // R (right grip) = Reload
      { "JOY_TRIGGER1",      "_speed"      },  // L2 = Run
      { "JOY_TRIGGER2",      "_attack"     },  // R2 = Fire
      { "JOY_BTN_LSTICK",    "_impulse41"  },  // L3 = Flashlight
      { "JOY_BTN_BACK",      "_showscores" },
      { "JOY_BTN_START",     "_escape"     },
      { 0 },
   },
};

static idCVar vr_turnmode( "vr_turnmode", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "VR right stick: 0 snap turn, 1 smooth turn" );
static idCVar vr_turnangle( "vr_turnangle", "45", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "VR snap turn in degrees; a smooth turn goes eight times it a second (a ninth of it a frame at 72 Hz)" );
#endif

/* The renderer the doom_renderer option names, as this build runs it.  It
 * decides the context asked for, so it is read before that and kept for
 * the session: changing it needs a restart. */
static rendererKind_t libretro_renderer = R_RENDERER_ARB2;

/* the Vulkan renderer owns the frame: no GL context, no glsm, and the
 * present passes are its own */
static bool lr_vulkan( void ) {
#ifdef BOOM3_VULKAN_RENDERER
	return libretro_renderer == R_RENDERER_VULKAN;
#else
	return false;
#endif
}

static bool lr_d3d11( void ) {
#ifdef BOOM3_D3D11_RENDERER
	return libretro_renderer == R_RENDERER_D3D11;
#else
	return false;
#endif
}

static bool lr_d3d12( void ) {
#ifdef BOOM3_D3D12_RENDERER
	return libretro_renderer == R_RENDERER_D3D12;
#else
	return false;
#endif
}

static bool lr_deko3d( void ) {
#ifdef BOOM3_DEKO3D_RENDERER
	return libretro_renderer == R_RENDERER_DEKO3D;
#else
	return false;
#endif
}

static bool lr_d3d9( void ) {
#ifdef BOOM3_D3D9_RENDERER
	return libretro_renderer == R_RENDERER_D3D9;
#else
	return false;
#endif
}

static bool lr_metal( void ) {
#ifdef BOOM3_METAL_RENDERER
	return libretro_renderer == R_RENDERER_METAL;
#else
	return false;
#endif
}

/* Any renderer that draws through an API of its own: there is no GL
 * context, glsm is not set up, and the present passes are the backend's.
 * Everything that asked LR_NATIVE() because it meant "not GL" asks this. */
static bool lr_native( void ) {
	return lr_vulkan() || lr_d3d11() || lr_d3d12() || lr_deko3d() || lr_d3d9() || lr_metal();
}

/* The display transform's lookup tables are GL textures, or the Vulkan
 * backend's images under the same ids. */
static void hdr_tex_delete( GLuint *tex ) {
	if ( !*tex ) {
		return;
	}
#ifdef BOOM3_NATIVE_RENDERERS
	if ( LR_NATIVE() ) {
		vkb_image_destroy( *tex );
		*tex = 0;
		return;
	}
#endif
	glDeleteTextures( 1, tex );
	*tex = 0;
}

static retro_hw_context_type get_hw_context_type(void)
{
#ifdef BOOM3_VULKAN_RENDERER
   if (LR_VULKAN())
      return RETRO_HW_CONTEXT_VULKAN;
#endif
#ifdef BOOM3_D3D9_RENDERER
   if (LR_D3D9())
      return RETRO_HW_CONTEXT_D3D9;
#endif
#ifdef BOOM3_D3D11_RENDERER
   if (LR_D3D11())
      return RETRO_HW_CONTEXT_D3D11;
#endif
#ifdef BOOM3_D3D12_RENDERER
   if (LR_D3D12())
      return RETRO_HW_CONTEXT_D3D12;
#endif
#ifdef BOOM3_DEKO3D_RENDERER
   if (LR_DEKO3D())
      return RETRO_HW_CONTEXT_DEKO3D;
#endif
#ifdef BOOM3_METAL_RENDERER
   if (LR_METAL())
      return RETRO_HW_CONTEXT_METAL;
#endif
#ifdef HAVE_OPENGLES
#if defined(HAVE_OPENGLES_3_2)
   return RETRO_HW_CONTEXT_OPENGLES_VERSION;   // major=3, minor=2
#elif defined(HAVE_OPENGLES_3_1)
   return RETRO_HW_CONTEXT_OPENGLES_VERSION;   // major=3, minor=1
#elif defined(HAVE_OPENGLES3)
   return RETRO_HW_CONTEXT_OPENGLES3;
#else
   return RETRO_HW_CONTEXT_OPENGLES2;
#endif
#else
   /* the ES 3 renderers on the core profile of their GL version, ARB2 and
    * the ES 2 renderer on a compatibility one */
   if (libretro_renderer == R_RENDERER_ES3 || libretro_renderer == R_RENDERER_ES31)
      return RETRO_HW_CONTEXT_OPENGL_CORE;
   return RETRO_HW_CONTEXT_OPENGL;
#endif
}

#ifndef HAVE_OPENGLES
/* The desktop GL version a GLSL renderer's GLES version corresponds to;
 * 0.0 for ARB2, which takes what the frontend gives. */
static void renderer_gl_version(unsigned *major, unsigned *minor)
{
   switch (libretro_renderer)
   {
   case R_RENDERER_ES2:  *major = 2; *minor = 1; break;
   case R_RENDERER_ES3:  *major = 3; *minor = 3; break;
   case R_RENDERER_ES31: *major = 4; *minor = 3; break;
   default:              *major = 0; *minor = 0; break;
   }
}
#endif


#ifdef BOOM3_VR
/* ============ VR ============ */
#ifdef LR_GLSL_PASSES
static GLuint hdr_compile( GLenum type, const char *src ); // forward declaration
static bool ldr_program_ready( void );
#endif

/* tracking (+X right, +Y up, -Z fwd) -> Doom (+X fwd, +Y left, +Z up) */
static idVec3 vr_conv( float x, float y, float z ) {
	return idVec3( -z, -x, y );
}

static idVec3 vr_rotz( const idVec3 &v, float c, float s ) {
	return idVec3( v.x * c - v.y * s, v.x * s + v.y * c, v.z );
}

static void vr_eye_pose_doom( const retro_vr_eye_state &e, idVec3 &pos, idMat3 &axis ) {
	const float x = e.orientation[0], y = e.orientation[1];
	const float z = e.orientation[2], w = e.orientation[3];

	const idVec3 right = vr_conv(
		1 - 2 * ( y * y + z * z ),
		2 * ( x * y + w * z ),
		2 * ( x * z - w * y ) );

	const idVec3 up = vr_conv(
		2 * ( x * y - w * z ),
		1 - 2 * ( x * x + z * z ),
		2 * ( y * z + w * x ) );

	const idVec3 back = vr_conv(
		2 * ( x * z + w * y ),
		2 * ( y * z - w * x ),
		1 - 2 * ( x * x + y * y ) );

	axis = idMat3( -back, -right, up ); /* forward, left, up */
	pos  = vr_conv( e.position[0], e.position[1], e.position[2] );
}

/* An OpenXR pose (-Z forward, +Y up) in Doom axes, as an eye's. */
static void vr_pose_doom( const struct retro_vr_pose &p, idVec3 &pos, idMat3 &axis ) {
	struct retro_vr_eye_state e;
	memcpy( e.position, p.position, sizeof( e.position ) );
	memcpy( e.orientation, p.orientation, sizeof( e.orientation ) );
	vr_eye_pose_doom( e, pos, axis );
}

static void vr_head_pose_doom( const retro_vr_head_pose &h, idVec3 &pos, idMat3 &axis ) {
	const float x = h.orientation[0], y = h.orientation[1];
	const float z = h.orientation[2], w = h.orientation[3];

	const idVec3 right = vr_conv(
		1 - 2 * ( y * y + z * z ),
		2 * ( x * y + w * z ),
		2 * ( x * z - w * y ) );

	const idVec3 up = vr_conv(
		2 * ( x * y - w * z ),
		1 - 2 * ( x * x + z * z ),
		2 * ( y * z + w * x ) );

	const idVec3 back = vr_conv(
		2 * ( x * z + w * y ),
		2 * ( y * z - w * x ),
		1 - 2 * ( x * x + y * y ) );

	axis = idMat3( -back, -right, up ); /* forward, left, up */
	pos  = vr_conv( h.position[0], h.position[1], h.position[2] );
}

/* True when the frontend reports a new eye size. */
static bool vr_poll( void ) {
	struct retro_vr_frame_state fs;
	memset( &fs, 0, sizeof( fs ) );

	if ( !environ_cb( RETRO_ENVIRONMENT_GET_VR_FRAME_STATE, &fs ) )
		return false; /* keep last pose */

	memcpy( vr_eye, fs.eyes, sizeof( vr_eye ) );

	/* normalize FOV tangents to be positive */
	for ( int e = 0; e < 2; e++ )
		for ( int k = 0; k < 4; k++ )
			vr_eye[e].fov_tan[k] = fabsf( vr_eye[e].fov_tan[k] );

	const bool resized = ( fs.flags & RETRO_VR_FRAME_TARGET_RESIZED ) != 0;

	/* the hands are sampled with the eyes; a frontend without them, none */
	if ( !environ_cb( RETRO_ENVIRONMENT_GET_VR_CONTROLLER_POSES, &vr_hands ) )
		memset( &vr_hands, 0, sizeof( vr_hands ) );

	retro_vr_head_pose head;
	memset( &head, 0, sizeof( head ) );

	if ( !environ_cb( RETRO_ENVIRONMENT_GET_VR_HEAD_POSE, &head ) )
		return resized;

	if ( ( fs.flags & RETRO_VR_FRAME_RECENTERED ) || vr_recenter_req ) {
		idVec3 head_pos;
		idMat3 head_axis;

		vr_head_pose_doom( head, head_pos, head_axis );

		if ( head.flags & RETRO_VR_HEAD_POSE_POSITION_VALID )
			vr_ref_pos = head_pos;

		if ( head.flags & RETRO_VR_HEAD_POSE_ORIENTATION_VALID )
			vr_ref_yaw = atan2f( head_axis[0].y, head_axis[0].x );

		vr_recenter_req = false;
	}
	return resized;
}

static void Cmd_VRRecenter_f( const idCmdArgs &args ) { vr_recenter_req = true; }

/* Turning the option off leaves VR at the next frame; until then the
 * renderer has to keep matching vr_present. */
/* Not while the eye targets have failed: the renderer then draws flat until
 * vr_update leaves VR on the next frame. */
bool VR_Active( void ) { return vr_active && !vr_targets_bad; }

/* The game's view supplies body position and yaw (mouse/stick turning).
 * The head supplies everything else, relative to the recenter reference,
 * rotated by (gameYaw - referenceYaw) so "forward at recenter" == game forward. */
void VR_GetEyeRenderView( int eye, const renderView_t *game, renderView_t *out, float fovTan[4] ) {
	idVec3 p; idMat3 a;
	vr_eye_pose_doom( vr_eye[eye], p, a );
	const float d = atan2f( game->viewaxis[0].y, game->viewaxis[0].x ) - vr_ref_yaw;
	const float c = cosf( d ), s = sinf( d );
	*out = *game;
	out->vieworg  = game->vieworg + vr_rotz( ( p - vr_ref_pos ) * vr_scale.GetFloat(), c, s );
	out->viewaxis = idMat3( vr_rotz( a[0], c, s ), vr_rotz( a[1], c, s ), vr_rotz( a[2], c, s ) );
	memcpy( fovTan, vr_eye[eye].fov_tan, 4 * sizeof( float ) );
	out->fov_x = RAD2DEG( 2.0f * atanf( Max( fovTan[0], fovTan[1] ) ) );   /* conservative cull cover */
	out->fov_y = RAD2DEG( 2.0f * atanf( Max( fovTan[2], fovTan[3] ) ) );
}

/* A hand: tracked by the headset, no controller. */
static bool vr_hand_bare( const struct retro_vr_hand_state &h ) {
	const uint32_t need = RETRO_VR_POSE_ORIENTATION_VALID | RETRO_VR_POSE_POSITION_VALID;
	if ( !( h.flags & RETRO_VR_HAND_ACTIVE ) || !( h.flags & RETRO_VR_HAND_JOINTS ) )
		return false;
	return ( h.flags & RETRO_VR_HAND_JOINTS_OPTICAL ) || ( h.grip.flags & need ) != need;
}

/* A bare hand's grip. */
static bool vr_hand_joint_grip( const struct retro_vr_hand_state &h, bool left, struct retro_vr_pose &out ) {
	const uint32_t need = RETRO_VR_POSE_ORIENTATION_VALID | RETRO_VR_POSE_POSITION_VALID;
	const struct retro_vr_pose &palm = h.joints[ RETRO_VR_HAND_JOINT_PALM ].pose;
	if ( ( palm.flags & need ) != need )
		return false;
	/* q * r, r a quarter turn about the joint's Z: +90 degrees on the
	 * right (new +X = +Y, new +Y = -X), -90 on the left (new +X = -Y,
	 * new +Y = +X).  r = (0, 0, sin(t/2), cos(t/2)) as (x, y, z, w). */
	const float x = palm.orientation[0], y = palm.orientation[1];
	const float z = palm.orientation[2], w = palm.orientation[3];
	const float k = 0.70710678f;
	const float sz = left ? -k : k;
	out = palm;
	out.orientation[0] = k * x + sz * y;
	out.orientation[1] = k * y - sz * x;
	out.orientation[2] = k * z + sz * w;
	out.orientation[3] = k * w - sz * z;
	return true;
}

bool VR_GetHandPose( int hand, bool aim, const idVec3 &viewOrigin, const idMat3 &viewAxis,
		idVec3 &origin, idMat3 &axis ) {
	const uint32_t need = RETRO_VR_POSE_ORIENTATION_VALID | RETRO_VR_POSE_POSITION_VALID;
	/* libretro numbers the hands left first */
	const struct retro_vr_hand_state &h = vr_hands.hands[ hand ? RETRO_VR_HAND_LEFT : RETRO_VR_HAND_RIGHT ];
	struct retro_vr_pose bare;
	const struct retro_vr_pose *p = aim ? &h.aim : &h.grip;
	if ( !vr_active || !( h.flags & RETRO_VR_HAND_ACTIVE ) )
		return false;
	if ( ( p->flags & need ) != need ) {
		if ( !vr_hand_bare( h ) || !vr_hand_joint_grip( h, hand != 0, bare ) )
			return false;
		p = &bare;
	}

	idVec3 pos; idMat3 a;
	vr_pose_doom( *p, pos, a );
	const float d = atan2f( viewAxis[0].y, viewAxis[0].x ) - vr_ref_yaw;
	const float c = cosf( d ), s = sinf( d );
	origin = viewOrigin + vr_rotz( ( pos - vr_ref_pos ) * vr_scale.GetFloat(), c, s );
	axis   = idMat3( vr_rotz( a[0], c, s ), vr_rotz( a[1], c, s ), vr_rotz( a[2], c, s ) );
	return true;
}

#ifdef HAVE_OPENGLES3
/* GLES 3 draws both eyes in one pass with GL_OVR_multiview2: vr_tex[0] holds
 * the eyes and vr_tex[2] the UI, each a 2-layer array (layer = eye), sharing
 * the depth/stencil array vr_depth.  The renderer's programs are all 2-view,
 * so the UI target has two layers as well; both get the same picture. */
static GLuint vr_depth;
static GLuint vr_read_fbo, vr_read_restore;   /* VR_BeginLayerRead */
static GLuint vr_blit_fbo;                     /* VR_CopyLayerRead's destination */
static bool   vr_read_redirected;             /* restore vr_read_restore, which may be 0 */

static void vr_destroy_targets( void ) {
	for ( int i = 0; i < 3; i++ ) {
		if ( vr_fbo[i] ) glDeleteFramebuffers( 1, &vr_fbo[i] );
		if ( vr_tex[i] ) glDeleteTextures( 1, &vr_tex[i] );
		vr_fbo[i] = vr_tex[i] = 0;
	}
	if ( vr_depth ) glDeleteTextures( 1, &vr_depth );
	vr_depth = 0;
	if ( vr_read_fbo ) glDeleteFramebuffers( 1, &vr_read_fbo );
	vr_read_fbo = 0;
	if ( vr_blit_fbo ) glDeleteFramebuffers( 1, &vr_blit_fbo );
	vr_blit_fbo = 0;
}

static void vr_clear_target( int i );

static void vr_clear_targets( void ) {
	vr_need_clear = 0;
	glDisable( GL_SCISSOR_TEST );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	for ( int i = 0; i < 3; i += 2 ) {
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, vr_fbo[i] );   /* clears every view */
		glClearColor( 0, 0, 0, i == 2 ? 0.0f : 1.0f );   /* UI starts transparent */
		glClear( GL_COLOR_BUFFER_BIT );
	}
}

static GLuint vr_make_array( GLenum format ) {
	GLuint tex;
	glGenTextures( 1, &tex );
	glBindTexture( GL_TEXTURE_2D_ARRAY, tex );
	glTexStorage3D( GL_TEXTURE_2D_ARRAY, 1, format, vr_eye_w, vr_eye_h, 2 );
	glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	glBindTexture( GL_TEXTURE_2D_ARRAY, 0 );
	return tex;
}

static bool vr_ensure_targets( void ) {
	if ( vr_fbo[0] && vr_tgt_w == vr_eye_w && vr_tgt_h == vr_eye_h ) return true;
	vr_destroy_targets();   /* none yet, or made for another eye size */
	if ( vr_targets_bad ) return false;
	const char *ext = (const char *)glGetString( GL_EXTENSIONS );
	if ( !glFramebufferTextureMultiviewOVR || !ext || !strstr( ext, "GL_OVR_multiview2" ) ) {
		if ( log_cb ) log_cb( RETRO_LOG_ERROR, "[boom3] VR: GL_OVR_multiview2 is not available\n" );
		vr_targets_bad = true;
		return false;
	}
	vr_depth = vr_make_array( GL_DEPTH24_STENCIL8 );
	for ( int i = 0; i < 3; i += 2 ) {
		vr_tex[i] = vr_make_array( GL_RGBA8 );
		glGenFramebuffers( 1, &vr_fbo[i] );
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, vr_fbo[i] );
		glFramebufferTextureMultiviewOVR( RARCH_GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, vr_tex[i], 0, 0, 2 );
		glFramebufferTextureMultiviewOVR( RARCH_GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, vr_depth, 0, 0, 2 );
		if ( glCheckFramebufferStatus( RARCH_GL_FRAMEBUFFER ) != GL_FRAMEBUFFER_COMPLETE ) {
			if ( log_cb ) log_cb( RETRO_LOG_ERROR, "[boom3] VR: multiview target %d incomplete\n", i );
			vr_destroy_targets();
			vr_targets_bad = true;
			return false;
		}
	}
	vr_tgt_w = vr_eye_w;
	vr_tgt_h = vr_eye_h;
	vr_clear_targets();
	return true;
}

void VR_BindTargetForView( int vrView ) {
	if ( !vr_ensure_targets() ) return;
	/* 3 is both eyes at once; 1 and 2 are not drawn separately here */
	const int i = vrView != 0 ? 0 : 2;
	if ( vr_need_clear & ( 1u << i ) )
		vr_clear_target( i );   /* binds it */
	else
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, vr_fbo[i] );
	core_view_fbo = vr_fbo[i];
}

/* Reads from a multiview framebuffer are errors, so point the read binding
 * at one layer of whichever target is being drawn.  Not ours: left alone. */

void VR_BeginLayerRead( int layer ) {
	/* the target being drawn, as bound here; not asked of GL, which
	 * syncs threaded drivers on every copy */
	const GLuint draw = core_view_fbo;
	vr_read_redirected = false;
	for ( int i = 0; i < 3; i += 2 ) {
		if ( vr_fbo[i] && (GLuint)draw == vr_fbo[i] ) {
			if ( !vr_read_fbo ) glGenFramebuffers( 1, &vr_read_fbo );
			glBindFramebuffer( GL_READ_FRAMEBUFFER, vr_read_fbo );
			glFramebufferTextureLayer( GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, vr_tex[i], 0, layer );
			vr_read_restore = (GLuint)draw;
			vr_read_redirected = true;
			return;
		}
	}
}

void VR_BeginSceneRead( void ) {
	/* the core binds draw and read together (GL_FRAMEBUFFER) */
	const GLuint read = core_view_fbo;
	vr_read_redirected = false;
	if ( !vr_fbo[0] || !vr_tex[0] )
		return;
	if ( !vr_read_fbo ) glGenFramebuffers( 1, &vr_read_fbo );
	glBindFramebuffer( GL_READ_FRAMEBUFFER, vr_read_fbo );
	glFramebufferTextureLayer( GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, vr_tex[0], 0, 0 );
	/* back to whatever was bound for reading, the frontend's 0 included */
	vr_read_restore = (GLuint)read;
	vr_read_redirected = true;
}

/* A copy from the layer VR_BeginLayerRead selected into level 0 of the
 * bound 2D texture tex.  Some drivers take a copy from layer 0 whatever
 * layer is attached, so it is a blit, which reads the layer it is given. */
void VR_CopyLayerRead( unsigned int tex, int x, int y, int w, int h, int dstX, int dstY ) {
	if ( !vr_read_redirected ) {
		glCopyTexSubImage2D( GL_TEXTURE_2D, 0, dstX, dstY, x, y, w, h );
		return;
	}
	if ( !vr_blit_fbo ) glGenFramebuffers( 1, &vr_blit_fbo );
	glBindFramebuffer( GL_DRAW_FRAMEBUFFER, vr_blit_fbo );
	glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, (GLuint)tex, 0 );
	/* a blit is scissored like a draw; the renderer draws with it on */
	glDisable( GL_SCISSOR_TEST );
	glBlitFramebuffer( x, y, x + w, y + h, dstX, dstY, dstX + w, dstY + h,
			GL_COLOR_BUFFER_BIT, GL_NEAREST );
	glEnable( GL_SCISSOR_TEST );
	glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0 );
	glBindFramebuffer( GL_DRAW_FRAMEBUFFER, vr_read_restore );
}

void VR_EndLayerRead( void ) {
	if ( vr_read_redirected ) {
		glBindFramebuffer( GL_READ_FRAMEBUFFER, vr_read_restore );
		vr_read_redirected = false;
	}
}

/* Multiview targets and programs need GL_OVR_multiview2; without it VR is
 * refused rather than entered. */
static bool vr_multiview_supported( void ) {
	const char *ext = (const char *)glGetString( GL_EXTENSIONS );
	return glFramebufferTextureMultiviewOVR && ext && strstr( ext, "GL_OVR_multiview2" ) != NULL;
}
#else
static void vr_destroy_targets( void ) {
	for ( int i = 0; i < 3; i++ ) {
		if ( vr_fbo[i] ) glDeleteFramebuffers( 1, &vr_fbo[i] );
		if ( vr_tex[i] ) glDeleteTextures( 1, &vr_tex[i] );
		vr_fbo[i] = vr_tex[i] = 0;
	}
	if ( vr_rbo ) glDeleteRenderbuffers( 1, &vr_rbo );
	vr_rbo = 0;
}

static void vr_clear_target( int i );

static void vr_clear_targets( void ) {
	vr_need_clear = 0;
	glDisable( GL_SCISSOR_TEST );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	for ( int i = 0; i < 3; i++ ) {
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, vr_fbo[i] );
		glClearColor( 0, 0, 0, i == 2 ? 0.0f : 1.0f );   /* UI starts transparent */
		glClear( GL_COLOR_BUFFER_BIT );
	}
}

static bool vr_ensure_targets( void ) {
	if ( vr_fbo[0] && vr_tgt_w == vr_eye_w && vr_tgt_h == vr_eye_h ) return true;
	vr_destroy_targets();   /* none yet, or made for another eye size */
	if ( vr_targets_bad ) return false;
	/* one depth/stencil shared by all three: every 3D view clears it first */
	glGenRenderbuffers( 1, &vr_rbo );
	glBindRenderbuffer( GL_RENDERBUFFER, vr_rbo );
	glRenderbufferStorage( GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, vr_eye_w, vr_eye_h );
	for ( int i = 0; i < 3; i++ ) {
		glGenTextures( 1, &vr_tex[i] );
		glBindTexture( GL_TEXTURE_2D, vr_tex[i] );
#ifdef HAVE_OPENGLES
		glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA,  vr_eye_w, vr_eye_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL );
#else
		glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, vr_eye_w, vr_eye_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL );
#endif
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		glGenFramebuffers( 1, &vr_fbo[i] );
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, vr_fbo[i] );
		glFramebufferTexture2D( RARCH_GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, vr_tex[i], 0 );
		glFramebufferRenderbuffer( RARCH_GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, vr_rbo );
		if ( glCheckFramebufferStatus( RARCH_GL_FRAMEBUFFER ) != GL_FRAMEBUFFER_COMPLETE ) {
			if ( log_cb ) log_cb( RETRO_LOG_ERROR, "[boom3] VR: eye target %d incomplete\n", i );
			vr_destroy_targets();
			vr_targets_bad = true;
			return false;
		}
	}
	vr_tgt_w = vr_eye_w;
	vr_tgt_h = vr_eye_h;
	vr_clear_targets();
	return true;
}

void VR_BindTargetForView( int vrView ) {
	if ( !vr_ensure_targets() ) return;
	const int i = vrView == 1 ? 0 : vrView == 2 ? 1 : 2;
	if ( vr_need_clear & ( 1u << i ) )
		vr_clear_target( i );   /* binds it */
	else
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, vr_fbo[i] );
	core_view_fbo = vr_fbo[i];
}

#endif

/* One target cleared as vr_clear_targets clears it, bound afterwards.  The
 * scissor is put back on: the backends keep it enabled. */
static void vr_clear_target( int i ) {
	glBindFramebuffer( RARCH_GL_FRAMEBUFFER, vr_fbo[i] );   /* every view of a multiview target */
	glDisable( GL_SCISSOR_TEST );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glClearColor( 0, 0, 0, i == 2 ? 0.0f : 1.0f );   /* UI starts transparent */
	glClear( GL_COLOR_BUFFER_BIT );
	glEnable( GL_SCISSOR_TEST );
	vr_need_clear &= ~( 1u << i );
}

/* After present: nothing reads the targets again until they are drawn, so
 * a tiled GPU need not keep them, and each is cleared at its first bind. */
static void vr_retire_targets( void ) {
	for ( int i = 0; i < 3; i++ ) {
		if ( !vr_fbo[i] )
			continue;
#ifdef HAVE_OPENGLES
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, vr_fbo[i] );
		gles_invalidate( vr_fbo[i], true, true );
#endif
		vr_need_clear |= 1u << i;
	}
}

/* A target present reads that no view drew into this frame holds what a
 * clear leaves, as before. */
static void vr_clear_undrawn_targets( void ) {
	for ( int i = 0; i < 3; i++ )
		if ( vr_fbo[i] && ( vr_need_clear & ( 1u << i ) ) )
			vr_clear_target( i );
}

/* Pixel rect of the head-locked HUD/menu screen inside one eye. A point straight
 * ahead at distance D is seen at +-(ipd/2)/D from each eye's forward axis. */
static void vr_ui_rect( int eye, int *x, int *y, int *w, int *h ) {
	const float *t = vr_eye[eye].fov_tan;
	const float D  = Max( vr_uiDistance.GetFloat(), 0.2f );
	const float hw = 0.5f * vr_uiWidth.GetFloat() / D;
	const float hh = hw * (float)vr_eye_h / (float)vr_eye_w;
	idVec3 p0, p1; idMat3 a;
	vr_eye_pose_doom( vr_eye[0], p0, a );
	vr_eye_pose_doom( vr_eye[1], p1, a );
	const float cx = ( eye == 0 ? 0.5f : -0.5f ) * ( p1 - p0 ).Length() / D;
	const float sx = (float)vr_eye_w / ( t[0] + t[1] ), sy = (float)vr_eye_h / ( t[2] + t[3] );
	*x = (int)( ( cx - hw + t[0] ) * sx );   *w = (int)( 2.0f * hw * sx );
	*y = (int)( ( -hh + t[3] ) * sy );       *h = (int)( 2.0f * hh * sy );
}

#ifdef BOOM3_VR
/* The game's screen fade, for the eyes: VR_SetScreenFade. */
static float vr_fade[4];

void VR_SetScreenFade( const float rgba[4] ) {
	for ( int i = 0; i < 4; i++ )
		vr_fade[i] = rgba[i];
	if ( vr_fade[3] > 1.0f ) vr_fade[3] = 1.0f;
}

/* Fills the eye with the fade's premultiplied colour and gives the share
 * of the picture to keep; -1 with no fade. */
static float vr_fade_eye( int eye ) {
	const float a = vr_fade[3];
	if ( a <= 0.0f )
		return -1.0f;
	glEnable( GL_SCISSOR_TEST );
	glScissor( eye * vr_eye_w, 0, vr_eye_w, vr_eye_h );
	glClearColor( vr_fade[0] * a, vr_fade[1] * a, vr_fade[2] * a, 1.0f );
	glClear( GL_COLOR_BUFFER_BIT );
	glDisable( GL_SCISSOR_TEST );
	return 1.0f - a;
}

/* The game sets it again each frame it fades. */
static void vr_fade_done( void ) {
	vr_fade[3] = 0.0f;
}
#endif


/* keep >= 0: the eyes under a screen fade - the target already holds the
 * fade's premultiplied colour, and the picture adds in at keep (1 - alpha). */
static void quad_draw( GLuint tex, bool blend, float keep = -1.0f )
{
	glDisable( GL_DEPTH_TEST );

	if ( keep >= 0.0f ) {
		glEnable( GL_BLEND );
		glBlendColor( 0, 0, 0, keep );
		glBlendFunc( GL_CONSTANT_ALPHA, GL_ONE );
	}
	else if ( blend ) {
		glEnable( GL_BLEND );
		glBlendFunc( GL_ONE, GL_ONE_MINUS_SRC_ALPHA );
	}
	else {
		glDisable( GL_BLEND );
	}

	glDisable( GL_CULL_FACE );

#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
	ldr_program_ready();

	if ( ldr_prog ) {

		glUseProgram( ldr_prog );
		glActiveTexture( GL_TEXTURE0 );
		glBindTexture( GL_TEXTURE_2D, tex );
		if ( ldr_loc_tex >= 0 )
			glUniform1i( ldr_loc_tex, 0 );

		lr_present_geometry( true );
		glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, 0 );
		glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );
		glDisableVertexAttribArray( 0 );
		glBindBuffer( GL_ARRAY_BUFFER, 0 );
		glUseProgram( 0 );
	}
	} else
#endif
	{
#ifdef LR_ARB_PASSES
	if ( qglBindProgramARB ) {
		glDisable( GL_FRAGMENT_PROGRAM_ARB );
		glDisable( GL_VERTEX_PROGRAM_ARB );
	}

	glActiveTexture( GL_TEXTURE1 );
	glDisable( GL_TEXTURE_2D );
	glActiveTexture( GL_TEXTURE0 );
	glEnable( GL_TEXTURE_2D );
	glBindTexture( GL_TEXTURE_2D, tex );
	qglTexEnvi( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE );

	qglMatrixMode( GL_PROJECTION );
	qglPushMatrix();
	qglLoadIdentity();

	qglMatrixMode( GL_MODELVIEW );
	qglPushMatrix();
	qglLoadIdentity();

	qglColor4f( 1.f, 1.f, 1.f, 1.f );

	qglBegin( GL_QUADS );
	qglTexCoord2f( 0.f, 0.f ); qglVertex2f( -1.f, -1.f );
	qglTexCoord2f( 1.f, 0.f ); qglVertex2f(  1.f, -1.f );
	qglTexCoord2f( 1.f, 1.f ); qglVertex2f(  1.f,  1.f );
	qglTexCoord2f( 0.f, 1.f ); qglVertex2f( -1.f,  1.f );
	qglEnd();

	qglMatrixMode( GL_PROJECTION );
	qglPopMatrix();

	qglMatrixMode( GL_MODELVIEW );
	qglPopMatrix();

	glDisable( GL_TEXTURE_2D );

#endif
	}

	glDisable( GL_BLEND );
}

#ifdef HAVE_OPENGLES3
static GLuint vr_layer_prog = 0;
static GLint  vr_layer_loc_tex = -1, vr_layer_loc_layer = -1;

#if defined(BOOM3_VR) && defined(HAVE_OPENGLES3)
/* the VR layer present's program; see hdr_programs_ready */
static bool vr_layer_program_ready( void ) {
	if ( vr_layer_prog ) {
		return true;
	}
	static const char vs[] =
		"#version 300 es\n"
		"in vec2 aPos;\n"
		"out vec2 vUV;\n"
		"void main() {\n"
		"  vUV = aPos * 0.5 + 0.5;\n"
		"  gl_Position = vec4(aPos, 0.0, 1.0);\n"
		"}\n";

	static const char fs[] =
		"#version 300 es\n"
		"precision mediump float;\n"
		"precision mediump sampler2DArray;\n"
		"in vec2 vUV;\n"
		"uniform sampler2DArray uTex;\n"
		"uniform float uLayer;\n"
		"out vec4 fragColor;\n"
		"void main() { fragColor = texture(uTex, vec3(vUV, uLayer)); }\n";

	GLuint v = hdr_compile( GL_VERTEX_SHADER, vs );
	GLuint f = hdr_compile( GL_FRAGMENT_SHADER, fs );

	if ( v && f ) {
		vr_layer_prog = glCreateProgram();
		glAttachShader( vr_layer_prog, v );
		glAttachShader( vr_layer_prog, f );
		glBindAttribLocation( vr_layer_prog, 0, "aPos" );
		glLinkProgram( vr_layer_prog );
		R_ProgramBuilt( false );
		vr_layer_loc_tex   = glGetUniformLocation( vr_layer_prog, "uTex" );
		vr_layer_loc_layer = glGetUniformLocation( vr_layer_prog, "uLayer" );
	}

	if ( v )
		glDeleteShader( v );
	if ( f )
		glDeleteShader( f );
	return vr_layer_prog != 0;
}
#endif

/* quad_draw for one layer of a 2D array texture */
static void quad_draw_layer( GLuint tex, int layer, bool blend, float keep = -1.0f )
{
	glDisable( GL_DEPTH_TEST );
	if ( keep >= 0.0f ) {
		glEnable( GL_BLEND );
		glBlendColor( 0, 0, 0, keep );
		glBlendFunc( GL_CONSTANT_ALPHA, GL_ONE );
	}
	else if ( blend ) {
		glEnable( GL_BLEND );
		glBlendFunc( GL_ONE, GL_ONE_MINUS_SRC_ALPHA );
	}
	else {
		glDisable( GL_BLEND );
	}
	glDisable( GL_CULL_FACE );

	vr_layer_program_ready();

	if ( vr_layer_prog ) {

		glUseProgram( vr_layer_prog );
		glActiveTexture( GL_TEXTURE0 );
		glBindTexture( GL_TEXTURE_2D_ARRAY, tex );
		if ( vr_layer_loc_tex >= 0 )
			glUniform1i( vr_layer_loc_tex, 0 );
		if ( vr_layer_loc_layer >= 0 )
			glUniform1f( vr_layer_loc_layer, (float)layer );

		lr_present_geometry( true );
		glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, 0 );
		glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );
		glDisableVertexAttribArray( 0 );
		glBindBuffer( GL_ARRAY_BUFFER, 0 );
		glBindTexture( GL_TEXTURE_2D_ARRAY, 0 );
		glUseProgram( 0 );
	}

	glDisable( GL_BLEND );
}

static void vr_present( GLuint dstFbo ) {
	int eye, x, y, w, h;
	if ( !vr_ensure_targets() ) return;
	vr_clear_undrawn_targets();
	glBindFramebuffer( RARCH_GL_FRAMEBUFFER, dstFbo );
	glDisable( GL_STENCIL_TEST );
	glDepthMask( GL_FALSE );
	glDisable( GL_SCISSOR_TEST );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glClearColor( 0, 0, 0, 1 );
	glClear( GL_COLOR_BUFFER_BIT );                       /* alpha = 1 for the compositor */
#ifdef HAVE_OPENGLES
	gles_invalidate( dstFbo, false, true );               /* the frontend never reads our depth */
#endif
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE );   /* leave it at 1 */
	if ( vr_screen_mode ) {
		/* the UI alone, the whole of the map's one view */
		glViewport( 0, 0, vr_eye_w, vr_eye_h );
		quad_draw_layer( vr_tex[2], 0, true );
		glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		glDepthMask( GL_TRUE );
		vr_retire_targets();
		return;
	}
	for ( eye = 0; eye < 2; eye++ ) {
		glViewport( eye * vr_eye_w, 0, vr_eye_w, vr_eye_h );
		quad_draw_layer( vr_tex[0], eye, false, vr_fade_eye( eye ) );
	}
	vr_fade_done();
	glEnable( GL_SCISSOR_TEST );
	for ( eye = 0; eye < 2; eye++ ) {
		vr_ui_rect( eye, &x, &y, &w, &h );
		glScissor( eye * vr_eye_w, 0, vr_eye_w, vr_eye_h );
		glViewport( eye * vr_eye_w + x, y, w, h );
		quad_draw_layer( vr_tex[2], eye, true );
	}
	glDisable( GL_SCISSOR_TEST );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glDepthMask( GL_TRUE );

	vr_retire_targets();                                  /* cleared at their next first bind */
}
#else
static void vr_present( GLuint dstFbo ) {
	int eye, x, y, w, h;
	if ( !vr_ensure_targets() ) return;
	vr_clear_undrawn_targets();
	glBindFramebuffer( RARCH_GL_FRAMEBUFFER, dstFbo );
	glDisable( GL_STENCIL_TEST );
	glDepthMask( GL_FALSE );
	glDisable( GL_SCISSOR_TEST );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glClearColor( 0, 0, 0, 1 );
	glClear( GL_COLOR_BUFFER_BIT );                       /* alpha = 1 for the compositor */
#ifdef HAVE_OPENGLES
	gles_invalidate( dstFbo, false, true );               /* the frontend never reads our depth */
#endif
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE );   /* leave it at 1 */
	if ( vr_screen_mode ) {
		/* the UI alone, the whole of the map's one view */
		glViewport( 0, 0, vr_eye_w, vr_eye_h );
		quad_draw( vr_tex[2], true );
		glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		glDepthMask( GL_TRUE );
		vr_retire_targets();
		return;
	}
	for ( eye = 0; eye < 2; eye++ ) {
		glViewport( eye * vr_eye_w, 0, vr_eye_w, vr_eye_h );
		quad_draw( vr_tex[eye], false, vr_fade_eye( eye ) );
	}
	vr_fade_done();
	glEnable( GL_SCISSOR_TEST );
	for ( eye = 0; eye < 2; eye++ ) {
		vr_ui_rect( eye, &x, &y, &w, &h );
		glScissor( eye * vr_eye_w, 0, vr_eye_w, vr_eye_h );
		glViewport( eye * vr_eye_w + x, y, w, h );
		quad_draw( vr_tex[2], true );
	}
	glDisable( GL_SCISSOR_TEST );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glDepthMask( GL_TRUE );

	vr_retire_targets();                                  /* cleared at their next first bind */
}

#endif

static bool vr_send_map( unsigned ew, unsigned eh, unsigned *rec_w, unsigned *rec_h ) {
	struct retro_video_views views;
	struct retro_video_view view[2];

	memset( &views, 0, sizeof( views ) );
	memset( view, 0, sizeof( view ) );

	view[0].x = 0;          view[0].y = 0;
	view[0].width  = ew;    view[0].height = eh;
	view[0].screen = 0;     view[0].eye = RETRO_VIDEO_VIEW_EYE_LEFT;

	view[1].x = ew;         view[1].y = 0;
	view[1].width  = ew;    view[1].height = eh;
	view[1].screen = 0;     view[1].eye = RETRO_VIDEO_VIEW_EYE_RIGHT;

	views.views           = view;
	views.num_views       = 2;
	views.flags           = RETRO_VIDEO_VIEWS_FLAG_TRACKED;
	if ( vr_screen_mode ) {
		/* a screen, which the frontend puts in the world: the menu and the
		 * loading screens stay put while the head moves.  The UI is drawn
		 * in the 640x480 virtual space, so it is shown 4:3. */
		view[0].eye          = RETRO_VIDEO_VIEW_EYE_NONE;
		view[0].aspect_ratio = 4.0f / 3.0f;
		views.num_views      = 1;
		views.flags          = 0;
	}
	views.reference_space = RETRO_VR_REFERENCE_SPACE_LOCAL;

	if ( !environ_cb( RETRO_ENVIRONMENT_SET_VIDEO_VIEWS, &views ) )
		return false;
	*rec_w = views.recommended_view_width;
	*rec_h = views.recommended_view_height;
	return true;
}

/* Only a sent map returns the recommended eye size, so the last size is
 * sent first and corrected. */
static bool vr_request_session( void ) {
	unsigned ew = vr_eye_w ? vr_eye_w : 1024;
	unsigned eh = vr_eye_h ? vr_eye_h : 1024;
	unsigned rw = 0, rh = 0;

	if ( !vr_send_map( ew, eh, &rw, &rh ) )
		return false;
	if ( rw && rh && ( rw != ew || rh != eh ) ) {
		ew = rw;
		eh = rh;
		if ( !vr_send_map( ew, eh, &rw, &rh ) )
			return false;
	}
	vr_eye_w = ew;
	vr_eye_h = eh;
	return true;
}

static void vr_clear_map( void ) {
	struct retro_video_views views;

	memset( &views, 0, sizeof( views ) );
	environ_cb( RETRO_ENVIRONMENT_SET_VIDEO_VIEWS, &views );
}

/* The frame is 2*eye_w x eye_h in VR.  A runtime AV info reinits video,
 * which runs context_reset. */
static void vr_send_av_info( void ) {
	struct retro_system_av_info av;

	memset( &av, 0, sizeof( av ) );
	retro_get_system_av_info( &av );
	environ_cb( RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av );
}

/* The engine's "screen": one eye while VR is active. */
static void vr_set_screen( int w, int h, int ssaa ) {
	scr_width  = w;
	scr_height = h;
	glConfig.vidWidth  = glConfig.winWidth  = w * ssaa;
	glConfig.vidHeight = glConfig.winHeight = h * ssaa;
}

static void vr_gl_begin( void ) {
	if ( !libretro_shared_context )
		glsm_ctl( GLSM_CTL_STATE_BIND, NULL );
}

static void vr_gl_end( void ) {
	if ( !libretro_shared_context )
		glsm_ctl( GLSM_CTL_STATE_UNBIND, NULL );
}

/* How long a lost headset is waited for before going flat.  A video reinit
 * restarts the headset session, and leaving VR changes the geometry, which
 * reinits again. */
#define VR_HOLD_SECONDS 5

struct vr_hold {
	bool     active;
	unsigned missing;   /* frames without HMD while active */
};

enum vr_hold_step {
	VR_HOLD_FLAT = 0,
	VR_HOLD_ENTER,
	VR_HOLD_TRACK,
	VR_HOLD_WAIT,       /* active, HMD missing: repeat the last frame */
	VR_HOLD_LEAVE
};

static enum vr_hold_step vr_hold_update( struct vr_hold *h, bool want, bool hmd, unsigned limit ) {
	if ( !h->active ) {
		if ( !want || !hmd )
			return VR_HOLD_FLAT;
		h->active  = true;
		h->missing = 0;
		return VR_HOLD_ENTER;
	}
	if ( !want || ( !hmd && ++h->missing >= limit ) ) {
		h->active = false;
		return VR_HOLD_LEAVE;
	}
	if ( hmd )
		h->missing = 0;
	return hmd ? VR_HOLD_TRACK : VR_HOLD_WAIT;
}

static struct vr_hold vr_hold_state;
static bool  vr_status_unsupported;
static bool  vr_refused;          /* not retried until HMD or the option drops */
static bool  vr_24bit;            /* loaded as XRGB8888, the eye targets' format */
static bool  vr_blocked_logged;
static int   vr_flat_w, vr_flat_h;
static idStr vr_flat_clear;

static void vr_controls_apply( void );

/* An auto frame rate follows the rate the frontend targets.  A headset runs
 * the core once a display frame at its own refresh, which is only known once
 * its session runs, after the game loaded: a core at the flat screen's rate
 * then makes too much audio a second, which crackles, and runs fast.  The
 * output clock and the tic schedule both carry on through a change, so the
 * rate moves with VR.  Asked as VR starts and stops, and once more when the
 * headset's rate appears after the start (polled a few seconds, vr_rate_recheck),
 * never per frame beyond that:
 * the timing sent with a change restarts the frontend's video and with it
 * the headset's session, which reports no rate until it runs again - a
 * per-frame follower bounces between the two rates, restarting each time.
 * True when it changed: the caller sends the timing. */
static bool framerate_follow_target( void ) {
	float hz = 0.0f;
	unsigned fps;

	if ( !framerate_auto || framerate_fixed_tick )
		return false;
	if ( !environ_cb( RETRO_ENVIRONMENT_GET_TARGET_REFRESH_RATE, &hz ) || hz < 1.0f )
		return false;
	fps = (unsigned)( hz + 0.5f );
	if ( fps < AUDIO_MIN_FRAMERATE )
		fps = AUDIO_MIN_FRAMERATE;
	else if ( fps > 240 )
		fps = 240;
	if ( fps == (unsigned)framerate )
		return false;

	if ( log_cb )
		log_cb( RETRO_LOG_INFO, "[boom3] frame rate %d -> %u Hz, as the frontend targets\n", framerate, fps );
	framerate = (int)fps;
	Core_SetFramerate( framerate );
	b3link_frame_rate( (unsigned)framerate );
	Com_SetFrameSchedule( framerate );
	return true;
}

/* Frames left in which VR still looks for the headset's own refresh rate:
 * the frontend publishes it only once the session has run a while, which
 * can be after VR started.  Followed once, then no more, so the restart
 * the new timing causes cannot bounce the rate back. */
static unsigned vr_rate_recheck;

static void vr_enter( void ) {
	vr_flat_w     = scr_width;
	vr_flat_h     = scr_height;
	vr_flat_clear = cvarSystem->GetCVarString( "r_clear" );
	cvarSystem->SetCVarString( "r_clear", "0" );   /* the UI target stays transparent */
	if ( hdr_ssaa == 2 ) {
		/* the eyes render at 1x; the 2x target comes back with the flat screen */
		vr_gl_begin();
		ldr_destroy_target();
		vr_gl_end();
	}
	vr_targets_bad = false;
	vr_set_screen( vr_eye_w, vr_eye_h, 1 );
	vr_active = true;
	vr_controls_apply();
	framerate_follow_target();   /* the timing goes with the AV info that follows */
	vr_rate_recheck = (unsigned)framerate * VR_HOLD_SECONDS;
	if ( log_cb )
		log_cb( RETRO_LOG_INFO, "[boom3] VR active: %ux%u per eye\n", vr_eye_w, vr_eye_h );
}

static void vr_leave( void ) {
	vr_active = false;
	vr_rate_recheck = 0;
	vr_controls_apply();
	framerate_follow_target();   /* back to the flat screen's; vr_send_av_info below */
	vr_clear_map();
	vr_gl_begin();
	vr_destroy_targets();
	vr_gl_end();
	cvarSystem->SetCVarString( "r_clear", vr_flat_clear );
	vr_set_screen( vr_flat_w, vr_flat_h, hdr_ssaa );
	vr_send_av_info();
	if ( log_cb )
		log_cb( RETRO_LOG_INFO, "[boom3] VR left: %dx%d\n", scr_width, scr_height );
}

/* Once a frame, before the clock advances.  A core learns about a headset
 * only from HMD; *dupe asks for the last frame again while a lost one is
 * waited for. */
static void vr_update( bool *dupe ) {
	unsigned status = 0;
	unsigned ow, oh, rw = 0, rh = 0;
	bool hmd;

	*dupe = false;
	vr_screen_mode = sessLocal.mapLoadPhase != idSessionLocal::LOAD_IDLE
		|| sessLocal.insideExecuteMapChange
		|| ( sessLocal.guiActive != NULL && sessLocal.guiActive == sessLocal.guiMainMenu );
	/* Asked once on a frontend without the call: it logs every refusal. */
	if ( !vr_status_unsupported
			&& !environ_cb( RETRO_ENVIRONMENT_GET_VIDEO_VIEWS_STATUS, &status ) ) {
		vr_status_unsupported = true;
		status = 0;
	}
	hmd = ( status & RETRO_VIDEO_VIEWS_STATUS_HMD ) != 0;
	if ( !hmd || !vr_user_enable )
		vr_refused = false;
	if ( hmd && vr_user_enable && !vr_24bit && !vr_blocked_logged ) {
		vr_blocked_logged = true;
		if ( log_cb )
			log_cb( RETRO_LOG_WARN, "[boom3] VR: a headset is present, but VR needs "
					"Color Format 24-bit (Standard)\n" );
	}

	switch ( vr_hold_update( &vr_hold_state,
			vr_user_enable && vr_24bit && !first_boot && !vr_refused, hmd,
			(unsigned)framerate * VR_HOLD_SECONDS ) ) {
	case VR_HOLD_ENTER:
#ifdef HAVE_OPENGLES3
		/* GLES 3 draws the eyes only as multiview layers */
		if ( !vr_multiview_supported() ) {
			vr_hold_state.active = false;
			vr_refused = true;
			if ( log_cb )
				log_cb( RETRO_LOG_WARN, "[boom3] VR: the GPU lacks GL_OVR_multiview2, "
						"which the GLES 3 renderer draws both eyes with\n" );
			return;
		}
#endif
		if ( !vr_request_session() ) {
			vr_clear_map();   /* a first map may have been accepted */
			vr_hold_state.active = false;
			vr_refused = true;
			if ( log_cb )
				log_cb( RETRO_LOG_WARN, "[boom3] VR: the frontend refused the view map\n" );
			return;
		}
		/* Pose first: the AV info reinits video, which restarts the session. */
		vr_recenter_req = true;
		if ( vr_poll() )
			vr_request_session();
		vr_enter();
		vr_send_av_info();
		return;
	case VR_HOLD_TRACK:
		/* the eye targets could not be made (incomplete framebuffer): back to
		 * the flat screen, and not retried until the headset or option drops */
		if ( vr_targets_bad ) {
			vr_hold_state.active = false;
			vr_refused = true;
			vr_leave();
			if ( log_cb )
				log_cb( RETRO_LOG_WARN, "[boom3] VR: no usable eye targets; left VR\n" );
			return;
		}
		if ( vr_rate_recheck ) {
			vr_rate_recheck--;
			if ( framerate_follow_target() ) {
				vr_rate_recheck = 0;
				vr_send_av_info();
			}
		}
		break;
	case VR_HOLD_WAIT:
		*dupe = true;
		return;
	case VR_HOLD_LEAVE:
		vr_leave();
		return;
	default:
		return;
	}

	/* The map every frame: resending covers state loads and run-ahead.  A
	 * new size, flagged or written back, is a resize. */
	ow = vr_eye_w;
	oh = vr_eye_h;
	if ( vr_poll()
			|| ( vr_send_map( vr_eye_w, vr_eye_h, &rw, &rh )
				&& rw && rh && ( rw != vr_eye_w || rh != vr_eye_h ) ) )
		vr_request_session();
	if ( vr_eye_w != ow || vr_eye_h != oh ) {
		vr_targets_bad = false;
		vr_set_screen( vr_eye_w, vr_eye_h, 1 );   /* the targets follow at the next bind */
		vr_send_av_info();
		if ( log_cb )
			log_cb( RETRO_LOG_INFO, "[boom3] VR resized: %ux%u per eye\n", vr_eye_w, vr_eye_h );
	}
}
#endif

/* Snap a host target rate to the nearest value the option advertises.
 * Same thresholds as tyrquake's backport of the prboom option. */
static unsigned nearest_supported_rate(unsigned host_rate)
{
	if (host_rate <= (32000u + 44100u) / 2) return 32000;
	if (host_rate <= (44100u + 48000u) / 2) return 44100;
	if (host_rate <= (48000u + 96000u) / 2) return 48000;
	return 96000;
}

/* Resolve the "Sound Samplerate (Hint)" option to a concrete rate.
 *
 * "auto" - the default - asks the frontend what rate its audio device is
 * actually running at via RETRO_ENVIRONMENT_GET_TARGET_SAMPLE_RATE and snaps
 * to the nearest advertised value, so the core renders directly at the host
 * rate and nothing in the chain has to resample. That is the point of the
 * "(Hint)" in the name. Frontends that do not implement the call fall back to
 * 44100, which is what Doom 3's assets are authored at, so they see exactly
 * the previous behaviour. An explicit "32000".."96000" is taken verbatim.
 *
 * Resolved at startup only: retro_get_system_av_info() is queried once, so
 * the rate cannot change afterwards. */
static void update_audio_samplerate(void)
{
	struct retro_variable var;
	unsigned chosen = SAMPLE_RATE_DEFAULT;

	var.key = "doom_sound_samplerate";
	var.value = NULL;

	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
	{
		if (!strcmp(var.value, "auto"))
		{
			unsigned host_rate = 0;
			if (environ_cb(RETRO_ENVIRONMENT_GET_TARGET_SAMPLE_RATE, &host_rate)
					&& host_rate > 0)
				chosen = nearest_supported_rate(host_rate);
			/* else: keep the 44100 fallback above */
		}
		else
		{
			unsigned hz = (unsigned)atoi(var.value);
			if (hz == 32000 || hz == 44100 || hz == 48000 || hz == 96000)
				chosen = hz;
		}
	}

	sample_rate = chosen;
	snd_SetSampleRate((int)sample_rate);

	if (log_cb)
		log_cb(RETRO_LOG_INFO, "[boom3] audio sample rate: %u Hz\n", sample_rate);
}

/* One mapping from option string to curve, used by the parse and by
 * the visibility check.  They were separate before only by accident,
 * and the visibility check additionally depended on the parse having
 * already run this frame - which it has not when the frontend asks
 * the core what to show. */
static int hdr_rolloff_from_string( const char *v ) {
	if ( !v ) {
		return HDR_ROLLOFF_REINHARD;
	}
	if ( !strcmp( v, "aces" ) ) return HDR_ROLLOFF_ACES;
	if ( !strcmp( v, "hejl" ) ) return HDR_ROLLOFF_HEJL;
	if ( !strcmp( v, "gt" ) ) return HDR_ROLLOFF_GT;
	if ( !strcmp( v, "hable" ) ) return HDR_ROLLOFF_HABLE;
	if ( !strcmp( v, "lottes" ) ) return HDR_ROLLOFF_LOTTES;
	if ( !strcmp( v, "drago" ) ) return HDR_ROLLOFF_DRAGO;
	if ( !strcmp( v, "unreal" ) ) return HDR_ROLLOFF_UNREAL;
	if ( !strcmp( v, "filmicalu" ) ) return HDR_ROLLOFF_FILMICALU;
	if ( !strcmp( v, "jodie" ) ) return HDR_ROLLOFF_JODIE;
	if ( !strcmp( v, "acesfit" ) ) return HDR_ROLLOFF_ACESFIT;
	if ( !strcmp( v, "neutral" ) ) return HDR_ROLLOFF_NEUTRAL;
	if ( !strcmp( v, "agx" ) ) return HDR_ROLLOFF_AGX;
	if ( !strcmp( v, "aces2full" ) ) return HDR_ROLLOFF_ACES2FULL;
	if ( !strcmp( v, "rplain" ) ) return HDR_ROLLOFF_RPLAIN;
	if ( !strcmp( v, "rext" ) ) return HDR_ROLLOFF_REXT;
	if ( !strcmp( v, "expo" ) ) return HDR_ROLLOFF_EXPO;
	if ( !strcmp( v, "hable2017" ) ) return HDR_ROLLOFF_HABLE2017;
	if ( !strcmp( v, "aces2" ) ) return HDR_ROLLOFF_ACES2;
	if ( !strcmp( v, "tumblin" ) ) return HDR_ROLLOFF_TUMBLIN;
	if ( !strcmp( v, "ward" ) ) return HDR_ROLLOFF_WARD;
	if ( !strcmp( v, "schlick" ) ) return HDR_ROLLOFF_SCHLICK;
	if ( !strcmp( v, "devlin" ) ) return HDR_ROLLOFF_DEVLIN;
	if ( !strcmp( v, "filmiclog" ) ) return HDR_ROLLOFF_FILMICLOG;
	return HDR_ROLLOFF_REINHARD;
}

/* Curve-specific options are shown only under their curve.  The
 * frontend owns the rendering of this - RETRO_ENVIRONMENT_SET_CORE_
 * OPTIONS_DISPLAY - and a frontend that lacks it simply shows
 * everything, which is the previous behaviour.  Two shapes of
 * dependency: options that belong to one curve (surround and gamut to
 * the full ACES 2.0, the look to AgX, toe and shoulder to GT,
 * contrast and range to Filmic Log), and one inverse - highlight
 * desaturation is Neutral's stage offered to the curves that lack
 * one, so it hides under the three transforms that ignore it. */
static bool update_option_visibility( void ) {
	struct retro_core_option_display d;
	struct retro_variable rv;
	static int lastMode = -1;
	static int lastPq = -1;
	static int lastLimiter = -1;
	int m;
	bool changed;

	/* Read the curve straight from the option rather than from the
	 * parsed copy.  The frontend asks what to show at menu time, which
	 * is before update_variables runs for the new value, so keying off
	 * the parsed copy showed the previous curve's options - select ACES
	 * 2.0 after Filmic Log and Filmic Log's rows were still there. */
	rv.key = "doom_hdr_rolloff";
	rv.value = NULL;
	m = ( environ_cb( RETRO_ENVIRONMENT_GET_VARIABLE, &rv ) && rv.value )
			? hdr_rolloff_from_string( rv.value ) : hdr_rolloff_mode;

	{
		struct retro_variable lv = { "doom_audio_limiter", NULL };
		int lim = ( environ_cb( RETRO_ENVIRONMENT_GET_VARIABLE, &lv ) && lv.value
				&& !strcmp( lv.value, "limiter" ) ) ? 1 : 0;
		changed = ( m != lastMode ) || ( (int)hdr_pq_output != lastPq )
				|| ( lim != lastLimiter );
		lastLimiter = lim;
	}
	lastMode = m;
	lastPq = (int)hdr_pq_output;
	size_t i;
	static const struct { const char *key; int mode; } curveOpt[] = {
		{ "doom_hdr_aces2_surround",    HDR_ROLLOFF_ACES2FULL },
		{ "doom_hdr_aces2_gamut",       HDR_ROLLOFF_ACES2FULL },
		{ "doom_hdr_agx_look",          HDR_ROLLOFF_AGX },
		{ "doom_hdr_gt_toe",            HDR_ROLLOFF_GT },
		{ "doom_hdr_gt_shoulder",       HDR_ROLLOFF_GT },
		{ "doom_hdr_filmiclog_contrast", HDR_ROLLOFF_FILMICLOG },
		{ "doom_hdr_filmiclog_range",   HDR_ROLLOFF_FILMICLOG },
	};
	for ( i = 0; i < sizeof( curveOpt ) / sizeof( curveOpt[0] ); i++ ) {
		d.key = curveOpt[i].key;
		d.visible = ( m == curveOpt[i].mode );
		environ_cb( RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &d );
	}
	/* display peak drives the PQ mapping; SDR has no use for it */
	/* the headroom pad is applied inside the limiter branch, so it does
	 * nothing at all under the classic soft knee - hide the row rather
	 * than offer a control with no effect */
	rv.key = "doom_audio_limiter";
	rv.value = NULL;
	d.key = "doom_audio_headroom";
	d.visible = ( environ_cb( RETRO_ENVIRONMENT_GET_VARIABLE, &rv ) && rv.value
			&& !strcmp( rv.value, "limiter" ) );
	environ_cb( RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &d );

	d.key = "doom_hdr_peak";
	d.visible = hdr_pq_output;
	environ_cb( RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &d );
	d.key = "doom_hdr_highlight_desat";
	d.visible = ( m != HDR_ROLLOFF_NEUTRAL && m != HDR_ROLLOFF_ACES2FULL
			&& m != HDR_ROLLOFF_AGX );
	environ_cb( RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &d );

	return changed;
}

/* The frontend pulls this when it is about to show the option list, so
 * the answer is current instead of one change behind. */
static bool option_display_cb( void ) {
	return update_option_visibility();
}

static void update_variables(bool startup)
{
	struct retro_variable var;

	if (startup)
		update_audio_samplerate();

	var.key = "doom_framerate";
	var.value = NULL;
	
	if (startup)
	{
		if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		{
			framerate_auto = !strcmp(var.value, "auto");
			if (framerate_auto)
			{
				float target_framerate = 0.0f;
				if (!environ_cb(RETRO_ENVIRONMENT_GET_TARGET_REFRESH_RATE, &target_framerate))
					target_framerate = 60.0f;
				framerate = (unsigned)target_framerate;
			}
			else
				framerate = atoi(var.value);
		}
		else
			framerate    = 60;

		/* Keep per-frame audio demand within the fixed buffers: the floor is
		 * what the MAX_FRAME_SAMPLES static assertion above is checked
		 * against, so the two must stay in step. */
		if (framerate < AUDIO_MIN_FRAMERATE)
			framerate = AUDIO_MIN_FRAMERATE;
		else if (framerate > 240)
			framerate = 240;

		/* feed the deterministic clock and the exact tic schedule */
		Core_SetFramerate(framerate);
		b3link_frame_rate((unsigned)framerate);
		Com_SetFrameSchedule(framerate);

		/* Unlocked Framerate.  Interpolation is the classic arrangement:
		 * simulate at 60 and smooth the presentation between tics.  Fixed
		 * simulates at the output rate instead, so every rendered frame is
		 * a simulated one, the interpolation becomes inert, and the input
		 * latency floor - half a tick on average - falls with it.  Read
		 * here and only here: the game clock maps a frame number to
		 * absolute milliseconds through the tick, so it cannot move
		 * mid-session. */
		{
			struct retro_variable uf = { "doom_unlocked_framerate", NULL };
			int tick = CONTENT_AUTHORED_HZ;
			framerate_fixed_tick = environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &uf) && uf.value
					&& !strcmp(uf.value, "fixed");
			if (framerate_fixed_tick)
				tick = (int)framerate;
			Usercmd_SetRate(tick);
			if (log_cb)
				log_cb(RETRO_LOG_INFO, "[boom3] simulation tick %d Hz, output %u Hz\n",
						tick, framerate);
		}
	}
	
	var.key = "doom_resolution";
	var.value = NULL;
	
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && !initial_resolution_set)
	{
		char *pch;
		char str[100];
		snprintf(str, sizeof(str), "%s", var.value);

		pch = strtok(str, "x");
		if (pch)
			scr_width = strtoul(pch, NULL, 0);
		pch = strtok(NULL, "x");
		if (pch)
			scr_height = strtoul(pch, NULL, 0);

		if (log_cb)
			log_cb(RETRO_LOG_INFO, "Got size: %u x %u.\n", scr_width, scr_height);

		initial_resolution_set = true;
	}
	if (startup)
	{
		/* the engine renders at the supersampled size; scr_width stays
		 * the presentation size the frontend sees.  Set whether or not
		 * the frontend answered the option: left unanswered, the engine
		 * ran with a 0x0 screen and every render crop (the wipe, the GUI
		 * textures, the objective screenshots) mapped through a
		 * zero-size viewport. */
		glConfig.vidWidth  = scr_width * hdr_ssaa;
		glConfig.vidHeight = scr_height * hdr_ssaa;
		glConfig.winWidth  = scr_width * hdr_ssaa;
		glConfig.winHeight = scr_height * hdr_ssaa;
	}
   
	var.key = "doom_invert_y_axis";
	var.value = NULL;

	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
	{
		if (strcmp(var.value, "disabled") == 0)
			invert_y_axis = 1;
		else
			invert_y_axis = -1;
	}
	
	var.key = "doom_mouse_sensitivity";
	var.value = NULL;

	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		mouse_sensitivity = (float)atof(var.value);

	/* Pseudo-spectral mixing.  The ARB interaction program is rewritten
	 * at load, so this only takes effect on the next program load - the
	 * option text says as much rather than appearing to do nothing. */
	/* Toksvig specular antialiasing - rewritten at program load like
	 * the spectral mix, and the option text says so. */
	var.key = "doom_specular_aa";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		cvarSystem->SetCVarBool("r_specularAA", strcmp(var.value, "enabled") == 0);

	var.key = "doom_spectral_mix";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		cvarSystem->SetCVarBool("r_spectralMix", strcmp(var.value, "enabled") == 0);

#if defined(BOOM3_ARB2_RENDERER)
	/* The ARB2 program tier, read when the context comes up - which on
	 * the first boot is after this startup pass and before the cvar
	 * system exists, hence a plain variable like the HDR precision. */
	var.key = "doom_arb2_tier";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		arb2TierRequest = !strcmp(var.value, "arb") ? ARB2_TIER_ARB
			: !strcmp(var.value, "nv4") ? ARB2_TIER_NV4
			: !strcmp(var.value, "nv5") ? ARB2_TIER_NV5 : -1;
#endif

	/* Quality preset override */
	var.key = "doom_shadow_smoothing";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		cvarSystem->SetCVarBool("r_perFrameShadowVolumes", strcmp(var.value, "enabled") == 0);

	var.key = "doom_static_shadows";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		cvarSystem->SetCVarBool("r_skipPrelightShadows", strcmp(var.value, "disabled") == 0);

	var.key = "doom_fog_lights";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		cvarSystem->SetCVarBool("r_skipFogLights", strcmp(var.value, "disabled") == 0);

	var.key = "doom_blend_lights";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		cvarSystem->SetCVarBool("r_skipBlendLights", strcmp(var.value, "disabled") == 0);

	/* HRTF: 'auto' means hands off - the archived s_HRTF cvar (console,
	 * config) stays in charge; only an explicit enabled/disabled from the
	 * frontend menu overrides it. Live-toggling works: the mixer reads
	 * the cvar per block and the binaural path keeps its own history
	 * validity, so switching mid-game is clean. */
	var.key = "doom_hdr_headroom";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		hdr_scene_encode_scale = (hdr_output_active
				&& !((hdr_fp16_scene || hdr_fp32_scene) && hdr_unbounded_blend)
				&& strcmp(var.value, "disabled") != 0) ? 0.5f : 1.0f;

	/* Luminance-aware highlight blending: only does anything where the
	 * epilogue actually clamps, so it is forced off when the unbounded
	 * float path is in use - there is no ceiling there to roll off
	 * against, and the extra instructions would be pure cost. */
	var.key = "doom_hdr_luma_blend";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		hdr_luma_clamp = hdr_output_active
				&& !((hdr_fp16_scene || hdr_fp32_scene) && hdr_unbounded_blend)
				&& strcmp(var.value, "enabled") == 0;

	var.key = "doom_hdr_expansion";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		if (!strcmp(var.value, "inverse"))       hdr_expand_mode = 1;
		else if (!strcmp(var.value, "hue"))      hdr_expand_mode = 2;
		else                                     hdr_expand_mode = 0;
	}

	/* Reshaping the falloff means rebuilding the ramp texture, which only
	 * happens when the images are regenerated, so this takes effect on
	 * the next image reload rather than on the next frame. */
	var.key = "doom_specular_falloff";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		int want = strcmp(var.value, "tailed") == 0 ? 1 : 0;
		if (want != r_specularFalloffShape) {
			r_specularFalloffShape = want;
			if (!first_boot && glConfig.isInitialized) {
				cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "reloadImages\n");
			}
		}
	}

	var.key = "doom_particle_resolution";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		particle_resolution_opt = !strcmp(var.value, "half") ? 1 : !strcmp(var.value, "full") ? 0 : 2;
	}
	particle_resolution_apply();

	var.key = "doom_hdr_particle_lights";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		extern int hdr_particle_light_count_opt;
		if (!strcmp(var.value, "disabled"))  hdr_particle_light_count_opt = 0;
		else if (!strcmp(var.value, "4"))    hdr_particle_light_count_opt = 4;
		else                                 hdr_particle_light_count_opt = 2;
	}

	var.key = "doom_hdr_specular";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		if (!strcmp(var.value, "disabled"))     hdr_specular_gain = 1.0f;
		else if (!strcmp(var.value, "strong"))  hdr_specular_gain = 3.0f;
		else                                    hdr_specular_gain = 2.0f;
	}

	var.key = "doom_hdr_bloom";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		if (!strcmp(var.value, "disabled"))      hdr_bloom_amount = 0.0f;
		else if (!strcmp(var.value, "subtle"))   hdr_bloom_amount = 0.55f;
		else if (!strcmp(var.value, "intense"))  hdr_bloom_amount = 1.7f;
		else                                     hdr_bloom_amount = 1.0f;
	}

	var.key = "doom_hdr_bloom_select";
	var.value = NULL;
	hdr_bloom_select = (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value
			&& !strcmp(var.value, "curve knee")) ? 1 : 0;

	var.key = "doom_hdr_aces2_surround";
	var.value = NULL;
	{
		int want = 1;
		if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
			if (!strcmp(var.value, "dark")) want = 0;
			else if (!strcmp(var.value, "average")) want = 2;
		}
		if (want != hdr_aces2_surround) {
			hdr_aces2_surround = want;
			ACES2_SetSurround( want );
			hdr_aces2_peak = 0.0f;   /* re-solve the tables */
		}
	}

	var.key = "doom_hdr_highlight_desat";
	var.value = NULL;
	hdr_hl_desat = (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value
			&& !strcmp(var.value, "enabled")) ? 1 : 0;

	var.key = "doom_hdr_agx_look";
	var.value = NULL;
	{
		int want = 0;
		if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value
				&& !strcmp(var.value, "punchy"))
			want = 1;
		hdr_agx_look = want;   /* cache key rebuilds the composite */
	}


	var.key = "doom_hdr_ssaa";
	var.value = NULL;
	{
		int want = 1;
		if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value
				&& !strcmp(var.value, "2x2"))
			want = 2;
		if (want != hdr_ssaa) {
			ssaa_apply(want);
			/* the option changed, so the in-game menu's cvar follows;
			 * deferred to the frame hook because the cvar system may
			 * not exist yet on the first update_variables */
			ssaa_push_cvar = true;
		}
	}

	var.key = "doom_hdr_chromatic";
	var.value = NULL;
	{
		int want = 0;
		if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
			if (!strcmp(var.value, "subtle")) want = 1;
			else if (!strcmp(var.value, "strong")) want = 2;
			else if (!strcmp(var.value, "heavy")) want = 3;
			else if (!strcmp(var.value, "debug")) want = 4;
		}
		hdr_chroma_ab = want;
	}

	var.key = "doom_hdr_halation";
	var.value = NULL;
	{
		int want = 0;
		if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
			if (!strcmp(var.value, "subtle")) want = 1;
			else if (!strcmp(var.value, "strong")) want = 2;
		}
		hdr_halation = want;
	}

	var.key = "doom_hdr_bloom_convolution";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		hdr_bloom_convolution = !strcmp(var.value, "enabled");

#ifdef BOOM3_NATIVE_RENDERERS
	if (LR_NATIVE()) {
		/* The render thread is the engine side's, so it is every native
		 * renderer's.  On Direct3D 11, where the device has one immediate
		 * context, the two threads use it in turn: this one until the
		 * frame is handed over, the render thread until the join. */
		var.key = "doom_vulkan_render_thread";
		var.value = NULL;
		RB_VK_SetThreaded(!(environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value
				&& !strcmp(var.value, "disabled")));
	}
#endif

	/* Float output only; the s16 pipeline shares no output code with it. */
	var.key = "doom_audio_limiter";
	var.value = NULL;
	{
		bool on = (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value
				&& !strcmp(var.value, "limiter"));
		cvarSystem->SetCVarBool("s_peakLimiter", on);
	}

	var.key = "doom_audio_headroom";
	var.value = NULL;
	{
		float pad = 0.0f;
		if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
			pad = (float)atof(var.value);   /* "0", "-3", "-6" */
		cvarSystem->SetCVarFloat("s_headroom_dB", pad);
	}

	/* Say when the curve actually changes.  There are three links in the
	 * chain between picking one and seeing it - the option is read here,
	 * the composite is rebuilt in hdr_arb_ready, and the rebuilt program
	 * is bound in hdr_present - and a report of "nothing happens" cannot
	 * distinguish them.  The rebuild already logs; this is the link
	 * before it, so one curve change in a log localises the break. */
	var.key = "doom_hdr_rolloff";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		int want = hdr_rolloff_from_string(var.value);
		if (want != hdr_rolloff_mode) {
			if (log_cb)
				log_cb(RETRO_LOG_INFO, "[boom3] HDR: curve %d -> %d (%s)\n",
						hdr_rolloff_mode, want, var.value);
			hdr_rolloff_mode = want;
		}
	}

	var.key = "doom_hdr_filmiclog_contrast";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		int want = 3;
		if (!strcmp(var.value, "verylow"))        want = 0;
		else if (!strcmp(var.value, "low"))       want = 1;
		else if (!strcmp(var.value, "medium"))    want = 2;
		else if (!strcmp(var.value, "medhigh"))   want = 4;
		else if (!strcmp(var.value, "high"))      want = 5;
		else if (!strcmp(var.value, "veryhigh"))  want = 6;
		if (want != hdr_filmiclog_contrast) {
			hdr_filmiclog_contrast = want;
			/* the curve texture is built from this; drop it */
			hdr_tex_delete( &hdr_filmic_lut );
		}
	}

	var.key = "doom_hdr_filmiclog_range";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		const float ev = (float)atof(var.value);
		hdr_filmiclog_maxev = ( ev > 4.5f ) ? ev : 4.026068811f;
	}

	var.key = "doom_hdr_bloom_range";
	var.value = NULL;
	hdr_bloom_firefly_knee = 1.0f;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		if (!strcmp(var.value, "wide"))          hdr_bloom_firefly_knee = 0.25f;
		else if (!strcmp(var.value, "widest"))   hdr_bloom_firefly_knee = 0.0625f;
	}

	var.key = "doom_hdr_particle_energy";
	var.value = NULL;
	hdr_particle_gain = 1.0f;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		if (!strcmp(var.value, "bright"))      hdr_particle_gain = 8.0f;
		else if (!strcmp(var.value, "intense")) hdr_particle_gain = 32.0f;
		else if (!strcmp(var.value, "blinding")) hdr_particle_gain = 96.0f;
	}

	var.key = "doom_hdr_emissive";
	var.value = NULL;
	hdr_emissive_gain = 1.0f;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		if (!strcmp(var.value, "slight"))      hdr_emissive_gain = 1.5f;
		else if (!strcmp(var.value, "subtle")) hdr_emissive_gain = 2.0f;
		else if (!strcmp(var.value, "strong")) hdr_emissive_gain = 4.0f;
	}

	var.key = "doom_hdr_peak";
	var.value = NULL;
	hdr_peak_override = 0.0f;
	hdr_peak_display = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value
			&& strcmp(var.value, "auto") != 0) {
		if (!strcmp(var.value, "display"))
			hdr_peak_display = true;
		else
			hdr_peak_override = (float)atof(var.value);
	}

	var.key = "doom_hdr_aces2_gamut";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value) {
		int want = 3;
		if (!strcmp(var.value, "rec709"))        want = 0;
		else if (!strcmp(var.value, "p3"))      want = 1;
		else if (!strcmp(var.value, "rec2020")) want = 2;
		if (want != hdr_aces2_gamut) {
			hdr_aces2_gamut = want;
			hdr_aces2_peak = 0.0f;   /* the tables are per-gamut; rebuild them */
		}
	}

	var.key = "doom_hdr_gt_toe";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		hdr_gt_toe = (float)atof(var.value);

	var.key = "doom_hdr_gt_shoulder";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		hdr_gt_shoulder = (float)atof(var.value);

	var.key = "doom_hrtf";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && strcmp(var.value, "auto") != 0)
		cvarSystem->SetCVarBool("s_HRTF", strcmp(var.value, "enabled") == 0);

	var.key = "doom_machine_spec";
	var.value = NULL;

	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
	{
		if (strcmp(var.value, "auto") != 0)
		{
			int preset = atoi(var.value); /* 0–3 */
			if (preset < 0) preset = 0;
			if (preset > 3) preset = 3;

			cvarSystem->SetCVarInteger("com_machineSpec", preset);
		}
	}

#if defined(BOOM3_VR)
	var.key = "boom3_vr_enable";
	var.value = NULL;

	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
	{
		vr_user_enable = strcmp(var.value, "enabled") == 0;
	}

	var.key = "boom3_vr_turn_mode";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		vr_turnmode.SetBool(strcmp(var.value, "smooth") == 0);

	var.key = "boom3_vr_turn_angle";
	var.value = NULL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
		vr_turnangle.SetInteger(atoi(var.value));
#endif

	/* the curve just parsed decides which of its options are shown */
	(void)update_option_visibility();

	/* an option change is where the programs it needs are built, not the
	 * frame that first draws with them */
	if (!startup && glConfig.isInitialized) {
		r_programWarm++;
		GLimp_WarmPrograms();
		r_programWarm--;
	}
}

gp_layout_t *gp_layoutp = NULL;

static void extract_directory(char *buf, const char *path, size_t size)
{
   char *base = NULL;

   if (buf != path)
   {
      // strncpy has undefined behavior on overlapping buffers; this function
      // is also called with buf == path (in-place), so only copy when needed
      strncpy(buf, path, size - 1);
      buf[size - 1] = '\0';
   }

   base = (char *)find_last_slash(buf);	// (of either kind: Windows has both in a path)

   if (base)
      *base = '\0';
   else
    {
       buf[0] = '.';
       buf[1] = '\0';
    }
}

#ifdef BOOM3_NATIVE_RENDERERS
/* The requested native renderer's backend, on the frontend's device.  Each
 * takes its own render interface; from here on the engine side draws
 * through vkb_ whichever it was. */
#ifdef BOOM3_METAL_RENDERER
static void lr_metal_log( const char *text )
{
   if (log_cb)
      log_cb(RETRO_LOG_ERROR, "%s", text);   /* a whole line, core's name and all */
}
#endif

static bool lr_native_backend_up( void )
{
#ifdef BOOM3_VULKAN_RENDERER
   if (LR_VULKAN())
   {
      const struct retro_hw_render_interface_vulkan *iface = NULL;
      if (!environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
            || iface->interface_type != RETRO_HW_RENDER_INTERFACE_VULKAN
            || iface->interface_version != RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION)
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the frontend has no Vulkan render interface.\n");
         return false;
      }
#ifdef BOOM3_NATIVE_DISPATCH
      native_dispatch_select(NATIVE_DISPATCH_VULKAN);
#endif
      if (!vkb_init(iface, scr_width, scr_height))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the Vulkan backend did not come up.\n");
         return false;
      }
      return true;
   }
#endif
#ifdef BOOM3_D3D9_RENDERER
   if (LR_D3D9())
   {
      const struct retro_hw_render_interface_d3d9 *iface = NULL;
      if (!environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
            || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D9)
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the frontend has no Direct3D 9 render interface.\n");
         return false;
      }
      native_dispatch_select(NATIVE_DISPATCH_D3D9);
      /* d3d9_start checks the interface, shader model 3 and the formats */
      if (!d3d9_start(iface, scr_width, scr_height))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the Direct3D 9 backend did not come up.\n");
         return false;
      }
      return true;
   }
#endif
#ifdef BOOM3_D3D11_RENDERER
   if (LR_D3D11())
   {
      const struct retro_hw_render_interface_d3d11 *iface = NULL;
      if (!environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
            || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D11)
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the frontend has no Direct3D 11 render interface.\n");
         return false;
      }
      native_dispatch_select(NATIVE_DISPATCH_D3D11);
      /* d3d11_start checks the interface version and the feature level */
      if (!d3d11_start(iface, scr_width, scr_height))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the Direct3D 11 backend did not come up.\n");
         return false;
      }
      return true;
   }
#endif
#ifdef BOOM3_D3D12_RENDERER
   if (LR_D3D12())
   {
      const struct retro_hw_render_interface_d3d12 *iface = NULL;
      if (!environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
            || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D12)
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the frontend has no Direct3D 12 render interface.\n");
         return false;
      }
#ifdef BOOM3_NATIVE_DISPATCH
      native_dispatch_select(NATIVE_DISPATCH_D3D12);
#endif
      /* d3d12_start checks the interface version */
      if (!d3d12_start(iface, scr_width, scr_height))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the Direct3D 12 backend did not come up.\n");
         return false;
      }
      return true;
   }
#endif
#ifdef BOOM3_DEKO3D_RENDERER
   if (LR_DEKO3D())
   {
      const struct retro_hw_render_interface_deko3d *iface = NULL;
      if (!environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
            || iface->interface_type != RETRO_HW_RENDER_INTERFACE_DEKO3D)
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the frontend has no deko3d render interface.\n");
         return false;
      }
#ifdef BOOM3_NATIVE_DISPATCH
      native_dispatch_select(NATIVE_DISPATCH_DEKO3D);
#endif
      /* deko3d_start checks the interface version */
      if (!deko3d_start(iface, scr_width, scr_height))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the deko3d backend did not come up.\n");
         return false;
      }
      return true;
   }
#endif
#ifdef BOOM3_METAL_RENDERER
   if (LR_METAL())
   {
      const struct retro_hw_render_interface_metal *iface = NULL;
      if (!environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) || !iface
            || iface->interface_type != RETRO_HW_RENDER_INTERFACE_METAL)
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the frontend has no Metal render interface.\n");
         return false;
      }
      native_dispatch_select(NATIVE_DISPATCH_METAL);
      /* what Metal says when it refuses a library or a pipeline state */
      metal_set_log(lr_metal_log);
      /* metal_start checks the interface version, the device and the AIR */
      if (!metal_start(iface, scr_width, scr_height))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: the Metal backend did not come up.\n");
         return false;
      }
      return true;
   }
#endif
   return false;
}

/* the name the host's gates find a native renderer's counters under */
static const char *lr_native_name( void )
{
   if (LR_D3D11())
      return "d3d11";
   if (LR_D3D12())
      return "d3d12";
   if (LR_DEKO3D())
      return "deko3d";
   if (LR_D3D9())
      return "d3d9";
   if (LR_METAL())
      return "metal";
   return "vulkan";
}
#endif

#ifdef BOOM3_NATIVE_RENDERERS
/* A context_reset that no context_destroy went before.  Direct3D 11 and 12
 * ask for their context to be kept (cache_context), and RetroArch then
 * restarts its driver - a fullscreen toggle, a video setting - without the
 * destroy.  Where the device is still the backend's, everything on it is
 * good and there is nothing to do; where it is not, the destroy that was
 * left out is made up for, and the reset goes on as any other. */
static void context_destroy(void);

static bool lr_native_context_kept( void )
{
   const struct retro_hw_render_interface *iface = NULL;

   if (!vkb_ready())
      return false;
   if (environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) && iface)
   {
#ifdef BOOM3_D3D11_RENDERER
      if (LR_D3D11() && d3d11_restarted((const struct retro_hw_render_interface_d3d11 *)iface))
         return true;
#endif
#ifdef BOOM3_D3D12_RENDERER
      if (LR_D3D12() && d3d12_restarted((const struct retro_hw_render_interface_d3d12 *)iface))
         return true;
#endif
#ifdef BOOM3_METAL_RENDERER
      if (LR_METAL() && metal_restarted((const struct retro_hw_render_interface_metal *)iface))
         return true;
#endif
   }
#if defined(BOOM3_D3D11_RENDERER) || defined(BOOM3_D3D12_RENDERER) || defined(BOOM3_METAL_RENDERER)
   if (LR_D3D11() || LR_D3D12() || LR_METAL())
      context_destroy();
#endif
   return false;
}
#endif

static void context_reset(void)
{
   /* nothing is drawn any more */
   if (game_failed)
      return;
#ifdef BOOM3_NATIVE_RENDERERS
   if (LR_NATIVE())
   {
      if (lr_native_context_kept())
         return;
      /* the previous device's tables and bloom bands went with it */
      hdr_aces2_lut = hdr_aces2_gui_tex = hdr_filmic_lut = hdr_filmic_desat = 0;
      hdr_aces2_gui_ready = false;
      hdr_aces2_peak = 0.0f;
      memset( vk_conv_tex, 0, sizeof( vk_conv_tex ) );
      memset( vk_bloom_tex, 0, sizeof( vk_bloom_tex ) );
      vk_bloom_w = vk_bloom_h = 0;
      vk_bloom_format = -1;
      if (!lr_native_backend_up())
         return;
      RB_VK_ShadowsUp();
      {
         char cache_path[4096];
         snprintf(cache_path, sizeof(cache_path), "%s/vkpipelines.bin", g_save_dir);
         vkb_cache_file(cache_path);
      }
      /* The engine is still to start, which takes longer than this does:
       * the work pool makes them meanwhile, and those of the menu's
       * materials, up to the first frame there is anything on. */
      if (first_boot)
         RB_VK_WarmAhead( true );
      /* the pipelines of the fixed passes, and of every material already
       * parsed, before the first frame; RB_VK_BeginFrame re-warms on a
       * scene format change */
      RB_VK_WarmPipelines();
      GLimp_WarmPrograms();
      if (!first_boot)
      {
         R_ReinitOpenGL();
         tr.viewCount++;
         tr.viewDef = NULL;
         R_RegenerateWorld_f( idCmdArgs() );
      }
      return;
   }
#endif
   /* previous context's HDR objects are gone with it */
   hdr_fbo = hdr_tex = hdr_depth = hdr_prog = 0;
   hdr_inplace = false;
   hdr_inplace_tex = 0;
   hdr_texture_barrier = NULL;
   hdr_texture_barrier_probed = 0;
   hdr_prog_bright = hdr_prog_blur = 0;
   hdr_bright_loc_ffknee = -1;
   hdr_bloom_prog_bad = hdr_bloom_tex_bad = false;
   hdr_prog_down = hdr_prog_down_karis = hdr_prog_up = 0;
   hdr_down_k_loc_texel = -1;
#ifdef LR_ARB_PASSES
   hdr_arb_vp = hdr_arb_down = hdr_arb_down_karis = hdr_arb_up = 0;
   hdr_arb_bright = hdr_arb_blur = 0;
   hdr_arb_comp0 = hdr_arb_comp1 = hdr_arb_comp2 = 0;
   hdr_arb_comp_mode = -1;
   hdr_arb_pyramid = false;
#endif
   /* The GLSL composite's uniform locations belong to a program that
    * died with the context, so they have to be dropped here - and they
    * are the GLES path's, not the ARB path's.  They were inside the
    * block above, which is the one configuration that never reads them:
    * on desktop they were reset and unused, and on GLES they survived a
    * context reset and would have been applied to a new program. */
   {
      int li;
      for ( li = 0; li < 11; li++ ) {
         hdr_aces2_loc[li] = -1;
      }
   }
   hdr_aces2_loc_lut = -1;
   hdr_loc_hal = hdr_loc_ca = hdr_loc_ssaa = hdr_loc_hldesat = hdr_loc_outenc = -1;
   hdr_loc_tex = hdr_loc_mat = hdr_loc_parms = -1;
   hdr_loc_bloomT = hdr_loc_bloomW = hdr_loc_bloomAmt = hdr_loc_encScale = -1;
   hdr_loc_film = hdr_loc_film_lut = hdr_loc_film_desat = -1;
   hdr_loc_frame = hdr_loc_expand = hdr_loc_aces = hdr_loc_gt = -1;
   hdr_loc_bandW = -1;
   hdr_bright_loc_enc = hdr_bright_loc_thresh = hdr_bright_loc_texel = -1;
   hdr_bright_loc_knee = hdr_blur_loc_dir = -1;
   hdr_down_loc_texel = hdr_up_loc_texel = hdr_up_loc_radius = -1;
   memset(hdr_conv_fbo, 0, sizeof hdr_conv_fbo);
   memset(hdr_conv_tex, 0, sizeof hdr_conv_tex);
   memset(hdr_bloom_fbo, 0, sizeof hdr_bloom_fbo);
   memset(hdr_bloom_tex, 0, sizeof hdr_bloom_tex);
   hdr_w = hdr_h = 0;
   /* the 24-bit supersample target died with the context too; zeroing
    * the ids without deleting is correct here for the same reason as
    * above - the objects are already gone with the context */
   ldr_fbo = ldr_tex = ldr_depth = 0;
   ldr_w = ldr_h = 0;
   lr_present_vbo = 0;
#ifdef LR_GLSL_PASSES
   ldr_prog = 0;
   ldr_loc_tex = -1;
#endif
#ifdef BOOM3_VR
   vr_fbo[0] = vr_fbo[1] = vr_fbo[2] = vr_tex[0]= vr_tex[1] = vr_tex[2] = 0;
   vr_rbo = 0;
   vr_targets_bad = false;
#ifdef HAVE_OPENGLES3
   vr_depth = 0;
   vr_read_fbo = vr_read_restore = 0;
   vr_blit_fbo = 0;
   vr_layer_prog = 0;
   vr_layer_loc_tex = vr_layer_loc_layer = -1;
#endif
#endif
   /* The ACES 2.0 hue table is a GL object like the rest of these, and
    * was the one name this list did not clear.  A context reset
    * invalidates it while the variable stays non-zero, so the next
    * frame binds a dead texture and the transform reads whatever that
    * unit happens to hold - a wrong picture rather than a crash, which
    * is the kind that gets blamed on the transform.  Zeroing the peak
    * as well is what makes the tables rebuild for the new context; the
    * CPU-side copy is freed rather than leaked. */
   if ( hdr_aces2_params ) {
      free( hdr_aces2_params );
      hdr_aces2_params = NULL;
   }
   hdr_aces2_lut  = 0;
   hdr_aces2_gui_tex = 0;
   hdr_filmic_lut = 0;
   hdr_filmic_desat = 0;
   hdr_loc_film_desat = -1;
   hdr_aces2_peak = 0.0f;
   hdr_aces2_loc_lut = -1;

   if (!first_boot)
   {
      R_ReinitOpenGL();

      /* context_destroy freed the world's derived data - the area
         surfaces and light interactions built for the map - and
         R_ReinitOpenGL does not rebuild them.  Without this the map
         geometry never comes back after a context reset: entities,
         the HUD and the player's own model still draw, because those
         are regenerated from their models, so it reads as "most of
         the environment stopped rendering" rather than as a failure.

         The engine's own vid restart ends exactly this way, which is
         what this path was missing. */
      tr.viewCount++;
      tr.viewDef = NULL;
      R_RegenerateWorld_f( idCmdArgs() );
   }

   glsm_ctl(GLSM_CTL_STATE_CONTEXT_RESET, NULL);

   if (libretro_shared_context)
   {
      /* A core profile draws nothing without a vertex array object, and
       * in a context of its own nobody else binds one; glsm binds its
       * own in a context it shares with the frontend. */
#ifndef HAVE_OPENGLES
      if (hw_render.context_type == RETRO_HW_CONTEXT_OPENGL_CORE)
      {
         GLuint vao = 0;
         glGenVertexArrays(1, &vao);
         glBindVertexArray(vao);
      }
#endif
      return;
   }

   if (!glsm_ctl(GLSM_CTL_STATE_SETUP, NULL))
      return;

}

static void context_destroy(void)
{
#ifdef BOOM3_NATIVE_RENDERERS
    /* the frame it failed in can still be drawing */
    if (game_failed && LR_NATIVE())
        RB_VK_Shutdown();
#endif
    if (!first_boot && glConfig.isInitialized) {
        renderModelManager->FreeModelVertexCaches();
        R_FreeDerivedData();
        /* The surfaces that just freed are only queued to be, for the
         * frame that might still be drawing them, and each still names
         * its vertex cache blocks.  context_reset remakes the vertex
         * cache, after which those names are of nothing: freed at the
         * next frame, as the queue is, they were read as blocks and the
         * core crashed on the first frame after a device was lost in
         * game.  No frame is drawing now, so they go now. */
        R_FreeDeferredTriSurfs( frameData );
    }
#ifdef BOOM3_NATIVE_RENDERERS
    if (LR_NATIVE()) {
        RB_VK_Shutdown();
        /* pipelines made on the draw path, for the host's gate: every
         * one is meant to have been warmed, so this is meant to be 0 */
        if (log_cb)
            log_cb(RETRO_LOG_INFO, "boom3: %s pipelines %u, made on the draw path %u\n",
                  lr_native_name(), vkb_pipeline_count(), vkb_pipeline_misses());
        /* the two threads' discipline, for the host's gate too */
        if (log_cb)
            log_cb(RETRO_LOG_INFO, "boom3: %s ownership violations %u, staging spills %u\n",
                  lr_native_name(), vkb_owner_violations(), vkb_upload_spills());
#ifdef BOOM3_METAL_RENDERER
        /* what Metal has not got and was drawn without, and what a frame
         * cost a tile GPU: passes, and those that loaded their colour */
        if (LR_METAL() && log_cb)
            log_cb(RETRO_LOG_INFO, "boom3: metal depth bounds dropped %u, GPU shadows dropped %u, frame slots shared %u, passes %u of which %u loaded\n",
                  metal_depth_bounds_dropped(), metal_gpu_shadows_dropped(), metal_slots_shared(),
                  metal_passes(), metal_pass_loads());
#endif
        RB_VK_ShadowsDown();
        vkb_shutdown();
    }
#endif
}

bool Sys_GetPath(sysPath_t type, idStr &path) {
	path.Clear();

	switch(type) {
	case PATH_BASE:
		path = BUILD_DATADIR;
		return true;
	case PATH_CONFIG:
	case PATH_SAVE:
		path = g_write_dir;
		return true;
	case PATH_EXE:
		path = ".";
		return true;
	case PATH_SYSTEM:
	{
		const char *system_dir = NULL;
		if ( !environ_cb( RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system_dir ) ||
			 !system_dir || !system_dir[0] )
			return false;
		path = system_dir;
		return true;
	}
	}

	return false;
}

/*
===============
Sys_Shutdown
===============
*/
void Sys_Shutdown( void ) {
	LibRetro_Shutdown();
}

/*
================
Sys_GetSystemRam
returns in megabytes
================
*/
int Sys_GetSystemRam( void ) {
#ifdef __linux__
	int mb;
	long page_size;
	long count = sysconf( _SC_PHYS_PAGES );
	if ( count == -1 )
		return 512;
	page_size = sysconf( _SC_PAGE_SIZE );
	if ( page_size == -1 )
		return 512;
	mb = (int)( (double)count * (double)page_size / ( 1024 * 1024 ) );
	// round to the nearest 16Mb
	return ( mb + 8 ) & ~15;
#elif defined(_WIN32)
        int physRam;
	MEMORYSTATUSEX statex;
	statex.dwLength = sizeof ( statex );
	GlobalMemoryStatusEx (&statex);
	physRam = statex.ullTotalPhys / ( 1024 * 1024 );
	// HACK: For some reason, ullTotalPhys is sometimes off by a meg or two, so we round up to the nearest 16 megs
	return ( physRam + 8 ) & ~15;
#else
	return 1024;
#endif
}

/*
=================
Sys_OpenURL
=================
*/
void idSysLocal::OpenURL( const char *url, bool quit ) {
	static bool	quit_spamguard = false;

	if ( quit_spamguard ) {
		common->DPrintf( "Sys_OpenURL: already in a doexit sequence, ignoring %s\n", url );
		return;
	}

	printf( "Sys_OpenURL: unimplemented\n" );

	if ( quit ) quit_spamguard = true;

	// execute this just for the quit side effect
	sys->StartProcess( "wewlad", quit );
}

/*
===============
main
===============
*/

/* Runtime game selection. The game module compiled into this core is the
 * d3xp (Resurrection of Evil) code, which is a superset of the base Doom 3
 * game module (every base entity class and script event exists in it - the
 * same unification the BFG edition shipped). One binary therefore serves
 * both titles; which content set the engine mounts is decided per load via
 * fs_game: unset for Doom 3, "d3xp" for RoE. Selected automatically from
 * the content's directory name, overridable with the doom_game core option. */
static int fake_argc = 0;
static char *fake_argv[16] = { nullptr };

static char game_base_arg[1024];

static void set_game_args(bool roe, const char *content_dir_name)
{
	fake_argc = 0;

	if (roe) {
		fake_argv[fake_argc++] = (char *)"+set";
		fake_argv[fake_argc++] = (char *)"fs_game";
		fake_argv[fake_argc++] = (char *)"d3xp";
	}

	/* The engine always mounts BASE_GAMEDIR ("base") under fs_basepath, so a
	 * install whose game data directory is not literally named "base" (e.g.
	 * "base-retail") would find nothing and die with "Couldn't load
	 * default.cfg". Pass the real directory name as fs_gamedirname, which the
	 * engine mounts in addition to BASE_GAMEDIR, so those layouts work. It is
	 * deliberately not fs_game/fs_game_base: those are the mod paths and the
	 * demo fallback overwrites them. */
	if (content_dir_name && content_dir_name[0]
	    && idStr::Icmp(content_dir_name, BASE_GAMEDIR) != 0
	    && idStr::Icmp(content_dir_name, "d3xp") != 0) {
		snprintf(game_base_arg, sizeof(game_base_arg), "%s", content_dir_name);
		fake_argv[fake_argc++] = (char *)"+set";
		fake_argv[fake_argc++] = (char *)"fs_gamedirname";
		fake_argv[fake_argc++] = game_base_arg;
	}

#if defined(BOOM3_VR)
	/* The VR replacement pack (Doom3Quest's arms, weapons and their scripts)
	 * mounts with the file system, so it follows the option at load. */
	if (vr_user_enable) {
		fake_argv[fake_argc++] = (char *)"+set";
		fake_argv[fake_argc++] = (char *)"fs_vr";
		fake_argv[fake_argc++] = (char *)"1";
	}
#endif

	fake_argv[fake_argc] = nullptr;
}

static void extract_basename(char *buf, const char *path, size_t size)
{
   char *ext        = NULL;
   const char *base = find_last_slash(path);
   if (!base)
      base = path;

   if (*base == '\\' || *base == '/')
      base++;

   {
      size_t len = strlen(base);
      if (len > size - 1)
         len = size - 1;
      memcpy(buf, base, len);
      buf[len] = '\0';
   }

   ext = strrchr(buf, '.');
   if (ext)
      *ext = '\0';
}

unsigned retro_api_version(void)
{
   return RETRO_API_VERSION;
}

static void audio_process(void)
{
}

static int ShiftChar(int c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    switch (c) {
        case '1': return '!'; case '2': return '@'; case '3': return '#';
        case '4': return '$'; case '5': return '%'; case '6': return '^';
        case '7': return '&'; case '8': return '*'; case '9': return '(';
        case '0': return ')'; case '-': return '_'; case '=': return '+';
        case '[': return '{'; case ']': return '}'; case '\\': return '|';
        case ';': return ':'; case '\'': return '"'; case ',': return '<';
        case '.': return '>'; case '/': return '?';
        default: return c;
    }
}

void Sys_SetKeys(){
	int port;
	
	if (!poll_cb)
		return;

	poll_cb();

	if (!input_cb)
		return;

	for (port = 0; port < MAX_PADS; port++)
	{
		if (!input_cb)
			break;

		switch (doom_devices[port])
		{
		case RETRO_DEVICE_JOYPAD:
		case RETRO_DEVICE_JOYPAD_ALT:
		case RETRO_DEVICE_MODERN:
		{
			unsigned i;
			uint32_t ret   = 0;
			if (libretro_supports_bitmasks)
				ret = (uint16_t)input_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_MASK);
			else
			{
				for (i=RETRO_DEVICE_ID_JOYPAD_B; i <= RETRO_DEVICE_ID_JOYPAD_R3; ++i)
				{
					if (input_cb(port, RETRO_DEVICE_JOYPAD, 0, i))
						ret |= (1 << i);
				}
			}

			// D-Pad
			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_UP)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_UP)))
				Key_Event(K_JOY_DPAD_UP, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_UP)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_UP)))
				Key_Event(K_JOY_DPAD_UP, 0);

			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_DOWN)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_DOWN)))
				Key_Event(K_JOY_DPAD_DOWN, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_DOWN)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_DOWN)))
				Key_Event(K_JOY_DPAD_DOWN, 0);

			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_LEFT)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_LEFT)))
				Key_Event(K_JOY_DPAD_LEFT, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_LEFT)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_LEFT)))
				Key_Event(K_JOY_DPAD_LEFT, 0);

			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_RIGHT)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_RIGHT)))
				Key_Event(K_JOY_DPAD_RIGHT, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_RIGHT)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_RIGHT)))
				Key_Event(K_JOY_DPAD_RIGHT, 0);

			// Face buttons - A and B need to be reversed for menu actions
			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_B)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_B)))
				Key_Event(K_JOY_BTN_SOUTH, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_B)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_B)))
				Key_Event(K_JOY_BTN_SOUTH, 0);

			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_A)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_A)))
				Key_Event(K_JOY_BTN_EAST, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_A)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_A)))
				Key_Event(K_JOY_BTN_EAST, 0);

			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_X)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_X)))
				Key_Event(K_JOY_BTN_NORTH, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_X)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_X)))
				Key_Event(K_JOY_BTN_NORTH, 0);

			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_Y)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_Y)))
				Key_Event(K_JOY_BTN_WEST, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_Y)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_Y)))
				Key_Event(K_JOY_BTN_WEST, 0);

			// Shoulders
			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_L)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_L)))
				Key_Event(K_JOY_BTN_LSHOULDER, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_L)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_L)))
				Key_Event(K_JOY_BTN_LSHOULDER, 0);

			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_R)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_R)))
				Key_Event(K_JOY_BTN_RSHOULDER, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_R)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_R)))
				Key_Event(K_JOY_BTN_RSHOULDER, 0);

			// Triggers
			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_L2)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_L2)))
			{
				Key_Event(K_JOY_TRIGGER1, 1);
			}
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_L2)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_L2)))
			{
				Key_Event(K_JOY_TRIGGER1, 0);
			}

			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_R2)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_R2)))
			{
				Key_Event(K_JOY_TRIGGER2, 1);
			}
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_R2)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_R2)))
			{
				Key_Event(K_JOY_TRIGGER2, 0);
			}

			// Stick buttons
			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_L3)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_L3)))
				Key_Event(K_JOY_BTN_LSTICK, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_L3)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_L3)))
				Key_Event(K_JOY_BTN_LSTICK, 0);

			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_R3)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_R3)))
				Key_Event(K_JOY_BTN_RSTICK, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_R3)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_R3)))
				Key_Event(K_JOY_BTN_RSTICK, 0);

			// Start is ESCAPE, which the game and its menus answer to
			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_START)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_START))) {
				Key_Event(K_ESCAPE, 1);
				//Key_Event(K_JOY_BTN_START, 1);
			} else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_START)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_START))) {
				Key_Event(K_ESCAPE, 0);
				//Key_Event(K_JOY_BTN_START, 0);
			}

			/* Select is a pad key with its own bind: TAB, which it used to
			 * be sent as, is bound to nothing here */
			if ((ret & (1 << RETRO_DEVICE_ID_JOYPAD_SELECT)) && !(input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_SELECT)))
				Key_Event(K_JOY_BTN_BACK, 1);
			else if (!(ret & (1 << RETRO_DEVICE_ID_JOYPAD_SELECT)) && (input_seen.pad & (1 << RETRO_DEVICE_ID_JOYPAD_SELECT)))
				Key_Event(K_JOY_BTN_BACK, 0);

			/* The left stick moves the player by how far it is pushed: a
			 * round dead zone, and the rest of its travel spread over the
			 * whole range of speeds.  In a menu it is the cursor's, with
			 * the right one (Sys_SetMouse), and the player stands still. */
			{
				const float lsx = (float)input_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
						RETRO_DEVICE_ID_ANALOG_X);
				const float lsy = (float)input_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
						RETRO_DEVICE_ID_ANALOG_Y);
				const float push = idMath::Sqrt( lsx * lsx + lsy * lsy );
				const float dead = (float)analog_deadzone;
				float forward = 0.0f, right = 0.0f;

				if ( push > dead && sessLocal.guiActive == NULL ) {
					float speed = ( push - dead ) / ( (float)ANALOG_RANGE - dead );
					if ( speed > 1.0f ) {
						speed = 1.0f;
					}
					forward = -lsy / push * speed;
					right   =  lsx / push * speed;
				}
				UsercmdGen_SetStickMove( forward, right );
			}

			input_seen.pad = ret;
		}
		break;
		case RETRO_DEVICE_KEYBOARD:
		case RETRO_DEVICE_NONE:
			UsercmdGen_SetStickMove( 0.0f, 0.0f );
			break;
		}

		// Always poll keyboard regardless of device - needed for console access
		static const struct { unsigned retrok; int doom_key; } kb_map[] = {
			// existing game keys
			{ RETROK_w,         'w'         },
			{ RETROK_s,         's'         },
			{ RETROK_a,         'a'         },
			{ RETROK_d,         'd'         },
			{ RETROK_e,         'e'         },
			{ RETROK_r,         'r'         },
			{ RETROK_f,         'f'         },
			{ RETROK_q,         'q'         },
			{ RETROK_c,         'c'         },
			// other keys
			{ RETROK_t,         't'         },
			{ RETROK_y,         'y'         },
			{ RETROK_u,         'u'         },
			{ RETROK_i,         'i'         },
			{ RETROK_o,         'o'         },
			{ RETROK_p,         'p'         },
			{ RETROK_g,         'g'         },
			{ RETROK_h,         'h'         },
			{ RETROK_j,         'j'         },
			{ RETROK_k,         'k'         },
			{ RETROK_l,         'l'         },
			{ RETROK_z,         'z'         },
			{ RETROK_x,         'x'         },
			{ RETROK_v,         'v'         },
			{ RETROK_b,         'b'         },
			{ RETROK_n,         'n'         },
			{ RETROK_m,         'm'         },
			// numbers
			{ RETROK_1,         '1'         },
			{ RETROK_2,         '2'         },
			{ RETROK_3,         '3'         },
			{ RETROK_4,         '4'         },
			{ RETROK_5,         '5'         },
			{ RETROK_6,         '6'         },
			{ RETROK_7,         '7'         },
			{ RETROK_8,         '8'         },
			{ RETROK_9,         '9'         },
			{ RETROK_0,         '0'         },
			// symbols
			{ RETROK_SPACE,     K_SPACE     },
			{ RETROK_MINUS,     '-'         },
			{ RETROK_EQUALS,    '='         },
			{ RETROK_LEFTBRACKET,  '['      },
			{ RETROK_RIGHTBRACKET, ']'      },
			{ RETROK_BACKSLASH, '\\'        },
			{ RETROK_SEMICOLON, ';'         },
			{ RETROK_QUOTE,     '\''        },
			{ RETROK_COMMA,     ','         },
			{ RETROK_PERIOD,    '.'         },
			{ RETROK_SLASH,     '/'         },
			// control keys
			{ RETROK_LSHIFT,    K_SHIFT     },
			{ RETROK_RSHIFT,    K_SHIFT     },
			{ RETROK_LCTRL,     K_CTRL      },
			{ RETROK_RCTRL,     K_CTRL      },
			{ RETROK_LALT,      K_ALT       },
			{ RETROK_RALT,      K_ALT       },
			{ RETROK_ESCAPE,    K_ESCAPE    },
			{ RETROK_RETURN,    K_ENTER     },
			{ RETROK_BACKSPACE, K_BACKSPACE },
			{ RETROK_TAB,       K_TAB       },
			{ RETROK_UP,        K_UPARROW   },
			{ RETROK_DOWN,      K_DOWNARROW },
			{ RETROK_LEFT,      K_LEFTARROW },
			{ RETROK_RIGHT,     K_RIGHTARROW},
			{ RETROK_F1,        K_F1        },
			{ RETROK_F2,        K_F2        },
			{ RETROK_F3,        K_F3        },
			{ RETROK_F4,        K_F4        },
			{ RETROK_F5,        K_F5        },
			{ RETROK_BACKQUOTE, '`'         },
		};
		static const int kb_map_size = sizeof(kb_map) / sizeof(kb_map[0]);
		bool *kb_prev = input_seen.kb;
		typedef char kb_map_fits[(sizeof(kb_map) / sizeof(kb_map[0]) <= sizeof(input_seen.kb)) ? 1 : -1];
		(void)sizeof(kb_map_fits);

		for (int i = 0; i < kb_map_size; i++)
		{
			bool now = !!input_cb(port, RETRO_DEVICE_KEYBOARD, 0, kb_map[i].retrok);
			if (now != kb_prev[i])
			{
				Key_Event(kb_map[i].doom_key, now ? 1 : 0);

				bool &kb_shift = input_seen.kb_shift;
				if (kb_map[i].retrok == RETROK_LSHIFT || kb_map[i].retrok == RETROK_RSHIFT)
					kb_shift = now;

				if (now) {
					int c = kb_map[i].doom_key;
					if (c == K_BACKSPACE) {
						Char_Event(8);
					} else if (c != '`' && c >= 32 && c < 127) {
						Char_Event(kb_shift ? ShiftChar(c) : c);
					}
				}
				kb_prev[i] = now;
			}
		}

		// Mouse buttons (edge-detected state)
		static const struct { unsigned retro_id; int doom_key; } mouse_buttons[] = {
			{ RETRO_DEVICE_ID_MOUSE_LEFT,      K_MOUSE1 },
			{ RETRO_DEVICE_ID_MOUSE_RIGHT,     K_MOUSE2 },
			{ RETRO_DEVICE_ID_MOUSE_MIDDLE,    K_MOUSE3 },
			{ RETRO_DEVICE_ID_MOUSE_BUTTON_4,  K_MOUSE4 },
			{ RETRO_DEVICE_ID_MOUSE_BUTTON_5,  K_MOUSE5 },
		};
		for (int i = 0; i < 5; i++)
		{
			bool now = !!input_cb(port, RETRO_DEVICE_MOUSE, 0, mouse_buttons[i].retro_id);
			if (now != input_seen.mouse[i])
			{
				Key_Event(mouse_buttons[i].doom_key, now ? 1 : 0);
				input_seen.mouse[i] = now;
			}
		}
		// Mouse wheel: the frontend reports a one-frame pulse per detent.
		// The old code edge-detected it like a held button mapped to
		// K_MOUSE4/5, which (a) broke the game's default MWHEELUP/DOWN
		// weapon-cycle binds and (b) delivered the release a frame late.
		// Send a proper press+release pulse on the real wheel keys in the
		// same frame the detent arrives.
		if (input_cb(port, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_WHEELUP)) {
			Key_Event(K_MWHEELUP, 1);
			Key_Event(K_MWHEELUP, 0);
		}
		if (input_cb(port, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_WHEELDOWN)) {
			Key_Event(K_MWHEELDOWN, 1);
			Key_Event(K_MWHEELDOWN, 0);
		}
	}
}

#ifdef BOOM3_VR
/* The right stick in VR, as Doom3Quest has it: sideways turns, by
 * vr_turnangle at a flick or held at eight times it a second, and up or down
 * flicks to the previous or next weapon. */
static void vr_stick( int x, int y )
{
   static bool turned = false, switched = false;
   static float carry = 0.0f;
   const float fx = x / 32768.0f;
   const float fy = -y / 32768.0f;   /* up positive */
   float turn     = 0.0f;

   if ( fx > 0.7f || fx < -0.7f ) {
      const float side = fx > 0.0f ? 1.0f : -1.0f;
      if ( vr_turnmode.GetBool() )   /* per second, not per frame: the same at any refresh */
         turn = side * vr_turnangle.GetFloat() * ( 72.0f / 9.0f ) / (float)framerate;
      else if ( !turned )
         turn = side * vr_turnangle.GetFloat();
      turned = true;
   } else if ( fx < 0.2f && fx > -0.2f )
      turned = false;

   if ( turn != 0.0f ) {
      /* as mouse counts: the user command turns m_yaw * sensitivity per count */
      const float perCount = cvarSystem->GetCVarFloat( "m_yaw" ) * cvarSystem->GetCVarFloat( "sensitivity" );
      if ( perCount > 0.0f ) {
         const float invYaw = ( cvarSystem->GetCVarInteger( "m_invertLook" ) & 2 ) ? -1.0f : 1.0f;
         const float counts = turn * invYaw / perCount + carry;
         const int n = (int)counts;
         carry = counts - n;
         if ( n )
            Mouse_Event( n, 0 );
      }
   }

   if ( fx < 0.2f && fx > -0.2f && ( fy > 0.6f || fy < -0.6f ) ) {
      if ( !switched ) {
         const int key = fy > 0.0f ? K_AUX11 : K_AUX12;
         Key_Event( key, 1 );
         Key_Event( key, 0 );
         switched = true;
      }
   } else if ( fy < 0.2f && fy > -0.2f )
      switched = false;
}
#endif

#ifdef BOOM3_VR
static idCVar vr_fingerFire( "vr_fingerFire", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL,
	"VR: with no controller in the weapon hand, bending its index finger fires" );
static idCVar vr_fingerFireOn( "vr_fingerFireOn", "70", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT,
	"VR finger trigger: degrees the index finger bends, summed over its three knuckles, to fire" );
static idCVar vr_fingerFireOff( "vr_fingerFireOff", "45", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT,
	"VR finger trigger: degrees the index finger straightens back to, to let go" );

/* The index finger's bend: the angles between its four bones, summed.
 * Straight is near 0, a trigger squeeze around 90, a fist past 200.
 * Negative when a joint is not tracked. */
static float vr_index_bend( const struct retro_vr_hand_state &h ) {
	static const int chain[5] = {
		RETRO_VR_HAND_JOINT_INDEX_METACARPAL, RETRO_VR_HAND_JOINT_INDEX_PROXIMAL,
		RETRO_VR_HAND_JOINT_INDEX_INTERMEDIATE, RETRO_VR_HAND_JOINT_INDEX_DISTAL,
		RETRO_VR_HAND_JOINT_INDEX_TIP };
	idVec3 pt[5], bone[4];
	float bend = 0.0f;
	for ( int i = 0; i < 5; i++ ) {
		const struct retro_vr_pose &p = h.joints[ chain[i] ].pose;
		if ( !( p.flags & RETRO_VR_POSE_POSITION_VALID ) )
			return -1.0f;
		pt[i].Set( p.position[0], p.position[1], p.position[2] );
	}
	for ( int i = 0; i < 4; i++ ) {
		bone[i] = pt[i + 1] - pt[i];
		if ( bone[i].Normalize() <= 0.0f )
			return -1.0f;
	}
	for ( int i = 0; i < 3; i++ )
		bend += RAD2DEG( idMath::ACos( idMath::ClampFloat( -1.0f, 1.0f, bone[i] * bone[i + 1] ) ) );
	return bend;
}

/* index finger is the trigger when no controller in hands */
static void vr_finger_fire( bool in_game ) {
	static bool held = false;
	bool fire = false;
	if ( in_game && vr_fingerFire.GetBool() ) {
		const int hand = cvarSystem->GetCVarInteger( "vr_weaponHand" );
		const struct retro_vr_hand_state &h = vr_hands.hands[ hand ? RETRO_VR_HAND_LEFT : RETRO_VR_HAND_RIGHT ];
		if ( vr_hand_bare( h ) ) {
			const float bend = vr_index_bend( h );
			if ( bend >= 0.0f )
				fire = held ? bend > vr_fingerFireOff.GetFloat() : bend > vr_fingerFireOn.GetFloat();
		}
	}
	if ( fire != held ) {
		Key_Event( K_AUX13, fire ? 1 : 0 );
		held = fire;
	}
}
#endif

void Sys_SetMouse() {
    int rsx, rsy;
    int slowdown = 1024 * (framerate / 60.0f);
    int effective_invert = (sessLocal.guiActive != NULL) ? 1 : invert_y_axis;

    // Always read physical mouse delta regardless of device mode.
    // Scale in float and carry the fractional remainder across frames:
    // the old (int) truncation silently dropped sub-unit deltas, so slow
    // precise aiming lost movement entirely at sensitivity < 1 and gained
    // quantization notchiness at any non-integer sensitivity.
    {
        float fdx = input_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X) * mouse_sensitivity + input_seen.look_mouse[0];
        float fdy = effective_invert * input_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y) * mouse_sensitivity + input_seen.look_mouse[1];
        int dx = (int)fdx;
        int dy = (int)fdy;
        input_seen.look_mouse[0] = fdx - dx;
        input_seen.look_mouse[1] = fdy - dy;
        if (dx || dy)
            Mouse_Event(dx, dy);
    }

    if (doom_devices[0] == RETRO_DEVICE_KEYBOARD)
        return;

#ifdef BOOM3_VR
    vr_finger_fire(vr_active && sessLocal.guiActive == NULL);
    /* in game; the menus keep the stick as their cursor */
    if (vr_active && sessLocal.guiActive == NULL) {
        vr_stick(input_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X),
                 input_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y));
        return;
    }
#endif

    // Right stick look for gamepad modes
    rsx = input_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT,
        RETRO_DEVICE_ID_ANALOG_X);
    rsy = effective_invert * input_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT,
        RETRO_DEVICE_ID_ANALOG_Y);
    /* in a menu either stick is the cursor: whichever is pushed further */
    if (sessLocal.guiActive != NULL) {
        int lsx = input_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
            RETRO_DEVICE_ID_ANALOG_X);
        int lsy = input_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
            RETRO_DEVICE_ID_ANALOG_Y);
        if (abs(lsx) > abs(rsx)) rsx = lsx;
        if (abs(lsy) > abs(rsy)) rsy = lsy;
    }

    if (rsx > analog_deadzone || rsx < -analog_deadzone) {
        if (rsx > analog_deadzone) rsx = rsx - analog_deadzone;
        if (rsx < -analog_deadzone) rsx = rsx + analog_deadzone;
    } else rsx = 0;
    if (rsy > analog_deadzone || rsy < -analog_deadzone) {
        if (rsy > analog_deadzone) rsy = rsy - analog_deadzone;
        if (rsy < -analog_deadzone) rsy = rsy + analog_deadzone;
    } else rsy = 0;

    // float scaling with fractional carry: the old integer division by
    // 'slowdown' (1024 * framerate/60) truncated every deflection below one
    // full step to zero, adding a huge artificial dead band on top of the
    // configured deadzone and making slow analog aiming skip
    {
        float fx = rsx / (float)slowdown + input_seen.look_stick[0];
        float fy = rsy / (float)slowdown + input_seen.look_stick[1];
        int ix = (int)fx;
        int iy = (int)fy;
        input_seen.look_stick[0] = fx - ix;
        input_seen.look_stick[1] = fy - iy;
        if (ix || iy)
            Mouse_Event(ix, iy);
    }
}

#define MAX_CHANNELS 2


/* Float output negotiation (RETRO_ENVIRONMENT_GET_AUDIO_SAMPLE_BATCH_FLOAT):
 * decided once per loaded game; never mix formats afterwards. */
static struct retro_audio_sample_float_callback audio_float_cb;
static bool audio_output_float = false;

/* Deterministic per-frame sample budget.
 * The exact rational SAMPLE_RATE/framerate frames per retro_run is distributed
 * with an integer remainder accumulator, then rounded down to a multiple
 * of 8 with a sample carry (11kHz sources decode with a >>2 offset shift,
 * stereo doubles it: 8-sample alignment keeps decode offsets exact - the
 * same constraint the old engine satisfied by rounding its ms-derived
 * sample time to multiples of 8). Long-run average is exactly the
 * resolved output rate and every quantity is an integer: the emitted
 * count sequence is a pure function of the frame index (and, since the
 * SND3 footer, of the restored accumulator phase). */
static int audio_rem_acc    = 0;  /* rational remainder, in units of 1/framerate frame */
static int audio_frame_carry = 0; /* 0..7 frames deferred by the multiple-of-8 rounding */

static void audio_upload_frame(void)
{
	if (first_boot)
		return;

	unsigned fps = framerate > 0 ? framerate : 60;

	/* exact rational distribution of SAMPLE_RATE/fps */
	audio_rem_acc += SAMPLE_RATE;
	int want = audio_rem_acc / (int)fps;
	audio_rem_acc -= want * (int)fps;

	/* round to multiple of 8, carrying the remainder to the next frame */
	want += audio_frame_carry;
	int frames = want & ~7;
	audio_frame_carry = want - frames;

	if (frames <= 0)
		return;
	if (frames > MAX_FRAME_SAMPLES)
		frames = MAX_FRAME_SAMPLES;

	if (audio_output_float) {
		/* float pipeline: MixFrameFloat writes [-1,1] normalized stereo -
		 * the mix accumulation buffer IS the output buffer */
		static float outF[MAX_FRAME_SAMPLES * MAX_CHANNELS];
		soundSystem->MixFrameFloat(outF, frames);
		audio_float_cb.batch(outF, frames);
	} else {
		/* all-s16 pipeline: integer mix (s16 samples, Q15 gains, int32
		 * accumulation, saturating narrow) - bit-deterministic */
		static int16_t outS[MAX_FRAME_SAMPLES * MAX_CHANNELS];
		soundSystem->MixFrameS16(outS, frames);
		audio_batch_cb(outS, frames);
	}
}

/* Upload one frame's worth of silence to the frontend without mixing the
 * sound world (so the deterministic sound clock is NOT advanced) and
 * without disturbing the in-game audio pacing accumulators. Used to keep
 * the audio buffer fed during a synchronous map load so the frontend does
 * not underrun. Independent accumulators mean the post-load audio stream
 * is bit-identical to a build without this path. */
static int load_rem_acc = 0;
static int load_frame_carry = 0;
static void audio_upload_silence(void)
{
	if (first_boot)
		return;

	unsigned fps = framerate > 0 ? framerate : 60;

	load_rem_acc += SAMPLE_RATE;
	int want = load_rem_acc / (int)fps;
	load_rem_acc -= want * (int)fps;

	want += load_frame_carry;
	int frames = want & ~7;
	load_frame_carry = want - frames;

	if (frames <= 0)
		return;
	if (frames > MAX_FRAME_SAMPLES)
		frames = MAX_FRAME_SAMPLES;

	if (audio_output_float) {
		static float zeroF[MAX_FRAME_SAMPLES * MAX_CHANNELS];
		memset(zeroF, 0, frames * MAX_CHANNELS * sizeof(float));
		audio_float_cb.batch(zeroF, frames);
	} else {
		static int16_t zeroS[MAX_FRAME_SAMPLES * MAX_CHANNELS];
		memset(zeroS, 0, frames * MAX_CHANNELS * sizeof(int16_t));
		audio_batch_cb(zeroS, frames);
	}
}

static bool context_framebuffer_lock(void *data)
{
    return false;
}

/* The renderer 'auto' means: the most capable one the build has for the
 * video driver the frontend runs.  A Vulkan driver gets the Vulkan
 * renderer; a core-profile GL driver the ES 3.1 renderer, which falls
 * back to ES 3 and ES 2 by what the context turns out to offer; a
 * compatibility driver ARB2, the renderer written for it. */
static rendererKind_t renderer_auto(void)
{
#if defined(BOOM3_METAL_RENDERER)
   /* A frontend on its Metal driver prefers a Metal context, and auto
    * takes the Metal renderer there on every Apple target - the GLES
    * builds of iOS and tvOS included, which is why this stands before
    * them.  A build with no OpenGL beside it has nothing else to take. */
   {
      unsigned preferred = RETRO_HW_CONTEXT_NONE;
      environ_cb(RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER, &preferred);
      if (preferred == RETRO_HW_CONTEXT_METAL)
         return R_RENDERER_METAL;
   }
#if defined(BOOM3_NO_OPENGL)
   return R_RENDERER_METAL;
#endif
#endif
#if defined(BOOM3_DEKO3D_RENDERER)
   /* On the Switch targets deko3d is the native API and the GLES context
    * is an translation layer over it, so auto takes deko3d where the
    * frontend offers it and the GLES renderer where it does not. */
   {
      unsigned preferred = RETRO_HW_CONTEXT_NONE;
      environ_cb(RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER, &preferred);
      if (preferred == RETRO_HW_CONTEXT_DEKO3D)
         return R_RENDERER_DEKO3D;
   }
#endif
#if defined(HAVE_OPENGLES3)
#if defined(HAVE_OPENGLES_3_1) || defined(HAVE_OPENGLES_3_2)
   return R_RENDERER_ES31;
#else
   return R_RENDERER_ES3;
#endif
#elif defined(HAVE_OPENGLES)
   return R_RENDERER_ES2;
#else
   /* the frontend writes its driver's context whether or not it returns
    * true: false means it cannot switch drivers, so that context is the
    * one to use */
   unsigned preferred = RETRO_HW_CONTEXT_NONE;
   environ_cb(RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER, &preferred);
   switch (preferred)
   {
#ifdef BOOM3_VULKAN_RENDERER
      case RETRO_HW_CONTEXT_VULKAN:
         return R_RENDERER_VULKAN;
#endif
#ifdef BOOM3_D3D9_RENDERER
      case RETRO_HW_CONTEXT_D3D9:
         return R_RENDERER_D3D9;
#endif
#ifdef BOOM3_D3D11_RENDERER
      case RETRO_HW_CONTEXT_D3D11:
         return R_RENDERER_D3D11;
#endif
#ifdef BOOM3_D3D12_RENDERER
      case RETRO_HW_CONTEXT_D3D12:
         return R_RENDERER_D3D12;
#endif
#ifdef BOOM3_GLSL_RENDERERS
      case RETRO_HW_CONTEXT_OPENGL_CORE:
         return R_RENDERER_ES31;
#endif
      default:
         return R_RENDERER_ARB2;
   }
#endif
}

static rendererKind_t renderer_option(void)
{
   struct retro_variable var;
   var.key   = "doom_renderer";
   var.value = NULL;
   if (!environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) || !var.value)
      return renderer_auto();
#ifdef BOOM3_METAL_RENDERER
   /* only the Apple targets build this, which is the only place the
    * option offers it */
   if (!strcmp(var.value, "metal"))
      return R_RENDERER_METAL;
#if defined(BOOM3_NO_OPENGL)
   return R_RENDERER_METAL;
#endif
#endif
#ifdef BOOM3_DEKO3D_RENDERER
   /* only the Switch targets build this, which is the only place the
    * option offers it */
   if (!strcmp(var.value, "deko3d"))
      return R_RENDERER_DEKO3D;
#endif
#if defined(HAVE_OPENGLES3)
   if (!strcmp(var.value, "es31"))
      return R_RENDERER_ES31;
   if (!strcmp(var.value, "es3"))
      return R_RENDERER_ES3;
#elif defined(HAVE_OPENGLES)
#ifdef BOOM3_METAL_RENDERER
   /* the one GLES build with a choice: 'auto' is the frontend's driver */
   if (!strcmp(var.value, "auto"))
      return renderer_auto();
#endif
   return R_RENDERER_ES2;
#elif defined(BOOM3_GLSL_RENDERERS)
   if (!strcmp(var.value, "arb2"))
      return R_RENDERER_ARB2;
   if (!strcmp(var.value, "es2"))
      return R_RENDERER_ES2;
   if (!strcmp(var.value, "es3"))
      return R_RENDERER_ES3;
   if (!strcmp(var.value, "es31"))
      return R_RENDERER_ES31;
#ifdef BOOM3_VULKAN_RENDERER
   if (!strcmp(var.value, "vulkan"))
      return R_RENDERER_VULKAN;
#endif
#ifdef BOOM3_D3D9_RENDERER
   if (!strcmp(var.value, "d3d9"))
      return R_RENDERER_D3D9;
#endif
#ifdef BOOM3_D3D11_RENDERER
   if (!strcmp(var.value, "d3d11"))
      return R_RENDERER_D3D11;
#endif
#ifdef BOOM3_D3D12_RENDERER
   if (!strcmp(var.value, "d3d12"))
      return R_RENDERER_D3D12;
#endif
#else
   return R_RENDERER_ARB2;
#endif
   return renderer_auto();
}

rendererKind_t GLimp_RequestedRenderer(void)
{
   return libretro_renderer;
}

static bool initialize_opengl(void)
{
   glsm_ctx_params_t params = {0};

#ifdef BOOM3_D3D9_RENDERER
   if (LR_D3D9())
   {
      /* the frontend lends its device, by turns (libretro_d3d9.h) */
      hw_render.context_type    = RETRO_HW_CONTEXT_D3D9;
      hw_render.version_major   = 9;
      hw_render.version_minor   = 0;
      hw_render.context_reset   = context_reset;
      hw_render.context_destroy = context_destroy;
      hw_render.cache_context   = false;
      if (!environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: no Direct3D 9 context from the frontend.\n");
         return false;
      }
      libretro_shared_context = false;
      return true;
   }
#endif
#ifdef BOOM3_D3D11_RENDERER
   if (LR_D3D11())
   {
      /* Version 2 of the render interface - the immediate context by
       * turns, the frame's texture named outright - is what the backend
       * is written to, and a frontend hands it out only when asked.  One
       * that cannot is told so at context_reset, where d3d11_start
       * refuses version 1. */
      static struct retro_hw_render_context_negotiation_interface_d3d11 d3d11_negotiation_iface;
      struct retro_hw_render_context_negotiation_interface probe;
      probe.interface_type    = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11;
      probe.interface_version = 0;
      if (   environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT, &probe)
          && probe.interface_version >= 1)
      {
         d3d11_negotiation_iface.interface_type    = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11;
         d3d11_negotiation_iface.interface_version = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11_VERSION;
         d3d11_negotiation_iface.max_render_interface_version = RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2;
         environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE, (void *)&d3d11_negotiation_iface);
      }
      hw_render.context_type    = RETRO_HW_CONTEXT_D3D11;
      hw_render.version_major   = 11;
      hw_render.version_minor   = 0;
      hw_render.context_reset   = context_reset;
      hw_render.context_destroy = context_destroy;
      hw_render.cache_context   = true;   /* see lr_native_context_kept */
      if (!environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: no Direct3D 11 context from the frontend.\n");
         return false;
      }
      libretro_shared_context = false;
      return true;
   }
#endif
#ifdef BOOM3_METAL_RENDERER
   if (LR_METAL())
   {
      /* The frontend lends its device and its command queue
       * (libretro_metal.h); the frame is a texture of the core's, handed
       * over without a copy.  Its first row is the top one. */
      hw_render.context_type    = RETRO_HW_CONTEXT_METAL;
      hw_render.bottom_left_origin = false;
      hw_render.version_major   = 1;
      hw_render.version_minor   = 0;
      hw_render.context_reset   = context_reset;
      hw_render.context_destroy = context_destroy;
      /* the frontend keeps the device and the queue when it restarts its
       * video, and everything stays loaded: see lr_native_context_kept */
      hw_render.cache_context   = true;
      if (!environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: no Metal context from the frontend.\n");
         return false;
      }
      libretro_shared_context = false;
      return true;
   }
#endif
#ifdef BOOM3_DEKO3D_RENDERER
   if (LR_DEKO3D())
   {
      /* the frontend lends its device; the queue and everything on it are
       * the core's own */
      hw_render.context_type    = RETRO_HW_CONTEXT_DEKO3D;
      hw_render.bottom_left_origin = false;
      hw_render.version_major   = 1;
      hw_render.version_minor   = 0;
      hw_render.context_reset   = context_reset;
      hw_render.context_destroy = context_destroy;
      hw_render.cache_context   = false;
      if (!environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: no deko3d context from the frontend.\n");
         return false;
      }
      libretro_shared_context = false;
      return true;
   }
#endif
#ifdef BOOM3_D3D12_RENDERER
   if (LR_D3D12())
   {
      /* Version 2 of the render interface - a texture per sync index,
       * handed over with the fence value that covers it - is what the
       * backend is written to, and it too is handed out only when asked
       * for. */
      static struct retro_hw_render_context_negotiation_interface_d3d12 d3d12_negotiation_iface;
      struct retro_hw_render_context_negotiation_interface probe;
      probe.interface_type    = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D12;
      probe.interface_version = 0;
      if (   environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT, &probe)
          && probe.interface_version >= 1)
      {
         d3d12_negotiation_iface.interface_type    = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D12;
         d3d12_negotiation_iface.interface_version = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D12_VERSION;
         d3d12_negotiation_iface.max_render_interface_version = RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2;
         environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE, (void *)&d3d12_negotiation_iface);
      }
      hw_render.context_type    = RETRO_HW_CONTEXT_D3D12;
      hw_render.version_major   = 12;
      hw_render.version_minor   = 0;
      hw_render.context_reset   = context_reset;
      hw_render.context_destroy = context_destroy;
      hw_render.cache_context   = true;   /* see lr_native_context_kept */
      if (!environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: no Direct3D 12 context from the frontend.\n");
         return false;
      }
      libretro_shared_context = false;
      return true;
   }
#endif
#ifdef BOOM3_VULKAN_RENDERER
   if (LR_VULKAN())
   {
      const struct retro_hw_render_context_negotiation_interface_vulkan *neg;
#ifdef BOOM3_NATIVE_DISPATCH
      /* the game before this one can have been on another backend, which
       * has no negotiation interface to give */
      native_dispatch_select(NATIVE_DISPATCH_VULKAN);
#endif
      neg = vkb_negotiation();
      hw_render.context_type    = RETRO_HW_CONTEXT_VULKAN;
      hw_render.version_major   = 1;
      hw_render.version_minor   = 1;
      hw_render.context_reset   = context_reset;
      hw_render.context_destroy = context_destroy;
      /* The frontend keeps the device across a restart of its video
       * driver - a fullscreen toggle, a video setting - and says nothing
       * to the core, which goes on with everything it has on it.  Without
       * this every image of the map is read, decoded and uploaded again,
       * on this thread, each time.  Where the device cannot be kept the
       * frontend destroys and resets the context as before.
       *
       * A frontend that does not honour the flag may still leave
       * context_destroy out because of it: lr_native_context_kept is for
       * the Direct3D 11 and 12 drivers, where that happens. */
      hw_render.cache_context   = true;
      environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE, (void *)neg);
      if (!environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render))
      {
         log_cb(RETRO_LOG_ERROR, "boom3: no Vulkan context from the frontend.\n");
         return false;
      }
      libretro_shared_context = false;
      return true;
   }
#endif

#if defined(HAVE_OPENGLES3)
   /* ES 3.1 is asked for by version, which glsm's GLES set-up cannot do;
    * a frontend that refuses it gets the ES 3.0 renderer's context */
   if (libretro_renderer == R_RENDERER_ES31)
   {
      hw_render.context_type       = RETRO_HW_CONTEXT_OPENGLES_VERSION;
      hw_render.version_major      = 3;
      hw_render.version_minor      = 1;
      hw_render.context_reset      = context_reset;
      hw_render.context_destroy    = context_destroy;
      hw_render.stencil            = true;
      hw_render.depth              = true;
      hw_render.bottom_left_origin = true;
      hw_render.cache_context      = false;
      if (environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render))
      {
         libretro_shared_context = environ_cb(RETRO_ENVIRONMENT_SET_HW_SHARED_CONTEXT, NULL);
         return true;
      }
      log_cb(RETRO_LOG_WARN, "boom3: no OpenGL ES 3.1 context from the frontend; using the ES 3.0 renderer.\n");
      libretro_renderer = R_RENDERER_ES3;
      hw_render.version_minor = 0;
   }
#endif

   params.context_type 	   = get_hw_context_type();
#ifndef HAVE_OPENGLES
   renderer_gl_version(&params.major, &params.minor);
#endif
   params.context_reset    = context_reset;
   params.context_destroy  = context_destroy;
   params.environ_cb       = environ_cb;
   params.stencil          = true;
   params.framebuffer_lock = context_framebuffer_lock;

   if (!glsm_ctl(GLSM_CTL_STATE_CONTEXT_INIT, &params))
   {
      log_cb(RETRO_LOG_ERROR, "Could not setup glsm.\n");
      return false;
   }

	if (environ_cb(RETRO_ENVIRONMENT_SET_HW_SHARED_CONTEXT, NULL))
      libretro_shared_context = true;
   else
      libretro_shared_context = false;

   return true;
}

void destroy_opengl(void)
{
   if (LR_NATIVE())
      return;
   if (!glsm_ctl(GLSM_CTL_STATE_CONTEXT_DESTROY, NULL))
   {
      log_cb(RETRO_LOG_ERROR, "Could not destroy glsm context.\n");
   }

   libretro_shared_context = false;
}

/* The frontend's files, with those of a disc for what has a "disc://" */
static bool disc_environment(unsigned cmd, void *data)
{
	if (cmd == RETRO_ENVIRONMENT_GET_VFS_INTERFACE) {
		((struct retro_vfs_interface_info *)data)->iface = Disc_Files();
		return true;
	}
	return environ_cb(cmd, data);
}

static bool on_disc;

static void disc_unload(void)
{
	if (!on_disc)
		return;
	on_disc = false;
	Disc_Unmount();
	vfs_hybrid_init(environ_cb, NULL);
}

static bool load_game(const char *content);

/* What the game that is in an installer is unpacked to: "<system>/boom3" */
static void installer_keep(void)
{
	const char *system_dir = NULL;
	char dir[1024];

	if (!environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system_dir) || !system_dir || !*system_dir) {
		Disc_SetKeep(NULL);
		return;
	}
	fill_pathname_join(dir, system_dir, "boom3", sizeof(dir));
	Disc_SetKeep(path_mkdir(dir) ? dir : NULL);
}

bool retro_load_game(const struct retro_game_info *info)
{
	struct retro_vfs_interface_info vfs = { 3, NULL };
	bool frontend;

	if (!info || !info->path || engine_broken)
		return false;
	if (!Disc_IsImage(info->path))
		return load_game(info->path);
	if (strlen(info->path) > 4 && !idStr::Icmp(info->path + strlen(info->path) - 4, ".exe"))
		installer_keep();
	/* the image is opened as vfs_hybrid.c opens the paks */
	frontend = strstr(info->path, "://") != NULL;
#if defined(ANDROID) || defined(__ANDROID__)
	frontend = true;
#endif
	if (frontend) {
		for (vfs.required_interface_version = 7; vfs.required_interface_version >= 3; vfs.required_interface_version--) {
			const unsigned asked = vfs.required_interface_version;
			vfs.iface = NULL;
			if (environ_cb(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &vfs) && vfs.iface)
				break;
			vfs.required_interface_version = asked;
		}
		frontend = vfs.iface != NULL;
	}
	if (!Disc_Mount(info->path, frontend ? &vfs : NULL, log_cb)) {
		struct retro_message msg = { Disc_Problem(), 600 };
		environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &msg);
		return false;
	}
	on_disc = true;
	vfs_hybrid_init(disc_environment, NULL);
	if (load_game(Disc_Pack()))
		return true;
	disc_unload();
	return false;
}

static bool load_game(const char *content)
{
	enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
	{
		/* Color Format option, resolved once at load (the pixel format
		   cannot change mid-session).  The two HDR surfaces are asked
		   for and may be refused: 16-bit scRGB falls back to HDR10, and
		   HDR10 to the tone-mapped pipeline on the stock surface, which
		   is what was asked for minus the part the frontend cannot do.
		   Falling back to plain 24-bit instead turned the whole scene
		   pipeline off and the only clue was one warning line. */
		struct retro_variable cfv = { "doom_color_format", NULL };
		const char *want = (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &cfv) && cfv.value)
				? cfv.value : "24bit";
		bool scrgb = strcmp(want, "16bit-scrgb") == 0;
		bool hdr10 = scrgb || strcmp(want, "30bit-hdr") == 0;
		hdr_output_active = hdr10 || strcmp(want, "24bit-tonemapped") == 0;
		particle_resolution_apply();
		hdr_pq_output = false;
		hdr_scrgb_output = false;
		hdr_scrgb_accepted = false;
		if (scrgb) {
			enum retro_pixel_format sf = RETRO_PIXEL_FORMAT_SCRGB_RGBA16F;
			if (environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &sf)) {
				fmt = sf;
				hdr_pq_output = true;
				hdr_scrgb_output = true;
				hdr_scrgb_accepted = true;
			} else if (log_cb)
				log_cb(RETRO_LOG_WARN, "[boom3] this frontend has no scRGB FP16 surface; asking for HDR10\n");
		}
		if (hdr10 && !hdr_scrgb_output) {
			enum retro_pixel_format hf = RETRO_PIXEL_FORMAT_HDR10_2101010;
			if (environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &hf)) {
				fmt = hf;
				hdr_pq_output = true;
			} else if (log_cb)
				log_cb(RETRO_LOG_WARN, "[boom3] this video driver has no HDR10 "
						"surface; running the 24-bit tone-mapped pipeline instead, "
						"so the display transform still applies\n");
		}
	}
	/* Say plainly which output path is running.  Working this out from
	 * the absence of an effect cost a bug report. */
	if (log_cb)
		log_cb(RETRO_LOG_INFO, "[boom3] output path: %s\n",
				!hdr_output_active ? "stock 24-bit, no scene pipeline - "
						"display transform and its options have no effect" :
				hdr_scrgb_output ? "16-bit scRGB, linear Rec.709 at 80 nits" :
				hdr_pq_output ? "30-bit HDR10, PQ encode" :
				"24-bit tone-mapped, full scene pipeline");

	if (hdr_output_active) {
		struct retro_variable pv = { "doom_hdr_precision", NULL };
		if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &pv) && pv.value) {
			hdr_fp16_scene = strcmp(pv.value, "fp16") == 0;
			hdr_fp32_scene = strcmp(pv.value, "fp32") == 0;
		}
		pv.key = "doom_hdr_true_blend";
		pv.value = NULL;
		if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &pv) && pv.value)
			hdr_unbounded_blend = strcmp(pv.value, "disabled") != 0;
		if ((hdr_fp16_scene || hdr_fp32_scene) && log_cb)
			log_cb(RETRO_LOG_INFO, "[boom3] %s scene target, multi-pass blending %s\n",
					hdr_fp32_scene ? "FP32" : "FP16",
					hdr_unbounded_blend ? "unbounded" : "clamped per pass");
	}
	if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt))
	{
		if (log_cb)
			log_cb(RETRO_LOG_INFO, "XRGB8888 is not supported.\n");
		return false;
	}

	{
		/*
		   MUST_INITIALIZE: retro_serialize_size() honestly returns 0
		   until a map is loaded (there is no session to serialize), and
		   without this quirk the frontend reads that early 0 as "this
		   core cannot serialize at all" and disables rewind/savestate
		   features permanently at init. The quirk says: support exists,
		   ask again once content is actually running.
		*/
		uint64_t quirks = RETRO_SERIALIZATION_QUIRK_MUST_INITIALIZE
		                | RETRO_SERIALIZATION_QUIRK_CORE_VARIABLE_SIZE
		                | RETRO_SERIALIZATION_QUIRK_ENDIAN_DEPENDENT
		                | RETRO_SERIALIZATION_QUIRK_PLATFORM_DEPENDENT;
		environ_cb(RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS, &quirks);
	}

	libretro_renderer = renderer_option();
	if (log_cb)
	{
		static const char *const names[] = { "ARB2", "ES2", "ES3", "ES3.1", "Vulkan", "Direct3D 11", "Direct3D 12", "deko3d", "Direct3D 9", "Metal" };
		log_cb(RETRO_LOG_INFO, "[boom3] renderer: %s\n",
				(unsigned)libretro_renderer < sizeof(names) / sizeof(names[0]) ? names[libretro_renderer] : "?");
	}

	hw_render.context_type    = get_hw_context_type();
	hw_render.context_reset   = context_reset;
	hw_render.context_destroy = context_destroy;
	hw_render.bottom_left_origin = true;
	hw_render.depth = true;
	hw_render.stencil = true;

#if defined(HAVE_OPENGLES_3_2)
   hw_render.version_major = 3;
   hw_render.version_minor = 2;
#elif defined(HAVE_OPENGLES_3_1)
   hw_render.version_major = 3;
   hw_render.version_minor = 1;
#elif defined(HAVE_OPENGLES3)
   hw_render.version_major = 3;
   hw_render.version_minor = 0;
#elif !defined(HAVE_OPENGLES)
   renderer_gl_version(&hw_render.version_major, &hw_render.version_minor);
#endif

	if (!initialize_opengl())
	{
		if (log_cb)
			log_cb(RETRO_LOG_ERROR, "boom3: libretro frontend doesn't have OpenGL support.\n");
		return false;
	}
	
#if defined(_WIN32)
	char slash = '\\';
#else
	char slash = '/';
#endif
	bool use_external_savedir = false;
	const char *base_save_dir = NULL;

	update_variables(true);

#ifdef BOOM3_VR
	/* VR follows the headset from retro_run.  The eye targets are 8-bit, so
	 * only a load that chose XRGB8888 can enter it. */
	vr_24bit = fmt == RETRO_PIXEL_FORMAT_XRGB8888;
	vr_active = false;
	memset( &vr_hold_state, 0, sizeof( vr_hold_state ) );
	vr_status_unsupported = false;
	vr_refused            = false;
	vr_blocked_logged     = false;
#endif

	b3link_load(environ_cb, (unsigned)framerate);

	// negotiate float audio output (RETRO_ENVIRONMENT_GET_AUDIO_SAMPLE_BATCH_FLOAT):
	// decided once per loaded game. On success the whole pipeline runs the
	// all-float mixer with [-1,1] output; otherwise the all-s16 integer mixer.
	audio_output_float = false;
	memset(&audio_float_cb, 0, sizeof(audio_float_cb));
	if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_SAMPLE_BATCH_FLOAT, &audio_float_cb)
	    && audio_float_cb.batch) {
		audio_output_float = true;
	}
	soundSystem->SetOutputFloat(audio_output_float);
	if (log_cb)
		log_cb(RETRO_LOG_INFO, "[boom3] audio output format: %s\n",
		       audio_output_float ? "float32 [-1,1] (negotiated)" : "int16 (deterministic integer mixer)");
	// reset the per-frame sample budget for the new session
	audio_rem_acc = 0;
	audio_frame_carry = 0;
	load_rem_acc = 0;
	load_frame_carry = 0;
	/* nor is a part of a turn of the last game's made in this one */
	memset( input_seen.look_mouse, 0, sizeof( input_seen.look_mouse ) );
	memset( input_seen.look_stick, 0, sizeof( input_seen.look_stick ) );
	
	extract_directory(g_rom_dir, content, sizeof(g_rom_dir));
	
	snprintf(g_pak_path, sizeof(g_pak_path), "%s", content);

	/* game selection: auto-detect RoE from the content's directory name
	 * (retail installs keep RoE data in <install>/d3xp/ beside base/),
	 * with a core option override for unconventional layouts */
	{
		char content_dir_name[1024];
		bool roe = false;
		struct retro_variable gv = { "doom_game", NULL };

		extract_basename(content_dir_name, g_rom_dir, sizeof(content_dir_name));
		if (idStr::Icmp(content_dir_name, "d3xp") == 0)
			roe = true;

		if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &gv) && gv.value)
		{
			if (strcmp(gv.value, "doom3") == 0)
				roe = false;
			else if (strcmp(gv.value, "d3xp") == 0)
				roe = true;
			/* "auto": keep the detection result */
		}
		set_game_args(roe, content_dir_name);
		if (log_cb)
			log_cb(RETRO_LOG_INFO, "[boom3] game: %s (content dir '%s')\n",
			       roe ? "Doom 3: Resurrection of Evil (fs_game d3xp)" : "Doom 3",
			       content_dir_name);
	}
	
	if (environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &base_save_dir) && base_save_dir)
	{
		// (where saves are to go beside the content that is the game's directory
		// itself, which needs none of its name in it)
		const size_t rom_len = strlen(g_rom_dir);
		const bool beside = idStr::Cmpn(base_save_dir, g_rom_dir, rom_len) == 0
			&& (!base_save_dir[rom_len] || ((base_save_dir[rom_len] == '/' || base_save_dir[rom_len] == '\\') && !base_save_dir[rom_len + 1]));

		if (strlen(base_save_dir) > 0 && !beside)
		{
			// Get game 'name' (i.e. subdirectory)
			// half of g_save_dir each, so "<base><slash><name>" always fits
			// and snprintf() never has to truncate
			char game_name[sizeof(g_save_dir) / 2 - 1];
			extract_basename(game_name, g_rom_dir, sizeof(game_name));

			// > Build final save path
			snprintf(g_save_dir, sizeof(g_save_dir), "%.*s%c%s",
					(int)(sizeof(g_save_dir) / 2 - 1), base_save_dir, slash, game_name);
			use_external_savedir = true;
			
			// > Create save directory, if required
			if (!path_is_directory(g_save_dir))
			{
				use_external_savedir = path_mkdir(g_save_dir);
			}
		}
	}
	
	// > Error check
	if (!use_external_savedir)
	{
		// > Use ROM directory fallback...
		snprintf(g_save_dir, sizeof(g_save_dir), "%s", g_rom_dir);
	}
	else
	{
		// > Final check: is the save directory the same as the 'rom' directory?
		//   (i.e. ensure logical behaviour if user has set a bizarre save path...)
		use_external_savedir = (strcmp(g_save_dir, g_rom_dir) != 0);
	}
	

	/* The game writes to the directory of its name in the save directory, and
	 * reads what is there before what is in its install. Where there is none it
	 * writes to its install, or beside a disc's image. */
	if (idStr::Cmpn(content, DISC_ROOT, sizeof(DISC_ROOT) - 1) == 0) {
		if (!use_external_savedir) {
			fill_pathname_join(g_save_dir, Disc_Beside(), g_rom_dir + sizeof(DISC_ROOT), sizeof(g_save_dir));
			if (!path_is_directory(g_save_dir))
				path_mkdir(g_save_dir);
		}
		Disc_SetHome(g_save_dir);
		snprintf(g_rom_dir, sizeof(g_rom_dir), "%s", DISC_ROOT "//.");
	} else
		extract_directory(g_rom_dir, g_rom_dir, sizeof(g_rom_dir));
	extract_directory(g_write_dir, g_save_dir, sizeof(g_write_dir));
	BUILD_DATADIR = g_rom_dir;

#if defined(BOOM3_VR)
	/* VR's hands come from the pack in RetroArch's system/boom3 directory. */
	if (vr_user_enable) {
		char vr_pak[1024];
		const char *system_dir = NULL;
		if (environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system_dir) &&
				system_dir && system_dir[0]) {
			fill_pathname_join(vr_pak, system_dir, "boom3", sizeof(vr_pak));
			fill_pathname_join(vr_pak, vr_pak, "pak399.pk4", sizeof(vr_pak));
		} else {
			snprintf(vr_pak, sizeof(vr_pak), "%s", "system/boom3/pak399.pk4");
		}
		if (!path_is_valid(vr_pak)) {
			const char *text = "Additional required hand models missing; place pak399.pk4 in RetroArch's system/boom3 folder. Download from https://github.com/libretro/boom3";
			struct retro_message_ext message = {
				text,
				10000,
				3, // priority
				RETRO_LOG_WARN,
				RETRO_MESSAGE_TARGET_ALL,
				RETRO_MESSAGE_TYPE_NOTIFICATION,
				-1 // progress
			};

			environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE_EXT, &message);
			if (log_cb)
				log_cb(RETRO_LOG_WARN, "[boom3] VR: %s not found. %s\n", vr_pak, text);
		}
	}
#endif

	return true;
}

/*
===================
GLimp_ExtensionPointer
===================
*/
GLExtension_t GLimp_ExtensionPointer(const char *name) {
	return (GLExtension_t)hw_render.get_proc_address(name);
}

static const gp_layout_t *pending_layout = &classic;

static void gp_layout_set_bind(const gp_layout_t *layout)
{
    // clear all joy keys
    for (int k = K_FIRST_JOY; k <= K_LAST_JOY; k++) {
        idKeyInput::SetBinding(k, "");
    }
    // set each binding directly
    for (unsigned i = 0; layout->bind[i].key; ++i) {
        int keynum = idKeyInput::StringToKeyNum(layout->bind[i].key);
        if (keynum != -1)
            idKeyInput::SetBinding(keynum, layout->bind[i].com);
    }
    /* AUX7-10 were the left stick as four keys; it moves the player
     * directly now (UsercmdGen_SetStickMove), and a config saved with
     * those binds must not leave them answering to anything. */
    idKeyInput::SetBinding(K_AUX7,  "");
    idKeyInput::SetBinding(K_AUX8,  "");
    idKeyInput::SetBinding(K_AUX9,  "");
    idKeyInput::SetBinding(K_AUX10, "");
}

/* Which defaults the bindings started from, in the config beside them. The
 * defaults go on when these say another set, or none: the first start, a
 * layout chosen in the frontend, the menu's reset to defaults (which
 * resets every cvar), or a new version of a set. Otherwise the bindings
 * are the player's. */
static idCVar lr_keyBinds( "lr_keyBinds", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "version of the keyboard and mouse defaults the bindings started from" );
static idCVar lr_padBinds( "lr_padBinds", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "controller layout, and its version, the bindings started from" );

/* one up when a set changes and is to go out to existing configs */
#define LR_KEYBINDS_VERSION 1
#define LR_PADBINDS_VERSION 1

static const struct { const char *key; const char *com; } key_defaults[] = {
   { "MOUSE1", "_attack" },
   { "MOUSE2", "_zoom" },
   { "MOUSE3", "_impulse19" },
   { "MOUSE4", "_impulse15" },
   { "MOUSE5", "_impulse14" },
   { "w", "_forward" },
   { "s", "_back" },
   { "a", "_moveLeft" },
   { "d", "_moveRight" },
   { "SPACE", "_moveUp" },
   { "c", "_moveDown" },
   { "SHIFT", "_speed" },
   { "e", "_impulse19" },
   { "r", "_impulse13" },
   { "f", "_impulse41" },
   { "q", "_impulse14" },
   { "`", "toggleConsole" },
   { "1", "_impulse1" },
   { "2", "_impulse2" },
   { "3", "_impulse3" },
   { "4", "_impulse4" },
   { "5", "_impulse5" },
   { "6", "_impulse6" },
   { "7", "_impulse7" },
   { "ESCAPE", "_escape" },
};

static int pad_layout_id( const gp_layout_t *layout )
{
   int id = 1;
   if ( layout == &classic_alt )
      id = 2;
   else if ( layout == &modern )
      id = 3;
   else if ( layout == &kb_mouse )
      id = 4;
#ifdef BOOM3_VR
   else if ( layout == &vr_quest )
      id = 5;
#endif
   return LR_PADBINDS_VERSION * 100 + id;
}

/* The layout in force; the headset's while VR runs, except that the
 * keyboard and mouse mode keeps no joypad either way. */
static const gp_layout_t *pad_layout_now( void )
{
#ifdef BOOM3_VR
   if ( vr_active && pending_layout != &kb_mouse )
      return &vr_quest;
#endif
   return pending_layout;
}

/* Every frame, and wherever the layout may have changed. */
static void binds_follow( void )
{
   const gp_layout_t *layout = pad_layout_now();
   const int id              = pad_layout_id( layout );
#ifdef BOOM3_VR
   /* the player's own pad bindings, while the headset's are on */
   static idStr flat_binds[K_LAST_JOY - K_FIRST_JOY + 1];
   static int flat_id;
#endif

   if ( lr_keyBinds.GetInteger() != LR_KEYBINDS_VERSION )
   {
      size_t i;
      for ( i = 0; i < sizeof( key_defaults ) / sizeof( key_defaults[0] ); i++ )
         idKeyInput::SetBinding( idKeyInput::StringToKeyNum( key_defaults[i].key ),
               key_defaults[i].com );
      lr_keyBinds.SetInteger( LR_KEYBINDS_VERSION );
   }

   if ( lr_padBinds.GetInteger() == id )
      return;
#ifdef BOOM3_VR
   if ( layout == &vr_quest )
   {
      int k;
      for ( k = K_FIRST_JOY; k <= K_LAST_JOY; k++ )
         flat_binds[k - K_FIRST_JOY] = idKeyInput::GetBinding( k );
      flat_id = lr_padBinds.GetInteger();
   }
#endif
   gp_layout_set_bind( layout );
#ifdef BOOM3_VR
   if ( layout == &vr_quest )
   {
      /* the right stick's weapon flicks */
      idKeyInput::SetBinding( K_AUX11, "_impulse15" );
      idKeyInput::SetBinding( K_AUX12, "_impulse14" );
      /* a bare weapon hand's index finger: vr_finger_fire */
      idKeyInput::SetBinding( K_AUX13, "_attack" );
   }
   else if ( flat_id == id )
   {
      int k;
      for ( k = K_FIRST_JOY; k <= K_LAST_JOY; k++ )
         idKeyInput::SetBinding( k, flat_binds[k - K_FIRST_JOY] );
      flat_id = 0;
   }
#endif
   lr_padBinds.SetInteger( id );
}

#ifdef BOOM3_VR
/* The controls the frontend lists, and the bindings behind them, as VR
 * starts and stops */
static void vr_controls_apply( void )
{
   environ_cb( RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)pad_layout_now()->desc );
   binds_follow();
}
#endif

void retro_set_controller_port_device(unsigned port, unsigned device)
{
   if (port == 0)
   {
      switch (device)
      {
         case RETRO_DEVICE_JOYPAD:
            doom_devices[port] = RETRO_DEVICE_JOYPAD;
            environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, classic.desc);
            pending_layout = &classic;
            break;
         case RETRO_DEVICE_JOYPAD_ALT:
            doom_devices[port] = RETRO_DEVICE_JOYPAD;
            environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, classic_alt.desc);
            pending_layout = &classic_alt;
            break;
         case RETRO_DEVICE_MODERN:
            doom_devices[port] = RETRO_DEVICE_MODERN;
            environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, modern.desc);
            pending_layout = &modern;
            break;
         case RETRO_DEVICE_KEYBOARD:
            doom_devices[port] = RETRO_DEVICE_KEYBOARD;
            environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, kb_mouse.desc);
            pending_layout = &kb_mouse;
            break;
         case RETRO_DEVICE_NONE:
         default:
            doom_devices[port] = RETRO_DEVICE_NONE;
            if (log_cb)
               log_cb(RETRO_LOG_ERROR, "[libretro]: Invalid device.\n");
      }

      if (!first_boot)
#ifdef BOOM3_VR
            vr_controls_apply();
#else
            binds_follow();
#endif
   }
}



/* The in-game census, for the hosts' gate: once a map is up and not
 * loading, a frame is meant to allocate nothing and read no file on the
 * main thread.  The heap's count (Mem_GetFrameStats) covers the engine;
 * the renderer's (R_StaticAlloc) and the bytes the main thread read
 * from files (the reader's do not count) are the parts gated at 0. */
extern retro_atomic_int_t r_staticAllocCalls;
static unsigned census_frames, census_heap, census_renderer, census_read;
static int census_renderer_last, census_read_last;

static bool game_frame_in_game(void)
{
	return sessLocal.mapSpawned && !sessLocal.MapLoadInProgress() && !sessLocal.insideExecuteMapChange;
}

/* inGameBefore: the state as the frame began, so the frame a map comes
 * up on, which spawns, is not counted */
static void game_frame_census(bool inGameBefore)
{
	memoryStats_t allocs, frees;
	int calls = retro_atomic_load_relaxed_int(&r_staticAllocCalls);
	Mem_GetFrameStats(allocs, frees);
	Mem_ClearFrameStats();
	const int readCount = fileSystem->GetReadCount();
	if (inGameBefore && game_frame_in_game()) {
		census_frames++;
		census_heap += (unsigned)allocs.num;
		census_renderer += (unsigned)(calls - census_renderer_last);
		if (readCount > census_read_last) /* a map change resets the count */
			census_read += (unsigned)(readCount - census_read_last);
	}
	census_renderer_last = calls;
	census_read_last = readCount;
}

/* The frontend throws this retro_run's picture away, as it does for all but
 * the last of a run-ahead: it is not drawn (R_IssueRenderCommands). */
bool retro_frame_unseen;

static void RetroAheadFrame(void);
static void retro_run_frame(void)
{
#ifdef BOOM3_VR
   bool vr_dupe;

   vr_update( &vr_dupe );
   if ( vr_dupe )
   {
      /* the headset is away for now: show the last frame again, keep the
       * frontend fed, and leave the clock where it is */
      poll_cb();
      video_cb( NULL, vr_eye_w * 2, vr_eye_h, 0 );
      audio_upload_silence();
      return;
   }
#endif

#ifdef BOOM3_VULKAN_RENDERER
   if (LR_VULKAN())
   {
      /* The context is kept over a restart of the frontend's video driver
       * (cache_context), and a frontend whose render interface lived in
       * that driver has freed the one the backend holds. */
      const struct retro_hw_render_interface *iface = NULL;
      if (environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) && iface
            && iface->interface_type == RETRO_HW_RENDER_INTERFACE_VULKAN)
         vulkan_interface_moved((const struct retro_hw_render_interface_vulkan *)iface);
   }
#endif
#ifdef BOOM3_METAL_RENDERER
   if (LR_METAL())
   {
      /* The same holds of the Metal driver: the interface is asked for
       * again each frame, and the backend goes on with it where the
       * device and the queue are the ones it is on. */
      const struct retro_hw_render_interface *iface = NULL;
      if (environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void *)&iface) && iface
            && iface->interface_type == RETRO_HW_RENDER_INTERFACE_METAL)
         metal_interface_moved((const struct retro_hw_render_interface_metal *)iface);
   }
#endif

   /* Advance the deterministic clock by exactly one frame. All engine
    * timing (game tic schedule, com_frameTime, the render-side tic
    * fraction, sound sample time) derives from the frame COUNT - never
    * from a wall clock - so core behavior is a pure function of the
    * retro_run() call count and polled input, independent of host speed,
    * fast-forward or frame stepping. */
   Core_AdvanceFrame();

   if (!libretro_shared_context && !LR_NATIVE())
      glsm_ctl(GLSM_CTL_STATE_BIND, NULL);

	if (first_boot) {
		/* Startup a step at a time.  Running all of it here is what froze
		 * the frontend during the first load: retro_run has to return for
		 * the interface to breathe, and the whole of common->Init used to
		 * happen before it did.  Present a duplicate frame between steps
		 * so the frontend has something to show and something to poll. */
		static bool boot_started = false;
		if (!boot_started) {
			network_init();
			boot_started = true;
		}
		if (Com_InitIncremental( fake_argc, fake_argv )) {
			if (!libretro_shared_context && !LR_NATIVE())
				glsm_ctl(GLSM_CTL_STATE_UNBIND, NULL);
#ifdef BOOM3_NATIVE_RENDERERS
			if (LR_NATIVE()) {
				vk_present();
				return;
			}
#endif
#ifdef BOOM3_VR
			video_cb( NULL, vr_active ? vr_eye_w * 2 : scr_width, vr_active ? vr_eye_h : scr_height, 0 );
#else
			video_cb(NULL, scr_width, scr_height, 0);
#endif
			return;
		}
		first_boot = false;
#ifdef BOOM3_NATIVE_RENDERERS
		if (LR_NATIVE())
			RB_VK_WarmAhead( false );
#endif

#ifdef BOOM3_VR
		cmdSystem->AddCommand( "vr_recenter", Cmd_VRRecenter_f, CMD_FL_SYSTEM, "recentre the VR view" );
#endif
		update_variables(false);
#ifdef BOOM3_VR
		vr_controls_apply();
#else
		binds_follow();
#endif
	}
	
	RetroAheadFrame();

	bool updated = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		sessLocal.ImageForget();
		update_variables(false);
	}
	binds_follow();

	if (!LR_NATIVE())
		hdr_bind_scene();
#ifdef BOOM3_NATIVE_RENDERERS
	else
		hdr_fe_query( &hdr_fe );
#endif

	{
		const bool inGame = game_frame_in_game();
		int shown = 0;
		retro_frame_unseen = environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &shown)
				&& !(shown & RETRO_AV_ENABLE_VIDEO);
		common->Frame();
		game_frame_census(inGame);
	}

   if (!libretro_shared_context && !LR_NATIVE())
      glsm_ctl(GLSM_CTL_STATE_UNBIND, NULL);
	
	/* the sound mix overlaps the render thread's recording of the frame */
	audio_process();
	audio_upload_frame();
#ifdef BOOM3_NATIVE_RENDERERS
	if (LR_NATIVE())
		vk_present();
	else
#endif
	if (retro_frame_unseen)
		video_cb(NULL, scr_width, scr_height, 0);
	retro_frame_unseen = false;
}

/* The link cable's clock counts retro_run calls, whatever a call did, so
 * every one of them is a frame to it. */
void retro_run(void)
{
	b3link_frame_begin();
	if (!game_failed) {
		try {
			retro_run_frame();
		} catch ( idFatalException &e ) {
			game_fail(e.error);
		} catch ( idException &e ) {
			game_fail(e.error);
		}
		if (game_failed && !libretro_shared_context && !LR_NATIVE())
			glsm_ctl(GLSM_CTL_STATE_UNBIND, NULL);
	}
	if (game_failed) {
		poll_cb();
		video_cb(NULL, scr_width, scr_height, 0);
	}
	b3link_frame_end();
}

/*
===================
GLimp_SwapBuffers
===================
*/
/*
===========================================================================
30-bit / HDR10 output (doom_color_format).

The engine renders exactly as it always has - gamma-encoded, SDR,
Rec.709 content - but into a private RGB10_A2 scene target instead of
the frontend framebuffer. At presentation a fullscreen pass converts
that scene into what an HDR10 swapchain actually expects, per the
contract in libretro.h:

 - EOTF: the scene is sRGB-encoded and an HDR10 surface is PQ (SMPTE
   ST 2084) absolute luminance; presenting sRGB numbers on a PQ
   swapchain is the classic washed-out-and-dim mismatch. The pass
   linearizes with the exact inverse-sRGB EOTF, anchors 1.0 at the
   frontend's paper-white nits (retro_hdr_metadata.paper_white_nits,
   default 200), and PQ-encodes over the 0..10000 nit range.
 - Gamut: Rec.709 -> Rec.2020 rotation on linear values, honouring the
   frontend's Colour Boost setting (retro_hdr_metadata.expand_gamut): Accurate is
   the true colorimetric matrix, Super skips rotation so the display's
   Rec.2020 interpretation provides the boost, Wide reinterprets the
   709 coordinates as DCI-P3, Expanded sits halfway between Accurate
   and Wide. The middle modes approximate the frontend's SDR
   treatment; flagged for verification against RetroArch's own tables.
 - Highlight roll-off (doom_hdr_rolloff): the headroom between paper
   white and the display peak (retro_hdr_metadata.max_nits, default 1000) is
   where highlights may expand. Reinhard (Soft-Knee) is mid-tone
   exact - identity up to the knee, then the same slope-continuous
   rational approach the audio saturator uses, toward the peak
   asymptote. ACES (Filmic) runs the Narkowicz ACES fit normalized to
   the peak: filmic contrast through the mids, gentler shoulder. With
   peak <= paper white the contract says treat as zero headroom: both
   curves collapse to a clamp.
 - Quantization: the scene target is 10-bit so the conversion source
   never drops below the output depth, and the PQ result is dithered
   with a +-0.5 LSB (of 10 bits) spatial hash before the hardware
   quantizes - the sRGB->PQ curve remap otherwise bands visibly in
   dark gradients, which is the classic 10-bit HDR quantization
   artifact.
 - Output mode (retro_hdr_metadata.output_mode): HDR10 and scRGB swapchains both
   receive the same PQ Rec.2020 frame here. The colorimetric argument:
   every gamut intent above is expressed as actual Rec.2020
   coordinates, and a conversion to scRGB that respects colorimetry
   preserves them. VERIFIED on hardware (RetroArch 1.22.2 Win32 gl,
   FP16 scRGB swapchain, RTX 5090): 24-bit and 30-bit side by side
   show no hue rotation or saturation shift - the shared encoding is
   correct and no per-mode compensation is needed. Mode 0 (HDR off
   while the HDR10 format is set) logs once and keeps encoding - the
   image stays viewable, just tone-shifted - and the right fix is
   switching the core option back to 24-bit.

Shaders are legacy GLSL (attribute/varying/texture2D) with a small
GLES precision prefix: the engine requests compatibility GL / GLES2
contexts, which is what both the gl2 and glcore frontend drivers
serve it, so one dialect covers every target.

24-bit mode touches none of this: no scene FBO, no pass, the exact
pre-existing XRGB8888 path byte for byte.
===========================================================================
*/

#ifdef LR_GLSL_PASSES
static const char *hdr_vs_src =
	"attribute vec2 aPos;\n"
	"varying vec2 vUV;\n"
	"void main() {\n"
	"  vUV = aPos * 0.5 + 0.5;\n"
	"  gl_Position = vec4(aPos, 0.0, 1.0);\n"
	"}\n";
#endif /* HAVE_OPENGLES */

#ifdef LR_GLSL_PASSES
static const char *hdr_fs_src =
	"#ifdef GL_ES\nprecision highp float;\n#endif\n"
	"varying vec2 vUV;\n"
	"uniform sampler2D uScene;\n"
	"uniform sampler2D uBloomT;\n"
	"uniform sampler2D uBloomW;\n"
	"uniform float uBloomAmt;\n"
	"uniform vec3 uHal;\n"
	"uniform float uCa;\n"
	"uniform vec3 uSsaa;\n"
	"uniform float uHlDesat;\n"
	"uniform vec2 uOutEnc;\n"   /* x: 2 linear scRGB / 1 PQ / 0 gamma-2.4, y: dither LSB */
	"uniform vec2 uBandW;\n"
	"uniform float uEncScale;\n"
	"uniform float uFrame;\n"
	"uniform mat3 uGamut;\n"
	/* parms: x = paperWhite/10000, y = headroom H (>=1), z = aces flag,
	   w = knee (Reinhard) */
	"uniform vec4 uParms;\n"
	"uniform vec2 uExpand;\n"
	"uniform vec3 uFilm;\n"
	"uniform sampler2D uFilmLut;\n"
	"uniform sampler2D uFilmDesat;\n"   /* 1/(maxEv-minEv), pivot, normalisation */
	"uniform vec3 uAces;\n"
	"uniform vec4 uGt;\n"     /* GT: toe m, S0, 1-S1, C2 - solved on the CPU */
	/* Decode with a pure 2.4 power, matching RetroArch.

	   The frontend converts SDR core output for an HDR swapchain with
	   pow(abs(sdr.rgb), 2.4) - identically in hdr.frag and
	   hdr_sm5.hlsl.h - and re-encodes with 1/2.4. That is also what
	   BT.1886 specifies, so it is what an HDR display applies to the
	   24-bit signal this mode is meant to be compared against.

	   The inverse-sRGB curve that used to be here differs from it
	   almost entirely in the toe: sRGB is linear below 0.04045, a much
	   shallower approach to black than any power function, so decoded
	   shadows came out 18.5x too bright at code 0.02, 5.2x at 0.05 and
	   2.5x at 0.10, converging by mid grey (1.13x at 0.50) and exact at
	   1.0. Paper white is unaffected either way - only the shape below
	   it changes. On a game built around its shadows that was the most
	   visible remaining difference between 30-bit and 24-bit output,
	   and it made boom3 inconsistent with every other core the frontend
	   renders.

	   abs() rather than max(): parity with the frontend, and the FP16
	   epilogue already clamps its low side. */
	"vec3 srgbToLinear(vec3 c) {\n"
	"  return pow(abs(c), vec3(2.4));\n"
	"}\n"
	/*
	   Highlight roll-off, three curves behind one shape.

	   Each curve is normalised so paper white lands on paper white,
	   which also pins its asymptote: ACES flattens at 1.285x paper
	   white and Hejl at 1.463x, whatever the display can do.  So the
	   curve runs up to paper white and a shoulder carries everything
	   above it out to H, joined at the curve's own gradient there.
	   uAces.x is A = (H-1)/slope and uAces.y is that gradient, both
	   measured on the CPU from whichever curve is selected.

	   Reinhard needs none of this - its shoulder is built from H
	   already - so it keeps its own form below.

	   Hejl's published curve bakes in a display gamma.  This pipeline
	   works in linear light and encodes PQ at the end, so the 2.2 is
	   undone rather than inherited.
	*/
	"float shoulder(float v, float base) {\n"
	"  if (v <= 1.0) return base;\n"
	"  float e = v - 1.0;\n"
	"  return 1.0 + e * uAces.x * uAces.y / (e + uAces.x);\n"
	"}\n"
	/*
	   The RGB operators.  Each reads luminance, the peak channel or a
	   matrix, so a channel's result depends on the other two - which is
	   what lets a highlight desaturate toward white as it clips instead
	   of sliding toward whichever primary saturated last.  Normalised
	   by their own value at white like the scalar curves.
	*/
	/* The full ACES 2.0 output transform, transcribed from the CPU
	   reference in aces2_jmh.cpp and verified against it.  It reads the
	   hue tables from uLut, which the ACES 2.0 mode uploads to unit 3 -
	   16-bit where the driver takes it, 8-bit on GLES2. */
	"uniform mat3 uInRgbToCam, uInCamToRgb, uInConeToAab, uInAabToCone;\n"
	"uniform mat3 uLimRgbToCam, uLimCamToRgb, uLimConeToAab, uLimAabToCone;\n"
	"uniform vec4 uInScalars;   /* F_L_n, cz, inv_cz, A_w_J */\n"
	"uniform vec4 uLimScalars;\n"
	"uniform vec4 uTs;          /* m_2, s_2, g, t_1 */\n"
	"uniform vec4 uCc;\n"
	"uniform vec4 uCc2;         /* compr, ccScale, mid_J, focus_dist */\n"
	"uniform vec4 uGm;          /* lower_hull_gamma_inv, forward_limit, 0, 0 */\n"
	"uniform sampler2D uLut;\n"
	"uniform vec4 uLutScale;    /* cuspJ, cuspM, reachM, gammaInv */\n"
	"\n"
	"float coneFwd(float v){ float a=abs(v); float f=pow(a,0.42); float r=f/(27.13+f); return v<0.0?-r:r; }\n"
	"float coneInv(float v){ float a=min(abs(v),0.99); float f=(27.13*a)/(1.0-a); float r=pow(f,1.0/0.42); return v<0.0?-r:r; }\n"
	"\n"
	"vec3 rgbToJMh(vec3 rgb, mat3 toCam, mat3 coneToAab, vec4 sc){\n"
	"  vec3 m = toCam * rgb;\n"
	"  vec3 a = vec3(coneFwd(m.x), coneFwd(m.y), coneFwd(m.z));\n"
	"  vec3 Aab = coneToAab * a;\n"
	"  if (Aab.x <= 0.0) return vec3(0.0);\n"
	"  float J = 100.0 * pow(Aab.x, sc.y);\n"
	"  float M = length(Aab.yz);\n"
	"  float h = degrees(atan(Aab.z, Aab.y));\n"
	"  if (h < 0.0) h += 360.0;\n"
	"  return vec3(J, M, h);\n"
	"}\n"
	"vec3 jmhToRgb(vec3 JMh, mat3 aabToCone, mat3 toRgb, vec4 sc){\n"
	"  float hr = radians(JMh.z);\n"
	"  vec3 Aab = vec3(pow(JMh.x*0.01, sc.z), JMh.y*cos(hr), JMh.y*sin(hr));\n"
	"  vec3 a = aabToCone * Aab;\n"
	"  vec3 m = vec3(coneInv(a.x), coneInv(a.y), coneInv(a.z));\n"
	"  return toRgb * m;\n"
	"}\n"
	"float jToY(float J, vec4 sc){ float A=pow(abs(J)*0.01, sc.z); return coneInv(sc.w*A)/sc.x; }\n"
	"float yToJ(float Y, vec4 sc){ float Ra=coneFwd(abs(Y)*sc.x); float J=100.0*pow(Ra/sc.w, sc.y); return Y<0.0?-J:J; }\n"
	"\n"
	"float tsFwd(float x){ float f=uTs.x*pow(max(x,0.0)/(x+uTs.y), uTs.z); return max(f*f/(f+uTs.w),0.0)*100.0; }\n"
	"\n"
	"float ccNorm(float h){\n"
	"  float hr=radians(h); float a=cos(hr), b=sin(hr);\n"
	"  float c2=a*a-b*b, s2=2.0*a*b, c3=4.0*a*a*a-3.0*a, s3=3.0*b-4.0*b*b*b;\n"
	"  return (11.34072*a + 16.46899*c2 + 7.88380*c3 + 14.66441*b - 6.37224*s2 + 9.19364*s3 + 77.12896) * uCc2.y;\n"
	"}\n"
	"float toeFwd(float x, float limit, float k1in, float k2in){\n"
	"  if (x > limit) return x;\n"
	"  float k2=max(k2in,0.001); float k1=sqrt(k1in*k1in+k2*k2);\n"
	"  float k3=(limit+k1)/(limit+k2);\n"
	"  float mb=k3*x-k1, mc=k2*k3*x;\n"
	"  return 0.5*(mb+sqrt(mb*mb+4.0*mc));\n"
	"}\n"
	"vec4 lutAt(float h){\n"
	"  float u = (mod(h,360.0)+0.5)/360.0;\n"
	"  return texture2D(uLut, vec2(u,0.5)) * uLutScale;\n"
	"}\n"
	"vec3 chromaCompress(vec3 JMh, float tmJ, vec4 lut){\n"
	"  if (JMh.y == 0.0) return vec3(tmJ, 0.0, JMh.z);\n"
	"  float nJ = tmJ/uCc.x;\n"
	"  float snJ = max(0.0, 1.0-nJ);\n"
	"  float Mn = ccNorm(JMh.z);\n"
	"  float limit = pow(nJ, uCc.y) * lut.z / Mn;\n"
	"  float M = JMh.y * pow(tmJ/JMh.x, uCc.y);\n"
	"  M = M/Mn;\n"
	"  M = limit - toeFwd(limit-M, limit-0.001, snJ*uCc.z, sqrt(nJ*nJ+uCc.w));\n"
	"  M = toeFwd(M, limit, nJ*uCc2.x, snJ);\n"
	"  return vec3(tmJ, M*Mn, JMh.z);\n"
	"}\n"
	"float focusGain(float J, float athr){\n"
	"  float gain = uCc.x*uCc2.w;\n"
	"  if (J > athr){ float adj = log(max(uCc.x-athr,1e-6)/max(uCc.x-J,0.0001))/log(10.0);\n"
	"    gain *= adj*adj+1.0; }\n"
	"  return gain;\n"
	"}\n"
	"float solveJ(float J, float M, float fJ, float sg){\n"
	"  float Ms=M/sg, a=Ms/fJ;\n"
	"  if (J < fJ){ float b=1.0-Ms, c=-J; return -2.0*c/(b+sqrt(b*b-4.0*a*c)); }\n"
	"  float b=-(1.0+Ms+uCc.x*a), c=uCc.x*Ms+J;\n"
	"  return -2.0*c/(b-sqrt(b*b-4.0*a*c));\n"
	"}\n"
	"float vecSlope(float iJ, float fJ, float sg){\n"
	"  float d = (iJ<fJ)?iJ:(uCc.x-iJ);\n"
	"  return d*(iJ-fJ)/(fJ*sg);\n"
	"}\n"
	"float smin(float a, float b, float ref){\n"
	"  float s=0.12*ref; float hh=max(s-abs(a-b),0.0)/s;\n"
	"  return min(a,b) - hh*hh*hh*s/6.0;\n"
	"}\n"
	"float boundM(float iJ, float slope, float ig, float Jm, float Mm, float Jr){\n"
	"  return Jr*pow(iJ/Jr, ig)*Mm/(Jm-slope*Mm);\n"
	"}\n"
	"vec3 gamutCompress(vec3 JMh, vec4 lut){\n"
	"  if (JMh.x <= 0.0) return vec3(0.0,0.0,JMh.z);\n"
	"  if (JMh.y < 0.0 || JMh.x > uCc.x) return vec3(JMh.x,0.0,JMh.z);\n"
	"  vec2 cusp = vec2(lut.x, lut.y);\n"
	"  float blend = min(1.3 - cusp.x/uCc.x, 1.0);\n"
	"  float fJ = cusp.x + (uCc2.z-cusp.x)*blend;\n"
	"  float athr = cusp.x + (uCc.x-cusp.x)*0.3;\n"
	"  float sg = focusGain(JMh.x, athr);\n"
	"  float iJ = solveJ(JMh.x, JMh.y, fJ, sg);\n"
	"  float slope = vecSlope(iJ, fJ, sg);\n"
	"  float iJc = solveJ(cusp.x, cusp.y, fJ, sg);\n"
	"  float lower = boundM(iJ, slope, uGm.x, cusp.x, cusp.y, iJc);\n"
	"  float upper = boundM(uCc.x-iJ, -slope, lut.w, uCc.x-cusp.x, cusp.y, uCc.x-iJc);\n"
	"  float gb = smin(lower, upper, cusp.y);\n"
	"  if (gb <= 0.0) return vec3(JMh.x, 0.0, JMh.z);\n"
	"  float rb = boundM(iJ, slope, uCc.y, uCc.x, lut.z, uCc.x);\n"
	"  float ratio = gb/rb;\n"
	"  float prop = max(ratio, 0.75);\n"
	"  float thr = prop*gb;\n"
	"  float M = JMh.y;\n"
	"  if (!(M <= thr || prop >= 1.0)){\n"
	"    float mo=M-thr, go=gb-thr, ro=rb-thr;\n"
	"    float scale = ro/((ro/go)-1.0);\n"
	"    float nd = mo/scale;\n"
	"    M = thr + scale*nd/(1.0+nd);\n"
	"  }\n"
	"  return vec3(iJ + M*slope, M, JMh.z);\n"
	"}\n"
	"vec3 clampAP0toAP1(vec3 aces, float upper){\n"
	"  mat3 toAp1 = mat3( 1.4514393161, -0.0765537733,  0.0083161484,\n"
	"                    -0.2365107469,  1.1762296998, -0.0060324498,\n"
	"                    -0.2149285693, -0.0996759265,  0.9977163014);\n"
	"  mat3 toAp0 = mat3( 0.6954522414,  0.0447945634, -0.0055258826,\n"
	"                     0.1406786965,  0.8596711185,  0.0040252103,\n"
	"                     0.1638690622,  0.0955343182,  1.0015006723);\n"
	"  return toAp0 * clamp(toAp1 * aces, 0.0, upper);\n"
	"}\n"
	"vec3 aces2Transform(vec3 sceneRGB) {\n"
	/* paper white as scene exposure - see the note in aces2_arb.h */
	"  vec3 aces = clampAP0toAP1(sceneRGB * uGm.w, uGm.y);\n"
	"  vec3 JMh = rgbToJMh(aces, uInRgbToCam, uInConeToAab, uInScalars);\n"
	"  float lin = jToY(JMh.x, uInScalars)*0.01;\n"
	"  float tmJ = yToJ(tsFwd(lin), uInScalars);\n"
	"  vec4 lut = lutAt(JMh.z);\n"
	"  vec3 tm = chromaCompress(JMh, tmJ, lut);\n"
	"  vec3 cg = gamutCompress(tm, lutAt(tm.z));\n"
	"  return jmhToRgb(cg, uLimAabToCone, uLimCamToRgb, uLimScalars);\n"
	"}\n"
	"vec3 acesFitRRT(vec3 v) {\n"
	"  vec3 a = v * (v + 0.0245786) - 0.000090537;\n"
	"  vec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;\n"
	"  return a / b;\n"
	"}\n"
	"vec3 rolloffRGB(vec3 c) {\n"
	"  if (uParms.z > 22.5) {\n"                       /* ACES 2.0, complete */
	"    return aces2Transform(c);\n"
	"  }\n"
	"  if (uParms.z > 21.5) {\n"                       /* AgX */
	"    mat3 mi = mat3(0.842479062253094, 0.0784335999999992, 0.0792237451477643,\n"
	"                   0.0423282422610123, 0.878468636469772, 0.0791661274605434,\n"
	"                   0.0423756549057051, 0.0784336, 0.879142973793104);\n"
	"    mat3 mo = mat3(1.19687900512017, -0.0980208811401368, -0.0990297440797205,\n"
	"                   -0.0528968517574562, 1.15190312990417, -0.0989611768448433,\n"
	"                   -0.0529716355144438, -0.0980434501171241, 1.15107367264116);\n"
	"    vec3 v = mi * max(c, vec3(0.0));\n"
	"    v = clamp((log2(max(v, vec3(1e-10))) + 12.47393) / 16.500009, 0.0, 1.0);\n"
	"    vec3 v2 = v * v, v4 = v2 * v2;\n"
	"    v = 15.5 * v4 * v2 - 40.14 * v4 * v + 31.96 * v4\n"
	"      - 6.868 * v2 * v + 0.4298 * v2 + 0.1191 * v - 0.00232;\n"
	"    v = mo * v;\n"
	"    return pow(max(v, vec3(0.0)), vec3(2.2)) * 1.4491792;\n"
	"  }\n"
	"  if (uParms.z > 20.5) {\n"                       /* Khronos PBR Neutral */
	"    float sc = 0.76, des = 0.15;\n"
	"    float x = min(c.r, min(c.g, c.b));\n"
	"    float off = x < 0.08 ? x - 6.25 * x * x : 0.04;\n"
	"    vec3 v = c - off;\n"
	"    float peak = max(v.r, max(v.g, v.b));\n"
	"    if (peak < sc) return v * 1.1506276;\n"
	"    float d = 1.0 - sc;\n"
	"    float np = 1.0 - d * d / (peak + d - sc);\n"
	"    v *= np / peak;\n"
	"    float g = 1.0 - 1.0 / (des * (peak - np) + 1.0);\n"
	"    return mix(v, vec3(np), g) * 1.1506276;\n"
	"  }\n"
	"  if (uParms.z < 18.5) {\n"                        /* Filmic: log, cube, curve */
	/* 25 stops first - the space the cube was built in - then the
	   1/0.66 back to the 16.5 the curve expects.  Blue is sampled by
	   hand because the cube is stored as slices side by side. */
	"    vec3 t = clamp((log2(max(c, vec3(1e-10))) + 12.4739312) * 0.04, 0.0, 1.0);\n"
	"    vec3 d = t * 32.0;\n"
	"    float bz = floor(d.z), fz = d.z - bz;\n"
	"    float dx = min(d.x, 31.999);\n"
	"    vec2 uv = vec2((bz * 33.0 + dx + 0.5) / 1089.0, (d.y + 0.5) / 33.0);\n"
	"    vec3 s0 = texture2D(uFilmDesat, uv).rgb;\n"
	"    vec3 s1 = texture2D(uFilmDesat, uv + vec2(33.0 / 1089.0, 0.0)).rgb;\n"
	/* uFilm.x is the post-cube rescale - the range option acts here,
	   after the cube, because the cube must always see 25 stops */
	"    t = clamp(mix(s0, s1, fz) * uFilm.x, 0.0, 1.0);\n"
	"    vec3 o;\n"
	"    o.r = texture2D(uFilmLut, vec2(t.r, 0.5)).r;\n"
	"    o.g = texture2D(uFilmLut, vec2(t.g, 0.5)).r;\n"
	"    o.b = texture2D(uFilmLut, vec2(t.b, 0.5)).r;\n"
	"    return pow(max(o, vec3(0.0)), vec3(2.2)) * uFilm.z;\n"
	"  }\n"
	"  if (uParms.z > 19.5) {\n"                        /* ACES Fitted */
	"    mat3 mi = mat3(0.59719, 0.07600, 0.02840,\n"
	"                   0.35458, 0.90834, 0.13383,\n"
	"                   0.04823, 0.01566, 0.83777);\n"
	"    mat3 mo = mat3( 1.60475, -0.10208, -0.00327,\n"
	"                   -0.53108,  1.10813, -0.07276,\n"
	"                   -0.07367, -0.00605,  1.07602);\n"
	"    vec3 v = mo * acesFitRRT(mi * c);\n"
	"    return max(v, vec3(0.0)) * 1.6152077;\n"
	"  }\n"
	"  float l = dot(c, vec3(0.2126, 0.7152, 0.0722));\n"   /* Reinhard-Jodie */
	"  vec3 tv = c / (1.0 + c);\n"
	"  return mix(c / (1.0 + l), tv, tv) * 2.0;\n"
	"}\n"
	"float rolloff(float v) {\n"
	"  float H = uParms.y;\n"
	/*
	   Uchimura's GT curve, published defaults folded to constants:
	   a = 1, m = 0.22, l = 0.4, c = 1.33, b = 0, P = 1, which give
	   l0 = 0.312 and S0 = S1 = 0.532.  With a = 1 the linear segment
	   collapses to v itself.  Normalised by its value at 1.0 (0.827832)
	   like the other two, so paper white stays put; it saturates at
	   1.208x paper white and keeps mid grey at 0.216, closer to where
	   Reinhard leaves it than ACES or Hejl.
	*/
	/* Four more, each normalised by its own value at 1.0 so paper white
	   stays put, and each handed to the same shoulder above it.  Hable
	   and Lottes are linear in and out; Unreal bakes in a display gamma
	   and has it undone; Drago is used as published. */
	"  if (uParms.z > 6.5 && uParms.z < 7.5) {\n"
	"    float n = v / (v + 0.155) * 1.019;\n"
	"    return shoulder(v, pow(n, 2.2) * 1.3173380);\n"
	"  }\n"
	"  if (uParms.z > 5.5 && uParms.z < 6.5) {\n"
	"    float n = log(1.0 + max(v, 0.0)) / log(2.0 + 8.0 * pow(max(v, 0.0) / 8.0, 0.2344653));\n"
	"    return shoulder(v, n * (1.0 / 0.9542425) * 2.6616800);\n"
	"  }\n"
	"  if (uParms.z > 4.5 && uParms.z < 5.5) {\n"
	"    float p = pow(max(v, 0.0), 1.6);\n"
	"    float q = pow(max(v, 0.0), 1.5632);\n"
	"    return shoulder(v, (p / (q * 0.1674199 + 1.0730397)) * 1.2404596);\n"
	"  }\n"
	"  if (uParms.z > 3.5 && uParms.z < 4.5) {\n"
	"    float n = ((v * (0.15 * v + 0.05) + 0.004) / (v * (0.15 * v + 0.50) + 0.06)) - 0.0666667;\n"
	"    return shoulder(v, n * 4.5319149);\n"
	"  }\n"
	"  if (uParms.z > 16.5 && uParms.z < 17.5) {\n"      /* Reinhard-Devlin */
	"    float x = max(v, 0.0);\n"
	"    return shoulder(v, (x / (x + 0.3010864)) * 1.3010864);\n"
	"  }\n"
	"  if (uParms.z > 15.5 && uParms.z < 16.5) {\n"      /* Schlick */
	"    float x = max(v, 0.0);\n"
	"    return shoulder(v, 2.3 * x / (2.3 * x - x + 1.0));\n"
	"  }\n"
	"  if (uParms.z > 14.5 && uParms.z < 15.5) {\n"      /* Ward: linear */
	"    return shoulder(v, max(v, 0.0));\n"
	"  }\n"
	"  if (uParms.z > 13.5 && uParms.z < 14.5) {\n"      /* Tumblin-Rushmeier */
	"    return shoulder(v, pow(max(v, 0.0), 0.6075));\n"
	"  }\n"
	"  if (uParms.z > 12.5 && uParms.z < 13.5) {\n"      /* ACES 2.0 tone scale */
	"    float x = max(v, 0.0);\n"
	"    float f = 1.0471038 * pow(x / (x + 0.9198583), 1.15);\n"
	"    return shoulder(v, (f * f / (f + 0.04)) * 2.1854781);\n"
	"  }\n"
	"  if (uParms.z > 11.5 && uParms.z < 12.5) {\n"      /* Hable 2017 piecewise */
	"    float x = max(v, 0.0);\n"
	"    float f;\n"
	"    if (x < 0.25) f = 1.1313708 * pow(x, 1.25);\n"
	"    else if (x < 0.70) f = 0.20 + (x - 0.25);\n"
	"    else f = 0.65 + 0.35 * (x - 0.70) / ((x - 0.70) + 0.35);\n"
	"    return shoulder(v, f * 1.2322275);\n"
	"  }\n"
	"  if (uParms.z > 10.5 && uParms.z < 11.5) {\n"      /* Exponential */
	"    return shoulder(v, (1.0 - exp(-max(v, 0.0))) * 1.5819767);\n"
	"  }\n"
	"  if (uParms.z > 9.5 && uParms.z < 10.5) {\n"       /* Reinhard extended */
	"    float x = max(v, 0.0);\n"
	"    return shoulder(v, (x * (1.0 + x / 16.0) / (1.0 + x)) * 1.8823529);\n"
	"  }\n"
	"  if (uParms.z > 8.5 && uParms.z < 9.5) {\n"        /* Reinhard plain */
	"    float x = max(v, 0.0);\n"
	"    return shoulder(v, (x / (1.0 + x)) * 2.0);\n"
	"  }\n"
	"  if (uParms.z > 7.5 && uParms.z < 8.5) {\n"
	"    float x = max(v, 0.0);\n"
	"    float va = 1.425 * x + 0.05;\n"
	"    float f = ((x * va + 0.004) / ((x * va + 0.055) + 0.0491)) - 0.0821;\n"
	"    return shoulder(v, pow(max(f, 0.0), 2.2) * 1.4132626);\n"
	"  }\n"
	"  if (uParms.z > 2.5) {\n"
	"    float t = clamp(v / uGt.x, 0.0, 1.0);\n"
	"    float w0 = 1.0 - (t * t * (3.0 - 2.0 * t));\n"
	"    float w2 = step(uGt.y, v);\n"
	"    float w1 = 1.0 - w0 - w2;\n"
	"    float T = uGt.x * pow(max(v, 0.0) / uGt.x, 1.33);\n"
	"    float S = 1.0 - uGt.z * exp(-uGt.w * (v - uGt.y));\n"
	"    return (T * w0 + v * w1 + S * w2) * uAces.z;\n"
	"  }\n"
	"  if (uParms.z > 1.5) {\n"
	"    float x = max(v - 0.004, 0.0);\n"
	"    float n = (x * (6.2 * x + 0.5)) / (x * (6.2 * x + 1.7) + 0.06);\n"
	"    return shoulder(v, pow(n, 2.2) * 1.4629683);\n"
	"  }\n"
	"  if (uParms.z > 0.5) {\n"
	"    float n = v * (2.51 * v + 0.03) / (v * (2.43 * v + 0.59) + 0.14);\n"
	"    return shoulder(v, n * 1.2440945);\n"
	"  }\n"
	"  float K = uParms.w;\n"
	"  if (v <= K) return v;\n"
	"  float e = v - K, A = H - K;\n"
	"  return K + e * A / (e + A);\n"
	"}\n"
	/*
	   HDR expansion.

	   The scene arrives in the 0..1 range the game renders into, so
	   without this the headroom above paper white only ever carries
	   bloom and whatever the FP16 path accumulated past 1.0 - the
	   ordinary bright pixels of the image sit at paper white and stop.
	   Expansion pushes the top end of that range up into the headroom so
	   highlights read as brighter than white rather than as white.

	   Below the knee nothing moves: those are the diffuse mid-tones that
	   should stay exactly where the game put them, and lifting them is
	   what makes naive inverse tonemapping look washed out. Above it, a
	   quadratic carries knee..1 onto knee..E:

	     t   = (v - K) / (1 - K)
	     v'  = K + (1 - K) * t + (E - 1) * t^2

	   The linear term is chosen so the slope is continuous at the knee -
	   no visible crease where expansion starts - and the quadratic term
	   is exactly what lands v = 1 on E. At E = 1 the quadratic term
	   vanishes and the whole thing is the identity, which is why "None"
	   and an SDR display both come out bit-identical to the old path.

	   Mode 1 runs that per channel. It is the straightforward reading of
	   "inverse tonemap", and it does to colour what per-channel clipping
	   does in reverse: channels expand by different factors, so an
	   already-saturated highlight gets more saturated and its hue drifts
	   toward whichever channel was largest.

	   Mode 2 runs the same curve once, on the pixel's peak channel, and
	   scales all three channels by the resulting ratio. A uniform scale
	   leaves chromaticity untouched by construction, so the pixel gets
	   brighter along its own colour and only the amount of light
	   changes, which is what expansion should mean.

	   Driven by the peak channel rather than by luminance, deliberately.
	   Luminance is the textbook choice, but it makes the mode fire on
	   different pixels than mode 1 does: a saturated highlight like
	   (0.95, 0.55, 0.20) has a peak of 0.95, well over the knee, and a
	   luminance of 0.61, well under it - so a luminance-driven version
	   returns it untouched while mode 1 expands it hard. Coloured lights
	   and fire are exactly the content this option is for, and having
	   the hue-preserving setting quietly skip them would read as the
	   option not working. Peak-driven, the two modes reach the same
	   pixels and differ only in whether the channels move together.
	*/
	/* t is clamped to 1, and anything above 1.0 keeps its distance
	 * above it.  The quadratic is only defined as an expansion of the
	 * knee..1 range; extended past 1 it grows as the square, so a scene
	 * value of 2.0 - ordinary on the unbounded FP16 path, where
	 * translucent passes accumulate past white on purpose - would come
	 * out at 77.0 instead of 5.0, and 4.0 at 511.0.  Clamping keeps the
	 * curve on the domain it was derived for and leaves already-HDR
	 * content alone: it arrives above paper white and stays where it
	 * was, shifted by the expansion applied at 1.0. */
	"vec3 expandCurve(vec3 v, float E, float K) {\n"
	"  vec3 t = clamp((v - K) / max(1.0 - K, 1e-4), 0.0, 1.0);\n"
	"  vec3 hi = K + (1.0 - K) * t + (E - 1.0) * t * t + max(v - 1.0, 0.0);\n"
	"  return mix(v, hi, step(K, v));\n"
	"}\n"
	"vec3 expand(vec3 c) {\n"
	"  float E = uParms.y;\n"
	"  if (uExpand.x < 0.5 || E <= 1.0001) return c;\n"
	"  float K = uExpand.y;\n"
	"  if (uExpand.x < 1.5) return expandCurve(c, E, K);\n"
	"  float p = max(c.r, max(c.g, c.b));\n"
	"  if (p <= 1e-5) return c;\n"
	"  return c * (expandCurve(vec3(p), E, K).x / p);\n"
	"}\n"
	"float ign(vec2 p) {\n"
	"  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));\n"
	"}\n"
	"float pq(float y) {\n"
	"  float p = pow(max(y, 0.0), 0.1593017578125);\n"
	"  return pow((0.8359375 + 18.8515625 * p) / (1.0 + 18.6875 * p), 78.84375);\n"
	"}\n"
	"void main() {\n"
	/* transverse chromatic aberration - see the note in the ARB
	   composite; uCa is zero unless the option is on, and at zero all
	   three fetches land on the same texel */
	"  vec2 caD = vUV - 0.5;\n"
	"  float caR = dot(caD, caD) * uCa;\n"
	/* uSsaa holds the half-texel offsets when supersampling, zero
	   otherwise.  The centre value is the Karis average of the 2x2 -
	   each tap weighted 1/(1+maxRGB) so one hot sample cannot dominate
	   the mean, which is the whole difference between supersampling
	   that resolves HDR edges and supersampling that does not.  When
	   CA is off, red and blue come from the resolved base rather than
	   single centre taps, which would undo the resolve on two of the
	   three channels. */
	"  vec3 base;\n"
	"  if (uSsaa.x > 0.0) {\n"
	/* uSsaa.y sign selects the resolve: negative means the Filmic Log
	   curve is active and the resolve is the geometric mean - the
	   curve-matched average - otherwise the Karis proxy.  Same
	   half-texel magnitude either way. */
	"    vec2 ssOff = uSsaa.xy;\n"
	"    vec3 acc = vec3(0.0); float wsum = 0.0;\n"
	"    for (int ky = -1; ky <= 1; ky += 2) {\n"
	"      for (int kx = -1; kx <= 1; kx += 2) {\n"
	"        vec3 c = texture2D(uScene, vUV + vec2(float(kx), float(ky)) * ssOff).rgb;\n"
	"        if (uSsaa.z > 2.5) {\n"
	"          float pk = max(c.r, max(c.g, c.b));\n"
	"          float w = min(1.0, uGt.z * uGt.w * exp2(-1.442695 * uGt.w * max(pk - uGt.y, 0.0)));\n"
	"          w = (pk >= uGt.y) ? w : 1.0;\n"
	"          acc += c * w; wsum += w;\n"
	"        } else if (uSsaa.z > 1.5) {\n"
	"          float pk = max(c.r, max(c.g, c.b));\n"
	"          float w = 0.24 / max(pk - 0.52, 0.24); w *= w;\n"
	"          acc += c * w; wsum += w;\n"
	"        } else if (uSsaa.z > 0.5) {\n"
	"          acc += log2(c + 0.0001);\n"
	"        } else {\n"
	"          float w = 1.0 / (1.0 + max(c.r, max(c.g, c.b)));\n"
	"          acc += c * w; wsum += w;\n"
	"        }\n"
	"      }\n"
	"    }\n"
	"    base = (uSsaa.z > 0.5 && uSsaa.z < 1.5)\n"
	"        ? max(exp2(acc * 0.25) - 0.0001, vec3(0.0))\n"
	"        : acc / wsum;\n"
	"  } else {\n"
	"    base = texture2D(uScene, vUV).rgb;\n"
	"  }\n"
	"  vec3 scn = base;\n"
	"  if (caR != 0.0) {\n"
	"    scn.r = texture2D(uScene, vUV - caD * caR).r;\n"
	"    scn.b = texture2D(uScene, vUV + caD * caR).b;\n"
	"  }\n"
	"  vec3 lin = srgbToLinear(scn * uEncScale);\n"
	/* bloom joins in LINEAR, BEFORE the roll-off: bloomed highlights
	   ride the same curve into the paper-white..peak headroom, which
	   is the part SDR output cannot express at all */
	/* The second band is fetched only when it is weighted. Convolution
	   bloom puts everything in one accumulated pyramid and sets
	   uBandW.y to zero, but the fetch still executed - a full-res
	   bilinear sample per pixel, 8.3M of them a frame at 4K, whose
	   result was multiplied by zero. uBandW is a uniform, so this
	   branch is uniform across the whole draw: every lane agrees, no
	   divergence, and the compiler can hoist it.

	   Bit-exact in both modes, and the shape matters. Accumulating into
	   a local and multiplying once at the end preserves the original
	   uBloomAmt * (w0*a + w1*b) association - folding uBloomAmt into
	   each term instead would have rounded differently and changed the
	   two-band path. With w1 == 0 the skipped term was w*b for finite
	   b, and adding +0.0 to a finite value is exact. */
	"  vec3 bl = uBandW.x * texture2D(uBloomT, vUV).rgb;\n"
	"  if (uBandW.y > 0.0)\n"
	"    bl += uBandW.y * texture2D(uBloomW, vUV).rgb;\n"
	/* tinted, for halation - uHal is 1,1,1 unless the option is on */
	"  lin += (uBloomAmt * uHal) * bl;\n"
	/* SDR-range content expanded into the display's headroom before the
	   roll-off sees it - see the expand() comment. */
	"  lin = expand(lin);\n"
	/* Modes 9 and up look at the whole colour, so they run once rather
	   than once per channel. */
	"  float hlP = max(lin.r, max(lin.g, lin.b));\n"
	"  if (uParms.z > 17.5) lin = rolloffRGB(lin);\n"
	"  else lin = vec3(rolloff(lin.r), rolloff(lin.g), rolloff(lin.b));\n"
	/* hue preservation for the curves that have none of their own */
	"  if (uHlDesat > 0.5) {\n"
	"    float hlq = max(lin.r, max(lin.g, lin.b));\n"
	"    float hlg = 1.0 - 1.0 / (0.15 * max(hlP - hlq, 0.0) + 1.0);\n"
	"    lin = mix(lin, vec3(hlq), hlg);\n"
	"  }\n"
	"  lin = uGamut * lin;\n"
	"  if (uOutEnc.x > 1.5) { gl_FragColor = vec4(lin * uParms.x, 1.0); return; }\n"
	"  vec3 y = clamp(lin * uParms.x, 0.0, 1.0);\n"
	/* SDR tone-mapped ends in gamma 1/2.4 instead of PQ */
	"  vec3 e = (uOutEnc.x > 0.5)\n"
	"      ? vec3(pq(y.r), pq(y.g), pq(y.b))\n"
	"      : pow(y, vec3(1.0 / 2.4));\n"
	/* +-0.5 LSB (10-bit) dither against PQ-remap banding.

	   Interleaved gradient noise rather than the usual sin() hash: sin()
	   hashes degenerate into visible structure once the argument gets
	   large, and dot(gl_FragCoord, vec2(12.9898, 78.233)) reaches ~1e5 at
	   1080p and ~2e5 at 4K, which is exactly where fp32 argument
	   reduction starts costing significant bits. IGN is also better
	   distributed and cheaper.

	   Per channel, not one scalar for all three: a single shared offset
	   dithers luminance only and leaves chroma contours - the thing PQ
	   banding in near-neutral darks actually looks like - untouched.

	   uFrame rotates the pattern so it dissolves into motion instead of
	   sitting on top of it as a fixed grain. */
	/* Decorrelate the three channels, and the frames, by rotating the
	   noise VALUE rather than translating the field.

	   Offsetting gl_FragCoord instead - which is what this did - makes
	   frame f the base field sampled at p + (f, f). That is a rigid
	   translation by construction, so the grain slid diagonally across
	   the screen at one pixel per frame. Coherent motion is far easier
	   to see than shimmer, so as a temporal dither it was worse than
	   leaving the pattern static.

	   fract(n + k*phi) keeps every pixel where it is and rotates its
	   value instead. k = 3*frame + channel makes each (channel, frame)
	   pair distinct, and successive k land on a low-discrepancy
	   sequence, so the offsets stay well spread. A constant offset
	   under fract is a bijection on [0,1), so the marginal
	   distribution is exact and the blue-noise spectrum is preserved:
	   measured 0.042% low-frequency power for every channel and frame,
	   against the base field's 0.042% and white noise's 1.56%.

	   Chroma contour energy on a near-neutral dark ramp, low-frequency
	   fraction of the R-G quantization error: 4.72% undithered, 0.260%
	   with one scalar shared across channels, 0.112% with the
	   translated fields, 0.099% here. Also one ign() call rather than
	   three. */
	"  float n = ign(gl_FragCoord.xy);\n"
	"  float k = uFrame * 3.0;\n"
	"  vec3 d = vec3(fract(n + (k + 0.0) * 0.6180339887),\n"
	"                fract(n + (k + 1.0) * 0.6180339887),\n"
	"                fract(n + (k + 2.0) * 0.6180339887)) - 0.5;\n"
	"  gl_FragColor = vec4(clamp(e + d * uOutEnc.y, 0.0, 1.0), 1.0);\n"
	"}\n";
#endif /* HAVE_OPENGLES */

/*
   Bright pass: linearize, threshold with a normalized soft knee, and
   Reinhard-compress the extraction ( b / (1 + luma) ) - the firefly
   fix: a sub-pixel specular spike is energy-limited BEFORE it is
   blurred across the neighborhood, so bloom cannot flicker with it
   frame to frame. The scene is SDR-clamped at 1.0 by construction,
   so the threshold sits below white (0.62 linear): saturated lamps,
   plasma, and the engine's own additive glare quads extract; lit
   walls do not.
*/
#ifdef LR_ARB_PASSES
/* The first-mip downsample with the Karis weight on every tap: the
 * same 13-tap footprint and the same group weights, but each tap is
 * additionally weighted 1/(1+maxRGB) and the sum renormalised.  A
 * subpixel firefly entering the bloom chain through a linear 13-tap
 * flickers the whole pyramid as it drifts across tap weights; the
 * tone weighting is the same mechanism the supersample resolve uses,
 * applied at the one averaging site that still let hot samples
 * dominate.  Only the first level uses this - deeper mips are already
 * band-limited and reweighting them would bias energy twice. */
static const char *hdr_arb_down_karis_fs_src =
	"!!ARBfp1.0\n"
	"OPTION ARB_precision_hint_nicest;\n"
	"PARAM texel = program.env[0];\n"
	"TEMP uv, t, ring, mid, o;\n"
	"MOV o, 0.0;\n"
	"MOV mid.x, 0.0;\n"
	"TEX t, fragment.texcoord[0], texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.12500;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, { -2.0,  2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.03125;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, {  2.0,  2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.03125;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, { -2.0, -2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.03125;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, {  2.0, -2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.03125;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, {  0.0,  2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.06250;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, { -2.0,  0.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.06250;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, {  2.0,  0.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.06250;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, {  0.0, -2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.06250;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, { -1.0,  1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.12500;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, {  1.0,  1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.12500;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, { -1.0, -1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.12500;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"MAD uv, texel, {  1.0, -1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAX ring.x, t.x, t.y; MAX ring.x, ring.x, t.z;\n"
	"ADD ring.x, ring.x, 1.0; RCP ring.x, ring.x;\n"
	"MUL ring.x, ring.x, 0.12500;\n"
	"MAD o, t, ring.x, o; ADD mid.x, mid.x, ring.x;\n"
	"RCP mid.x, mid.x;\n"
	"MUL o, o, mid.x;\n"
	"MOV o.w, 1.0;\n"
	"MOV result.color, o;\n"
	"END\n";

/*
   ARB versions of the bloom pyramid's downsample and upsample passes.

   Same taps and the same weights as the GLSL above, written as ARB
   assembly so a desktop build running the ARB2 renderer has no GLSL in
   this part of the chain.  program.env[0].xy carries what uTexel did;
   for the upsample, env[0].zw carries the radius-scaled offset so the
   multiply is not repeated per tap.

   These are the two simplest passes in the chain and go first
   deliberately: they exercise the loader, the env-parameter path and
   the state discipline around ARB programs with the least that can go
   wrong, before the bright pass and the composite follow.
*/
static const char *hdr_arb_vp_src =
	"!!ARBvp1.0\n"
	"PARAM half = { 0.5, 0.5, 0.0, 0.0 };\n"
	"MOV result.position, vertex.attrib[0];\n"
	"MAD result.texcoord[0], vertex.attrib[0], half, half;\n"
	"END\n";

static const char *hdr_arb_down_fs_src =
	"!!ARBfp1.0\n"
	"OPTION ARB_precision_hint_nicest;\n"
	"PARAM texel = program.env[0];\n"
	/* 16 temporaries is the ARB minimum, and the first version of this
	   program used exactly that.  Summing each weight group as its taps
	   are fetched needs six. */
	"TEMP uv, t, e, ring, mid, o;\n"
	/* centre tap, weight 0.125 */
	"TEX e, fragment.texcoord[0], texture[0], 2D;\n"
	"MUL o, e, 0.125;\n"
	/* outer ring corners, weight 0.03125 */
	"MAD uv, texel, { -2.0,  2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX ring, uv, texture[0], 2D;\n"
	"MAD uv, texel, {  2.0,  2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD ring, ring, t;\n"
	"MAD uv, texel, { -2.0, -2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD ring, ring, t;\n"
	"MAD uv, texel, {  2.0, -2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD ring, ring, t;\n"
	"MAD o, ring, 0.03125, o;\n"
	/* outer ring edges, weight 0.0625 */
	"MAD uv, texel, {  0.0,  2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX ring, uv, texture[0], 2D;\n"
	"MAD uv, texel, { -2.0,  0.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD ring, ring, t;\n"
	"MAD uv, texel, {  2.0,  0.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD ring, ring, t;\n"
	"MAD uv, texel, {  0.0, -2.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD ring, ring, t;\n"
	"MAD o, ring, 0.0625, o;\n"
	/* inner quad, weight 0.125 */
	"MAD uv, texel, { -1.0,  1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX mid, uv, texture[0], 2D;\n"
	"MAD uv, texel, {  1.0,  1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD mid, mid, t;\n"
	"MAD uv, texel, { -1.0, -1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD mid, mid, t;\n"
	"MAD uv, texel, {  1.0, -1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD mid, mid, t;\n"
	"MAD o, mid, 0.125, o;\n"
	"MOV o.w, 1.0;\n"
	"MOV result.color, o;\n"
	"END\n";

static const char *hdr_arb_up_fs_src =
	"!!ARBfp1.0\n"
	"OPTION ARB_precision_hint_nicest;\n"
	/* env[0].xy = texel * radius, precomputed on the CPU */
	"PARAM o = program.env[0];\n"
	"TEMP uv, t, s;\n"
	"MAD uv, o, { -1.0, -1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX s, uv, texture[0], 2D;\n"
	"MAD uv, o, {  0.0, -1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAD s, t, 2.0, s;\n"
	"MAD uv, o, {  1.0, -1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD s, s, t;\n"
	"MAD uv, o, { -1.0,  0.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAD s, t, 2.0, s;\n"
	"TEX t, fragment.texcoord[0], texture[0], 2D;\n"
	"MAD s, t, 4.0, s;\n"
	"MAD uv, o, {  1.0,  0.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAD s, t, 2.0, s;\n"
	"MAD uv, o, { -1.0,  1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD s, s, t;\n"
	"MAD uv, o, {  0.0,  1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAD s, t, 2.0, s;\n"
	"MAD uv, o, {  1.0,  1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD s, s, t;\n"
	"MUL s, s, 0.0625;\n"
	"MOV s.w, 1.0;\n"
	"MOV result.color, s;\n"
	"END\n";

/*
   ARB composite.

   Statement for statement the same chain as hdr_fs_src: linearize,
   add bloom, expand, roll off, gamut, PQ encode, dither.  Two things
   are shaped differently because ARB is not GLSL.

   No branches.  rolloff() and expand() both select between forms with
   CMP, which means every form is evaluated and the unused one thrown
   away.  That is fine for the arithmetic but not for division: the
   guards that keep the unused branch's RCP away from zero have to be
   real, not just correct-when-taken.  Every RCP below is preceded by
   the MAX that bounds its argument.

   The reciprocals that are pass constants are computed on the CPU and
   arrive in env: 1/(1-expandKnee) and the PQ and dither scales.  The
   per-pixel ones - the ACES and Reinhard denominators and the PQ
   denominator - are per channel and stay here, three RCPs each,
   because ARB's RCP is scalar.

   env[0] = uParms   (paperWhite/10000, H, acesFlag, reinhardKnee)
   env[1] = uExpand  (mode, knee, 1/max(1-knee,1e-4), 0)
   env[2] =          (encScale, bloomAmt, bandW.x, bandW.y)
   env[3] =          (frame*3, golden ratio, 1/1023, 0)
   env[4..6] = gamut matrix rows
   texture[0] scene, texture[1] bloom band 0, texture[2] bloom band 1
*/
/* The supersampled centre fetch, spliced over the stock single tap at
 * program build when doom_hdr_ssaa is on - the same exact-line
 * replacement the spectral mix uses on interaction.vfp.  Four taps at
 * the 2x2 texel centres, each weighted 1/(1+maxRGB) before the average
 * and unweighted after: the Karis average.  A linear average lets one
 * hot sample dominate and the edge stays roped; weighting in a
 * tonemapped domain is what makes supersampling actually resolve HDR
 * edges.  env[10].xy holds the half-texel offsets; at zero all four
 * taps sit on the same point and the result is the driver's own box
 * filter, which is the linear control the harness measures against.
 *
 * No new temporaries - the composite is at the native limit of 16 -
 * so e, m, u and a are reused; all are dead until after this point,
 * and v belongs to chromatic aberration and is not touched. */
/* The Khronos PBR Neutral resolve: each sample weighted by the
 * curve's own derivative in its max channel, w = (d / max(peak -
 * 0.52, d))^2 with d = 0.24 - which is 1 everywhere below the 0.76
 * knee, so in the linear zone the resolve is the exact box average
 * with none of the Karis dark bias, and above it the weighting
 * matches Neutral's actual compression rate rather than Reinhard's
 * shape.  Measured standalone: a field entirely below the knee
 * resolves to the box exactly (byte 64) where Karis reads 53, and
 * the firefly field lands at 0.0127 against the closed form 0.0127.
 * Same dead temps as the other fetches. */
static const char hdr_neutral_fetch[] =
	"MOV e, 0.0;\n"
	"MOV m.x, 0.0;\n"
	"ADD t.xy, fragment.texcoord[0], -program.env[35];\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"SUB a.x, a.x, 0.52; MAX a.x, a.x, 0.24;\n"
	"RCP a.x, a.x; MUL a.x, a.x, 0.24; MUL a.x, a.x, a.x;\n"
	"MAD e, u, a.x, e; ADD m.x, m.x, a.x;\n"
	"MOV t.x, fragment.texcoord[0].x; ADD t.x, t.x, program.env[35].x;\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"SUB a.x, a.x, 0.52; MAX a.x, a.x, 0.24;\n"
	"RCP a.x, a.x; MUL a.x, a.x, 0.24; MUL a.x, a.x, a.x;\n"
	"MAD e, u, a.x, e; ADD m.x, m.x, a.x;\n"
	"ADD t.xy, fragment.texcoord[0], program.env[35];\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"SUB a.x, a.x, 0.52; MAX a.x, a.x, 0.24;\n"
	"RCP a.x, a.x; MUL a.x, a.x, 0.24; MUL a.x, a.x, a.x;\n"
	"MAD e, u, a.x, e; ADD m.x, m.x, a.x;\n"
	"MOV t.x, fragment.texcoord[0].x; ADD t.x, t.x, -program.env[35].x;\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"SUB a.x, a.x, 0.52; MAX a.x, a.x, 0.24;\n"
	"RCP a.x, a.x; MUL a.x, a.x, 0.24; MUL a.x, a.x, a.x;\n"
	"MAD e, u, a.x, e; ADD m.x, m.x, a.x;\n"
	"RCP m.x, m.x;\n"
	"MUL s, e, m.x;\n"
	"MOV s.a, 1.0;\n";

/* The GT/Uchimura resolve: weights from the curve derivative,
 * reading the same env[8] the curve reads - (m, S0, 1-S1, C2),
 * solved on the CPU per frame - so the resolve adapts with the
 * curve.  Below the S0 knee the weight is exactly one, because
 * GT's linear span makes the resolve the plain box average there,
 * the same zero-bias property as the Neutral resolve; the toe
 * region shares the weight of one, an approximation confined to
 * near-black and stated as one.  Above the knee the weight is the
 * shoulder's own derivative, (1-S1) C2 e^(-C2(p-S0)), clamped to
 * one and mask-selected so the knee has no discontinuity from
 * below.  Same dead temps as the other fetches. */
static const char hdr_gt_fetch[] =
	"MOV e, 0.0;\n"
	"MOV m.x, 0.0;\n"
	"ADD t.xy, fragment.texcoord[0], -program.env[35];\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"SUB a.y, a.x, program.env[8].y;\n"
	"MAX a.y, a.y, 0.0;\n"
	"MUL a.y, a.y, program.env[8].w;\n"
	"MUL a.y, a.y, -1.4426950;\n"
	"EX2 a.y, a.y;\n"
	"MUL a.y, a.y, program.env[8].z;\n"
	"MUL a.y, a.y, program.env[8].w;\n"
	"MIN a.y, a.y, 1.0;\n"
	"SGE a.z, a.x, program.env[8].y;\n"
	"SUB a.y, a.y, 1.0;\n"
	"MAD a.y, a.z, a.y, 1.0;\n"
	"MAD e, u, a.y, e; ADD m.x, m.x, a.y;\n"
	"MOV t.x, fragment.texcoord[0].x; ADD t.x, t.x, program.env[35].x;\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"SUB a.y, a.x, program.env[8].y;\n"
	"MAX a.y, a.y, 0.0;\n"
	"MUL a.y, a.y, program.env[8].w;\n"
	"MUL a.y, a.y, -1.4426950;\n"
	"EX2 a.y, a.y;\n"
	"MUL a.y, a.y, program.env[8].z;\n"
	"MUL a.y, a.y, program.env[8].w;\n"
	"MIN a.y, a.y, 1.0;\n"
	"SGE a.z, a.x, program.env[8].y;\n"
	"SUB a.y, a.y, 1.0;\n"
	"MAD a.y, a.z, a.y, 1.0;\n"
	"MAD e, u, a.y, e; ADD m.x, m.x, a.y;\n"
	"ADD t.xy, fragment.texcoord[0], program.env[35];\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"SUB a.y, a.x, program.env[8].y;\n"
	"MAX a.y, a.y, 0.0;\n"
	"MUL a.y, a.y, program.env[8].w;\n"
	"MUL a.y, a.y, -1.4426950;\n"
	"EX2 a.y, a.y;\n"
	"MUL a.y, a.y, program.env[8].z;\n"
	"MUL a.y, a.y, program.env[8].w;\n"
	"MIN a.y, a.y, 1.0;\n"
	"SGE a.z, a.x, program.env[8].y;\n"
	"SUB a.y, a.y, 1.0;\n"
	"MAD a.y, a.z, a.y, 1.0;\n"
	"MAD e, u, a.y, e; ADD m.x, m.x, a.y;\n"
	"MOV t.x, fragment.texcoord[0].x; ADD t.x, t.x, -program.env[35].x;\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"SUB a.y, a.x, program.env[8].y;\n"
	"MAX a.y, a.y, 0.0;\n"
	"MUL a.y, a.y, program.env[8].w;\n"
	"MUL a.y, a.y, -1.4426950;\n"
	"EX2 a.y, a.y;\n"
	"MUL a.y, a.y, program.env[8].z;\n"
	"MUL a.y, a.y, program.env[8].w;\n"
	"MIN a.y, a.y, 1.0;\n"
	"SGE a.z, a.x, program.env[8].y;\n"
	"SUB a.y, a.y, 1.0;\n"
	"MAD a.y, a.z, a.y, 1.0;\n"
	"MAD e, u, a.y, e; ADD m.x, m.x, a.y;\n"
	"RCP m.x, m.x;\n"
	"MUL s, e, m.x;\n"
	"MOV s.a, 1.0;\n";

/* The Filmic Log resolve: geometric mean of the 2x2 - average the
 * logs, exponentiate.  Film response averages in log exposure, so for
 * the log curve this is the curve-matched resolve rather than the
 * Karis proxy, and it is harder on fireflies by construction: the
 * standalone measurement puts the 8.0-per-2x2 field at 0.053 against
 * Karis 0.298 and linear 2.0075, matching (8 * 0.01^3)^(1/4) exactly.
 * kSsEps guards log(0) and is subtracted back, so a uniform field is a
 * fixed point and pure black survives - both executed as invariants
 * before this was wired.  Same dead temps as the Karis fetch. */
static const char hdr_geomean_fetch[] =
	"PARAM kSsEps = { 0.0001, 0.0001, 0.0001, 1.0 };\n"
	"MOV e, 0.0;\n"
	"ADD t.xy, fragment.texcoord[0], -program.env[35];\n"
	"TEX u, t, texture[0], 2D;\n"
	"ADD u.xyz, u, kSsEps; LG2 u.x, u.x; LG2 u.y, u.y; LG2 u.z, u.z;\n"
	"MAD e.xyz, u, 0.25, e;\n"
	"MOV t.x, fragment.texcoord[0].x; ADD t.x, t.x, program.env[35].x;\n"
	"TEX u, t, texture[0], 2D;\n"
	"ADD u.xyz, u, kSsEps; LG2 u.x, u.x; LG2 u.y, u.y; LG2 u.z, u.z;\n"
	"MAD e.xyz, u, 0.25, e;\n"
	"ADD t.xy, fragment.texcoord[0], program.env[35];\n"
	"TEX u, t, texture[0], 2D;\n"
	"ADD u.xyz, u, kSsEps; LG2 u.x, u.x; LG2 u.y, u.y; LG2 u.z, u.z;\n"
	"MAD e.xyz, u, 0.25, e;\n"
	"MOV t.x, fragment.texcoord[0].x; ADD t.x, t.x, -program.env[35].x;\n"
	"TEX u, t, texture[0], 2D;\n"
	"ADD u.xyz, u, kSsEps; LG2 u.x, u.x; LG2 u.y, u.y; LG2 u.z, u.z;\n"
	"MAD e.xyz, u, 0.25, e;\n"
	"EX2 s.x, e.x; EX2 s.y, e.y; EX2 s.z, e.z;\n"
	"ADD s.xyz, s, -kSsEps;\n"
	"MOV s.a, kSsEps.a;\n"
	"MAX s, s, 0.0;\n";

static const char hdr_karis_fetch[] =
	"MOV e, 0.0;\n"
	"MOV m.x, 0.0;\n"
	"ADD t.xy, fragment.texcoord[0], -program.env[35];\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"ADD a.x, a.x, 1.0; RCP a.x, a.x;\n"
	"MAD e, u, a.x, e; ADD m.x, m.x, a.x;\n"
	"MOV t.x, fragment.texcoord[0].x; ADD t.x, t.x, program.env[35].x;\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"ADD a.x, a.x, 1.0; RCP a.x, a.x;\n"
	"MAD e, u, a.x, e; ADD m.x, m.x, a.x;\n"
	"ADD t.xy, fragment.texcoord[0], program.env[35];\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"ADD a.x, a.x, 1.0; RCP a.x, a.x;\n"
	"MAD e, u, a.x, e; ADD m.x, m.x, a.x;\n"
	"MOV t.x, fragment.texcoord[0].x; ADD t.x, t.x, -program.env[35].x;\n"
	"TEX u, t, texture[0], 2D;\n"
	"MAX a.x, u.x, u.y; MAX a.x, a.x, u.z;\n"
	"ADD a.x, a.x, 1.0; RCP a.x, a.x;\n"
	"MAD e, u, a.x, e; ADD m.x, m.x, a.x;\n"
	"RCP m.x, m.x;\n"
	"MUL s, e, m.x;\n";

#define HDR_ARB_COMPOSITE_BODY \
	/* POW takes scalar operands and a scalar operand needs an explicit
	   component selector, which a bare literal cannot carry - the
	   exponents have to arrive as PARAMs and be selected.  Getting this
	   wrong is a parse error, not a silent one: "expected '.'". */ \
	"PARAM kSrgb = { 2.4, 2.4, 2.4, 2.4 };\n" \
	"PARAM kPqA = { 0.1593017578125, 0.1593017578125, 0.1593017578125, 0.1593017578125 };\n" \
	"PARAM kPqB = { 78.84375, 78.84375, 78.84375, 78.84375 };\n" \
	"PARAM kHejlG = { 2.2, 2.2, 2.2, 2.2 };\n" \
	"PARAM kGtC = { 1.33, 1.33, 1.33, 1.33 };\n" \
	"PARAM kGamma22 = { 2.2, 2.2, 2.2, 2.2 };\n" \
	"PARAM kFilm = { 0.04, 32.0, 31.999, 33.0 };\n" \
	"PARAM kFilm2 = { 0.000918274, 0.0303030, 0.0303030, 1.5151515 };\n" \
	"PARAM kLuma = { 0.2126, 0.7152, 0.0722, 0.0 };\n" \
	"PARAM kHableB = { 1.25, 1.25, 1.25, 1.25 };\n" \
	"PARAM kAces2G = { 1.15, 1.15, 1.15, 1.15 };\n" \
	"PARAM kTumblin = { 0.6075, 0.6075, 0.6075, 0.6075 };\n" \
	"PARAM kAcesIn0 = { 0.59719, 0.35458, 0.04823, 0.0 };\n" \
	"PARAM kAcesIn1 = { 0.07600, 0.90834, 0.01566, 0.0 };\n" \
	"PARAM kAcesIn2 = { 0.02840, 0.13383, 0.83777, 0.0 };\n" \
	"PARAM kAcesOut0 = { 1.60475, -0.53108, -0.07367, 0.0 };\n" \
	"PARAM kAcesOut1 = { -0.10208, 1.10813, -0.00605, 0.0 };\n" \
	"PARAM kAcesOut2 = { -0.00327, -0.07276, 1.07602, 0.0 };\n" \
	"PARAM kAgxIn0 = { 0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0 };\n" \
	"PARAM kAgxIn1 = { 0.0784335999999992, 0.878468636469772, 0.0784336, 0.0 };\n" \
	"PARAM kAgxIn2 = { 0.0792237451477643, 0.0791661274605434, 0.879142973793104, 0.0 };\n" \
	"PARAM kAgxOut0 = { 1.19687900512017, -0.0528968517574562, -0.0529716355144438, 0.0 };\n" \
	"PARAM kAgxOut1 = { -0.0980208811401368, 1.15190312990417, -0.0980434501171241, 0.0 };\n" \
	"PARAM kAgxOut2 = { -0.0990297440797205, -0.0989611768448433, 1.15107367264116, 0.0 };\n" \
	"PARAM kInvM = { 4.5454545, 4.5454545, 4.5454545, 4.5454545 };\n" \
	"PARAM kE = { 2.7182818, 2.7182818, 2.7182818, 2.7182818 };\n" \
	"PARAM kLotA = { 1.6, 1.6, 1.6, 1.6 };\n" \
	"PARAM kLotAD = { 1.5632, 1.5632, 1.5632, 1.5632 };\n" \
	"PARAM kDragoE = { 0.2344653, 0.2344653, 0.2344653, 0.2344653 };\n" \
	"TEMP s, lin, bl, t, u, v, e, a, r, m, y, p, n, d, g, h;\n" \
	/* lin = pow(abs(scene * encScale), 2.4) */ \
	/* Transverse chromatic aberration.  A lens focuses short and long \
	   wavelengths at slightly different magnifications, so red and blue \
	   land at slightly different distances from the optical axis.  It \
	   grows with the square of field height - nothing at the centre, \
	   most at the corners - which is why this scales by r*r and not r; \
	   a linear ramp would smear the middle of the screen, which no lens \
	   does. \
	   \
	   kCa.x is zero unless the option is on, and at zero the two extra \
	   fetches land on the same texel as the middle one, so the result \
	   is the stock sample. */ \
	"SUB v.xy, fragment.texcoord[0], 0.5;\n" \
	/* squared radius from x and y only - DP3 would fold in v.z, which \
	   nothing has written at this point.  It reads as zero on the \
	   driver this was checked on, so the effect looked right there, but \
	   an undefined component is not something to leave in a shader that \
	   ships to six platforms. */ \
	"MUL v.z, v.x, v.x;\n" \
	"MAD v.z, v.y, v.y, v.z;\n" \
	"MUL v.z, v.z, kCa.x;\n" \
	"MAD v.xy, v, -v.z, fragment.texcoord[0];\n" \
	/* HDR_ARB_SSAA_FETCH is spliced here when supersampling is on: the \
	   centre fetch becomes four taps at the 2x2 texel centres, each \
	   weighted 1/(1+maxRGB) before the average and unweighted after - \
	   the Karis average.  A linear average lets one hot sample dominate \
	   and the edge stays roped; weighting in a tonemapped domain is \
	   what makes supersampling actually resolve HDR edges.  env[10].xy \
	   holds the half-texel offsets. */ \
	"TEX s, fragment.texcoord[0], texture[0], 2D;\n" \
	"TEX u, v, texture[0], 2D;\n" \
	"MOV s.r, u.r;\n" \
	"SUB v.xy, fragment.texcoord[0], 0.5;\n" \
	"MAD v.xy, v, v.z, fragment.texcoord[0];\n" \
	"TEX u, v, texture[0], 2D;\n" \
	"MOV s.b, u.b;\n" \
	/* kCa.w is 1 only in the debug setting: replace the picture with \
	   the displacement itself, scaled so a one pixel shift at 4K is \
	   visible.  If this shows a black screen the offset is not being \
	   computed; if it shows a gradient bright at the corners and dark \
	   in the middle, the offset is right and the fault is downstream. */ \
	"SUB t.xy, fragment.texcoord[0], 0.5;\n" \
	"MUL t.x, t.x, v.z;\n" \
	"MUL t.y, t.y, v.z;\n" \
	"ABS t, t;\n" \
	"MUL t, t, 2000.0;\n" \
	"LRP s, kCa.w, t, s;\n" \
	"MUL s, s, program.env[2].x;\n" \
	"ABS s, s;\n" \
	"POW lin.x, s.x, kSrgb.x;\n" \
	"POW lin.y, s.y, kSrgb.x;\n" \
	"POW lin.z, s.z, kSrgb.x;\n"

/* One of these is selected as HDR_ARB_ROLLOFF_CURVE when the composite
   is built.  Each leaves the curve value in t and reads lin; all are
   normalised so paper white lands on paper white, exactly as their CPU
   twins in hdr_curve_* are, and each is followed by the shared shoulder
   that carries values above 1 out to the display headroom. */
#define HDR_ARB_CURVE_REINHARD \
	"SUB u, lin, program.env[0].w;\n" \
	"SUB v.x, program.env[0].y, program.env[0].w;\n" \
	"ADD a, u, v.x;\n" \
	"MAX a, a, 0.00001;\n" \
	"RCP m.x, a.x;\n" \
	"RCP m.y, a.y;\n" \
	"RCP m.z, a.z;\n" \
	"MUL a, u, v.x;\n" \
	"MUL a, a, m;\n" \
	"ADD a, a, program.env[0].w;\n" \
	"SUB v, lin, program.env[0].w;\n" \
	"CMP t, v, lin, a;\n"

#define HDR_ARB_CURVE_ACES \
	"MAD t, lin, 2.51, 0.03;\n" \
	"MUL t, t, lin;\n" \
	"MAD u, lin, 2.43, 0.59;\n" \
	"MAD u, u, lin, 0.14;\n" \
	"MAX u, u, 0.00001;\n" \
	"RCP a.x, u.x;\n" \
	"RCP a.y, u.y;\n" \
	"RCP a.z, u.z;\n" \
	"MUL t, t, a;\n" \
	"MUL t, t, 1.2440945;\n"

#define HDR_ARB_CURVE_HEJL \
	"SUB u, lin, 0.004;\n" \
	"MAX u, u, 0.0;\n" \
	"MAD t, u, 6.2, 0.5;\n" \
	"MUL t, t, u;\n" \
	"MAD v, u, 6.2, 1.7;\n" \
	"MAD v, v, u, 0.06;\n" \
	"MAX v, v, 0.00001;\n" \
	"RCP a.x, v.x;\n" \
	"RCP a.y, v.y;\n" \
	"RCP a.z, v.z;\n" \
	"MUL t, t, a;\n" \
	"MAX t, t, 0.0;\n" \
	"POW t.x, t.x, kGamma22.x;\n" \
	"POW t.y, t.y, kGamma22.x;\n" \
	"POW t.z, t.z, kGamma22.x;\n" \
	"MUL t, t, 1.4629683;\n"

#define HDR_ARB_CURVE_GT \
	/* env[8] = (toe m, S0, 1-S1, C2), env[9].x = 1/m, env[9].y = norm.
	   All four are solved on the CPU from the toe and shoulder options,
	   so moving either slider is a uniform upload, not a rebuild. */ \
	"MUL u, lin, program.env[9].x;\n" \
	"MIN u, u, 1.0;\n" \
	"MAX u, u, 0.0;\n" \
	"MAD v, u, -2.0, 3.0;\n" \
	"MUL v, v, u;\n" \
	"MUL v, v, u;\n" \
	"SUB v, 1.0, v;\n" \
	"SGE m, lin, program.env[8].y;\n" \
	"SUB a, 1.0, v;\n" \
	"SUB a, a, m;\n" \
	"MAX u, lin, 0.0;\n" \
	"MUL u, u, program.env[9].x;\n" \
	"POW u.x, u.x, kGtC.x;\n" \
	"POW u.y, u.y, kGtC.x;\n" \
	"POW u.z, u.z, kGtC.x;\n" \
	"MUL u, u, program.env[8].x;\n" \
	"SUB t, lin, program.env[8].y;\n" \
	"MUL t, t, program.env[8].w;\n" \
	"MUL t, t, -1.4426950;\n" \
	"EX2 t.x, t.x;\n" \
	"EX2 t.y, t.y;\n" \
	"EX2 t.z, t.z;\n" \
	"MUL t, t, program.env[8].z;\n" \
	"SUB t, 1.0, t;\n" \
	"MUL u, u, v;\n" \
	"MAD u, lin, a, u;\n" \
	"MAD t, t, m, u;\n" \
	"MUL t, t, program.env[9].y;\n"

#define HDR_ARB_CURVE_HABLE \
	"MAD t, lin, 0.15, 0.05;\n" \
	"MAD t, t, lin, 0.004;\n" \
	"MAD u, lin, 0.15, 0.50;\n" \
	"MAD u, u, lin, 0.06;\n" \
	"MAX u, u, 0.00001;\n" \
	"RCP a.x, u.x;\n" \
	"RCP a.y, u.y;\n" \
	"RCP a.z, u.z;\n" \
	"MUL t, t, a;\n" \
	"SUB t, t, 0.0666667;\n" \
	"MUL t, t, 4.5319149;\n"

#define HDR_ARB_CURVE_LOTTES \
	"MAX u, lin, 0.0;\n" \
	"POW t.x, u.x, kLotA.x;\n" \
	"POW t.y, u.y, kLotA.x;\n" \
	"POW t.z, u.z, kLotA.x;\n" \
	"POW v.x, u.x, kLotAD.x;\n" \
	"POW v.y, u.y, kLotAD.x;\n" \
	"POW v.z, u.z, kLotAD.x;\n" \
	"MAD v, v, 0.1674199, 1.0730397;\n" \
	"MAX v, v, 0.00001;\n" \
	"RCP a.x, v.x;\n" \
	"RCP a.y, v.y;\n" \
	"RCP a.z, v.z;\n" \
	"MUL t, t, a;\n" \
	"MUL t, t, 1.2404596;\n"

#define HDR_ARB_CURVE_DRAGO \
	"MAX u, lin, 0.0;\n" \
	"ADD v, u, 1.0;\n" \
	"LG2 t.x, v.x;\n" \
	"LG2 t.y, v.y;\n" \
	"LG2 t.z, v.z;\n" \
	"MUL u, u, 0.125;\n" \
	"POW u.x, u.x, kDragoE.x;\n" \
	"POW u.y, u.y, kDragoE.x;\n" \
	"POW u.z, u.z, kDragoE.x;\n" \
	"MAD u, u, 8.0, 2.0;\n" \
	"LG2 v.x, u.x;\n" \
	"LG2 v.y, u.y;\n" \
	"LG2 v.z, u.z;\n" \
	"MAX v, v, 0.00001;\n" \
	"RCP a.x, v.x;\n" \
	"RCP a.y, v.y;\n" \
	"RCP a.z, v.z;\n" \
	"MUL t, t, a;\n" \
	"MUL t, t, 2.7893119;\n"

#define HDR_ARB_CURVE_UNREAL \
	"ADD u, lin, 0.155;\n" \
	"MAX u, u, 0.00001;\n" \
	"RCP a.x, u.x;\n" \
	"RCP a.y, u.y;\n" \
	"RCP a.z, u.z;\n" \
	"MUL t, lin, a;\n" \
	"MUL t, t, 1.019;\n" \
	"MAX t, t, 0.0;\n" \
	"POW t.x, t.x, kGamma22.x;\n" \
	"POW t.y, t.y, kGamma22.x;\n" \
	"POW t.z, t.z, kGamma22.x;\n" \
	"MUL t, t, 1.3173380;\n"

#define HDR_ARB_CURVE_FILMICALU \
	"MAD u, lin, 1.425, 0.05;\n" \
	"MUL t, lin, u;\n" \
	"ADD v, t, 0.004;\n" \
	"ADD u, t, 0.1041;\n" \
	"MAX u, u, 0.00001;\n" \
	"RCP a.x, u.x;\n" \
	"RCP a.y, u.y;\n" \
	"RCP a.z, u.z;\n" \
	"MUL t, v, a;\n" \
	"SUB t, t, 0.0821;\n" \
	"MAX t, t, 0.0;\n" \
	"POW t.x, t.x, kGamma22.x;\n" \
	"POW t.y, t.y, kGamma22.x;\n" \
	"POW t.z, t.z, kGamma22.x;\n" \
	"MUL t, t, 1.4132626;\n"

/* The RGB operators.  These read the whole colour - luminance, the peak
   channel or a matrix - so unlike the curves above they cannot be
   applied per channel.  They write t directly and skip the shared
   shoulder, since each already decides its own top end. */
#define HDR_ARB_CURVE_FILMICLOG \
	"MAX u, lin, 0.0000000001;\n" \
	"LG2 v.x, u.x;\n" \
	"LG2 v.y, u.y;\n" \
	"LG2 v.z, u.z;\n" \
	"ADD v, v, 12.4739312;\n" \
	/* 1/(maxEv - minEv), from env[9].z - the encode's top is a core \
	   option because this engine's scene runs past Blender's four \
	   stops */ \
	/* Encode over the full 25 stops first: that is the space the \
	   desaturation cube was built in.  The 1/0.66 further down brings it \
	   back to the 16.5 the contrast curve expects, and 16.5/25 is exactly \
	   where that constant comes from. */ \
	"MUL v, v, kFilm.x;\n" \
	"MAX v, v, 0.0;\n" \
	"MIN v, v, 1.0;\n" \
	/* Trilinear through the flattened cube.  The blue slices sit side by \
	   side, so hardware filtering covers red and green, and blue is two \
	   fetches a slice apart mixed by hand. */ \
	"MUL d, v, kFilm.y;\n" \
	"FLR e.z, d.z;\n" \
	"SUB r.z, d.z, e.z;\n" \
	"MIN d.x, d.x, kFilm.z;\n" \
	"MAD n.x, e.z, kFilm.w, d.x;\n" \
	"ADD n.x, n.x, 0.5;\n" \
	"MUL n.x, n.x, kFilm2.x;\n" \
	"ADD n.y, d.y, 0.5;\n" \
	"MUL n.y, n.y, kFilm2.y;\n" \
	"TEX g, n, texture[4], 2D;\n" \
	"ADD n.x, n.x, kFilm2.z;\n" \
	"TEX h, n, texture[4], 2D;\n" \
	"SUB h, h, g;\n" \
	"MAD v, h, r.z, g;\n" \
	/* Back out of the 25-stop space the cube lives in and into the \
	   range the contrast curve expects.  This is where the range \
	   option acts: the cube must always see 25 stops, because that is \
	   the space it was built in, so widening the window has to happen \
	   after it rather than by re-scaling the encode. */ \
	"MUL v, v, program.env[9].w;\n" \
	"MAX v, v, 0.0;\n" \
	"MIN v, v, 1.0;\n" \
	/* Filmic's Base Contrast curve, from the table on unit 3, one \
	   dependent fetch per channel.  This replaces a sigmoid that stood \
	   in for it while the data looked unavailable - close at the pivot \
	   and out by 0.052 in the highlights. */ \
	"MOV n.y, 0.5;\n" \
	"MOV n.x, v.x;\n" \
	"TEX a.x, n, texture[3], 2D;\n" \
	"MOV n.x, v.y;\n" \
	"TEX a.y, n, texture[3], 2D;\n" \
	"MOV n.x, v.z;\n" \
	"TEX a.z, n, texture[3], 2D;\n" \
	"POW t.x, a.x, kGamma22.x;\n" \
	"POW t.y, a.y, kGamma22.x;\n" \
	"POW t.z, a.z, kGamma22.x;\n" \
	/* normalisation, in env[8].x - it moves with the range, and this \
	   program is built per curve so env[8] is otherwise unused here */ \
	"MUL t, t, program.env[8].x;\n"

#define HDR_ARB_CURVE_TUMBLIN \
	"MAX u, lin, 0.0;\n" \
	"POW t.x, u.x, kTumblin.x;\n" \
	"POW t.y, u.y, kTumblin.x;\n" \
	"POW t.z, u.z, kTumblin.x;\n"

#define HDR_ARB_CURVE_WARD \
	"MAX t, lin, 0.0;\n"

#define HDR_ARB_CURVE_SCHLICK \
	"MAX u, lin, 0.0;\n" \
	"MUL v, u, 2.3;\n" \
	"SUB n, v, u;\n" \
	"ADD n, n, 1.0;\n" \
	"MAX n, n, 0.00001;\n" \
	"RCP a.x, n.x;\n" \
	"RCP a.y, n.y;\n" \
	"RCP a.z, n.z;\n" \
	"MUL t, v, a;\n"

#define HDR_ARB_CURVE_DEVLIN \
	"MAX u, lin, 0.0;\n" \
	"ADD n, u, 0.3010864;\n" \
	"MAX n, n, 0.00001;\n" \
	"RCP a.x, n.x;\n" \
	"RCP a.y, n.y;\n" \
	"RCP a.z, n.z;\n" \
	"MUL t, u, a;\n" \
	"MUL t, t, 1.3010864;\n"

#define HDR_ARB_CURVE_RPLAIN \
	"MAX u, lin, 0.0;\n" \
	"ADD v, u, 1.0;\n" \
	"RCP a.x, v.x;\n" \
	"RCP a.y, v.y;\n" \
	"RCP a.z, v.z;\n" \
	"MUL t, u, a;\n" \
	"MUL t, t, 2.0;\n"

#define HDR_ARB_CURVE_REXT \
	"MAX u, lin, 0.0;\n" \
	"MAD v, u, 0.0625, 1.0;\n" \
	"MUL v, v, u;\n" \
	"ADD n, u, 1.0;\n" \
	"RCP a.x, n.x;\n" \
	"RCP a.y, n.y;\n" \
	"RCP a.z, n.z;\n" \
	"MUL t, v, a;\n" \
	"MUL t, t, 1.8823529;\n"

#define HDR_ARB_CURVE_EXPO \
	"MAX u, lin, 0.0;\n" \
	"MUL u, u, -1.4426950;\n" \
	"EX2 t.x, u.x;\n" \
	"EX2 t.y, u.y;\n" \
	"EX2 t.z, u.z;\n" \
	"SUB t, 1.0, t;\n" \
	"MUL t, t, 1.5819767;\n"

#define HDR_ARB_CURVE_HABLE2017 \
	"MAX u, lin, 0.0;\n" \
	/* toe: A * x^B */ \
	"POW v.x, u.x, kHableB.x;\n" \
	"POW v.y, u.y, kHableB.x;\n" \
	"POW v.z, u.z, kHableB.x;\n" \
	"MUL v, v, 1.1313708;\n" \
	/* straight middle: y0 + (x - x0), slope 1 */ \
	"ADD n, u, -0.05;\n" \
	/* shoulder: y1 + (1-y1)(x-x1)/((x-x1)+S) */ \
	"SUB d, u, 0.70;\n" \
	"ADD g, d, 0.35;\n" \
	"MAX g, g, 0.00001;\n" \
	"RCP a.x, g.x;\n" \
	"RCP a.y, g.y;\n" \
	"RCP a.z, g.z;\n" \
	"MUL h, d, 0.35;\n" \
	"MUL h, h, a;\n" \
	"ADD h, h, 0.65;\n" \
	/* pick the segment: below x1 take the middle, below x0 the toe */ \
	"SUB d, u, 0.70;\n" \
	"CMP t, d, n, h;\n" \
	"SUB d, u, 0.25;\n" \
	"CMP t, d, v, t;\n" \
	"MUL t, t, 1.2322275;\n"

#define HDR_ARB_CURVE_ACES2 \
	"MAX u, lin, 0.0;\n" \
	"ADD v, u, 0.9198583;\n" \
	"MAX v, v, 0.00001;\n" \
	"RCP a.x, v.x;\n" \
	"RCP a.y, v.y;\n" \
	"RCP a.z, v.z;\n" \
	"MUL t, u, a;\n" \
	"POW t.x, t.x, kAces2G.x;\n" \
	"POW t.y, t.y, kAces2G.x;\n" \
	"POW t.z, t.z, kAces2G.x;\n" \
	"MUL t, t, 1.0471038;\n" \
	/* flare: f*f / (f + t_1) */ \
	"MUL n, t, t;\n" \
	"ADD d, t, 0.04;\n" \
	"MAX d, d, 0.00001;\n" \
	"RCP a.x, d.x;\n" \
	"RCP a.y, d.y;\n" \
	"RCP a.z, d.z;\n" \
	"MUL t, n, a;\n" \
	"MUL t, t, 2.1854781;\n"

#define HDR_ARB_CURVE_JODIE \
	"DP3 g.x, lin, kLuma;\n" \
	"ADD u, lin, 1.0;\n" \
	"RCP a.x, u.x;\n" \
	"RCP a.y, u.y;\n" \
	"RCP a.z, u.z;\n" \
	"MUL v, lin, a;\n" \
	"ADD h.x, g.x, 1.0;\n" \
	"RCP h.x, h.x;\n" \
	"MUL u, lin, h.x;\n" \
	"MUL n, v, v;\n" \
	"SUB d, 1.0, v;\n" \
	"MUL t, u, d;\n" \
	"ADD t, t, n;\n" \
	"MUL t, t, 2.0;\n"

#define HDR_ARB_CURVE_ACESFIT \
	"DP3 u.x, lin, kAcesIn0;\n" \
	"DP3 u.y, lin, kAcesIn1;\n" \
	"DP3 u.z, lin, kAcesIn2;\n" \
	"ADD v, u, 0.0245786;\n" \
	"MUL v, v, u;\n" \
	"SUB v, v, 0.000090537;\n" \
	"MAD n, u, 0.983729, 0.4329510;\n" \
	"MAD n, n, u, 0.238081;\n" \
	"MAX n, n, 0.00001;\n" \
	"RCP a.x, n.x;\n" \
	"RCP a.y, n.y;\n" \
	"RCP a.z, n.z;\n" \
	"MUL u, v, a;\n" \
	"DP3 t.x, u, kAcesOut0;\n" \
	"DP3 t.y, u, kAcesOut1;\n" \
	"DP3 t.z, u, kAcesOut2;\n" \
	"MAX t, t, 0.0;\n" \
	"MUL t, t, 1.6152077;\n"

#define HDR_ARB_CURVE_NEUTRAL \
	"MIN g.x, lin.x, lin.y;\n" \
	"MIN g.x, g.x, lin.z;\n" \
	"MAD h.x, g.x, -6.25, 1.0;\n" \
	"MUL h.x, h.x, g.x;\n" \
	"SUB d.x, g.x, 0.08;\n" \
	"CMP h.x, d.x, h.x, 0.04;\n" \
	"SUB v, lin, h.x;\n" \
	"MAX g.y, v.x, v.y;\n" \
	"MAX g.y, g.y, v.z;\n" \
	"ADD n.x, g.y, 0.24;\n" \
	"SUB n.x, n.x, 0.76;\n" \
	"MAX n.x, n.x, 0.00001;\n" \
	"RCP n.x, n.x;\n" \
	"MAD n.x, n.x, -0.0576, 1.0;\n" \
	"MAX d.y, g.y, 0.00001;\n" \
	"RCP d.y, d.y;\n" \
	"MUL d.y, d.y, n.x;\n" \
	"MUL u, v, d.y;\n" \
	"SUB d.z, g.y, n.x;\n" \
	"MAD d.z, d.z, 0.15, 1.0;\n" \
	"MAX d.z, d.z, 0.00001;\n" \
	"RCP d.z, d.z;\n" \
	"SUB d.z, 1.0, d.z;\n" \
	"SUB d.w, 1.0, d.z;\n" \
	"MUL t, u, d.w;\n" \
	"MAD t, n.x, d.z, t;\n" \
	"SUB d.x, g.y, 0.76;\n" \
	"CMP t, d.x, v, t;\n" \
	"MUL t, t, 1.1506276;\n"

#define HDR_ARB_CURVE_AGX \
	"MAX u, lin, 0.0;\n" \
	"DP3 v.x, u, kAgxIn0;\n" \
	"DP3 v.y, u, kAgxIn1;\n" \
	"DP3 v.z, u, kAgxIn2;\n" \
	"MAX v, v, 0.0000000001;\n" \
	"LG2 n.x, v.x;\n" \
	"LG2 n.y, v.y;\n" \
	"LG2 n.z, v.z;\n" \
	"ADD n, n, 12.47393;\n" \
	"MUL n, n, 0.06060606;\n" \
	"MAX n, n, 0.0;\n" \
	"MIN n, n, 1.0;\n" \
	"MAD d, n, 15.5, -40.14;\n" \
	"MAD d, d, n, 31.96;\n" \
	"MAD d, d, n, -6.868;\n" \
	"MAD d, d, n, 0.4298;\n" \
	"MAD d, d, n, 0.1191;\n" \
	"MAD d, d, n, -0.00232;\n" \
	"DP3 u.x, d, kAgxOut0;\n" \
	"DP3 u.y, d, kAgxOut1;\n" \
	"DP3 u.z, d, kAgxOut2;\n" \
	"MAX u, u, 0.0;\n" \
	"POW t.x, u.x, kGamma22.x;\n" \
	"POW t.y, u.y, kGamma22.x;\n" \
	"POW t.z, u.z, kGamma22.x;\n" \
	"MUL t, t, 1.4491792;\n"

/* ACES 2.0, complete.  Unlike every other entry here this is not a tone
   curve but the whole output transform: it consumes the scene colour in
   lin and leaves finished display RGB there.  It therefore runs without
   the shoulder, and the gamut matrix that follows is fed identity rows
   for this mode because the transform has already landed in the display
   primaries. */
#define HDR_ARB_CURVE_ACES2FULL \
	ACES2_ARB_TRANSFORM_BODY \
	"MOV lin, v;\n"

#define HDR_ARB_COMPOSITE_TAIL \
	/* lin += bloomAmt * bl */ \
	/* Bloom in, tinted.  kHal is 1,1,1 unless halation is on, in which \
	   case the green and blue weights drop and the bleed around a bright \
	   area warms toward red - which is what scattering off the film \
	   backing does, and is why a bright window in a film print has an \
	   orange edge rather than a white one. */ \
	"MUL bl, bl, program.env[2].y;\n" \
	"MAD lin, bl, kHal, lin;\n" \
	/* ---- expand(): t = clamp((v-K)*invK, 0, 1)
	   hi = K + (1-K)t + (E-1)t^2 + max(v-1,0), taken where v >= K */ \
	"SUB t, lin, program.env[1].y;\n" \
	"MUL t, t, program.env[1].z;\n" \
	"MAX t, t, 0.0;\n" \
	"MIN t, t, 1.0;\n" \
	"SUB u, 1.0, program.env[1].y;\n" \
	"MUL v, t, u;\n" \
	"ADD v, v, program.env[1].y;\n" \
	"SUB u, program.env[0].y, 1.0;\n" \
	"MUL a, t, t;\n" \
	"MAD v, a, u, v;\n" \
	"SUB a, lin, 1.0;\n" \
	"MAX a, a, 0.0;\n" \
	"ADD v, v, a;\n" \
	/* below the knee keep the input: CMP picks v when (lin - K) >= 0 */ \
	"SUB a, lin, program.env[1].y;\n" \
	"CMP e, a, lin, v;\n" \
	/* mode 2 drives the same curve from the peak channel and scales
	   uniformly.  peak in m.x, curve(peak) in m.y, ratio in m.z. */ \
	"MAX m.x, lin.x, lin.y;\n" \
	"MAX m.x, m.x, lin.z;\n" \
	"SUB t.x, m.x, program.env[1].y;\n" \
	"MUL t.x, t.x, program.env[1].z;\n" \
	"MAX t.x, t.x, 0.0;\n" \
	"MIN t.x, t.x, 1.0;\n" \
	"SUB u.x, 1.0, program.env[1].y;\n" \
	"MUL v.x, t.x, u.x;\n" \
	"ADD v.x, v.x, program.env[1].y;\n" \
	"SUB u.x, program.env[0].y, 1.0;\n" \
	"MUL a.x, t.x, t.x;\n" \
	"MAD v.x, a.x, u.x, v.x;\n" \
	"SUB a.x, m.x, 1.0;\n" \
	"MAX a.x, a.x, 0.0;\n" \
	"ADD v.x, v.x, a.x;\n" \
	"SUB a.x, m.x, program.env[1].y;\n" \
	"CMP m.y, a.x, m.x, v.x;\n" \
	"MAX m.z, m.x, 0.00001;\n" \
	"RCP m.z, m.z;\n" \
	"MUL m.w, m.y, m.z;\n" \
	"MUL r, lin, m.w;\n" \
	/* mode < 1.5 picks the per-channel form, else the peak form */ \
	"SUB a.x, program.env[1].x, 1.5;\n" \
	"CMP e, a.x, e, r;\n" \
	/* mode < 0.5, or no headroom at all, keeps the input untouched */ \
	"SUB a.x, program.env[1].x, 0.5;\n" \
	"CMP e, a.x, lin, e;\n" \
	"SUB a.x, program.env[0].y, 1.0001;\n" \
	"CMP lin, a.x, lin, e;\n" \
	/* ---- rolloff(), one curve, chosen when the program is built ---- */ \
	/* The curve is a build-time choice rather than a runtime select.
	   ARB has no branches, so a CMP chain over eight curves would
	   evaluate all eight for every pixel - transcendentals included -
	   and throw seven away.  The composite is rebuilt when the option
	   changes instead, which costs a program load on a menu toggle and
	   nothing per pixel.  This also drops the cost below what it was
	   with four curves chained. */ \
	/* the curve macro is spliced in here at build time */

/* The shoulder that carries a tone curve's output up into the display
   headroom.  Separate from the encode below because a complete output
   transform - ACES 2.0 - already decides its own top end, and putting
   this on top of one would compress a range that has already been
   compressed. */
/* Zero headroom used to mean "discard the curve and hard clamp": the
   last two instructions here select between the curve result and a plain
   MIN of the linear value, and below 1.0001 of headroom they took the
   clamp.  The curve is the only thing that differs between one roll-off
   program and the next - a diff of two generated composites touches
   nothing but the block that computes t - so that made every curve
   produce an identical picture on any display whose reported peak was no
   brighter than its paper white, with the full ACES 2.0 transform the
   only exception because it reshapes absolute luminance earlier.

   Only the shoulder needs headroom.  The curve reshapes the range below
   paper white as well, which is the entire point of ACES, Hejl, AgX and
   Neutral, so the no-headroom case keeps the curve and merely clamps
   it. */
#define HDR_ARB_COMPOSITE_SHOULDER \
	/* shoulder above paper white, carrying the curve out to H:
	   1 + e*A*slope/(e + A), taken where e > 0 */ \
	"SUB v, lin, 1.0;\n" \
	"MAX v, v, 0.0;\n" \
	"ADD u, v, program.env[7].x;\n" \
	"MAX u, u, 0.00001;\n" \
	"RCP a.x, u.x;\n" \
	"RCP a.y, u.y;\n" \
	"RCP a.z, u.z;\n" \
	"MUL u, v, program.env[7].x;\n" \
	"MUL u, u, program.env[7].y;\n" \
	"MAD u, u, a, 1.0;\n" \
	"SUB v, lin, 1.0;\n" \
	"CMP r, v, t, u;\n" \
	/* no headroom: plain min(v, 1) */ \
	"MIN t, t, 1.0;\n" \
	"SUB v.x, program.env[0].y, 1.0001;\n" \
	"CMP lin, v.x, t, r;\n" \
	
#define HDR_ARB_COMPOSITE_TAIL2 \
	/* ---- gamut, scale, PQ ---- */ \
	"DP3 r.x, lin, program.env[4];\n" \
	"DP3 r.y, lin, program.env[5];\n" \
	"DP3 r.z, lin, program.env[6];\n" \
	"MUL_SAT y, r, program.env[0].x;\n" \
	"POW p.x, y.x, kPqA.x;\n" \
	"POW p.y, y.y, kPqA.x;\n" \
	"POW p.z, y.z, kPqA.x;\n" \
	"MAD t, p, 18.8515625, 0.8359375;\n" \
	"MAD u, p, 18.6875, 1.0;\n" \
	"RCP a.x, u.x;\n" \
	"RCP a.y, u.y;\n" \
	"RCP a.z, u.z;\n" \
	"MUL t, t, a;\n" \
	"POW e.x, t.x, kPqB.x;\n" \
	"POW e.y, t.y, kPqB.x;\n" \
	"POW e.z, t.z, kPqB.x;\n" \
	/* ---- interleaved gradient noise, per channel, rotated by frame ---- */ \
	"MUL n.x, fragment.position.x, 0.06711056;\n" \
	"MAD n.x, fragment.position.y, 0.00583715, n.x;\n" \
	"FRC n.x, n.x;\n" \
	"MUL n.x, n.x, 52.9829189;\n" \
	"FRC n.x, n.x;\n" \
	"MAD d.x, program.env[3].x, program.env[3].y, n.x;\n" \
	"ADD t.x, program.env[3].x, 1.0;\n" \
	"MAD d.y, t.x, program.env[3].y, n.x;\n" \
	"ADD t.x, program.env[3].x, 2.0;\n" \
	"MAD d.z, t.x, program.env[3].y, n.x;\n" \
	"FRC d, d;\n" \
	"SUB d, d, 0.5;\n" \
	"MAD_SAT e, d, program.env[3].z, e;\n" \
	"MOV e.w, 1.0;\n" \
	"MOV result.color, e;\n" \
	"END\n"

/* One band: the second bloom fetch is skipped entirely rather than
   multiplied by a zero weight, and with bloom off both are.  The GLSL
   does this with branches on uniforms; ARB has no branches, so it is
   three programs and the choice moves to bind time. */
/* The composite is assembled rather than declared, because the roll-off
   curve is chosen when the program is built.  Everything else is the
   same text as before; only the curve block varies. */
static const char *hdr_arb_curve_src( int mode ) {
	switch ( mode ) {
	case HDR_ROLLOFF_ACES:   return HDR_ARB_CURVE_ACES;
	case HDR_ROLLOFF_HEJL:   return HDR_ARB_CURVE_HEJL;
	case HDR_ROLLOFF_GT:     return HDR_ARB_CURVE_GT;
	case HDR_ROLLOFF_HABLE:  return HDR_ARB_CURVE_HABLE;
	case HDR_ROLLOFF_LOTTES: return HDR_ARB_CURVE_LOTTES;
	case HDR_ROLLOFF_DRAGO:  return HDR_ARB_CURVE_DRAGO;
	case HDR_ROLLOFF_UNREAL: return HDR_ARB_CURVE_UNREAL;
	case HDR_ROLLOFF_FILMICALU: return HDR_ARB_CURVE_FILMICALU;
	case HDR_ROLLOFF_JODIE:     return HDR_ARB_CURVE_JODIE;
	case HDR_ROLLOFF_ACESFIT:   return HDR_ARB_CURVE_ACESFIT;
	case HDR_ROLLOFF_NEUTRAL:   return HDR_ARB_CURVE_NEUTRAL;
	case HDR_ROLLOFF_AGX:       return HDR_ARB_CURVE_AGX;
	case HDR_ROLLOFF_ACES2FULL: return HDR_ARB_CURVE_ACES2FULL;
	case HDR_ROLLOFF_RPLAIN:    return HDR_ARB_CURVE_RPLAIN;
	case HDR_ROLLOFF_REXT:      return HDR_ARB_CURVE_REXT;
	case HDR_ROLLOFF_EXPO:      return HDR_ARB_CURVE_EXPO;
	case HDR_ROLLOFF_HABLE2017: return HDR_ARB_CURVE_HABLE2017;
	case HDR_ROLLOFF_ACES2:     return HDR_ARB_CURVE_ACES2;
	case HDR_ROLLOFF_TUMBLIN:   return HDR_ARB_CURVE_TUMBLIN;
	case HDR_ROLLOFF_WARD:      return HDR_ARB_CURVE_WARD;
	case HDR_ROLLOFF_SCHLICK:   return HDR_ARB_CURVE_SCHLICK;
	case HDR_ROLLOFF_DEVLIN:    return HDR_ARB_CURVE_DEVLIN;
	case HDR_ROLLOFF_FILMICLOG: return HDR_ARB_CURVE_FILMICLOG;
	default:                 return HDR_ARB_CURVE_REINHARD;
	}
}

static const char *hdr_arb_composite_src( int mode, int bands ) {
	static char buf[3][16384];
	char *p = buf[bands];

	/* Eleven pieces, eleven specifiers.  Miscount this and the composite
	 * silently loses its tail - the gamut matrix, the scale to the
	 * display and the PQ encode - which does not fail to assemble and
	 * does not warn; it just renders a picture with no output stage. */
	idStr::snPrintf( p, sizeof( buf[0] ), "%s%s%s%s%s%s%s%s%s%s%s",
			"!!ARBfp1.0\n"
			"OPTION ARB_precision_hint_nicest;\n",
			/* ACES 2.0 brings its own registers; every other curve uses
			 * the composite's, and charging them all for registers only
			 * one mode needs would push the rest toward the limits for
			 * nothing. */
			mode == HDR_ROLLOFF_ACES2FULL ? ACES2_ARB_DECLS : "",
			/* the halation tint, baked in rather than uploaded: it
			 * changes only when the option does, and the option
			 * rebuilds the program */
			hdr_halation == 2 ? "PARAM kHal = { 1.0, 0.72, 0.45, 0 };\n"
			: hdr_halation == 1 ? "PARAM kHal = { 1.0, 0.86, 0.70, 0 };\n"
			: "PARAM kHal = { 1.0, 1.0, 1.0, 0 };\n",
			/* baked with the halation tint, for the same reason: it
			 * changes only when the option does */
			hdr_chroma_ab == 4 ? "PARAM kCa = { 0.0088400, 0, 0, 1 };\n"
			: hdr_chroma_ab == 3 ? "PARAM kCa = { 0.0088400, 0, 0, 0 };\n"
			: hdr_chroma_ab == 2 ? "PARAM kCa = { 0.0044200, 0, 0, 0 };\n"
			: hdr_chroma_ab == 1 ? "PARAM kCa = { 0.0022100, 0, 0, 0 };\n"
			: "PARAM kCa = { 0.0, 0, 0, 0 };\n",
			HDR_ARB_COMPOSITE_BODY,
			bands ? "TEX bl, fragment.texcoord[0], texture[1], 2D;\n"
					"MUL bl, bl, program.env[2].z;\n" : "",
			bands == 2 ? "TEX t, fragment.texcoord[0], texture[2], 2D;\n"
					  "MAD bl, t, program.env[2].w, bl;\n" : "",
			HDR_ARB_COMPOSITE_TAIL,
			hdr_arb_curve_src( mode ),
			mode == HDR_ROLLOFF_ACES2FULL ? "" : HDR_ARB_COMPOSITE_SHOULDER,
			HDR_ARB_COMPOSITE_TAIL2 );

	/* Supersampling splices the Karis fetch over the stock centre tap -
	 * the same exact-line replacement the spectral mix performs on
	 * interaction.vfp, and like there, "off" is provably stock because
	 * nothing is spliced at all. */
	/* Debug: HDR_DUMP_PROG=<path> appends every composite program text
	 * as built, pre- and post-splice.  This is how the env[10]/ACES2
	 * collision was found from a single screenshot; it stays because
	 * the next program-text bug will want it. */
	if ( getenv( "HDR_DUMP_PROG" ) ) {
		FILE *df = fopen( getenv( "HDR_DUMP_PROG" ), "ab" );
		if ( df ) { fwrite( p, 1, strlen( p ), df ); fwrite( "\n=====\n", 1, 7, df ); fclose( df ); }
	}
	/* AgX Punchy: contrast 1.35 and saturation 1.4 on the transform
	 * output, the official look expressed on this pipeline's ordering
	 * - the grade sits after the outset and decode, and says so. */
	/* Hue preservation before the shoulder: pre-curve peak from lin,
	 * which no curve writes, post-curve peak from t; the mix is
	 * Neutral's own, g = 1 - 1/(0.15 (P - p') + 1). */
	/* SDR tone-mapped output: the same composite ends in a gamma
	 * 1/2.4 encode instead of PQ.  The curve output is display-linear
	 * in [0,1] once H is 1 and env[0].x is 1, so the encode is the
	 * whole difference; the dither that follows reads its amplitude
	 * from env[3].z either way. */
	if ( hdr_scrgb_output ) {
		/* linear out: the scale without the saturate, no transfer curve,
		 * and the dither's MAD without its saturate - scRGB carries
		 * values above one and below zero */
		static const char scaleHead[] =
			"MUL_SAT y, r, program.env[0].x;\n";
		static const char pqTail[] =
			"POW e.z, t.z, kPqB.x;\n";
		static const char ditherSat[] =
			"MAD_SAT e, d, program.env[3].z, e;\n";
		char *ph = strstr( p, scaleHead );
		char *pt = ph ? strstr( ph, pqTail ) : NULL;
		if ( ph && pt ) {
			static const char linEnc[] =
			"MUL e, r, program.env[0].x;\n";
			char *after = pt + sizeof( pqTail ) - 1;
			const size_t encLen = sizeof( linEnc ) - 1;
			const size_t rest = strlen( after ) + 1;
			memcpy( ph, linEnc, encLen );
			memmove( ph + encLen, after, rest );
		}
		ph = strstr( p, ditherSat );
		if ( ph ) {
			memcpy( ph, "MAD     ", 8 );
		}
	} else if ( !hdr_pq_output ) {
		static const char pqHead[] =
			"POW p.x, y.x, kPqA.x;\n";
		static const char pqTail[] =
			"POW e.z, t.z, kPqB.x;\n";
		char *ph = strstr( p, pqHead );
		char *pt = ph ? strstr( ph, pqTail ) : NULL;
		if ( ph && pt ) {
			static const char gammaEnc[] =
			"PARAM kSdrG = { 0.41666667, 0.41666667, 0.41666667, 0.0 };\n"
			"POW e.x, y.x, kSdrG.x;\n"
			"POW e.y, y.y, kSdrG.x;\n"
			"POW e.z, y.z, kSdrG.x;\n";
			char *after = pt + sizeof( pqTail ) - 1;
			const size_t encLen = sizeof( gammaEnc ) - 1;
			const size_t rest = strlen( after ) + 1;
			memcpy( ph, gammaEnc, encLen );
			memmove( ph + encLen, after, rest );
		}
	}
	if ( hdr_hl_desat == 1 && mode != HDR_ROLLOFF_NEUTRAL
			&& mode != HDR_ROLLOFF_ACES2FULL && mode != HDR_ROLLOFF_AGX ) {
		static const char shoulderHead[] = "SUB v, lin, 1.0;\n";
		char *at = strstr( p, shoulderHead );
		if ( at ) {
			static const char desat[] =
			"MAX u.x, lin.x, lin.y; MAX u.x, u.x, lin.z;\n"
			"MAX u.y, t.x, t.y; MAX u.y, u.y, t.z;\n"
			"SUB u.z, u.x, u.y; MAX u.z, u.z, 0.0;\n"
			"MAD u.w, u.z, 0.15, 1.0; RCP u.w, u.w;\n"
			"SUB u.w, 1.0, u.w;\n"
			"LRP t.xyz, u.w, u.y, t;\n";
			const size_t addLen = sizeof( desat ) - 1;
			const size_t rest = strlen( at ) + 1;
			if ( strlen( p ) + addLen < sizeof( buf[0] ) ) {
				memmove( at + addLen, at, rest );
				memcpy( at, desat, addLen );
			}
		}
	}
	if ( mode == HDR_ROLLOFF_AGX && hdr_agx_look == 1 ) {
		static const char agxTail[] = "MUL t, t, 1.4491792;\n";
		char *at = strstr( p, agxTail );
		if ( at ) {
			static const char punchy[] =
			"PARAM kAgxLuma = { 0.2126, 0.7152, 0.0722, 1.35 };\n"
			"POW u.x, t.x, kAgxLuma.w; POW u.y, t.y, kAgxLuma.w; POW u.z, t.z, kAgxLuma.w;\n"
			"DP3 n.x, u, kAgxLuma;\n"
			"ADD v.xyz, u, -n.x;\n"
			"MAD t.xyz, v, 1.4, n.x;\n"
			"MAX t.xyz, t, 0.0;\n";
			const size_t tailLen = sizeof( agxTail ) - 1;
			const size_t addLen = sizeof( punchy ) - 1;
			char *after = at + tailLen;
			const size_t rest = strlen( after ) + 1;
			if ( strlen( p ) + addLen < sizeof( buf[0] ) ) {
				memmove( after + addLen, after, rest );
				memcpy( after, punchy, addLen );
			}
		}
	}
	if ( hdr_ssaa == 2 ) {
		static const char stockFetch[] = "TEX s, fragment.texcoord[0], texture[0], 2D;\n";
		char *at = strstr( p, stockFetch );
		if ( at ) {
			/* Filmic Log gets its curve-matched resolve; every other
			 * curve keeps the Karis proxy.  Reinhard-exact was priced
			 * and declined - per-channel scalar RCPs for a marginal
			 * gain - and ACES 2.0 has no cheap inverse. */
			/* AgX shares the geometric mean: its own encoding is log2, so
			 * the log-domain average is its native arithmetic, not an
			 * analogy. */
			const char *fetch =
					( mode == HDR_ROLLOFF_FILMICLOG || mode == HDR_ROLLOFF_AGX )
					? hdr_geomean_fetch
					: ( mode == HDR_ROLLOFF_NEUTRAL )
					? hdr_neutral_fetch
					: ( mode == HDR_ROLLOFF_GT )
					? hdr_gt_fetch : hdr_karis_fetch;
			const size_t stockLen = sizeof( stockFetch ) - 1;
			const size_t fetchLen = strlen( fetch );
			const size_t tail = strlen( at + stockLen ) + 1;
			if ( strlen( p ) - stockLen + fetchLen < sizeof( buf[0] ) ) {
				memmove( at + fetchLen, at + stockLen, tail );
				memcpy( at, fetch, fetchLen );
			}
		}
		if ( getenv( "HDR_DUMP_PROG" ) ) {
			FILE *df = fopen( getenv( "HDR_DUMP_PROG" ), "ab" );
			if ( df ) { fwrite( p, 1, strlen( p ), df ); fwrite( "\n=SPLICED=\n", 1, 11, df ); fclose( df ); }
		}
	}
	/* Expansion off, or tone-mapped 24-bit output (H is 1): the block's
	 * two closing CMPs hand lin back unchanged, bit for bit, and nothing
	 * after it reads what else it wrote, so it goes - some forty
	 * instructions a pixel that every pixel ran.  Checked program
	 * against program on every curve and splice, float for float. */
	if ( hdr_expand_mode == 0 || !hdr_pq_output ) {
		static const char from[] = "SUB t, lin, program.env[1].y;\n";
		static const char last[] = "CMP lin, a.x, lin, e;\n";
		char *at = strstr( p, from );
		char *end = at ? strstr( at, last ) : NULL;
		if ( at && end ) {
			end += sizeof( last ) - 1;
			memmove( at, end, strlen( end ) + 1 );
		}
	}
	/* Without bloom the bloom fetches go and so does adding them: a zero
	 * amount times the bloom texture adds exactly nothing while those
	 * texels are finite, which they are short of an FP16 overflow. */
	if ( !bands ) {
		static const char add[] = "MUL bl, bl, program.env[2].y;\nMAD lin, bl, kHal, lin;\n";
		char *at = strstr( p, add );
		if ( at ) {
			memmove( at, at + sizeof( add ) - 1, strlen( at + sizeof( add ) - 1 ) + 1 );
		}
	}
	/* Tone-mapped 24-bit output has no headroom: the shoulder's closing
	 * CMP takes min(t, 1), so the shoulder it computed goes.  Not bit for
	 * bit - a driver compiles the curve before it differently once its
	 * result has one use fewer, which can move the output by an ulp, or
	 * one 8-bit code value on the odd pixel. */
	if ( !hdr_pq_output && mode != HDR_ROLLOFF_ACES2FULL ) {
		static const char from[] = "SUB v, lin, 1.0;\nMAX v, v, 0.0;\nADD u, v, program.env[7].x;\n";
		static const char last[] = "CMP lin, v.x, t, r;\n";
		static const char clamp[] = "MIN t, t, 1.0;\nMOV lin, t;\n";
		char *at = strstr( p, from );
		char *end = at ? strstr( at, last ) : NULL;
		if ( at && end ) {
			end += sizeof( last ) - 1;
			memmove( at + sizeof( clamp ) - 1, end, strlen( end ) + 1 );
			memcpy( at, clamp, sizeof( clamp ) - 1 );
		}
	}
	/* With chromatic aberration off its gather goes, with or without
	 * supersampling.  Against the supersampled fetch it is not even the
	 * identity: overwriting red and blue with centre single taps would
	 * undo the resolve on two of three channels and colour every edge.
	 * Against the stock single tap it is exactly the identity - kCa.x 0
	 * puts both taps on the centre texcoord, so they return the centre
	 * fetch's own red and blue, and the debug LRP with kCa.w 0 returns s
	 * - and two fetches of three per output pixel for nothing.  The radius
	 * prologue that remains is dead arithmetic. */
	if ( hdr_chroma_ab == 0 ) {
		static const char *cut[][2] = {
			{ "TEX u, v, texture[0], 2D;\n", "MOV s.b, u.b;\n" },
			{ "SUB t.xy, fragment.texcoord[0], 0.5;\n", "LRP s, kCa.w, t, s;\n" },
		};
		int c;
		for ( c = 0; c < 2; c++ ) {
			char *from = strstr( p, cut[c][0] );
			char *last = from ? strstr( from, cut[c][1] ) : NULL;
			if ( from && last ) {
				char *end = last + strlen( cut[c][1] );
				memmove( from, end, strlen( end ) + 1 );
			}
		}
	}
	return p;
}

static const char *hdr_arb_bright_fs_src =
	"!!ARBfp1.0\n"
	"OPTION ARB_precision_hint_nicest;\n"
	/* env[0] = (threshold, knee, encodeScale, 1/(1 - threshold))
	   env[1] = (0, 1/(4*knee), firefly knee, 0)
	   env[2] = (texelX, texelY, ...)
	   The reciprocals are computed on the CPU: 1/(1-uThresh) and
	   1/(4*uKnee) are constant for the whole pass, and RCP here would
	   pay for them per fragment. */
	"PARAM p = program.env[0];\n"
	"PARAM q = program.env[1];\n"
	"PARAM texel = program.env[2];\n"
	"PARAM luma = { 0.2126, 0.7152, 0.0722, 0.0 };\n"
	"PARAM kSrgb = { 2.4, 2.4, 2.4, 2.4 };\n"
	"TEMP uv, s, lin, lum, sk, t, b, l;\n"
	/* four-tap box, matching the GLSL's tap positions */
	"MAD uv, texel, { -1.0, -1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX s, uv, texture[0], 2D;\n"
	"MAD uv, texel, {  1.0, -1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD s, s, t;\n"
	"MAD uv, texel, { -1.0,  1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD s, s, t;\n"
	"MAD uv, texel, {  1.0,  1.0, 0.0, 0.0 }, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"ADD s, s, t;\n"
	/* lin = pow(abs(0.25 * sum * encScale), 2.4) - abs() for the same
	   reason the GLSL uses it: POW with a negative base is undefined and
	   at least one driver returns nonsense rather than clamping. */
	"MUL s, s, 0.25;\n"
	"MUL s, s, p.z;\n"
	"ABS s, s;\n"
	"POW lin.x, s.x, kSrgb.x;\n"
	"POW lin.y, s.y, kSrgb.x;\n"
	"POW lin.z, s.z, kSrgb.x;\n"
	"DP3 lum.x, lin, luma;\n"
	/* sk = clamp(lum - thresh + knee, 0, 2*knee); sk = sk*sk * (1/(4*knee)) */
	"SUB sk.x, lum.x, p.x;\n"
	"ADD sk.x, sk.x, p.y;\n"
	"MAX sk.x, sk.x, 0.0;\n"
	"ADD t.x, p.y, p.y;\n"
	"MIN sk.x, sk.x, t.x;\n"
	"MUL sk.x, sk.x, sk.x;\n"
	"MUL sk.x, sk.x, q.y;\n"
	/* b = lin * (max(sk, lum - thresh) / max(lum, 1e-5)) * (1/(1 - thresh)) */
	"SUB t.x, lum.x, p.x;\n"
	"MAX t.x, sk.x, t.x;\n"
	"MAX l.x, lum.x, 0.00001;\n"
	"RCP l.x, l.x;\n"
	"MUL t.x, t.x, l.x;\n"
	"MUL t.x, t.x, p.w;\n"
	"MUL b, lin, t.x;\n"
	/* out = b / (1 + luminance(b)) */
	"DP3 l.x, b, luma;\n"
	"MUL l.x, l.x, q.z;\n"
	"ADD l.x, l.x, 1.0;\n"
	"RCP l.x, l.x;\n"
	"MUL b, b, l.x;\n"
	"MOV b.w, 1.0;\n"
	"MOV result.color, b;\n"
	"END\n";

static const char *hdr_arb_blur_fs_src =
	"!!ARBfp1.0\n"
	"OPTION ARB_precision_hint_nicest;\n"
	/* env[0].xy = direction scaled by texel size, or (0,0) for a copy */
	"PARAM d = program.env[0];\n"
	"TEMP uv, c, t;\n"
	"TEX c, fragment.texcoord[0], texture[0], 2D;\n"
	"MUL c, c, 0.24458;\n"
	"MAD uv, d, 1.36268, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAD c, t, 0.31802, c;\n"
	"MAD uv, d, -1.36268, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAD c, t, 0.31802, c;\n"
	"MAD uv, d, 3.21159, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAD c, t, 0.05717, c;\n"
	"MAD uv, d, -3.21159, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAD c, t, 0.05717, c;\n"
	"MAD uv, d, 5.11234, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAD c, t, 0.00251, c;\n"
	"MAD uv, d, -5.11234, fragment.texcoord[0];\n"
	"TEX t, uv, texture[0], 2D;\n"
	"MAD c, t, 0.00251, c;\n"
	"MOV c.w, 1.0;\n"
	"MOV result.color, c;\n"
	"END\n";
#endif /* !HAVE_OPENGLES */

#ifdef LR_GLSL_PASSES
static const char *hdr_bright_fs_src =
	"#ifdef GL_ES\nprecision highp float;\n#endif\n"
	"varying vec2 vUV;\n"
	"uniform sampler2D uScene;\n"
	"uniform float uThresh;\n"
	"uniform float uBrightKnee;\n"
	"uniform float uKnee;\n"
	/* Decode with a pure 2.4 power, matching RetroArch.

	   The frontend converts SDR core output for an HDR swapchain with
	   pow(abs(sdr.rgb), 2.4) - identically in hdr.frag and
	   hdr_sm5.hlsl.h - and re-encodes with 1/2.4. That is also what
	   BT.1886 specifies, so it is what an HDR display applies to the
	   24-bit signal this mode is meant to be compared against.

	   The inverse-sRGB curve that used to be here differs from it
	   almost entirely in the toe: sRGB is linear below 0.04045, a much
	   shallower approach to black than any power function, so decoded
	   shadows came out 18.5x too bright at code 0.02, 5.2x at 0.05 and
	   2.5x at 0.10, converging by mid grey (1.13x at 0.50) and exact at
	   1.0. Paper white is unaffected either way - only the shape below
	   it changes. On a game built around its shadows that was the most
	   visible remaining difference between 30-bit and 24-bit output,
	   and it made boom3 inconsistent with every other core the frontend
	   renders.

	   abs() rather than max(): parity with the frontend, and the FP16
	   epilogue already clamps its low side. */
	"vec3 srgbToLinear(vec3 c) {\n"
	"  return pow(abs(c), vec3(2.4));\n"
	"}\n"
	"uniform float uEncScale;\n"
	"uniform vec2 uTexel;\n"
	"void main() {\n"
	"  vec3 s0 = texture2D(uScene, vUV + uTexel * vec2(-1.0, -1.0)).rgb;\n"
	"  vec3 s1 = texture2D(uScene, vUV + uTexel * vec2( 1.0, -1.0)).rgb;\n"
	"  vec3 s2 = texture2D(uScene, vUV + uTexel * vec2(-1.0,  1.0)).rgb;\n"
	"  vec3 s3 = texture2D(uScene, vUV + uTexel * vec2( 1.0,  1.0)).rgb;\n"
	"  vec3 lin = srgbToLinear(0.25 * (s0 + s1 + s2 + s3) * uEncScale);\n"
	/* Soft knee instead of a hard threshold.

	   max(lin - t, 0) has a discontinuous derivative at t, so a
	   highlight drifting sub-pixel makes texels cross the threshold
	   and their contribution appears and vanishes between frames. On a
	   saturated source drifting an eighth of a pixel per frame, total
	   extracted energy swung 11% (r=5px) to 20% (r=6px) frame to
	   frame. That is the bloom crawling and pulsing on motion.

	   The knee ramps quadratically across +-uKnee around the
	   threshold, so a texel fades in rather than popping, and rejoins
	   max(l - t, 0) exactly above it. At the retuned operating point
	   the same test gives 6.9% / 8.4% / 2.4% against 11.1% / 20.4% /
	   3.4%, at matched total bloom energy.

	   Weighted on luma, not per channel, so the knee cannot shift hue
	   as a highlight fades in. */
	"  float lum = dot(lin, vec3(0.2126, 0.7152, 0.0722));\n"
	"  float sk = clamp(lum - uThresh + uKnee, 0.0, 2.0 * uKnee);\n"
	"  sk = sk * sk / (4.0 * uKnee);\n"
	"  vec3 b = lin * (max(sk, lum - uThresh) / max(lum, 1e-5)) / (1.0 - uThresh);\n"
	/* Reinhard firefly limiter. Keep it, and do not "simplify" it away
	   after noticing it never fires in 10-bit mode - that observation
	   is correct and the conclusion from it is wrong.

	   In 10-bit mode a scene texel saturates at 1.0, so one blazing
	   texel inside the 4x4 block the taps above average over decodes
	   to 0.022 against a threshold of 0.70. A single-texel firefly
	   cannot reach extraction at all there; the box filter already
	   killed it.

	   With an FP16/FP32 scene and unbounded blending there is no such
	   cap, and it fires exactly as intended: a texel at 50x paper
	   white extracts 2.95 with the limiter against 164 without, a 55x
	   suppression of a single sparkling pixel.

	   Removing it and raising the threshold to compensate also fails
	   on its own terms - energy matches but crawl on mid-size
	   highlights goes from 6.9%% to 20-50%%, because the limiter is
	   damping the same near-threshold swing the knee above targets. */
	"  float l = dot(b, vec3(0.2126, 0.7152, 0.0722));\n"
	"  gl_FragColor = vec4(b / (1.0 + l * uBrightKnee), 1.0);\n"
	"}\n";
#endif /* HAVE_OPENGLES */

/*
   Separable Gaussian, 5 bilinear fetches for a 9-tap kernel
   (offsets/weights are the classic linear-sampling optimization,
   renormalized to sum exactly 1 so a (0,0) direction acts as a pure
   downsample copy - which is how the wide band is seeded from the
   tight band without a dedicated copy program).
*/
/*
   Convolution bloom, downsample stage. The 13-tap filter from Jimenez's
   SIGGRAPH 2014 course notes (the one Call of Duty: Advanced Warfare
   used): a centre tap, a ring of four at +-1 texel and a ring of eight
   at +-2, weights summing to exactly 1. The overlapping inner quad is
   what keeps successive halvings from aliasing the way a plain box
   would - and aliasing at the top of the chain is what shows up as
   bloom crawling when the camera moves.

   uTexel is the SOURCE texel size, so the offsets are in source texels
   while the viewport is the half-size destination.
*/
#ifdef LR_GLSL_PASSES
/* the GLES twin of the first-mip weighted downsample */
static const char *hdr_down_karis_fs_src =
	"#ifdef GL_ES\nprecision highp float;\n#endif\n"
	"varying vec2 vUV;\n"
	"uniform sampler2D uScene;\n"
	"uniform vec2 uTexel;\n"
	"float kw(vec3 c) { return 1.0 / (1.0 + max(c.r, max(c.g, c.b))); }\n"
	"void main() {\n"
	"  vec3 a = texture2D(uScene, vUV + uTexel * vec2(-2.0,  2.0)).rgb;\n"
	"  vec3 b = texture2D(uScene, vUV + uTexel * vec2( 0.0,  2.0)).rgb;\n"
	"  vec3 c = texture2D(uScene, vUV + uTexel * vec2( 2.0,  2.0)).rgb;\n"
	"  vec3 d = texture2D(uScene, vUV + uTexel * vec2(-2.0,  0.0)).rgb;\n"
	"  vec3 e = texture2D(uScene, vUV).rgb;\n"
	"  vec3 f = texture2D(uScene, vUV + uTexel * vec2( 2.0,  0.0)).rgb;\n"
	"  vec3 g = texture2D(uScene, vUV + uTexel * vec2(-2.0, -2.0)).rgb;\n"
	"  vec3 h = texture2D(uScene, vUV + uTexel * vec2( 0.0, -2.0)).rgb;\n"
	"  vec3 i = texture2D(uScene, vUV + uTexel * vec2( 2.0, -2.0)).rgb;\n"
	"  vec3 j = texture2D(uScene, vUV + uTexel * vec2(-1.0,  1.0)).rgb;\n"
	"  vec3 k = texture2D(uScene, vUV + uTexel * vec2( 1.0,  1.0)).rgb;\n"
	"  vec3 l = texture2D(uScene, vUV + uTexel * vec2(-1.0, -1.0)).rgb;\n"
	"  vec3 m = texture2D(uScene, vUV + uTexel * vec2( 1.0, -1.0)).rgb;\n"
	"  vec3 acc = vec3(0.0); float ws = 0.0; float w;\n"
	"  w = kw(a) * 0.03125; acc += a * w; ws += w;\n"
	"  w = kw(b) * 0.06250; acc += b * w; ws += w;\n"
	"  w = kw(c) * 0.03125; acc += c * w; ws += w;\n"
	"  w = kw(d) * 0.06250; acc += d * w; ws += w;\n"
	"  w = kw(e) * 0.12500; acc += e * w; ws += w;\n"
	"  w = kw(f) * 0.06250; acc += f * w; ws += w;\n"
	"  w = kw(g) * 0.03125; acc += g * w; ws += w;\n"
	"  w = kw(h) * 0.06250; acc += h * w; ws += w;\n"
	"  w = kw(i) * 0.03125; acc += i * w; ws += w;\n"
	"  w = kw(j) * 0.12500; acc += j * w; ws += w;\n"
	"  w = kw(k) * 0.12500; acc += k * w; ws += w;\n"
	"  w = kw(l) * 0.12500; acc += l * w; ws += w;\n"
	"  w = kw(m) * 0.12500; acc += m * w; ws += w;\n"
	"  gl_FragColor = vec4(acc / ws, 1.0);\n"
	"}\n";

static const char *hdr_down_fs_src =
	"#ifdef GL_ES\nprecision highp float;\n#endif\n"
	"varying vec2 vUV;\n"
	"uniform sampler2D uScene;\n"
	"uniform vec2 uTexel;\n"
	"void main() {\n"
	"  vec3 a = texture2D(uScene, vUV + uTexel * vec2(-2.0,  2.0)).rgb;\n"
	"  vec3 b = texture2D(uScene, vUV + uTexel * vec2( 0.0,  2.0)).rgb;\n"
	"  vec3 c = texture2D(uScene, vUV + uTexel * vec2( 2.0,  2.0)).rgb;\n"
	"  vec3 d = texture2D(uScene, vUV + uTexel * vec2(-2.0,  0.0)).rgb;\n"
	"  vec3 e = texture2D(uScene, vUV).rgb;\n"
	"  vec3 f = texture2D(uScene, vUV + uTexel * vec2( 2.0,  0.0)).rgb;\n"
	"  vec3 g = texture2D(uScene, vUV + uTexel * vec2(-2.0, -2.0)).rgb;\n"
	"  vec3 h = texture2D(uScene, vUV + uTexel * vec2( 0.0, -2.0)).rgb;\n"
	"  vec3 i = texture2D(uScene, vUV + uTexel * vec2( 2.0, -2.0)).rgb;\n"
	"  vec3 j = texture2D(uScene, vUV + uTexel * vec2(-1.0,  1.0)).rgb;\n"
	"  vec3 k = texture2D(uScene, vUV + uTexel * vec2( 1.0,  1.0)).rgb;\n"
	"  vec3 l = texture2D(uScene, vUV + uTexel * vec2(-1.0, -1.0)).rgb;\n"
	"  vec3 m = texture2D(uScene, vUV + uTexel * vec2( 1.0, -1.0)).rgb;\n"
	"  vec3 o = e * 0.125;\n"
	"  o += (a + c + g + i) * 0.03125;\n"
	"  o += (b + d + f + h) * 0.0625;\n"
	"  o += (j + k + l + m) * 0.125;\n"
	"  gl_FragColor = vec4(o, 1.0);\n"
	"}\n";
#endif /* HAVE_OPENGLES */

/*
   Convolution bloom, upsample stage: a 3x3 tent, weights 1/2/1 2/4/2
   1/2/1 over 16, blended additively into the next larger level.

   A tent rather than the hardware's bilinear tap because a single
   bilinear fetch magnified 2x leaves the low-resolution grid visible as
   diamond-shaped creasing, and that creasing crawls under motion. The
   tent is what makes the accumulated pyramid read as one smooth falloff
   instead of a stack of resampled buffers.

   uRadius scales the tent in source texels. Above 1.0 the levels
   overlap more and the glow spreads wider and softer.
*/
#ifdef LR_GLSL_PASSES
static const char *hdr_up_fs_src =
	"#ifdef GL_ES\nprecision highp float;\n#endif\n"
	"varying vec2 vUV;\n"
	"uniform sampler2D uScene;\n"
	"uniform vec2 uTexel;\n"
	"uniform float uRadius;\n"
	"void main() {\n"
	"  vec2 o = uTexel * uRadius;\n"
	"  vec3 s = texture2D(uScene, vUV + vec2(-o.x, -o.y)).rgb;\n"
	"  s += texture2D(uScene, vUV + vec2( 0.0, -o.y)).rgb * 2.0;\n"
	"  s += texture2D(uScene, vUV + vec2( o.x, -o.y)).rgb;\n"
	"  s += texture2D(uScene, vUV + vec2(-o.x,  0.0)).rgb * 2.0;\n"
	"  s += texture2D(uScene, vUV).rgb * 4.0;\n"
	"  s += texture2D(uScene, vUV + vec2( o.x,  0.0)).rgb * 2.0;\n"
	"  s += texture2D(uScene, vUV + vec2(-o.x,  o.y)).rgb;\n"
	"  s += texture2D(uScene, vUV + vec2( 0.0,  o.y)).rgb * 2.0;\n"
	"  s += texture2D(uScene, vUV + vec2( o.x,  o.y)).rgb;\n"
	"  gl_FragColor = vec4(s * 0.0625, 1.0);\n"
	"}\n";
#endif /* HAVE_OPENGLES */

#ifdef LR_GLSL_PASSES
static const char *hdr_blur_fs_src =
	"#ifdef GL_ES\nprecision highp float;\n#endif\n"
	"varying vec2 vUV;\n"
	"uniform sampler2D uScene;\n"
	"uniform vec2 uDir;\n"   /* texel-size-scaled direction, or 0,0 for copy */
	/* 13-tap Gaussian (sigma 1.631 texels) as 7 bilinear fetches.

	   This was 9 taps, which truncates at 2.45 sigma - where the
	   kernel still carries 4.95% of its centre weight. Convolving
	   anything with a kernel that has a 4.95% discontinuity at its
	   edge leaves a step in the output at exactly that radius, and
	   the glow drops to hard zero past it.

	   In SDR that step is invisible: the source clamps at 1.0, so the
	   rim is at most 0.05. In HDR the source is many multiples of
	   paper white, so the same 4.95% is 0.25x paper white at a 5x
	   source and 2.5x at a 50x source - a bright, hard-edged ring.
	   That is why this reads as an HDR bloom artifact specifically.

	   Confirmed against a 4K capture: the glow around a steam vent
	   fell to exactly 0.0000 at 52 screen pixels from the source. The
	   outermost tap of the wide band sits at 3.23077 texels of a
	   1/16-res buffer, which at 3840 wide is 51.7 pixels.

	   Extending to 13 taps moves the cut to 3.68 sigma, where the
	   weight is 0.115% of centre, so the tail decays 0.44 -> 0.076 ->
	   0.009 -> 0.001 instead of 0.36 -> 0. Two extra fetches per pass
	   on quarter- and sixteenth-res buffers. Same sigma, so the glow
	   radius and total energy are unchanged; only the hard edge goes.

	   Note this does not make the falloff wide or gentle - measured,
	   the tail shape past 13 taps is the Gaussian's own steepness and
	   does not improve with more taps. Bloom that carries far past its
	   source needs more octaves, not a longer kernel. */
	"void main() {\n"
	"  vec3 c = texture2D(uScene, vUV).rgb * 0.24458;\n"
	"  c += texture2D(uScene, vUV + uDir * 1.36268).rgb * 0.31802;\n"
	"  c += texture2D(uScene, vUV - uDir * 1.36268).rgb * 0.31802;\n"
	"  c += texture2D(uScene, vUV + uDir * 3.21159).rgb * 0.05717;\n"
	"  c += texture2D(uScene, vUV - uDir * 3.21159).rgb * 0.05717;\n"
	"  c += texture2D(uScene, vUV + uDir * 5.11234).rgb * 0.00251;\n"
	"  c += texture2D(uScene, vUV - uDir * 5.11234).rgb * 0.00251;\n"
	"  gl_FragColor = vec4(c, 1.0);\n"
	"}\n";
#endif /* HAVE_OPENGLES */

#ifdef LR_GLSL_PASSES
static GLuint hdr_compile( GLenum type, const char *src ) {
#ifndef HAVE_OPENGLES
	/* a desktop context compiles the desktop GLSL of the same pass */
	char *desktop = glsl_translate( src, type == GL_VERTEX_SHADER ? GLSL_STAGE_VERTEX : GLSL_STAGE_FRAGMENT,
			R_GLSLTarget() );
	if ( !desktop ) {
		if ( log_cb ) log_cb( RETRO_LOG_ERROR, "[boom3] HDR shader: no form for this context\n" );
		return 0;
	}
	src = desktop;
#endif
	GLuint sh = glCreateShader( type );
	glShaderSource( sh, 1, &src, NULL );
#ifndef HAVE_OPENGLES
	free( desktop );
#endif
	glCompileShader( sh );
	GLint ok = 0;
	glGetShaderiv( sh, GL_COMPILE_STATUS, &ok );
	if ( !ok ) {
		char msg[512];
		glGetShaderInfoLog( sh, sizeof( msg ), NULL, msg );
		if ( log_cb ) log_cb( RETRO_LOG_ERROR, "[boom3] HDR shader: %s\n", msg );
		glDeleteShader( sh );
		return 0;
	}
	return sh;
}

#ifdef LR_GLSL_PASSES
/* the 24-bit present's program; see hdr_programs_ready */
static bool ldr_program_ready( void ) {
	if ( ldr_prog ) {
		return true;
	}
	static const char vs[] =
		"attribute vec2 aPos;\n"
		"varying vec2 vUV;\n"
		"void main() {\n"
		"  vUV = aPos * 0.5 + 0.5;\n"
		"  gl_Position = vec4(aPos, 0.0, 1.0);\n"
		"}\n";

	static const char fs[] =
		"precision mediump float;\n"
		"varying vec2 vUV;\n"
		"uniform sampler2D uTex;\n"
		"void main() { gl_FragColor = texture2D(uTex, vUV); }\n";

	GLuint v = hdr_compile( GL_VERTEX_SHADER, vs );
	GLuint f = hdr_compile( GL_FRAGMENT_SHADER, fs );

	if ( v && f ) {
		ldr_prog = glCreateProgram();
		glAttachShader( ldr_prog, v );
		glAttachShader( ldr_prog, f );
		glBindAttribLocation( ldr_prog, 0, "aPos" );
		glLinkProgram( ldr_prog );
		R_ProgramBuilt( false );
		ldr_loc_tex = glGetUniformLocation( ldr_prog, "uTex" );
	}

	if ( v )
		glDeleteShader( v );
	if ( f )
		glDeleteShader( f );
	return ldr_prog != 0;
}
#endif
#endif /* HAVE_OPENGLES */

/*
   Give up on the HDR pass for this session.

   Without this, a shader that fails to build leaves hdr_prog at 0 and
   hdr_ensure_target returning false, so hdr_bind_scene never binds the
   scene FBO and the engine draws straight into the frontend's HDR10
   framebuffer - with hdr_output_active still true, so the encoding fold
   and the specular boost stay on while nothing ever expands or
   PQ-encodes them. That is sRGB code values on a PQ swapchain, the
   exact washed-out-and-dim failure this module exists to prevent, plus
   a full shader recompile attempt every frame forever.

   Turning hdr_output_active off instead makes the fold and the boost
   identity, so the frame is at least internally consistent - still
   tone-shifted, because the pixel format was fixed at load and cannot
   change mid-session, but viewable and with a log line saying why. Same
   handling the FBO-incomplete path already had.
*/
static void hdr_fail( const char *why ) {
	if ( log_cb )
		log_cb( RETRO_LOG_ERROR,
				"[boom3] HDR: %s; disabling the HDR pass. Switch Color Format "
				"to 24-bit for correct colors.\n", why );
	hdr_output_active = false;
	particle_resolution_apply();
	hdr_pq_output = false;
	hdr_scrgb_output = false;
	hdr_scrgb_accepted = false;
}

#ifdef LR_ARB_PASSES
/*
===========================================================================
ARB program loading for the HDR chain.

The composite and bloom passes are GLSL today, which means a desktop
build running the ARB2 renderer compiles GLSL for its post chain and ARB
assembly for everything else.  This is the loader for the ARB side of
that split; the programs themselves land in following commits, and the
GLSL sources stay until they do.

There is deliberately no GLSL fallback.  The ARB2 renderer cannot draw a
single interaction without GL_ARB_fragment_program, so a driver that
cannot give us an ARB program here has already failed something much
larger - and a fallback would only ever cover a mistake in our own
program text, while keeping GLSL compiled into every desktop build to do
it.  A refusal drops to the 24-bit path, which is the pre-existing,
well-travelled one.

The check that matters is not "did it compile".  ARB has two tiers of
limits: the virtual ones a program is validated against, and the native
ones the hardware can actually run.  A program over the native limits
loads cleanly, sets no error, and then executes in software - which on a
full-screen pass reads as the core hanging rather than as a bug.  So
GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB is queried explicitly and treated as
a hard failure.
===========================================================================
*/
static bool hdr_arb_available( void ) {
	return glConfig.ARBFragmentProgramAvailable
			&& glConfig.ARBVertexProgramAvailable
			&& qglProgramStringARB != NULL
			&& qglGenProgramsARB != NULL
			&& qglBindProgramARB != NULL
			&& qglProgramEnvParameter4fvARB != NULL;
}

/*
   Loads the whole ARB chain, once, and only reports ready when every
   program in it is up.

   This is one function rather than a load beside each pass because the
   first attempt at it was not: the composite loaded in one place and
   set the "ARB path is live" flag, the pyramid loaded in another and
   was guarded on that same flag being clear.  Whichever ran first
   locked the other out, so the flag said the chain was on ARB while
   three of its five programs were still zero.  Binding program 0 is
   not an error in GL, it just draws with no program - so nothing
   failed, nothing logged, and every live HDR option looked inert
   because the pass consuming their parameters was not the pass
   drawing.
*/
static bool hdr_arb_ready( void );

/* ---- ACES 2.0 resources ----
 *
 * The three hue tables live in one RGBA16 texture on unit 3, and the
 * transform's constants in env registers 10 upward.  Both are rebuilt
 * only when the peak luminance changes, which is a core option rather
 * than a per-frame quantity.
 */
/* Only the vector form of the env setter is resolved in this build, so
 * the four scalars go through a local. */
#define ACES2_ENV( reg, x, y, z, w ) do { \
		const float envv[4] = { (x), (y), (z), (w) }; \
		qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, (reg), envv ); \
	} while ( 0 )

#endif /* !HAVE_OPENGLES */

/* The table and its texture are shared.  Both backends bind the same
 * texture unit, and the GLSL path calls the builder every frame to
 * notice a peak change - so these sit outside the ARB-only region.
 * Left inside it, the GLES build compiles the caller without the
 * callee, which is a link failure on six targets at once and the same
 * mistake this work has already made once. */
static void hdr_aces2_free( void ) {
	hdr_tex_delete( &hdr_aces2_lut );
	if ( hdr_aces2_params ) {
		free( hdr_aces2_params );
		hdr_aces2_params = NULL;
	}
	hdr_tex_delete( &hdr_aces2_gui_tex );
	hdr_aces2_peak = 0.0f;
	hdr_aces2_gui_ready = false;
}

static bool hdr_aces2_build( float peakLuminance ) {
	/* Rec.2020 - the transform lands directly in the composite's output
	 * primaries, which is what lets the gamut matrix after it be fed
	 * identity rows instead of rotating an already-finished colour. */
	/* the display's own primaries when the frontend reported them, else
	 * P3-D65, which most HDR displays are close to */
	const double *rec2020 = hdr_aces2_gamut == 3
			? ( hdr_aces2_display_valid ? hdr_aces2_display_prims : HDR_PRIMS_P3 )
			: hdr_prims[( hdr_aces2_gamut < 0 || hdr_aces2_gamut > 2 ) ? 2 : hdr_aces2_gamut];
	static unsigned short lut[ACES2_LUT_WIDTH * 4];
	static unsigned char  lut8[ACES2_LUT_WIDTH * 4];

	/* A tolerance rather than an exact compare.  The peak arrives from
	 * the frontend every frame, and a value that jitters in its last bit
	 * against an == guard would rebuild three searched tables per frame -
	 * 8.5 ms of them, half a frame at 60 - for a difference far below
	 * anything the tone scale resolves. */
	if ( hdr_aces2_lut && fabsf( hdr_aces2_peak - peakLuminance ) < 0.5f ) {
		return true;
	}
	hdr_aces2_free();

	hdr_aces2_params = (aces2Params_t *)calloc( 1, sizeof( aces2Params_t ) );
	if ( !hdr_aces2_params ) {
		return false;
	}
	ACES2_Init( rec2020, peakLuminance, hdr_aces2_params );
	ACES2_PackHueTables( hdr_aces2_params, lut, hdr_aces2_scales );
	ACES2_BuildGuiInverse( hdr_aces2_params, hdr_aces2_gui );
	hdr_aces2_gui_ready = ( hdr_rolloff_mode == HDR_ROLLOFF_ACES2FULL );

	/* The same table as a texture, for the GUI stage program.  One row,
	 * so the row length is 256 shorts - a multiple of four, which is what
	 * GL_UNPACK_ALIGNMENT wants and what the desaturation atlas famously
	 * was not. */
	if ( hdr_aces2_gui_ready ) {
		unsigned short g16[ACES2_GUI_LUT_SIZE];
		int k;
		for ( k = 0; k < ACES2_GUI_LUT_SIZE; k++ ) {
			float v = hdr_aces2_gui[k];
			if ( v < 0.0f ) v = 0.0f;
			if ( v > 1.0f ) v = 1.0f;
			g16[k] = (unsigned short)( v * 65535.0f + 0.5f );
		}
#ifdef BOOM3_NATIVE_RENDERERS
		if ( LR_NATIVE() ) {
			hdr_tex_delete( &hdr_aces2_gui_tex );
			hdr_aces2_gui_tex = vkb_image_create( ACES2_GUI_LUT_SIZE, 1, 1, 0, VKB_FORMAT_I16,
					VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_CLAMP, 0 );
			if ( hdr_aces2_gui_tex ) {
				vkb_image_upload( hdr_aces2_gui_tex, 0, 0, g16, sizeof( g16 ) );
			} else {
				hdr_aces2_gui_ready = false;
			}
		} else
#endif
		{
		if ( !hdr_aces2_gui_tex ) {
			glGenTextures( 1, &hdr_aces2_gui_tex );
		}
		glActiveTexture( GL_TEXTURE1 );
		glBindTexture( GL_TEXTURE_2D, hdr_aces2_gui_tex );
		while ( glGetError() != GL_NO_ERROR ) {
		}
#ifndef HAVE_OPENGLES
		if ( glCaps.core ) {
			lr_lut_r16( ACES2_GUI_LUT_SIZE, g16 );
		} else {
			glTexImage2D( GL_TEXTURE_2D, 0, GL_LUMINANCE16, ACES2_GUI_LUT_SIZE, 1, 0,
						  GL_LUMINANCE, GL_UNSIGNED_SHORT, g16 );
		}
		if ( glGetError() != GL_NO_ERROR )
#endif
		{
			/* GLES2 again: no sized luminance format, and unsigned
			 * short is not a legal type for the unsized one either -
			 * the fallback has to drop to bytes, not just to the
			 * unsized name.  The same argument as the hue tables
			 * below: eight bits quantises to 0.0039 against a curve
			 * the shader linearly filters anyway, still under half an
			 * 8-bit output step end to end. */
			unsigned char g8[ACES2_GUI_LUT_SIZE];
			for ( k = 0; k < ACES2_GUI_LUT_SIZE; k++ ) {
				g8[k] = (unsigned char)( g16[k] >> 8 );
			}
			while ( glGetError() != GL_NO_ERROR ) {
			}
			glTexImage2D( GL_TEXTURE_2D, 0, GL_LUMINANCE, ACES2_GUI_LUT_SIZE, 1, 0,
						  GL_LUMINANCE, GL_UNSIGNED_BYTE, g8 );
			if ( glGetError() != GL_NO_ERROR ) {
				/* The GUI correction is a refinement on top of a
				 * working transform - losing it should not take the
				 * whole HDR path down with it. */
				glDeleteTextures( 1, &hdr_aces2_gui_tex );
				hdr_aces2_gui_tex = 0;
				hdr_aces2_gui_ready = false;
			}
		}
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		glActiveTexture( GL_TEXTURE0 );
		}
	}

#ifdef BOOM3_NATIVE_RENDERERS
	if ( LR_NATIVE() ) {
		/* the hue tables wrap around, as the texture's S does under GL */
		hdr_aces2_lut = vkb_image_create( ACES2_LUT_WIDTH, 1, 1, 0, VKB_FORMAT_RGBA16,
				VKB_FILTER_LINEAR_NOMIP, VKB_WRAP_REPEAT, 0 );
		if ( !hdr_aces2_lut ) {
			hdr_aces2_free();
			return false;
		}
		vkb_image_upload( hdr_aces2_lut, 0, 0, lut, sizeof( lut ) );
		hdr_aces2_peak = peakLuminance;
		return true;
	}
#endif
	glGenTextures( 1, &hdr_aces2_lut );
	glActiveTexture( GL_TEXTURE3 );
	glBindTexture( GL_TEXTURE_2D, hdr_aces2_lut );
	while ( glGetError() != GL_NO_ERROR ) {
	}
#ifndef HAVE_OPENGLES
	glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA16, ACES2_LUT_WIDTH, 1, 0,
				  GL_RGBA, GL_UNSIGNED_SHORT, lut );
	if ( glGetError() != GL_NO_ERROR )
#endif
	{
		/* GLES2 has no normalised 16-bit texture, and neither does a
		 * desktop driver that refuses the format.  Eight bits is enough
		 * here: the widest channel is the reach, whose quantisation
		 * comes to 0.38 against a table whose resampling already costs
		 * about 0.12 - so this roughly doubles an error that is already
		 * two orders below anything visible, rather than introducing a
		 * new kind of one.  A high/low byte pair would recover the
		 * precision at the cost of a second fetch per pixel, and there
		 * is nothing to spend it on. */
		int i;
		for ( i = 0; i < ACES2_LUT_WIDTH * 4; i++ ) {
			lut8[i] = (unsigned char)( lut[i] >> 8 );
		}
		while ( glGetError() != GL_NO_ERROR ) {
		}
		glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, ACES2_LUT_WIDTH, 1, 0,
					  GL_RGBA, GL_UNSIGNED_BYTE, lut8 );
		if ( glGetError() != GL_NO_ERROR ) {
			hdr_aces2_free();
			glActiveTexture( GL_TEXTURE0 );
			return false;
		}
	}
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	glActiveTexture( GL_TEXTURE0 );

	hdr_aces2_peak = peakLuminance;
	return true;
}
/*
================
HDR_GuiCorrectionActive

The GUI correction table, for surfaces the artist authored in display
space: built when the ACES 2.0 tables are, so the stage programs push the
texel through the transform's inverse ahead of it.  Every other roll-off
has no inverse to offer, and a GUI simply goes through it.
================
*/
bool HDR_GuiCorrectionActive( unsigned int *tex ) {
	if ( !hdr_aces2_gui_ready || hdr_aces2_gui_tex == 0 ) {
		return false;
	}
	*tex = hdr_aces2_gui_tex;
	return true;
}

#ifdef LR_ARB_PASSES

/* The appearance matrices are applied on the CPU as row-vector times
 * matrix, so DP3 wants their COLUMNS; the AP0 to AP1 pair are applied
 * the other way, so those want their rows.  Getting this backwards
 * costs a picture that looks merely wrong rather than broken. */
static void hdr_aces2_env_col( int reg, const double m[9], int col ) {
	ACES2_ENV( reg,
		(float)m[0*3+col], (float)m[1*3+col], (float)m[2*3+col], 0.0f );
}

static void hdr_aces2_env_row( int reg, const double m[9], int row ) {
	ACES2_ENV( reg,
		(float)m[row*3+0], (float)m[row*3+1], (float)m[row*3+2], 0.0f );
}


static void hdr_aces2_set_env( void ) {
	static const double AP0_TO_AP1[9] = {
		 1.4514393161, -0.2365107469, -0.2149285693,
		-0.0765537733,  1.1762296998, -0.0996759265,
		 0.0083161484, -0.0060324498,  0.9977163014 };
	static const double AP1_TO_AP0[9] = {
		 0.6954522414,  0.1406786965,  0.1638690622,
		 0.0447945634,  0.8596711185,  0.0955343182,
		-0.0055258826,  0.0040252103,  1.0015006723 };
	const aces2Params_t *p = hdr_aces2_params;
	int r;

	if ( !p ) {
		return;
	}
	for ( r = 0; r < 3; r++ ) {
		hdr_aces2_env_col( 10 + r, p->input.RGB_to_CAM16_c, r );
		hdr_aces2_env_col( 13 + r, p->input.cone_to_Aab, r );
		hdr_aces2_env_col( 16 + r, p->limit.Aab_to_cone, r );
		hdr_aces2_env_col( 19 + r, p->limit.CAM16_c_to_RGB, r );
		hdr_aces2_env_row( 29 + r, AP0_TO_AP1, r );
		hdr_aces2_env_row( 32 + r, AP1_TO_AP0, r );
	}
	ACES2_ENV( 22,
		(float)p->input.F_L_n, (float)p->input.cz, (float)p->input.inv_cz, (float)p->input.A_w_J );
	ACES2_ENV( 23,
		(float)p->limit.F_L_n, (float)p->limit.cz, (float)p->limit.inv_cz, (float)p->limit.A_w_J );
	ACES2_ENV( 24,
		(float)p->ts.m_2, (float)p->ts.s_2, (float)p->ts.g, (float)p->ts.t_1 );
	ACES2_ENV( 25,
		(float)p->chroma.limit_J_max, (float)p->chroma.model_gamma_inv,
		(float)p->chroma.sat, (float)p->chroma.sat_thr );
	ACES2_ENV( 26,
		(float)p->chroma.compr, (float)p->chroma.chroma_compress_scale,
		(float)p->gamut.mid_J, (float)p->gamut.focus_dist );
	ACES2_ENV( 27,
		(float)p->gamut.lower_hull_gamma_inv, (float)p->ts.forward_limit,
		/* half a texel, so the fetch lands on a texel centre */
		0.5f / (float)ACES2_LUT_WIDTH,
		/* scene exposure from the frontend's paper white */
		hdr_aces2_exposure );
	ACES2_ENV( 28,
		(float)hdr_aces2_scales[0], (float)hdr_aces2_scales[1],
		(float)hdr_aces2_scales[2], (float)hdr_aces2_scales[3] );
}

static bool hdr_arb_load( GLenum target, const char *text, GLuint *out, const char *what ) {
	GLuint id = 0;
	GLint  ofs = -1;
	GLint  native = GL_TRUE;

	*out = 0;

	qglGenProgramsARB( 1, &id );
	if ( id == 0 ) {
		hdr_fail( "could not allocate an ARB program id" );
		return false;
	}

	qglBindProgramARB( target, id );
	qglGetError();
	qglProgramStringARB( target, GL_PROGRAM_FORMAT_ASCII_ARB,
			(GLsizei)strlen( text ), text );
	R_ProgramBuilt( false );

	if ( qglGetError() == GL_INVALID_OPERATION ) {
		const GLubyte *err = qglGetString( GL_PROGRAM_ERROR_STRING_ARB );
		qglGetIntegerv( GL_PROGRAM_ERROR_POSITION_ARB, &ofs );
		if ( log_cb ) {
			log_cb( RETRO_LOG_ERROR, "[boom3] HDR: %s rejected at %d: %s\n",
					what, (int)ofs, err ? (const char *)err : "(no message)" );
		}
		hdr_fail( "an ARB program did not load" );
		return false;
	}

	/* Loaded, no error - but that only means it fits the virtual limits. */
	glGetProgramivARB( target, GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB, &native );
	if ( native != GL_TRUE ) {
		GLint alu = 0, tex = 0, tmp = 0;
		glGetProgramivARB( target, GL_PROGRAM_NATIVE_ALU_INSTRUCTIONS_ARB, &alu );
		glGetProgramivARB( target, GL_PROGRAM_NATIVE_TEX_INSTRUCTIONS_ARB, &tex );
		glGetProgramivARB( target, GL_PROGRAM_NATIVE_TEMPORARIES_ARB, &tmp );
		if ( log_cb ) {
			log_cb( RETRO_LOG_ERROR,
					"[boom3] HDR: %s exceeds this GPU's native limits "
					"(%d ALU, %d TEX, %d temporaries) and would run in "
					"software\n", what, (int)alu, (int)tex, (int)tmp );
		}
		hdr_fail( "an ARB program would not run in hardware" );
		return false;
	}

	*out = id;
	return true;
}

static bool hdr_arb_ready( void ) {
	if ( hdr_arb_pyramid && hdr_arb_comp_mode == hdr_rolloff_mode
			&& hdr_arb_comp_halation == hdr_halation
			&& hdr_arb_comp_chroma == hdr_chroma_ab
			&& hdr_arb_comp_ssaa == hdr_ssaa
			&& hdr_arb_comp_agxlook == hdr_agx_look
			&& hdr_arb_comp_desat == hdr_hl_desat
			&& hdr_arb_comp_pqout == (int)hdr_out_enc()
			&& hdr_arb_comp_expand == (int)( hdr_expand_mode != 0 ) ) {
		return true;
	}

	if ( !hdr_arb_available() ) {
		/* Nothing to load onto and, on this build, no other chain to
		   fall back to - reporting ready would leave hdr_present
		   bailing on its first line every frame, which looks like the
		   scene rendering without its conversion pass: HUD and the
		   brightest highlights survive, everything mid-toned crushes
		   to black.  Say so instead. */
		hdr_fail( "no ARB program support on this context" );
		return false;
	}

	/* The curveless programs are loaded once. */
	if ( !hdr_arb_pyramid ) {
		if ( !hdr_arb_load( GL_VERTEX_PROGRAM_ARB, hdr_arb_vp_src,
					&hdr_arb_vp, "hdr vertex program" )
				|| !hdr_arb_load( GL_FRAGMENT_PROGRAM_ARB, hdr_arb_bright_fs_src,
					&hdr_arb_bright, "bloom bright-pass program" )
				|| !hdr_arb_load( GL_FRAGMENT_PROGRAM_ARB, hdr_arb_blur_fs_src,
					&hdr_arb_blur, "bloom blur program" )
				|| !hdr_arb_load( GL_FRAGMENT_PROGRAM_ARB, hdr_arb_down_fs_src,
					&hdr_arb_down, "bloom downsample program" )
				|| !hdr_arb_load( GL_FRAGMENT_PROGRAM_ARB, hdr_arb_down_karis_fs_src,
					&hdr_arb_down_karis, "bloom first-mip weighted downsample" )
				|| !hdr_arb_load( GL_FRAGMENT_PROGRAM_ARB, hdr_arb_up_fs_src,
					&hdr_arb_up, "bloom upsample program" ) ) {
			return false;
		}
	}

	/* The composite pair carries the roll-off curve, so it is rebuilt
	 * when the option changes.  The old pair is deleted first: without
	 * that, every toggle would strand two program objects, and the
	 * option is a menu item somebody will sit and cycle through. */
	if ( hdr_arb_comp_mode != hdr_rolloff_mode
			|| hdr_arb_comp_halation != hdr_halation
			|| hdr_arb_comp_chroma != hdr_chroma_ab
			|| hdr_arb_comp_ssaa != hdr_ssaa
			|| hdr_arb_comp_agxlook != hdr_agx_look
			|| hdr_arb_comp_desat != hdr_hl_desat
			|| hdr_arb_comp_pqout != (int)hdr_out_enc()
			|| hdr_arb_comp_expand != (int)( hdr_expand_mode != 0 ) ) {
		if ( hdr_arb_comp1 ) {
			GLuint dead[3] = { hdr_arb_comp0, hdr_arb_comp1, hdr_arb_comp2 };
			glDeleteProgramsARB( 3, dead );
			hdr_arb_comp0 = hdr_arb_comp1 = hdr_arb_comp2 = 0;
		}
		if ( !hdr_arb_load( GL_FRAGMENT_PROGRAM_ARB,
					hdr_arb_composite_src( hdr_rolloff_mode, 0 ),
					&hdr_arb_comp0, "hdr composite program (no bloom)" )
				|| !hdr_arb_load( GL_FRAGMENT_PROGRAM_ARB,
					hdr_arb_composite_src( hdr_rolloff_mode, 1 ),
					&hdr_arb_comp1, "hdr composite program (one band)" )
				|| !hdr_arb_load( GL_FRAGMENT_PROGRAM_ARB,
					hdr_arb_composite_src( hdr_rolloff_mode, 2 ),
					&hdr_arb_comp2, "hdr composite program (two bands)" ) ) {
			return false;
		}
		hdr_arb_comp_mode = hdr_rolloff_mode;
		hdr_arb_comp_halation = hdr_halation;
		hdr_arb_comp_chroma = hdr_chroma_ab;
		hdr_arb_comp_ssaa = hdr_ssaa;
		hdr_arb_comp_agxlook = hdr_agx_look;
		hdr_arb_comp_desat = hdr_hl_desat;
		hdr_arb_comp_pqout = (int)hdr_out_enc();
		hdr_arb_comp_expand = (int)( hdr_expand_mode != 0 );

		/* Say what was baked in.  These two are baked into the program
		 * text rather than uploaded, so if a setting is not reaching the
		 * composite this line is where it shows - and if the line never
		 * appears at all, the composite is not running, which is the
		 * other way a display option looks like it does nothing. */
		if ( log_cb ) {
			log_cb( RETRO_LOG_INFO,
					"[boom3] HDR: composite rebuilt - curve %d, halation %d, chromatic %d, ssaa %d\n",
					hdr_rolloff_mode, hdr_halation, hdr_chroma_ab, hdr_ssaa );
		}
	}

	if ( !hdr_arb_pyramid && log_cb ) {
		log_cb( RETRO_LOG_INFO, "[boom3] HDR: post chain on ARB programs\n" );
	}
	hdr_arb_pyramid = true;
	return true;
}
#endif /* !HAVE_OPENGLES */


/* Levels in the convolution pyramid for a given scene size. Level 0 is
   1/4 res and each step halves. Stops before a level would drop under 4
   texels on either axis: upsampling from a 2x1 buffer contributes a flat
   wash rather than a glow, and the tent has nothing left to work with. */
static int hdr_conv_levels( int w, int h ) {
	int n = 0, bw = w / 4, bh = h / 4;
	while ( n < HDR_CONV_MAX && bw >= 4 && bh >= 4 ) {
		n++; bw >>= 1; bh >>= 1;
	}
	return n < 1 ? 1 : n;
}

/* (re)create GL objects for the current context and size; safe to call
   per frame, does work only on change. Context loss zeroes the ids. */
/* The display transform's programs, and the tables they read: built at
 * R_InitOpenGL and at the option change that needs them (GLimp_WarmPrograms),
 * so a frame finds them ready; one built here from a frame is counted. */
static bool hdr_programs_ready( void ) {
#ifdef LR_ARB_PASSES
	if ( !LR_GLSL() ) {
	if ( hdr_rolloff_mode == HDR_ROLLOFF_ACES2FULL ) {
		/* Peak luminance the transform is solved for.  If the tables or
		 * the 16-bit texture cannot be built - GLES has no normalised
		 * 16-bit format - the mode falls back to the ACES 2.0 tone
		 * scale, which is a curve and needs neither. */
		/* Expansion and this transform pull against each other, and the
		 * warning is worth one line at mode-selection because nothing
		 * about the picture says which is happening.
		 *
		 * Expansion exists because the game renders into 0..1 and a
		 * tone curve with a shoulder has nothing to put in the headroom
		 * otherwise.  It fabricates that range with a per-channel
		 * inverse tonemap.  ACES 2.0 wants the range to be real: it is
		 * built for scene-referred input, and this engine can give it
		 * some - multi-pass additive lights on an FP16 target with
		 * unbounded blending accumulate genuinely past 1.0.
		 *
		 * Feeding it fabricated range instead measures badly.  A scene
		 * value of 1.0 comes out at 0.69 rather than 0.46, which is a
		 * choice one could defend, but a saturated red at (1.0, 0.15,
		 * 0.10) has only its red channel lifted - to 2.5 - so the
		 * colour arrives more saturated than the renderer made it, and
		 * the gamut compression then works to undo a distortion that
		 * was introduced a pass earlier.  Mid-tones are untouched
		 * either way: expansion does nothing below its knee. */
		if ( hdr_expand_mode != 0 && !hdr_aces2_warned_expand ) {
			hdr_aces2_warned_expand = true;
			if ( log_cb ) {
				log_cb( RETRO_LOG_INFO,
					"[boom3] HDR: ACES 2.0 with HDR Expansion on - expansion fabricates "
					"scene range per channel, which this transform is built to receive "
					"for real. FP16 scene plus unbounded blending gives it real range; "
					"consider turning expansion off.\n" );
			}
		}

		if ( !hdr_aces2_build( hdr_aces2_wanted_peak > 0.0f ? hdr_aces2_wanted_peak : 1000.0f ) ) {
			if ( log_cb ) {
				log_cb( RETRO_LOG_WARN,
					"[boom3] HDR: ACES 2.0 tables unavailable, using the tone scale\n" );
			}
			hdr_rolloff_mode = HDR_ROLLOFF_ACES2;
		}
	}

	if ( !hdr_arb_ready() ) {
		return false;
	}
	}
#endif
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
	if ( hdr_prog == 0 ) {
		GLuint vs = hdr_compile( GL_VERTEX_SHADER, hdr_vs_src );
		GLuint fs = hdr_compile( GL_FRAGMENT_SHADER, hdr_fs_src );
		if ( !vs || !fs ) {
			if ( vs ) glDeleteShader( vs );
			if ( fs ) glDeleteShader( fs );
			hdr_fail( "composite shader did not compile" );
			return false;
		}
		hdr_prog = glCreateProgram();
		glAttachShader( hdr_prog, vs );
		glAttachShader( hdr_prog, fs );
		glBindAttribLocation( hdr_prog, 0, "aPos" );
		glLinkProgram( hdr_prog );
		R_ProgramBuilt( false );
		glDeleteShader( vs );
		glDeleteShader( fs );
		GLint ok = 0;
		glGetProgramiv( hdr_prog, GL_LINK_STATUS, &ok );
		if ( !ok ) {
			glDeleteProgram( hdr_prog );
			hdr_prog = 0;
			hdr_fail( "composite program did not link" );
			return false;
		}
		hdr_loc_tex   = glGetUniformLocation( hdr_prog, "uScene" );
		hdr_loc_mat   = glGetUniformLocation( hdr_prog, "uGamut" );
		hdr_loc_parms = glGetUniformLocation( hdr_prog, "uParms" );
		hdr_loc_film  = glGetUniformLocation( hdr_prog, "uFilm" );
		hdr_loc_film_lut = glGetUniformLocation( hdr_prog, "uFilmLut" );
		hdr_loc_aces = glGetUniformLocation( hdr_prog, "uAces" );
		hdr_loc_gt = glGetUniformLocation( hdr_prog, "uGt" );
		hdr_loc_film_desat = glGetUniformLocation( hdr_prog, "uFilmDesat" );
		{
			/* ACES 2.0's own uniforms.  Absent from every other mode's
			 * program, so the locations come back -1 and the setter
			 * below skips them - which is why it is safe to look them
			 * up unconditionally. */
			static const char *names[11] = {
				"uInRgbToCam", "uInConeToAab", "uLimAabToCone", "uLimCamToRgb",
				"uInScalars", "uLimScalars", "uTs", "uCc", "uCc2", "uGm", "uLutScale" };
			int k;
			for ( k = 0; k < 11; k++ ) {
				hdr_aces2_loc[k] = glGetUniformLocation( hdr_prog, names[k] );
			}
			hdr_aces2_loc_lut = glGetUniformLocation( hdr_prog, "uLut" );
		}
		hdr_loc_bloomT  = glGetUniformLocation( hdr_prog, "uBloomT" );
		hdr_loc_bloomW  = glGetUniformLocation( hdr_prog, "uBloomW" );
		hdr_loc_bloomAmt= glGetUniformLocation( hdr_prog, "uBloomAmt" );
		hdr_loc_hal    = glGetUniformLocation( hdr_prog, "uHal" );
		hdr_loc_ca     = glGetUniformLocation( hdr_prog, "uCa" );
		hdr_loc_ssaa   = glGetUniformLocation( hdr_prog, "uSsaa" );
		hdr_loc_hldesat = glGetUniformLocation( hdr_prog, "uHlDesat" );
		hdr_loc_outenc = glGetUniformLocation( hdr_prog, "uOutEnc" );
		hdr_loc_bandW   = glGetUniformLocation( hdr_prog, "uBandW" );
		hdr_loc_encScale= glGetUniformLocation( hdr_prog, "uEncScale" );
		hdr_loc_frame   = glGetUniformLocation( hdr_prog, "uFrame" );
		hdr_loc_expand  = glGetUniformLocation( hdr_prog, "uExpand" );
	}
	}
#endif
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
	if ( hdr_prog_bright == 0 && !hdr_bloom_prog_bad ) {
		GLuint vs = hdr_compile( GL_VERTEX_SHADER, hdr_vs_src );
		GLuint fs = hdr_compile( GL_FRAGMENT_SHADER, hdr_bright_fs_src );
		GLuint fs2 = hdr_compile( GL_FRAGMENT_SHADER, hdr_blur_fs_src );
		if ( vs && fs && fs2 ) {
			GLint okB = 0, okL = 0;
			hdr_prog_bright = glCreateProgram();
			glAttachShader( hdr_prog_bright, vs );
			glAttachShader( hdr_prog_bright, fs );
			glBindAttribLocation( hdr_prog_bright, 0, "aPos" );
			glLinkProgram( hdr_prog_bright );
			R_ProgramBuilt( false );
			hdr_prog_blur = glCreateProgram();
			glAttachShader( hdr_prog_blur, vs );
			glAttachShader( hdr_prog_blur, fs2 );
			glBindAttribLocation( hdr_prog_blur, 0, "aPos" );
			glLinkProgram( hdr_prog_blur );
			R_ProgramBuilt( false );
			/*
			   Unlike hdr_prog these two never checked GL_LINK_STATUS.
			   On a link failure the ids are still non-zero, so
			   haveBloom stayed true, glGetUniformLocation returned -1,
			   and the bloom chain drew with an unlinked program -
			   undefined output composited into the frame at up to
			   1.7x amplitude. Bloom is optional, so a failure here
			   disables bloom rather than the whole HDR pass.
			*/
			glGetProgramiv( hdr_prog_bright, GL_LINK_STATUS, &okB );
			glGetProgramiv( hdr_prog_blur,   GL_LINK_STATUS, &okL );
			if ( !okB || !okL ) {
				glDeleteProgram( hdr_prog_bright );
				glDeleteProgram( hdr_prog_blur );
				hdr_prog_bright = hdr_prog_blur = 0;
				hdr_bloom_prog_bad = true;
				if ( log_cb )
					log_cb( RETRO_LOG_WARN, "[boom3] HDR: bloom program did not link; bloom disabled\n" );
			} else {
				hdr_bright_loc_thresh = glGetUniformLocation( hdr_prog_bright, "uThresh" );
				hdr_bright_loc_enc    = glGetUniformLocation( hdr_prog_bright, "uEncScale" );
				hdr_bright_loc_texel  = glGetUniformLocation( hdr_prog_bright, "uTexel" );
				hdr_bright_loc_knee   = glGetUniformLocation( hdr_prog_bright, "uKnee" );
				hdr_bright_loc_ffknee = glGetUniformLocation( hdr_prog_bright, "uBrightKnee" );
				hdr_blur_loc_dir      = glGetUniformLocation( hdr_prog_blur, "uDir" );
			}
		} else {
			hdr_bloom_prog_bad = true;
			if ( log_cb )
				log_cb( RETRO_LOG_WARN, "[boom3] HDR: bloom shader did not compile; bloom disabled\n" );
		}
		if ( vs ) glDeleteShader( vs );
		if ( fs ) glDeleteShader( fs );
		if ( fs2 ) glDeleteShader( fs2 );
	}

	/* Convolution pyramid programs. Built alongside the two-band ones and
	   sharing their failure flag: if either fails the option cannot run,
	   and haveBloom already gates on hdr_bloom_prog_bad. */
	if ( hdr_prog_down == 0 && !hdr_bloom_prog_bad ) {
		GLuint vs  = hdr_compile( GL_VERTEX_SHADER, hdr_vs_src );
		GLuint fsd = hdr_compile( GL_FRAGMENT_SHADER, hdr_down_fs_src );
		GLuint fsdk = hdr_compile( GL_FRAGMENT_SHADER, hdr_down_karis_fs_src );
		GLuint fsu = hdr_compile( GL_FRAGMENT_SHADER, hdr_up_fs_src );
		if ( vs && fsd && fsu ) {
			GLint okD = 0, okU = 0;
			hdr_prog_down = glCreateProgram();
			glAttachShader( hdr_prog_down, vs );
			glAttachShader( hdr_prog_down, fsd );
			glBindAttribLocation( hdr_prog_down, 0, "aPos" );
			glLinkProgram( hdr_prog_down );
			R_ProgramBuilt( false );
			hdr_prog_up = glCreateProgram();
			glAttachShader( hdr_prog_up, vs );
			glAttachShader( hdr_prog_up, fsu );
			glBindAttribLocation( hdr_prog_up, 0, "aPos" );
			glLinkProgram( hdr_prog_up );
			R_ProgramBuilt( false );
			glGetProgramiv( hdr_prog_down, GL_LINK_STATUS, &okD );
			glGetProgramiv( hdr_prog_up,   GL_LINK_STATUS, &okU );
			if ( !okD || !okU ) {
				glDeleteProgram( hdr_prog_down );
				glDeleteProgram( hdr_prog_up );
				hdr_prog_down = hdr_prog_up = 0;
				hdr_bloom_prog_bad = true;
				if ( log_cb )
					log_cb( RETRO_LOG_WARN, "[boom3] HDR: convolution bloom program did not link; bloom disabled\n" );
			} else {
				hdr_down_loc_texel = glGetUniformLocation( hdr_prog_down, "uTexel" );
			if ( fsdk ) {
				hdr_prog_down_karis = glCreateProgram();
				glAttachShader( hdr_prog_down_karis, vs );
				glAttachShader( hdr_prog_down_karis, fsdk );
				glBindAttribLocation( hdr_prog_down_karis, 0, "aPos" );
				glLinkProgram( hdr_prog_down_karis );
				R_ProgramBuilt( false );
				hdr_down_k_loc_texel = glGetUniformLocation( hdr_prog_down_karis, "uTexel" );
				glDeleteShader( fsdk );
			}
				hdr_up_loc_texel   = glGetUniformLocation( hdr_prog_up, "uTexel" );
				hdr_up_loc_radius  = glGetUniformLocation( hdr_prog_up, "uRadius" );
			}
		} else {
			hdr_bloom_prog_bad = true;
			if ( log_cb )
				log_cb( RETRO_LOG_WARN, "[boom3] HDR: convolution bloom shader did not compile; bloom disabled\n" );
		}
		if ( vs )  glDeleteShader( vs );
		if ( fsd ) glDeleteShader( fsd );
		if ( fsu ) glDeleteShader( fsu );
	}
	}
#endif

	return true;
}

static bool hdr_ensure_target( int w, int h ) {
	if ( !hdr_programs_ready() ) {
		return false;
	}
	/* Everything from here down builds framebuffers and textures, which
	   both backends need.  It ended up inside the GLES-only region when
	   the GLSL program creation above it was gated: the desktop build
	   then had no scene target at all, hdr_fbo stayed zero, hdr_present
	   returned on its first line, and the screen was black with nothing
	   to log. */
	const bool resized = w != hdr_w || h != hdr_h;
	if ( !hdr_inplace && ( hdr_fbo == 0 || resized ) ) {
		if ( hdr_tex ) glDeleteTextures( 1, &hdr_tex );
		if ( hdr_depth ) scene_depth_delete( &hdr_depth );
		if ( hdr_fbo ) glDeleteFramebuffers( 1, &hdr_fbo );
		glGenTextures( 1, &hdr_tex );
		glBindTexture( GL_TEXTURE_2D, hdr_tex );
		/*
		   Precision selection. RGB10_A2: 10-bit gamma-domain steps at
		   every additive light pass. RGBA16F: per-pass write
		   quantization effectively disappears (11-bit mantissa near
		   1.0, far denser near 0), and together with the unclamped
		   epilogue the accumulation ceiling disappears with it - no
		   encoding fold needed, no darks cost.
		*/
		if ( hdr_fp32_scene )
			glTexImage2D( GL_TEXTURE_2D, 0, 0x8814 /* GL_RGBA32F */, w, h, 0, GL_RGBA,
					GL_FLOAT, NULL );
		else if ( hdr_fp16_scene )
			glTexImage2D( GL_TEXTURE_2D, 0, 0x881A /* GL_RGBA16F */, w, h, 0, GL_RGBA,
					0x140B /* GL_HALF_FLOAT */, NULL );
		else
			glTexImage2D( GL_TEXTURE_2D, 0, GL_RGB10_A2, w, h, 0, GL_RGBA,
					GL_UNSIGNED_INT_2_10_10_10_REV, NULL );
		/* the scene texture is sampled with bilinear taps by the bright
		   pass and 1:1 by the composite - LINEAR serves both */
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		glGenFramebuffers( 1, &hdr_fbo );
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_fbo );
		glFramebufferTexture2D( RARCH_GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
				GL_TEXTURE_2D, hdr_tex, 0 );
		/* the engine needs depth AND stencil (stencil shadow volumes) */
		hdr_depth = scene_depth_attach( w, h );
		if ( glCheckFramebufferStatus( RARCH_GL_FRAMEBUFFER ) != GL_FRAMEBUFFER_COMPLETE ) {
			/* release what we just built: the ids are non-zero and
			   hdr_w/hdr_h are still stale, so leaving them behind
			   hands a later context-loss handler objects it will
			   either double-manage or leak outright */
			glBindFramebuffer( RARCH_GL_FRAMEBUFFER, 0 );
			glDeleteFramebuffers( 1, &hdr_fbo );
			scene_depth_delete( &hdr_depth );
			glDeleteTextures( 1, &hdr_tex );
			hdr_fbo = hdr_depth = hdr_tex = 0;
			hdr_fail( "scene FBO incomplete" );
			return false;
		}
	}
	/* bloom chain: [0,1] at 1/4 res, [2,3] at 1/16 */
	if ( hdr_bloom_fbo[0] == 0 || resized ) {
		{
			/*
			   The bright pass writes LINEAR light here, so the target's
			   encoding matters more than its nominal bit depth.
			   RGB10_A2 is a UNORM: uniform absolute steps, therefore
			   poor relative precision exactly where bloom lives. After
			   the threshold subtract, the firefly clamp and two
			   Gaussians, typical values sit under 0.05, where 10-bit
			   linear leaves ~50 distinct levels - which the composite
			   then multiplies by up to 1.7 and adds, landing as
			   contouring in the haze around lamps.

			   R11F_G11F_B10F is the right target: same 32 bits per
			   texel as RGB10_A2, float encoding so the precision
			   follows the data, no alpha (the passes write 1.0 and
			   nothing reads it), core in GL 3.0 and GLES 3.0 and
			   colour-renderable in both.

			   Renderability is not guaranteed on every GLES3 driver
			   without EXT_color_buffer_float, so try it, check, and
			   fall back to the scene's own format - and if that fails
			   too, disable bloom rather than the whole HDR pass. These
			   four framebuffers previously had no completeness check at
			   all.
			*/
			GLenum tryInt[2], tryFmt[2], tryType[2];
			int attempt, i;

			tryInt[0]  = 0x8C3A;        /* GL_R11F_G11F_B10F */
			tryFmt[0]  = GL_RGB;
			tryType[0] = 0x140B;        /* GL_HALF_FLOAT */

			if ( hdr_fp32_scene ) {
				tryInt[1] = 0x8814; tryFmt[1] = GL_RGBA; tryType[1] = GL_FLOAT;
			} else if ( hdr_fp16_scene ) {
				tryInt[1] = 0x881A; tryFmt[1] = GL_RGBA; tryType[1] = 0x140B;
			} else {
				tryInt[1] = GL_RGB10_A2; tryFmt[1] = GL_RGBA;
				tryType[1] = GL_UNSIGNED_INT_2_10_10_10_REV;
			}

			hdr_bloom_tex_bad = true;
			for ( attempt = 0; attempt < 2 && hdr_bloom_tex_bad; attempt++ ) {
				bool allOk = true;
				for ( i = 0; i < 4; i++ ) {
					int bw = ( i < 2 ) ? w / 4 : w / 16;
					int bh = ( i < 2 ) ? h / 4 : h / 16;
					if ( bw < 1 ) bw = 1;
					if ( bh < 1 ) bh = 1;
					if ( hdr_bloom_tex[i] ) glDeleteTextures( 1, &hdr_bloom_tex[i] );
					if ( hdr_bloom_fbo[i] ) glDeleteFramebuffers( 1, &hdr_bloom_fbo[i] );
					hdr_bloom_tex[i] = hdr_bloom_fbo[i] = 0;
					glGenTextures( 1, &hdr_bloom_tex[i] );
					glBindTexture( GL_TEXTURE_2D, hdr_bloom_tex[i] );
					glTexImage2D( GL_TEXTURE_2D, 0, tryInt[attempt], bw, bh, 0,
							tryFmt[attempt], tryType[attempt], NULL );
					glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
					glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
					glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
					glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
					glGenFramebuffers( 1, &hdr_bloom_fbo[i] );
					glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_bloom_fbo[i] );
					glFramebufferTexture2D( RARCH_GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
							GL_TEXTURE_2D, hdr_bloom_tex[i], 0 );
					if ( glCheckFramebufferStatus( RARCH_GL_FRAMEBUFFER )
							!= GL_FRAMEBUFFER_COMPLETE ) {
						allOk = false;
						break;
					}
				}
				for ( i = 0; allOk && i < HDR_CONV_MAX; i++ ) {
					int bw = ( w / 4 ) >> i, bh = ( h / 4 ) >> i;
					if ( bw < 1 ) bw = 1;
					if ( bh < 1 ) bh = 1;
					if ( hdr_conv_tex[i] ) glDeleteTextures( 1, &hdr_conv_tex[i] );
					if ( hdr_conv_fbo[i] ) glDeleteFramebuffers( 1, &hdr_conv_fbo[i] );
					hdr_conv_tex[i] = hdr_conv_fbo[i] = 0;
					glGenTextures( 1, &hdr_conv_tex[i] );
					glBindTexture( GL_TEXTURE_2D, hdr_conv_tex[i] );
					glTexImage2D( GL_TEXTURE_2D, 0, tryInt[attempt], bw, bh, 0,
							tryFmt[attempt], tryType[attempt], NULL );
					glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
					glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
					glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
					glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
					glGenFramebuffers( 1, &hdr_conv_fbo[i] );
					glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_conv_fbo[i] );
					glFramebufferTexture2D( RARCH_GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
							GL_TEXTURE_2D, hdr_conv_tex[i], 0 );
					if ( glCheckFramebufferStatus( RARCH_GL_FRAMEBUFFER )
							!= GL_FRAMEBUFFER_COMPLETE ) {
						allOk = false;
						break;
					}
				}
				if ( allOk )
					hdr_bloom_tex_bad = false;
				else if ( log_cb )
					log_cb( RETRO_LOG_WARN, "[boom3] HDR: bloom target 0x%04X not renderable%s\n",
							(unsigned)tryInt[attempt],
							attempt == 0 ? ", falling back to the scene format" : "; bloom disabled" );
			}
			if ( hdr_bloom_tex_bad ) {
				for ( i = 0; i < 4; i++ ) {
					if ( hdr_bloom_tex[i] ) glDeleteTextures( 1, &hdr_bloom_tex[i] );
					if ( hdr_bloom_fbo[i] ) glDeleteFramebuffers( 1, &hdr_bloom_fbo[i] );
					hdr_bloom_tex[i] = hdr_bloom_fbo[i] = 0;
				}
				for ( i = 0; i < HDR_CONV_MAX; i++ ) {
					if ( hdr_conv_tex[i] ) glDeleteTextures( 1, &hdr_conv_tex[i] );
					if ( hdr_conv_fbo[i] ) glDeleteFramebuffers( 1, &hdr_conv_fbo[i] );
					hdr_conv_tex[i] = hdr_conv_fbo[i] = 0;
				}
			}
		}
		hdr_w = w;
		hdr_h = h;
	}
	return true;
}

/* bind the scene target as the engine's render destination */
static bool ldr_ensure_target( int w, int h ) {
	if ( ldr_fbo && ldr_w == w && ldr_h == h )
		return true;
	if ( ldr_fbo ) {
		glDeleteFramebuffers( 1, &ldr_fbo );
		glDeleteTextures( 1, &ldr_tex );
		scene_depth_delete( &ldr_depth );
		ldr_fbo = ldr_tex = ldr_depth = 0;
		ldr_w = ldr_h = 0;
	}
	glGenTextures( 1, &ldr_tex );
	glBindTexture( GL_TEXTURE_2D, ldr_tex );
#ifdef HAVE_OPENGLES
	/* GLES2 has no sized GL_RGBA8 internal format token */
	glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
			GL_UNSIGNED_BYTE, NULL );
#else
	glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA,
			GL_UNSIGNED_BYTE, NULL );
#endif
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	glGenFramebuffers( 1, &ldr_fbo );
	glBindFramebuffer( RARCH_GL_FRAMEBUFFER, ldr_fbo );
	glFramebufferTexture2D( RARCH_GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			GL_TEXTURE_2D, ldr_tex, 0 );
	ldr_depth = scene_depth_attach( w, h );
	if ( glCheckFramebufferStatus( RARCH_GL_FRAMEBUFFER ) != GL_FRAMEBUFFER_COMPLETE ) {
		glDeleteFramebuffers( 1, &ldr_fbo );
		glDeleteTextures( 1, &ldr_tex );
		scene_depth_delete( &ldr_depth );
		ldr_fbo = ldr_tex = ldr_depth = 0;
		return false;
	}
	ldr_w = w;
	ldr_h = h;
	return true;
}

/* One place applies a supersample change, whichever side asked for it:
 * the core option, or the in-game menu writing r_multiSamples. */
bool ssaa_push_cvar = false;   /* declared above update_variables */
static void ssaa_apply( int want ) {
	if ( want == hdr_ssaa )
		return;
	hdr_ssaa = want;
	particle_resolution_apply();
	if ( want == 1 )
		ldr_destroy_target();   /* ~130MB at 4K; not worth holding */
#ifdef BOOM3_VR
	/* the eyes render at 1x whatever the choice; leaving VR applies it */
	if ( vr_active )
		return;
#endif
	/* the engine's render size follows; the scene target follows on the
	 * next bind via its own size check */
	glConfig.vidWidth  = scr_width * hdr_ssaa;
	glConfig.vidHeight = scr_height * hdr_ssaa;
	glConfig.winWidth  = scr_width * hdr_ssaa;
	glConfig.winHeight = scr_height * hdr_ssaa;
}

/* Called once per swap, with the engine alive.  The retail menu's
 * Antialiasing row writes r_multiSamples directly, repurposed to mean
 * supersampling; this keeps the cvar, the core option and the applied
 * state agreeing whichever one moved.  Anything but 0 or 2 in the cvar
 * - an old config's 8x, say - is normalised first, so the menu, which
 * matches the cvar against its value list, never shows a stale rung. */
static void ssaa_reconcile( void ) {
	int cv, want;

	if ( !glConfig.isInitialized )
		return;
	cv = r_multiSamples.GetInteger();
	if ( cv != 0 && cv != 2 ) {
		cv = ( cv >= 2 ) ? 2 : 0;
		r_multiSamples.SetInteger( cv );
	}
	if ( ssaa_push_cvar ) {
		/* the core option moved last; the cvar follows */
		ssaa_push_cvar = false;
		r_multiSamples.SetInteger( hdr_ssaa == 2 ? 2 : 0 );
		return;
	}
	want = ( cv == 2 ) ? 2 : 1;
	if ( want != hdr_ssaa ) {
		/* the menu moved last; the state and the core option follow */
		struct retro_variable var;
		ssaa_apply( want );
		var.key = "doom_hdr_ssaa";
		var.value = ( want == 2 ) ? "2x2" : "disabled";
		environ_cb( RETRO_ENVIRONMENT_SET_VARIABLE, &var );
	}
}

static void ldr_destroy_target( void ) {
	if ( ldr_fbo ) glDeleteFramebuffers( 1, &ldr_fbo );
	if ( ldr_tex ) glDeleteTextures( 1, &ldr_tex );
	if ( ldr_depth ) scene_depth_delete( &ldr_depth );
	ldr_fbo = ldr_tex = ldr_depth = 0;
	ldr_w = ldr_h = 0;
#ifdef LR_GLSL_PASSES
	if ( ldr_prog ) glDeleteProgram( ldr_prog );
	ldr_prog = 0;
	ldr_loc_tex = -1;
#endif
}

/* The frontend framebuffer's colour texture, when the scene can be drawn
 * into it and transformed in place: a float texture, and a texture
 * barrier to draw it onto itself with.  0 otherwise. */
static GLuint hdr_inplace_texture( GLuint fbo ) {
	GLint type = 0, name = 0, component = 0;
	if ( !hdr_texture_barrier_probed ) {
		hdr_texture_barrier_probed = 1;
		hdr_texture_barrier = (void (*)( void ))hw_render.get_proc_address( "glTextureBarrier" );
		if ( !hdr_texture_barrier )
			hdr_texture_barrier = (void (*)( void ))hw_render.get_proc_address( "glTextureBarrierNV" );
	}
	if ( !hdr_texture_barrier )
		return 0;
	glBindFramebuffer( RARCH_GL_FRAMEBUFFER, fbo );
	glGetFramebufferAttachmentParameteriv( RARCH_GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			0x8CD0 /* GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE */, &type );
	if ( type != GL_TEXTURE )
		return 0;
	glGetFramebufferAttachmentParameteriv( RARCH_GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			0x8CD1 /* GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME */, &name );
	glGetFramebufferAttachmentParameteriv( RARCH_GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			0x8211 /* GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE */, &component );
	if ( component != GL_FLOAT || name == 0 )
		return 0;
	return (GLuint)name;
}

static void hdr_bind_scene( void ) {
#if defined(BOOM3_VR)
	if ( vr_active ) { VR_BindTargetForView( 0 ); return; }
#endif

	core_view_fbo = (GLuint)hw_render.get_current_framebuffer();
	if ( !hdr_output_active ) {
		/* 24-bit supersampling renders into its own target; everything
		 * else in 24-bit renders into the frontend's, which is the one it
		 * names now: it can be another one from a frame to the next, and
		 * is where a session of several consoles gives each its own */
		if ( hdr_ssaa == 2
				&& ldr_ensure_target( scr_width * 2, scr_height * 2 ) )
			core_view_fbo = ldr_fbo;
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, core_view_fbo );
		return;
	}
	{
		const GLuint tex = ( hdr_scrgb_output && hdr_ssaa == 1 && hdr_chroma_ab == 0 )
				? hdr_inplace_texture( core_view_fbo ) : 0;
		if ( tex != 0 ) {
			if ( !hdr_inplace ) {
				/* the scene target has no further use */
				if ( hdr_tex ) glDeleteTextures( 1, &hdr_tex );
				if ( hdr_depth ) scene_depth_delete( &hdr_depth );
				if ( hdr_fbo ) glDeleteFramebuffers( 1, &hdr_fbo );
				hdr_fbo = hdr_depth = hdr_tex = 0;
				hdr_inplace = true;
				if ( log_cb )
					log_cb( RETRO_LOG_INFO, "[boom3] HDR: the scene draws into the frontend's surface and the display transform runs on it in place\n" );
			}
			hdr_inplace_tex = tex;
			hdr_ensure_target( scr_width, scr_height );
			glBindFramebuffer( RARCH_GL_FRAMEBUFFER, core_view_fbo );
			return;
		}
		hdr_inplace = false;
	}
	if ( !hdr_ensure_target( scr_width * hdr_ssaa, scr_height * hdr_ssaa ) )
		return;
	glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_fbo );
	core_view_fbo = hdr_fbo;
}

GLuint GLimp_ViewFramebuffer( void ) {
	return core_view_fbo;
}

/* The programs the frame paths otherwise build at first use: the display
 * transform's when HDR output is on, the 24-bit present's, the VR layer's.
 * Each ready function is a no-op once its program exists, so this runs at
 * R_InitOpenGL and at every option change. */
#ifdef BOOM3_NATIVE_RENDERERS
static void hdr_vk_warm( void );
#endif

void GLimp_WarmPrograms( void ) {
#ifdef BOOM3_NATIVE_RENDERERS
	if ( LR_NATIVE() ) {
		hdr_vk_warm();
		return;
	}
#endif
	if ( hdr_output_active )
		hdr_programs_ready();
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() )
		ldr_program_ready();
#endif
#if defined(BOOM3_VR) && defined(HAVE_OPENGLES3)
	vr_layer_program_ready();
#endif
}

/* The view framebuffer's depth as a texture, and its size, when the core
 * owns that framebuffer and its depth is a texture; 0 otherwise. */
GLuint GLimp_ViewDepthTexture( int *width, int *height ) {
#ifndef HAVE_OPENGLES
	if ( core_view_fbo != 0 && core_view_fbo == hdr_fbo && hdr_depth != 0 ) {
		*width = hdr_w;
		*height = hdr_h;
		return hdr_depth;
	}
	if ( core_view_fbo != 0 && core_view_fbo == ldr_fbo && ldr_depth != 0 ) {
		*width = ldr_w;
		*height = ldr_h;
		return ldr_depth;
	}
#endif
	*width = *height = 0;
	return 0;
}

/* The end of a 3D view: every 3D view clears depth and stencil when it
 * starts and nothing reads them after it ends, so a tiled GPU need not
 * write them back to memory. */
void GLimp_EndView3D( void ) {
#ifdef HAVE_OPENGLES
	gles_invalidate( core_view_fbo, false, true );
#endif
}

/* the 24-bit downsample: one LINEAR tap per output pixel at the centre
 * of its 2x2, the exact box average */
static void ldr_present( GLuint dstFbo )
{
	if ( hdr_output_active || hdr_ssaa != 2 || ldr_fbo == 0 )
		return;
	glBindFramebuffer( RARCH_GL_FRAMEBUFFER, dstFbo );
#ifdef HAVE_OPENGLES
	/* about to be covered by one opaque quad: nothing of it is kept */
	gles_invalidate( dstFbo, true, true );
#endif
	glViewport( 0, 0, scr_width, scr_height );
#if defined(BOOM3_VR)
	quad_draw( ldr_tex, false );
#else
	glDisable( GL_DEPTH_TEST );
	glDisable( GL_BLEND );
	glDisable( GL_CULL_FACE );
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
	ldr_program_ready();

	if ( ldr_prog ) {
		glUseProgram( ldr_prog );
		glActiveTexture( GL_TEXTURE0 );
		glBindTexture( GL_TEXTURE_2D, ldr_tex );
		if ( ldr_loc_tex >= 0 )
			glUniform1i( ldr_loc_tex, 0 );
		lr_present_geometry( true );
		glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );
		glDisableVertexAttribArray( 0 );
		glUseProgram( 0 );
	}
	} else
#endif
	{
#ifdef LR_ARB_PASSES
	if ( qglBindProgramARB ) {
		glDisable( GL_FRAGMENT_PROGRAM_ARB );
		glDisable( GL_VERTEX_PROGRAM_ARB );
	}
	glActiveTexture( GL_TEXTURE1 );
	glDisable( GL_TEXTURE_2D );
	glActiveTexture( GL_TEXTURE0 );
	glEnable( GL_TEXTURE_2D );
	glBindTexture( GL_TEXTURE_2D, ldr_tex );
	qglTexEnvi( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE );
	qglMatrixMode( GL_PROJECTION );
	qglPushMatrix();
	qglLoadIdentity();
	qglMatrixMode( GL_MODELVIEW );
	qglPushMatrix();
	qglLoadIdentity();
	qglColor4f( 1.f, 1.f, 1.f, 1.f );
	qglBegin( GL_QUADS );
	qglTexCoord2f( 0.f, 0.f ); qglVertex2f( -1.f, -1.f );
	qglTexCoord2f( 1.f, 0.f ); qglVertex2f(  1.f, -1.f );
	qglTexCoord2f( 1.f, 1.f ); qglVertex2f(  1.f,  1.f );
	qglTexCoord2f( 0.f, 1.f ); qglVertex2f( -1.f,  1.f );
	qglEnd();
	qglMatrixMode( GL_PROJECTION );
	qglPopMatrix();
	qglMatrixMode( GL_MODELVIEW );
	qglPopMatrix();
	glDisable( GL_TEXTURE_2D );
#endif
	}
#endif
}

/* the primaries the surface is read in: PQ is Rec.2020, scRGB and the
 * SDR surface Rec.709 */
static const double *hdr_output_prims( void ) {
	return ( hdr_pq_output && !hdr_scrgb_output ) ? HDR_PRIMS_2020 : HDR_PRIMS_709;
}

/* linear RGB in some primaries to the output's, column-major as
 * glUniformMatrix3fv and the Vulkan block take it */
static void hdr_to_output( const double from[8], float out[9] ) {
	double m[9];
	int i;
	if ( !ACES2_PrimariesMatrix( from, hdr_output_prims(), m ) ) {
		for ( i = 0; i < 9; i++ ) {
			out[i] = ( i % 4 == 0 ) ? 1.0f : 0.0f;
		}
		return;
	}
	for ( i = 0; i < 9; i++ ) {
		out[i] = (float)m[i];
	}
}

/* ACES 2.0 lands in the gamut it was told to limit to; this takes that
 * to the output's primaries */
static const float *hdr_aces2_to_output( void ) {
	static float m[9];
	const double *from;
	switch ( hdr_aces2_gamut ) {
	case 0:  from = HDR_PRIMS_709; break;
	case 1:  from = HDR_PRIMS_P3; break;
	case 3:  from = hdr_aces2_display_valid ? hdr_aces2_display_prims : HDR_PRIMS_P3; break;
	default: from = HDR_PRIMS_2020; break;
	}
	hdr_to_output( from, m );
	return m;
}

/* The display the frontend reports, for the limiting gamut: new
 * primaries re-solve the tables. */
static void hdr_aces2_set_display( const hdr_frontend_t *fe ) {
	int i;
	if ( !fe->displayKnown ) {
		if ( hdr_aces2_display_valid ) {
			hdr_aces2_display_valid = false;
			hdr_aces2_peak = 0.0f;
		}
		return;
	}
	if ( hdr_aces2_display_valid ) {
		for ( i = 0; i < 8; i++ ) {
			if ( fabs( fe->displayPrims[i] - hdr_aces2_display_prims[i] ) > 1e-6 ) {
				break;
			}
		}
		if ( i == 8 ) {
			return;
		}
	}
	{
		/* degenerate chromaticities are no display */
		double m[9];
		if ( !ACES2_PrimariesMatrix( fe->displayPrims, HDR_PRIMS_2020, m ) ) {
			hdr_aces2_display_valid = false;
			hdr_aces2_peak = 0.0f;
			return;
		}
	}
	for ( i = 0; i < 8; i++ ) {
		hdr_aces2_display_prims[i] = fe->displayPrims[i];
	}
	hdr_aces2_display_valid = true;
	hdr_aces2_peak = 0.0f;
}

/* ACES stretch for the current headroom.
 *
 * The curve's asymptote is (2.51/2.43) and it is normalised by aces(1)
 * so that diffuse white lands on paper white.  That pins its ceiling at
 * 1.285 x paper white no matter how much headroom the display has - at
 * H = 4 more than two thirds of the range is unreachable, which is why
 * a bright light could never look brighter than a moderately bright
 * one.  Reinhard did not have this problem; it is built from H.
 *
 * Scaling the input by x and renormalising by 1/aces(x) keeps unity at
 * v = 1 and moves the asymptote to (2.51/2.43)/aces(x).  Solving
 * aces(x) = (2.51/2.43)/H puts the asymptote exactly on H.  Monotonic
 * in x, so a bisection converges in a few dozen steps and this runs
 * once per present, not per pixel.
 */
/* Base curves, each normalised so paper white lands on paper white. */
static double hdr_curve_aces( double v ) {
	const double n = v * ( 2.51 * v + 0.03 ) / ( v * ( 2.43 * v + 0.59 ) + 0.14 );
	return n * 1.2440945;
}

static double hdr_curve_hejl( double v ) {
	/* Hejl and Burgess-Dawson.  The published form bakes in a display
	 * gamma, which this pipeline must not have - it works in linear
	 * light and encodes PQ at the end - so the 2.2 is undone here. */
	const double x = v > 0.004 ? v - 0.004 : 0.0;
	const double n = ( x * ( 6.2 * x + 0.5 ) ) / ( x * ( 6.2 * x + 1.7 ) + 0.06 );
	return pow( n, 2.2 ) * 1.4629683;
}

/* The 1990s perceptual operators.
 *
 * These were written to map scene luminance onto a CRT of known peak
 * brightness, with a viewer adaptation term.  This pipeline fixes paper
 * white instead, so the adaptation constants divide out and what is
 * left is the shape each model actually imposes.  That is worth stating
 * plainly rather than hiding: Tumblin-Rushmeier becomes a power law,
 * and Ward becomes the identity - its whole contribution was choosing a
 * linear scale factor, and normalisation chooses one for us.  Ward is
 * still worth having as the honest "no curve at all" entry.
 *
 * Ferwerda is deliberately absent.  Under a fixed adaptation its
 * threshold-versus-intensity model reduces to the same linear scaling
 * as Ward, so it would be a second name for an entry already here.
 */
/* GT's derived constants, and the factor that pins paper white.
 *
 * l0, S0, S1 and C2 all follow from the toe and the linear length, so
 * changing either moves the whole curve; the normalisation has to be
 * re-solved with them or paper white drifts as the sliders move. */
static void hdr_gt_params( double m, double l, double *l0, double *S0,
						   double *S1, double *C2 ) {
	*l0 = ( ( 1.0 - m ) * l );
	*S0 = m + *l0;
	*S1 = m + *l0;
	*C2 = 1.0 / ( 1.0 - *S1 );
}

static double hdr_curve_gt_at( double v, double m, double l ) {
	double l0, S0, S1, C2, t, w0, w1, w2, T, S, L;

	hdr_gt_params( m, l, &l0, &S0, &S1, &C2 );
	t = v / m;
	if ( t > 1.0 ) t = 1.0; else if ( t < 0.0 ) t = 0.0;
	w0 = 1.0 - ( t * t * ( 3.0 - 2.0 * t ) );
	w2 = ( v >= S0 ) ? 1.0 : 0.0;
	w1 = 1.0 - w0 - w2;
	T  = m * pow( ( v > 0.0 ? v : 0.0 ) / m, 1.33 );
	S  = 1.0 - ( 1.0 - S1 ) * exp( -C2 * ( v - S0 ) );
	L  = v;
	return T * w0 + L * w1 + S * w2;
}

static double hdr_gt_norm( void ) {
	const double f = hdr_curve_gt_at( 1.0, hdr_gt_toe, hdr_gt_shoulder );
	return f > 1e-6 ? 1.0 / f : 1.0;
}

static double hdr_curve_filmiclog( double v ) {
	/* Sobotka's Filmic approach: encode to log across the same exposure
	 * range Blender's Filmic uses - about -12.47 to +4.03 stops - and
	 * put a contrast sigmoid on the encoded value, pivoted where mid
	 * grey lands.  The 2.2 comes back out because the sigmoid produces
	 * a display-referred value and this pipeline is linear.
	 *
	 * Named for what it is.  Blender's Filmic look is defined by a
	 * baked lookup table shipped with its config, not by a closed form;
	 * without those coefficients this is the same construction with a
	 * sigmoid in place of the table, which is a different curve.
	 * Calling it "Filmic Blender" would be borrowing a name for
	 * something that does not match it. */
	const double mn = -12.473931188, mx = 4.026068811;
	const double t0 = 0.6060791;   /* where 0.18 encodes to */
	const double k  = 8.0;
	double t, sg;

	t = ( log( v > 1e-10 ? v : 1e-10 ) / log( 2.0 ) - mn ) / ( mx - mn );
	if ( t < 0.0 ) t = 0.0; else if ( t > 1.0 ) t = 1.0;
	sg = 1.0 / ( 1.0 + exp( -k * ( t - t0 ) ) );
	return pow( sg, 2.2 ) * 1.7852541;
}

static double hdr_curve_tumblin( double v ) {
	/* Exponent is gamma(Lwa)/gamma(Lda) at Lwa = 1, Lda = 20 cd/m2,
	 * which is 0.6075.  Everything else in the model is a constant
	 * scale and drops out. */
	const double x = v > 0.0 ? v : 0.0;
	return pow( x, 0.6075 );
}

static double hdr_curve_ward( double v ) {
	/* Linear, by construction. */
	return v > 0.0 ? v : 0.0;
}

static double hdr_curve_schlick( double v ) {
	/* Schlick's rational model with p = 2.3.  Self-normalising: f(1) is
	 * exactly 1 for any p, so no correction factor is needed. */
	const double x = v > 0.0 ? v : 0.0;
	return 2.3 * x / ( 2.3 * x - x + 1.0 );
}

static double hdr_curve_devlin( double v ) {
	/* Reinhard-Devlin's photoreceptor model, global and achromatic,
	 * with adaptation pinned at mid grey rather than at a measured
	 * frame average - this pipeline has no exposure stage to measure
	 * one.  sigma = 0.18^0.7. */
	const double x = v > 0.0 ? v : 0.0;
	return ( x / ( x + 0.3010864 ) ) * 1.3010864;
}

static double hdr_curve_rplain( double v ) {
	/* The textbook Reinhard, kept as the honest baseline: no knee, no
	 * white point, x/(1+x) with white pinned by the usual factor. */
	const double x = v > 0.0 ? v : 0.0;
	return ( x / ( 1.0 + x ) ) * 2.0;
}

static double hdr_curve_rext( double v ) {
	/* Reinhard with a white point, W = 4: the input that would have
	 * mapped to 1 before normalisation.  Unlike the plain form it keeps
	 * climbing past its nominal white rather than converging, so bright
	 * content stays separable. */
	const double x = v > 0.0 ? v : 0.0;
	return ( x * ( 1.0 + x / 16.0 ) / ( 1.0 + x ) ) * 1.8823529;
}

static double hdr_curve_expo( double v ) {
	/* 1 - exp(-x).  No shoulder to speak of, just a smooth approach -
	 * the simplest shape here and the cheapest to evaluate. */
	const double x = v > 0.0 ? v : 0.0;
	return ( 1.0 - exp( -x ) ) * 1.5819767;
}

static double hdr_curve_hable2017( double v ) {
	/* Hable's 2017 piecewise: a power toe, a straight middle, and a
	 * shoulder, joined so that value and slope match at both seams.
	 * Constants solved once from x0 = 0.25, y0 = 0.20, x1 = 0.70 and a
	 * unit slope through the middle, which is what makes the mid-tones
	 * linear - the property the piecewise form exists for. */
	const double x0 = 0.25, y0 = 0.20, x1 = 0.70, m = 1.0;
	const double A = 1.1313708, B = 1.25, y1 = 0.65, S = 0.35;
	const double x = v > 0.0 ? v : 0.0;
	double f;

	if ( x < x0 ) {
		f = A * pow( x, B );
	} else if ( x < x1 ) {
		f = y0 + m * ( x - x0 );
	} else {
		f = y1 + ( 1.0 - y1 ) * ( x - x1 ) / ( ( x - x1 ) + S );
	}
	return f * 1.2322275;
}

static double hdr_curve_aces2( double v ) {
	/* The ACES 2.0 forward tone scale at a 100 nit anchor, with its
	 * parameters solved once: m2 and s2 below come out of the published
	 * derivation for peak = reference = 100.
	 *
	 * The tone scale only.  ACES 2.0's chroma compression and gamut
	 * mapping work in JMh and are a different kind of change than a
	 * curve - not something to imply by the name, hence the label. */
	const double m2 = 1.0471038, s2 = 0.9198583, g = 1.15, t1 = 0.04;
	const double x = v > 0.0 ? v : 0.0;
	{
		const double f = m2 * pow( x / ( x + s2 ), g );
		return ( f * f / ( f + t1 ) ) * 2.1854781;
	}
}

static double hdr_curve_filmicalu( double v ) {
	/* Hejl's 2015 revision of the curve above.  Also display-referred,
	 * so the 2.2 comes back out.  Darkest mid-tones of the set at
	 * 0.092, with a short shoulder at 1.17x paper white. */
	const double x = v > 0.0 ? v : 0.0;
	const double va = 1.425 * x + 0.05;
	double f = ( ( x * va + 0.004 ) / ( ( x * va + 0.055 ) + 0.0491 ) ) - 0.0821;
	if ( f < 0.0 ) {
		f = 0.0;
	}
	return pow( f, 2.2 ) * 1.4132626;
}

static double hdr_curve_gt( double v ) {
	return hdr_curve_gt_at( v, hdr_gt_toe, hdr_gt_shoulder ) * hdr_gt_norm();
}

static double hdr_curve_hable( double v ) {
	/* Hable's Uncharted 2 filmic, published coefficients.  Linear in and
	 * out - no display gamma folded in, unlike Hejl and Unreal - so it
	 * needs no correction, only the usual normalisation by its own value
	 * at 1.0.  Mid grey lands at 0.221, close to GT, and it saturates at
	 * 4.23x paper white: the longest usable shoulder of the filmic
	 * curves here. */
	const double A = 0.15, B = 0.50, C = 0.10, D = 0.20, E = 0.02, F = 0.30;
	const double n = ( ( v * ( A * v + C * B ) + D * E ) / ( v * ( A * v + B ) + D * F ) ) - E / F;
	return n * 4.5319149;
}

static double hdr_curve_lottes( double v ) {
	/* Lottes' AMD curve with its published parameters: a = 1.6,
	 * d = 0.977, hdrMax = 8, midIn = 0.18, midOut = 0.267, from which b
	 * and c fall out as constants.
	 *
	 * Normalising it to pin paper white costs its mid-tones: mid grey
	 * arrives at 0.074 against a reference of 0.18.  That is not a bug
	 * in the fit, it is what the curve is - a compressor built to carry
	 * eight stops, rescaled so 1.0 lands on 1.0 - and it buys the
	 * longest highlight range of the set, 12.3x paper white.  Dark and
	 * contrasty by construction. */
	const double a = 1.6, d = 0.977;
	const double b = 1.0730397, c = 0.1674199;
	if ( v <= 0.0 ) {
		return 0.0;
	}
	return ( pow( v, a ) / ( pow( v, a * d ) * c + b ) ) * 1.2404596;
}

static double hdr_curve_drago( double v ) {
	/* Drago's logarithmic operator, Lwmax = 8, bias 0.85.  Used as
	 * published, without undoing a gamma: its output is already the
	 * shape this pipeline wants, and raising it to 2.2 crushes mid grey
	 * to 0.06.  As it stands mid grey lands at 0.277 - between GT and
	 * ACES - with a 7.95x shoulder. */
	const double Lwmax = 8.0, bias = 0.85;
	double e, den;
	if ( v <= 0.0 ) {
		return 0.0;
	}
	e = log( bias ) / log( 0.5 );
	den = log( 2.0 + 8.0 * pow( v / Lwmax, e ) );
	if ( den <= 0.0 ) {
		return 0.0;
	}
	return ( log( 1.0 + v ) / den ) / log10( 1.0 + Lwmax ) * 2.6616800;
}

static double hdr_curve_unreal( double v ) {
	/* Unreal 3's tonemapper, x/(x+0.155)*1.019.  Like Hejl it bakes in
	 * an approximate display gamma, so the 2.2 is undone before
	 * normalising, otherwise mid grey lands at 0.62.  Corrected it sits
	 * at 0.350 with a 1.373x shoulder - the shortest here after GT. */
	const double n = v / ( v + 0.155 ) * 1.019;
	return pow( n, 2.2 ) * 1.3173380;
}

/* Shoulder parameters for the selected curve.
 *
 * Every one of these curves flattens out well below the display's
 * headroom - ACES at 1.285x paper white, Hejl at 1.463x - and does so
 * whatever the panel can do, because the normalisation that pins paper
 * white also pins the asymptote.  So the curve is used up to paper
 * white and a shoulder carries everything above it out to H, joined at
 * the curve's own gradient there so there is no crease.
 *
 * A = (H-1)/slope and slope are what the shaders need; both are
 * measured from the curve rather than assumed, so adding a curve means
 * adding it to the switch and nothing else.
 */
static void hdr_shoulder_params( int mode, float H, float *A, float *slopeOut ) {
	const double d = 1e-4;
	double f1, f0, slope;

	switch ( mode ) {
	case HDR_ROLLOFF_HEJL:
		f1 = hdr_curve_hejl( 1.0 + d );
		f0 = hdr_curve_hejl( 1.0 - d );
		break;
	case HDR_ROLLOFF_GT:
		f1 = hdr_curve_gt( 1.0 + d );
		f0 = hdr_curve_gt( 1.0 - d );
		break;
	case HDR_ROLLOFF_FILMICLOG:
		f1 = hdr_curve_filmiclog( 1.0 + d );
		f0 = hdr_curve_filmiclog( 1.0 - d );
		break;
	case HDR_ROLLOFF_TUMBLIN:
		f1 = hdr_curve_tumblin( 1.0 + d );
		f0 = hdr_curve_tumblin( 1.0 - d );
		break;
	case HDR_ROLLOFF_WARD:
		f1 = hdr_curve_ward( 1.0 + d );
		f0 = hdr_curve_ward( 1.0 - d );
		break;
	case HDR_ROLLOFF_SCHLICK:
		f1 = hdr_curve_schlick( 1.0 + d );
		f0 = hdr_curve_schlick( 1.0 - d );
		break;
	case HDR_ROLLOFF_DEVLIN:
		f1 = hdr_curve_devlin( 1.0 + d );
		f0 = hdr_curve_devlin( 1.0 - d );
		break;
	case HDR_ROLLOFF_RPLAIN:
		f1 = hdr_curve_rplain( 1.0 + d );
		f0 = hdr_curve_rplain( 1.0 - d );
		break;
	case HDR_ROLLOFF_REXT:
		f1 = hdr_curve_rext( 1.0 + d );
		f0 = hdr_curve_rext( 1.0 - d );
		break;
	case HDR_ROLLOFF_EXPO:
		f1 = hdr_curve_expo( 1.0 + d );
		f0 = hdr_curve_expo( 1.0 - d );
		break;
	case HDR_ROLLOFF_HABLE2017:
		f1 = hdr_curve_hable2017( 1.0 + d );
		f0 = hdr_curve_hable2017( 1.0 - d );
		break;
	case HDR_ROLLOFF_ACES2:
		f1 = hdr_curve_aces2( 1.0 + d );
		f0 = hdr_curve_aces2( 1.0 - d );
		break;
	case HDR_ROLLOFF_FILMICALU:
		f1 = hdr_curve_filmicalu( 1.0 + d );
		f0 = hdr_curve_filmicalu( 1.0 - d );
		break;
	case HDR_ROLLOFF_HABLE:
		f1 = hdr_curve_hable( 1.0 + d );
		f0 = hdr_curve_hable( 1.0 - d );
		break;
	case HDR_ROLLOFF_LOTTES:
		f1 = hdr_curve_lottes( 1.0 + d );
		f0 = hdr_curve_lottes( 1.0 - d );
		break;
	case HDR_ROLLOFF_DRAGO:
		f1 = hdr_curve_drago( 1.0 + d );
		f0 = hdr_curve_drago( 1.0 - d );
		break;
	case HDR_ROLLOFF_UNREAL:
		f1 = hdr_curve_unreal( 1.0 + d );
		f0 = hdr_curve_unreal( 1.0 - d );
		break;
	default:
		f1 = hdr_curve_aces( 1.0 + d );
		f0 = hdr_curve_aces( 1.0 - d );
		break;
	}
	slope = ( f1 - f0 ) / ( 2.0 * d );

	if ( H <= 1.0001f ) {
		*A = 0.0f;	/* flat shoulder: nothing lives above paper white */
		*slopeOut = 0.0f;
		return;
	}
	*A = (float)( ( (double)H - 1.0 ) / slope );
	*slopeOut = (float)slope;
}

/* Is the chain this build actually uses loaded?
 *
 * These used to be written as direct tests of the GLSL program handles,
 * which was fine while GLSL was the only chain.  Once the desktop build
 * stopped compiling GLSL those handles are permanently zero there, so
 * the composite guard below refused every frame and the screen went
 * black with nothing logged - the pass was not failing, it was never
 * running.  Name the programs per build instead. */
#define HDR_GLSL_COMPOSITE_READY	( hdr_prog != 0 )
#define HDR_GLSL_BLOOM_READY		( hdr_prog_bright != 0 && hdr_prog_blur != 0 )
#ifdef LR_ARB_PASSES
#define HDR_ARB_COMPOSITE_READY		( hdr_arb_vp != 0 && hdr_arb_comp0 != 0 && hdr_arb_comp1 != 0 && hdr_arb_comp2 != 0 )
#define HDR_ARB_BLOOM_READY			( hdr_arb_bright != 0 && hdr_arb_blur != 0 \
									  && hdr_arb_down != 0 && hdr_arb_up != 0 )
#endif
#if defined(LR_GLSL_PASSES) && defined(LR_ARB_PASSES)
#define HDR_COMPOSITE_READY	( LR_GLSL() ? HDR_GLSL_COMPOSITE_READY : HDR_ARB_COMPOSITE_READY )
#define HDR_BLOOM_READY		( LR_GLSL() ? HDR_GLSL_BLOOM_READY : HDR_ARB_BLOOM_READY )
#elif defined(LR_GLSL_PASSES)
#define HDR_COMPOSITE_READY	HDR_GLSL_COMPOSITE_READY
#define HDR_BLOOM_READY		HDR_GLSL_BLOOM_READY
#else
#define HDR_COMPOSITE_READY	HDR_ARB_COMPOSITE_READY
#define HDR_BLOOM_READY		HDR_ARB_BLOOM_READY
#endif

/* run the conversion pass from the scene target into dstFbo */
#ifdef BOOM3_NATIVE_RENDERERS
/* The display transform on the Vulkan renderer: the same chain as the
 * GL paths below - the bloom's bright pass, its pyramid or two-band
 * blur, then the composite into the frame image - drawn through the
 * backend's post passes with the constants in vk_hdr_block.h. */

static void hdr_vk_targets_free( void ) {
	int i;
	for ( i = 0; i < HDR_CONV_MAX; i++ ) {
		hdr_tex_delete( &vk_conv_tex[i] );
	}
	for ( i = 0; i < 4; i++ ) {
		hdr_tex_delete( &vk_bloom_tex[i] );
	}
	vk_bloom_w = vk_bloom_h = 0;
	vk_bloom_format = -1;
}

/* the scene's format, which the bloom bands and the scene copies share */
enum vkb_format RB_VK_SceneFormat( void ) {
	if ( !hdr_output_active ) {
		return VKB_FORMAT_RGBA8;
	}
	if ( hdr_fp32_scene ) {
		return VKB_FORMAT_RGBA32F;
	}
	return hdr_fp16_scene ? VKB_FORMAT_RGBA16F : VKB_FORMAT_RGB10A2;
}

static bool hdr_vk_targets( int w, int h, int convN ) {
	const int format = (int)RB_VK_SceneFormat();
	int i;
	if ( vk_bloom_w == w && vk_bloom_h == h && vk_bloom_format == format ) {
		return true;
	}
	hdr_vk_targets_free();
	for ( i = 0; i < 4; i++ ) {
		int bw = ( i < 2 ) ? w / 4 : w / 16;
		int bh = ( i < 2 ) ? h / 4 : h / 16;
		if ( bw < 1 ) bw = 1;
		if ( bh < 1 ) bh = 1;
		vk_bloom_tex[i] = vkb_image_create_target( bw, bh, (enum vkb_format)format );
		if ( !vk_bloom_tex[i] ) {
			hdr_vk_targets_free();
			return false;
		}
	}
	for ( i = 0; i < convN && i < HDR_CONV_MAX; i++ ) {
		int cw = ( w / 4 ) >> i, ch = ( h / 4 ) >> i;
		if ( cw < 1 ) cw = 1;
		if ( ch < 1 ) ch = 1;
		vk_conv_tex[i] = vkb_image_create_target( cw, ch, (enum vkb_format)format );
		if ( !vk_conv_tex[i] ) {
			hdr_vk_targets_free();
			return false;
		}
	}
	vk_bloom_w = w;
	vk_bloom_h = h;
	vk_bloom_format = format;
	return true;
}

/* a post pass's draw: the fields its pipeline key reads, so the warm
 * below and the pass fill them in one place */
static void hdr_vk_pass_draw( vkb_draw_t *draw, int program, unsigned stateBits ) {
	memset( draw, 0, sizeof( *draw ) );
	draw->program = (unsigned char)program;
	draw->layout = VKB_VERTEX_DRAWVERT;
	draw->cull = VKB_CULL_NONE;
	draw->stateBits = stateBits;
}

/* the composite's draw, the fields its pipeline key reads: in place on the
 * frame image, or from the scene image.  The tables are bound before the
 * pass begins, so this does not clear the draw. */
static void hdr_vk_composite_draw( vkb_draw_t *draw, bool inplace ) {
	draw->program = inplace ? VKB_PROGRAM_HDR_COMPOSITE_INPLACE : VKB_PROGRAM_HDR_COMPOSITE;
	draw->layout = VKB_VERTEX_DRAWVERT;
	draw->cull = VKB_CULL_NONE;
	draw->stateBits = GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHMASK;
}

/* the frame image's format: the frontend reads it as it is, so a PQ
 * frame is 10-bit and an scRGB one half float */
static enum vkb_format hdr_vk_frame_format( void ) {
	return !hdr_output_active ? VKB_FORMAT_RGBA8
		: hdr_scrgb_output ? VKB_FORMAT_RGBA16F
		: hdr_pq_output ? VKB_FORMAT_RGB10A2 : VKB_FORMAT_RGBA8;
}

/* Whether the scene draws into the frame image itself and the display
 * transform runs on it in place: the frontend samples the view it is
 * handed, and PQ or sRGB codes in a half float are finer than 10 or 8
 * bits.  Only the supersample and chromatic aberration, which read
 * beyond the pixel, need a scene image to resolve from - and scRGB a
 * float one, since its output is unbounded. */
static bool hdr_vk_scene_in_frame( void ) {
	return hdr_output_active && hdr_ssaa != 2 && hdr_chroma_ab == 0
		&& ( !hdr_scrgb_output || hdr_fp16_scene || hdr_fp32_scene );
}

/* The display transform's pipelines, built ahead of the frame that
 * first draws them: at the backend's start, at a scene format change
 * and at every option change (GLimp_WarmPrograms).  The bloom passes
 * run on targets of the scene's format, the composite in place on the
 * frame image or from the scene image into it, and the backend's own
 * resolve (VKB_PROGRAM_BLIT) into the frame image when nothing else
 * composites. */
static void hdr_vk_warm( void ) {
	vkb_draw_t draw;
	const enum vkb_format scene = RB_VK_SceneFormat();
	const enum vkb_format frame = hdr_vk_frame_format();
	const bool inplace = hdr_vk_scene_in_frame();
	if ( !vkb_ready() ) {
		return;
	}
	hdr_vk_pass_draw( &draw, VKB_PROGRAM_BLIT, GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHMASK );
	vkb_warm( &draw, frame, VKB_PASS_SCENE );
	if ( !hdr_output_active ) {
		return;
	}
	hdr_vk_pass_draw( &draw, VKB_PROGRAM_HDR_BRIGHT, 0 );
	vkb_warm( &draw, scene, VKB_PASS_POST );
	hdr_vk_pass_draw( &draw, VKB_PROGRAM_HDR_DOWN, 0 );
	vkb_warm( &draw, scene, VKB_PASS_POST );
	hdr_vk_pass_draw( &draw, VKB_PROGRAM_HDR_DOWN_KARIS, 0 );
	vkb_warm( &draw, scene, VKB_PASS_POST );
	hdr_vk_pass_draw( &draw, VKB_PROGRAM_HDR_UP, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE );
	vkb_warm( &draw, scene, VKB_PASS_POST );
	hdr_vk_pass_draw( &draw, VKB_PROGRAM_HDR_BLUR, 0 );
	vkb_warm( &draw, scene, VKB_PASS_POST );
	memset( &draw, 0, sizeof( draw ) );
	hdr_vk_composite_draw( &draw, inplace );
	vkb_warm( &draw, inplace ? scene : frame, inplace ? VKB_PASS_INPLACE : VKB_PASS_SCENE );
}

static void hdr_vk_pass( unsigned target, int w, int h, int program, unsigned image, const float p0[4],
		const float p1[4], unsigned stateBits ) {
	vkb_draw_t draw;
	vkb_draw_block_t block;
	if ( !vkb_post_begin( target, w, h ) ) {
		return;
	}
	hdr_vk_pass_draw( &draw, program, stateBits );
	memset( &block, 0, sizeof( block ) );
	if ( p0 ) {
		memcpy( block.vertexParms[0], p0, sizeof( block.vertexParms[0] ) );
	}
	if ( p1 ) {
		memcpy( block.vertexParms[1], p1, sizeof( block.vertexParms[1] ) );
	}
	block.glColor[0] = block.glColor[1] = block.glColor[2] = block.glColor[3] = 1.0f;
	draw.block = &block;
	draw.image[0] = image;
	vkb_draw_fullscreen( &draw );
}

static void hdr_present_vk( float paperWhite, float H, const float mat[9] ) {
	int hw, hh, convN;
	bool haveBloom;
	const float frameN = (float)( hdr_frame_counter++ & 63u );
	float bandW0, bandW1;
	float p0[4], p1[4];
	vkb_hdr_block_t block;
	vkb_draw_t draw;
	unsigned bloomT = 0, bloomW = 0;
	float m[9];
	int i;

	RB_VK_SceneSize( &hw, &hh );
	convN = hdr_bloom_convolution ? hdr_conv_levels( hw, hh ) : 0;
	haveBloom = hdr_bloom_amount > 0.0f && hdr_vk_targets( hw, hh, convN );
	if ( haveBloom ) {
		int qw = hw / 4 < 1 ? 1 : hw / 4,  qh = hh / 4 < 1 ? 1 : hh / 4;
		int sw = hw / 16 < 1 ? 1 : hw / 16, sh = hh / 16 < 1 ? 1 : hh / 16;
		/* the bright pass: the scene into the tight band, or the pyramid's base */
		p0[0] = hdr_bright_threshold();
		p0[1] = 0.25f;
		p0[2] = hdr_bloom_firefly_knee;
		p0[3] = 1.0f / hdr_scene_encode_scale;
		p1[0] = 1.0f / (float)hw;
		p1[1] = 1.0f / (float)hh;
		p1[2] = p1[3] = 0.0f;
		hdr_vk_pass( convN ? vk_conv_tex[0] : vk_bloom_tex[0], qw, qh, VKB_PROGRAM_HDR_BRIGHT,
			vkb_image_scene_ref(), p0, p1, 0 );
		if ( convN ) {
			/* down the pyramid, then back up adding each level into the one above */
			for ( i = 1; i < convN; i++ ) {
				int pw = ( hw / 4 ) >> ( i - 1 ), ph = ( hh / 4 ) >> ( i - 1 );
				if ( pw < 1 ) pw = 1;
				if ( ph < 1 ) ph = 1;
				p1[0] = 1.0f / (float)pw;
				p1[1] = 1.0f / (float)ph;
				hdr_vk_pass( vk_conv_tex[i], pw > 1 ? pw / 2 : 1, ph > 1 ? ph / 2 : 1,
					i == 1 ? VKB_PROGRAM_HDR_DOWN_KARIS : VKB_PROGRAM_HDR_DOWN, vk_conv_tex[i - 1], NULL, p1, 0 );
			}
			p0[0] = 1.0f;   /* the radius */
			p0[1] = p0[2] = p0[3] = 0.0f;
			for ( i = convN - 1; i > 0; i-- ) {
				int pw = ( hw / 4 ) >> i, ph = ( hh / 4 ) >> i;
				int dw = ( hw / 4 ) >> ( i - 1 ), dh = ( hh / 4 ) >> ( i - 1 );
				if ( pw < 1 ) pw = 1;
				if ( ph < 1 ) ph = 1;
				if ( dw < 1 ) dw = 1;
				if ( dh < 1 ) dh = 1;
				p1[0] = 1.0f / (float)pw;
				p1[1] = 1.0f / (float)ph;
				hdr_vk_pass( vk_conv_tex[i - 1], dw, dh, VKB_PROGRAM_HDR_UP, vk_conv_tex[i], p0, p1,
					GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE );
			}
			bloomT = bloomW = vk_conv_tex[0];
		} else {
			/* the two bands: a separable blur at 1/4, and the 1/16 band seeded from it */
			p1[0] = 1.0f / (float)qw; p1[1] = 0.0f; p1[2] = p1[3] = 0.0f;
			hdr_vk_pass( vk_bloom_tex[1], qw, qh, VKB_PROGRAM_HDR_BLUR, vk_bloom_tex[0], NULL, p1, 0 );
			p1[0] = 0.0f; p1[1] = 1.0f / (float)qh;
			hdr_vk_pass( vk_bloom_tex[0], qw, qh, VKB_PROGRAM_HDR_BLUR, vk_bloom_tex[1], NULL, p1, 0 );
			p1[0] = 1.0f / (float)sw; p1[1] = 0.0f;
			hdr_vk_pass( vk_bloom_tex[3], sw, sh, VKB_PROGRAM_HDR_BLUR, vk_bloom_tex[0], NULL, p1, 0 );
			p1[0] = 0.0f; p1[1] = 1.0f / (float)sh;
			hdr_vk_pass( vk_bloom_tex[2], sw, sh, VKB_PROGRAM_HDR_BLUR, vk_bloom_tex[3], NULL, p1, 0 );
			bloomT = vk_bloom_tex[0];
			bloomW = vk_bloom_tex[2];
		}
	}
	bandW0 = convN ? 0.36f / (float)convN : 0.22f;
	bandW1 = convN ? 0.0f : 0.14f;

	/* the composite's constants, as the GL path sets its uniforms */
	memset( &block, 0, sizeof( block ) );
	memset( &draw, 0, sizeof( draw ) );
	if ( hdr_rolloff_mode == HDR_ROLLOFF_ACES2FULL ) {
		if ( !hdr_aces2_build( hdr_aces2_wanted_peak > 0.0f ? hdr_aces2_wanted_peak : 1000.0f ) ) {
			if ( log_cb ) {
				log_cb( RETRO_LOG_WARN, "[boom3] HDR: ACES 2.0 tables unavailable, using the tone scale\n" );
			}
			hdr_rolloff_mode = HDR_ROLLOFF_ACES2;
		} else {
			const aces2Params_t *p = hdr_aces2_params;
			hdr_aces2_exposure = paperWhite / 100.0f;
			for ( i = 0; i < 9; i++ ) m[i] = (float)p->input.RGB_to_CAM16_c[i];
			VKB_HDR_MAT3( block.inRgbToCam, m );
			for ( i = 0; i < 9; i++ ) m[i] = (float)p->input.cone_to_Aab[i];
			VKB_HDR_MAT3( block.inConeToAab, m );
			for ( i = 0; i < 9; i++ ) m[i] = (float)p->limit.Aab_to_cone[i];
			VKB_HDR_MAT3( block.limAabToCone, m );
			for ( i = 0; i < 9; i++ ) m[i] = (float)p->limit.CAM16_c_to_RGB[i];
			VKB_HDR_MAT3( block.limCamToRgb, m );
			block.inScalars[0] = (float)p->input.F_L_n;
			block.inScalars[1] = (float)p->input.cz;
			block.inScalars[2] = (float)p->input.inv_cz;
			block.inScalars[3] = (float)p->input.A_w_J;
			block.limScalars[0] = (float)p->limit.F_L_n;
			block.limScalars[1] = (float)p->limit.cz;
			block.limScalars[2] = (float)p->limit.inv_cz;
			block.limScalars[3] = (float)p->limit.A_w_J;
			block.ts[0] = (float)p->ts.m_2;
			block.ts[1] = (float)p->ts.s_2;
			block.ts[2] = (float)p->ts.g;
			block.ts[3] = (float)p->ts.t_1;
			block.cc[0] = (float)p->chroma.limit_J_max;
			block.cc[1] = (float)p->chroma.model_gamma_inv;
			block.cc[2] = (float)p->chroma.sat;
			block.cc[3] = (float)p->chroma.sat_thr;
			block.cc2[0] = (float)p->chroma.compr;
			block.cc2[1] = (float)p->chroma.chroma_compress_scale;
			block.cc2[2] = (float)p->gamut.mid_J;
			block.cc2[3] = (float)p->gamut.focus_dist;
			block.gm[0] = (float)p->gamut.lower_hull_gamma_inv;
			block.gm[1] = (float)p->ts.forward_limit;
			block.gm[2] = 0.5f / (float)ACES2_LUT_WIDTH;
			block.gm[3] = hdr_aces2_exposure;
			for ( i = 0; i < 4; i++ ) block.lutScale[i] = (float)hdr_aces2_scales[i];
			draw.image[3] = hdr_aces2_lut;
		}
	}
	block.halBloom[0] = 1.0f;
	block.halBloom[1] = hdr_halation == 2 ? 0.72f : hdr_halation == 1 ? 0.86f : 1.0f;
	block.halBloom[2] = hdr_halation == 2 ? 0.45f : hdr_halation == 1 ? 0.70f : 1.0f;
	block.halBloom[3] = haveBloom ? hdr_bloom_amount : 0.0f;
	block.outEncBandW[0] = hdr_out_enc();
	block.outEncBandW[1] = hdr_out_lsb();
	block.outEncBandW[2] = bandW0;
	block.outEncBandW[3] = bandW1;
	block.filmDesat[3] = ( hdr_hl_desat == 1 && hdr_rolloff_mode != HDR_ROLLOFF_NEUTRAL
			&& hdr_rolloff_mode != HDR_ROLLOFF_ACES2FULL && hdr_rolloff_mode != HDR_ROLLOFF_AGX ) ? 1.0f : 0.0f;
	if ( hdr_ssaa == 2 && hw > 0 && hh > 0 ) {
		float sel = 0.0f;
		if ( hdr_rolloff_mode == HDR_ROLLOFF_FILMICLOG || hdr_rolloff_mode == HDR_ROLLOFF_AGX )
			sel = 1.0f;
		else if ( hdr_rolloff_mode == HDR_ROLLOFF_NEUTRAL )
			sel = 2.0f;
		else if ( hdr_rolloff_mode == HDR_ROLLOFF_GT )
			sel = 3.0f;
		block.ssaaCa[0] = 0.5f / (float)hw;
		block.ssaaCa[1] = 0.5f / (float)hh;
		block.ssaaCa[2] = sel;
	}
	block.ssaaCa[3] = hdr_chroma_ab >= 3 ? 0.0088400f : hdr_chroma_ab == 2 ? 0.0044200f
			: hdr_chroma_ab == 1 ? 0.0022100f : 0.0f;
	block.expandEncFrame[0] = (float)hdr_expand_mode;
	block.expandEncFrame[1] = 0.75f;
	block.expandEncFrame[2] = 1.0f / hdr_scene_encode_scale;
	block.expandEncFrame[3] = frameN;
	if ( hdr_rolloff_mode == HDR_ROLLOFF_FILMICLOG && hdr_filmic_build() ) {
		draw.image[4] = hdr_filmic_lut;
		draw.image[5] = hdr_filmic_desat;
	}
	{
		float ft[2];
		hdr_filmiclog_terms( ft );
		block.filmDesat[0] = ft[0];
		block.filmDesat[1] = 0.0f;
		block.filmDesat[2] = ft[1];
	}
	{
		const bool aces2Abs = ( hdr_rolloff_mode == HDR_ROLLOFF_ACES2FULL && hdr_aces2_lut != 0 );
		const float *a2m = hdr_aces2_to_output();
		VKB_HDR_MAT3( block.gamut, aces2Abs ? a2m : mat );
		block.parms[0] = hdr_out_scale( aces2Abs ? 100.0f : paperWhite );
		block.parms[1] = H;
		block.parms[2] = (float)hdr_rolloff_mode;
		block.parms[3] = 0.75f;   /* the Reinhard knee */
	}
	{
		float as, an;
		double l0, S0, S1, C2;
		hdr_shoulder_params( hdr_rolloff_mode, H, &as, &an );
		hdr_gt_params( hdr_gt_toe, hdr_gt_shoulder, &l0, &S0, &S1, &C2 );
		block.aces[0] = as;
		block.aces[1] = an;
		block.aces[2] = (float)hdr_gt_norm();
		hdr_gt_s0_last = (float)S0;
		block.gt[0] = hdr_gt_toe;
		block.gt[1] = (float)S0;
		block.gt[2] = (float)( 1.0 - S1 );
		block.gt[3] = (float)C2;
	}

	/* the composite into the frame image: on the scene drawn there, in
	 * place, each fragment reading its own pixel */
	if ( vkb_scene_in_frame() ) {
		if ( !vkb_post_begin_inplace() ) {
			return;
		}
		hdr_vk_composite_draw( &draw, true );
		draw.inputImage = vkb_image_scene_ref();
	} else {
		if ( !vkb_post_begin( 0, scr_width, scr_height ) ) {
			return;
		}
		hdr_vk_composite_draw( &draw, false );
		draw.image[0] = vkb_image_scene_ref();
	}
	draw.block = &block;
	draw.blockBytes = sizeof( block );
	draw.image[1] = bloomT;
	draw.image[2] = bloomW;
	vkb_draw_fullscreen( &draw );
	vkb_post_end();
}
#endif

/* The frontend's HDR presentation contract (GET_HDR_METADATA), re-queried
 * per present as it asks: on the thread that runs retro_run, which the
 * render thread is not, so the Vulkan present reads a copy taken before
 * the frame.  A frontend without the call leaves the defaults. */
/* The pixel format is settled at load, before the frontend knows its
 * output, and the display can leave HDR mode later.  A frontend that shows
 * SDR then has no use for linear light in a half float - it puts the image
 * up as it is, far too dark - so the frame ends as 24bit-tonemapped's
 * does for as long as that lasts.  HDR10 needs none of this: its frame is
 * converted by the frontend.  On retro_run's thread, no frame recording. */
static void hdr_scrgb_follow( const struct retro_hdr_metadata *md ) {
	/* either says so: a driver that takes the frames as scRGB may not be
	 * able to tell what the display makes of them */
	const bool on = md->output_mode != 0
			|| ( md->source_formats & RETRO_HDR_SOURCE_FORMAT_SCRGB_RGBA16F );
	if ( !hdr_scrgb_accepted || on == hdr_scrgb_output )
		return;
	hdr_pq_output = on;
	hdr_scrgb_output = on;
	if ( log_cb )
		log_cb( RETRO_LOG_INFO, on ? "[boom3] HDR output is on: scRGB frames\n"
				: "[boom3] HDR output is off: tone-mapped SDR frames instead of scRGB\n" );
	/* the frame image changes format with it */
	GLimp_WarmPrograms();
}

static void hdr_fe_query( hdr_frontend_t *fe ) {
	struct retro_display_metadata dm;
	struct retro_hdr_metadata md;
	bool have;
	fe->paperWhite = 200.0f;
	fe->maxNits = 1000.0f;
	fe->gamutMode = 0;
	fe->displayKnown = false;
	fe->displayPeak = 0.0f;
	if ( !hdr_output_active ) {
		return;
	}
	/* the display's own capabilities come with the HDR contract when the
	 * frontend knows them; a frontend with only the HDR call is asked that */
	memset( &dm, 0, sizeof( dm ) );
	dm.version = 1;
	dm.size = sizeof( dm );
	if ( environ_cb( RETRO_ENVIRONMENT_GET_DISPLAY_METADATA, &dm ) ) {
		have = true;
		md = dm.hdr;
		if ( dm.caps.capability_source != 0 ) {
			int i;
			fe->displayKnown = true;
			for ( i = 0; i < 8; i++ ) {
				fe->displayPrims[i] = dm.caps.primaries_xy[i] / 10000.0;
				if ( dm.caps.primaries_xy[i] == 0 ) {
					fe->displayKnown = false;
				}
			}
			fe->displayPeak = dm.caps.peak_nits;
		}
	} else {
		memset( &md, 0, sizeof( md ) );
		md.version = 1;
		md.size = sizeof( md );
		have = environ_cb( RETRO_ENVIRONMENT_GET_HDR_METADATA, &md );
	}
	if ( have ) {
		hdr_scrgb_follow( &md );
	}
	if ( !hdr_pq_output ) {
		/* SDR tone-mapped: the display is the 100-nit Rec.709 reference
		 * - ACES 2.0's own SDR output-transform convention, which its
		 * surround option still modulates per spec.  H becomes 1, the
		 * curves solve for unity headroom, and the frontend's HDR
		 * metadata is not consulted because there is none. */
		fe->paperWhite = 100.0f;
		fe->maxNits = 100.0f;
	} else {
		if ( have ) {
			if ( md.paper_white_nits > 0.0f ) {
				fe->paperWhite = md.paper_white_nits;
			}
			if ( md.max_nits > 0.0f ) {
				fe->maxNits = md.max_nits;
			}
		}
		/* the ACES 2.0 tables are solved for this, and rebuilt when it
		 * moves */
		if ( hdr_peak_override > 0.0f ) {
			fe->maxNits = hdr_peak_override;
		} else if ( hdr_peak_display && fe->displayPeak > 0.0f ) {
			fe->maxNits = fe->displayPeak;
		}
	}
	hdr_aces2_set_display( fe );
	if ( !have ) {
		return;
	}
	fe->gamutMode = md.expand_gamut;
	if ( md.output_mode == 0 && hdr_pq_output && !hdr_warned_sdr && log_cb ) {
		log_cb( RETRO_LOG_WARN, "[boom3] Color Format is 30-bit HDR but frontend HDR output is off; switch the core option to 24-bit for correct SDR colors\n" );
		hdr_warned_sdr = true;
	}
	/* the frame is PQ-encoded here, final: a frontend that applies its
	 * own curve, paper-white scale or gamut expansion on top of it, or
	 * narrows it to 8 bits, undoes that */
	if ( md.output_mode && !md.passthrough && !hdr_warned_narrow && log_cb ) {
		log_cb( RETRO_LOG_WARN, "[boom3] frontend does not pass the HDR10 frame through as is (%s); 30-bit mode gains nothing here\n",
				( md.source_formats & RETRO_HDR_SOURCE_FORMAT_HDR10_2101010 ) ? "it re-processes it" : "it narrows 10-bit to 8-bit" );
		hdr_warned_narrow = true;
	}
}

static void hdr_present( GLuint dstFbo ) {
	if ( !hdr_output_active )
		return;
	if ( !LR_NATIVE() && ( !HDR_COMPOSITE_READY || ( hdr_fbo == 0 && !hdr_inplace ) ) )
		return;

	if ( !LR_NATIVE() ) {
		hdr_fe_query( &hdr_fe );
	}
	float paperWhite = hdr_fe.paperWhite, maxNits = hdr_fe.maxNits;
	unsigned gamutMode = hdr_fe.gamutMode;
	hdr_aces2_wanted_peak = maxNits;

	/* Only the Expanded midpoint costs anything to build, and all four
	   change only when the user touches a frontend setting, so keep the
	   last one. */
	static float mat[9];
	static unsigned matMode = ~0u;
	int i;
	if ( gamutMode != matMode ) {
		/* the scene's Rec.709 values read as some wider set of primaries,
		 * then taken to the output's: on a Rec.2020 surface Accurate is
		 * the true rotation and Super the identity, on a Rec.709 one the
		 * other way about */
		switch ( gamutMode ) {
			case 3:   /* Super: the display's Rec.2020 interpretation boosts */
				hdr_to_output( HDR_PRIMS_2020, mat );
				break;
			case 2:   /* Wide: 709 coordinates reinterpreted as DCI-P3 */
				hdr_to_output( HDR_PRIMS_P3, mat );
				break;
			case 1: { /* Expanded: halfway between Accurate and Wide */
				float wide[9];
				hdr_to_output( HDR_PRIMS_709, mat );
				hdr_to_output( HDR_PRIMS_P3, wide );
				for ( i = 0; i < 9; i++ )
					mat[i] = 0.5f * ( mat[i] + wide[i] );
				break;
			}
			default:  /* Accurate */
				hdr_to_output( HDR_PRIMS_709, mat );
				break;
		}
		matMode = gamutMode;
	}

	float H = maxNits / ( paperWhite > 1.0f ? paperWhite : 1.0f );
	if ( H < 1.0f )
		H = 1.0f;   /* the contract's zero-headroom clamp */

	/* Headroom is what every roll-off curve shapes, and when there is
	 * none the composite discards the curve outright - the shoulder ends
	 * with SUB v.x, env[0].y, 1.0001 / CMP lin, v.x, t, r, which selects a
	 * plain clamp over the curve result whenever H is one.  Every curve
	 * then produces the same picture, and the only one that still looks
	 * different is the full ACES 2.0 transform, because it reshapes
	 * absolute luminance ahead of that gate rather than only the range
	 * above paper white.  That is a confusing thing to discover by
	 * switching curves and seeing nothing, so say it. */
	{
		static float lastPW = -1.0f, lastMax = -1.0f;
		if ( paperWhite != lastPW || maxNits != lastMax ) {
			lastPW = paperWhite;
			lastMax = maxNits;
			if ( log_cb ) {
				log_cb( RETRO_LOG_INFO, "[boom3] HDR: paper white %.0f nits, "
						"peak %.0f nits, headroom %.2fx\n", paperWhite, maxNits, H );
				if ( H < 1.0001f ) {
					log_cb( RETRO_LOG_WARN, "[boom3] HDR: no headroom above "
							"paper white, so the display transform is bypassed and "
							"every curve looks the same - raise the peak luminance "
							"above the paper white in the frontend's HDR settings, or "
							"set HDR: Display Peak Luminance\n" );
				}
			}
		}
	}

#ifdef BOOM3_NATIVE_RENDERERS
	if ( LR_NATIVE() ) {
		hdr_present_vk( paperWhite, H, mat );
		return;
	}
#endif
	glDisable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );
	glDisable( GL_BLEND );
	glDisable( GL_CULL_FACE );
	glDepthMask( GL_FALSE );
	/*
	   RB_SwapBuffers re-enables GL_SCISSOR_TEST immediately before
	   calling GLimp_SwapBuffers, and the scissor box holds whatever the
	   last view or 2D pass set. RB_SetGL2D puts it full-screen, which
	   covers the common case - but a frame that ends on a subview or
	   mirror scissor without a following 2D pass would have this
	   fullscreen composite clipped to that sub-rect, leaving stale
	   framebuffer content everywhere outside it. The colour mask is the
	   same hazard at lower probability.
	*/
	glDisable( GL_SCISSOR_TEST );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );

	lr_present_geometry( false );

	int haveBloom = ( hdr_bloom_amount > 0.0f
			&& !hdr_bloom_prog_bad && !hdr_bloom_tex_bad
			&& HDR_BLOOM_READY );
	/* Level count for the convolution pyramid, 0 when the option is off.
	   Computed once: the chain below and the composite must agree, and
	   the composite's band weight is derived from it. */
	int convN = hdr_bloom_convolution ? hdr_conv_levels( hdr_w, hdr_h ) : 0;
	float bandW0, bandW1;
#ifdef LR_ARB_PASSES
	if ( !LR_GLSL() ) {
	/* Unbind whatever program object is in use before enabling the ARB
	   targets.  This is not tidying: a program object in use overrides
	   the ARB program enables entirely, so with one bound - and the
	   frontend has its own bound around the core's frame - every pass
	   below draws with that program instead of ours, which is a black
	   screen rather than an error.  The GLSL path used to do this
	   implicitly by binding its own program per pass; when those binds
	   went, this had to become explicit and did not.
	   
	   Enabled once for the whole post chain and handed back at the end
	   of it, rather than per pass.  Bloom is optional and the composite
	   is not, so an enable that lived inside the bloom block would
	   leave the composite drawing with no program bound whenever bloom
	   was off. */
	glUseProgram( 0 );
	qglEnable( GL_VERTEX_PROGRAM_ARB );
	qglEnable( GL_FRAGMENT_PROGRAM_ARB );
	qglBindProgramARB( GL_VERTEX_PROGRAM_ARB, hdr_arb_vp );
	}
#endif

	if ( haveBloom ) {
		int qw = hdr_w / 4 < 1 ? 1 : hdr_w / 4,  qh = hdr_h / 4 < 1 ? 1 : hdr_h / 4;
		int sw = hdr_w / 16 < 1 ? 1 : hdr_w / 16, sh = hdr_h / 16 < 1 ? 1 : hdr_h / 16;
		glActiveTexture( GL_TEXTURE0 );
		/* bright pass: scene -> tight A, or pyramid level 0 (both 1/4 res) */
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, convN ? hdr_conv_fbo[0] : hdr_bloom_fbo[0] );
		glViewport( 0, 0, qw, qh );
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
		glUseProgram( hdr_prog_bright );
	} else
#endif
	{
#ifdef LR_ARB_PASSES
		qglBindProgramARB( GL_FRAGMENT_PROGRAM_ARB, hdr_arb_bright );
#endif
	}
		glBindTexture( GL_TEXTURE_2D, hdr_inplace ? hdr_inplace_tex : hdr_tex );
		/* Threshold and knee are tuned together: the knee lets
		   sub-threshold content contribute, so holding the knee fixed
		   and raising the threshold is what keeps total bloom energy
		   where it was. 0.70/0.25 measured within 1% of the old
		   0.6021 hard threshold on a drifting-highlight sweep, while
		   cutting frame-to-frame energy swing by 1.4x to 2.4x.
		   (0.6021 itself came from matching gamma code 0.8095 across
		   the inverse-sRGB to gamma-2.4 decode change.) */
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
		glUniform1f( hdr_bright_loc_thresh, hdr_bright_threshold() );
		glUniform1f( hdr_bright_loc_knee, 0.25f );
		if ( hdr_bright_loc_ffknee >= 0 ) {
			glUniform1f( hdr_bright_loc_ffknee, hdr_bloom_firefly_knee );
		}
		glUniform1f( hdr_bright_loc_enc, 1.0f / hdr_scene_encode_scale );
	} else
#endif
	{
#ifdef LR_ARB_PASSES
		{
			/* 1/(1-thresh) and 1/(4*knee) are pass constants; computing
			   them here keeps two RCPs out of every fragment. */
			const float thresh = hdr_bright_threshold(), knee = 0.25f;
			const float p[4] = { thresh, knee, 1.0f / hdr_scene_encode_scale,
					1.0f / ( 1.0f - thresh ) };
			/* The firefly limiter's knee.  1 is the original b/(1+luma),
			 * which caps every extraction below 1 whatever the source
			 * was doing; a smaller value lets a brighter source bloom
			 * brighter while still limiting a single-texel spike
			 * before it is blurred across its neighbours. */
			const float q[4] = { 0.0f, 1.0f / ( 4.0f * knee ),
					hdr_bloom_firefly_knee, 0.0f };
			qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 0, p );
			qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 1, q );
		}
#endif
	}
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
		glUniform2f( hdr_bright_loc_texel, 1.0f / (float)hdr_w, 1.0f / (float)hdr_h );
	} else
#endif
	{
#ifdef LR_ARB_PASSES
		{
			const float texel[4] = { 1.0f / (float)hdr_w, 1.0f / (float)hdr_h, 0.0f, 0.0f };
			qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 2, texel );
		}
#endif
	}
		glDrawArrays( GL_TRIANGLES, 0, 3 );

		if ( convN ) {
			/*
			   Convolution bloom: build a mip pyramid down from 1/4, then
			   walk back up adding each level into the next larger one.
			   The accumulated level 0 is the scene convolved with the sum
			   of all the levels' kernels - a wide, heavy-tailed point
			   spread rather than the two discrete Gaussians of the
			   default path, which is what makes a glow read as carrying
			   far past its source instead of stopping at a visible edge.
			*/
			int i;
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
			glUseProgram( hdr_prog_down );
	} else
#endif
	{
#ifdef LR_ARB_PASSES
			qglBindProgramARB( GL_FRAGMENT_PROGRAM_ARB, hdr_arb_down );
#endif
	}
			for ( i = 1; i < convN; i++ ) {
#ifdef LR_ARB_PASSES
	if ( !LR_GLSL() ) {
				/* the first level reads the bright output, where fireflies
				 * live; every deeper level is already band-limited */
				qglBindProgramARB( GL_FRAGMENT_PROGRAM_ARB,
						i == 1 ? hdr_arb_down_karis : hdr_arb_down );
	}
#endif

				int pw = ( hdr_w / 4 ) >> ( i - 1 ), ph = ( hdr_h / 4 ) >> ( i - 1 );
				if ( pw < 1 ) pw = 1;
				if ( ph < 1 ) ph = 1;
				glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_conv_fbo[i] );
				glViewport( 0, 0, pw > 1 ? pw / 2 : 1, ph > 1 ? ph / 2 : 1 );
				glBindTexture( GL_TEXTURE_2D, hdr_conv_tex[i - 1] );
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
				{
				/* level one gets the tone-weighted program */
				if ( i == 1 && hdr_prog_down_karis ) {
					glUseProgram( hdr_prog_down_karis );
					glUniform2f( hdr_down_k_loc_texel, 1.0f / (float)pw, 1.0f / (float)ph );
				} else {
					glUseProgram( hdr_prog_down );
					glUniform2f( hdr_down_loc_texel, 1.0f / (float)pw, 1.0f / (float)ph );
				}
			}
	} else
#endif
	{
#ifdef LR_ARB_PASSES
				{
					const float texel[4] = { 1.0f / (float)pw, 1.0f / (float)ph, 0.0f, 0.0f };
					qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 0, texel );
				}
#endif
	}
				glDrawArrays( GL_TRIANGLES, 0, 3 );
			}
			/* additive accumulation upward. Blend rather than ping-pong so
			   each level needs only one buffer; hdr_present disabled blend
			   on entry, so turn it off again afterwards. */
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
			glUseProgram( hdr_prog_up );
	} else
#endif
	{
#ifdef LR_ARB_PASSES
			qglBindProgramARB( GL_FRAGMENT_PROGRAM_ARB, hdr_arb_up );
#endif
	}
			glEnable( GL_BLEND );
			glBlendFunc( GL_ONE, GL_ONE );
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
			glUniform1f( hdr_up_loc_radius, 1.0f );
	}
#endif
			/* radius is 1.0 here, so env[0].xy is just the texel size:
			   the ARB pass takes the already-scaled offset rather than
			   multiplying per tap. */
			for ( i = convN - 1; i > 0; i-- ) {
				int pw = ( hdr_w / 4 ) >> i, ph = ( hdr_h / 4 ) >> i;
				int dw = ( hdr_w / 4 ) >> ( i - 1 ), dh = ( hdr_h / 4 ) >> ( i - 1 );
				if ( pw < 1 ) pw = 1;
				if ( ph < 1 ) ph = 1;
				if ( dw < 1 ) dw = 1;
				if ( dh < 1 ) dh = 1;
				glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_conv_fbo[i - 1] );
				glViewport( 0, 0, dw, dh );
				glBindTexture( GL_TEXTURE_2D, hdr_conv_tex[i] );
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
				glUniform2f( hdr_up_loc_texel, 1.0f / (float)pw, 1.0f / (float)ph );
	} else
#endif
	{
#ifdef LR_ARB_PASSES
				{
					const float texel[4] = { 1.0f / (float)pw, 1.0f / (float)ph, 0.0f, 0.0f };
					qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 0, texel );
				}
#endif
	}
				glDrawArrays( GL_TRIANGLES, 0, 3 );
			}
			glDisable( GL_BLEND );
		} else {
		/* tight band blur: A -> B (H), B -> A (V) */
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
		glUseProgram( hdr_prog_blur );
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_bloom_fbo[1] );
		glBindTexture( GL_TEXTURE_2D, hdr_bloom_tex[0] );
		glUniform2f( hdr_blur_loc_dir, 1.0f / qw, 0.0f );
		glDrawArrays( GL_TRIANGLES, 0, 3 );
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_bloom_fbo[0] );
		glBindTexture( GL_TEXTURE_2D, hdr_bloom_tex[1] );
		glUniform2f( hdr_blur_loc_dir, 0.0f, 1.0f / qh );
		glDrawArrays( GL_TRIANGLES, 0, 3 );
	} else
#endif
	{
#ifdef LR_ARB_PASSES
		{
			const float dh[4] = { 1.0f / qw, 0.0f, 0.0f, 0.0f };
			const float dv[4] = { 0.0f, 1.0f / qh, 0.0f, 0.0f };
			qglBindProgramARB( GL_FRAGMENT_PROGRAM_ARB, hdr_arb_blur );
			glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_bloom_fbo[1] );
			glBindTexture( GL_TEXTURE_2D, hdr_bloom_tex[0] );
			qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 0, dh );
			glDrawArrays( GL_TRIANGLES, 0, 3 );
			glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_bloom_fbo[0] );
			glBindTexture( GL_TEXTURE_2D, hdr_bloom_tex[1] );
			qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 0, dv );
			glDrawArrays( GL_TRIANGLES, 0, 3 );
		}
#endif
	}
		/* wide band: the horizontal pass runs at 1/16 sampling the
		   already-blurred 1/4 band, so the 4x downsample rides along
		   with it. The previous seed was a dedicated draw through the
		   blur program with uDir = (0,0) - five bilinear fetches all
		   landing on the same texel, weights summing to 1, i.e. an
		   expensive copy. One draw and four fetches less per frame,
		   and nothing about the result changes except that the wide
		   band is no longer point-sampled at the downsample. */
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_bloom_fbo[3] );
		glViewport( 0, 0, sw, sh );
		glBindTexture( GL_TEXTURE_2D, hdr_bloom_tex[0] );
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
		glUniform2f( hdr_blur_loc_dir, 1.0f / sw, 0.0f );
	} else
#endif
	{
#ifdef LR_ARB_PASSES
		{
			const float dh[4] = { 1.0f / sw, 0.0f, 0.0f, 0.0f };
			qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 0, dh );
		}
#endif
	}
		glDrawArrays( GL_TRIANGLES, 0, 3 );
		glBindFramebuffer( RARCH_GL_FRAMEBUFFER, hdr_bloom_fbo[2] );
		glBindTexture( GL_TEXTURE_2D, hdr_bloom_tex[3] );
#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
		glUniform2f( hdr_blur_loc_dir, 0.0f, 1.0f / sh );
	} else
#endif
	{
#ifdef LR_ARB_PASSES
		{
			const float dv[4] = { 0.0f, 1.0f / sh, 0.0f, 0.0f };
			qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 0, dv );
		}
#endif
	}
		glDrawArrays( GL_TRIANGLES, 0, 3 );
		}
	}


	glBindFramebuffer( RARCH_GL_FRAMEBUFFER, dstFbo );
#ifdef HAVE_OPENGLES
	/* the frontend reads only colour; its depth need not be loaded */
	gles_invalidate( dstFbo, false, true );
#endif
	/* The presentation viewport is the frontend's size, not the scene's.
	 * These were the same number until supersampling split them, at
	 * which point hdr_w here meant "draw the fullscreen triangle twice
	 * as large as the buffer" - only its lower-left quarter landed, and
	 * the picture arrived magnified 2x.  The dump scene that should
	 * have caught it was a checkerboard, and magnifying a periodic
	 * pattern reproduces the pattern; the dump now carries an
	 * off-centre marker whose output position is asserted instead. */
	glViewport( 0, 0, scr_width, scr_height );

#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
	glUseProgram( hdr_prog );
	}
#endif

	/*
	   Band weights, and with them the total bloom energy.

	   Every filter in both chains has weights summing to exactly 1, and
	   both chains are linear, so the integrated bloom a given extraction
	   produces is just the sum of the band weights - the ratio between
	   the two modes is a constant, independent of scene content. The
	   two-band path sums 0.22 + 0.14 = 0.36. The pyramid contributes one
	   unit-gain term per level, so dividing 0.36 by the level count
	   matches it exactly rather than by eye.

	   Convolution bloom still looks dimmer at the core of a highlight.
	   That is the trade: the same energy spread over a far wider point
	   spread means a lower peak and a longer tail.
	*/
	bandW0 = convN ? 0.36f / (float)convN : 0.22f;
	bandW1 = convN ? 0.0f : 0.14f;
	glActiveTexture( GL_TEXTURE1 );
	glBindTexture( GL_TEXTURE_2D, convN ? hdr_conv_tex[0] : hdr_bloom_tex[0] );
	glActiveTexture( GL_TEXTURE2 );
	glBindTexture( GL_TEXTURE_2D, convN ? hdr_conv_tex[0] : hdr_bloom_tex[2] );
	glActiveTexture( GL_TEXTURE0 );
	glBindTexture( GL_TEXTURE_2D, hdr_inplace ? hdr_inplace_tex : hdr_tex );
	/* in place: each texel is read once and written once past the barrier */
	if ( hdr_inplace )
		hdr_texture_barrier();
	/* wraps every 64 frames; the pattern only has to keep moving */
	const float frameN = (float)( hdr_frame_counter++ & 63u );

#ifdef LR_GLSL_PASSES
	if ( LR_GLSL() ) {
	glUniform1i( hdr_loc_tex, 0 );
	glUniform1i( hdr_loc_bloomT, 1 );
	if ( hdr_rolloff_mode == HDR_ROLLOFF_ACES2FULL ) {
		/* the tables, built here because the peak can move after the
		 * program is built, and only this runs every frame */
		if ( hdr_aces2_loc_lut < 0 || !hdr_aces2_build( hdr_aces2_wanted_peak > 0.0f
				? hdr_aces2_wanted_peak : 1000.0f ) ) {
			if ( log_cb ) {
				log_cb( RETRO_LOG_WARN,
					"[boom3] HDR: ACES 2.0 tables unavailable, using the tone scale\n" );
			}
			hdr_rolloff_mode = HDR_ROLLOFF_ACES2;
		} else {
			/* an absolute transform in units of 100 nits: paper white
			 * is its exposure, as on the ARB path */
			hdr_aces2_exposure = paperWhite / 100.0f;
			hdr_aces2_set_uniforms();
			glActiveTexture( GL_TEXTURE3 );
			glBindTexture( GL_TEXTURE_2D, hdr_aces2_lut );
			glActiveTexture( GL_TEXTURE0 );
		}
	}
	glUniform1i( hdr_loc_bloomW, 2 );
	glUniform1f( hdr_loc_bloomAmt, haveBloom ? hdr_bloom_amount : 0.0f );
	if ( hdr_loc_outenc >= 0 )
		glUniform2f( hdr_loc_outenc, hdr_out_enc(), hdr_out_lsb() );
	if ( hdr_loc_hldesat >= 0 ) {
		int on = hdr_hl_desat == 1
				&& hdr_rolloff_mode != HDR_ROLLOFF_NEUTRAL
				&& hdr_rolloff_mode != HDR_ROLLOFF_ACES2FULL
				&& hdr_rolloff_mode != HDR_ROLLOFF_AGX;
		glUniform1f( hdr_loc_hldesat, on ? 1.0f : 0.0f );
	}
	if ( hdr_loc_ssaa >= 0 ) {
		if ( hdr_ssaa == 2 && hdr_w > 0 && hdr_h > 0 ) {
			/* z selects the resolve: 0 Karis, 1 geometric mean for
			 * Filmic Log, 2 the Neutral derivative weighting */
			float sel = 0.0f;
			if ( hdr_rolloff_mode == HDR_ROLLOFF_FILMICLOG
					|| hdr_rolloff_mode == HDR_ROLLOFF_AGX )
				sel = 1.0f;
			else if ( hdr_rolloff_mode == HDR_ROLLOFF_NEUTRAL )
				sel = 2.0f;
			else if ( hdr_rolloff_mode == HDR_ROLLOFF_GT )
				sel = 3.0f;
			glUniform3f( hdr_loc_ssaa, 0.5f / (float)hdr_w, 0.5f / (float)hdr_h, sel );
		} else
			glUniform3f( hdr_loc_ssaa, 0.0f, 0.0f, 0.0f );
	}
	if ( hdr_loc_ca >= 0 ) {
		/* the same strengths the ARB path bakes in */
		glUniform1f( hdr_loc_ca,
				hdr_chroma_ab >= 3 ? 0.0088400f
				: hdr_chroma_ab == 2 ? 0.0044200f
				: hdr_chroma_ab == 1 ? 0.0022100f : 0.0f );
	}
	if ( hdr_loc_hal >= 0 ) {
		/* the same weights the ARB path bakes in */
		glUniform3f( hdr_loc_hal,
				1.0f,
				hdr_halation == 2 ? 0.72f : hdr_halation == 1 ? 0.86f : 1.0f,
				hdr_halation == 2 ? 0.45f : hdr_halation == 1 ? 0.70f : 1.0f );
	}
	glUniform2f( hdr_loc_bandW, bandW0, bandW1 );
	glUniform1f( hdr_loc_encScale, 1.0f / hdr_scene_encode_scale );
	if ( hdr_rolloff_mode == HDR_ROLLOFF_FILMICLOG && hdr_filmic_build() ) {
		glActiveTexture( GL_TEXTURE3 );
		glBindTexture( GL_TEXTURE_2D, hdr_filmic_lut );
		glActiveTexture( GL_TEXTURE4 );
		glBindTexture( GL_TEXTURE_2D, hdr_filmic_desat );
		glActiveTexture( GL_TEXTURE0 );
		if ( hdr_loc_film_desat >= 0 ) {
			glUniform1i( hdr_loc_film_desat, 4 );
		}
		if ( hdr_loc_film_lut >= 0 ) {
			glUniform1i( hdr_loc_film_lut, 3 );
		}
	}
	if ( hdr_loc_film >= 0 ) {
		/* x is the post-cube rescale, z the normalisation; both move with
		 * the range option.  y is unused now that the contrast curve is a
		 * lookup rather than a sigmoid with a pivot. */
		float ft[2];
		hdr_filmiclog_terms( ft );
		glUniform3f( hdr_loc_film, ft[0], 0.0f, ft[1] );
	}
	glUniform1f( hdr_loc_frame, frameN );
	{
		/* ACES 2.0 is an absolute transform in units of 100 nits, and it
		 * lands in its own limiting gamut: the scale into PQ is its own
		 * unit and the gamut stage converts from that gamut, as on the
		 * ARB path. */
		const bool aces2Abs = ( hdr_rolloff_mode == HDR_ROLLOFF_ACES2FULL
				&& hdr_aces2_lut != 0 );
		const float *a2m = hdr_aces2_to_output();
		glUniformMatrix3fv( hdr_loc_mat, 1, GL_FALSE, aces2Abs ? a2m : mat );
		glUniform4f( hdr_loc_parms, hdr_out_scale( aces2Abs ? 100.0f : paperWhite ), H,
				(float)hdr_rolloff_mode, 0.75f /* Reinhard knee */ );
	}
	/* Same 0.75 knee as the Reinhard roll-off: expansion starts where
	 * the diffuse range ends, so the two meet at the same place. */
	glUniform2f( hdr_loc_expand, (float)hdr_expand_mode, 0.75f );
	{
		float as, an;
		hdr_shoulder_params( hdr_rolloff_mode, H, &as, &an );
		{
			double l0, S0, S1, C2;
			hdr_gt_params( hdr_gt_toe, hdr_gt_shoulder, &l0, &S0, &S1, &C2 );
			glUniform3f( hdr_loc_aces, as, an, (float)hdr_gt_norm() );
			hdr_gt_s0_last = (float)S0;
			glUniform4f( hdr_loc_gt, hdr_gt_toe, (float)S0,
					(float)( 1.0 - S1 ), (float)C2 );
		}
	}
	}
#endif

#ifdef LR_ARB_PASSES
	if ( !LR_GLSL() ) {
	{
		/* The band-weight branch the GLSL took on a uniform is a choice
		   of program here, so the second bloom fetch is still skipped
		   rather than multiplied by zero. */
		const float eknee = 0.75f;
		/* Every curve here outputs "1.0 means paper white", so the scale
		 * into PQ is paperWhite/10000.  ACES 2.0 does not: it is an
		 * absolute transform whose output is in units of 100 nits, the
		 * reference white its whole derivation is built on - which is
		 * why 18% scene grey leaves it at 0.10 rather than at some
		 * fraction of the user's paper white.
		 *
		 * Scaling it by paperWhite instead would multiply the entire
		 * calibration by paperWhite/100: at the common 200 the picture
		 * comes out a stop bright, with mid grey at 29 nits where the
		 * transform placed it at 14.5.  So this mode scales by its own
		 * unit and the paper-white setting stops applying to it, which
		 * is the point of an absolute transform. */
		const bool aces2Abs = ( hdr_rolloff_mode == HDR_ROLLOFF_ACES2FULL
				&& hdr_aces2_lut != 0 );
		/* The paper-white setting still does what a brightness control
		 * should, it just acts a stage earlier: the scene is exposed by
		 * paperWhite/100 and the transform then decides luminance from
		 * that.  Measured at a 1000 nit peak, scene white leaves at 107
		 * nits for a setting of 100 and 206 for 200 - so the setting
		 * still moves the picture roughly where it says, while the
		 * highlight roll-off stays the transform's rather than becoming
		 * a straight multiply. */
		hdr_aces2_exposure = aces2Abs ? ( paperWhite / 100.0f ) : 1.0f;
		const float p0[4] = { hdr_out_scale( aces2Abs ? 100.0f : paperWhite ), H,
				(float)hdr_rolloff_mode, 0.75f };
		const float p1[4] = { (float)hdr_expand_mode, eknee,
				1.0f / ( 1.0f - eknee < 1e-4f ? 1e-4f : 1.0f - eknee ), 0.0f };
		const float p2[4] = { 1.0f / hdr_scene_encode_scale,
				haveBloom ? hdr_bloom_amount : 0.0f, bandW0, bandW1 };
		const float p3[4] = { frameN * 3.0f, 0.6180339887f, hdr_out_lsb(), 0.0f };
		/* rows, from the column-major matrix the GLSL upload uses */
		/* ACES 2.0 lands in the output primaries itself, so the gamut
		 * stage that follows it is fed identity rows.  Rotating an
		 * already-finished colour a second time is the failure this
		 * avoids, and it would look like a colour cast rather than
		 * anything obviously broken. */
		const bool aces2 = ( hdr_rolloff_mode == HDR_ROLLOFF_ACES2FULL && hdr_aces2_lut != 0 );
		/* ACES 2.0 lands in whichever gamut it was told to limit to, so
		 * the stage after it converts from that to the Rec.2020 the PQ
		 * encode expects - identity only when the two are the same.
		 * The matrices already exist for the ordinary gamut modes. */
		const float *a2m = hdr_aces2_to_output();
		const float *gm  = aces2 ? a2m : mat;
		const float r0[4] = { gm[0], gm[3], gm[6], 0.0f };
		const float r1[4] = { gm[1], gm[4], gm[7], 0.0f };
		const float r2[4] = { gm[2], gm[5], gm[8], 0.0f };
		{
			/* env[35]: the supersample half-texel offsets.  env[10] was
			 * the first choice and produced a production screenshot of
			 * green/magenta ghosting: ACES 2.0's declarations bind
			 * env[10] through env[34] as curve parameters, so the
			 * offsets clobbered inA and inA's own upload fed the taps a
			 * curve coefficient as a UV offset.  The lesson is that env
			 * slots are claimed declaratively in PARAM statements, not
			 * just in upload calls, and a grep of uploads is not an
			 * audit.  Uploaded for
			 * every curve, not just Filmic Log - the first placement sat
			 * inside that branch, and the harness's Reinhard case caught
			 * it as offsets that never arrived.  Zero when off, so even
			 * a stale program with the Karis fetch collapses to the
			 * driver's box filter. */
			float p10[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			if ( hdr_ssaa == 2 && hdr_w > 0 && hdr_h > 0 ) {
				p10[0] = 0.5f / (float)hdr_w;
				p10[1] = 0.5f / (float)hdr_h;
			}
			if ( hdr_ssaa_env_override >= 0.0f ) {
				p10[0] = p10[1] = hdr_ssaa_env_override;
			}
			qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 35, p10 );
		}
		qglBindProgramARB( GL_FRAGMENT_PROGRAM_ARB,
				!haveBloom ? hdr_arb_comp0 : bandW1 > 0.0f ? hdr_arb_comp2 : hdr_arb_comp1 );
		qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 0, p0 );
		qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 1, p1 );
		qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 2, p2 );
		qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 3, p3 );
		qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 4, r0 );
		qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 5, r1 );
		qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 6, r2 );
		if ( hdr_rolloff_mode == HDR_ROLLOFF_FILMICLOG && hdr_filmic_build() ) {
			glActiveTexture( GL_TEXTURE3 );
			glBindTexture( GL_TEXTURE_2D, hdr_filmic_lut );
			glActiveTexture( GL_TEXTURE4 );
			glBindTexture( GL_TEXTURE_2D, hdr_filmic_desat );
			glActiveTexture( GL_TEXTURE0 );
		}
		if ( aces2 ) {
			/* hdr_arb_ready returns early once the programs are loaded
			 * and the mode is unchanged, so a peak that moves
			 * afterwards would never reach the table build and the
			 * transform would stay solved for the old display.  This
			 * costs a float compare per frame and rebuilds only when
			 * the peak really moves. */
			hdr_aces2_build( hdr_aces2_wanted_peak > 0.0f
					? hdr_aces2_wanted_peak : 1000.0f );
			hdr_aces2_set_env();
			glActiveTexture( GL_TEXTURE3 );
			glBindTexture( GL_TEXTURE_2D, hdr_aces2_lut );
			glActiveTexture( GL_TEXTURE0 );
		}
		{
			float as, an, p7[4];
			hdr_shoulder_params( hdr_rolloff_mode, H, &as, &an );
			p7[0] = as; p7[1] = an; p7[2] = 0.0f; p7[3] = 0.0f;
			qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 7, p7 );
			{
				double l0, S0, S1, C2;
				float p8[4], p9[4];
				hdr_gt_params( hdr_gt_toe, hdr_gt_shoulder, &l0, &S0, &S1, &C2 );
				/* env[8].x is GT's toe for the GT program and Filmic
				 * Log's normalisation for that one; only one curve is
				 * ever built into a program, so they cannot collide */
				p8[0] = ( hdr_rolloff_mode == HDR_ROLLOFF_FILMICLOG )
						? hdr_filmiclog_norm() : hdr_gt_toe;
				p8[1] = (float)S0;
				p8[2] = (float)( 1.0 - S1 ); p8[3] = (float)C2;
				p9[0] = 1.0f / hdr_gt_toe;   p9[1] = (float)hdr_gt_norm();
				/* the two spare slots carry Filmic Log's encode scale
				 * and pivot - both curves cannot be selected at once,
				 * so they share the register rather than each taking
				 * one and pushing the count up for every program */
				{
					/* env[9].w is the post-cube rescale, which is where
					 * the range option acts; env[8].x below carries the
					 * normalisation. */
					float ft[2];
					hdr_filmiclog_terms( ft );
					p9[2] = 0.0f;   p9[3] = ft[0];
				}
				qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 8, p8 );
				qglProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 9, p9 );
			}
			{
			}
		}
	}
	}
#endif

	glDrawArrays( GL_TRIANGLES, 0, 3 );

#ifdef LR_ARB_PASSES
	if ( !LR_GLSL() ) {
	/* Hand the pipeline back: while an ARB target is enabled it
	   overrides any bound program object, so leaving it on would take
	   the game's own rendering next frame with it. */
	qglDisable( GL_FRAGMENT_PROGRAM_ARB );
	qglDisable( GL_VERTEX_PROGRAM_ARB );
	}
#endif
	glDisableVertexAttribArray( 0 );
	glActiveTexture( GL_TEXTURE1 );
	glBindTexture( GL_TEXTURE_2D, 0 );
	glActiveTexture( GL_TEXTURE2 );
	glBindTexture( GL_TEXTURE_2D, 0 );
	glActiveTexture( GL_TEXTURE0 );
	glUseProgram( 0 );
	/* engine state is restored by glsm on the next STATE_BIND; the
	   depth mask matters before that, so put it back */
	glDepthMask( GL_TRUE );
}

#ifdef BOOM3_NATIVE_RENDERERS
static bool vk_presented;   /* the render thread handed a frame image to the frontend */

/* the end of retro_run: the render thread's frame, then the frontend's
 * turn with it */
static void vk_present( void ) {
	RB_VK_Sync();
#ifdef BOOM3_DEKO3D_RENDERER
	/* The deko3d interface is called from this thread and no other, and
	 * the frame may have been recorded on the render thread: its image
	 * and fence go to the frontend here, the render thread joined. */
	if ( LR_DEKO3D() && vk_presented ) {
		deko3d_present();
	}
#endif
#ifdef BOOM3_METAL_RENDERER
	/* The same holds of the Metal interface: the frame's texture goes to
	 * the frontend here.  Its command buffers were committed when the
	 * frame ended, so the frontend's own work on the queue follows them. */
	if ( LR_METAL() && vk_presented ) {
		metal_present();
	}
#endif
	video_cb( vk_presented ? RETRO_HW_FRAME_BUFFER_VALID : NULL, scr_width, scr_height, 0 );
	if ( vk_presented ) {
		vkb_presented();
	}
	vk_presented = false;
}

/* The Vulkan frame opens on its first draw: straight into the frontend's
 * image when nothing comes between the scene and the screen, else into a
 * scene image the composite resolves (the supersample, the HDR curves). */
void RB_VK_BeginFrame( void ) {
	if ( !vkb_ready() ) {
		return;
	}
	/* a changed scene format (an HDR toggle) means a new set of
	 * pipelines: built here, before the frame, not at its draws */
	{
		static enum vkb_format warmed = VKB_FORMAT_COUNT;
		/* and so does a changed polygon offset; asked first so that it is
		 * asked every frame */
		const bool offsets = RB_VK_OffsetsChanged();
		if ( RB_VK_SceneFormat() != warmed || offsets ) {
			warmed = RB_VK_SceneFormat();
			RB_VK_WarmPipelines();
			hdr_vk_warm();
		}
	}
	/* the scene pipeline draws into the frame image itself and the
	 * display transform runs on it in place: the frame image takes the
	 * scene's format */
	if ( hdr_vk_scene_in_frame() ) {
		vkb_frame_format( RB_VK_SceneFormat() );
		vkb_begin_frame( VKB_TARGET_FRAME, scr_width, scr_height, RB_VK_SceneFormat() );
		return;
	}
	vkb_frame_format( hdr_vk_frame_format() );
	if ( hdr_output_active || hdr_ssaa == 2 ) {
		int sw, sh;
		RB_VK_SceneSize( &sw, &sh );
		if ( vkb_begin_frame( VKB_TARGET_SCENE, sw, sh, RB_VK_SceneFormat() ) ) {
			/* the 24-bit supersample resolves through the plain blit; the
			 * display transform draws the frame itself (hdr_present_vk) */
			float parms[4][4];
			memset( parms, 0, sizeof( parms ) );
			vkb_set_composite( VKB_PROGRAM_BLIT, parms, 0 );
		}
		return;
	}
	vkb_begin_frame( VKB_TARGET_FRAME, scr_width, scr_height, VKB_FORMAT_RGBA8 );
}
#endif

void GLimp_SwapBuffers() {
#ifdef BOOM3_NATIVE_RENDERERS
   if ( LR_NATIVE() ) {
      /* on the render thread: the frame goes to the frontend's image here
       * and to the frontend itself at the end of retro_run (vk_present) */
      hdr_present( 0 );
      vk_presented = vkb_end_frame() != 0;
      return;
   }
#endif
   /*
      No flush before the handoff: in one context, command order already
      gives the frontend the finished frame, and a frontend reading it
      from a shared context flushes ours itself - by making its own
      context current (an implicit flush), or by its fence and flush.
   */
   /* 30-bit HDR: convert the scene target into the frontend framebuffer
      before presentation; 24-bit mode skips straight past. */
   ssaa_reconcile();

#ifdef BOOM3_VR
   if ( vr_active )
   {
      vr_present( (GLuint)hw_render.get_current_framebuffer() );
   } else
#endif
   {
      hdr_present((GLuint)hw_render.get_current_framebuffer());
      ldr_present((GLuint)hw_render.get_current_framebuffer());
   }

#ifdef BOOM3_GLSL_RENDERERS
   if ( R_GLSLRenderer() )
      RB_GLSL_EndFrame();   /* the uniform buffer binding points, untracked by glsm */
#endif
   if (!libretro_shared_context)
      glsm_ctl(GLSM_CTL_STATE_UNBIND, NULL);

#ifdef BOOM3_VR
   video_cb( RETRO_HW_FRAME_BUFFER_VALID,
      vr_active ? vr_eye_w * 2 : scr_width, vr_active ? vr_eye_h : scr_height, 0 );
#else
	video_cb(RETRO_HW_FRAME_BUFFER_VALID, scr_width, scr_height, 0);
#endif
   if (!libretro_shared_context)
      glsm_ctl(GLSM_CTL_STATE_BIND, NULL);
	glBindFramebuffer(RARCH_GL_FRAMEBUFFER, hw_render.get_current_framebuffer());
	hdr_bind_scene();   /* loading-screen pumps and the next frame render here */
	vertexCache.InvalidateBindings();   /* the present passes bound their own buffers */

	/* A map load runs synchronously inside a single retro_run(): the engine
	 * pumps the loading screen through UpdateScreen()->GLimp_SwapBuffers()
	 * many times before common->Frame() returns. Without help the frontend
	 * receives no audio and no frame-time advance for that whole span, so it
	 * sees one multi-second frame - an audio underrun and a large
	 * frametime-deviation spike.
	 *
	 * Keep the frontend fed by uploading this displayed frame's worth of
	 * SILENCE and advancing the frame clock. Crucially we do NOT mix the
	 * sound world here: MixFrame* would advance the deterministic sound
	 * clock for frames that are not game tics, desyncing audio once the map
	 * starts. Silence keeps the buffer full without touching game state, so
	 * the load stays deterministic (verified: post-load audio unchanged)
	 * while the frontend lifecycle no longer stalls. Gated on the load flag
	 * so normal in-game presentation is untouched. */
	extern bool G_SessionInsideMapChange(void);
	if (!first_boot && G_SessionInsideMapChange()) {
		audio_upload_silence();
	}
}

void retro_cheat_reset(void)
{}

void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
   (void)index;
   (void)enabled;
   (void)code;
}

void retro_reset(void)
{
}

void retro_set_rumble_strong(void)
{
}

void retro_unset_rumble_strong(void)
{
}

void retro_set_audio_sample(retro_audio_sample_t cb)
{
   audio_cb = cb;
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb)
{
   audio_batch_cb = cb;
}

void retro_set_input_poll(retro_input_poll_t cb)
{
   poll_cb = cb;
}

void retro_set_input_state(retro_input_state_t cb)
{
   input_cb = cb;
}

void retro_set_video_refresh(retro_video_refresh_t cb)
{
   video_cb = cb;
}

static void RetroReleaseState(void);

void retro_unload_game(void)
{
	// common->Init() only runs on the first retro_run(); if the frontend
	// unloads before ever running a frame, shutting down an uninitialized
	// engine would touch unconstructed subsystems.
	// the built state's buffer belongs to the engine heap, which
	// common->Shutdown() takes down: release it now rather than from
	// the static file's destructor at process exit
	sessLocal.ImageForget();
	RetroReleaseState();
	b3link_unload();

	/* programs made on the draw path, for the host's gate: every one is
	 * meant to have been built at init or at an option change, so 0 */
	if (log_cb && !LR_NATIVE())
		log_cb(RETRO_LOG_INFO, "boom3: gl programs %u, made on the draw path %u\n",
		      (unsigned)r_programCount, (unsigned)r_programMisses);
	if (log_cb && !first_boot)
		log_cb(RETRO_LOG_INFO, "boom3: game frames %u, heap allocations %u, renderer allocations %u, file bytes read %u\n",
		      census_frames, census_heap, census_renderer, census_read);
	census_frames = census_heap = census_renderer = census_read = 0;
	r_programCount = r_programMisses = 0;

	// (a game can go while it is still starting)
	if (common && Com_InitStarted()) {
		try {
			common->Shutdown();
		} catch ( idFatalException &e ) {
			engine_broken = true;
			if (log_cb)
				log_cb(RETRO_LOG_ERROR, "[boom3] the engine did not shut down: %s\n", e.error);
		} catch ( idException &e ) {
			engine_broken = true;
			if (log_cb)
				log_cb(RETRO_LOG_ERROR, "[boom3] the engine did not shut down: %s\n", e.error);
		}
	}
	game_failed = false;

	// reset for a potential re-load within the same core instance
	extern void LibRetro_ResetInputQueues(void);
	LibRetro_ResetInputQueues();
	memset(&input_seen, 0, sizeof(input_seen));
	audio_output_float = false;
	memset(&audio_float_cb, 0, sizeof(audio_float_cb));
	first_boot = true;
	initial_resolution_set = false;
	quit_requested = false;
#ifdef BOOM3_VR
	if ( vr_hold_state.active )
		vr_clear_map();
	memset( &vr_hold_state, 0, sizeof( vr_hold_state ) );
	vr_active = false;
	vr_recenter_req = true;
#endif
	disc_unload();
}

unsigned retro_get_region(void)
{
   return RETRO_REGION_NTSC;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info *info, size_t num)
{
   (void)type;
   (void)info;
   (void)num;
   return false;
}

/* ============ savestates ============
 * v1: route retro_serialize through the engine's own savegame machinery,
 * which already serializes complete game state (entities, scripts, physics,
 * player). SaveGame is synchronous; LoadGame restores synchronously via
 * ExecuteMapChange. retro_savestate_active suppresses all rendering side
 * effects during both. The state buffer is the .save file's bytes, with
 * the mixer's, the input's and the motion in between two tics behind them:
 * a restored run goes on with the same pictures and sound.
 *
 * Properties (declared via serialization quirks): variable size per state,
 * endian- and platform-dependent (the savegame format writes native types),
 * and a restore is a synchronous map load.  Run-ahead has a way of its own,
 * below.
 */
extern bool retro_savestate_active;
extern bool retro_savestate_input;	/* ... and has the input's state with it */
#define RETRO_STATE_NAME "retro_state"

/*
   Scoped owner for retro_savestate_active.

   idCommonLocal::Frame() wraps its whole body in catch( idException & ),
   which is what makes retro_run survive an ERP_DROP. The savestate
   entry points do not go through Frame(): they call sessLocal.SaveGame
   and sessLocal.LoadGame directly, so nothing was catching an
   idException thrown underneath them.

   That is not a theoretical path. ExecuteMapChange calls
   common->Error( "couldn't load %s" ) when the map named in the state
   is missing, and common->Error throws for ERP_DROP. A state carried
   between installs, mods, or core versions - which the format
   deliberately allows to be version- and platform-dependent - lands
   exactly there.

   The consequences were both bad. The flag stayed true forever, and
   every user of it fails closed: UpdateScreen returns immediately, so
   no frame is ever rendered again and the HDR present pass never runs.
   A permanently black screen from one bad state. And the exception
   unwound out of retro_unserialize into the frontend, which is C and
   has no handler for it - undefined behaviour at the ABI boundary.

   The destructor restores the flag on every exit path, and the callers
   below stop anything escaping into the frontend.
*/
class RetroSaveStateScope {
public:
	RetroSaveStateScope()  { retro_savestate_active = true; }
	~RetroSaveStateScope() { retro_savestate_active = retro_savestate_input = false; }
};

/* The built state lives in the memory file it was serialized into, and
 * retro_serialize copies from there straight to the frontend's buffer.
 * It used to be copied out into a byte list first, so every state cost
 * two full-size copies instead of one - a multi-megabyte memcpy per
 * build, and under run-ahead that is per frame.  idFile_Memory owns the
 * buffer for as long as it lives, so the file is what persists. */
static idFile_Memory retro_state_file( RETRO_STATE_NAME ".save" );
static int retro_state_len;
/* the frame it is of: above 60 fps there are frames without a tic, and the
 * sound and the input go on in them */
static uint64_t retro_state_frame = (uint64_t)-1;

/* The state of a session with no map up - the main menu, or a map on
 * its way in: it has no game in it, and restoring it ends the game that
 * is running and returns to the menu.  With it the core has a state
 * from its first frame on, so a frontend never reads "no state yet" as
 * "no states", and a game state loads from the menu. */
static const char retro_menu_state[16] = "BOOM3 MENU v1\0\0";

static void RetroReleaseState(void)
{
	retro_state_file.Clear( true );
	retro_state_len = 0;
	retro_state_frame = (uint64_t)-1;
}

static bool RetroBuildState(void)
{
	if (first_boot || game_failed)
		return false;	// the engine is not up: nothing to describe yet

	/* mapSpawned gates the cache, not the other way round. A cache entry
	 * describes a spawned map; if there is no longer one, the entry is
	 * stale no matter what frame it is of, and serving it would hand the
	 * frontend a state for a session that has ended. */
	if (!sessLocal.mapSpawned) {
		retro_state_file.Clear(false);
		retro_state_file.Write(retro_menu_state, sizeof(retro_menu_state));
		retro_state_len = sizeof(retro_menu_state);
		retro_state_frame = (uint64_t)-1;
		return true;
	}

	if (retro_state_frame == Core_FrameCount() && retro_state_len > 0)
		return true;	// still current

	// serialize straight into memory: no disk I/O anywhere in this path
	/* Reuse the file, keeping its allocation: Clear(false) rewinds it
	 * without giving the buffer back, so a steady-state build neither
	 * allocates nor grows. */
	idFile_Memory &mem = retro_state_file;
	const int prevLen = retro_state_len;
	retro_state_len = 0;
	mem.Clear(false);
	if (prevLen > 0)
		mem.SetGranularity(prevLen + 65536);
	int stT0 = Core_Milliseconds();
	bool ok = false;
	try {
		RetroSaveStateScope guard;
		ok = sessLocal.SaveGame(RETRO_STATE_NAME, true, NULL, &mem);
	} catch ( idException &e ) {
		if (log_cb) log_cb(RETRO_LOG_ERROR, "[boom3] state: SaveGame threw: %s\n", e.error);
		return false;
	} catch ( idFatalException &e ) {
		game_fail(e.error);
		return false;
	} catch ( ... ) {
		if (log_cb) log_cb(RETRO_LOG_ERROR, "[boom3] state: SaveGame threw\n");
		return false;
	}
	int stT1 = Core_Milliseconds();
	if (ok) {
		/* Append the mixer's DSP section (see WriteDSPState) with a
		 * trailing [size]['SND4'] footer. LoadGame reads its own chunks
		 * and ignores trailing bytes, so the savegame parser is
		 * untouched; unserialize locates the section from the footer. */
		idSoundWorldLocal *sw = static_cast<idSoundWorldLocal *>(soundSystem->GetPlayingSoundWorld());
		if (sw) {
			int before = mem.Length();
			sw->WriteDSPState(&mem);
			/*
			 * v3 footer additions, after the DSP blob:
			 *  - the output sample rate. Every sample-time field in the
			 *    state (trigger times, the sound clock, the DSP stream
			 *    states) is in output samples; loading under a different
			 *    doom_sound_samplerate silently misinterprets all of
			 *    them. The reader skips this whole section on mismatch
			 *    and says so, instead of failing subtly.
			 *  - the audio pacing accumulators. They define the per-run
			 *    block-size sequence, and block boundaries shape the mix
			 *    (per-block gain ramps, per-block reverb param steps):
			 *    without them, post-restore audio is bit-reproducible
			 *    only if the restore happens to land on the same
			 *    accumulator phase as the save.
			 */
			/*
			 * v4: the input ahead of them, with its size behind it.  What is
			 * held and where the view is turned to go on from there, in place
			 * of being started afresh as a loaded savegame's are.
			 */
			int input = mem.Length();
			mem.WriteInt((int)sizeof(input_seen));
			mem.WriteInt((int)doom_devices[0]);
			mem.WriteInt(framerate);
			mem.WriteInt(Com_GetTicPhase());
			mem.WriteInt(com_ticNumber);
			mem.Write(&input_seen, sizeof(input_seen));
			usercmdGen->WriteToSavestate(&mem);
			sessLocal.rw->WriteMotionToSavestate(&mem);
			mem.WriteInt(mem.Length() - input);
			mem.WriteInt((int)sample_rate);
			mem.WriteInt(audio_rem_acc);
			mem.WriteInt(audio_frame_carry);
			int payload = mem.Length() - before;
			mem.WriteInt(payload);
			mem.WriteInt(0x34444E53);	/* 'SND4' */
		}
	}
	/* the audit numbers for the fast-savestate work: what a state build
	 * actually costs, split game-vs-dsp. Logged only on cache misses, so
	 * run-ahead's per-frame serialize stays silent once cached. */
	if (log_cb) log_cb(RETRO_LOG_INFO, "[boom3] state build: game %dms dsp %dms size %d\n",
			stT1 - stT0, Core_Milliseconds() - stT1, mem.Length());
	if (!ok || mem.Length() <= 0) {
		if (log_cb) log_cb(RETRO_LOG_INFO, "[boom3] state: SaveGame ok=%d len=%d\n", (int)ok, mem.Length());
		return false;
	}

	retro_state_len = mem.Length();
	retro_state_frame = Core_FrameCount();
	return true;
}

/*
 * The states of a run-ahead or of preemptive frames, which take one in every
 * frame and go back to one a few frames old: nothing but the number of one that
 * stays in here (idSessionLocal::ImageSave).  A state is let go of once another
 * is asked for at its place in memory, and the frontend's wish to go back to one
 * from before a change that can not be undone is refused, which it takes for
 * that.
 *
 * In a menu or with a level on its way in there is nothing to go back to: such
 * a state is none, and going back to it leaves all as it is.
 *
 * It takes a frontend that says which frames do not last
 * (GET_EXECUTION_PHASE); all others, and a second instance, get whole states.
 * The frontend asks for the size once, maybe in the menu, and keeps to it: it
 * is told one with room for any, and a state says at its end what it is.
 *
 * A frontend that takes retro_savestate_lifetime says itself when it is done
 * with one. It gets no whole ones then, so that the size is that of a number,
 * and keeps as many as there can be for its rewind.
 */
#define RETRO_AHEAD_ROOM   (32 * 1024 * 1024)
#define RETRO_AHEAD_STATES MEM_IMAGES
#define RETRO_AHEAD_IDLE   20	/* frames without a state asked for: it is over */
enum { RETRO_AHEAD_WHOLE, RETRO_AHEAD_IMAGE, RETRO_AHEAD_NONE };
typedef struct {
	char     magic[8];
	uint32_t kind;
	uint32_t value;			/* the length of a whole one, and the others' number */
} retro_ahead_t;
static const char retro_ahead_magic[8] = { 'B', '3', 'A', 'H', 'E', 'A', 'D', '2' };
static uint32_t retro_ahead_number;	/* of the last state given */
static bool retro_ahead_seen;		/* a frame that does not last, since the last state */
static int  retro_ahead_idle;
static bool retro_ahead_lifetime;	/* the frontend tells when one is done with */
static struct {
	uint32_t     number;
	unsigned int image;
	const void  *at;			/* NULL once another is there */
	decltype(input_seen) input;
	int rem_acc, frame_carry;
} retro_ahead[RETRO_AHEAD_STATES];	/* by the image's number */

static int RetroAheadContext(void)
{
	int context = RETRO_SAVESTATE_CONTEXT_NORMAL;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT, &context))
		return RETRO_SAVESTATE_CONTEXT_NORMAL;
	return context;
}

/* ahead of every frame */
static void RetroAheadFrame(void)
{
	int phase = RETRO_EXECUTION_PHASE_RETAINED;
	if (environ_cb(RETRO_ENVIRONMENT_GET_EXECUTION_PHASE, &phase) && phase == RETRO_EXECUTION_PHASE_SPECULATIVE)
		retro_ahead_seen = true, retro_ahead_idle = 0;
	if (++retro_ahead_idle > RETRO_AHEAD_IDLE) {
		if (retro_ahead_lifetime)
			retro_ahead_seen = false;
		else
			sessLocal.ImageForget();
	}
	sessLocal.ImageAhead(phase == RETRO_EXECUTION_PHASE_SPECULATIVE
			&& Mem_GameImageNewest() != MEM_IMAGE_NONE);
}

/* whatever was at data is not going to be gone back to */
static void RetroAheadLetGo(const void *data)
{
	const unsigned int newest = Mem_GameImageNewest();
	unsigned int image = Mem_GameImageOldest();
	bool oldest = true;
	if (newest == MEM_IMAGE_NONE)
		return;
	for (; image <= newest; image++) {
		if (retro_ahead[image % RETRO_AHEAD_STATES].at == data)
			retro_ahead[image % RETRO_AHEAD_STATES].at = NULL;
		if (oldest && retro_ahead[image % RETRO_AHEAD_STATES].at) {
			oldest = false;
			sessLocal.ImageForget(image);
		}
	}
	if (oldest)
		sessLocal.ImageForget();
}

static bool RetroAheadSave(const void *data)
{
	unsigned int image = MEM_IMAGE_NONE;
	if (first_boot || game_failed)
		return false;
	try {
		RetroSaveStateScope guard;
		image = sessLocal.ImageSave();
	} catch ( idFatalException &e ) {
		game_fail(e.error);
	} catch ( ... ) {
		if (log_cb) log_cb(RETRO_LOG_ERROR, "[boom3] run-ahead: the save threw\n");
	}
	if (image == MEM_IMAGE_NONE)
		return false;
	retro_ahead[image % RETRO_AHEAD_STATES].number      = retro_ahead_number;
	retro_ahead[image % RETRO_AHEAD_STATES].image       = image;
	retro_ahead[image % RETRO_AHEAD_STATES].at          = data;
	retro_ahead[image % RETRO_AHEAD_STATES].input       = input_seen;
	retro_ahead[image % RETRO_AHEAD_STATES].rem_acc     = audio_rem_acc;
	retro_ahead[image % RETRO_AHEAD_STATES].frame_carry = audio_frame_carry;
	return true;
}

static bool RetroAheadRestore(uint32_t number)
{
	bool ok = false;
	int i;
	for (i = 0; i < RETRO_AHEAD_STATES; i++)
		if (retro_ahead[i].number == number)
			break;
	if (i == RETRO_AHEAD_STATES)
		return false;
	retro_state_frame = (uint64_t)-1;
	try {
		RetroSaveStateScope guard;
		ok = sessLocal.ImageRestore(retro_ahead[i].image);
		/* run-ahead goes back to one once */
		if (ok && retro_ahead_seen && !retro_ahead_lifetime)
			sessLocal.ImageForget();
	} catch ( idFatalException &e ) {
		game_fail(e.error);
		return false;
	} catch ( ... ) {
		if (log_cb) log_cb(RETRO_LOG_ERROR, "[boom3] run-ahead: the restore threw\n");
		return false;
	}
	if (ok) {
		input_seen        = retro_ahead[i].input;
		audio_rem_acc     = retro_ahead[i].rem_acc;
		audio_frame_carry = retro_ahead[i].frame_carry;
	}
	return ok;
}

/* the frontend is done with one */
static void RETRO_CALLCONV RetroAheadRelease(const void *data, size_t size)
{
	retro_ahead_t tail;
	unsigned int image = Mem_GameImageOldest();
	const unsigned int newest = Mem_GameImageNewest();
	memcpy(&tail, data, sizeof(tail));
	if (tail.kind != RETRO_AHEAD_IMAGE || newest == MEM_IMAGE_NONE)
		return;
	for (; image <= newest; image++) {
		if (retro_ahead[image % RETRO_AHEAD_STATES].number == tail.value) {
			retro_ahead[image % RETRO_AHEAD_STATES].at = NULL;
			break;
		}
	}
	/* those before the oldest there is still a use for go */
	for (image = Mem_GameImageOldest(); image <= newest; image++)
		if (retro_ahead[image % RETRO_AHEAD_STATES].at)
			break;
	if (image > newest)
		sessLocal.ImageForget();
	else if (image != Mem_GameImageOldest())
		sessLocal.ImageForget(image);
}

static void RetroAheadLifetime(void)
{
	struct retro_savestate_lifetime lifetime;
	memset(&lifetime, 0, sizeof(lifetime));
	lifetime.version     = 2;
	lifetime.release     = RetroAheadRelease;
	lifetime.max_states  = RETRO_AHEAD_STATES;
	retro_ahead_lifetime = environ_cb(RETRO_ENVIRONMENT_SET_SAVESTATE_LIFETIME, &lifetime);
}

/* there is no game to be gone back to */
static bool RetroAheadNone(void)
{
	return !sessLocal.mapSpawned || sessLocal.guiActive || sessLocal.MapLoadInProgress();
}

size_t retro_serialize_size(void)
{
	const int context = RetroAheadContext();
	if (context == RETRO_SAVESTATE_CONTEXT_SAME_INSTANCE_MANAGED)
		return game_failed ? 0 : sizeof(retro_ahead_t);
	if (context == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE) {
		/* it is being set up, as one or the other */
		retro_ahead_seen = false;
		sessLocal.ImageForget();
	}
	if (context == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE
			|| context == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_BINARY) {
		/* RetroArch asks ahead of the first frame, which is what brings the
		 * engine up, and takes a 0 for no states at all */
		if (first_boot)
			return game_failed ? 0 : RETRO_AHEAD_ROOM;
		if (!RetroBuildState())
			return 0;
		const size_t room = (size_t)retro_state_len * 2 + sizeof(retro_ahead_t);
		return room > RETRO_AHEAD_ROOM ? (room + 0xFFFFF) & ~(size_t)0xFFFFF : RETRO_AHEAD_ROOM;
	}
	if (!RetroBuildState())
		return 0;
	return (size_t)retro_state_len;
}

bool retro_serialize(void *data_, size_t size)
{
	const int context = RetroAheadContext();
	if (context == RETRO_SAVESTATE_CONTEXT_SAME_INSTANCE_MANAGED) {
		retro_ahead_t state;
		memcpy(state.magic, retro_ahead_magic, sizeof(state.magic));
		if (size < sizeof(state) || game_failed)
			return false;
		if (!++retro_ahead_number)
			retro_ahead_number = 1;
		state.value = retro_ahead_number;
		state.kind  = RETRO_AHEAD_IMAGE;
		if (RetroAheadNone() && !(retro_ahead_seen && sessLocal.mapSpawned))
			state.kind = RETRO_AHEAD_NONE;
		else if (!RetroAheadSave(data_)) {
			if (!RetroAheadNone())
				return false;
			state.kind = RETRO_AHEAD_NONE;
		}
		memcpy(data_, &state, sizeof(state));
		return true;
	}
	if (size >= sizeof(retro_ahead_t)
			&& (context == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE
				|| context == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_BINARY)) {
		retro_ahead_t tail;
		memcpy(tail.magic, retro_ahead_magic, sizeof(tail.magic));
		tail.kind = RETRO_AHEAD_WHOLE;
		int phase;
		if (context == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE
				&& environ_cb(RETRO_ENVIRONMENT_GET_EXECUTION_PHASE, &phase)) {
			if (!++retro_ahead_number)
				retro_ahead_number = 1;
			retro_ahead_idle = 0;
			RetroAheadLetGo(data_);
			/* a run-ahead does nothing in a menu in the frames that do not last */
			if ((!RetroAheadNone() || (retro_ahead_seen && sessLocal.mapSpawned)) && RetroAheadSave(data_))
				tail.kind = RETRO_AHEAD_IMAGE;
			else if (RetroAheadNone())
				tail.kind = RETRO_AHEAD_NONE;
			tail.value       = retro_ahead_number;
			retro_ahead_seen = false;
		}
		if (tail.kind == RETRO_AHEAD_WHOLE && first_boot && !game_failed) {
			tail.value = sizeof(retro_menu_state);
			memcpy(data_, retro_menu_state, sizeof(retro_menu_state));
		}
		else if (tail.kind == RETRO_AHEAD_WHOLE) {
			if (!RetroBuildState() || size - sizeof(tail) < (size_t)retro_state_len)
				return false;
			tail.value = retro_state_len;
			memcpy(data_, retro_state_file.GetDataPtr(), retro_state_len);
		}
		memcpy((char *)data_ + size - sizeof(tail), &tail, sizeof(tail));
		return true;
	}
	if (!RetroBuildState())
		return false;
	if (size < (size_t)retro_state_len)
		return false;
	memcpy(data_, retro_state_file.GetDataPtr(), retro_state_len);
	return true;
}

bool retro_unserialize(const void *data_, size_t size)
{
	if (!data_ || size == 0 || game_failed)
		return false;

	if (size >= sizeof(retro_ahead_t)) {
		retro_ahead_t tail;
		memcpy(&tail, (const char *)data_ + size - sizeof(tail), sizeof(tail));
		if (!memcmp(tail.magic, retro_ahead_magic, sizeof(tail.magic))) {
			/* (the frontend goes back to one from before the engine is up, too) */
			if (tail.kind == RETRO_AHEAD_NONE)
				return first_boot || RetroAheadNone() || tail.value == retro_ahead_number;
			if (tail.kind == RETRO_AHEAD_IMAGE)
				return !first_boot && RetroAheadRestore(tail.value);
			if (tail.value == 0 || tail.value > size - sizeof(tail))
				return false;
			/* (as above, for a frontend that gets whole states) */
			if (tail.value == sizeof(retro_menu_state) && !memcmp(data_, retro_menu_state, tail.value))
				return true;
			size = tail.value;
		}
	}
	if (first_boot || !fileSystem || !fileSystem->IsInitialized())
		return false;
	sessLocal.ImageForget();

	if (size == sizeof(retro_menu_state) && !memcmp(data_, retro_menu_state, size)) {
		/* a map on its way in cannot be called off from here */
		if (sessLocal.MapLoadInProgress())
			return false;
		retro_state_frame = (uint64_t)-1;
		if (sessLocal.mapSpawned) {
			try {
				RetroSaveStateScope guard;
				cmdSystem->BufferCommandText(CMD_EXEC_NOW, "disconnect\n");
			} catch ( idFatalException &e ) {
				game_fail(e.error);
				return false;
			} catch ( ... ) {
				if (log_cb) log_cb(RETRO_LOG_ERROR, "[boom3] state restore: leaving the game threw\n");
				return false;
			}
		}
		return true;
	}

	// wrap the frontend's buffer in a read-mode memory file: no disk I/O.
	// Heap-allocated because LoadGame's savegameFile lifecycle deletes it
	// (fileSystem->CloseFile) on every exit path.
	idFile_Memory *mem = new idFile_Memory(RETRO_STATE_NAME ".save",
	                                       (const char *)data_, (int)size);

	/* Invalidate before the restore rather than after it. The moment we
	 * commit to loading, the cache describes a game state that is being
	 * torn down, and that is true whether LoadGame succeeds, returns
	 * false, or throws. Doing it on the success path only left the throw
	 * path holding a cache still stamped with the current frame - and
	 * RetroBuildState's cache-hit check would then hand the frontend the
	 * pre-restore state back, after the engine had already dropped to the
	 * menu. */
	retro_state_frame = (uint64_t)-1;

	/* The section behind the savegame, by its footer: the player is to know
	 * while he is read if the input comes with him. */
	const unsigned char *sect = NULL, *input = NULL;
	int payload = 0, input_len = 0;
	if (size >= 8) {
		const unsigned char *bytes = (const unsigned char *)data_;
		int magic;
		memcpy(&magic,   bytes + size - 4, 4);
		memcpy(&payload, bytes + size - 8, 4);
		/* 'SND2' footers from older builds fail the magic check and are
		 * skipped cleanly, which is the correct migration: the DSP
		 * section is same-binary-contract data anyway. */
		if ((magic == 0x33444E53 || magic == 0x34444E53) && payload > 32 && (size_t)payload <= size - 8) {
			sect = bytes + size - 8 - payload;
			if (magic == 0x34444E53) {
				memcpy(&input_len, sect + payload - 16, 4);
				if (input_len > (int)(20 + sizeof(input_seen)) && input_len < payload - 16) {
					int head[2];
					input = sect + payload - 16 - input_len;
					memcpy(head, input, sizeof(head));
					/* what is held on another device is not held on this one */
					if (head[0] != (int)sizeof(input_seen) || head[1] != (int)doom_devices[0])
						input = NULL;
				}
			}
		}
	}

	int stT0 = Core_Milliseconds();
	bool ok = false;
	try {
		RetroSaveStateScope guard;
		retro_savestate_input = input != NULL;
		if (input) {
			/* the clock of what is drawn on the screen rather than in the
			 * level: under run-ahead it went at twice its speed */
			int tic;
			memcpy(&tic, input + 4 * sizeof(int), sizeof(tic));
			Com_SetTicNumber(tic);
		}
		ok = sessLocal.LoadGame(RETRO_STATE_NAME, mem);
	} catch ( idException &e ) {
		/* LoadGame owns mem's lifetime through savegameFile and closes it
		   on every exit path it takes, including the error one, so it is
		   not ours to free here. */
		if (log_cb) log_cb(RETRO_LOG_ERROR, "[boom3] state restore: LoadGame threw: %s\n", e.error);
		return false;
	} catch ( idFatalException &e ) {
		game_fail(e.error);
		return false;
	} catch ( ... ) {
		if (log_cb) log_cb(RETRO_LOG_ERROR, "[boom3] state restore: LoadGame threw\n");
		return false;
	}
	/* the restore is a synchronous map change today: this number is the
	 * whole case for the same-map fast-restore architecture. */
	if (log_cb) log_cb(RETRO_LOG_INFO, "[boom3] state restore: %dms ok=%d\n",
			Core_Milliseconds() - stT0, (int)ok);

	if (ok && input) {
		int head[5];
		memcpy(head, input, sizeof(head));
		memcpy(&input_seen, input + sizeof(head), sizeof(input_seen));
		idFile_Memory cmds("input", (const char *)input + sizeof(head) + sizeof(input_seen), input_len - (int)(sizeof(head) + sizeof(input_seen)));
		if (usercmdGen->ReadFromSavestate(&cmds) && sessLocal.rw)
			sessLocal.rw->ReadMotionFromSavestate(&cmds);
		if (head[2] == framerate)
			Com_SetTicPhase(head[3]);
	}
	if (ok) {
		/* apply the DSP section after LoadGame has rebuilt the emitters */
		if (sect) {
			int rate = 0, remAcc = 0, carry = 0;
			memcpy(&rate,   sect + payload - 12, 4);
			memcpy(&remAcc, sect + payload - 8,  4);
			memcpy(&carry,  sect + payload - 4,  4);
			if (rate != (int)sample_rate) {
				if (log_cb)
					log_cb(RETRO_LOG_WARN,
						"[boom3] state was saved at %d Hz, running at %u Hz: "
						"skipping the mixer DSP section; sample-time fields in "
						"the savegame keep their saved units, so timing and "
						"pitch of in-flight sounds may be off. Set "
						"doom_sound_samplerate to match the save for exact "
						"restore.\n", rate, sample_rate);
			} else {
				audio_rem_acc     = remAcc;
				audio_frame_carry = carry;
				idSoundWorldLocal *sw = static_cast<idSoundWorldLocal *>(soundSystem->GetPlayingSoundWorld());
				if (sw) {
					idFile_Memory dsp("dsp", (const char *)sect, payload - 12);
					sw->ReadDSPState(&dsp);
				}
			}
		}
	}

	return ok;
}

void *retro_get_memory_data(unsigned id)
{
   (void)id;
   return NULL;
}

size_t retro_get_memory_size(unsigned id)
{
   (void)id;
   return 0;
}

void retro_deinit(void)
{
   libretro_supports_bitmasks = false;
}

void retro_init(void)
{
   struct retro_log_callback log;

   if(environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log))
      log_cb = log.log;
   else
      log_cb = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_INPUT_BITMASKS, NULL))
      libretro_supports_bitmasks = true;

   RetroAheadLifetime();
}

void retro_get_system_info(struct retro_system_info *info)
{
   memset(info, 0, sizeof(*info));
   info->library_name     = "boom3";
   info->library_version  = "v1.5.0" ;
   info->need_fullpath    = true;
   info->valid_extensions = "pk4|iso|img|bin|cue|ccd|m3u|zip"
#ifdef HAVE_RAR
      "|rar"
#endif
#ifdef HAVE_7ZIP
      "|7z|exe"
#endif
      ;
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
   info->timing.fps            = framerate;
   info->timing.sample_rate    = SAMPLE_RATE;

#ifdef BOOM3_VR
   const unsigned w = vr_active ? vr_eye_w * 2 : scr_width;
   const unsigned h = vr_active ? vr_eye_h : scr_height;
   info->geometry.base_width  = info->geometry.max_width  = w;
   info->geometry.base_height = info->geometry.max_height = h;
   info->geometry.aspect_ratio = (float)w / (float)h;
#else
   info->geometry.base_width   = scr_width;
   info->geometry.base_height  = scr_height;
   info->geometry.max_width    = scr_width;
   info->geometry.max_height   = scr_height;
   info->geometry.aspect_ratio = (scr_width * 1.0f) / (scr_height * 1.0f);
#endif
}

void retro_set_environment(retro_environment_t cb)
{
   static bool libretro_supports_option_categories = false;
   static const struct retro_controller_description port_1[] = {
      { "Gamepad Classic", RETRO_DEVICE_JOYPAD },
      { "Gamepad Classic Alt", RETRO_DEVICE_JOYPAD_ALT },
      { "Gamepad Modern", RETRO_DEVICE_MODERN },
      { "RetroKeyboard/RetroMouse", RETRO_DEVICE_KEYBOARD }
   };

   static const struct retro_controller_info ports[] = {
      /*
         num_types said 4 for a 3-entry array since this table was
         written. The frontend only dereferences the phantom fourth
         desc when debug logging is on, so it lay dormant until other
         rodata (the HDR pass's -1.0f triangle constants, whose bit
         pattern was the faulting "pointer") happened to land next to
         the array. sizeof-derived so the count can never desync from
         the table again.
      */
      { port_1, sizeof( port_1 ) / sizeof( port_1[0] ) },
      { 0 },
   };

   environ_cb = cb;

   vfs_hybrid_init( environ_cb, log_cb );

   libretro_set_core_options(environ_cb,
         &libretro_supports_option_categories);

   {
      /* Pull-based visibility.  Pushing on every update_variables was
       * always a change behind, because the frontend renders the option
       * list before the core has parsed the new value; with this the
       * frontend asks and the answer is current.  Frontends without it
       * keep the pushed updates, one change stale but not wrong. */
      struct retro_core_options_update_display_callback ucb;
      ucb.callback = option_display_cb;
      environ_cb( RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK, &ucb );
   }
   cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, (void*)ports);

   struct retro_perf_callback perf;
   if (environ_cb(RETRO_ENVIRONMENT_GET_PERF_INTERFACE, &perf))
      perf_get_time_usec = perf.get_time_usec;
}
