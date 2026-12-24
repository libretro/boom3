/*
 * dksh_index: the shader bytecode the drako3d renderer draws with.
 *
 * Made by tools/d3d_shaders/compile.sh (dxbc.py index), do not edit.  The
 * table is the Vulkan backend's program table (vk_pipeline.c, sources[])
 * read in its order, so a program number means the same shaders under
 * either backend.
 */
#ifndef DKO_DKSH_INDEX_H
#define DKO_DKSH_INDEX_H

#define DKO_DKSH_PRESENT 1

typedef struct dko_program_source
{
   const unsigned char *vs;
   unsigned             vsBytes;
   const unsigned char *ps;
   unsigned             psBytes;
   unsigned char        layout;       /* enum vkb_vertex_layout */
   unsigned char        fullscreen;   /* takes its triangle from the vertex index */
} dko_program_source_t;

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
#include "hdr_composite_inplace_frag.h"
#include "screen_vert.h"
#include "lowres_down_frag.h"
#include "lowres_mark_frag.h"
#include "lowres_composite_frag.h"
#include "softparticle_keep_frag.h"
#include "shadow_caps_comp.h"
#include "shadow_sil_comp.h"

#define DKO_BC(name) dksh_##name, (unsigned)sizeof(dksh_##name)

static const dko_program_source_t dko_program_sources[VKB_PROGRAM_COUNT] =
{
   { DKO_BC(zfill_vert), DKO_BC(zfill_opaque_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_ZFILL_OPAQUE */
   { DKO_BC(zfill_vert), DKO_BC(zfill_alpha_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_ZFILL */
   { DKO_BC(zfill_vert), DKO_BC(zfill_clip_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_ZFILL_CLIP */
   { DKO_BC(diffuse_vert), DKO_BC(diffuse_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_DIFFUSE */
   { DKO_BC(diffuse_vert), DKO_BC(diffuse_gui_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_DIFFUSE_GUI */
   { DKO_BC(skybox_vert), DKO_BC(cube_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_SKYBOX */
   { DKO_BC(reflect_vert), DKO_BC(cube_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_REFLECT */
   { DKO_BC(diffuse_cube_vert), DKO_BC(cube_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_DIFFUSE_CUBE */
   { DKO_BC(blit_vert), DKO_BC(blit_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_BLIT */
   { DKO_BC(interaction_vert), DKO_BC(interaction_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_INTERACTION */
   { DKO_BC(interaction_phong_vert), DKO_BC(interaction_phong_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_INTERACTION_PHONG */
   { DKO_BC(shadow_vert), DKO_BC(shadow_frag), VKB_VERTEX_SHADOW, 0 }, /* VKB_PROGRAM_SHADOW */
   { DKO_BC(fog_vert), DKO_BC(fog_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_FOG */
   { DKO_BC(blendlight_vert), DKO_BC(fog_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_BLEND_LIGHT */
   { DKO_BC(diffuse_vert), DKO_BC(softparticle_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_SOFT_PARTICLE */
   { DKO_BC(heathaze_vert), DKO_BC(heathaze_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_HEAT_HAZE */
   { DKO_BC(heathaze_mask_vert), DKO_BC(heathaze_mask_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_HEAT_HAZE_MASK */
   { DKO_BC(heathaze_mask_vertex_vert), DKO_BC(heathaze_mask_vertex_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_HEAT_HAZE_MASK_VERTEX */
   { DKO_BC(colorprocess_vert), DKO_BC(colorprocess_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_COLOR_PROCESS */
   { DKO_BC(bumpyenv_vert), DKO_BC(bumpyenv_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_BUMPY_ENVIRONMENT */
   { DKO_BC(blit_vert), DKO_BC(hdr_bright_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_BRIGHT */
   { DKO_BC(blit_vert), DKO_BC(hdr_down_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_DOWN */
   { DKO_BC(blit_vert), DKO_BC(hdr_down_karis_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_DOWN_KARIS */
   { DKO_BC(blit_vert), DKO_BC(hdr_up_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_UP */
   { DKO_BC(blit_vert), DKO_BC(hdr_blur_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_BLUR */
   { DKO_BC(blit_vert), DKO_BC(hdr_composite_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_COMPOSITE */
   { DKO_BC(blit_vert), DKO_BC(hdr_composite_inplace_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_COMPOSITE_INPLACE */
   { DKO_BC(screen_vert), DKO_BC(lowres_down_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_LOWRES_DOWN */
   { DKO_BC(screen_vert), DKO_BC(lowres_mark_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_LOWRES_MARK */
   { DKO_BC(screen_vert), DKO_BC(lowres_composite_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_LOWRES_COMPOSITE */
   { DKO_BC(diffuse_vert), DKO_BC(softparticle_keep_frag), VKB_VERTEX_DRAWVERT, 0 }  /* VKB_PROGRAM_SOFT_PARTICLE_KEEP */
};

#undef DKO_BC

#endif
