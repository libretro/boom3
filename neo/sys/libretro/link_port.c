/*
 * link_port: see link_port.h.
 *
 * On a link bus.  A port's clock runs at the frame rate times
 * B3LINK_FRAME_TICKS, so every retro_run covers B3LINK_FRAME_TICKS of it.
 * What a frame sends is stamped at that frame's end and lands at the start of
 * the peer's next: the promise is always one whole frame ahead of where the
 * port stands, and so neither console ever waits for the other longer than
 * the frame it is behind.
 *
 * On a netpacket session messages go out as the frame ends and are handed
 * over when they come; there is no shared time.  A client's go by way of the
 * host's frontend, which passes them on by itself, in order.  Who is there is
 * known to the host alone: it numbers the ends, and tells everyone with a
 * message of the port's own (B3LINK_ROSTER) whenever that changes.
 *
 * On the wire a message is one or more fragments, each a byte of header
 * (the channel, B3LINK_FIRST on the first and B3LINK_MORE on all but the last:
 * who comes in the middle of one waits for the next) and up to
 * B3LINK_FRAGMENT bytes, or B3LINK_NET_FRAGMENT on a netpacket session:
 * RetroArch up to 1.22 can have no more than 960 bytes of room for a packet
 * and its header there, and a longer one never arrives.
 */
#include <string.h>

#include "link_port.h"

#define B3LINK_FRAME_TICKS 1000
#define B3LINK_PROTOCOL    "doom3-net"
#define B3LINK_VERSION     "boom3-link-10"
#define B3LINK_FRAGMENT    4000
#define B3LINK_NET_FRAGMENT 800
#define B3LINK_MORE        0x80
#define B3LINK_FIRST       0x40
#define B3LINK_CHANNEL     0x0f
#define B3LINK_ROSTER      0x0f  /* a channel number no user has */
#define B3LINK_NOBODY      0xffff

/* Room for what one frame sends, and for what is held unread: a console in the
 * middle of loading a map reads nothing for many frames.  A saved game comes
 * from end 0 alone. */
#define B3LINK_OUT_SIZE    (128 * 1024)
#define B3LINK_STATE_SIZE  (512 * 1024)
#define B3LINK_SYNC_SIZE   (64 * 1024)
#define B3LINK_TALK_SIZE   (20 * 1024)

struct b3link_ring
{
   unsigned char *data;
   size_t size;
   size_t read, used;      /* whole messages: a 4 byte length before each */
   size_t partial;         /* bytes past used of the one still arriving */
   bool begun;             /* and its first fragment was here */
   bool broken;            /* it did not fit: skipped to its last fragment */
};

static struct
{
   struct retro_link_interface iface;
   struct retro_link_port_info info;
   const struct retro_link_port_info *infos[2];
   retro_environment_t environ_cb;
   retro_link_port_t *port;
   uint64_t tick;
   unsigned rate, next_rate;
   int index;              /* on the bus, -1 with nothing at another end */
   bool on_bus;            /* GET_LINK_INTERFACE was answered */
   bool look;              /* the membership has to be read again */

   retro_netpacket_send_t net_send;
   retro_netpacket_poll_receive_t net_poll;
   unsigned net_self;      /* the frontend's number for this console */
   unsigned net_ids[B3LINK_ENDS];       /* and for the one at each end */
   unsigned char net_comings[B3LINK_ENDS];
   int net_index;          /* -1 until the host has said */
   bool net_up;
   bool net_tell;          /* the host: the others do not know it yet */

   unsigned ends;          /* a bit for each that is there, and for self */
   unsigned generations[B3LINK_ENDS];
   unsigned char out[B3LINK_OUT_SIZE];
   size_t out_used;
} b3link;

static unsigned char b3link_state_room[B3LINK_STATE_SIZE];
static unsigned char b3link_sync_room[B3LINK_ENDS - 1][B3LINK_SYNC_SIZE];
static unsigned char b3link_talk_room[B3LINK_ENDS][B3LINK_TALK_SIZE];
static struct b3link_ring b3link_in[B3LINK_ENDS][B3LINK_CHANNELS];

/* --- what has arrived ---------------------------------------------------- */

