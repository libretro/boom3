/*
 * vk_pipeline: the render passes, the one descriptor set layout every
 * program shares, the shader modules from the committed SPIR-V, and the
 * graphics pipelines, made on first use for each combination of program
 * and state the engine draws with.
 */
#include <string.h>

#include "vk_internal.h"

#include "spirv/zfill_vert.h"
#include "spirv/zfill_opaque_frag.h"
#include "spirv/zfill_alpha_frag.h"
#include "spirv/zfill_clip_frag.h"
#include "spirv/diffuse_vert.h"
#include "spirv/diffuse_frag.h"
#include "spirv/diffuse_gui_frag.h"
#include "spirv/skybox_vert.h"
#include "spirv/reflect_vert.h"
#include "spirv/diffuse_cube_vert.h"
#include "spirv/cube_frag.h"
#include "spirv/blit_vert.h"
#include "spirv/screen_vert.h"
#include "spirv/blit_frag.h"
#include "spirv/interaction_vert.h"
#include "spirv/interaction_frag.h"
#include "spirv/interaction_phong_vert.h"
#include "spirv/interaction_phong_frag.h"
#include "spirv/shadow_vert.h"
#include "spirv/shadow_frag.h"
#include "spirv/fog_vert.h"
#include "spirv/blendlight_vert.h"
#include "spirv/fog_frag.h"
#include "spirv/softparticle_frag.h"
#include "spirv/heathaze_vert.h"
#include "spirv/heathaze_mask_vert.h"
#include "spirv/heathaze_mask_vertex_vert.h"
#include "spirv/heathaze_frag.h"
#include "spirv/heathaze_mask_frag.h"
#include "spirv/heathaze_mask_vertex_frag.h"
#include "spirv/colorprocess_vert.h"
#include "spirv/colorprocess_frag.h"
#include "spirv/bumpyenv_vert.h"
#include "spirv/bumpyenv_frag.h"
#include "spirv/hdr_bright_frag.h"
#include "spirv/hdr_down_frag.h"
#include "spirv/hdr_down_karis_frag.h"
#include "spirv/hdr_up_frag.h"
#include "spirv/hdr_blur_frag.h"
#include "spirv/hdr_composite_frag.h"
#include "spirv/hdr_composite_inplace_frag.h"
#include "spirv/lowres_down_frag.h"
#include "spirv/lowres_mark_frag.h"
#include "spirv/lowres_composite_frag.h"
#include "spirv/softparticle_keep_frag.h"

/* the engine's state bits (tr_local.h) */
#define GLS_SRCBLEND_BITS      0x0000000f
#define GLS_DSTBLEND_BITS      0x000000f0
#define GLS_DEPTHMASK          0x00000100
#define GLS_REDMASK            0x00000200
#define GLS_GREENMASK          0x00000400
#define GLS_BLUEMASK           0x00000800
#define GLS_ALPHAMASK          0x00001000
#define GLS_POLYMODE_LINE      0x00002000
#define GLS_DEPTHFUNC_ALWAYS   0x00010000
#define GLS_DEPTHFUNC_EQUAL    0x00020000

typedef struct vkb_program_source
{
   const unsigned int *vert;
   size_t vertBytes;
   const unsigned int *frag;
   size_t fragBytes;
} vkb_program_source_t;

#define SPV(name) spirv_##name, sizeof(spirv_##name)

static const vkb_program_source_t sources[VKB_PROGRAM_COUNT] = {
   { SPV(zfill_vert), SPV(zfill_opaque_frag) },
   { SPV(zfill_vert), SPV(zfill_alpha_frag) },
   { SPV(zfill_vert), SPV(zfill_clip_frag) },
   { SPV(diffuse_vert), SPV(diffuse_frag) },
   { SPV(diffuse_vert), SPV(diffuse_gui_frag) },
   { SPV(skybox_vert), SPV(cube_frag) },
   { SPV(reflect_vert), SPV(cube_frag) },
   { SPV(diffuse_cube_vert), SPV(cube_frag) },
   { SPV(blit_vert), SPV(blit_frag) },
   { SPV(interaction_vert), SPV(interaction_frag) },
   { SPV(interaction_phong_vert), SPV(interaction_phong_frag) },
   { SPV(shadow_vert), SPV(shadow_frag) },
   { SPV(fog_vert), SPV(fog_frag) },
   { SPV(blendlight_vert), SPV(fog_frag) },
   { SPV(diffuse_vert), SPV(softparticle_frag) },
   { SPV(heathaze_vert), SPV(heathaze_frag) },
   { SPV(heathaze_mask_vert), SPV(heathaze_mask_frag) },
   { SPV(heathaze_mask_vertex_vert), SPV(heathaze_mask_vertex_frag) },
   { SPV(colorprocess_vert), SPV(colorprocess_frag) },
   { SPV(bumpyenv_vert), SPV(bumpyenv_frag) },
   { SPV(blit_vert), SPV(hdr_bright_frag) },
   { SPV(blit_vert), SPV(hdr_down_frag) },
   { SPV(blit_vert), SPV(hdr_down_karis_frag) },
   { SPV(blit_vert), SPV(hdr_up_frag) },
   { SPV(blit_vert), SPV(hdr_blur_frag) },
   { SPV(blit_vert), SPV(hdr_composite_frag) },
   { SPV(blit_vert), SPV(hdr_composite_inplace_frag) },
   { SPV(screen_vert), SPV(lowres_down_frag) },
   { SPV(screen_vert), SPV(lowres_mark_frag) },
   { SPV(screen_vert), SPV(lowres_composite_frag) },
   { SPV(diffuse_vert), SPV(softparticle_keep_frag) }
};

