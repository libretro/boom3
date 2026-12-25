/*
 * metal_device: the device and the queue the frontend already holds, what
 * they can do, and the messages everything else here is made of.
 *
 * The core creates no device of its own.  libretro_metal.h hands it the
 * frontend's id<MTLDevice> and the id<MTLCommandQueue> the frontend draws
 * on; the frames are drawn on that queue too, where work runs in the order
 * it was committed, so there is no fence and no wait between the two.
 *
 * C89.
 */
#ifdef HAVE_METAL_RENDERER

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "metal_internal.h"
#include "../vk/vk_thread.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_metal.h"

mtl_state_t mtl;

void (*metal_message)(void) = (void (*)(void))objc_msgSend;

static void (*mtl_log_sink)(const char *text);

/*
================
The messages, by what they take and return
================
*/
id metal_send(id object, const char *name)
{
   return MTL_CALL(id, (id, SEL))(object, MTL_SEL(name));
}

id metal_send_id(id object, const char *name, id value)
{
   return MTL_CALL(id, (id, SEL, id))(object, MTL_SEL(name), value);
}

id metal_send_uint(id object, const char *name, mtl_uint value)
{
   return MTL_CALL(id, (id, SEL, mtl_uint))(object, MTL_SEL(name), value);
}

mtl_uint metal_get_uint(id object, const char *name)
{
   return MTL_CALL(mtl_uint, (id, SEL))(object, MTL_SEL(name));
}

void metal_set_uint(id object, const char *name, mtl_uint value)
{
   MTL_CALL(void, (id, SEL, mtl_uint))(object, MTL_SEL(name), value);
}

void metal_set_bool(id object, const char *name, int value)
{
   MTL_CALL(void, (id, SEL, BOOL))(object, MTL_SEL(name), (BOOL)(value ? 1 : 0));
}

void metal_set_id(id object, const char *name, id value)
{
   MTL_CALL(void, (id, SEL, id))(object, MTL_SEL(name), value);
}

int metal_responds(id object, const char *name)
{
   return object && MTL_CALL(BOOL, (id, SEL, SEL))(object,
         MTL_SEL("respondsToSelector:"), MTL_SEL(name)) != 0;
}

id metal_new(const char *className)
{
   return metal_send((id)objc_getClass(className), "new");
}

id metal_retain(id object)
{
   return object ? metal_send(object, "retain") : NULL;
}

void metal_release(id *object)
{
   if (*object)
      metal_send(*object, "release");
   *object = NULL;
}

id metal_pool_new(void)
{
   return metal_new("NSAutoreleasePool");
}

void metal_pool_drain(id pool)
{
   metal_send(pool, "drain");
}

void metal_set_log(void (*log)(const char *text))
{
   mtl_log_sink = log;
}

void metal_log(const char *fmt, ...)
{
   char text[1024];
   va_list args;

   if (!mtl_log_sink)
      return;
   va_start(args, fmt);
   vsprintf(text, fmt, args);
   va_end(args);
   mtl_log_sink(text);
}

/* Metal's own words for what it refused: cut to what the line holds */
void metal_log_error(const char *what, id error)
{
   id text = error ? metal_send(error, "localizedDescription") : NULL;
   const char *why = text
      ? MTL_CALL(const char *, (id, SEL))(text, MTL_SEL("UTF8String")) : NULL;

   metal_log("boom3: Metal: %.200s: %.700s\n", what, why ? why : "no reason given");
}

