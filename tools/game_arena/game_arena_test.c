/* game_arena_test: the game's memory (neo/idlib/game_arena.c), copied away
 * and put back where it was, over and over while blocks are taken, written
 * to and given back; and the pages it is told were written (page_watch.c)
 * against the ones that were.  Exits 1 when either is wrong.
 *
 * Where the system has no way to tell, the arena copies all of it, and that
 * is what is tested then. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "game_arena.h"
#include "page_watch.h"

#define WATCH_BYTES ((size_t)4 << 20)
#define WATCH_PAGE  4096
#define WATCH_PAGES (WATCH_BYTES / WATCH_PAGE)
#define BLOCKS      4000
#define ROUNDS      400

static unsigned long seed = 1;

static unsigned draw(unsigned below)
{
   seed = (seed * 1103515245ul + 12345ul) & 0x7ffffffful;
   return (unsigned)(seed >> 8) % below;
}

static unsigned char written[WATCH_PAGES], told[WATCH_PAGES];

static void tell(void *user, size_t offset, size_t bytes)
{
   (void)user;
   for (; bytes >= WATCH_PAGE; offset += WATCH_PAGE, bytes -= WATCH_PAGE)
      told[offset / WATCH_PAGE] = 1;
}

static int test_watch(void)
{
   unsigned char *at = (unsigned char *)page_watch_alloc(WATCH_BYTES);
   int r, missed = 0;
   size_t i;

   if (!at)
   {
      printf("page_watch: not on this system\n");
      return 0;
   }
   for (r = 0; r < 1000; r++)
   {
      unsigned n = draw(r % 7 ? 40 : 1500);
      memset(written, 0, sizeof(written));
      memset(told, 0, sizeof(told));
      while (n--)
      {
         size_t o = ((size_t)draw(1u << 20) * 5) % WATCH_BYTES;
         at[o]    = (unsigned char)r;
         written[o / WATCH_PAGE] = 1;
      }
      if (!page_watch_written(at, WATCH_BYTES, tell, NULL))
         missed++;
      for (i = 0; i < WATCH_PAGES; i++)
         missed += written[i] && !told[i];
   }
   page_watch_free(at, WATCH_BYTES);
   printf("page_watch: %d pages missed\n", missed);
   return missed != 0;
}

typedef struct
{
   unsigned char *at;
   unsigned       bytes;
   unsigned char  with;
} block_t;

static block_t blocks[BLOCKS], kept[BLOCKS];

static void play(int steps)
{
   while (steps--)
   {
      block_t *b = &blocks[draw(BLOCKS)];
      if (b->at && draw(3))
         memset(b->at, b->with = (unsigned char)draw(256), b->bytes);
      else if (b->at)
      {
         garena_free(b->at);
         b->at = NULL;
      }
      else
      {
         b->bytes = draw(50) ? 1 + draw(3000) : 1 + draw(200000);
         b->at    = (unsigned char *)garena_alloc(b->bytes);
         if (b->at)
            memset(b->at, b->with = (unsigned char)draw(256), b->bytes);
      }
   }
}

static int look(void)
{
   int i, bad = 0;
   for (i = 0; i < BLOCKS; i++)
   {
      const block_t *b = &blocks[i];
      unsigned k;
      if (b->at && (!garena_owns(b->at) || garena_block_bytes(b->at) < b->bytes))
         bad++;
      for (k = 0; b->at && k < b->bytes; k++)
         if (b->at[k] != b->with)
         {
            bad++;
            break;
         }
   }
   return bad;
}

static int test_arena(void)
{
   int r, bad = 0;
   size_t used, copied;

   garena_global(blocks, sizeof(blocks));
   play(20000);
   for (r = 0; r < ROUNDS; r++)
   {
      play((int)draw(200));
      memcpy(kept, blocks, sizeof(kept));
      if (!garena_image_save() || !garena_image_kept())
         return 1;
      play((int)draw(r % 20 ? 200 : 20000));
      if (r % 10 == 3)
         garena_image_drop();
      else
      {
         bad += !garena_image_restore();
         garena_image_drop();
         bad += memcmp(kept, blocks, sizeof(kept)) != 0;
      }
      bad += look();
   }
   garena_stats(&used, &copied);
   printf("game_arena: %d wrong; %lu KB in use, %lu KB copied for the last\n", bad,
         (unsigned long)(used >> 10), (unsigned long)(copied >> 10));
   garena_shutdown();
   return bad != 0;
}

int main(void)
{
   int bad = test_watch();
   bad    |= test_arena();
   return bad;
}
