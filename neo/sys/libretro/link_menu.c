/* link_menu: see link_menu.h. */
#include <string.h>

#include "link_menu.h"
#include "link_port.h"

/* A change to any message below takes a new number: two builds that disagree
 * see no console at the other end. */
#define B3MENU_WIRE        6
#define B3MENU_SPEAK_EVERY 30

enum b3menu_message
{
   B3MENU_MSG_STATUS = 1,
   B3MENU_MSG_RULES,
   B3MENU_MSG_ASK,
   B3MENU_MSG_GO,
   B3MENU_MSG_LEAVE,
   B3MENU_MSG_JOIN
};

#define B3MENU_RULES_SIZE  (B3MENU_MAP_NAME + 7)
/* kind, revision, who made it, the rules, the game's number, who is in it */
#define B3MENU_MSG_RULES_SIZE (1 + 4 + 1 + B3MENU_RULES_SIZE + 4 + 1)
/* kind, the end it is for, the rules, the game's number, its epoch, how many
 * play, their ends */
#define B3MENU_MSG_ASK_SIZE (1 + B3MENU_MAP_NAME)
#define B3MENU_MSG_JOIN_SIZE (1 + 1 + B3MENU_RULES_SIZE + 4 + 1 + 1 + 4)

static struct
{
   struct b3menu_rules rules;
   uint32_t revision;            /* of the rules: the higher one stands */
   unsigned revised_by;          /* of two alike, the lower end's */
   uint32_t game;                /* the number of the last one started */
   unsigned players;             /* and who is in it */
   char     ready_level[B3MENU_MAP_NAME];
   struct b3menu_console peers[B3LINK_ENDS];
   struct b3menu_console said;
   struct b3menu_game_on joined;
   unsigned generations[B3LINK_ENDS]; /* of the ends, when peers was learnt */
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
   d[6] = (unsigned char)r->resume;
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
   r->resume     = s[6];
   return r->mode < B3MENU_MODES && r->skill < 4 && r->resume <= B3LINK_ENDS;
}

static void b3menu_send_rules(unsigned char kind)
{
   unsigned char m[B3MENU_MSG_RULES_SIZE];
   m[0] = kind;
   b3menu_put32(m + 1, b3menu.revision);
   m[5] = (unsigned char)b3menu.revised_by;
   b3menu_put_rules(m + 6, &b3menu.rules);
   b3menu_put32(m + 6 + B3MENU_RULES_SIZE, b3menu.game);
   m[10 + B3MENU_RULES_SIZE] = (unsigned char)b3menu.players;
   b3link_send(B3LINK_CHANNEL_CONTROL, m, sizeof(m));
}

void b3menu_reset(void)
{
   memset(&b3menu, 0, sizeof(b3menu));
}

void b3menu_speak(const struct b3menu_console *self)
{
   unsigned char m[8];
   unsigned i;
   bool came = false;

   for (i = 0; i < B3LINK_ENDS; i++)
   {
      if (b3menu.generations[i] != b3link_generation(i))
      {
         b3menu.generations[i] = b3link_generation(i);
         came                  = true;
         /* who comes to others takes what they have chosen */
         if (i && i == b3link_index())
            b3menu.revision    = 0;
         if (i == b3link_index())
            b3menu.revised_by  = i;
      }
      else if (b3link_ends() & (1u << i))
         continue;
      memset(&b3menu.peers[i], 0, sizeof(b3menu.peers[i]));
   }
   if (b3link_get_state() != B3LINK_CONNECTED)
      return;
   if (came)
   {
      b3menu.silent = B3MENU_SPEAK_EVERY;
      b3menu_send_rules(B3MENU_MSG_RULES);
   }
   if (     ++b3menu.silent <= B3MENU_SPEAK_EVERY
         && self->on_page       == b3menu.said.on_page
         && self->playing       == b3menu.said.playing
         && self->open          == b3menu.said.open
         && self->tick_rate     == b3menu.said.tick_rate
         && self->data_checksum == b3menu.said.data_checksum)
      return;
   m[0] = B3MENU_MSG_STATUS;
   m[1] = B3MENU_WIRE;
   m[2] = (unsigned char)((self->on_page ? 1 : 0) | (self->playing ? 2 : 0)
         | (self->open ? 4 : 0));
   m[3] = (unsigned char)(self->tick_rate > 255 ? 255 : self->tick_rate);
   b3menu_put32(m + 4, self->data_checksum);
   if (b3link_send(B3LINK_CHANNEL_CONTROL, m, sizeof(m)))
   {
      b3menu.said   = *self;
      b3menu.silent = 0;
   }
}

enum b3menu_event b3menu_listen(unsigned *from)
{
   unsigned char m[128];
   int len;