/*
================
The image formats

A8, I16 and LA16 are read on Vulkan through a view's swizzle; here they are
widened as they are uploaded into a format whose channels already sit where
the shader reads them.  The depth is Depth32Float_Stencil8: the one depth
and stencil format every Metal device has.
================
*/
static const mtl_format_t mtl_formats[VKB_FORMAT_COUNT] =
{
   /*                 Metal's                  src  st  bl  expand */
   /* RGBA8    */ { MTL_FORMAT_RGBA8,           4,  4,  0, MTL_EXPAND_NONE },
   /* BGRA8    */ { MTL_FORMAT_BGRA8,           4,  4,  0, MTL_EXPAND_NONE },
   /* A8       */ { MTL_FORMAT_RGBA8,           1,  4,  0, MTL_EXPAND_A8 },
   /* I16      */ { MTL_FORMAT_RGBA16,          2,  8,  0, MTL_EXPAND_I16 },
   /* LA16     */ { MTL_FORMAT_RGBA16,          4,  8,  0, MTL_EXPAND_LA16 },
   /* BC1      */ { MTL_FORMAT_BC1,             8,  8,  1, MTL_EXPAND_NONE },
   /* BC2      */ { MTL_FORMAT_BC2,            16, 16,  1, MTL_EXPAND_NONE },
   /* BC3      */ { MTL_FORMAT_BC3,            16, 16,  1, MTL_EXPAND_NONE },
   /* BC7      */ { MTL_FORMAT_BC7,            16, 16,  1, MTL_EXPAND_NONE },
   /* RGBA16F  */ { MTL_FORMAT_RGBA16F,         8,  8,  0, MTL_EXPAND_NONE },
   /* RGB10A2  */ { MTL_FORMAT_RGB10A2,         4,  4,  0, MTL_EXPAND_NONE },
   /* RGBA32F  */ { MTL_FORMAT_RGBA32F,        16, 16,  0, MTL_EXPAND_NONE },
   /* RGBA16   */ { MTL_FORMAT_RGBA16,          8,  8,  0, MTL_EXPAND_NONE },
   /* DEPTH    */ { MTL_FORMAT_DEPTH_STENCIL,   8,  8,  0, MTL_EXPAND_NONE },
   /* RG32F    */ { MTL_FORMAT_RG32F,           8,  8,  0, MTL_EXPAND_NONE }
};

const mtl_format_t *metal_format(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return &mtl_formats[VKB_FORMAT_RGBA8];
   return &mtl_formats[format];
}

/*
================
metal_side
metal_owner

The two threads of the core are at the backend in turn where the frame is
concerned: the one that runs the core until a frame is handed over, the
render thread until the join.  A call that would record from the other
side is refused and counted.
================
*/
int metal_side(void)
{
   return vkt_on_render_thread() ? MTL_SIDE_RENDER : MTL_SIDE_MAIN;
}

int metal_owner(void)
{
   if (vkt_busy() && !vkt_on_render_thread())
   {
      mtl.ownerViolations++;
      return 0;
   }
   return 1;
}

/*
================
metal_completed
metal_frames_poll

A command buffer's status is a look and nothing more: nothing here waits
for the GPU, ever.  What the CPU wrote for a frame is the GPU's to read
until the frame's last command buffer says it is done.
================
*/
int metal_completed(id commandBuffer)
{
   return !commandBuffer || MTL_CALL(mtl_uint, (id, SEL))(commandBuffer, mtl.sel.status)
      >= MTL_STATUS_COMPLETED;
}

void metal_frames_poll(void)
{
   unsigned i;

   for (i = 0; i < MTL_FRAMES; i++)
   {
      mtl_frame_slot_t *slot = &mtl.frames[i];

      if (!slot->inFlight || !metal_completed(slot->flown))
         continue;
      metal_release(&slot->flown);
      slot->inFlight = 0;
      /* the queue runs frames in the order they were committed */
      if (slot->serial > mtl.serialDone)
         mtl.serialDone = slot->serial;
   }
}

id metal_buffer_new(mtl_uint bytes, mtl_uint storage)
{
   return MTL_CALL(id, (id, SEL, mtl_uint, mtl_uint))(mtl.device,
         MTL_SEL("newBufferWithLength:options:"), bytes, MTL_RESOURCE_STORAGE(storage));
}

/*
================
mtl_query_device

What the device can do, asked and not assumed: the system can be as old as
macOS 10.11 or iOS 9.
================
*/
static void mtl_query_device(void)
{
   id name = metal_send(mtl.device, "name");
   const char *text = name
      ? MTL_CALL(const char *, (id, SEL))(name, MTL_SEL("UTF8String")) : NULL;
   id probe;

   strcpy(mtl.deviceName, "Metal");
   if (text && *text)
   {
      strncpy(mtl.deviceName, text, sizeof(mtl.deviceName) - 1);
      mtl.deviceName[sizeof(mtl.deviceName) - 1] = 0;
   }

   /* BC1 to BC7: every Mac's GPU before Apple's own, and those that say so */
   if (metal_responds(mtl.device, "supportsBCTextureCompression"))
      mtl.hasBC = (unsigned char)(MTL_CALL(BOOL, (id, SEL))(mtl.device,
            MTL_SEL("supportsBCTextureCompression")) != 0);
   else
#if TARGET_OS_IPHONE
      mtl.hasBC = 0;
#else
      mtl.hasBC = 1;
#endif
   mtl.hasBC7 = mtl.hasBC;

   /* Of macOS 10.12 and iOS 10, as MTLFunctionConstantValues is: an
    * encoder that is told what to store when it ends, not when it begins. */
   mtl.lateStore = (unsigned char)(objc_getClass("MTLFunctionConstantValues") != NULL);

   /* A border colour is a Mac's, from 10.12.  Without it the border is
    * Metal's clamp to zero: no alpha where the texture has an alpha
    * channel, opaque black where it has none. */
   mtl.hasBorder = 0;
#if !TARGET_OS_IPHONE
   probe = metal_new("MTLSamplerDescriptor");
   mtl.hasBorder = (unsigned char)metal_responds(probe, "setBorderColor:");
   metal_release(&probe);
#else
   (void)probe;
#endif
}

