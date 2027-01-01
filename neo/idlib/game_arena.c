/* game_arena: see the header. */
#include "game_arena.h"
#include "page_watch.h"

#include <stdint.h>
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
 * in the newest image.  The older ones are the newest with some words as they
 * were: each has those that were others in the one after it, in a ring that
 * all of them share.  That is some 100 KiB for a frame, in a thousand pages. */
#define GARENA_AREAS        (GARENA_CHUNKS + GARENA_GLOBALS)
#define GARENA_PAGE_SHIFT   12
#define GARENA_PAGE_BYTES   ((size_t)1 << GARENA_PAGE_SHIFT)
#define GARENA_PAGE_WORDS   (GARENA_PAGE_BYTES / 4)

typedef struct
{
   garena_book_t book;
   int           chunks;
   size_t        undo_at;               /* in the ring */
   size_t        undo_bytes;            /* with what was left out at its end */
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

/* The ring of what was.  One for a page: area, page, the number of its runs
 * and how many words they are, then first word and count of each, then the
 * words.  There is a word between two runs, so the longest is this, and one
 * starts where that fits before the end, else at the front.
 * It grows as it is needed: for a few images to whatever they take, for many
 * of them up to a size, and then the oldest goes. */
#define GARENA_UNDO_LONGEST  (8 + 4 * (GARENA_PAGE_WORDS + 1))
#define GARENA_RING_FIRST    ((size_t)16 << 20)
#define GARENA_RING_MANY     ((size_t)128 << 20)
#define GARENA_RING_FEW      ((size_t)512 << 20)
#define GARENA_FEW           16
typedef struct
{
   unsigned short area, page, runs, words;
} garena_undo_t;

static unsigned char  *garena_ring;
static size_t          garena_ring_room, garena_ring_head, garena_ring_used;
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

static size_t garena_ring_place(size_t at, size_t room)
{
   return room - at < GARENA_UNDO_LONGEST ? 0 : at;
}

static size_t garena_undo_bytes(const unsigned char *at)
{
   garena_undo_t undo;
   memcpy(&undo, at, sizeof(undo));
   return sizeof(undo) + 4 * ((size_t)undo.runs + undo.words);
}

static int garena_ring_grow(size_t room)
{
   size_t head         = 0;
   size_t used         = 0;
   unsigned char *ring = (unsigned char *)malloc(room);
   int i;
   if (!ring)
      return 0;
   for (i = 0; i < garena_image_count; i++)
   {
      garena_image_t *image = garena_image_at(i);
      size_t at             = image->undo_at;
      size_t left           = image->undo_bytes;
      size_t start          = used;
      image->undo_at        = head;
      while (left)
      {
         size_t from  = garena_ring_place(at, garena_ring_room);
         size_t to    = garena_ring_place(head, room);
         size_t bytes = garena_undo_bytes(garena_ring + from);
         left        -= (from == at ? 0 : garena_ring_room - at) + bytes;
         used        += (to == head ? 0 : room - head) + bytes;
         memcpy(ring + to, garena_ring + from, bytes);
         at           = from + bytes;
         head         = to + bytes;
      }
      image->undo_bytes = used - start;
   }
   free(garena_ring);
   garena_ring      = ring;
   garena_ring_room = room;
   garena_ring_head = head;
   garena_ring_used = used;
   return 1;
}

/* where the next goes, with room for the longest; NULL is none */
static unsigned char *garena_ring_take(garena_image_t *image)
{
   for (;;)
   {
      size_t to   = garena_ring_room ? garena_ring_place(garena_ring_head, garena_ring_room) : 0;
      size_t skip = to == garena_ring_head ? 0 : garena_ring_room - garena_ring_head;
      size_t most = garena_image_count > GARENA_FEW ? GARENA_RING_MANY : GARENA_RING_FEW;
      size_t room = garena_ring_room ? garena_ring_room * 2 : GARENA_RING_FIRST;
      if (garena_ring_room && garena_ring_room - garena_ring_used >= skip + GARENA_UNDO_LONGEST)
      {
         image->undo_bytes += skip;
         garena_ring_used  += skip;
         garena_ring_head   = to;
         return garena_ring + to;
      }
      if (room <= most && garena_ring_grow(room))
         continue;
      if (garena_image_count < 2)
         return NULL;
      garena_image_keep(garena_image_count - 1);
   }
}

/* A page that is, or may be, another way in the copy: that becomes as it is
 * now, and the image, NULL is none, gets what it was. */
static int garena_page_out(garena_image_t *image, int area, size_t offset, size_t bytes)
{
   static uint32_t tail_now[GARENA_PAGE_WORDS], tail_copy[GARENA_PAGE_WORDS];
   static uint32_t was[GARENA_PAGE_WORDS];
   unsigned short run[GARENA_PAGE_WORDS + 1][2];
   const unsigned char *from = garena_area(area) + offset;
   unsigned char *to         = garena_copies[area] + offset;
   const uint32_t *now       = (const uint32_t *)from;
   uint32_t *copy            = (uint32_t *)to;
   size_t words              = (bytes + 3) / 4;
   size_t at                 = 0;
   garena_undo_t undo;

   undo.runs = undo.words = 0;
   if (!image)
   {
      memcpy(to, from, bytes);
      garena_copied += bytes;
      return 1;
   }
   if ((bytes | (size_t)from) & 3)
   {
      tail_now[words - 1] = tail_copy[words - 1] = 0;
      memcpy(tail_now, from, bytes);
      memcpy(tail_copy, to, bytes);
      now  = tail_now;
      copy = tail_copy;
   }
   for (;;)
   {
      size_t first;
      while (at + 8 <= words && !memcmp(now + at, copy + at, 32))
         at += 8;
      while (at < words && now[at] == copy[at])
         at++;
      if (at == words)
         break;
      for (first = at; at < words && now[at] != copy[at]; at++)
      {
         was[undo.words++] = copy[at];
         copy[at]          = now[at];
      }
      run[undo.runs][0]   = (unsigned short)first;
      run[undo.runs++][1] = (unsigned short)(at - first);
   }
   if (!undo.runs)
      return 1;
   if (copy == tail_copy)
      memcpy(to, tail_copy, bytes);
   garena_copied += 4 * (size_t)undo.words;

   {
      unsigned char *out = garena_ring_take(image);
      size_t size        = sizeof(undo) + 4 * ((size_t)undo.runs + undo.words);
      if (!out)
         return 0;
      undo.area = (unsigned short)area;
      undo.page = (unsigned short)(offset >> GARENA_PAGE_SHIFT);
      memcpy(out, &undo, sizeof(undo));
      memcpy(out + sizeof(undo), run, 4 * (size_t)undo.runs);
      memcpy(out + sizeof(undo) + 4 * (size_t)undo.runs, was, 4 * (size_t)undo.words);
      image->undo_bytes += size;
      garena_ring_used  += size;
      garena_ring_head  += size;
   }
   return 1;
}

/* the copies as they were in the image, from how they were in the one after
 * it; which pages that is goes to changed */
static void garena_image_undo(const garena_image_t *image,
      unsigned char changed[GARENA_AREAS][GARENA_CHUNK_BYTES >> GARENA_PAGE_SHIFT])
{
   size_t at   = image->undo_at;
   size_t left = image->undo_bytes;
   while (left)
   {
      size_t from = garena_ring_place(at, garena_ring_room);
      const unsigned char *run, *words;
      unsigned char *copy;
      size_t offset, room;
      garena_undo_t undo;
      int i;

      memcpy(&undo, garena_ring + from, sizeof(undo));
      run    = garena_ring + from + sizeof(undo);
      words  = run + 4 * (size_t)undo.runs;
      offset = (size_t)undo.page << GARENA_PAGE_SHIFT;
      copy   = garena_copies[undo.area] + offset;
      room   = garena_page_bytes(undo.area, offset);
      for (i = 0; i < undo.runs; i++, run += 4)
      {
         unsigned short part[2];
         size_t bytes;
         memcpy(part, run, 4);
         bytes = 4 * (size_t)part[1];
         if (4 * (size_t)part[0] + bytes > room)
            memcpy(copy + 4 * (size_t)part[0], words, room - 4 * (size_t)part[0]);
         else
            memcpy(copy + 4 * (size_t)part[0], words, bytes);
         words += bytes;
      }
      changed[undo.area][undo.page] = 1;
      left -= (from == at ? 0 : garena_ring_room - at) + (size_t)(words - garena_ring) - from;
      at    = (size_t)(words - garena_ring);
   }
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
   for (at = offset; at < offset + bytes; at += GARENA_PAGE_BYTES)
      if (!garena_page_out(out->before, out->area, at, GARENA_PAGE_BYTES))
      {
         out->failed = 1;
         out->before = NULL;
      }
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
      if (!garena_page_out(out->before, out->area, at, bytes))
      {
         out->failed = 1;
         out->before = NULL;
      }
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
   if (out.before)
   {
      out.before->undo_at    = garena_ring_head;
      out.before->undo_bytes = 0;
   }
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
   image->undo_at    = garena_ring_head;
   image->undo_bytes = 0;
   return 1;
}

int garena_image_restore(int back)
{
   static unsigned char changed[GARENA_AREAS][GARENA_CHUNK_BYTES >> GARENA_PAGE_SHIFT];
   garena_image_t *image;
   int i, k, which = garena_image_count - 1 - back;

   if (back < 0 || which < 0)
      return 0;
   image         = garena_image_at(which);
   garena_copied = 0;

   if (back)
   {
      memset(changed, 0, sizeof(changed));
      for (i = garena_image_count - 2; i >= which; i--)
      {
         garena_image_undo(garena_image_at(i), changed);
         garena_ring_used -= garena_image_at(i)->undo_bytes;
      }
      garena_ring_head  = image->undo_at;
      image->undo_bytes = 0;
      for (i = 0; i < garena_chunk_count; i++)
         for (k = 0; k < (int)(GARENA_CHUNK_BYTES >> GARENA_PAGE_SHIFT); k++)
            if (changed[i][k])
            {
               const size_t offset = (size_t)k << GARENA_PAGE_SHIFT;
               memcpy(garena_chunks[i] + offset, garena_copies[i] + offset, GARENA_PAGE_BYTES);
               garena_copied += GARENA_PAGE_BYTES;
            }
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
      garena_ring_used  -= garena_image_at(0)->undo_bytes;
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
   memset(garena_images, 0, sizeof(garena_images));
   garena_image_first = garena_image_count = 0;
   free(garena_ring);
   garena_ring        = NULL;
   garena_ring_room   = garena_ring_head = garena_ring_used = 0;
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
