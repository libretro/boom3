/*
 * air_index: the shaders the Metal renderer draws with, as AIR.
 *
 * Made by tools/metal_shaders/compile.sh (air.py index), do not edit.  The
 * table is the Vulkan backend's program table (vk_pipeline.c, sources[])
 * read in its order, so a program number means the same shaders under
 * either backend.  Each header has its library twice: for iOS and tvOS,
 * and for macOS.
 */
#ifndef MTL_AIR_INDEX_H
#define MTL_AIR_INDEX_H

#define MTL_AIR_PRESENT 1

typedef struct mtl_program_source
{
   const unsigned char *vs;
   unsigned             vsBytes;
   const char          *vsName;       /* the function in its library */
   const unsigned char *fs;
   unsigned             fsBytes;
   const char          *fsName;
   unsigned char        layout;       /* enum vkb_vertex_layout */
   unsigned char        fullscreen;   /* takes its triangle from the vertex index */
} mtl_program_source_t;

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

#define MTL_AIR(name) air_##name, (unsigned)sizeof(air_##name), #name

static const mtl_program_source_t mtl_program_sources[VKB_PROGRAM_COUNT] =
{
   { MTL_AIR(zfill_vert), MTL_AIR(zfill_opaque_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_ZFILL_OPAQUE */
   { MTL_AIR(zfill_vert), MTL_AIR(zfill_alpha_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_ZFILL */
   { MTL_AIR(zfill_vert), MTL_AIR(zfill_clip_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_ZFILL_CLIP */
   { MTL_AIR(diffuse_vert), MTL_AIR(diffuse_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_DIFFUSE */
   { MTL_AIR(diffuse_vert), MTL_AIR(diffuse_gui_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_DIFFUSE_GUI */
   { MTL_AIR(skybox_vert), MTL_AIR(cube_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_SKYBOX */
   { MTL_AIR(reflect_vert), MTL_AIR(cube_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_REFLECT */
   { MTL_AIR(diffuse_cube_vert), MTL_AIR(cube_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_DIFFUSE_CUBE */
   { MTL_AIR(blit_vert), MTL_AIR(blit_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_BLIT */
   { MTL_AIR(interaction_vert), MTL_AIR(interaction_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_INTERACTION */
   { MTL_AIR(interaction_phong_vert), MTL_AIR(interaction_phong_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_INTERACTION_PHONG */
   { MTL_AIR(shadow_vert), MTL_AIR(shadow_frag), VKB_VERTEX_SHADOW, 0 }, /* VKB_PROGRAM_SHADOW */
   { MTL_AIR(fog_vert), MTL_AIR(fog_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_FOG */
   { MTL_AIR(blendlight_vert), MTL_AIR(fog_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_BLEND_LIGHT */
   { MTL_AIR(diffuse_vert), MTL_AIR(softparticle_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_SOFT_PARTICLE */
   { MTL_AIR(heathaze_vert), MTL_AIR(heathaze_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_HEAT_HAZE */
   { MTL_AIR(heathaze_mask_vert), MTL_AIR(heathaze_mask_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_HEAT_HAZE_MASK */
   { MTL_AIR(heathaze_mask_vertex_vert), MTL_AIR(heathaze_mask_vertex_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_HEAT_HAZE_MASK_VERTEX */
   { MTL_AIR(colorprocess_vert), MTL_AIR(colorprocess_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_COLOR_PROCESS */
   { MTL_AIR(bumpyenv_vert), MTL_AIR(bumpyenv_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_BUMPY_ENVIRONMENT */
   { MTL_AIR(blit_vert), MTL_AIR(hdr_bright_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_BRIGHT */
   { MTL_AIR(blit_vert), MTL_AIR(hdr_down_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_DOWN */
   { MTL_AIR(blit_vert), MTL_AIR(hdr_down_karis_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_DOWN_KARIS */
   { MTL_AIR(blit_vert), MTL_AIR(hdr_up_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_UP */
   { MTL_AIR(blit_vert), MTL_AIR(hdr_blur_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_BLUR */
   { MTL_AIR(blit_vert), MTL_AIR(hdr_composite_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_COMPOSITE */
   { MTL_AIR(blit_vert), MTL_AIR(hdr_composite_inplace_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_COMPOSITE_INPLACE */
   { MTL_AIR(screen_vert), MTL_AIR(lowres_down_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_LOWRES_DOWN */
   { MTL_AIR(screen_vert), MTL_AIR(lowres_mark_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_LOWRES_MARK */
   { MTL_AIR(screen_vert), MTL_AIR(lowres_composite_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_LOWRES_COMPOSITE */
   { MTL_AIR(diffuse_vert), MTL_AIR(softparticle_keep_frag), VKB_VERTEX_DRAWVERT, 0 }  /* VKB_PROGRAM_SOFT_PARTICLE_KEEP */
};

#undef MTL_AIR

#endif
