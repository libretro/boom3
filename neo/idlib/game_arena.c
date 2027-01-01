/* game_arena: see the header. */
#include "game_arena.h"
#include "page_watch.h"

#include <stdlib.h>
#include <string.h>

#include "memalign.h"

#define GARENA_CHUNK_SHIFT  22
#define GARENA_CHUNK_BYTES  ((size_t)1 << GARENA_CHUNK_SHIFT)
#define GARENA_CHUNKS       48          /* 192 MiB, and the rest is the heap's */
#define GARENA_GLOBALS      64

/* Sizes, the header with them: every 16 bytes up to 1 KiB, and four to each
 * doubling from there up to a chunk.  A block goes back to the list of its
 * size and is never split or joined: what the game allocates while it is
 * played is a few sizes over and over. */
#define GARENA_SMALL_MAX    1024
#define GARENA_SMALL        (GARENA_SMALL_MAX / 16 + 1)
#define GARENA_BINS         (GARENA_SMALL + 4 * (GARENA_CHUNK_SHIFT - 10))

typedef struct garena_block
{
   size_t               bin;            /* of the memory behind it */
   struct garena_block *next;           /* in its list; the caller's otherwise */
} garena_block_t;

#define GARENA_HEADER       sizeof(size_t)

typedef struct
{
   garena_block_t *bins[GARENA_BINS];
   size_t          tops[GARENA_CHUNKS]; /* used of each chunk */
   int             chunk;               /* that is allocated from */
   size_t          used;
} garena_book_t;

typedef struct
{
   void  *at;
   size_t bytes;
} garena_global_t;

static garena_book_t   garena_book;
static unsigned char  *garena_chunks[GARENA_CHUNKS];
static int             garena_chunk_count;
static size_t          garena_low, garena_high;      /* of the chunks there are */
static garena_global_t garena_globals[GARENA_GLOBALS];
static int             garena_global_count;

/* An area is a chunk, or behind those a global.  It has a copy of how it was
 * in the newest image.  The older ones are the newest with some pages as they
 * were: each has those that were another way in the one after it. */
#define GARENA_AREAS        (GARENA_CHUNKS + GARENA_GLOBALS)
#define GARENA_PAGE_SHIFT   12
#define GARENA_PAGE_BYTES   ((size_t)1 << GARENA_PAGE_SHIFT)
#define GARENA_SLAB_PAGES   256

typedef struct
{
   int            area;
   int            page;
   unsigned char *was;
} garena_undo_t;

typedef struct
{
   garena_book_t  book;
   int            chunks;
   garena_undo_t *undo;
   int            undo_count, undo_room;
} garena_image_t;

static garena_image_t  garena_images[GARENA_IMAGES];  /* a ring */
static int             garena_image_first;
static int             garena_image_count;

static unsigned char  *garena_copies[GARENA_AREAS];
static size_t          garena_copy_room[GARENA_AREAS];
/* Of a chunk: the system tells which pages are written, and what it tells is
 * since the chunk and its copy were the same */
static unsigned char   garena_watched[GARENA_CHUNKS];
static unsigned char   garena_synced[GARENA_CHUNKS];

static unsigned char  *garena_slabs[1024];
static int             garena_slab_count;
static unsigned char **garena_spare;                 /* pages of them that are free */
static int             garena_spare_count, garena_spare_room;
static size_t          garena_copied;                /* by the last save or restore */

static size_t garena_bin(size_t bytes, size_t *room)
{
   size_t step, base;
   size_t bin;
   if (bytes <= GARENA_SMALL_MAX)
   {
      *room = (bytes + 15) & ~(size_t)15;
      return *room / 16;
   }
   bin  = GARENA_SMALL;
   base = GARENA_SMALL_MAX;
   while (bytes > base * 2)
   {
      base *= 2;
      bin  += 4;
   }
   step  = base / 4;
   *room = base + step;
   while (bytes > *room)
   {
      *room += step;
      bin++;
   }
   return bin;
}

static size_t garena_bin_bytes(size_t bin)
{
   size_t base;
   if (bin < GARENA_SMALL)
      return bin * 16;
   bin -= GARENA_SMALL;
   base = (size_t)GARENA_SMALL_MAX << (bin / 4);
   return base + base / 4 * (bin % 4 + 1);
}

/* A chunk starts 8 bytes short of a multiple of 16, so that what follows a
 * block's header is at one. */
#define GARENA_CHUNK_START  (16 - GARENA_HEADER)

