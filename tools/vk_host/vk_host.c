#define _GNU_SOURCE
/*
 * vk_host: a headless libretro Vulkan frontend for the core's Vulkan
 * renderer, the counterpart of egl_host for the GL ones.
 *
 * It answers SET_HW_RENDER for RETRO_HW_CONTEXT_VULKAN, lets the core
 * negotiate its device through the context negotiation interface, hands
 * it the retro_hw_render_interface_vulkan, and after each frame the core
 * presents copies the image it set into host memory to print a hash of
 * it, as egl_host does.  Three sync indices rotate as a frontend's
 * swapchain would, so the core's per-index fences and image ring are
 * exercised.  The frames are read back fully synchronously; the harness
 * measures correctness, not speed.
 *
 *   vk_host <core.so> <content> <frames> [key=value ...]
 *
 * key=value pairs answer the core's options; ppm=<file> writes the last
 * frame; from=<n> starts printing hashes at frame n; shots=<n>,<n>,...
 * with ppm=<prefix> writes those frames as <prefix>_<n>.ppm; allocs=<n>
 * fails the run when the core reports more than n renderer allocations
 * over its in-game frames, reads=<n> when the main thread read more than
 * n bytes from files over them; sync=<frame>,<n> does at that frame what a
 * driver restarted under a kept context does: n sync indices from there
 * on, and the render interface at a new address, the old one wiped, with
 * no context_reset; dir=<path> is the system and save directory.  Alpha
 * is the frontend's to ignore and is left out of the hash.
 *
 * then=<content>, up to eight of them, is loaded after the game before it
 * was unloaded, in the same copy of the core, and run for as many frames on
 * a device of its own: "game <n>" is printed ahead of its frames, and what
 * the core reports is held against the same budgets for each.
 *
 * pcm=<path> writes the sound as raw 16 bit stereo; sound=1 prints how much
 * of it each frame brings, and a hash of that.  HOST_SYS_DIR in the
 * environment is dir= too.
 *
 * states=<n>,<len>,<laps> takes a state ahead of frame n, runs len frames,
 * restores it and runs them again, laps times.  Each time round is held
 * against the first: how many of its pictures and blocks of sound differ,
 * and from which frame on, and the host exits 3 if any does.  ahead=<n> is a frontend's run-ahead from frame n
 * on: a state, a frame nobody sees or hears, and the state back ahead of
 * every one.  What it prints is to be what a run without it prints.  Both
 * tell what a state and a restore cost.  ahead=<n>,1 is the state alone,
 * ahead=<n>,0,<k> is k frames ahead, and ahead=<n>,0,<k>,1 has the host
 * take a whole state on either side of it too, from the second on (the core
 * gives the first a whole one, whose things are made again in another order),
 * and exit 3 where the two are not the same.
 * leads=<n>,<k> is the run-ahead as it is played, and the other way about:
 * the frame itself is not shown, and the last of the k after it is, for what
 * it is of the run.  They get that frame's input, so that it is the picture a
 * run without it has there.
 * preempt=<n>,<k>,<e> is preemptive frames from frame n on: a state of every
 * frame is kept for k frames, and every e-th time the oldest is gone back to,
 * twice: for k frames with input that is not the run's, and for them again
 * with that which is.  What it prints is what a run without it does.
 * endstate=<file> writes the state there is after the last frame: that of a
 * run with any of these is that of the run without.
 * unseen=<n> has the core told from frame n on that two of every three
 * frames are not shown, as it is of a run-ahead's own: the third is to be
 * the picture it is without.
 *
 * slow=<ms> tells of every frame that took the main thread more processor
 * time than that, and where it was, sampled every quarter of a
 * millisecond: the innermost frames of the core as offsets into it, for
 * addr2line.  A software rasterizer draws on threads of its own, so this
 * is what the core itself costs: what the host does with a frame, and what
 * the sampling takes, are left out, and a thread that waits is not sampled.
 *
 * Nothing compiles on the draw path: the core reports at unload how many
 * pipelines it made at a draw rather than ahead of it, and the host exits
 * 3 unless that is 0.
 *
 * Linux: the Vulkan loader (libvulkan-dev); runs on lavapipe without a
 * GPU (mesa-vulkan-drivers, VK_ICD_FILENAMES=.../lvp_icd.json).
 *   cc -std=c89 -O1 -g -o vk_host vk_host.c -ldl -lvulkan -lm
 */
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <signal.h>
#include <execinfo.h>
#include <unistd.h>
#include <sys/syscall.h>

#include <vulkan/vulkan.h>

#include "../../neo/sys/libretro-common/include/libretro.h"
#include "../../neo/sys/libretro-common/include/libretro_vulkan.h"

#define MAX_OPTIONS 64
#define SYNC_COUNT 3

static const char *opt_key[MAX_OPTIONS];
static const char *opt_val[MAX_OPTIONS];
static int num_opts;

static struct retro_hw_render_callback hw;
static int have_hw;
#define MAX_THEN 8
static const char *then_content[MAX_THEN];
static int num_then;
static const struct retro_hw_render_context_negotiation_interface_vulkan *negotiate;
static struct retro_hw_render_interface_vulkan iface;
/* where the core is given it: moved, and the old one wiped, at sync= */
static struct retro_hw_render_interface_vulkan iface_at[2];
static unsigned iface_now;

static VkInstance instance;
static VkPhysicalDevice gpu;
static VkDevice device;
static VkQueue queue;
static uint32_t queue_family;
static VkCommandPool pool;
static VkCommandBuffer cmd;
static VkFence fence;
static int scrgb;   /* the core asked for RETRO_PIXEL_FORMAT_SCRGB_RGBA16F */
static VkBuffer readback;
static VkDeviceMemory readback_memory;
static VkDeviceSize readback_size;
static void *readback_map;
static VkPhysicalDeviceMemoryProperties memory_properties;

/* what the core set for this frame */
static const struct retro_vulkan_image *frame_image;
static VkSemaphore frame_wait[8];
static uint32_t frame_num_wait;
static VkSemaphore frame_signal;
static uint32_t sync_index;
static unsigned sync_count = SYNC_COUNT;
static int sync_grow_from = -1, sync_grow_to;   /* sync=<frame>,<count> */

static unsigned fb_w = 640, fb_h = 480;
static unsigned frame_w, frame_h;
static int presented;
static int frame_index;
/* the core asked to be unloaded: no more frames of this game are run */
static int shutdown_asked;
static int print_from;
static const char *ppm_path;
static const char *shots;
static const struct retro_core_option_v2_definition *core_options;
static unsigned char *pixels;

static long draw_path_pipelines = -1;
static long game_allocs = -1;
static long game_reads = -1;
static long reads_budget = -1;
static long owner_violations = -1;
static long allocs_budget = -1;

static void log_cb(enum retro_log_level level, const char *fmt, ...)
{
   va_list ap;
   (void)level;
   /* the core's report at unload, "boom3: %s pipelines %u, made on
    * the draw path %u": its format string names it, its arguments are
    * read off the list the way vfprintf would */
   if (strstr(fmt, "%s pipelines %u, made on the draw path %u"))
   {
      va_list ap2;
      va_start(ap2, fmt);
      (void)va_arg(ap2, const char *);
      (void)va_arg(ap2, unsigned);
      draw_path_pipelines = (long)va_arg(ap2, unsigned);
      va_end(ap2);
   }
   /* "boom3: %s ownership violations %u, staging spills %u" */
   if (strstr(fmt, "%s ownership violations %u"))
   {
      va_list ap2;
      va_start(ap2, fmt);
      (void)va_arg(ap2, const char *);
      owner_violations = (long)va_arg(ap2, unsigned);
      owner_violations += (long)va_arg(ap2, unsigned);
      va_end(ap2);
   }
   /* "boom3: game frames %u, heap allocations %u, renderer allocations %u, file bytes read %u" */
   if (strstr(fmt, "renderer allocations %u"))
   {
      va_list ap2;
      va_start(ap2, fmt);
      (void)va_arg(ap2, unsigned);
      (void)va_arg(ap2, unsigned);
      game_allocs = (long)va_arg(ap2, unsigned);
      game_reads  = (long)va_arg(ap2, unsigned);
      va_end(ap2);
   }
   va_start(ap, fmt);
   vfprintf(stderr, fmt, ap);
   va_end(ap);
}

