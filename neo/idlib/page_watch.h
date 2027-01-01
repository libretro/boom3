/*
 * page_watch: memory that can tell which of its pages were written to, from
 * the system: no handler of ours, and no work where it is written.
 *
 * Windows keeps it for what is allocated with MEM_WRITE_WATCH.  Linux has it
 * since 6.7 (userfaultfd's asynchronous write protection, read and set again
 * by PAGEMAP_SCAN).  Where there is neither, or it is not allowed, alloc says
 * so, and the caller takes other memory and copies all of it.
 */
#ifndef PAGE_WATCH_H
#define PAGE_WATCH_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*page_watch_run_t)(void *user, size_t offset, size_t bytes);

/* bytes of memory at a multiple of as much, a power of two of no less than
 * 64 KB; NULL without the means */
void *page_watch_alloc(size_t bytes);
void page_watch_free(void *at, size_t bytes);

/* Calls run, unless it is NULL, for what was written to since it was asked
 * last, in whole pages and in their order, and starts over.  What run writes
 * there itself may count for the next time.  0 when the system did not say:
 * it is to be taken for all written. */
int page_watch_written(void *at, size_t bytes, page_watch_run_t run, void *user);

#ifdef __cplusplus
}
#endif

#endif
