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

/* Of each chunk: whether its written pages are known, its copy, and whether
 * the two were the same when those were asked for last.  Then they are all
 * there is to copy, either way. */
static unsigned char   garena_watched[GARENA_CHUNKS];
static unsigned char   garena_synced[GARENA_CHUNKS];
static unsigned char  *garena_copies[GARENA_CHUNKS];
static unsigned char  *garena_image;                 /* of the globals */
static size_t          garena_image_room;
static int             garena_image_valid;
static size_t          garena_copied;                /* by the last save or restore */
static garena_book_t   garena_image_book;
static int             garena_image_chunks;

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
   garena_image_valid = 0;
   return 1;
}

static void garena_run_out(void *user, size_t offset, size_t bytes)
{
   const int c = *(const int *)user;
   memcpy(garena_copies[c] + offset, garena_chunks[c] + offset, bytes);
   garena_copied += bytes;
}

static void garena_run_back(void *user, size_t offset, size_t bytes)
{
   const int c = *(const int *)user;
   memcpy(garena_chunks[c] + offset, garena_copies[c] + offset, bytes);
   garena_copied += bytes;
}

/* top is how much there is when all of it goes */
static void garena_sync(int c, int back, size_t top)
{
   if (     garena_watched[c] && garena_synced[c]
         && page_watch_written(garena_chunks[c], GARENA_CHUNK_BYTES, back ? garena_run_back : garena_run_out, &c))
   {
      /* what was put back is written, too */
      if (back && !page_watch_written(garena_chunks[c], GARENA_CHUNK_BYTES, NULL, NULL))
         garena_synced[c] = 0;
      return;
   }
   if (back)
      memcpy(garena_chunks[c], garena_copies[c], top);
   else
      memcpy(garena_copies[c], garena_chunks[c], top);
   garena_copied   += top;
   garena_synced[c] = garena_watched[c]
         && page_watch_written(garena_chunks[c], GARENA_CHUNK_BYTES, NULL, NULL);
}

int garena_image_save(void)
{
   size_t need = 0;
   unsigned char *to;
   int i;

   garena_image_valid = 0;
   garena_copied      = 0;
   for (i = 0; i < garena_global_count; i++)
      need += garena_globals[i].bytes;
   if (need > garena_image_room)
   {
      free(garena_image);
      garena_image      = (unsigned char *)malloc(need);
      garena_image_room = garena_image ? need : 0;
      if (!garena_image)
         return 0;
   }
   for (i = 0; i < garena_chunk_count; i++)
      if (!garena_copies[i]
            && !(garena_copies[i] = (unsigned char *)memalign_alloc(64, GARENA_CHUNK_BYTES)))
         return 0;
   for (i = 0; i < garena_chunk_count; i++)
      garena_sync(i, 0, garena_book.tops[i]);
   to = garena_image;
   for (i = 0; i < garena_global_count; i++)
   {
      memcpy(to, garena_globals[i].at, garena_globals[i].bytes);
      to += garena_globals[i].bytes;
   }
   garena_copied      += need;
   garena_image_book   = garena_book;
   garena_image_chunks = garena_chunk_count;
   garena_image_valid  = 1;
   return 1;
}

int garena_image_restore(void)
{
   const unsigned char *from = garena_image;
   int i;

   if (!garena_image_valid)
      return 0;
   garena_copied = 0;
   for (i = 0; i < garena_image_chunks; i++)
      garena_sync(i, 1, garena_image_book.tops[i]);
   for (i = 0; i < garena_global_count; i++)
   {
      memcpy(garena_globals[i].at, from, garena_globals[i].bytes);
      from += garena_globals[i].bytes;
      garena_copied += garena_globals[i].bytes;
   }
   garena_book = garena_image_book;
   /* a chunk from after the image has nothing in it that is known there */
   for (i = garena_image_chunks; i < garena_chunk_count; i++)
      garena_book.tops[i] = GARENA_CHUNK_START;
   return 1;
}

void garena_image_drop(void)
{
   garena_image_valid = 0;
}

int garena_image_kept(void)
{
   return garena_image_valid;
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
   for (i = 0; i < GARENA_CHUNKS; i++)
   {
      if (garena_copies[i])
         memalign_free(garena_copies[i]);
      garena_copies[i] = NULL;
   }
   free(garena_image);
   garena_image        = NULL;
   garena_image_room   = 0;
   garena_image_valid  = 0;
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