/* --- the render interface the core calls --------------------------------- */

static void iface_set_image(void *handle, const struct retro_vulkan_image *image,
      uint32_t num_semaphores, const VkSemaphore *semaphores, uint32_t src_queue_family)
{
   uint32_t i;
   (void)handle;
   (void)src_queue_family;
   frame_image    = image;
   frame_num_wait = num_semaphores > 8 ? 8 : num_semaphores;
   for (i = 0; i < frame_num_wait; i++)
      frame_wait[i] = semaphores[i];
}

static uint32_t iface_get_sync_index(void *handle) { (void)handle; return sync_index; }
static uint32_t iface_get_sync_index_mask(void *handle) { (void)handle; return (1u << sync_count) - 1; }
static void iface_set_command_buffers(void *handle, uint32_t num_cmd, const VkCommandBuffer *cmds)
{ (void)handle; (void)num_cmd; (void)cmds; }
/* every frame is read back synchronously, so the index's work is done */
static void iface_wait_sync_index(void *handle) { (void)handle; }
static void iface_lock_queue(void *handle) { (void)handle; }
static void iface_unlock_queue(void *handle) { (void)handle; }
static void iface_set_signal_semaphore(void *handle, VkSemaphore semaphore)
{ (void)handle; frame_signal = semaphore; }

/* --- device creation ------------------------------------------------------- */

static VkInstance create_instance_wrapper(void *opaque, const VkInstanceCreateInfo *info)
{
   VkInstance inst = VK_NULL_HANDLE;
   (void)opaque;
   if (vkCreateInstance(info, NULL, &inst) != VK_SUCCESS)
      return VK_NULL_HANDLE;
   return inst;
}

static VkDevice create_device_wrapper(VkPhysicalDevice phys, void *opaque, const VkDeviceCreateInfo *info)
{
   VkDevice dev = VK_NULL_HANDLE;
   (void)opaque;
   if (vkCreateDevice(phys, info, NULL, &dev) != VK_SUCCESS)
      return VK_NULL_HANDLE;
   return dev;
}

static uint32_t find_memory_type(uint32_t bits, VkMemoryPropertyFlags want)
{
   uint32_t i;
   for (i = 0; i < memory_properties.memoryTypeCount; i++)
      if ((bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & want) == want)
         return i;
   return 0xffffffffu;
}

static int make_device(void)
{
   VkApplicationInfo app;
   VkInstanceCreateInfo ici;
   uint32_t count = 0;
   struct retro_vulkan_context ctx;

   memset(&app, 0, sizeof(app));
   app.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
   app.pApplicationName   = "vk_host";
   app.pEngineName        = "vk_host";
   app.apiVersion         = VK_API_VERSION_1_1;
   if (negotiate && negotiate->get_application_info)
   {
      const VkApplicationInfo *core_app = negotiate->get_application_info();
      if (core_app)
         app = *core_app;
   }

   if (negotiate && negotiate->interface_version >= 2 && negotiate->create_instance)
      instance = negotiate->create_instance(vkGetInstanceProcAddr, &app, create_instance_wrapper, NULL);
   else
   {
      memset(&ici, 0, sizeof(ici));
      ici.sType            = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
      ici.pApplicationInfo = &app;
      instance = create_instance_wrapper(NULL, &ici);
   }
   if (!instance)
   {
      fprintf(stderr, "vk_host: no Vulkan instance\n");
      return 0;
   }

   vkEnumeratePhysicalDevices(instance, &count, NULL);
   if (!count)
   {
      fprintf(stderr, "vk_host: no Vulkan device (VK_ICD_FILENAMES for lavapipe?)\n");
      return 0;
   }
   count = 1;
   vkEnumeratePhysicalDevices(instance, &count, &gpu);
   vkGetPhysicalDeviceMemoryProperties(gpu, &memory_properties);

   memset(&ctx, 0, sizeof(ctx));
   if (negotiate && negotiate->interface_version >= 2 && negotiate->create_device2)
   {
      if (!negotiate->create_device2(&ctx, instance, gpu, VK_NULL_HANDLE,
               vkGetInstanceProcAddr, create_device_wrapper, NULL))
      {
         fprintf(stderr, "vk_host: the core's create_device2 failed\n");
         return 0;
      }
   }
   else if (negotiate && negotiate->create_device)
   {
      VkPhysicalDeviceFeatures features;
      memset(&features, 0, sizeof(features));
      if (!negotiate->create_device(&ctx, instance, gpu, VK_NULL_HANDLE,
               vkGetInstanceProcAddr, NULL, 0, NULL, 0, &features))
      {
         fprintf(stderr, "vk_host: the core's create_device failed\n");
         return 0;
      }
   }
   else
   {
      /* a core without negotiation: one graphics queue, no features */
      VkDeviceQueueCreateInfo qci;
      VkDeviceCreateInfo dci;
      VkQueueFamilyProperties props[16];
      uint32_t n = 16, i;
      float priority = 1.0f;
      vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, props);
      queue_family = 0;
      for (i = 0; i < n; i++)
         if (props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
         {
            queue_family = i;
            break;
         }
      memset(&qci, 0, sizeof(qci));
      qci.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
      qci.queueFamilyIndex = queue_family;
      qci.queueCount       = 1;
      qci.pQueuePriorities = &priority;
      memset(&dci, 0, sizeof(dci));
      dci.sType                = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
      dci.queueCreateInfoCount = 1;
      dci.pQueueCreateInfos    = &qci;
      ctx.device = create_device_wrapper(gpu, NULL, &dci);
      if (!ctx.device)
         return 0;
      vkGetDeviceQueue(ctx.device, queue_family, 0, &ctx.queue);
      ctx.queue_family_index = queue_family;
      ctx.gpu = gpu;
   }
   device       = ctx.device;
   queue        = ctx.queue;
   queue_family = ctx.queue_family_index;
   if (ctx.gpu)
      gpu = ctx.gpu;

   memset(&iface, 0, sizeof(iface));
   iface.interface_type        = RETRO_HW_RENDER_INTERFACE_VULKAN;
   iface.interface_version     = RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION;
   iface.handle                = NULL;
   iface.instance              = instance;
   iface.gpu                   = gpu;
   iface.device                = device;
   iface.get_device_proc_addr  = vkGetDeviceProcAddr;
   iface.get_instance_proc_addr = vkGetInstanceProcAddr;
   iface.queue                 = queue;
   iface.queue_index           = queue_family;
   iface.set_image             = iface_set_image;
   iface.get_sync_index        = iface_get_sync_index;
   iface.get_sync_index_mask   = iface_get_sync_index_mask;
   iface.set_command_buffers   = iface_set_command_buffers;
   iface.wait_sync_index       = iface_wait_sync_index;
   iface.lock_queue            = iface_lock_queue;
   iface.unlock_queue          = iface_unlock_queue;
   iface.set_signal_semaphore  = iface_set_signal_semaphore;
   iface_at[0]                 = iface;

   {
      VkCommandPoolCreateInfo pci;
      VkCommandBufferAllocateInfo cai;
      VkFenceCreateInfo fci;
      memset(&pci, 0, sizeof(pci));
      pci.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
      pci.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
      pci.queueFamilyIndex = queue_family;
      if (vkCreateCommandPool(device, &pci, NULL, &pool) != VK_SUCCESS)
         return 0;
      memset(&cai, 0, sizeof(cai));
      cai.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
      cai.commandPool        = pool;
      cai.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      cai.commandBufferCount = 1;
      if (vkAllocateCommandBuffers(device, &cai, &cmd) != VK_SUCCESS)
         return 0;
      memset(&fci, 0, sizeof(fci));
      fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
      if (vkCreateFence(device, &fci, NULL, &fence) != VK_SUCCESS)
         return 0;
   }
   return 1;
}

