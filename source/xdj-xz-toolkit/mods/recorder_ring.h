/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_RECORDER_RING_H
#define XZ_RECORDER_RING_H
#include <stddef.h>
#include <stdint.h>
/* Keeps the memory MASTER REC records into ready, so stock's audio thread never takes a page fault on it. See
 * recorder_ring.c.
 *
 * Call about once a second from one normal-priority thread (network/service.c does), never from a real-time one. */
void xz_recorder_ring_service(void);

/* ---- Host-testable parts ---- */
typedef int (*xz126_ring_read_fn)(void *context, uint32_t address, void *out, size_t n);
/* The ring of stock's recorder (firmware 1.26): 0 and its address, or -1 while there is none or for another firmware. */
int xz126_recorder_ring(xz126_ring_read_fn read, void *context, uint32_t *ring);
/* Makes every page of [ring, ring+bytes) writable without a fault, now and after a later fork of the process. The
 * contents stay as they are, also while another thread writes them. Returns the page faults this took. */
long xz_recorder_ring_ready(void *ring, size_t bytes);
#endif