static int garena_chunk_add(void)
{
   unsigned char *p;
   if (garena_chunk_count == GARENA_CHUNKS)
      return 0;
   p = (unsigned char *)page_watch_alloc(GARENA_CHUNK_BYTES);
   garena_watched[garena_chunk_count] = p != NULL;
   garena_synced[garena_chunk_count]  = 0;
   if (!p && !(p = (unsigned char *)memalign_alloc(GARENA_CHUNK_BYTES, GARENA_CHUNK_BYTES)))
      return 0;
   if (!garena_chunk_count || (size_t)p < garena_low)
      garena_low = (size_t)p;
   if ((size_t)p + GARENA_CHUNK_BYTES > garena_high)
      garena_high = (size_t)p + GARENA_CHUNK_BYTES;
   garena_book.tops[garena_chunk_count] = GARENA_CHUNK_START;
   garena_chunks[garena_chunk_count++]  = p;
   return 1;
}

void *garena_alloc(size_t bytes)
{
   garena_block_t *b;
   size_t room, bin;

   if (bytes > GARENA_CHUNK_BYTES / 2)
      return NULL;
   if (bytes < sizeof(void *))
      bytes = sizeof(void *);
   bin = garena_bin(bytes + GARENA_HEADER, &room);
   b   = garena_book.bins[bin];
   if (b)
      garena_book.bins[bin] = b->next;
   else
   {
      int c = garena_book.chunk;
      while (c >= garena_chunk_count || garena_book.tops[c] + room > GARENA_CHUNK_BYTES)
      {
         if (c < garena_chunk_count)
            c++;
         else if (!garena_chunk_add())
            return NULL;
      }
      garena_book.chunk    = c;
      b                    = (garena_block_t *)(garena_chunks[c] + garena_book.tops[c]);
      garena_book.tops[c] += room;
      b->bin               = bin;
   }
   garena_book.used += room;
   return &b->next;
}

int garena_owns(const void *ptr)
{
   int i;
   size_t at = (size_t)ptr;
   if (at < garena_low || at >= garena_high)
      return 0;
   at &= ~(GARENA_CHUNK_BYTES - 1);
   for (i = 0; i < garena_chunk_count; i++)
      if ((size_t)garena_chunks[i] == at)
         return 1;
   return 0;
}

void garena_free(void *ptr)
{
   garena_block_t *b = (garena_block_t *)((unsigned char *)ptr - GARENA_HEADER);
   garena_book.used -= garena_bin_bytes(b->bin);
   b->next                   = garena_book.bins[b->bin];
   garena_book.bins[b->bin]  = b;
}

size_t garena_block_bytes(const void *ptr)
{
   const garena_block_t *b = (const garena_block_t *)((const unsigned char *)ptr - GARENA_HEADER);
   return garena_bin_bytes(b->bin) - GARENA_HEADER;
}

int garena_global(void *at, size_t bytes)
{
   int i;
   for (i = 0; i < garena_global_count; i++)
      if (garena_globals[i].at == at)
         return 1;
   if (garena_global_count == GARENA_GLOBALS)
      return 0;
   garena_globals[garena_global_count].at      = at;
   garena_globals[garena_global_count++].bytes = bytes;
   garena_image_keep(0);
   return 1;
}

static garena_image_t *garena_image_at(int i)
{
   return &garena_images[(garena_image_first + i) % GARENA_IMAGES];
}

static unsigned char *garena_area(int area)
{
   return area < GARENA_CHUNKS ? garena_chunks[area]
         : (unsigned char *)garena_globals[area - GARENA_CHUNKS].at;
}

static size_t garena_area_bytes(int area)
{
   return area < GARENA_CHUNKS ? GARENA_CHUNK_BYTES
         : garena_globals[area - GARENA_CHUNKS].bytes;
}

/* the bytes there are of a page: a global ends where it does */
static size_t garena_page_bytes(int area, size_t offset)
{
   size_t left = garena_area_bytes(area) - offset;
   return left < GARENA_PAGE_BYTES ? left : GARENA_PAGE_BYTES;
}

static unsigned char *garena_page_take(void)
{
   if (!garena_spare_count)
   {
      unsigned char *slab;
      int i;
      if (garena_slab_count == (int)(sizeof(garena_slabs) / sizeof(garena_slabs[0])))
         return NULL;
      if (garena_spare_room < (garena_slab_count + 1) * GARENA_SLAB_PAGES)
      {
         int room             = garena_spare_room + 8 * GARENA_SLAB_PAGES;
         unsigned char **more = (unsigned char **)realloc(garena_spare, room * sizeof(*more));
         if (!more)
            return NULL;
         garena_spare      = more;
         garena_spare_room = room;
      }
      slab = (unsigned char *)malloc(GARENA_SLAB_PAGES * GARENA_PAGE_BYTES);
      if (!slab)
         return NULL;
      garena_slabs[garena_slab_count++] = slab;
      for (i = 0; i < GARENA_SLAB_PAGES; i++)
         garena_spare[garena_spare_count++] = slab + i * GARENA_PAGE_BYTES;
   }
   return garena_spare[--garena_spare_count];
}

