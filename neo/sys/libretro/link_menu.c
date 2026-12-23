/* link_menu: see link_menu.h. */
#include <string.h>

#include "link_menu.h"
#include "link_port.h"

/* A change to any message below takes a new number: two builds that disagree
 * see no console at the other end. */
#define B3MENU_WIRE        1
#define B3MENU_SPEAK_EVERY 30

enum b3menu_message
{
   B3MENU_MSG_STATUS = 1,
   B3MENU_MSG_RULES,
   B3MENU_MSG_ASK,
   B3MENU_MSG_GO,
   B3MENU_MSG_LEAVE
};

#define B3MENU_RULES_SIZE  (B3MENU_MAP_NAME + 6)

static struct
{
   struct b3menu_rules rules;
   uint32_t revision;            /* of the rules: the higher one stands */
   uint32_t game;                /* the number of the last one started */
   struct b3menu_console peer;
   struct b3menu_console said;
   unsigned generation;          /* of the cable, when peer was learnt */
   unsigned silent;              /* frames since this console last spoke */
} b3menu;

static void b3menu_put32(unsigned char *d, uint32_t v)
{
   d[0] = (unsigned char)(v & 0xff);
   d[1] = (unsigned char)((v >> 8) & 0xff);
   d[2] = (unsigned char)((v >> 16) & 0xff);
   d[3] = (unsigned char)((v >> 24) & 0xff);
}

static uint32_t b3menu_get32(const unsigned char *s)
{
   return (uint32_t)s[0] | ((uint32_t)s[1] << 8)
        | ((uint32_t)s[2] << 16) | ((uint32_t)s[3] << 24);
}

static void b3menu_put_rules(unsigned char *d, const struct b3menu_rules *r)
{
   memcpy(d, r->map, B3MENU_MAP_NAME);
   d   += B3MENU_MAP_NAME;
   d[0] = (unsigned char)r->mode;
   d[1] = (unsigned char)r->skill;
   d[2] = (unsigned char)(r->frag_limit & 0xff);
   d[3] = (unsigned char)(r->frag_limit >> 8);
   d[4] = (unsigned char)(r->time_limit & 0xff);
   d[5] = (unsigned char)(r->time_limit >> 8);
}

static bool b3menu_get_rules_from(const unsigned char *s, struct b3menu_rules *r)
{
   memcpy(r->map, s, B3MENU_MAP_NAME);
   r->map[B3MENU_MAP_NAME - 1] = '\0';
   s            += B3MENU_MAP_NAME;
   r->mode       = s[0];
   r->skill      = s[1];
   r->frag_limit = (unsigned)s[2] | ((unsigned)s[3] << 8);
   r->time_limit = (unsigned)s[4] | ((unsigned)s[5] << 8);
   return r->mode < B3MENU_MODES && r->skill < 4;
}

/* RULES, and GO with the game's number behind it */
static void b3menu_send_rules(unsigned char kind)
{
   unsigned char m[1 + 4 + B3MENU_RULES_SIZE + 4];
   m[0] = kind;
   b3menu_put32(m + 1, b3menu.revision);
   b3menu_put_rules(m + 5, &b3menu.rules);
   b3menu_put32(m + 5 + B3MENU_RULES_SIZE, b3menu.game);
   b3link_send(B3LINK_CHANNEL_CONTROL, m, sizeof(m));
}

void b3menu_reset(void)
{
   memset(&b3menu, 0, sizeof(b3menu));
}