/*
================
metal_start
================
*/
int metal_start(const struct retro_hw_render_interface_metal *iface,
      unsigned width, unsigned height)
{
   id pool;
   int ok;

   memset(&mtl, 0, sizeof(mtl));

   if (     !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_METAL
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_METAL_VERSION
         || !iface->device
         || !iface->command_queue
         || !iface->set_texture
         || !iface->get_sync_index
         || !iface->get_sync_index_mask)
      return 0;

   mtl.iface       = iface;
   mtl.device      = (id)iface->device;
   mtl.queue       = (id)iface->command_queue;
   mtl.frameWidth  = width;
   mtl.frameHeight = height;
   mtl.serialNext  = 1;

   mtl.sel.setPipeline        = MTL_SEL("setRenderPipelineState:");
   mtl.sel.setDepthStencil    = MTL_SEL("setDepthStencilState:");
   mtl.sel.setViewport        = MTL_SEL("setViewport:");
   mtl.sel.setScissor         = MTL_SEL("setScissorRect:");
   mtl.sel.setVertexBuffer    = MTL_SEL("setVertexBuffer:offset:atIndex:");
   mtl.sel.setVertexOffset    = MTL_SEL("setVertexBufferOffset:atIndex:");
   mtl.sel.setFragmentBuffer  = MTL_SEL("setFragmentBuffer:offset:atIndex:");
   mtl.sel.setFragmentOffset  = MTL_SEL("setFragmentBufferOffset:atIndex:");
   mtl.sel.setFragmentTexture = MTL_SEL("setFragmentTexture:atIndex:");
   mtl.sel.setFragmentSampler = MTL_SEL("setFragmentSamplerState:atIndex:");
   mtl.sel.setCull            = MTL_SEL("setCullMode:");
   mtl.sel.setFill            = MTL_SEL("setTriangleFillMode:");
   mtl.sel.setDepthBias       = MTL_SEL("setDepthBias:slopeScale:clamp:");
   mtl.sel.setStencilRef      = MTL_SEL("setStencilReferenceValue:");
   mtl.sel.drawIndexed        = MTL_SEL("drawIndexedPrimitives:indexCount:indexType:"
         "indexBuffer:indexBufferOffset:");
   mtl.sel.draw               = MTL_SEL("drawPrimitives:vertexStart:vertexCount:");
   mtl.sel.status             = MTL_SEL("status");

   pool = metal_pool_new();
   mtl_query_device();
   ok =     metal_images_init()
         && metal_buffers_init()
         && metal_states_init()
         && metal_targets_init()
         && metal_frames_init()
         && metal_draws_init();
   metal_pool_drain(pool);

   if (!ok)
   {
      metal_shutdown();
      return 0;
   }
   mtl.ready = 1;
   return 1;
}

/*
================
metal_restarted

The frontend's video driver is another one, under a context the core asked
to keep.  On the device and the queue the backend was started with every
texture, buffer and pipeline state is good: only the frame images' count
may be another.
================
*/
int metal_restarted(const struct retro_hw_render_interface_metal *iface)
{
   if (     !mtl.ready
         || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_METAL
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_METAL_VERSION
         || (id)iface->device != mtl.device
         || (id)iface->command_queue != mtl.queue
         || !iface->set_texture
         || !iface->get_sync_index
         || !iface->get_sync_index_mask)
      return 0;
   mtl.iface = iface;
   return metal_frames_restarted();
}

