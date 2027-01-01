/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_REC_RESCUE_H
#define XZ_REC_RESCUE_H
#include <stddef.h>
#include <stdint.h>
/* Keeps a MASTER REC recording that the player would erase. See rec_rescue.c. Call from the runtime's constructor.
 * 0, or -1 when nothing was changed (another firmware). */
int xz_rec_rescue_start(void) __attribute__((weak)); /* some host tests link runtime.c alone */
void xz_rec_rescue_read(uint32_t *saved, uint32_t *failed);

/* ---- Host-testable parts ---- */
#define XZ_REC_HEADER 116u       /* stock's WAV header: RIFF size at 4, "data" at 108, its size at 112 */
#define XZ_REC_RESCUE_NAMES 99u
/* A leftover recording at `leftover` (stock's RECTMP.WAV) with audio in it gets a header that matches its length and the
 * first free name RECOVEREDnn.WAV in the same folder; that name (no folder) goes to `name`. 1 saved, 0 nothing to save
 * (no such file, not a file, no audio), -1 it could not be moved (errno; the file is as it was but for the header).
 * claim (may be NULL) is asked once, before the first change: 0 means the player has gone on and the file under that
 * name may be its new recording, so nothing is touched. After it, the file must still be the one looked at. */
int xz_rec_rescue(const char *leftover, char name[32], int (*claim)(void *), void *context);
/* The header of the open recording made to say what the file holds. 1 changed, 0 already right, -1 not such a file. */
int xz_rec_header_repair(int fd, uint64_t bytes);
#endif