void b3menu_speak(const struct b3menu_console *self)
{
   unsigned char m[8];

   if (b3link_get_state() != B3LINK_CONNECTED)
   {
      memset(&b3menu.peer, 0, sizeof(b3menu.peer));
      return;
   }
   if (b3menu.generation != b3link_generation())
   {
      memset(&b3menu.peer, 0, sizeof(b3menu.peer));
      b3menu.generation = b3link_generation();
      b3menu.silent     = B3MENU_SPEAK_EVERY;
      b3menu_send_rules(B3MENU_MSG_RULES);
   }
   if (     ++b3menu.silent <= B3MENU_SPEAK_EVERY
         && self->on_page       == b3menu.said.on_page
         && self->playing       == b3menu.said.playing
         && self->tick_rate     == b3menu.said.tick_rate
         && self->data_checksum == b3menu.said.data_checksum)
      return;
   m[0] = B3MENU_MSG_STATUS;
   m[1] = B3MENU_WIRE;
   m[2] = (unsigned char)((self->on_page ? 1 : 0) | (self->playing ? 2 : 0));
   m[3] = (unsigned char)(self->tick_rate > 255 ? 255 : self->tick_rate);
   b3menu_put32(m + 4, self->data_checksum);
   if (b3link_send(B3LINK_CHANNEL_CONTROL, m, sizeof(m)))
   {
      b3menu.said   = *self;
      b3menu.silent = 0;
   }
}

enum b3menu_event b3menu_listen(void)
{
   unsigned char m[128];
   int len;

   while ((len = b3link_recv(B3LINK_CHANNEL_CONTROL, m, sizeof(m))) >= 0)
   {
      if (len < 1)
         continue;
      if (m[0] == B3MENU_MSG_STATUS)
      {
         if (len != 8 || m[1] != B3MENU_WIRE)
            continue;
         b3menu.peer.here          = true;
         b3menu.peer.on_page       = (m[2] & 1) != 0;
         b3menu.peer.playing       = (m[2] & 2) != 0;
         b3menu.peer.tick_rate     = m[3];
         b3menu.peer.data_checksum = b3menu_get32(m + 4);
         continue;
      }
      if (m[0] == B3MENU_MSG_RULES || m[0] == B3MENU_MSG_GO)
      {
         struct b3menu_rules rules;
         uint32_t revision;
         if (len != 1 + 4 + B3MENU_RULES_SIZE + 4)
            continue;
         memset(&rules, 0, sizeof(rules));
         revision = b3menu_get32(m + 1);
         if (!b3menu_get_rules_from(m + 5, &rules))
            continue;
         if (m[0] == B3MENU_MSG_GO)
         {
            b3menu.rules    = rules;
            b3menu.revision = revision;
            b3menu.game     = b3menu_get32(m + 5 + B3MENU_RULES_SIZE);
            return B3MENU_GO;
         }
         /* two changes that crossed on the wire: end 0's stands */
         if (     revision > b3menu.revision
               || (revision == b3menu.revision && b3link_index() == 1))
         {
            b3menu.rules    = rules;
            b3menu.revision = revision;
            return B3MENU_RULES;
         }
         continue;
      }
      if (m[0] == B3MENU_MSG_ASK)
         return B3MENU_START_ASKED;
      if (m[0] == B3MENU_MSG_LEAVE)
         return B3MENU_LEFT;
   }
   return B3MENU_NOTHING;
}

const struct b3menu_rules *b3menu_get_rules(void)
{
   return &b3menu.rules;
}

void b3menu_set_rules(const struct b3menu_rules *rules)
{
   size_t len = strlen(rules->map);
   b3menu.rules = *rules;
   if (len >= B3MENU_MAP_NAME)
      len = B3MENU_MAP_NAME - 1;
   memset(b3menu.rules.map + len, 0, B3MENU_MAP_NAME - len);
   b3menu.revision++;
   b3menu_send_rules(B3MENU_MSG_RULES);
}

const struct b3menu_console *b3menu_peer(void)
{
   return &b3menu.peer;
}

void b3menu_ask_start(void)
{
   unsigned char m = B3MENU_MSG_ASK;
   b3link_send(B3LINK_CHANNEL_CONTROL, &m, 1);
}

void b3menu_go(uint32_t game)
{
   b3menu.game = game;
   b3menu_send_rules(B3MENU_MSG_GO);
}

uint32_t b3menu_game(void)
{
   return b3menu.game;
}

void b3menu_leave(void)
{
   unsigned char m = B3MENU_MSG_LEAVE;
   b3link_send(B3LINK_CHANNEL_CONTROL, &m, 1);
}