/*
================
metal_interface_moved

The frontend's interface, asked for again at the head of a frame.  A
context that was kept (cache_context) is not reset when the frontend
restarts its video driver, and the interface the backend holds may have
been the driver's to free.  Where the new one is of the device and the
queue the backend is on, it is the one called from here on; where it is
not, nothing changes, and the reset that has to follow starts anew.
================
*/
void metal_interface_moved(const struct retro_hw_render_interface_metal *iface)
{
   if (     mtl.ready
         && iface
         && iface->interface_type == RETRO_HW_RENDER_INTERFACE_METAL
         && iface->interface_version >= RETRO_HW_RENDER_INTERFACE_METAL_VERSION
         && (id)iface->device == mtl.device
         && (id)iface->command_queue == mtl.queue
         && iface->set_texture
         && iface->get_sync_index
         && iface->get_sync_index_mask)
      mtl.iface = iface;
}

/*
================
metal_shutdown

The device and the queue are the frontend's, so neither is released; what
the backend made is.  Nothing is waited for: a command buffer still in
flight keeps what it uses until it is done.  Safe on a half-built backend,
which is how metal_start gives up.
================
*/
void metal_shutdown(void)
{
   id pool;
   unsigned i;

   if (!mtl.device)
   {
      memset(&mtl, 0, sizeof(mtl));
      return;
   }
   pool = metal_pool_new();
   mtl.ready = 0;
   if (mtl.enc)
      metal_send(mtl.enc, "endEncoding");
   metal_release(&mtl.enc);
   metal_release(&mtl.cmd);
   metal_draws_shutdown();
   metal_frames_shutdown();
   metal_targets_shutdown();
   metal_states_shutdown();
   metal_buffers_shutdown();
   metal_images_shutdown();
   for (i = 0; i < MTL_FRAMES; i++)
      metal_release(&mtl.frames[i].flown);
   metal_pool_drain(pool);
   memset(&mtl, 0, sizeof(mtl));
}

/*
================
What the engine asks of the device
================
*/
int metal_ready(void)
{
   return mtl.ready;
}

unsigned metal_max_texture_size(void)
{
#if TARGET_OS_IPHONE
   /* 4096 on the oldest of them, and no way to ask before iOS 13 */
   if (     metal_responds(mtl.device, "supportsFamily:")
         && MTL_CALL(BOOL, (id, SEL, long))(mtl.device, MTL_SEL("supportsFamily:"), 1003L))
      return 16384;
   return 4096;
#else
   return 16384;
#endif
}

int metal_has_bc(void)
{
   return mtl.hasBC;
}

int metal_has_anisotropy(void)
{
   return 1;
}

const char *metal_device_name(void)
{
   return mtl.deviceName;
}

unsigned metal_depth_bounds_dropped(void)
{
   return mtl.depthBoundsDropped;
}

unsigned metal_gpu_shadows_dropped(void)
{
   return mtl.gpuShadowsDropped;
}

unsigned metal_slots_shared(void)
{
   return mtl.slotsShared;
}

unsigned metal_passes(void)
{
   return mtl.passes;
}

unsigned metal_pass_loads(void)
{
   return mtl.passLoads;
}

unsigned metal_owner_violations(void)
{
   return mtl.ownerViolations;
}

unsigned metal_upload_spills(void)
{
   return mtl.uploadSpills;
}

/*
================
metal_shadows_available
metal_depth_read_ready

What this backend does not do, said so that the engine takes its other
path: the shadow volumes are built on the CPU, and a pass that would
sample the depth it tests against samples the frame's copy of it.  Metal
has no depth attachment that is read-only and sampled before macOS 10.15's
and iOS 13's own rules for it, and none at all on the systems below.
================
*/
int metal_shadows_available(void)
{
   return 0;
}

int metal_depth_read_ready(void)
{
   return 0;
}

int metal_depth_read_begin(void)
{
   return 0;
}

unsigned metal_image_target_depth_ref(void)
{
   return 0;
}

unsigned metal_shadow_queue(const void *key, const vkb_shadow_volume_t *volume)
{
   (void)key;
   (void)volume;
   return 0;
}

unsigned metal_shadow_find(const void *key)
{
   (void)key;
   return 0;
}

/*
================
metal_negotiation
metal_init

The two entries of the shared list that are Vulkan's own: its context
negotiation and its render interface.  This backend comes up through
metal_start.
================
*/
const struct retro_hw_render_context_negotiation_interface_vulkan *metal_negotiation(void)
{
   return NULL;
}

int metal_init(const struct retro_hw_render_interface_vulkan *iface,
      unsigned width, unsigned height)
{
   (void)iface;
   (void)width;
   (void)height;
   return 0;
}

#endif /* HAVE_METAL_RENDERER */