static void b3link_ring_write(struct b3link_ring *r, size_t at,
      const unsigned char *data, size_t len)
{
   size_t pos  = (r->read + at) % r->size;
   size_t head = r->size - pos;
   if (head > len)
      head = len;
   memcpy(r->data + pos, data, head);
   memcpy(r->data, data + head, len - head);
}

static void b3link_ring_read(const struct b3link_ring *r, size_t at,
      unsigned char *data, size_t len)
{
   size_t pos  = (r->read + at) % r->size;
   size_t head = r->size - pos;
   if (head > len)
      head = len;
   memcpy(data, r->data + pos, head);
   memcpy(data + head, r->data, len - head);
}

static void b3link_ring_clear(struct b3link_ring *r)
{
   r->read    = 0;
   r->used    = 0;
   r->partial = 0;
   r->begun   = false;
   r->broken  = false;
}

static void b3link_arrived(unsigned from, const unsigned char *data, size_t len)
{
   struct b3link_ring *r;
   unsigned channel;

   if (len < 1 || from >= B3LINK_ENDS)
      return;
   channel = data[0] & B3LINK_CHANNEL;
   if (channel >= B3LINK_CHANNELS)
      return;
   r = &b3link_in[from][channel];
   if (data[0] & B3LINK_FIRST)
   {
      r->partial = 0;
      r->begun   = true;
      r->broken  = false;
   }
   if (!r->begun)
      return;
   if (     r->partial + (len - 1) > B3LINK_MAX_MESSAGE
         || r->used + 4 + r->partial + (len - 1) > r->size)
      r->broken = true;
   if (!r->broken)
   {
      b3link_ring_write(r, r->used + 4 + r->partial, data + 1, len - 1);
      r->partial += len - 1;
   }
   if (data[0] & B3LINK_MORE)
      return;
   if (!r->broken)
   {
      unsigned char size[4];
      size[0] = (unsigned char)(r->partial & 0xff);
      size[1] = (unsigned char)((r->partial >> 8) & 0xff);
      size[2] = 0;
      size[3] = 0;
      b3link_ring_write(r, r->used, size, 4);
      r->used += 4 + r->partial;
   }
   r->partial = 0;
   r->begun   = false;
   r->broken  = false;
}

static int b3link_ring_take(struct b3link_ring *r, void *data, size_t max)
{
   while (r->used)
   {
      unsigned char size[4];
      size_t len;
      bool fits;

      b3link_ring_read(r, 0, size, 4);
      len  = (size_t)size[0] | ((size_t)size[1] << 8);
      fits = len <= max;
      if (fits)
         b3link_ring_read(r, 4, (unsigned char*)data, len);
      r->read  = (r->read + 4 + len) % r->size;
      r->used -= 4 + len;
      if (fits)
         return (int)len;
   }
   return -1;
}

int b3link_recv(enum b3link_channel channel, unsigned *from, void *data,
      size_t max)
{
   unsigned i;
   for (i = 0; i < B3LINK_ENDS; i++)
   {
      int len = b3link_ring_take(&b3link_in[i][channel], data, max);
      if (len >= 0)
      {
         *from = i;
         return len;
      }
   }
   return -1;
}

void b3link_flush(enum b3link_channel channel)
{
   unsigned i;
   for (i = 0; i < B3LINK_ENDS; i++)
   {
      struct b3link_ring *r = &b3link_in[i][channel];
      /* a message half in stays: its other half is on the way */
      r->read = (r->read + r->used) % r->size;
      r->used = 0;
   }
}

/* --- the other ends ------------------------------------------------------ */

static void b3link_rooms(void)
{
   unsigned i;
   for (i = 0; i < B3LINK_ENDS; i++)
   {
      struct b3link_ring *talk = &b3link_in[i][B3LINK_CHANNEL_CONTROL];
      struct b3link_ring *sync = &b3link_in[i][B3LINK_CHANNEL_SYNC];
      talk->data = b3link_talk_room[i];
      talk->size = B3LINK_TALK_SIZE;
      sync->data = i ? b3link_sync_room[i - 1] : b3link_state_room;
      sync->size = i ? B3LINK_SYNC_SIZE : B3LINK_STATE_SIZE;
   }
}

