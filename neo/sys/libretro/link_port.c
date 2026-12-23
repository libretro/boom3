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
 * over when they come; there is no shared time.
 *
 * On the wire a message is one or more fragments, each a byte of header
 * (the channel, and B3LINK_MORE on all but the last) and up to
 * B3LINK_FRAGMENT bytes, or B3LINK_NET_FRAGMENT on a netpacket session:
 * RetroArch up to 1.22 can have no more than 960 bytes of room for a packet
 * and its header there, and a longer one never arrives.
 */
#include <string.h>

#include "link_port.h"

#define B3LINK_FRAME_TICKS 1000
#define B3LINK_PROTOCOL    "doom3-net"
#define B3LINK_VERSION     "boom3-link-1"
#define B3LINK_FRAGMENT    4000
#define B3LINK_NET_FRAGMENT 800
#define B3LINK_MORE        0x80
#define B3LINK_CHANNEL     0x0f

/* Room for what one frame sends, and for what a channel holds unread: a
 * console in the middle of loading a map reads nothing for many frames. */
#define B3LINK_OUT_SIZE    (128 * 1024)
#define B3LINK_IN_SIZE     (512 * 1024)

struct b3link_ring
{
   unsigned char data[B3LINK_IN_SIZE];
   size_t read, used;      /* whole messages: a 4 byte length before each */
   size_t partial;         /* bytes past used of the one still arriving */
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
   int index;              /* on the bus, -1 with nothing at the other end */
   bool on_bus;            /* GET_LINK_INTERFACE was answered */
   bool look;              /* the membership has to be read again */

   retro_netpacket_send_t net_send;
   retro_netpacket_poll_receive_t net_poll;
   unsigned net_self, net_peer;
   bool net_up, net_peer_up;

   unsigned generation;
   unsigned char out[B3LINK_OUT_SIZE];
   size_t out_used;
} b3link;

static struct b3link_ring b3link_in[B3LINK_CHANNELS];

/* --- what has arrived ---------------------------------------------------- */

static void b3link_ring_write(struct b3link_ring *r, size_t at,
      const unsigned char *data, size_t len)
{
   size_t pos  = (r->read + at) % B3LINK_IN_SIZE;
   size_t head = B3LINK_IN_SIZE - pos;
   if (head > len)
      head = len;
   memcpy(r->data + pos, data, head);
   memcpy(r->data, data + head, len - head);
}

static void b3link_ring_read(const struct b3link_ring *r, size_t at,
      unsigned char *data, size_t len)
{
   size_t pos  = (r->read + at) % B3LINK_IN_SIZE;
   size_t head = B3LINK_IN_SIZE - pos;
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
   r->broken  = false;
}

static void b3link_arrived(const unsigned char *data, size_t len)
{
   struct b3link_ring *r;
   unsigned channel;

   if (len < 1)
      return;
   channel = data[0] & B3LINK_CHANNEL;
   if (channel >= B3LINK_CHANNELS)
      return;
   r = &b3link_in[channel];
   if (     r->partial + (len - 1) > B3LINK_MAX_MESSAGE
         || r->used + 4 + r->partial + (len - 1) > B3LINK_IN_SIZE)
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
   r->broken  = false;
}

int b3link_recv(enum b3link_channel channel, void *data, size_t max)
{
   struct b3link_ring *r = &b3link_in[channel];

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
      r->read  = (r->read + 4 + len) % B3LINK_IN_SIZE;
      r->used -= 4 + len;
      if (fits)
         return (int)len;
   }
   return -1;
}

void b3link_flush(enum b3link_channel channel)
{
   struct b3link_ring *r = &b3link_in[channel];
   /* a message half in stays: its other half is on the way */
   if (!r->partial)
   {
      b3link_ring_clear(r);
      return;
   }
   r->read = (r->read + r->used) % B3LINK_IN_SIZE;
   r->used = 0;
}

/* --- the other end ------------------------------------------------------- */

static void b3link_empty(void)
{
   unsigned i;
   for (i = 0; i < B3LINK_CHANNELS; i++)
      b3link_ring_clear(&b3link_in[i]);
   b3link.out_used = 0;
}

static void b3link_peer_came(void)
{
   b3link_empty();
   b3link.generation++;
}

