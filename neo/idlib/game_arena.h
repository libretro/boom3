/*
 * game_arena: the memory of the game in a few blocks of its own, so that all
 * of it can be copied away and put back where it was.
 *
 * What the game and its guis allocate (Mem_GameScope in Heap.h says who that
 * is) comes from here, and everything else from the heap.  An image is a copy
 * of it, and of the globals that were named, in which every pointer still
 * points to the same: it is for this process and for as long as it runs.  The
 * book the arena keeps of itself is part of an image.
 *
 * One thread uses it, the engine's.  garena_owns is for all.
 */
#ifndef GAME_ARENA_H
#define GAME_ARENA_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 16 byte aligned; NULL when it has no room or the size is not for it */
void *garena_alloc(size_t bytes);
void garena_free(void *ptr);
int garena_owns(const void *ptr);
size_t garena_block_bytes(const void *ptr);

/* a global that is part of every image from now on */
int garena_global(void *at, size_t bytes);

/* Up to GARENA_IMAGES are kept, in the order they were taken; the oldest goes
 * when there is one more, or no room for what there is.  save returns 0 when there is no memory for it.
 * restore goes to the newest but back: it is the newest then, and may be gone
 * back to again.  keep lets go of all but so many of the newest. */
#define GARENA_IMAGES 1024
int garena_image_save(void);
int garena_image_restore(int back);
void garena_image_keep(int newest);
int garena_image_kept(void);

/* gives back the blocks; what was allocated in them is gone */
void garena_shutdown(void);

/* in use, and what the last save or restore had to copy */
void garena_stats(size_t *used, size_t *copied);

#ifdef __cplusplus
}
#endif

#endif