static void b3link_end_came(unsigned end)
{
   unsigned i;
   for (i = 0; i < B3LINK_CHANNELS; i++)
      b3link_ring_clear(&b3link_in[end][i]);
   b3link.ends |= 1u << end;
   b3link.generations[end]++;
}

static void b3link_empty(void)
{
   unsigned i, k;
   for (k = 0; k < B3LINK_ENDS; k++)
      for (i = 0; i < B3LINK_CHANNELS; i++)
         b3link_ring_clear(&b3link_in[k][i]);
   b3link.out_used = 0;
   b3link.ends     = 0;
}

enum b3link_state b3link_get_state(void)
{
   if (b3link.net_up || b3link.port)
      return (b3link.ends & ~(1u << b3link_index()))
         ? B3LINK_CONNECTED : B3LINK_WAITING;
   return B3LINK_NONE;
}

unsigned b3link_index(void)
{
   int index = b3link.net_up ? b3link.net_index : b3link.index;
   return index > 0 ? (unsigned)index : 0;
}

unsigned b3link_ends(void)
{
   return b3link.ends;
}

unsigned b3link_generation(unsigned end)
{
   return end < B3LINK_ENDS ? b3link.generations[end] : 0;
}

/* --- sending ------------------------------------------------------------- */

size_t b3link_room(void)
{
   size_t left = B3LINK_OUT_SIZE - b3link.out_used;
   return left > 64 ? left - 64 : 0;
}

bool b3link_send(enum b3link_channel channel, const void *data, size_t len)
{
   const unsigned char *s = (const unsigned char*)data;
   size_t most            = b3link.net_up ? B3LINK_NET_FRAGMENT : B3LINK_FRAGMENT;
   size_t fragments       = len / most + 1;
   unsigned first         = B3LINK_FIRST;

   if (     b3link_get_state() != B3LINK_CONNECTED
         || len > B3LINK_MAX_MESSAGE
         || b3link.out_used + len + 3 * fragments > B3LINK_OUT_SIZE)
      return false;
   do
   {
      unsigned char *d = b3link.out + b3link.out_used;
      size_t part      = len > most ? most : len;
      len             -= part;
      d[0]             = (unsigned char)((part + 1) & 0xff);
      d[1]             = (unsigned char)((part + 1) >> 8);
      d[2]             = (unsigned char)((unsigned)channel | first
            | (len ? B3LINK_MORE : 0));
      first            = 0;
      if (part)
         memcpy(d + 3, s, part);
      s               += part;
      b3link.out_used += part + 3;
   } while (len);
   return true;
}

/* The fragments of this frame, each a 2 byte length before it in b3link.out */
static void b3link_send_all(void)
{
   size_t at = 0;
   if (b3link.net_up && b3link.net_tell)
   {
      unsigned char m[1 + 3 * B3LINK_ENDS];
      unsigned i;
      m[0] = B3LINK_ROSTER | B3LINK_FIRST;
      for (i = 0; i < B3LINK_ENDS; i++)
      {
         m[1 + 3 * i] = (unsigned char)(b3link.net_ids[i] & 0xff);
         m[2 + 3 * i] = (unsigned char)(b3link.net_ids[i] >> 8);
         m[3 + 3 * i] = b3link.net_comings[i];
      }
      b3link.net_tell = false;
      b3link.net_send(RETRO_NETPACKET_RELIABLE | RETRO_NETPACKET_FLUSH_HINT,
            m, sizeof(m), RETRO_NETPACKET_BROADCAST);
   }
   while (at < b3link.out_used)
   {
      const unsigned char *d = b3link.out + at;
      size_t len             = (size_t)d[0] | ((size_t)d[1] << 8);
      if (b3link.net_up)
         b3link.net_send(RETRO_NETPACKET_RELIABLE, d + 2, len,
               RETRO_NETPACKET_BROADCAST);
      else if (b3link.port)
         b3link.iface.send_msg(b3link.port,
               b3link.tick + B3LINK_FRAME_TICKS,
               RETRO_LINK_BROADCAST, d + 2, len);
      at += len + 2;
   }
   if (at && b3link.net_up)
      b3link.net_send(RETRO_NETPACKET_FLUSH_HINT, NULL, 0,
            RETRO_NETPACKET_BROADCAST);
   b3link.out_used = 0;
}