/* ...and all of the host's own away with it */
static void free_device(void)
{
   vkDeviceWaitIdle(device);
   if (readback)
   {
      vkUnmapMemory(device, readback_memory);
      vkDestroyBuffer(device, readback, NULL);
      vkFreeMemory(device, readback_memory, NULL);
   }
   vkDestroyFence(device, fence, NULL);
   vkDestroyCommandPool(device, pool, NULL);
   if (negotiate && negotiate->destroy_device)
      negotiate->destroy_device();
   vkDestroyDevice(device, NULL);
   vkDestroyInstance(instance, NULL);
   readback        = VK_NULL_HANDLE;
   readback_size   = 0;
   device          = VK_NULL_HANDLE;
   instance        = VK_NULL_HANDLE;
   negotiate       = NULL;
   have_hw         = 0;
   frame_image     = NULL;
   frame_num_wait  = 0;
   frame_signal    = VK_NULL_HANDLE;
   sync_index      = 0;
   iface_now       = 0;
}

static int make_readback(VkDeviceSize size)
{
   VkBufferCreateInfo bci;
   VkMemoryRequirements req;
   VkMemoryAllocateInfo mai;
   if (readback && readback_size >= size)
      return 1;
   if (readback)
   {
      vkUnmapMemory(device, readback_memory);
      vkDestroyBuffer(device, readback, NULL);
      vkFreeMemory(device, readback_memory, NULL);
      readback = VK_NULL_HANDLE;
   }
   memset(&bci, 0, sizeof(bci));
   bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
   bci.size  = size;
   bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
   if (vkCreateBuffer(device, &bci, NULL, &readback) != VK_SUCCESS)
      return 0;
   vkGetBufferMemoryRequirements(device, readback, &req);
   memset(&mai, 0, sizeof(mai));
   mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
   mai.allocationSize  = req.size;
   mai.memoryTypeIndex = find_memory_type(req.memoryTypeBits,
         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
   if (mai.memoryTypeIndex == 0xffffffffu
         || vkAllocateMemory(device, &mai, NULL, &readback_memory) != VK_SUCCESS)
      return 0;
   vkBindBufferMemory(device, readback, readback_memory, 0);
   if (vkMapMemory(device, readback_memory, 0, req.size, 0, &readback_map) != VK_SUCCESS)
      return 0;
   readback_size = size;
   return 1;
}

/* The frame's image into pixels: RGBA8 whatever the image holds, through
 * a blit into an 8-bit image would be the general case; this harness
 * reads 8-bit and 10-bit images, which the copy below converts. */
static int read_frame(unsigned w, unsigned h)
{
   const struct retro_vulkan_image *img = frame_image;
   VkCommandBufferBeginInfo bi;
   VkImageMemoryBarrier barrier;
   VkBufferImageCopy region;
   VkSubmitInfo si;
   VkPipelineStageFlags wait_stage[8];
   VkFormat format;
   unsigned bpp, i;
   if (!img || !img->create_info.image)
      return 0;
   format = img->create_info.format;
   bpp    = 4;
   if (format == VK_FORMAT_R16G16B16A16_SFLOAT)
      bpp = 8;
   if (!make_readback((VkDeviceSize)w * h * bpp))
      return 0;

   memset(&bi, 0, sizeof(bi));
   bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
   bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
   vkResetCommandBuffer(cmd, 0);
   vkBeginCommandBuffer(cmd, &bi);

   memset(&barrier, 0, sizeof(barrier));
   barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
   barrier.srcAccessMask       = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
   barrier.dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT;
   barrier.oldLayout           = img->image_layout;
   barrier.newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
   barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.image               = img->create_info.image;
   barrier.subresourceRange    = img->create_info.subresourceRange;
   barrier.subresourceRange.levelCount = 1;
   barrier.subresourceRange.layerCount = 1;
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
         0, 0, NULL, 0, NULL, 1, &barrier);

   memset(&region, 0, sizeof(region));
   region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   region.imageSubresource.layerCount = 1;
   region.imageSubresource.baseArrayLayer = img->create_info.subresourceRange.baseArrayLayer;
   region.imageExtent.width  = w;
   region.imageExtent.height = h;
   region.imageExtent.depth  = 1;
   vkCmdCopyImageToBuffer(cmd, img->create_info.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
         readback, 1, &region);

   /* back to the layout the core set, as a frontend leaves it */
   barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
   barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
   barrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
   barrier.newLayout     = img->image_layout;
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
         0, 0, NULL, 0, NULL, 1, &barrier);
   vkEndCommandBuffer(cmd);

   for (i = 0; i < 8; i++)
      wait_stage[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
   memset(&si, 0, sizeof(si));
   si.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
   si.waitSemaphoreCount   = frame_num_wait;
   si.pWaitSemaphores      = frame_wait;
   si.pWaitDstStageMask    = wait_stage;
   si.commandBufferCount   = 1;
   si.pCommandBuffers      = &cmd;
   si.signalSemaphoreCount = frame_signal ? 1 : 0;
   si.pSignalSemaphores    = &frame_signal;
   vkResetFences(device, 1, &fence);
   if (vkQueueSubmit(queue, 1, &si, fence) != VK_SUCCESS)
      return 0;
   vkWaitForFences(device, 1, &fence, VK_TRUE, (uint64_t)-1);
   frame_num_wait = 0;
   frame_signal   = VK_NULL_HANDLE;

   /* into RGBA8, bottom row first as egl_host has it: the image's row 0
    * is the top, and the ppm writer walks rows from the end */
   {
      unsigned x, y;
      const unsigned char *src = (const unsigned char *)readback_map;
      for (y = 0; y < h; y++)
      {
         unsigned char *dst = pixels + (size_t)(h - 1 - y) * w * 4;
         for (x = 0; x < w; x++)
         {
            const unsigned char *s = src + ((size_t)y * w + x) * bpp;
            if (format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || format == VK_FORMAT_A2R10G10B10_UNORM_PACK32)
            {
               unsigned v = (unsigned)s[0] | ((unsigned)s[1] << 8) | ((unsigned)s[2] << 16) | ((unsigned)s[3] << 24);
               unsigned r = v & 1023, g = (v >> 10) & 1023, b = (v >> 20) & 1023;
               if (format == VK_FORMAT_A2R10G10B10_UNORM_PACK32)
               {
                  unsigned t = r;
                  r = b;
                  b = t;
               }
               dst[x * 4 + 0] = (unsigned char)(r >> 2);
               dst[x * 4 + 1] = (unsigned char)(g >> 2);
               dst[x * 4 + 2] = (unsigned char)(b >> 2);
               dst[x * 4 + 3] = 255;
            }
            else if (bpp == 8)
            {
               /* half floats, clamped: enough to see the picture.  An
                * scRGB frame is read relative to the 200-nit paper white
                * the host reports and encoded sRGB, as egl_host does. */
               unsigned c;
               for (c = 0; c < 4; c++)
               {
                  unsigned hbits = (unsigned)s[c * 2] | ((unsigned)s[c * 2 + 1] << 8);
                  unsigned e = (hbits >> 10) & 31, m = hbits & 1023;
                  double f;
                  if (e == 0)
                     f = m / 1024.0 / 16384.0;
                  else
                     f = (1.0 + m / 1024.0) * (e >= 15 ? (double)(1u << (e - 15)) : 1.0 / (double)(1u << (15 - e)));
                  if (hbits & 0x8000)
                     f = 0.0;
                  if (scrgb && c < 3)
                  {
                     f *= 80.0 / 200.0;
                     if (f >= 1.0)
                        f = 1.0;
                     else
                        f = f <= 0.0031308 ? f * 12.92 : 1.055 * pow(f, 1.0 / 2.4) - 0.055;
                  }
                  if (f > 1.0)
                     f = 1.0;
                  dst[x * 4 + c] = (unsigned char)(f * 255.0 + 0.5);
               }
            }
            else
            {
               int bgr = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
               dst[x * 4 + 0] = s[bgr ? 2 : 0];
               dst[x * 4 + 1] = s[1];
               dst[x * 4 + 2] = s[bgr ? 0 : 2];
               dst[x * 4 + 3] = s[3];
            }
         }
      }
   }
   return 1;
}

