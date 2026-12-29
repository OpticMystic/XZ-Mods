/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_BLOCK_ORDER_H
#define XZ_BLOCK_ORDER_H
#include <stddef.h>
#include <stdint.h>
/* The player's sound is written into the card's ring only when the kernel has counted the block that lay there. See
 * block_order.c. Call about once a second from one normal-priority thread; the first call puts it in place. */
void xz_block_order_service(void);

/* ---- Host-testable parts ---- */
#define XZ_BLOCK_FRAMES 64u
#define XZ_BLOCK_RING 128u
#define XZ_BLOCK_NAP_US 25u
#define XZ_BLOCK_NAPS 16u /* with the time a nap takes more, about a millisecond: then it is written as stock does */
struct xz_block_ops {
    /* The stream as the kernel has counted it: 0 and frames played and written; -1 it does not run, or is not known. */
    int (*look)(void *context, uint32_t *played, uint32_t *written);
    void (*nap)(void *context, unsigned us);
};
/* Audio thread, before it writes a block. Returns the naps it took. */
unsigned xz_block_order_wait(const struct xz_block_ops *, void *context);
typedef int (*xz126_block_read_fn)(void *context, uint32_t address, void *out, size_t size);
/* 1 the player's import of snd_pcm_writei is the known one, *original where it leads; 0 not bound yet; -1 another firmware. */
int xz126_block_order_check(xz126_block_read_fn read, void *context, uint32_t *original);
#endif