enum b3link_state b3link_get_state(void)
{
   if (b3link.net_up)
      return b3link.net_peer_up ? B3LINK_CONNECTED : B3LINK_WAITING;
   if (b3link.port)
      return b3link.index >= 0 ? B3LINK_CONNECTED : B3LINK_WAITING;
   return B3LINK_NONE;
}

unsigned b3link_index(void)
{
   if (b3link.net_up)
      return b3link.net_self ? 1 : 0;
   return b3link.index > 0 ? 1 : 0;
}

unsigned b3link_generation(void)
{
   return b3link.generation;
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
      d[2]             = (unsigned char)((unsigned)channel | (len ? B3LINK_MORE : 0));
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
   while (at < b3link.out_used)
   {
      const unsigned char *d = b3link.out + at;
      size_t len             = (size_t)d[0] | ((size_t)d[1] << 8);
      if (b3link.net_up)
         b3link.net_send(RETRO_NETPACKET_RELIABLE, d + 2, len,
               (uint16_t)b3link.net_peer);
      else if (b3link.port)
         b3link.iface.send_msg(b3link.port,
               b3link.tick + B3LINK_FRAME_TICKS,
               RETRO_LINK_BROADCAST, d + 2, len);
      at += len + 2;
   }
   if (at && b3link.net_up)
      b3link.net_send(RETRO_NETPACKET_FLUSH_HINT, NULL, 0,
            (uint16_t)b3link.net_peer);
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
   b3link.info.max_ports          = 2;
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

/* The membership this console sees: two ends, or nothing plugged in. */
static void b3link_members(void)
{
   unsigned count = 0;
   int index      = b3link.iface.peers(b3link.port, &count);
   if (count != 2)
      index = -1;
   if (index >= 0)
      b3link_peer_came();
   else if (b3link.index >= 0)
      b3link_empty();
   b3link.index = index;
}

static void b3link_take(void)
{
   for (;;)
   {
      size_t len       = 0;
      const void *data = b3link.iface.peek(b3link.port, NULL, NULL, &len);
      if (!data)
         return;
      b3link_arrived((const unsigned char*)data, len);
      b3link.iface.recv_msg(b3link.port, NULL, NULL, NULL, &len);
   }
}

/* --- the netpacket session ----------------------------------------------- */

static void RETRO_CALLCONV b3link_net_start(uint16_t client_id,
      retro_netpacket_send_t send_fn, retro_netpacket_poll_receive_t poll_fn)
{
   b3link.net_send    = send_fn;
   b3link.net_poll    = poll_fn;
   b3link.net_self    = client_id;
   b3link.net_peer    = 0;
   b3link.net_up      = true;
   b3link.net_peer_up = client_id != 0;
   b3link_empty();
   if (b3link.net_peer_up)
      b3link_peer_came();
}

static void RETRO_CALLCONV b3link_net_receive(const void *buf, size_t len,
      uint16_t client_id)
{
   if (b3link.net_peer_up && client_id == b3link.net_peer)
      b3link_arrived((const unsigned char*)buf, len);
}

static void RETRO_CALLCONV b3link_net_stop(void)
{
   b3link.net_up      = false;
   b3link.net_peer_up = false;
   b3link.net_send    = NULL;
   b3link.net_poll    = NULL;
   b3link_empty();
}

/* Two consoles: a third is turned away. */
static bool RETRO_CALLCONV b3link_net_connected(uint16_t client_id)
{
   if (b3link.net_peer_up)
      return false;
   b3link.net_peer    = client_id;
   b3link.net_peer_up = true;
   b3link_peer_came();
   return true;
}

static void RETRO_CALLCONV b3link_net_disconnected(uint16_t client_id)
{
   if (!b3link.net_peer_up || client_id != b3link.net_peer)
      return;
   b3link.net_peer_up = false;
   b3link_empty();
}

/* --- the core's side ----------------------------------------------------- */

void b3link_load(retro_environment_t environ_cb, unsigned frame_rate)
{
   static struct retro_netpacket_callback net;

   memset(&b3link, 0, sizeof(b3link));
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

   if (b3link.out_used)
      b3link_send_all();
   if (!b3link.port)
      return;
   end = b3link.tick + B3LINK_FRAME_TICKS;
   b3link.iface.advance(b3link.port, end, end + B3LINK_FRAME_TICKS, end, NULL);
   b3link.tick = end;
}
