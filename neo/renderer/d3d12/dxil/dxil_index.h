/*
 * dxil_index: the shader bytecode the D3D12 renderer draws with.
 *
 * Made by tools/d3d_shaders/compile.sh (dxbc.py index), do not edit.  The
 * table is the Vulkan backend's program table (vk_pipeline.c, sources[])
 * read in its order, so a program number means the same shaders under
 * either backend.
 */
#ifndef DX12_DXIL_INDEX_H
#define DX12_DXIL_INDEX_H

#define DX12_DXIL_PRESENT 1

typedef struct dx12_program_source
{
   const unsigned char *vs;
   unsigned             vsBytes;
   const unsigned char *ps;
   unsigned             psBytes;
   unsigned char        layout;       /* enum vkb_vertex_layout */
   unsigned char        fullscreen;   /* takes its triangle from the vertex index */
} dx12_program_source_t;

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
#include "shadow_caps_ftz_comp.h"
#include "shadow_caps_preserve_comp.h"
#include "shadow_sil_comp.h"

#define DX12_BC(name) dxil_##name, (unsigned)sizeof(dxil_##name)

static const dx12_program_source_t dx12_program_sources[VKB_PROGRAM_COUNT] =
{
   { DX12_BC(zfill_vert), DX12_BC(zfill_opaque_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_ZFILL_OPAQUE */
   { DX12_BC(zfill_vert), DX12_BC(zfill_alpha_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_ZFILL */
   { DX12_BC(zfill_vert), DX12_BC(zfill_clip_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_ZFILL_CLIP */
   { DX12_BC(diffuse_vert), DX12_BC(diffuse_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_DIFFUSE */
   { DX12_BC(diffuse_vert), DX12_BC(diffuse_gui_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_DIFFUSE_GUI */
   { DX12_BC(skybox_vert), DX12_BC(cube_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_SKYBOX */
   { DX12_BC(reflect_vert), DX12_BC(cube_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_REFLECT */
   { DX12_BC(diffuse_cube_vert), DX12_BC(cube_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_DIFFUSE_CUBE */
   { DX12_BC(blit_vert), DX12_BC(blit_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_BLIT */
   { DX12_BC(interaction_vert), DX12_BC(interaction_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_INTERACTION */
   { DX12_BC(interaction_phong_vert), DX12_BC(interaction_phong_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_INTERACTION_PHONG */
   { DX12_BC(shadow_vert), DX12_BC(shadow_frag), VKB_VERTEX_SHADOW, 0 }, /* VKB_PROGRAM_SHADOW */
   { DX12_BC(fog_vert), DX12_BC(fog_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_FOG */
   { DX12_BC(blendlight_vert), DX12_BC(fog_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_BLEND_LIGHT */
   { DX12_BC(diffuse_vert), DX12_BC(softparticle_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_SOFT_PARTICLE */
   { DX12_BC(heathaze_vert), DX12_BC(heathaze_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_HEAT_HAZE */
   { DX12_BC(heathaze_mask_vert), DX12_BC(heathaze_mask_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_HEAT_HAZE_MASK */
   { DX12_BC(heathaze_mask_vertex_vert), DX12_BC(heathaze_mask_vertex_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_HEAT_HAZE_MASK_VERTEX */
   { DX12_BC(colorprocess_vert), DX12_BC(colorprocess_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_COLOR_PROCESS */
   { DX12_BC(bumpyenv_vert), DX12_BC(bumpyenv_frag), VKB_VERTEX_DRAWVERT, 0 }, /* VKB_PROGRAM_BUMPY_ENVIRONMENT */
   { DX12_BC(blit_vert), DX12_BC(hdr_bright_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_BRIGHT */
   { DX12_BC(blit_vert), DX12_BC(hdr_down_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_DOWN */
   { DX12_BC(blit_vert), DX12_BC(hdr_down_karis_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_DOWN_KARIS */
   { DX12_BC(blit_vert), DX12_BC(hdr_up_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_UP */
   { DX12_BC(blit_vert), DX12_BC(hdr_blur_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_BLUR */
   { DX12_BC(blit_vert), DX12_BC(hdr_composite_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_COMPOSITE */
   { DX12_BC(blit_vert), DX12_BC(hdr_composite_inplace_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_HDR_COMPOSITE_INPLACE */
   { DX12_BC(screen_vert), DX12_BC(lowres_down_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_LOWRES_DOWN */
   { DX12_BC(screen_vert), DX12_BC(lowres_mark_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_LOWRES_MARK */
   { DX12_BC(screen_vert), DX12_BC(lowres_composite_frag), VKB_VERTEX_DRAWVERT, 1 }, /* VKB_PROGRAM_LOWRES_COMPOSITE */
   { DX12_BC(diffuse_vert), DX12_BC(softparticle_keep_frag), VKB_VERTEX_DRAWVERT, 0 }  /* VKB_PROGRAM_SOFT_PARTICLE_KEEP */
};

#undef DX12_BC

#endif