/* Two 32-bit FNV-1a lanes over the colour bytes, as egl_host prints. */
static void hash_frame(char out[17])
{
   unsigned long a = 2166136261UL;
   unsigned long b = 0x811c9dc5UL ^ 0x5bd1e995UL;
   unsigned i;
   for (i = 0; i < frame_w * frame_h * 4; i++)
   {
      if ((i & 3) == 3)
         continue;
      a = ((a ^ pixels[i]) * 16777619UL) & 0xffffffffUL;
      b = ((b ^ pixels[i] ^ (i & 0xff)) * 16777619UL) & 0xffffffffUL;
   }
   sprintf(out, "%08lx%08lx", a, b);
}

static void write_ppm(const char *path, unsigned w, unsigned h)
{
   FILE *f = fopen(path, "wb");
   int y;
   unsigned x;
   if (!f)
      return;
   fprintf(f, "P6 %u %u 255\n", w, h);
   for (y = (int)h - 1; y >= 0; y--)
      for (x = 0; x < w; x++)
         fwrite(pixels + ((unsigned)y * w + x) * 4, 1, 3, f);
   fclose(f);
}

/* states= and ahead= */
#define STATE_FRAMES 1024
static int states_at = -1, states_len, states_laps, states_lap;
static int ahead_from = -1, ahead_state_only, ahead_count = 1, ahead_check;
static int ahead_context;             /* in a run-ahead's own save or load */
static int unseen_from = -1;
static const char *endstate_path;
static int preempt_from = -1, preempt_frames = 2, preempt_every = 5, preempt_replays;
#define PREEMPT_MAX 16
static int leads_from = -1, leads_count = 1, leads_running;
static int states_failed;
static int state_hidden;              /* a frame that is run and not shown */
static unsigned long state_picture[STATE_FRAMES][2];   /* the first lap's */
static int16_t *state_sound[STATE_FRAMES];
static size_t state_sound_len[STATE_FRAMES];
static int state_differs[2], state_first[2], state_sound_max;

static void state_differ(int what)
{
   if (!state_differs[what]++)
      state_first[what] = frame_index;
}

static void state_saw_picture(unsigned long a, unsigned long b)
{
   const int f = frame_index - states_at;
   if (f < 0 || f >= states_len)
      return;
   if (!states_lap)
   {
      state_picture[f][0] = a;
      state_picture[f][1] = b;
   }
   else if (state_picture[f][0] != a || state_picture[f][1] != b)
      state_differ(0);
}

/* A streamed sound is decoded from another point after a restore, and its
 * last bit of a float with it: by one is the same. */
static void state_saw_sound(const int16_t *d, size_t frames)
{
   const int f = frame_index - states_at;
   int most = 0;
   size_t i;
   if (f < 0 || f >= states_len)
      return;
   if (!states_lap)
   {
      state_sound[f]     = (int16_t *)realloc(state_sound[f], frames * 4 + 1);
      state_sound_len[f] = frames;
      memcpy(state_sound[f], d, frames * 4);
      return;
   }
   if (frames != state_sound_len[f])
      most = 65535;
   for (i = 0; i < frames * 2 && most < 65535; i++)
   {
      const int e = abs((int)d[i] - state_sound[f][i]);
      most = e > most ? e : most;
   }
   state_sound_max = most > state_sound_max ? most : state_sound_max;
   if (most > 1)
      state_differ(1);
}

static void video_refresh(const void *data, unsigned w, unsigned h, size_t pitch)
{
   char hash[17];
   (void)pitch;
   if (state_hidden)
      return;
   if (data != RETRO_HW_FRAME_BUFFER_VALID)
      return;
   presented++;
   if (w > fb_w || h > fb_h)
   {
      w = w > fb_w ? fb_w : w;
      h = h > fb_h ? fb_h : h;
   }
   frame_w = w;
   frame_h = h;
   if (!read_frame(w, h))
   {
      fprintf(stderr, "vk_host: frame %d: nothing to read back\n", frame_index);
      return;
   }
   if (states_at >= 0)
   {
      unsigned long a, b;
      hash_frame(hash);
      if (sscanf(hash, "%8lx%8lx", &a, &b) == 2)
         state_saw_picture(a, b);
   }
   if (frame_index >= print_from)
   {
      hash_frame(hash);
      printf("frame %d %ux%u %s\n", frame_index, w, h, hash);
   }
   if (shots && ppm_path)
   {
      const char *p = shots;
      while (p && *p)
      {
         if (atoi(p) == frame_index)
         {
            char name[512];
            sprintf(name, "%s_%d.ppm", ppm_path, frame_index);
            write_ppm(name, w, h);
            break;
         }
         p = strchr(p, ',');
         if (p)
            p++;
      }
   }
   if (sync_grow_from >= 0 && frame_index >= sync_grow_from
         && sync_grow_to > 0 && sync_grow_to <= 8 && !iface_now)
   {
      sync_count  = (unsigned)sync_grow_to;
      iface_at[1] = iface;
      iface_now   = 1;
      memset(&iface_at[0], 0, sizeof(iface_at[0]));
   }
   sync_index = (sync_index + 1) % sync_count;
}

/* sound=1: how much of the sound each frame brings, and a hash of it */
static int print_sound;
static unsigned long sound_hash(const int16_t *d, size_t frames)
{
   unsigned long hash = 2166136261ul;
   size_t i;
   for (i = 0; i < frames * 2; i++)
      hash = ((hash ^ (unsigned long)(uint16_t)d[i]) * 16777619ul) & 0xfffffffful;
   return hash;
}
/* pcm=<path>: what the core plays, as raw 16 bit stereo */
static FILE *pcm_file;
static size_t audio_batch(const int16_t *d, size_t frames)
{
   if (state_hidden)
      return frames;
   if (pcm_file)
      fwrite(d, 4, frames, pcm_file);
   if (print_sound)
      printf("sound %d %lu %08lx\n", frame_index, (unsigned long)frames, sound_hash(d, frames));
   if (states_at >= 0)
      state_saw_sound(d, frames);
   return frames;
}
static void audio_sample(int16_t l, int16_t r) { (void)l; (void)r; }
static void input_poll(void) { }
/* look=from,to,value: the right stick's vertical axis held between two
 * frames, as egl_host takes it */
static int look_from = -1, look_to = -1, look_val = 0;
/* stick=from,to,x,y: the left stick held there between two frames; given
 * more than once to steer a menu's cursor */
#define STICK_HOLDS 64
static struct { int from, to, x, y; } stick_holds[STICK_HOLDS];
static int stick_hold_count;
/* pad=from,to,id: a joypad button (its RETRO_DEVICE_ID_JOYPAD number) held
 * between two frames; given more than once for more buttons or presses */
static unsigned pad_device = RETRO_DEVICE_JOYPAD;
static int frame_times;

/* slow=<ms>: see the top */
#define SLOW_SAMPLES 4096
#define SLOW_DEPTH 40
static double slow_ms;
static void *slow_stack[SLOW_SAMPLES][SLOW_DEPTH];
static int slow_len[SLOW_SAMPLES];
static volatile int slow_count;
static timer_t slow_timer;
static int slow_timed;           /* there is one */
static double slow_last;         /* the last sample's end, in processor time */
static double slow_other;        /* the frame's time that is not the core's */

