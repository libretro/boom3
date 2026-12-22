/*
 * d3dbc_index: the shader bytecode the Direct3D 9 renderer draws with.
 *
 * Made by tools/d3d_shaders/compile.sh (d3dbc.py index), do not edit.  The
 * table is the Vulkan backend's program table (vk_pipeline.c, sources[])
 * read in its order, so a program number means the same shaders under
 * either backend.
 *
 * Shader model 3 has no constant buffers.  Beside each shader is where the
 * value of each constant register it reads lies in the blocks the engine
 * fills (vk_backend.h), and the texture unit each sampler register reads.
 */
#ifndef DX9_D3DBC_INDEX_H
#define DX9_D3DBC_INDEX_H

#define DX9_D3DBC_PRESENT 1

enum
{
   DX9_BLOCK_VIEW = 0,     /* the view's block */
   DX9_BLOCK_DRAW,         /* the draw's block: vkb_draw_block_t, or the display transform's */
   DX9_BLOCK_HALF_PIXEL    /* 1 / the target's size: Direct3D 9's pixel centres */
};

typedef struct dx9_shader_constant
{
   unsigned short reg;      /* the first constant register */
   unsigned char  block;
   unsigned char  first;    /* the first float4 of the block that goes there */
   unsigned char  count;    /* float4s */
} dx9_shader_constant_t;

typedef struct dx9_shader_source
{
   const unsigned char         *code;
   unsigned                     bytes;
   const dx9_shader_constant_t *constants;
   unsigned char                numConstants;
   const unsigned char         *units;       /* by sampler register; 255 reads nothing */
   unsigned char                numSamplers;
} dx9_shader_source_t;

typedef struct dx9_program_source
{
   const dx9_shader_source_t *vs;
   const dx9_shader_source_t *ps;
   unsigned char              layout;       /* enum vkb_vertex_layout */
   unsigned char              fullscreen;   /* a triangle of three corners, no geometry */
   unsigned char              inplace;      /* unit 0 is the copy of the frame image */
} dx9_program_source_t;

#include "zfill_vert.h"
#include "zfill_opaque_frag.h"
#include "zfill_alpha_frag.h"
#include "zfill_clip_frag.h"
#include "diffuse_vert.h"
#include "diffuse_frag.h"
#include "diffuse_gui_frag.h"
#include "skybox_vert.h"
#include "cube_frag.h"
#include "reflect_vert.h"
#include "diffuse_cube_vert.h"
#include "blit_vert.h"
#include "blit_frag.h"
#include "interaction_vert.h"
#include "interaction_frag.h"
#include "interaction_phong_vert.h"
#include "interaction_phong_frag.h"
#include "shadow_vert.h"
#include "shadow_frag.h"
#include "fog_vert.h"
#include "fog_frag.h"
#include "blendlight_vert.h"
#include "softparticle_frag.h"
#include "heathaze_vert.h"
#include "heathaze_frag.h"
#include "heathaze_mask_vert.h"
#include "heathaze_mask_frag.h"
#include "heathaze_mask_vertex_vert.h"
#include "heathaze_mask_vertex_frag.h"
#include "colorprocess_vert.h"
#include "colorprocess_frag.h"
#include "bumpyenv_vert.h"
#include "bumpyenv_frag.h"
#include "hdr_bright_frag.h"
#include "hdr_down_frag.h"
#include "hdr_down_karis_frag.h"
#include "hdr_up_frag.h"
#include "hdr_blur_frag.h"
#include "hdr_composite_frag.h"
#include "screen_vert.h"
#include "lowres_down_frag.h"
#include "lowres_mark_frag.h"
#include "lowres_composite_frag.h"
#include "softparticle_keep_frag.h"

