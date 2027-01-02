/*
 * link_port: the cable between two to four consoles running this core.
 *
 * What is behind it is either a link bus the frontend hosts
 * (RETRO_ENVIRONMENT_GET_LINK_INTERFACE, consoles side by side in one
 * frontend) or a netpacket session (RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE,
 * frontends over a network).  Above it both are the same thing: ends, numbered
 * from 0, and messages that go to every other end and arrive there whole and
 * in the order their sender sent them, at the start of a later frame.
 *
 * An end keeps its number while its console is there.  The one that hosts a
 * netpacket session is end 0, and gives the others theirs; what one of those
 * sent before it left reaches everyone ahead of what end 0 says of its leaving.
 * On a link bus the numbers are the bus's: with anyone coming or going every
 * end is taken for a new one.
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

#define B3LINK_ENDS 4

enum b3link_state
{
   B3LINK_NONE = 0,   /* the frontend has no cable to offer */
   B3LINK_WAITING,    /* a socket, with nothing at the other end */
   B3LINK_CONNECTED   /* another console at another end */
};

enum b3link_channel
{
   B3LINK_CHANNEL_CONTROL = 0,  /* the link menu's own talk */
   B3LINK_CHANNEL_SYNC,         /* commands and checks */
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
/* This console's end; 0 when there is no other. */
unsigned b3link_index(void);
/* A bit for every end with a console at it, this one among them. */
unsigned b3link_ends(void);
/* Counts the times a console appeared at an end.  What a user of the port
 * knew of it holds while this stands still. */
unsigned b3link_generation(unsigned end);

/* False: not connected, longer than B3LINK_MAX_MESSAGE, or no room left this
 * frame.  b3link_room says how much there is. */
bool b3link_send(enum b3link_channel channel, const void *data, size_t len);
size_t b3link_room(void);
/* The next message's length, and the end it is from, or -1 with none waiting.
 * One longer than max is dropped and skipped.  What an end sent before it left
 * is still given. */
int b3link_recv(enum b3link_channel channel, unsigned *from, void *data,
      size_t max);
/* Forgets what has arrived on a channel and was not taken. */
void b3link_flush(enum b3link_channel channel);

#ifdef __cplusplus
}
#endif

#endif