static double slow_now(void)
{
   struct timespec t;
   clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
   return t.tv_sec * 1000.0 + t.tv_nsec / 1000000.0;
}

static void slow_sample(int sig)
{
   double now = slow_now();
   (void)sig;
   /* a wait goes on through many of these and has run for none of them */
   if (now - slow_last > 0.1 && slow_count < SLOW_SAMPLES)
   {
      slow_len[slow_count] = backtrace(slow_stack[slow_count], SLOW_DEPTH);
      slow_count++;
   }
   slow_last   = slow_now();
   slow_other += slow_last - now;
}

static void slow_every(long nsec)
{
   struct itimerspec every;
   if (!slow_timed)
      return;
   memset(&every, 0, sizeof(every));
   every.it_interval.tv_nsec = every.it_value.tv_nsec = nsec;
   timer_settime(slow_timer, 0, &every, NULL);
}

/* The frame read back and hashed is the host's work and not the core's. */
static void slow_video_refresh(const void *data, unsigned w, unsigned h, size_t pitch)
{
   double began;
   slow_every(0);
   began = slow_now();
   video_refresh(data, w, h, pitch);
   slow_last   = slow_now();
   slow_other += slow_last - began;
   slow_every(250000);
}

static void slow_start(void)
{
   struct sigaction sa;
   struct sigevent ev;
   void *warm[2];
   backtrace(warm, 2);
   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = slow_sample;
   sa.sa_flags   = SA_RESTART;
   sigaction(SIGPROF, &sa, NULL);
   memset(&ev, 0, sizeof(ev));
   ev.sigev_notify = SIGEV_THREAD_ID;
   ev.sigev_signo  = SIGPROF;
   ev._sigev_un._tid = (int)syscall(SYS_gettid);
   if (timer_create(CLOCK_MONOTONIC, &ev, &slow_timer))
   {
      fprintf(stderr, "vk_host: no timer for slow=\n");
      return;
   }
   slow_timed = 1;
   slow_every(250000);
}

static void slow_tell(int frame, double ms)
{
   int i, j;
   Dl_info di;
   printf("slow %d %.2f ms %d samples\n", frame, ms, slow_count);
   for (i = 0; i < slow_count; i++)
   {
      printf("at");
      for (j = 2; j < slow_len[i]; j++)
         if (dladdr(slow_stack[i][j], &di) && di.dli_fname)
         {
            const char *name = strrchr(di.dli_fname, '/');
            printf(" %s+%lx", name ? name + 1 : di.dli_fname,
                  (unsigned long)((char *)slow_stack[i][j] - (char *)di.dli_fbase));
         }
      printf("\n");
   }
   fflush(stdout);
}
#define PAD_HOLDS 512
static struct { int from, to, id; } pad_holds[PAD_HOLDS];
static int pad_hold_count;
/* dir=<path>: the system and save directory */
static const char *sys_dir = "/tmp/vk_host_sys";
#ifdef VK_HOST_CONSOLE
/* one console of link_host: its answer to GET_LINK_INTERFACE */
static bool (*link_env)(void *data);
#endif
/* wander=from,seed: a player who from that frame on walks, looks about and
 * presses this and that, the same way every time for a seed.  He keeps off
 * the menu and the quick save. */
static int wander_from = -1;
static unsigned wander_seed;

static unsigned wander_draw(unsigned what, unsigned slot)
{
   unsigned h = (wander_seed * 0x9e3779b1u) ^ (what * 0x85ebca77u) ^ (slot * 0xc2b2ae3du);
   h ^= h >> 15;
   h  = (h * 0x2c1b3c6du) & 0xffffffffu;
   h ^= h >> 12;
   h  = (h * 0x297a2d39u) & 0xffffffffu;
   return h ^ (h >> 15);
}

static int wander_button(unsigned id)
{
   /* percent of the slots it is down in, by RetroPad button */
   static const unsigned char often[16] = {
      12, 4, 1, 0, 0, 1, 2, 2,   /* B Y Select Start Up Down Left Right */
      8, 4, 3, 5, 25, 45, 3, 1   /* A X L R L2 R2 L3 R3 */
   };
   return id < 16 && wander_draw(id, (unsigned)(frame_index - wander_from) / 14) % 100 < often[id];
}

static int16_t wander_stick(unsigned index, unsigned axis)
{
   const unsigned f    = (unsigned)(frame_index - wander_from);
   const unsigned draw = wander_draw(32 + index * 2 + axis, f / (index ? 24 : 50));
   const int at        = (int)(draw >> 8) % 65535 - 32767;

   if (index)                                      /* looking: mostly not, and little up or down */
      return (int16_t)(draw % 5 < 2 ? (axis ? at / 4 : at) : 0);
   if (axis)                                       /* walking: forwards more than back */
      return (int16_t)(draw % 4 ? -32767 : at);
   return (int16_t)(draw % 3 ? 0 : at);
}

static int16_t input_state(unsigned a, unsigned b, unsigned c, unsigned d)
{
   int i;
   if (a == 0 && wander_from >= 0 && frame_index >= wander_from)
   {
      if (b == RETRO_DEVICE_JOYPAD)
         return (int16_t)wander_button(d);
      if (b == RETRO_DEVICE_ANALOG && c <= RETRO_DEVICE_INDEX_ANALOG_RIGHT)
         return wander_stick(c == RETRO_DEVICE_INDEX_ANALOG_RIGHT, d == RETRO_DEVICE_ID_ANALOG_Y);
   }
   if (a == 0 && b == RETRO_DEVICE_JOYPAD)
      for (i = 0; i < pad_hold_count; i++)
         if ((int)d == pad_holds[i].id && frame_index >= pad_holds[i].from
               && frame_index < pad_holds[i].to)
            return 1;
   if (b == RETRO_DEVICE_ANALOG && c == RETRO_DEVICE_INDEX_ANALOG_RIGHT && d == RETRO_DEVICE_ID_ANALOG_Y
         && frame_index >= look_from && frame_index < look_to)
      return (int16_t)look_val;
   if (b == RETRO_DEVICE_ANALOG && c == RETRO_DEVICE_INDEX_ANALOG_LEFT)
      for (i = 0; i < stick_hold_count; i++)
         if (frame_index >= stick_holds[i].from && frame_index < stick_holds[i].to)
            return (int16_t)(d == RETRO_DEVICE_ID_ANALOG_Y ? stick_holds[i].y : stick_holds[i].x);
   return 0;
}

/* the HDR presentation contract a frontend with HDR output on hands the
 * core: a PQ swapchain, paper white 200 nits, peak 1000, accurate gamut */
static bool hdr_metadata(void *data)
{
   struct retro_hdr_metadata *md = (struct retro_hdr_metadata *)data;
   if (md->version != 1 || md->size < sizeof(*md))
      return false;
   md->output_mode      = 1;
   md->source_formats   = RETRO_HDR_SOURCE_FORMAT_HDR10_2101010 | RETRO_HDR_SOURCE_FORMAT_SCRGB_RGBA16F;
   md->paper_white_nits = 200.0f;
   md->max_nits         = 1000.0f;
   md->min_nits         = 0.0f;
   md->expand_gamut     = 0;
   md->color_primaries  = 9;
   md->transfer_function = 16;
   return true;
}

/* The display behind it, for GET_DISPLAY_METADATA: HOST_DISPLAY names its
 * primaries - p3 (the default), rec2020, rec709 - or none for a frontend
 * that knows nothing of its display.  Peak 1000 nits, from the EDID. */