static const dx9_program_source_t dx9_program_sources[VKB_PROGRAM_COUNT] =
{
   { &d3dbc_zfill_vert_source, &d3dbc_zfill_opaque_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_ZFILL_OPAQUE */
   { &d3dbc_zfill_vert_source, &d3dbc_zfill_alpha_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_ZFILL */
   { &d3dbc_zfill_vert_source, &d3dbc_zfill_clip_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_ZFILL_CLIP */
   { &d3dbc_diffuse_vert_source, &d3dbc_diffuse_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_DIFFUSE */
   { &d3dbc_diffuse_vert_source, &d3dbc_diffuse_gui_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_DIFFUSE_GUI */
   { &d3dbc_skybox_vert_source, &d3dbc_cube_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_SKYBOX */
   { &d3dbc_reflect_vert_source, &d3dbc_cube_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_REFLECT */
   { &d3dbc_diffuse_cube_vert_source, &d3dbc_cube_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_DIFFUSE_CUBE */
   { &d3dbc_blit_vert_source, &d3dbc_blit_frag_source, VKB_VERTEX_DRAWVERT, 1, 0 }, /* VKB_PROGRAM_BLIT */
   { &d3dbc_interaction_vert_source, &d3dbc_interaction_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_INTERACTION */
   { &d3dbc_interaction_phong_vert_source, &d3dbc_interaction_phong_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_INTERACTION_PHONG */
   { &d3dbc_shadow_vert_source, &d3dbc_shadow_frag_source, VKB_VERTEX_SHADOW, 0, 0 }, /* VKB_PROGRAM_SHADOW */
   { &d3dbc_fog_vert_source, &d3dbc_fog_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_FOG */
   { &d3dbc_blendlight_vert_source, &d3dbc_fog_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_BLEND_LIGHT */
   { &d3dbc_diffuse_vert_source, &d3dbc_softparticle_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_SOFT_PARTICLE */
   { &d3dbc_heathaze_vert_source, &d3dbc_heathaze_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_HEAT_HAZE */
   { &d3dbc_heathaze_mask_vert_source, &d3dbc_heathaze_mask_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_HEAT_HAZE_MASK */
   { &d3dbc_heathaze_mask_vertex_vert_source, &d3dbc_heathaze_mask_vertex_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_HEAT_HAZE_MASK_VERTEX */
   { &d3dbc_colorprocess_vert_source, &d3dbc_colorprocess_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_COLOR_PROCESS */
   { &d3dbc_bumpyenv_vert_source, &d3dbc_bumpyenv_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }, /* VKB_PROGRAM_BUMPY_ENVIRONMENT */
   { &d3dbc_blit_vert_source, &d3dbc_hdr_bright_frag_source, VKB_VERTEX_DRAWVERT, 1, 0 }, /* VKB_PROGRAM_HDR_BRIGHT */
   { &d3dbc_blit_vert_source, &d3dbc_hdr_down_frag_source, VKB_VERTEX_DRAWVERT, 1, 0 }, /* VKB_PROGRAM_HDR_DOWN */
   { &d3dbc_blit_vert_source, &d3dbc_hdr_down_karis_frag_source, VKB_VERTEX_DRAWVERT, 1, 0 }, /* VKB_PROGRAM_HDR_DOWN_KARIS */
   { &d3dbc_blit_vert_source, &d3dbc_hdr_up_frag_source, VKB_VERTEX_DRAWVERT, 1, 0 }, /* VKB_PROGRAM_HDR_UP */
   { &d3dbc_blit_vert_source, &d3dbc_hdr_blur_frag_source, VKB_VERTEX_DRAWVERT, 1, 0 }, /* VKB_PROGRAM_HDR_BLUR */
   { &d3dbc_blit_vert_source, &d3dbc_hdr_composite_frag_source, VKB_VERTEX_DRAWVERT, 1, 0 }, /* VKB_PROGRAM_HDR_COMPOSITE */
   { &d3dbc_blit_vert_source, &d3dbc_hdr_composite_frag_source, VKB_VERTEX_DRAWVERT, 1, 1 }, /* VKB_PROGRAM_HDR_COMPOSITE_INPLACE */
   { &d3dbc_screen_vert_source, &d3dbc_lowres_down_frag_source, VKB_VERTEX_DRAWVERT, 1, 0 }, /* VKB_PROGRAM_LOWRES_DOWN */
   { &d3dbc_screen_vert_source, &d3dbc_lowres_mark_frag_source, VKB_VERTEX_DRAWVERT, 1, 0 }, /* VKB_PROGRAM_LOWRES_MARK */
   { &d3dbc_screen_vert_source, &d3dbc_lowres_composite_frag_source, VKB_VERTEX_DRAWVERT, 1, 0 }, /* VKB_PROGRAM_LOWRES_COMPOSITE */
   { &d3dbc_diffuse_vert_source, &d3dbc_softparticle_keep_frag_source, VKB_VERTEX_DRAWVERT, 0, 0 }  /* VKB_PROGRAM_SOFT_PARTICLE_KEEP */
};

#endif
