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
