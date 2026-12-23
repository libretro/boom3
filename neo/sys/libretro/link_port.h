/*
 * link_port: the cable between two consoles running this core.
 *
 * What is behind it is either a link bus the frontend hosts
 * (RETRO_ENVIRONMENT_GET_LINK_INTERFACE, consoles side by side in one
 * frontend) or a netpacket session (RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE,
 * two frontends over a network).  Above it both are the same thing: two ends,
 * numbered 0 and 1, and messages that arrive whole and in order, at the start
 * of the frame after the one they were sent in.
 *
 * Every call is made on the thread that runs retro_run.  Nothing here
 * allocates, sleeps or reads a clock.
 */
#ifndef BOOM3_LINK_PORT_H
#define BOOM3_LINK_PORT_H

#include <stddef.h>
#include <boolean.h>
#include <libretro.h>

#ifdef __cplusplus
extern "C" {
#endif

enum b3link_state
{
   B3LINK_NONE = 0,   /* the frontend has no cable to offer */
   B3LINK_WAITING,    /* a socket, with nothing at the other end */
   B3LINK_CONNECTED   /* another console at the other end */
};

enum b3link_channel
{
   B3LINK_CHANNEL_CONTROL = 0,  /* the link menu's own talk */
   B3LINK_CHANNEL_TO_SERVER,    /* the engine's packets, for its server port */
   B3LINK_CHANNEL_TO_CLIENT,    /* and for its client port */
   B3LINK_CHANNEL_SYNC,         /* co-operative: commands and checks */
   B3LINK_CHANNELS
};

/* The largest message one call takes. */
#define B3LINK_MAX_MESSAGE 16384

/* In retro_load_game, once the frame rate is known. */
void b3link_load(retro_environment_t environ_cb, unsigned frame_rate);
/* In retro_unload_game. */
void b3link_unload(void);
/* The frame rate moved: the port's clock counts in frames, so it is attached
 * again at the new one.  Between frames only. */
void b3link_frame_rate(unsigned frame_rate);

/* First and last thing in every retro_run. */
void b3link_frame_begin(void);
void b3link_frame_end(void);

enum b3link_state b3link_get_state(void);
/* 0 or 1; 0 when there is no other end. */
unsigned b3link_index(void);
/* Counts the times another console appeared at the other end.  What a user
 * of the port knew of the peer holds while this stands still. */
unsigned b3link_generation(void);

/* False: not connected, longer than B3LINK_MAX_MESSAGE, or no room left this
 * frame.  b3link_room says how much there is. */
bool b3link_send(enum b3link_channel channel, const void *data, size_t len);
size_t b3link_room(void);
/* The next message's length, or -1 with none waiting.  One longer than max
 * is dropped and skipped. */
int b3link_recv(enum b3link_channel channel, void *data, size_t max);
/* Forgets what has arrived on a channel and was not taken. */
void b3link_flush(enum b3link_channel channel);

#ifdef __cplusplus
}
#endif

#endif
