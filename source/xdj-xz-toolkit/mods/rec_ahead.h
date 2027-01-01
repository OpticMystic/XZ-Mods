/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_REC_AHEAD_H
#define XZ_REC_AHEAD_H
#include "stick_first.h"
/* While MASTER REC records, the allocation table ahead of the recording is kept in memory. See rec_ahead.c.
 * Call about once a second from one normal-priority thread; the first call starts a thread of its own. */
void xz_rec_ahead_service(void);

/* ---- Host-testable parts ---- */
/* Places are counted in entries from where this recording began (`origin`), on and on round the table, so they only grow. */
struct xz_rec_ahead {
    struct xz_first_fat fat;
    uint32_t origin;              /* the entry the count begins at */
    uint64_t front, read_to;      /* where the kernel looks for the recording's next cluster; how far the table has been read */
    uint32_t free_ahead;          /* free clusters in [front, read_to) */
    uint64_t again_at;            /* where the second reading of [front, read_to) is */
    uint32_t again_free;          /* free clusters it has counted */
    uint32_t used_run;            /* the used stretch that read_to is in, in entries */
    int all_read;                 /* once round the whole table: there is no more */
    /* what it came to, for the line */
    uint32_t stretches, longest, late, again_from_stick, least_lead;
    uint64_t bytes_new, bytes_again;
    int capped;
};
/* A recording begins, or is found: the kernel will look from `front` (a cluster number) on. */
void xz_rec_ahead_begin(struct xz_rec_ahead *a, const struct xz_first_fat *fat, uint32_t front);
/* The recording is `clusters` further and the kernel now looks from `front` on. */
void xz_rec_ahead_front(struct xz_rec_ahead *a, uint32_t front, uint32_t clusters);
/* 1 when it is in a hurry: fewer than `soon` free clusters lie before table that has not been read, and there is more. */
int xz_rec_ahead_urgent(const struct xz_rec_ahead *a, uint32_t soon);
/* Reads on: first further ahead until `want` free clusters lie before the front or `most` bytes of table are held, then
 * again what is held, `budget` bytes of table in all (pieces of 128 KiB; pause is called between them when given).
 * lead: how many free clusters lie before the first entry that has not been read. Returns 1 when `want` are there or the
 * whole table has been read, 0 when not yet, -1 when the table cannot be read. */
int xz_rec_ahead_step(struct xz_rec_ahead *a, int fd, uint64_t budget, uint32_t want, uint64_t most, void (*pause)(void *), void *context);
#endif