/* --- the link bus -------------------------------------------------------- */

static void b3link_attach(void)
{
   memset(&b3link.iface, 0, sizeof(b3link.iface));
   memset(&b3link.info, 0, sizeof(b3link.info));
   b3link.info.port               = 0;
   b3link.info.protocol_id        = B3LINK_PROTOCOL;
   b3link.info.desc               = "Link Cable";
   b3link.info.clock_rate         = (uint64_t)b3link.rate * B3LINK_FRAME_TICKS;
   b3link.info.max_ports          = B3LINK_ENDS;
   b3link.infos[0]                = &b3link.info;
   b3link.infos[1]                = NULL;
   b3link.iface.interface_version = RETRO_LINK_INTERFACE_VERSION;
   b3link.iface.ports             = b3link.infos;
   b3link.port                    = NULL;
   b3link.index                   = -1;
   b3link.look                    = false;
   b3link.tick                    = 0;
   b3link.on_bus                  = b3link.environ_cb(
         RETRO_ENVIRONMENT_GET_LINK_INTERFACE, &b3link.iface);
   if (b3link.on_bus)
      b3link.port = b3link.iface.attach(0, B3LINK_PROTOCOL,
            b3link.info.clock_rate);
}

/* The membership this console sees.  The bus numbers its ports anew with every
 * change, and does not say whose number moved. */
static void b3link_members(void)
{
   unsigned i, count = 0;
   int index         = b3link.iface.peers(b3link.port, &count);
   if (count < 2 || count > B3LINK_ENDS)
      index = -1;
   b3link_empty();
   b3link.index = index;
   for (i = 0; index >= 0 && i < count; i++)
      b3link_end_came(i);
}

static void b3link_take(void)
{
   for (;;)
   {
      size_t len       = 0;
      unsigned from    = 0;
      const void *data = b3link.iface.peek(b3link.port, NULL, &from, &len);
      if (!data)
         return;
      b3link_arrived(from, (const unsigned char*)data, len);
      b3link.iface.recv_msg(b3link.port, NULL, NULL, NULL, &len);
   }
}

/* --- the netpacket session ----------------------------------------------- */

static void RETRO_CALLCONV b3link_net_start(uint16_t client_id,
      retro_netpacket_send_t send_fn, retro_netpacket_poll_receive_t poll_fn)
{
   unsigned i;
   b3link_empty();
   b3link.net_send  = send_fn;
   b3link.net_poll  = poll_fn;
   b3link.net_self  = client_id;
   b3link.net_index = -1;
   b3link.net_up    = true;
   b3link.net_tell  = false;
   for (i = 0; i < B3LINK_ENDS; i++)
   {
      b3link.net_ids[i]     = B3LINK_NOBODY;
      b3link.net_comings[i] = 0;
   }
   if (!client_id)
   {
      b3link.net_ids[0] = 0;
      b3link.net_index  = 0;
      b3link_end_came(0);
   }
}

/* The host said who is where. */
static void b3link_net_roster(const unsigned char *m)
{
   unsigned i;
   for (i = 0; i < B3LINK_ENDS; i++)
      if ((unsigned)(m[3 * i] | (m[1 + 3 * i] << 8)) == b3link.net_self)
         b3link.net_index = (int)i;
   if (b3link.net_index < 0)
      return;
   for (i = 0; i < B3LINK_ENDS; i++)
   {
      unsigned id           = (unsigned)(m[3 * i] | (m[1 + 3 * i] << 8));
      bool same             = id == b3link.net_ids[i]
         && m[2 + 3 * i] == b3link.net_comings[i];
      b3link.net_ids[i]     = id;
      b3link.net_comings[i] = m[2 + 3 * i];
      if (id == B3LINK_NOBODY)
         b3link.ends       &= ~(1u << i);
      else if (!same)
         b3link_end_came(i);
   }
}