   while ((len = b3link_recv(B3LINK_CHANNEL_CONTROL, from, m,
               sizeof(m))) >= 0)
   {
      if (len < 1)
         continue;
      if (m[0] == B3MENU_MSG_STATUS)
      {
         struct b3menu_console *peer = &b3menu.peers[*from];
         if (len != 8 || m[1] != B3MENU_WIRE)
            continue;
         peer->here          = true;
         peer->on_page       = (m[2] & 1) != 0;
         peer->playing       = (m[2] & 2) != 0;
         peer->open          = (m[2] & 4) != 0;
         peer->tick_rate     = m[3];
         peer->data_checksum = b3menu_get32(m + 4);
         continue;
      }
      if (m[0] == B3MENU_MSG_RULES || m[0] == B3MENU_MSG_GO)
      {
         struct b3menu_rules rules;
         uint32_t revision;
         if (len != B3MENU_MSG_RULES_SIZE)
            continue;
         memset(&rules, 0, sizeof(rules));
         revision = b3menu_get32(m + 1);
         if (!b3menu_get_rules_from(m + 6, &rules))
            continue;
         if (m[0] == B3MENU_MSG_GO)
         {
            if (*from)
               continue;
            b3menu.rules      = rules;
            b3menu.revision   = revision;
            b3menu.revised_by = m[5];
            b3menu.game       = b3menu_get32(m + 6 + B3MENU_RULES_SIZE);
            b3menu.players    = m[10 + B3MENU_RULES_SIZE];
            return B3MENU_GO;
         }
         /* of changes that crossed on the wire the lowest end's stands */
         if (     revision > b3menu.revision
               || (revision == b3menu.revision && m[5] < b3menu.revised_by))
         {
            b3menu.rules      = rules;
            b3menu.revision   = revision;
            b3menu.revised_by = m[5];
            return B3MENU_RULES;
         }
         continue;
      }
      if (m[0] == B3MENU_MSG_JOIN)
      {
         struct b3menu_game_on on;
         const unsigned char *s = m + 2 + B3MENU_RULES_SIZE;
         unsigned i;
         if (len != B3MENU_MSG_JOIN_SIZE || *from || m[1] != b3link_index())
            continue;
         memset(&on, 0, sizeof(on));
         if (!b3menu_get_rules_from(m + 2, &on.rules) || s[5] > 4)
            continue;
         on.game    = b3menu_get32(s);
         on.epoch   = s[4];
         on.players = s[5];
         for (i = 0; i < 4; i++)
            on.ends[i] = s[6 + i];
         b3menu.joined = on;
         b3menu.game   = on.game;
         return B3MENU_JOIN;
      }
      if (m[0] == B3MENU_MSG_ASK)
      {
         if (len != B3MENU_MSG_ASK_SIZE || !m[1])
            return B3MENU_START_ASKED;
         memcpy(b3menu.ready_level, m + 1, B3MENU_MAP_NAME);
         b3menu.ready_level[B3MENU_MAP_NAME - 1] = '\0';
         return B3MENU_READY_ASKED;
      }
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
   b3menu.revised_by = b3link_index();
   b3menu_send_rules(B3MENU_MSG_RULES);
}

const struct b3menu_console *b3menu_peer(unsigned end)
{
   return &b3menu.peers[end];
}

void b3menu_ask_start(const char *level)
{
   unsigned char m[B3MENU_MSG_ASK_SIZE];
   memset(m, 0, sizeof(m));
   m[0] = B3MENU_MSG_ASK;
   if (level)
      strncpy((char *)m + 1, level, B3MENU_MAP_NAME - 1);
   b3link_send(B3LINK_CHANNEL_CONTROL, m, sizeof(m));
}

const char *b3menu_ready_level(void)
{
   return b3menu.ready_level;
}

void b3menu_go(uint32_t game, unsigned players)
{
   b3menu.game    = game;
   b3menu.players = players;
   b3menu_send_rules(B3MENU_MSG_GO);
}

unsigned b3menu_players(void)
{
   return b3menu.players;
}

uint32_t b3menu_game(void)
{
   return b3menu.game;
}

void b3menu_let_in(unsigned end, const struct b3menu_game_on *on)
{
   unsigned char m[B3MENU_MSG_JOIN_SIZE];
   unsigned char *d = m + 2 + B3MENU_RULES_SIZE;
   unsigned i;
   m[0] = B3MENU_MSG_JOIN;
   m[1] = (unsigned char)end;
   b3menu_put_rules(m + 2, &on->rules);
   b3menu_put32(d, on->game);
   d[4] = (unsigned char)on->epoch;
   d[5] = (unsigned char)on->players;
   for (i = 0; i < 4; i++)
      d[6 + i] = (unsigned char)on->ends[i];
   b3link_send(B3LINK_CHANNEL_CONTROL, m, sizeof(m));
}

const struct b3menu_game_on *b3menu_joined(void)
{
   return &b3menu.joined;
}

void b3menu_leave(void)
{
   unsigned char m = B3MENU_MSG_LEAVE;
   b3link_send(B3LINK_CHANNEL_CONTROL, &m, 1);
}