static bool display_metadata(void *data)
{
   static const unsigned short prims[3][8] = {
      { 6800, 3200, 2650, 6900, 1500,  600, 3127, 3290 },  /* P3-D65  */
      { 7080, 2920, 1700, 7970, 1310,  460, 3127, 3290 },  /* Rec.2020 */
      { 6400, 3300, 3000, 6000, 1500,  600, 3127, 3290 }   /* Rec.709 */
   };
   struct retro_display_metadata *dm = (struct retro_display_metadata *)data;
   const char *which = getenv("HOST_DISPLAY");
   int sel = 0;
   unsigned i;
   if (dm->version != 1 || dm->size < sizeof(*dm))
      return false;
   dm->hdr.version = 1;
   dm->hdr.size    = sizeof(dm->hdr);
   if (!hdr_metadata(&dm->hdr))
      return false;
   if (which && !strcmp(which, "none"))
      return true;
   if (which && !strcmp(which, "rec2020"))
      sel = 1;
   else if (which && !strcmp(which, "rec709"))
      sel = 2;
   for (i = 0; i < 8; i++)
      dm->caps.primaries_xy[i] = prims[sel][i];
   dm->caps.peak_nits           = 1000.0f;
   dm->caps.max_frame_avg_nits  = 400.0f;
   dm->caps.supported_eotf_mask = 3;
   dm->caps.capability_source   = 2;
   return true;
}

static bool env_cb(unsigned cmd_id, void *data)
{
   int i;
   switch (cmd_id)
   {
   case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
   {
      /* HOST_SURFACES names what the host offers beyond the SDR
       * surface: "hdr10", "scrgb" or both (the default), "none" */
      enum retro_pixel_format f = *(const enum retro_pixel_format *)data;
      const char *have = getenv("HOST_SURFACES");
      if (!have)
         have = "hdr10 scrgb";
      if (f == RETRO_PIXEL_FORMAT_SCRGB_RGBA16F && !strstr(have, "scrgb"))
         return false;
      if (f == RETRO_PIXEL_FORMAT_HDR10_2101010 && !strstr(have, "hdr10"))
         return false;
      scrgb = f == RETRO_PIXEL_FORMAT_SCRGB_RGBA16F;
      return true;
   }
#ifdef VK_HOST_CONSOLE
   case RETRO_ENVIRONMENT_GET_LINK_INTERFACE:
      return link_env && link_env(data);
#endif
   case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
      ((struct retro_log_callback *)data)->log = log_cb;
      return true;
   case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
   case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
      *(const char **)data = sys_dir;
      return true;
   case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
      *(unsigned *)data = 2;
      return true;
   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
      core_options = ((const struct retro_core_options_v2 *)data)->definitions;
      return true;
   case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
      core_options = ((const struct retro_core_options_v2_intl *)data)->us->definitions;
      return true;
   case RETRO_ENVIRONMENT_GET_VARIABLE:
   {
      /* the command line's value, else the default the core declared,
       * as a frontend answers: a core must not see an option unanswered */
      struct retro_variable *v = (struct retro_variable *)data;
      const struct retro_core_option_v2_definition *d;
      for (i = 0; i < num_opts; i++)
         if (!strcmp(v->key, opt_key[i]))
         {
            v->value = opt_val[i];
            return true;
         }
      for (d = core_options; d && d->key; d++)
         if (!strcmp(v->key, d->key) && d->default_value)
         {
            v->value = d->default_value;
            return true;
         }
      v->value = NULL;
      return false;
   }
   case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER:
      *(unsigned *)data = RETRO_HW_CONTEXT_VULKAN;
      return true;
   case RETRO_ENVIRONMENT_GET_HDR_METADATA:
      return hdr_metadata(data);
   case RETRO_ENVIRONMENT_GET_DISPLAY_METADATA:
      return display_metadata(data);
   case RETRO_ENVIRONMENT_SET_HW_RENDER:
   {
      struct retro_hw_render_callback *cb = (struct retro_hw_render_callback *)data;
      if (cb->context_type != RETRO_HW_CONTEXT_VULKAN)
      {
         fprintf(stderr, "vk_host: the core asked for context type %d, not Vulkan\n", (int)cb->context_type);
         return false;
      }
      hw = *cb;
      have_hw = 1;
      return true;
   }
   case RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE:
      negotiate = (const struct retro_hw_render_context_negotiation_interface_vulkan *)data;
      return true;
   case RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT:
      *(unsigned *)data = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN_VERSION;
      return true;
   case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE:
      if (!device)
         return false;
      *(const struct retro_hw_render_interface **)data = (const struct retro_hw_render_interface *)&iface_at[iface_now];
      return true;
   case RETRO_ENVIRONMENT_SHUTDOWN:
      shutdown_asked = 1;
      return true;
   case RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE:
      if (data)
         *(int *)data = state_hidden ? RETRO_AV_ENABLE_FAST_SAVESTATES
               : RETRO_AV_ENABLE_VIDEO | RETRO_AV_ENABLE_AUDIO;
      return true;
   case RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT:
      if (data)
         *(int *)data = ahead_context ? RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE
               : RETRO_SAVESTATE_CONTEXT_NORMAL;
      return true;
   case RETRO_ENVIRONMENT_GET_EXECUTION_PHASE:
      if (data)
         *(int *)data = preempt_replays ? RETRO_EXECUTION_PHASE_REPLAY
               : leads_running || (ahead_from >= 0 && state_hidden)
               ? RETRO_EXECUTION_PHASE_SPECULATIVE : RETRO_EXECUTION_PHASE_RETAINED;
      return true;
   case RETRO_ENVIRONMENT_GET_CAN_DUPE:
      *(bool *)data = true;
      return true;
   case RETRO_ENVIRONMENT_SET_GEOMETRY:
   case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
      return true;
   }
   return false;
}

