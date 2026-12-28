/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_REC_FLUSH_H
#define XZ_REC_FLUSH_H
#include <stdint.h>
/* While MASTER REC runs, what the player has recorded is made safe on the stick every ten seconds. See rec_flush.c.
 * Called about once a second from the runtime's service thread; starts its own thread the first time, and looks
 * every time whether the recorder's ring was lapped (the notice RECORDING: USB STICK TOO SLOW). */
void xz_rec_flush_service(void) __attribute__((weak));

/* ---- Host-testable parts ---- */
#define XZ_REC_FLUSH_EVERY_MS 10000u
#define XZ_REC_FLUSH_SLOW_MS 3000u        /* a flush that took longer: the stick is slow ... */
#define XZ_REC_FLUSH_SLOW_EVERY_MS 30000u /* ... and is asked less often */
struct xz_rec_flush {
    int recording;
    uint32_t generation;  /* of the recording file (recorder_state.h) */
    uint32_t next_ms;     /* the next flush is due at this time */
    uint32_t flushes, failed, longest_ms, slow;
};
struct xz_rec_flush_summary { uint32_t flushes, failed, longest_ms, slow; };
/* One look at the recorder. 1: flush now. When a recording file has ended (stopped, or the next file began), *ended is
 * set and summary says what was done for it. The first flush of a file comes one interval after it began. */
int xz_rec_flush_due(struct xz_rec_flush *, int recording, uint32_t generation, uint32_t now_ms, int *ended,
                     struct xz_rec_flush_summary *summary);
/* After a flush: how long it took (result 0 done, else failed). Returns 1 when this one was the first slow one. */
int xz_rec_flush_done(struct xz_rec_flush *, int result, uint32_t took_ms, uint32_t now_ms);
/* Between the flushes: the recording goes to the stick a piece at a time, as it grows (rec_flush.c says why). */
#define XZ_REC_PIECE 65536u         /* one command of the stick's driver, which takes 120 KiB at most */
#define XZ_REC_PIECE_LOOK_MS 250u   /* the recorder makes a piece in 372 ms */
#define XZ_REC_PIECE_REST_MS 200u   /* behind: the longest rest between two pieces */
#define XZ_REC_PIECE_BEHIND (1u << 20) /* this far behind: no rest */
struct xz_rec_pace {
    uint32_t generation;  /* of the recording file */
    uint64_t done;        /* the pieces below this offset are on the stick */
    uint64_t left;        /* whole pieces not on it yet, in bytes, as of the last look */
    uint32_t pieces, longest_ms;
    uint32_t held_ms;     /* waited for decks without stems since the last flush */
    uint32_t looked_ms; int holding;
    int off;              /* this file cannot be written like that: the flush alone, as before */
};
/* The next piece of a file of `size` bytes: 1 and its place, or 0 when none is whole yet. */
int xz_rec_pace_next(struct xz_rec_pace *, uint64_t size, uint64_t *from, uint32_t *bytes);
/* The rest after a piece: until the next look, or, behind the recorder, as long as the piece took. */
uint32_t xz_rec_pace_rest(const struct xz_rec_pace *, uint32_t took_ms);
/* A deck plays without stems and reads the same stick (`wanted`): 1 when the recording lets it go first. Between two
 * flushes that comes to XZ_REC_HOLD_MS at most, however often the decks jump. Asked at every look; the flush gives the
 * time back (xz_rec_held). */
#define XZ_REC_HOLD_MS 3000u
#define XZ_REC_HOLD_LOOK_MS 50u
int xz_rec_hold(struct xz_rec_pace *, int wanted, uint32_t now_ms);
void xz_rec_held(struct xz_rec_pace *);
/* Any thread: the recording has more than XZ_REC_BEHIND bytes to go to the stick. Bulk readers of a stick wait for it. */
#define XZ_REC_BEHIND (4u * XZ_REC_PIECE)
int xz_rec_behind(void);
/* A flush is due: now, or first the deck (`hold`) and the pieces that are still to go? For both together it waits
 * XZ_REC_FLUSH_LATE_MS at most. */
#define XZ_REC_FLUSH_LATE_MS 3000u
int xz_rec_flush_now(const struct xz_rec_flush *, const struct xz_rec_pace *, int hold, uint32_t now_ms);
/* One look at the file: writes the next whole piece out and waits for it. 1 written, 0 nothing to write, or -errno. */
int xz_rec_pace_file(const char *path, struct xz_rec_pace *);
/* A lapped ring (recorder_state.h xz_recorder_lapped) is told once for every time it happens in a recording file.
 * 1: tell now. The service's tick asks, about once a second, not the thread that flushes: that one stands still with
 * the stick. */
struct xz_rec_lap_told { uint32_t generation, times; };
int xz_rec_lap_tell(struct xz_rec_lap_told *, uint32_t generation, uint32_t times);
/* The path the player writes while it records, from the name the file will have: ".../RECTMP.WAV". 0, or -1. */
int xz_rec_flush_path(const char *final_name, char *out, unsigned long size);
/* Opens the file read-only, makes it safe, closes it. 0, or -errno. Never keeps the file open. */
int xz_rec_flush_file(const char *path);
#endif