static VkShaderModule vkb_module(const unsigned int *code, size_t bytes)
{
   VkShaderModuleCreateInfo ci;
   VkShaderModule m = VK_NULL_HANDLE;
   memset(&ci, 0, sizeof(ci));
   ci.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
   ci.codeSize = bytes;
   ci.pCode    = code;
   if (vk.vkCreateShaderModule(vkb.device, &ci, NULL, &m) != VK_SUCCESS)
      return VK_NULL_HANDLE;
   return m;
}

/* The render pass for a colour format: colour and depth-stencil, both
 * loaded (the engine clears what it clears per view) and kept.  The
 * frontend's image ends readable; the scene's too, for the composite.
 * Its read-only variant keeps the depth-stencil in the read-only layout,
 * so the fragment shader can sample it while the depth test reads it. */
static VkRenderPass vkb_scene_render_pass(enum vkb_format colorFormat, int depthReadOnly)
{
   VkAttachmentDescription att[2];
   VkAttachmentReference colorRef, depthRef;
   VkSubpassDescription sub;
   VkSubpassDependency deps[2];
   VkRenderPassCreateInfo rci;
   VkRenderPass *slot = depthReadOnly ? &vkb.readDepthPass[colorFormat] : &vkb.renderPass[colorFormat];
   const VkImageLayout depthLayout = depthReadOnly
      ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
   if (*slot)
      return *slot;

   memset(att, 0, sizeof(att));
   att[0].format         = vkb_vk_format(colorFormat);
   att[0].samples        = VK_SAMPLE_COUNT_1_BIT;
   att[0].loadOp         = VK_ATTACHMENT_LOAD_OP_LOAD;
   att[0].storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
   att[0].stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
   att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
   att[0].initialLayout  = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
   att[0].finalLayout    = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
   att[1].format         = vkb_depth_stencil_format();
   att[1].samples        = VK_SAMPLE_COUNT_1_BIT;
   att[1].loadOp         = VK_ATTACHMENT_LOAD_OP_LOAD;
   att[1].storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
   att[1].stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_LOAD;
   att[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
   if (depthReadOnly)
   {
      /* nothing written: the contents stay without a store to order
       * after the fragment shader's reads */
      att[1].storeOp        = VK_ATTACHMENT_STORE_OP_NONE_EXT;
      att[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_NONE_EXT;
   }
   att[1].initialLayout  = depthLayout;
   att[1].finalLayout    = depthLayout;

   colorRef.attachment = 0;
   colorRef.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
   depthRef.attachment = 1;
   depthRef.layout     = depthLayout;
   memset(&sub, 0, sizeof(sub));
   sub.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
   sub.colorAttachmentCount    = 1;
   sub.pColorAttachments       = &colorRef;
   sub.pDepthStencilAttachment = &depthRef;

   memset(deps, 0, sizeof(deps));
   deps[0].srcSubpass    = VK_SUBPASS_EXTERNAL;
   deps[0].dstSubpass    = 0;
   deps[0].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
      | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
   deps[0].dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
      | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
   deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
      | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
   deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
      | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
      | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
   deps[1].srcSubpass    = 0;
   deps[1].dstSubpass    = VK_SUBPASS_EXTERNAL;
   deps[1].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
   deps[1].dstStageMask  = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
   deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
   deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;

   memset(&rci, 0, sizeof(rci));
   rci.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
   rci.attachmentCount = 2;
   rci.pAttachments    = att;
   rci.subpassCount    = 1;
   rci.pSubpasses      = &sub;
   rci.dependencyCount = 2;
   rci.pDependencies   = deps;
   if (vk.vkCreateRenderPass(vkb.device, &rci, NULL, slot) != VK_SUCCESS)
      *slot = VK_NULL_HANDLE;
   return *slot;
}

VkRenderPass vkb_render_pass(enum vkb_format colorFormat, int frontend)
{
   (void)frontend;
   return vkb_scene_render_pass(colorFormat, 0);
}

VkRenderPass vkb_read_depth_render_pass(enum vkb_format colorFormat)
{
   return vkb_scene_render_pass(colorFormat, 1);
}

/* a colour-only pass for the post chain's targets: loaded, stored,
 * readable by the next pass */
VkRenderPass vkb_post_render_pass(enum vkb_format colorFormat)
{
   VkAttachmentDescription att;
   VkAttachmentReference colorRef;
   VkSubpassDescription sub;
   VkSubpassDependency deps[2];
   VkRenderPassCreateInfo rci;
   VkRenderPass *slot = &vkb.postPass[colorFormat];
   if (*slot)
      return *slot;
   memset(&att, 0, sizeof(att));
   att.format         = vkb_vk_format(colorFormat);
   att.samples        = VK_SAMPLE_COUNT_1_BIT;
   att.loadOp         = VK_ATTACHMENT_LOAD_OP_LOAD;
   att.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
   att.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
   att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
   att.initialLayout  = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
   att.finalLayout    = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
   colorRef.attachment = 0;
   colorRef.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
   memset(&sub, 0, sizeof(sub));
   sub.pipelineBindPoint    = VK_PIPELINE_BIND_POINT_GRAPHICS;
   sub.colorAttachmentCount = 1;
   sub.pColorAttachments    = &colorRef;
   memset(deps, 0, sizeof(deps));
   deps[0].srcSubpass    = VK_SUBPASS_EXTERNAL;
   deps[0].dstSubpass    = 0;
   deps[0].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
      | VK_PIPELINE_STAGE_TRANSFER_BIT;
   deps[0].dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
   deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
   deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
      | VK_ACCESS_SHADER_READ_BIT;
   deps[1].srcSubpass    = 0;
   deps[1].dstSubpass    = VK_SUBPASS_EXTERNAL;
   deps[1].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
   deps[1].dstStageMask  = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
   deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
   deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
   memset(&rci, 0, sizeof(rci));
   rci.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
   rci.attachmentCount = 1;
   rci.pAttachments    = &att;
   rci.subpassCount    = 1;
   rci.pSubpasses      = &sub;
   rci.dependencyCount = 2;
   rci.pDependencies   = deps;
   if (vk.vkCreateRenderPass(vkb.device, &rci, NULL, slot) != VK_SUCCESS)
      *slot = VK_NULL_HANDLE;
   return *slot;
}

/* The frame image as both the colour attachment and an input attachment
 * of one subpass: each fragment reads the pixel it is about to write,
 * which the self-dependency makes well-defined, in the general layout
 * both uses allow.  The display transform runs on the frame image this
 * way, with no scene image to resolve from. */
VkRenderPass vkb_inplace_render_pass(enum vkb_format colorFormat)
{
   VkAttachmentDescription att;
   VkAttachmentReference colorRef, inputRef;
   VkSubpassDescription sub;
   VkSubpassDependency deps[3];
   VkRenderPassCreateInfo rci;
   VkRenderPass *slot = &vkb.inplacePass[colorFormat];
   if (*slot)
      return *slot;
   memset(&att, 0, sizeof(att));
   att.format         = vkb_vk_format(colorFormat);
   att.samples        = VK_SAMPLE_COUNT_1_BIT;
   att.loadOp         = VK_ATTACHMENT_LOAD_OP_LOAD;
   att.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
   att.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
   att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
   att.initialLayout  = VK_IMAGE_LAYOUT_GENERAL;
   att.finalLayout    = VK_IMAGE_LAYOUT_GENERAL;
   colorRef.attachment = 0;
   colorRef.layout     = VK_IMAGE_LAYOUT_GENERAL;
   inputRef.attachment = 0;
   inputRef.layout     = VK_IMAGE_LAYOUT_GENERAL;
   memset(&sub, 0, sizeof(sub));
   sub.pipelineBindPoint    = VK_PIPELINE_BIND_POINT_GRAPHICS;
   sub.inputAttachmentCount = 1;
   sub.pInputAttachments    = &inputRef;
   sub.colorAttachmentCount = 1;
   sub.pColorAttachments    = &colorRef;
   memset(deps, 0, sizeof(deps));
   deps[0].srcSubpass    = VK_SUBPASS_EXTERNAL;
   deps[0].dstSubpass    = 0;
   deps[0].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
      | VK_PIPELINE_STAGE_TRANSFER_BIT;
   deps[0].dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
   deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
   deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
      | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
   /* the fragment's own pixel, written before it is read again */
   deps[1].srcSubpass      = 0;
   deps[1].dstSubpass      = 0;
   deps[1].srcStageMask    = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
   deps[1].dstStageMask    = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
   deps[1].srcAccessMask   = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
   deps[1].dstAccessMask   = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
   deps[1].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
   deps[2].srcSubpass    = 0;
   deps[2].dstSubpass    = VK_SUBPASS_EXTERNAL;
   deps[2].srcStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
   deps[2].dstStageMask  = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
   deps[2].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
   deps[2].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
   memset(&rci, 0, sizeof(rci));
   rci.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
   rci.attachmentCount = 1;
   rci.pAttachments    = &att;
   rci.subpassCount    = 1;
   rci.pSubpasses      = &sub;
   rci.dependencyCount = 3;
   rci.pDependencies   = deps;
   if (vk.vkCreateRenderPass(vkb.device, &rci, NULL, slot) != VK_SUCCESS)
      *slot = VK_NULL_HANDLE;
   return *slot;
}

int vkb_pipelines_init(void)
{
   VkDescriptorSetLayoutBinding bindings[2 + VKB_MAX_TEXTURE_UNITS + 1];
   VkDescriptorSetLayoutCreateInfo dci;
   VkPipelineLayoutCreateInfo pci;
   unsigned i;

   memset(bindings, 0, sizeof(bindings));
   bindings[0].binding         = 0;
   bindings[0].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
   bindings[0].descriptorCount = 1;
   bindings[0].stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
   bindings[1]                 = bindings[0];
   bindings[1].binding         = 1;
   for (i = 0; i < VKB_MAX_TEXTURE_UNITS; i++)
   {
      bindings[2 + i].binding         = 2 + i;
      bindings[2 + i].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      bindings[2 + i].descriptorCount = 1;
      bindings[2 + i].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_VERTEX_BIT;
   }
   /* the in-place pass's own pixel; left unwritten by every other draw,
    * which is allowed of a binding the program does not read */
   bindings[VKB_BINDING_INPUT].binding         = VKB_BINDING_INPUT;
   bindings[VKB_BINDING_INPUT].descriptorType  = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
   bindings[VKB_BINDING_INPUT].descriptorCount = 1;
   bindings[VKB_BINDING_INPUT].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;
   memset(&dci, 0, sizeof(dci));
   dci.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
   dci.bindingCount = 2 + VKB_MAX_TEXTURE_UNITS + 1;
   dci.pBindings    = bindings;
   if (vk.vkCreateDescriptorSetLayout(vkb.device, &dci, NULL, &vkb.setLayout) != VK_SUCCESS)
      return 0;
   memset(&pci, 0, sizeof(pci));
   pci.sType          = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
   pci.setLayoutCount = 1;
   pci.pSetLayouts    = &vkb.setLayout;
   if (vk.vkCreatePipelineLayout(vkb.device, &pci, NULL, &vkb.pipelineLayout) != VK_SUCCESS)
      return 0;

   for (i = 0; i < VKB_PROGRAM_COUNT; i++)
   {
      vkb.modules[i][0] = vkb_module(sources[i].vert, sources[i].vertBytes);
      vkb.modules[i][1] = vkb_module(sources[i].frag, sources[i].fragBytes);
      if (!vkb.modules[i][0] || !vkb.modules[i][1])
         return 0;
   }
   vkb.pipelineMisses = 0;
   return 1;
}

static unsigned vkb_pipeline_slots(void)
{
   const int count = retro_atomic_load_acquire_int(&vkb.pipelineCount);
   return count > VKB_PIPELINE_SLOTS ? VKB_PIPELINE_SLOTS : (unsigned)count;
}

void vkb_pipelines_shutdown(void)
{
   unsigned i;
   const unsigned count = vkb_pipeline_slots();
   for (i = 0; i < count; i++)
   {
      if (vkb.pipelines[i].pipeline)
         vk.vkDestroyPipeline(vkb.device, vkb.pipelines[i].pipeline, NULL);
      if (vkb.pipelines[i].drawn)
         vk.vkDestroyPipeline(vkb.device, vkb.pipelines[i].drawn, NULL);
   }
   memset(vkb.pipelines, 0, sizeof(vkb.pipelines));
   retro_atomic_store_release_int(&vkb.pipelineCount, 0);
   for (i = 0; i < VKB_PROGRAM_COUNT; i++)
   {
      if (vkb.modules[i][0])
         vk.vkDestroyShaderModule(vkb.device, vkb.modules[i][0], NULL);
      if (vkb.modules[i][1])
         vk.vkDestroyShaderModule(vkb.device, vkb.modules[i][1], NULL);
      vkb.modules[i][0] = vkb.modules[i][1] = VK_NULL_HANDLE;
   }
   for (i = 0; i < VKB_FORMAT_COUNT; i++)
   {
      if (vkb.renderPass[i])
      {
         vk.vkDestroyRenderPass(vkb.device, vkb.renderPass[i], NULL);
         vkb.renderPass[i] = VK_NULL_HANDLE;
      }
      if (vkb.inplacePass[i])
      {
         vk.vkDestroyRenderPass(vkb.device, vkb.inplacePass[i], NULL);
         vkb.inplacePass[i] = VK_NULL_HANDLE;
      }
      if (vkb.readDepthPass[i])
      {
         vk.vkDestroyRenderPass(vkb.device, vkb.readDepthPass[i], NULL);
         vkb.readDepthPass[i] = VK_NULL_HANDLE;
      }
      if (vkb.postPass[i])
      {
         vk.vkDestroyRenderPass(vkb.device, vkb.postPass[i], NULL);
         vkb.postPass[i] = VK_NULL_HANDLE;
      }
   }
   if (vkb.pipelineLayout)
      vk.vkDestroyPipelineLayout(vkb.device, vkb.pipelineLayout, NULL);
   if (vkb.setLayout)
      vk.vkDestroyDescriptorSetLayout(vkb.device, vkb.setLayout, NULL);
   vkb.pipelineLayout = VK_NULL_HANDLE;
   vkb.setLayout      = VK_NULL_HANDLE;
}

static VkBlendFactor vkb_src_factor(unsigned bits)
{
   switch (bits & GLS_SRCBLEND_BITS)
   {
      case 0x1: return VK_BLEND_FACTOR_ZERO;
      case 0x3: return VK_BLEND_FACTOR_DST_COLOR;
      case 0x4: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
      case 0x5: return VK_BLEND_FACTOR_SRC_ALPHA;
      case 0x6: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      case 0x7: return VK_BLEND_FACTOR_DST_ALPHA;
      case 0x8: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
      case 0x9: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
      default:  return VK_BLEND_FACTOR_ONE;
   }
}

static VkBlendFactor vkb_dst_factor(unsigned bits)
{
   switch (bits & GLS_DSTBLEND_BITS)
   {
      case 0x20: return VK_BLEND_FACTOR_ONE;
      case 0x30: return VK_BLEND_FACTOR_SRC_COLOR;
      case 0x40: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
      case 0x50: return VK_BLEND_FACTOR_SRC_ALPHA;
      case 0x60: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      case 0x70: return VK_BLEND_FACTOR_DST_ALPHA;
      case 0x80: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
      default:   return VK_BLEND_FACTOR_ZERO;
   }
}

/* The render pass a pipeline is made against, made itself the first time
 * it is asked for: not something two threads may do at once. */
static VkRenderPass vkb_pipeline_pass(const vkb_pipeline_key_t *key)
{
   const enum vkb_format format = (enum vkb_format)(key->target & ~(VKB_TARGET_POST | VKB_TARGET_INPLACE));
   if (key->target & VKB_TARGET_INPLACE)
      return vkb_inplace_render_pass(format);
   if (key->target & VKB_TARGET_POST)
      return vkb_post_render_pass(format);
   return vkb_scene_render_pass(format, 0);
}

static VkPipeline vkb_pipeline_make(const vkb_pipeline_key_t *key)
{
   const int inplace = (key->target & VKB_TARGET_INPLACE) != 0;
   const int post = (key->target & VKB_TARGET_POST) != 0 || inplace;
   int fullscreen;
   VkPipelineShaderStageCreateInfo stages[2];
   VkVertexInputBindingDescription binding;
   VkVertexInputAttributeDescription attrs[6];
   VkPipelineVertexInputStateCreateInfo vi;
   VkPipelineInputAssemblyStateCreateInfo ia;
   VkPipelineViewportStateCreateInfo vp;
   VkPipelineRasterizationStateCreateInfo rs;
   VkPipelineMultisampleStateCreateInfo ms;
   VkPipelineDepthStencilStateCreateInfo ds;
   VkPipelineColorBlendAttachmentState blend;
   VkPipelineColorBlendStateCreateInfo cb;
   VkDynamicState dynamics[7];
   VkPipelineDynamicStateCreateInfo dy;
   VkGraphicsPipelineCreateInfo gci;
   VkPipeline pipeline = VK_NULL_HANDLE;
   unsigned stateBits = key->stateBits;
   unsigned numAttrs;
   int frontCCW;

   memset(stages, 0, sizeof(stages));
   stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
   stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
   stages[0].module = vkb.modules[key->program][0];
   stages[0].pName  = "main";
   stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
   stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
   stages[1].module = vkb.modules[key->program][1];
   stages[1].pName  = "main";

   memset(&binding, 0, sizeof(binding));
   memset(attrs, 0, sizeof(attrs));
   binding.binding   = 0;
   binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
   if (key->layout == VKB_VERTEX_SHADOW)
   {
      binding.stride     = 16;
      attrs[0].location  = 0;
      attrs[0].format    = VK_FORMAT_R32G32B32A32_SFLOAT;
      attrs[0].offset    = 0;
      numAttrs           = 1;
   }
   else
   {
      /* idDrawVert: xyz 0, st 12, normal 20, tangents 32 and 44, color 56 */
      binding.stride     = 60;
      attrs[0].location  = 0;
      attrs[0].format    = VK_FORMAT_R32G32B32_SFLOAT;
      attrs[0].offset    = 0;
      attrs[1].location  = 1;
      attrs[1].format    = VK_FORMAT_R8G8B8A8_UNORM;
      attrs[1].offset    = 56;
      attrs[2].location  = 2;
      attrs[2].format    = VK_FORMAT_R32G32_SFLOAT;
      attrs[2].offset    = 12;
      attrs[3].location  = 3;
      attrs[3].format    = VK_FORMAT_R32G32B32_SFLOAT;
      attrs[3].offset    = 20;
      attrs[4].location  = 4;
      attrs[4].format    = VK_FORMAT_R32G32B32_SFLOAT;
      attrs[4].offset    = 32;
      attrs[5].location  = 5;
      attrs[5].format    = VK_FORMAT_R32G32B32_SFLOAT;
      attrs[5].offset    = 44;
      numAttrs           = 6;
   }
   /* the fullscreen programs take their triangle from the vertex index,
    * with no vertex buffer bound */
   fullscreen = sources[key->program].vert == spirv_blit_vert
         || sources[key->program].vert == spirv_screen_vert;
   memset(&vi, 0, sizeof(vi));
   vi.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
   vi.vertexBindingDescriptionCount   = fullscreen ? 0 : 1;
   vi.pVertexBindingDescriptions      = &binding;
   vi.vertexAttributeDescriptionCount = fullscreen ? 0 : numAttrs;
   vi.pVertexAttributeDescriptions    = attrs;

   memset(&ia, 0, sizeof(ia));
   ia.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
   ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

   memset(&vp, 0, sizeof(vp));
   vp.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
   vp.viewportCount = 1;
   vp.scissorCount  = 1;

   /* The flipped viewport mirrors the winding: the engine's GL front
    * faces (counter-clockwise, culled for a front-sided material) are
    * this pipeline's back faces, and the cull modes the draws ask for
    * name the Vulkan side.  A mirrored view asks for the other side, as
    * the engine does under GL. */
   frontCCW = 0;
   memset(&rs, 0, sizeof(rs));
   rs.sType            = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
   rs.depthClampEnable = VK_FALSE;    /* the shadow volumes clip at the near plane, as under GL */
   rs.polygonMode      = (key->lineMode || (stateBits & GLS_POLYMODE_LINE)) && vkb.features.fillModeNonSolid
      ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
   rs.cullMode         = key->cull == VKB_CULL_BACK ? VK_CULL_MODE_BACK_BIT
      : key->cull == VKB_CULL_FRONT ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
   rs.frontFace        = frontCCW ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
   rs.depthBiasEnable  = key->polygonOffset ? VK_TRUE : VK_FALSE;
   rs.lineWidth        = 1.0f;

   memset(&ms, 0, sizeof(ms));
   ms.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
   ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

   memset(&ds, 0, sizeof(ds));
   ds.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
   ds.depthTestEnable  = post ? VK_FALSE : VK_TRUE;
   ds.depthWriteEnable = (stateBits & GLS_DEPTHMASK) || post ? VK_FALSE : VK_TRUE;
   ds.depthBoundsTestEnable = key->depthBounds ? VK_TRUE : VK_FALSE;
   ds.maxDepthBounds   = 1.0f;
   ds.depthCompareOp   = (stateBits & GLS_DEPTHFUNC_ALWAYS) ? VK_COMPARE_OP_ALWAYS
      : (stateBits & GLS_DEPTHFUNC_EQUAL) ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL;
   if (key->stencil != VKB_STENCIL_OFF && !post)
   {
      VkStencilOpState front, back;
      memset(&front, 0, sizeof(front));
      front.compareOp = VK_COMPARE_OP_ALWAYS;
      front.failOp = front.passOp = front.depthFailOp = VK_STENCIL_OP_KEEP;
      back = front;
      switch (key->stencil)
      {
         case VKB_STENCIL_TEST:
            /* the reference against the stencil: 128 >= a shadowed count */
            front.compareOp = back.compareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
            break;
         /* the engine's GL back face is this pipeline's front (the
          * winding note above), so the ops GL puts on the back go on
          * the front */
         case VKB_STENCIL_SHADOW_PASS:
            front.passOp = VK_STENCIL_OP_INCREMENT_AND_CLAMP;
            back.passOp  = VK_STENCIL_OP_DECREMENT_AND_CLAMP;
            break;
         case VKB_STENCIL_SHADOW_FAIL:
            front.depthFailOp = VK_STENCIL_OP_DECREMENT_AND_CLAMP;
            back.depthFailOp  = VK_STENCIL_OP_INCREMENT_AND_CLAMP;
            break;
         case VKB_STENCIL_MARK:
            front.passOp = back.passOp = VK_STENCIL_OP_REPLACE;
            break;
         case VKB_STENCIL_MARKED:
            front.compareOp = back.compareOp = VK_COMPARE_OP_EQUAL;
            break;
         case VKB_STENCIL_UNMARKED:
            front.compareOp = back.compareOp = VK_COMPARE_OP_NOT_EQUAL;
            break;
         default:
            break;
      }
      ds.stencilTestEnable = VK_TRUE;
      if (key->mirror && key->stencil != VKB_STENCIL_TEST)
      {
         ds.front = back;
         ds.back  = front;
      }
      else
      {
         ds.front = front;
         ds.back  = back;
      }
   }

   memset(&blend, 0, sizeof(blend));
   blend.blendEnable         = ((stateBits & GLS_SRCBLEND_BITS) != 0 || (stateBits & GLS_DSTBLEND_BITS) != 0)
      ? VK_TRUE : VK_FALSE;
   blend.srcColorBlendFactor = vkb_src_factor(stateBits);
   blend.dstColorBlendFactor = vkb_dst_factor(stateBits);
   blend.colorBlendOp        = VK_BLEND_OP_ADD;
   blend.srcAlphaBlendFactor = blend.srcColorBlendFactor;
   blend.dstAlphaBlendFactor = blend.dstColorBlendFactor;
   blend.alphaBlendOp        = VK_BLEND_OP_ADD;
   blend.colorWriteMask      = ((stateBits & GLS_REDMASK) ? 0 : VK_COLOR_COMPONENT_R_BIT)
      | ((stateBits & GLS_GREENMASK) ? 0 : VK_COLOR_COMPONENT_G_BIT)
      | ((stateBits & GLS_BLUEMASK) ? 0 : VK_COLOR_COMPONENT_B_BIT)
      | ((stateBits & GLS_ALPHAMASK) ? 0 : VK_COLOR_COMPONENT_A_BIT);
   if (key->transmit)
   {
      /* alpha keeps what is left of the destination */
      blend.blendEnable         = VK_TRUE;
      blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
      blend.colorWriteMask     |= VK_COLOR_COMPONENT_A_BIT;
   }
   memset(&cb, 0, sizeof(cb));
   cb.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
   cb.attachmentCount = 1;
   cb.pAttachments    = &blend;

   dynamics[0] = VK_DYNAMIC_STATE_VIEWPORT;
   dynamics[1] = VK_DYNAMIC_STATE_SCISSOR;
   dynamics[2] = VK_DYNAMIC_STATE_DEPTH_BIAS;
   dynamics[3] = VK_DYNAMIC_STATE_STENCIL_REFERENCE;
   dynamics[4] = VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK;
   dynamics[5] = VK_DYNAMIC_STATE_STENCIL_WRITE_MASK;
   memset(&dy, 0, sizeof(dy));
   dy.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
   dynamics[6] = VK_DYNAMIC_STATE_DEPTH_BOUNDS;
   dy.dynamicStateCount = key->depthBounds ? 7 : 6;
   dy.pDynamicStates    = dynamics;

   memset(&gci, 0, sizeof(gci));
   gci.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
   gci.stageCount          = 2;
   gci.pStages             = stages;
   gci.pVertexInputState   = &vi;
   gci.pInputAssemblyState = &ia;
   gci.pViewportState      = &vp;
   gci.pRasterizationState = &rs;
   gci.pMultisampleState   = &ms;
   gci.pDepthStencilState  = &ds;
   gci.pColorBlendState    = &cb;
   gci.pDynamicState       = &dy;
   gci.layout              = vkb.pipelineLayout;
   /* Through the calls that make a pass the first time it is asked for,
    * not out of their tables: pipelines are warmed for a scene format
    * before the first target of that format exists - at an HDR toggle,
    * ahead of the frame that makes the scene image - and the table's slot
    * is still empty then.  A pipeline made against no render pass is not
    * one the device has to honour: its blend state belongs to the pass's
    * attachments. */
   gci.renderPass          = vkb_pipeline_pass(key);
   gci.subpass             = 0;
   if (gci.renderPass == VK_NULL_HANDLE)
      return VK_NULL_HANDLE;
   if (vk.vkCreateGraphicsPipelines(vkb.device, vkb.pipelineCache, 1, &gci, NULL, &pipeline) != VK_SUCCESS)
      return VK_NULL_HANDLE;
   return pipeline;
}

/* The state bits a pipeline reads: blend factors, the depth and colour
 * masks, the line fill mode and the depth function.  The alpha test
 * bits are the shader's, through its block, so two stages apart only in
 * those share a pipeline. */
#define VKB_PIPELINE_STATE_BITS (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_DEPTHMASK \
      | GLS_REDMASK | GLS_GREENMASK | GLS_BLUEMASK | GLS_ALPHAMASK | GLS_POLYMODE_LINE \
      | GLS_DEPTHFUNC_ALWAYS | GLS_DEPTHFUNC_EQUAL)

void vkb_pipeline_key_normalize(vkb_pipeline_key_t *key)
{
   key->stateBits &= VKB_PIPELINE_STATE_BITS;
   /* line mode is one thing whichever way it is asked for */
   if (key->stateBits & GLS_POLYMODE_LINE)
   {
      key->stateBits &= ~(unsigned)GLS_POLYMODE_LINE;
      key->lineMode = 1;
   }
   if (!vkb.features.fillModeNonSolid)
      key->lineMode = 0;
   if (!vkb.features.depthBounds)
      key->depthBounds = 0;
   /* a mirror view swaps the stencil's faces; with the stencil off, or
    * a face-symmetric test, the pipeline is the same one */
   if (key->stencil == VKB_STENCIL_OFF || key->stencil == VKB_STENCIL_TEST)
      key->mirror = 0;
}

static vkb_pipeline_slot_t *vkb_pipeline_find(const vkb_pipeline_key_t *key)
{
   const unsigned count = vkb_pipeline_slots();
   unsigned i;
   for (i = 0; i < count; i++)
      if (retro_atomic_load_acquire_int(&vkb.pipelines[i].state) != VKB_PIPELINE_EMPTY
            && memcmp(&vkb.pipelines[i].key, key, sizeof(*key)) == 0)
         return &vkb.pipelines[i];
   return NULL;
}

/* a slot for a key, its pipeline still to be made */
static vkb_pipeline_slot_t *vkb_pipeline_add(const vkb_pipeline_key_t *key)
{
   vkb_pipeline_slot_t *slot;
   int at;
   if (vkb_pipeline_slots() == VKB_PIPELINE_SLOTS)
      return NULL;
   at = retro_atomic_fetch_add_int(&vkb.pipelineCount, 1);
   if (at >= VKB_PIPELINE_SLOTS)
      return NULL;
   slot      = &vkb.pipelines[at];
   slot->key = *key;
   retro_atomic_store_release_int(&slot->state, VKB_PIPELINE_WAITING);
   return slot;
}

/* makes a slot's pipeline, unless somebody else is or has */
static void vkb_pipeline_fill(vkb_pipeline_slot_t *slot)
{
   if (!retro_atomic_cas_int(&slot->state, VKB_PIPELINE_WAITING, VKB_PIPELINE_TAKEN))
      return;
   slot->pipeline = vkb_pipeline_make(&slot->key);
   retro_atomic_store_release_int(&slot->state, VKB_PIPELINE_READY);
}

static void vkb_pipeline_job(workjob_t *job, int worker)
{
   (void)worker;
   if (!retro_atomic_load_acquire_int(&job->cancel))
      vkb_pipeline_fill((vkb_pipeline_slot_t *)job);
}

/* Builds the pipeline for a key ahead of any draw, off the draw path:
 * at init for the passes whose state is fixed, as a material is loaded
 * for its stages.  Idempotent. */
void vkb_pipeline_warm(const vkb_pipeline_key_t *key)
{
   vkb_pipeline_key_t k = *key;
   vkb_pipeline_slot_t *slot;
   vkb_pipeline_key_normalize(&k);
   if (vkb_pipeline_find(&k))
      return;
   slot = vkb_pipeline_add(&k);
   if (!slot)
      return;
   /* the work pool is the main thread's to give work to */
   if (!vkt_on_render_thread() && vkb.warmAhead && vkb_pipeline_pass(&k) != VK_NULL_HANDLE)
   {
      slot->job.run = vkb_pipeline_job;
      if (workpool_submit(&slot->job))
         return;
   }
   vkb_pipeline_fill(slot);
}

int vkb_warm_ahead(int on)
{
   const int was = vkb.warmAhead;
   vkb.warmAhead = on;
   if (was && !on)
   {
      /* from the end, since the threads are at it from the start */
      unsigned i = vkb_pipeline_slots();
      while (i-- > 0)
         vkb_pipeline_fill(&vkb.pipelines[i]);
      vkb_cache_save();
   }
   return was;
}

void vkb_pipelines_quiet(void)
{
   const unsigned count = vkb_pipeline_slots();
   int busy = 0;
   unsigned i;
   vkb.warmAhead = 0;
   for (i = 0; i < count; i++)
   {
      workjob_t *job = &vkb.pipelines[i].job;
      if (workjob_state(job) == WORKJOB_OUT && !workpool_take(job))
      {
         retro_atomic_store_release_int(&job->cancel, 1);
         busy = 1;
      }
   }
   if (busy)
      workpool_stop();
}

/* The pipeline for a draw's key.  A linear table: a frame reuses a few
 * dozen pipelines and the lookup is a memcmp each.  Every key is meant
 * to be warm; one that is not is made here so the draw still renders,
 * and counted, since that is a compile on the draw path. */
VkPipeline vkb_pipeline(const vkb_pipeline_key_t *key)
{
   vkb_pipeline_key_t k = *key;
   vkb_pipeline_slot_t *slot;
   vkb_pipeline_key_normalize(&k);
   slot = vkb_pipeline_find(&k);
   if (!slot)
   {
      vkb.pipelineMisses++;
      slot = vkb_pipeline_add(&k);
      if (!slot)
         return VK_NULL_HANDLE;
   }
   if (retro_atomic_load_acquire_int(&slot->state) == VKB_PIPELINE_READY)
      return slot->pipeline;
   /* asked for, and wanted already */
   vkb_pipeline_fill(slot);
   if (retro_atomic_load_acquire_int(&slot->state) == VKB_PIPELINE_READY)
      return slot->pipeline;
   /* a thread is at it: not waited for */
   if (!slot->drawn)
      slot->drawn = vkb_pipeline_make(&slot->key);
   return slot->drawn;
}

unsigned vkb_pipeline_misses(void)
{
   return vkb.pipelineMisses;
}

unsigned vkb_pipeline_count(void)
{
   return vkb_pipeline_slots();
}

unsigned vkb_owner_violations(void)
{
   return vkb.ownerViolations;
}

unsigned vkb_upload_spills(void)
{
   return vkb.uploadSpills;
}
