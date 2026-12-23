/* The Vulkan pipeline cache's file (neo/renderer/vk/vk_cache.c) against a
 * driver made up here, since the software one in use on the build machines
 * keeps nothing in its cache.  What it checks: a file is written once there
 * is something to keep and only when there is more than before, the next run
 * gets the same bytes back, and a file that is cut short, altered or of
 * another driver never reaches the driver. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "renderer/vk/vk_internal.h"

vkb_state_t vkb;
vkb_procs_t vk;

static unsigned char fake_data[4096];
static size_t fake_bytes;      /* what the driver has in its cache */
static int fake_given;         /* caches made from a file's data */
static int failures;

static void expect(const char *what, long got, long want)
{
   if (got == want)
      return;
   printf("FAIL: %s: %ld, not %ld\n", what, got, want);
   failures++;
}

static VKAPI_ATTR VkResult VKAPI_CALL fake_get(VkDevice d, VkPipelineCache c, size_t *bytes, void *data)
{
   (void)d;
   (void)c;
   if (data)
      memcpy(data, fake_data, fake_bytes);
   *bytes = fake_bytes;
   return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL fake_create(VkDevice d, const VkPipelineCacheCreateInfo *ci,
      const VkAllocationCallbacks *a, VkPipelineCache *out)
{
   (void)d;
   (void)a;
   fake_given++;
   expect("the driver gets as many bytes as it gave", (long)ci->initialDataSize, (long)fake_bytes);
   expect("and the same", memcmp(ci->pInitialData, fake_data, fake_bytes) != 0, 0);
   memset(out, 0, sizeof(*out));
   return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL fake_merge(VkDevice d, VkPipelineCache to, uint32_t n, const VkPipelineCache *from)
{
   (void)d;
   (void)to;
   (void)n;
   (void)from;
   return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL fake_destroy(VkDevice d, VkPipelineCache c, const VkAllocationCallbacks *a)
{
   (void)d;
   (void)c;
   (void)a;
}

/* no pool: the write is done in the call */
int workpool_submit(workjob_t *job) { (void)job; return 0; }
int workpool_take(workjob_t *job) { (void)job; return 0; }
void workpool_stop(void) { }
int workjob_state(workjob_t *job) { (void)job; return WORKJOB_IDLE; }

static long file_size(const char *path)
{
   FILE *f = fopen(path, "rb");
   long n;
   if (!f)
      return -1;
   fseek(f, 0, SEEK_END);
   n = ftell(f);
   fclose(f);
   return n;
}

static void file_put(const char *path, const void *data, size_t bytes)
{
   FILE *f = fopen(path, "wb");
   fwrite(data, 1, bytes, f);
   fclose(f);
}

static int restored(const char *path)
{
   fake_given = 0;
   vkb_cache_file(path);
   return fake_given;
}

int main(void)
{
   const char *path = "vk_cache_test.bin";
   unsigned char *file;
   long whole;
   size_t i;
   FILE *f;

   vk.vkGetPipelineCacheData    = fake_get;
   vk.vkCreatePipelineCache     = fake_create;
   vk.vkMergePipelineCaches     = fake_merge;
   vk.vkDestroyPipelineCache    = fake_destroy;
   vkb.ready                    = 1;
   vkb.pipelineCache            = (VkPipelineCache)(size_t)1;
   vkb.properties.vendorID      = 0x1002;
   vkb.properties.driverVersion = 7;
   for (i = 0; i < sizeof(fake_data); i++)
      fake_data[i] = (unsigned char)(i * 31 + (i >> 5));

   remove(path);
   expect("no file, nothing restored", restored(path), 0);
   fake_bytes = 32;
   vkb_cache_save();
   expect("an empty cache is not written", file_size(path), -1);
   fake_bytes = 1000;
   vkb_cache_save();
   expect("written", file_size(path) > 1000, 1);
   expect("restored", restored(path), 1);

   remove(path);
   vkb_cache_save();
   expect("not written with nothing new", file_size(path), -1);
   fake_bytes = 3000;
   vkb_cache_save();
   whole = file_size(path);
   expect("written with more", whole > 3000, 1);
   expect("restored again", restored(path), 1);

   vkb.properties.driverVersion = 8;
   expect("another driver's", restored(path), 0);
   vkb.properties.driverVersion = 7;

   file = (unsigned char *)malloc((size_t)whole);
   f    = fopen(path, "rb");
   expect("read back", (long)fread(file, 1, (size_t)whole, f), whole);
   fclose(f);
   for (i = 0; i < (size_t)whole; i += 97)
   {
      file_put(path, file, i);
      expect("cut short", restored(path), 0);
      file[i] ^= 0x10;
      file_put(path, file, (size_t)whole);
      file[i] ^= 0x10;
      expect("altered", restored(path), 0);
   }
   vkb_cache_save();
   expect("a bad file is replaced", restored(path), 1);

   free(file);
   remove(path);
   if (!failures)
      printf("vk_cache: ok\n");
   return failures != 0;
}