static void garena_image_clear(garena_image_t *image)
{
   int i;
   for (i = 0; i < image->undo_count; i++)
      garena_spare[garena_spare_count++] = image->undo[i].was;
   image->undo_count = 0;
}

/* image gets the page as the copy has it */
static int garena_page_keep(garena_image_t *image, int area, size_t offset, size_t bytes)
{
   garena_undo_t *undo;
   if (image->undo_count == image->undo_room)
   {
      int room = image->undo_room ? image->undo_room * 2 : 1024;
      undo     = (garena_undo_t *)realloc(image->undo, room * sizeof(*undo));
      if (!undo)
         return 0;
      image->undo      = undo;
      image->undo_room = room;
   }
   undo      = &image->undo[image->undo_count];
   undo->was = garena_page_take();
   if (!undo->was)
      return 0;
   undo->area = area;
   undo->page = (int)(offset >> GARENA_PAGE_SHIFT);
   memcpy(undo->was, garena_copies[area] + offset, bytes);
   image->undo_count++;
   return 1;
}

typedef struct
{
   int             area;
   garena_image_t *before;    /* the image that has the copy's pages to keep; NULL is none */
   int             failed;
} garena_out_t;

static void garena_run_out(void *user, size_t offset, size_t bytes)
{
   garena_out_t *out = (garena_out_t *)user;
   size_t at;
   for (at = offset; out->before && at < offset + bytes; at += GARENA_PAGE_BYTES)
      if (!garena_page_keep(out->before, out->area, at, GARENA_PAGE_BYTES))
      {
         out->failed = 1;
         out->before = NULL;
      }
   memcpy(garena_copies[out->area] + offset, garena_chunks[out->area] + offset, bytes);
   garena_copied += bytes;
}

static void garena_run_back(void *user, size_t offset, size_t bytes)
{
   const int c = *(const int *)user;
   memcpy(garena_chunks[c] + offset, garena_copies[c] + offset, bytes);
   garena_copied += bytes;
}

/* without being told: what is not the same.  Up to end. */
static void garena_compare_out(garena_out_t *out, size_t end)
{
   unsigned char *now  = garena_area(out->area);
   unsigned char *copy = garena_copies[out->area];
   size_t at;
   for (at = 0; at < end; at += GARENA_PAGE_BYTES)
   {
      size_t bytes = garena_page_bytes(out->area, at);
      if (!memcmp(now + at, copy + at, bytes))
         continue;
      if (out->before && !garena_page_keep(out->before, out->area, at, bytes))
      {
         out->failed = 1;
         out->before = NULL;
      }
      memcpy(copy + at, now + at, bytes);
      garena_copied += bytes;
   }
}

static void garena_compare_back(int area, size_t end)
{
   unsigned char *now  = garena_area(area);
   unsigned char *copy = garena_copies[area];
   size_t at;
   for (at = 0; at < end; at += GARENA_PAGE_BYTES)
   {
      size_t bytes = garena_page_bytes(area, at);
      if (memcmp(now + at, copy + at, bytes))
      {
         memcpy(now + at, copy + at, bytes);
         garena_copied += bytes;
      }
   }
}

static void garena_written_reset(int c)
{
   garena_synced[c] = garena_watched[c]
         && page_watch_written(garena_chunks[c], GARENA_CHUNK_BYTES, NULL, NULL);
}

