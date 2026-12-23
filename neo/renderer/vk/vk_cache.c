/*
 * vk_cache: the driver's pipeline cache, kept in a file from one run to
 * the next.  What is in it is the driver's own; round it goes a header
 * that says which driver and device it is of, and a checksum, since a
 * driver need not survive a file that was cut short.
 */
#include <stdlib.h>
#include <string.h>

#include <encodings/crc32.h>
#include <streams/file_stream.h>

#include "vk_internal.h"

#define VKB_CACHE_MAGIC 0x31434b56u    /* VKC1, and this machine's byte order */
#define VKB_CACHE_MAX   (256u << 20)

typedef struct vkb_cache_header
{
   uint32_t magic;
   uint32_t bytes;
   uint32_t crc;
   uint32_t vendor;
   uint32_t device;
   uint32_t driver;
   uint8_t uuid[VK_UUID_SIZE];
} vkb_cache_header_t;

static char vkb_cache_path[4096];
static workjob_t vkb_cache_job;
static size_t vkb_cache_bytes;         /* what the file has; the job's while it is out */

static void vkb_cache_header_make(vkb_cache_header_t *header, const void *data, size_t bytes)
{
   memset(header, 0, sizeof(*header));
   header->magic  = VKB_CACHE_MAGIC;
   header->bytes  = (uint32_t)bytes;
   header->crc    = encoding_crc32(0, (const uint8_t *)data, bytes);
   header->vendor = vkb.properties.vendorID;
   header->device = vkb.properties.deviceID;
   header->driver = vkb.properties.driverVersion;
   memcpy(header->uuid, vkb.properties.pipelineCacheUUID, VK_UUID_SIZE);
}

void vkb_cache_file(const char *path)
{
   VkPipelineCacheCreateInfo ci;
   VkPipelineCache kept = VK_NULL_HANDLE;
   vkb_cache_header_t header, expected;
   void *data    = NULL;
   int64_t bytes = 0;

   vkb_cache_path[0] = '\0';
   vkb_cache_bytes   = 0;
   if (!vkb.ready || !vkb.pipelineCache || !path || strlen(path) >= sizeof(vkb_cache_path))
      return;
   strcpy(vkb_cache_path, path);
   if (!filestream_exists(path) || !filestream_read_file(path, &data, &bytes))
      return;
   if (bytes > (int64_t)sizeof(header))
   {
      const uint8_t *body = (const uint8_t *)data + sizeof(header);
      const size_t size   = (size_t)bytes - sizeof(header);
      memcpy(&header, data, sizeof(header));
      vkb_cache_header_make(&expected, body, size);
      if (!memcmp(&header, &expected, sizeof(header)))
      {
         memset(&ci, 0, sizeof(ci));
         ci.sType           = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
         ci.initialDataSize = size;
         ci.pInitialData    = body;
         if (vk.vkCreatePipelineCache(vkb.device, &ci, NULL, &kept) == VK_SUCCESS)
         {
            if (vk.vkMergePipelineCaches(vkb.device, vkb.pipelineCache, 1, &kept) == VK_SUCCESS)
               vkb_cache_bytes = size;
            vk.vkDestroyPipelineCache(vkb.device, kept, NULL);
         }
      }
   }
   free(data);
}

static void vkb_cache_write(workjob_t *job, int worker)
{
   vkb_cache_header_t header;
   uint8_t *data;
   size_t bytes = 0;
   (void)job;
   (void)worker;

   if (vk.vkGetPipelineCacheData(vkb.device, vkb.pipelineCache, &bytes, NULL) != VK_SUCCESS)
      return;
   /* a driver that keeps nothing here answers with its header alone */
   if (bytes <= vkb_cache_bytes || bytes <= 16 + VK_UUID_SIZE || bytes > VKB_CACHE_MAX)
      return;
   data = (uint8_t *)malloc(sizeof(header) + bytes);
   if (!data)
      return;
   /* more may have come in since, and then what fits is whole as well */
   if (vk.vkGetPipelineCacheData(vkb.device, vkb.pipelineCache, &bytes, data + sizeof(header)) >= VK_SUCCESS)
   {
      vkb_cache_header_make(&header, data + sizeof(header), bytes);
      memcpy(data, &header, sizeof(header));
      if (filestream_write_file(vkb_cache_path, data, (int64_t)(sizeof(header) + bytes)))
         vkb_cache_bytes = bytes;
   }
   free(data);
}

/* Main thread, after pipelines were made: writes the file if the driver has
 * more to keep than is in it. */
void vkb_cache_save(void)
{
   if (!vkb_cache_path[0] || !vkb.pipelineCache || workjob_state(&vkb_cache_job) == WORKJOB_OUT)
      return;
   vkb_cache_job.run = vkb_cache_write;
   if (!workpool_submit(&vkb_cache_job))
      vkb_cache_write(&vkb_cache_job, 0);
}

void vkb_cache_quiet(void)
{
   if (workjob_state(&vkb_cache_job) == WORKJOB_OUT && !workpool_take(&vkb_cache_job))
      workpool_stop();
   vkb_cache_path[0] = '\0';
}