#ifdef VK_HOST_CONSOLE
int vk_host_console(bool (*env)(void *), int argc, char **argv);
int vk_host_console(bool (*env)(void *), int argc, char **argv)
#else
int main(int argc, char **argv)
#endif
{
   void *so;
   int frames, i, game;
   struct retro_game_info gi;
   struct retro_system_av_info av;
   void (*set_env)(retro_environment_t);
   void (*set_vid)(retro_video_refresh_t);
   void (*set_as)(retro_audio_sample_t);
   void (*set_ab)(retro_audio_sample_batch_t);
   void (*set_ip)(retro_input_poll_t);
   void (*set_is)(retro_input_state_t);
   void (*r_init)(void);
   bool (*r_load)(const struct retro_game_info *);
   void (*r_av)(struct retro_system_av_info *);
   void (*r_run)(void);
   size_t (*r_state_size)(void);
   bool (*r_state)(void *, size_t);
   bool (*r_restore)(const void *, size_t);
   void *state      = NULL;
   size_t state_len = 0;
   unsigned char *whole = NULL;
   size_t whole_len = 0;
   double state_ms = 0.0, restore_ms = 0.0, restore_max = 0.0;
   long states_taken = 0, states_restored = 0;
   void (*r_unload)(void);
   void (*r_deinit)(void);

   if (argc < 4)
   {
      fprintf(stderr, "usage: %s <core.so> <content> <frames> [key=value ...]\n", argv[0]);
      return 2;
   }
#ifdef VK_HOST_CONSOLE
   link_env = env;
#endif
   if (getenv("HOST_SYS_DIR"))
      sys_dir = getenv("HOST_SYS_DIR");
   frames = atoi(argv[3]);
   for (i = 4; i < argc && num_opts < MAX_OPTIONS; i++)
   {
      char *eq = strchr(argv[i], '=');
      if (!eq)
         continue;
      *eq = '\0';
      if (!strcmp(argv[i], "ppm"))
         ppm_path = eq + 1;
      else if (!strcmp(argv[i], "then"))
      {
         if (num_then < MAX_THEN)
            then_content[num_then++] = eq + 1;
      }
      else if (!strcmp(argv[i], "shots"))
         shots = eq + 1;
      else if (!strcmp(argv[i], "allocs"))
         allocs_budget = atol(eq + 1);
      else if (!strcmp(argv[i], "reads"))
         reads_budget = atol(eq + 1);
      else if (!strcmp(argv[i], "sound"))
         print_sound = atoi(eq + 1);
      else if (!strcmp(argv[i], "from"))
         print_from = atoi(eq + 1);
      else if (!strcmp(argv[i], "look"))
         sscanf(eq + 1, "%d,%d,%d", &look_from, &look_to, &look_val);
      else if (!strcmp(argv[i], "dir"))
         sys_dir = eq + 1;
      else if (!strcmp(argv[i], "sync"))
         sscanf(eq + 1, "%d,%d", &sync_grow_from, &sync_grow_to);
      else if (!strcmp(argv[i], "times"))
         frame_times = atoi(eq + 1);
      else if (!strcmp(argv[i], "pcm"))
         pcm_file = fopen(eq + 1, "wb");
      else if (!strcmp(argv[i], "slow"))
         slow_ms = atof(eq + 1);
      else if (!strcmp(argv[i], "device"))
         pad_device = (unsigned)atoi(eq + 1);
      else if (!strcmp(argv[i], "states"))
      {
         sscanf(eq + 1, "%d,%d,%d", &states_at, &states_len, &states_laps);
         if (states_len > STATE_FRAMES)
            states_len = STATE_FRAMES;
      }
      else if (!strcmp(argv[i], "endstate"))
         endstate_path = eq + 1;
      else if (!strcmp(argv[i], "preempt"))
         sscanf(eq + 1, "%d,%d,%d", &preempt_from, &preempt_frames, &preempt_every);
      else if (!strcmp(argv[i], "leads"))
         sscanf(eq + 1, "%d,%d", &leads_from, &leads_count);
      else if (!strcmp(argv[i], "unseen"))
         unseen_from = atoi(eq + 1);
      else if (!strcmp(argv[i], "ahead"))
         sscanf(eq + 1, "%d,%d,%d,%d", &ahead_from, &ahead_state_only, &ahead_count, &ahead_check);
      else if (!strcmp(argv[i], "wander"))
         sscanf(eq + 1, "%d,%u", &wander_from, &wander_seed);
      else if (!strcmp(argv[i], "stick"))
      {
         if (stick_hold_count < STICK_HOLDS && sscanf(eq + 1, "%d,%d,%d,%d",
               &stick_holds[stick_hold_count].from, &stick_holds[stick_hold_count].to,
               &stick_holds[stick_hold_count].x, &stick_holds[stick_hold_count].y) == 4)
            stick_hold_count++;
      }
      else if (!strcmp(argv[i], "pad"))
      {
         if (pad_hold_count < PAD_HOLDS && sscanf(eq + 1, "%d,%d,%d", &pad_holds[pad_hold_count].from,
               &pad_holds[pad_hold_count].to, &pad_holds[pad_hold_count].id) == 3)
            pad_hold_count++;
      }
      else
      {
         opt_key[num_opts] = argv[i];
         opt_val[num_opts] = eq + 1;
         num_opts++;
      }
   }

   so = dlopen(argv[1], RTLD_NOW);
   if (!so)
   {
      fprintf(stderr, "dlopen: %s\n", dlerror());
      return 2;
   }
   *(void **)&set_env  = dlsym(so, "retro_set_environment");
   *(void **)&set_vid  = dlsym(so, "retro_set_video_refresh");
   *(void **)&set_as   = dlsym(so, "retro_set_audio_sample");
   *(void **)&set_ab   = dlsym(so, "retro_set_audio_sample_batch");
   *(void **)&set_ip   = dlsym(so, "retro_set_input_poll");
   *(void **)&set_is   = dlsym(so, "retro_set_input_state");
   *(void **)&r_init   = dlsym(so, "retro_init");
   *(void **)&r_load   = dlsym(so, "retro_load_game");
   *(void **)&r_av     = dlsym(so, "retro_get_system_av_info");
   *(void **)&r_run    = dlsym(so, "retro_run");
   *(void **)&r_state_size = dlsym(so, "retro_serialize_size");
   *(void **)&r_state      = dlsym(so, "retro_serialize");
   *(void **)&r_restore    = dlsym(so, "retro_unserialize");
   *(void **)&r_unload = dlsym(so, "retro_unload_game");
   *(void **)&r_deinit = dlsym(so, "retro_deinit");

   set_env(env_cb);
   set_vid(slow_ms > 0.0 ? slow_video_refresh : video_refresh);
   set_as(audio_sample);
   set_ab(audio_batch);
   set_ip(input_poll);
   set_is(input_state);
   for (game = 0; game <= num_then; game++)
   {
      r_init();

      memset(&gi, 0, sizeof(gi));
      gi.path = game ? then_content[game - 1] : argv[2];
      if (num_then)
         printf("game %d\n", game);
      if (!r_load(&gi))
      {
         fprintf(stderr, "vk_host: load failed\n");
         return 2;
      }
      /* a frontend names the device on the first port once the content is
       * loaded; device=<n> names another than the RetroPad */
      {
         void (*set_device)(unsigned, unsigned);
         *(void **)&set_device = dlsym(so, "retro_set_controller_port_device");
         if (set_device)
            set_device(0, pad_device);
      }
      if (!have_hw)
      {
         fprintf(stderr, "vk_host: the core asked for no hardware context\n");
         return 2;
      }
      memset(&av, 0, sizeof(av));
      r_av(&av);
      if (av.geometry.max_width && av.geometry.max_height)
      {
         fb_w = av.geometry.max_width;
         fb_h = av.geometry.max_height;
      }
      free(pixels);
      pixels = (unsigned char *)malloc((size_t)fb_w * fb_h * 4);
      if (!make_device())
      {
         fprintf(stderr, "vk_host: no Vulkan device for what the core asked\n");
         return 2;
      }
      if (hw.context_reset)
         hw.context_reset();

      if (slow_ms > 0.0 && !game)
         slow_start();
      presented           = 0;
      draw_path_pipelines = -1;
      owner_violations    = -1;
      game_reads          = -1;
      game_allocs         = -1;
      shutdown_asked      = 0;
      for (frame_index = 0; frame_index < frames && !shutdown_asked; frame_index++)
      {
         /* times=1: the processor time each frame took, all threads together -
          * on a software rasterizer, what the frame cost to draw */
         clock_t before = frame_times ? clock() : 0;
         double began = slow_ms > 0.0 ? slow_now() : 0.0;
         slow_other = 0.0;
         slow_count = 0;
         if (     (states_at >= 0 && !states_lap && frame_index == states_at)
               || (ahead_from >= 0 && frame_index >= ahead_from))
         {
            double t;
            if (ahead_from >= 0 && ahead_check && frame_index > ahead_from)
            {
               whole_len = r_state_size();
               whole     = realloc(whole, whole_len + 1);
               if (!r_state(whole, whole_len))
                  return 3;
            }
            ahead_context = ahead_from >= 0;
            t = slow_now();
            if (!ahead_context || !state_len)
            {
               state_len = r_state_size();
               state     = realloc(state, state_len + 1);
            }
            if (!r_state(state, state_len))
            {
               fprintf(stderr, "vk_host: no state ahead of frame %d\n", frame_index);
               return 3;
            }
            state_ms += slow_now() - t;
            states_taken++;
            ahead_context = 0;
         }
         if (     (ahead_from >= 0 && frame_index >= ahead_from && !ahead_state_only)
               || (states_at >= 0 && states_laps > 0 && frame_index == states_at + states_len))
         {
            double t;
            if (ahead_from >= 0)
            {
               int k;
               state_hidden = 1;
               for (k = 0; k < ahead_count; k++)
                  r_run();
               state_hidden = 0;
            }
            ahead_context = ahead_from >= 0;
            t = slow_now();
            if (!r_restore(state, state_len))
            {
               fprintf(stderr, "vk_host: the state was refused at frame %d\n", frame_index);
               return 3;
            }
            t = slow_now() - t;
            restore_ms += t;
            restore_max = t > restore_max ? t : restore_max;
            states_restored++;
            ahead_context = 0;
            if (ahead_from >= 0 && ahead_check && frame_index > ahead_from)
            {
               size_t len = r_state_size(), at = 0;
               unsigned char *now = malloc(len + 1);
               if (!r_state(now, len))
                  return 3;
               while (at < len && at < whole_len && now[at] == whole[at])
                  at++;
               if (at < len || at < whole_len)
               {
                  if (!states_failed)
                     printf("frame %d: %lu bytes of state, %lu after running ahead, not the same from %lu\n",
                           frame_index, (unsigned long)whole_len, (unsigned long)len, (unsigned long)at);
                  states_failed++;
                  if (getenv("VK_HOST_STATES") && states_failed == 1)
                  {
                     char name[1024];
                     FILE *f;
                     sprintf(name, "%.1000s_a", getenv("VK_HOST_STATES"));
                     if ((f = fopen(name, "wb")))
                     {
                        fwrite(whole, 1, whole_len, f);
                        fclose(f);
                     }
                     sprintf(name, "%.1000s_b", getenv("VK_HOST_STATES"));
                     if ((f = fopen(name, "wb")))
                     {
                        fwrite(now, 1, len, f);
                        fclose(f);
                     }
                  }
               }
               free(now);
            }
            if (states_at >= 0)
            {
               if (states_lap)
               {
                  printf("lap %d: %d pictures differ, from frame %d; %d of sound, from frame %d, by %d at the most\n",
                        states_lap, state_differs[0], state_first[0], state_differs[1], state_first[1], state_sound_max);
                  if (state_differs[0] || state_differs[1])
                     states_failed = 1;
                  state_sound_max = 0;
               }
               memset(state_differs, 0, sizeof(state_differs));
               state_first[0] = state_first[1] = -1;
               frame_index = states_at;
               if (++states_lap > states_laps)
                  break;
            }
         }
         state_hidden = unseen_from >= 0 && frame_index >= unseen_from
               && (frame_index - unseen_from) % 3 != 2;
         if (preempt_from >= 0 && frame_index >= preempt_from)
         {
            static void *ring[PREEMPT_MAX];
            static int ring_start, ring_count;
            const int now = frame_index;
            int k, turn;
            double t;
            ahead_context = 1;
            if (!state_len)
               state_len = r_state_size();
            for (k = 0; k < preempt_frames; k++)
               if (!ring[k])
                  ring[k] = malloc(state_len);
            for (turn = 0; turn < 2 && ring_count >= preempt_frames && now % preempt_every == 0; turn++)
            {
               t = slow_now();
               if (!r_restore(ring[ring_start], state_len))
               {
                  printf("frame %d: the oldest state was refused\n", now);
                  ring_count = 0;
                  break;
               }
               t = slow_now() - t;
               restore_ms += t;
               restore_max = t > restore_max ? t : restore_max;
               states_restored++;
               preempt_replays = state_hidden = 1;
               for (k = 0; k < preempt_frames; k++)
               {
                  if (k && !r_state(ring[(ring_start + k) % preempt_frames], state_len))
                     return 3;
                  frame_index = now - preempt_frames + k;
                  wander_seed ^= turn ? 0 : 977;
                  r_run();
                  wander_seed ^= turn ? 0 : 977;
               }
               preempt_replays = state_hidden = 0;
               frame_index = now;
            }
            t = slow_now();
            if (!r_state(ring[ring_start], state_len))
            {
               fprintf(stderr, "vk_host: no state ahead of frame %d\n", now);
               return 3;
            }
            state_ms += slow_now() - t;
            states_taken++;
            ring_start = (ring_start + 1) % preempt_frames;
            ring_count++;
            ahead_context = 0;
            r_run();
         }
         else if (leads_from >= 0 && frame_index >= leads_from)
         {
            const int now = frame_index;
            double t;
            state_hidden = 1;
            r_run();
            ahead_context = 1;
            if (!state_len)
            {
               state_len = r_state_size();
               state     = realloc(state, state_len + 1);
            }
            t = slow_now();
            if (!r_state(state, state_len))
            {
               fprintf(stderr, "vk_host: no state after frame %d\n", now);
               return 3;
            }
            state_ms += slow_now() - t;
            states_taken++;
            ahead_context = 0;
            leads_running = 1;
            while (frame_index < now + leads_count)
            {
               frame_index++;
               state_hidden = frame_index < now + leads_count;
               r_run();
            }
            leads_running = 0;
            frame_index   = now;
            ahead_context = 1;
            t = slow_now();
            if (!r_restore(state, state_len))
            {
               fprintf(stderr, "vk_host: the state was refused after frame %d\n", now);
               return 3;
            }
            t = slow_now() - t;
            restore_ms += t;
            restore_max = t > restore_max ? t : restore_max;
            states_restored++;
            ahead_context = 0;
         }
         else
            r_run();
         state_hidden = 0;
         if (slow_ms > 0.0)
         {
            double took = slow_now() - began - slow_other;
            if (took > slow_ms)
               slow_tell(frame_index, took);
         }
         if (frame_times)
            printf("cost %d %.1f ms\n", frame_index,
                  (double)(clock() - before) * 1000.0 / (double)CLOCKS_PER_SEC);
      }

      if (endstate_path)
      {
         size_t len = r_state_size();
         void *last = malloc(len + 1);
         FILE *f    = fopen(endstate_path, "wb");
         if (f && r_state(last, len))
            fwrite(last, 1, len, f);
         if (f)
            fclose(f);
         free(last);
      }
      if (states_taken)
         fprintf(stderr, "vk_host: a state of %lu bytes in %.2f ms, a restore in %.2f ms, %.2f at the most\n",
               (unsigned long)state_len, state_ms / states_taken,
               states_restored ? restore_ms / states_restored : 0.0, restore_max);
      if (ppm_path && presented && !shots)
         write_ppm(ppm_path, frame_w, frame_h);
      if (shutdown_asked)
         fprintf(stderr, "vk_host: the core asked to shut down after frame %d\n", frame_index - 1);
      fprintf(stderr, "vk_host: %d frames run, %d presented\n", frame_index, presented);
      if (pcm_file)
         fclose(pcm_file);
      pcm_file = NULL;
      if (hw.context_destroy)
         hw.context_destroy();
      r_unload();
      r_deinit();
      free_device();
      if (states_failed)
      {
         fprintf(stderr, "vk_host: a restored state did not go on as it was, %d times\n", states_failed);
         return 3;
      }
      if (draw_path_pipelines < 0)
      {
         fprintf(stderr, "vk_host: the core did not report its draw path pipelines\n");
         return 3;
      }
      if (owner_violations != 0)
      {
         fprintf(stderr, "vk_host: %ld ownership violations or staging spills between the two threads (the core reports %s)\n",
               owner_violations, owner_violations < 0 ? "nothing" : "them");
         return 3;
      }
      if (draw_path_pipelines > 0)
      {
         fprintf(stderr, "vk_host: %ld pipelines made on the draw path (the core must warm every one)\n",
               draw_path_pipelines);
         return 3;
      }
      if (reads_budget >= 0 && (game_reads < 0 || game_reads > reads_budget))
      {
         fprintf(stderr, "vk_host: %ld bytes read from files on the main thread over the in-game frames, %ld allowed\n",
               game_reads, reads_budget);
         return 3;
      }
      if (allocs_budget >= 0 && (game_allocs < 0 || game_allocs > allocs_budget))
      {
         fprintf(stderr, "vk_host: %ld renderer allocations over the in-game frames, %ld allowed\n",
               game_allocs, allocs_budget);
         return 3;
      }
   }
   return 0;
}