int garena_image_save(void)
{
   garena_image_t *image;
   garena_out_t out;
   int i;

   for (i = 0; i < GARENA_AREAS; i++)
   {
      size_t need;
      if (i < GARENA_CHUNKS ? i >= garena_chunk_count : i - GARENA_CHUNKS >= garena_global_count)
         continue;
      need = garena_area_bytes(i);
      if (garena_copy_room[i] >= need)
         continue;
      if (garena_copies[i])
         memalign_free(garena_copies[i]);
      garena_copies[i]    = (unsigned char *)memalign_alloc(64, need);
      garena_copy_room[i] = garena_copies[i] ? need : 0;
      if (!garena_copies[i])
         return 0;
      memset(garena_copies[i], 0, need);
   }
   if (garena_image_count == GARENA_IMAGES)
      garena_image_keep(GARENA_IMAGES - 1);

   garena_copied = 0;
   out.before    = garena_image_count ? garena_image_at(garena_image_count - 1) : NULL;
   out.failed    = 0;
   for (i = 0; i < garena_chunk_count; i++)
   {
      out.area = i;
      if (!garena_synced[i]
            || !page_watch_written(garena_chunks[i], GARENA_CHUNK_BYTES, garena_run_out, &out))
      {
         garena_compare_out(&out, garena_book.tops[i]);
         garena_written_reset(i);
      }
   }
   for (i = 0; i < garena_global_count; i++)
   {
      out.area = GARENA_CHUNKS + i;
      garena_compare_out(&out, garena_globals[i].bytes);
   }
   if (out.failed)
      garena_image_keep(0);   /* they can not be gone back to */
   image             = garena_image_at(garena_image_count++);
   image->book       = garena_book;
   image->chunks     = garena_chunk_count;
   image->undo_count = 0;
   return 1;
}

int garena_image_restore(int back)
{
   static unsigned char done[GARENA_AREAS][GARENA_CHUNK_BYTES >> GARENA_PAGE_SHIFT];
   garena_image_t *image;
   int i, k, which = garena_image_count - 1 - back;

   if (back < 0 || which < 0)
      return 0;
   image         = garena_image_at(which);
   garena_copied = 0;

   /* the copies as they were then: what the oldest has of a page is it */
   if (back)
      memset(done, 0, sizeof(done));
   for (i = which; i < garena_image_count - 1; i++)
   {
      garena_image_t *from = garena_image_at(i);
      for (k = 0; k < from->undo_count; k++)
      {
         const garena_undo_t *undo = &from->undo[k];
         size_t offset             = (size_t)undo->page << GARENA_PAGE_SHIFT;
         if (done[undo->area][undo->page])
            continue;
         done[undo->area][undo->page] = 1;
         memcpy(garena_copies[undo->area] + offset, undo->was,
               garena_page_bytes(undo->area, offset));
         if (undo->area < GARENA_CHUNKS)
            memcpy(garena_chunks[undo->area] + offset, undo->was, GARENA_PAGE_BYTES);
         garena_copied += GARENA_PAGE_BYTES;
      }
      garena_image_clear(from);
   }
   /* and everything as the copies are.  What was put back is written, too. */
   for (i = 0; i < image->chunks; i++)
   {
      if (!garena_synced[i]
            || !page_watch_written(garena_chunks[i], GARENA_CHUNK_BYTES, garena_run_back, &i))
         garena_compare_back(i, image->book.tops[i]);
      garena_written_reset(i);
   }
   for (i = 0; i < garena_global_count; i++)
      garena_compare_back(GARENA_CHUNKS + i, garena_globals[i].bytes);

   garena_book = image->book;
   /* a chunk from after the image has nothing in it that is known there */
   for (i = image->chunks; i < garena_chunk_count; i++)
   {
      garena_book.tops[i] = GARENA_CHUNK_START;
      garena_synced[i]    = 0;
   }
   garena_image_count = which + 1;
   return 1;
}

void garena_image_keep(int newest)
{
   while (garena_image_count > newest)
   {
      garena_image_clear(garena_image_at(0));
      garena_image_first = (garena_image_first + 1) % GARENA_IMAGES;
      garena_image_count--;
   }
}

int garena_image_kept(void)
{
   return garena_image_count;
}

void garena_shutdown(void)
{
   int i;
   for (i = 0; i < garena_chunk_count; i++)
   {
      if (garena_watched[i])
         page_watch_free(garena_chunks[i], GARENA_CHUNK_BYTES);
      else
         memalign_free(garena_chunks[i]);
   }
   for (i = 0; i < GARENA_AREAS; i++)
   {
      if (garena_copies[i])
         memalign_free(garena_copies[i]);
      garena_copies[i]    = NULL;
      garena_copy_room[i] = 0;
   }
   for (i = 0; i < GARENA_IMAGES; i++)
      free(garena_images[i].undo);
   memset(garena_images, 0, sizeof(garena_images));
   garena_image_first = garena_image_count = 0;
   for (i = 0; i < garena_slab_count; i++)
      free(garena_slabs[i]);
   free(garena_spare);
   garena_spare       = NULL;
   garena_slab_count  = garena_spare_count = garena_spare_room = 0;
   garena_chunk_count  = 0;
   garena_global_count = 0;
   garena_low          = garena_high = 0;
   memset(&garena_book, 0, sizeof(garena_book));
}

void garena_stats(size_t *used, size_t *copied)
{
   *used  = garena_book.used;
   *copied = garena_copied;
}
