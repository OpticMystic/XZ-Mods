/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_SOUND_WATCH_H
#define XZ_SOUND_WATCH_H
#include <stdint.h>
/* Starts the player's sound again when its hardware has stopped for good. See sound_watch.c. Call about once a second
 * from one normal-priority thread; the first call starts the watch. */
void xz_sound_watch_service(void);

/* ---- Host-testable parts ---- */
#define XZ_SOUND_STREAMS 4u
#define XZ_SOUND_STILL_MS 8u  /* the least: the hardware moves on every 1.5 ms, and a ring of two cannot after 3 */
#define XZ_SOUND_LOOK_MS 4u
#define XZ_SOUND_START_MS 100u /* for the audio thread to start what was prepared */
enum { XZ_SOUND_OPEN = 0, XZ_SOUND_SETUP = 1, XZ_SOUND_PREPARED = 2, XZ_SOUND_RUNNING = 3 }; /* ALSA's numbers */
struct xz_sound_ops {
    unsigned (*find)(void *context); /* the player's streams that are open now: their number; the others take 0 to number - 1 */
    int (*look)(void *context, unsigned stream, int *state, uint32_t *pointer); /* 0, or -1: not one of the streams now */
    int (*drop)(void *context, unsigned stream);
    int (*renew)(void *context, unsigned stream);   /* a dropped stream is given its DMA channel anew; 0, or -1 and it may be left OPEN */
    int (*prepare)(void *context, unsigned stream);
    void (*nap)(void *context, unsigned ms);
};
struct xz_sound_watch {
    unsigned streams;
    struct { uint32_t pointer, moved_at, still_ms; int seen; } stream[XZ_SOUND_STREAMS]; /* still_ms: stopped when it stood so long; 0 the least */
    uint32_t started_at;  /* when this watch prepared the streams last */
    int starting;         /* they have not run since */
    unsigned restarts;
};
/* Finds the streams to watch: their number, 0 while there are none or one of them does not run yet. */
unsigned xz_sound_watch_find(struct xz_sound_watch *, const struct xz_sound_ops *, void *context);
/* One look at all streams. 0 all well, or: 1 + the stream that had stopped, and all of them were prepared again (the
 * audio thread then starts them); *still_ms is for how long it had not moved. -1 a stream is gone: find them again. */
int xz_sound_watch_look(struct xz_sound_watch *, const struct xz_sound_ops *, void *context, uint32_t now, uint32_t *still_ms);
/* For how long a running stream's pointer may stand: its ring (an interrupt can be that late and the engine still goes), and 3 ms. */
uint32_t xz_sound_watch_still_ms(unsigned periods, unsigned block, unsigned rate);
#endif