static void RETRO_CALLCONV b3link_net_receive(const void *buf, size_t len,
      uint16_t client_id)
{
   const unsigned char *data = (const unsigned char*)buf;
   unsigned i;
   if (     !client_id && b3link.net_self && len == 1 + 3 * B3LINK_ENDS
         && (data[0] & B3LINK_CHANNEL) == B3LINK_ROSTER)
   {
      b3link_net_roster(data + 1);
      return;
   }
   if (b3link.net_index < 0)
      return;
   for (i = 0; i < B3LINK_ENDS; i++)
      if (b3link.net_ids[i] == client_id)
         b3link_arrived(i, data, len);
}

static void RETRO_CALLCONV b3link_net_stop(void)
{
   b3link.net_up    = false;
   b3link.net_send  = NULL;
   b3link.net_poll  = NULL;
   b3link.net_index = -1;
   b3link_empty();
}

/* One more than there are ends is turned away. */
static bool RETRO_CALLCONV b3link_net_connected(uint16_t client_id)
{
   unsigned i;
   for (i = 1; i < B3LINK_ENDS; i++)
   {
      if (b3link.net_ids[i] != B3LINK_NOBODY)
         continue;
      b3link.net_ids[i] = client_id;
      b3link.net_comings[i]++;
      b3link.net_tell   = true;
      b3link_end_came(i);
      return true;
   }
   return false;
}

static void RETRO_CALLCONV b3link_net_disconnected(uint16_t client_id)
{
   unsigned i;
   for (i = 1; i < B3LINK_ENDS; i++)
   {
      if (b3link.net_ids[i] != client_id)
         continue;
      b3link.net_ids[i] = B3LINK_NOBODY;
      b3link.net_tell   = true;
      b3link.ends      &= ~(1u << i);
   }
}

/* --- the core's side ----------------------------------------------------- */

void b3link_load(retro_environment_t environ_cb, unsigned frame_rate)
{
   static struct retro_netpacket_callback net;

   memset(&b3link, 0, sizeof(b3link));
   b3link_rooms();
   b3link_empty();
   b3link.environ_cb = environ_cb;
   b3link.rate       = frame_rate;
   b3link.next_rate  = frame_rate;
   b3link.index      = -1;
   b3link_attach();

   memset(&net, 0, sizeof(net));
   net.start            = b3link_net_start;
   net.receive          = b3link_net_receive;
   net.stop             = b3link_net_stop;
   net.connected        = b3link_net_connected;
   net.disconnected     = b3link_net_disconnected;
   net.protocol_version = B3LINK_VERSION;
   environ_cb(RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE, &net);
}

void b3link_unload(void)
{
   if (b3link.port)
      b3link.iface.detach(b3link.port);
   if (b3link.environ_cb)
      b3link.environ_cb(RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE, NULL);
   memset(&b3link, 0, sizeof(b3link));
   b3link.index = -1;
   b3link_empty();
}

void b3link_frame_rate(unsigned frame_rate)
{
   b3link.next_rate = frame_rate;
}

void b3link_frame_begin(void)
{
   if (b3link.net_up && b3link.net_poll)
      b3link.net_poll();
   if (!b3link.port)
      return;
   if (b3link.rate != b3link.next_rate)
   {
      b3link.iface.detach(b3link.port);
      b3link_empty();
      b3link.rate = b3link.next_rate;
      b3link_attach();
      if (!b3link.port)
         return;
   }
   {
      uint32_t wake  = RETRO_LINK_WAKE_TOPOLOGY;
      uint64_t ahead = b3link.tick + B3LINK_FRAME_TICKS;
      b3link.iface.advance(b3link.port, b3link.tick, ahead, ahead, &wake);
      if (wake & (RETRO_LINK_WAKE_TOPOLOGY | RETRO_LINK_WAKE_DETACHED))
         b3link_members();
      b3link_take();
   }
}

void b3link_frame_end(void)
{
   uint64_t end;

   if (b3link.out_used || b3link.net_tell)
      b3link_send_all();
   if (!b3link.port)
      return;
   end = b3link.tick + B3LINK_FRAME_TICKS;
   b3link.iface.advance(b3link.port, end, end + B3LINK_FRAME_TICKS, end, NULL);
   b3link.tick = end;
}
