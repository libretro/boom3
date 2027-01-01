#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE                 /* syscall, MAP_ANONYMOUS, O_CLOEXEC */
#endif
#include "page_watch.h"

#if defined(_WIN32) && !defined(_XBOX) && !defined(__WINRT__)
#include <windows.h>

#ifndef WRITE_WATCH_FLAG_RESET
#define WRITE_WATCH_FLAG_RESET 1
#endif

#define WATCH_AT_ONCE 512

void *page_watch_alloc(size_t bytes)
{
   /* The system's own places are at multiples of 64 KB.  The rest of what is
    * reserved is room for the address, and not memory. */
   unsigned char *all = (unsigned char *)VirtualAlloc(NULL, bytes * 2,
         MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
   unsigned char *at;
   if (!all)
      return NULL;
   at = (unsigned char *)(((size_t)all + bytes - 1) & ~(bytes - 1));
   if (!VirtualAlloc(at, bytes, MEM_COMMIT, PAGE_READWRITE))
   {
      VirtualFree(all, 0, MEM_RELEASE);
      return NULL;
   }
   return at;
}

void page_watch_free(void *at, size_t bytes)
{
   MEMORY_BASIC_INFORMATION info;
   (void)bytes;
   if (at && VirtualQuery(at, &info, sizeof(info)))
      VirtualFree(info.AllocationBase, 0, MEM_RELEASE);
}

int page_watch_written(void *at, size_t bytes, page_watch_run_t run, void *user)
{
   void *pages[WATCH_AT_ONCE];
   unsigned char *from = (unsigned char *)at;
   unsigned char *end  = from + bytes;

   if (!run)
      return ResetWriteWatch(at, bytes) == 0;
   while (from < end)
   {
      ULONG_PTR count = WATCH_AT_ONCE;
      ULONG_PTR i;
      DWORD page      = 0;
      size_t first, size;
      if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, from, end - from, pages, &count, &page))
         return 0;
      if (!count)
         break;
      first = (unsigned char *)pages[0] - (unsigned char *)at;
      size  = page;
      for (i = 1; i < count; i++)
      {
         size_t next = (unsigned char *)pages[i] - (unsigned char *)at;
         if (next == first + size)
            size += page;
         else
         {
            run(user, first, size);
            first = next;
            size  = page;
         }
      }
      run(user, first, size);
      if (count < WATCH_AT_ONCE)
         break;
      from = (unsigned char *)pages[count - 1] + page;
   }
   return 1;
}

#elif defined(__linux__)
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>

/* As the kernel has them, for the headers that are older than it */
typedef unsigned long long watch_u64;
struct watch_api      { watch_u64 api, features, ioctls; };
struct watch_range    { watch_u64 start, len; };
struct watch_register { struct watch_range range; watch_u64 mode, ioctls; };
struct watch_region   { watch_u64 start, end, categories; };
struct watch_scan
{
   watch_u64 size, flags, start, end, walk_end, vec, vec_len, max_pages;
   watch_u64 category_inverted, category_mask, category_anyof_mask, return_mask;
};
#define WATCH_API             0xAA
#define WATCH_IOC_API         _IOWR(WATCH_API, 0x3F, struct watch_api)
#define WATCH_IOC_REGISTER    _IOWR(WATCH_API, 0x00, struct watch_register)
#define WATCH_IOC_SCAN        _IOWR('f', 16, struct watch_scan)
#define WATCH_REGISTER_WP     2
#define WATCH_UNPOPULATED     (1 << 13)
#define WATCH_ASYNC           (1 << 15)
#define WATCH_USER_MODE_ONLY  1
#define WATCH_SCAN_PROTECT    1     /* what was found, again */
#define WATCH_SCAN_CHECK      2
#define WATCH_WRITTEN         2     /* PAGE_IS_WRITTEN */
#define WATCH_AT_ONCE         256

static int watch_fd     = -1;
static int watch_map_fd = -1;
static int watch_users;
static int watch_cannot;

static void watch_close(void)
{
   if (watch_fd >= 0)
      close(watch_fd);
   if (watch_map_fd >= 0)
      close(watch_map_fd);
   watch_fd = watch_map_fd = -1;
}

static int watch_open(void)
{
#ifdef __NR_userfaultfd
   struct watch_api api;
   if (watch_cannot)
      return 0;
   if (watch_fd >= 0)
      return 1;
   memset(&api, 0, sizeof(api));
   api.api      = WATCH_API;
   api.features = WATCH_UNPOPULATED | WATCH_ASYNC;
   watch_fd     = (int)syscall(__NR_userfaultfd, O_CLOEXEC | O_NONBLOCK | WATCH_USER_MODE_ONLY);
   if (watch_fd >= 0 && !ioctl(watch_fd, WATCH_IOC_API, &api)
         && (watch_map_fd = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC)) >= 0)
      return 1;
   watch_close();
#endif
   watch_cannot = 1;
   return 0;
}

void *page_watch_alloc(size_t bytes)
{
   struct watch_register reg;
   unsigned char *all, *at;
   size_t before;
   if (!watch_open())
      return NULL;
   all = (unsigned char *)mmap(NULL, bytes * 2, PROT_READ | PROT_WRITE,
         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   if (all == (unsigned char *)MAP_FAILED)
      return NULL;
   at     = (unsigned char *)(((size_t)all + bytes - 1) & ~(bytes - 1));
   before = at - all;
   if (before)
      munmap(all, before);
   munmap(at + bytes, bytes - before);
#ifdef MADV_NOHUGEPAGE
   /* (a page is to be a small one) */
   madvise(at, bytes, MADV_NOHUGEPAGE);
#endif
   memset(&reg, 0, sizeof(reg));
   reg.range.start = (size_t)at;
   reg.range.len   = bytes;
   reg.mode        = WATCH_REGISTER_WP;
   if (!ioctl(watch_fd, WATCH_IOC_REGISTER, &reg) && page_watch_written(at, bytes, NULL, NULL))
   {
      watch_users++;
      return at;
   }
   munmap(at, bytes);
   if (!watch_users)
   {
      watch_close();
      watch_cannot = 1;
   }
   return NULL;
}

void page_watch_free(void *at, size_t bytes)
{
   if (!at)
      return;
   munmap(at, bytes);
   if (!--watch_users)
      watch_close();
}

int page_watch_written(void *at, size_t bytes, page_watch_run_t run, void *user)
{
   struct watch_region found[WATCH_AT_ONCE];
   struct watch_scan scan;
   memset(&scan, 0, sizeof(scan));
   scan.size          = sizeof(scan);
   scan.flags         = WATCH_SCAN_PROTECT | WATCH_SCAN_CHECK;
   scan.start         = (size_t)at;
   scan.end           = (size_t)at + bytes;
   scan.category_mask = WATCH_WRITTEN;
   scan.return_mask   = WATCH_WRITTEN;
   if (run)
   {
      scan.vec        = (size_t)found;
      scan.vec_len    = WATCH_AT_ONCE;
   }
   while (scan.start < scan.end)
   {
      int i, count = ioctl(watch_map_fd, WATCH_IOC_SCAN, &scan);
      if (count < 0)
      {
         if (errno == EINTR)
            continue;
         return 0;
      }
      if (run)
         for (i = 0; i < count; i++)
            run(user, (size_t)found[i].start - (size_t)at, (size_t)(found[i].end - found[i].start));
      if (scan.walk_end <= scan.start)
         break;
      scan.start = scan.walk_end;
   }
   return 1;
}

#else

void *page_watch_alloc(size_t bytes)
{
   (void)bytes;
   return NULL;
}

void page_watch_free(void *at, size_t bytes)
{
   (void)at;
   (void)bytes;
}

int page_watch_written(void *at, size_t bytes, page_watch_run_t run, void *user)
{
   (void)at;
   (void)bytes;
   (void)run;
   (void)user;
   return 0;
}
#endif
