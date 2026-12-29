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

/* ---- A ring of eight blocks (see "The long ring" in block_order.c) ---- */
#define XZ_BLOCK_STOCK_PERIODS 2u
#define XZ_BLOCK_LONG_PERIODS 8u /* an interrupt may come 7 blocks (10.2 ms) late; stock's ring of two stops for good after 1 */
#define XZ_BLOCK_LEAD 2u         /* blocks the write pointer is put ahead at a start: where stock's lands in a ring of two */
#define XZ_BLOCK_LATE_MOST 8u
#define XZ_BLOCK_LONG_OFF "/dev/shm/xz-long-ring.off"
/* The periods the player's streams are opened with: stock's 2 become 8; any other number, or switched off, stays. */
unsigned xz_block_ring_periods(unsigned asked, int off);
/* Where ALSA's counters of a ring of so many frames start again (snd_pcm_hw_params of Linux 3.0, 32 bits). */
uint32_t xz_block_ring_boundary(uint32_t frames);
struct xz_block_ring { /* one output stream; the audio thread's */
    uint32_t periods, last;
    int seen, led;
    uint32_t late[XZ_BLOCK_LATE_MOST + 1u]; /* [n]: n blocks were counted between two writes (the last: or more). 2 can be a look that came early; 3 is an
                                             * interrupt about a block late, 4 and more one that would have stopped a ring of two */
    uint32_t silent;                        /* blocks that came after their place had been played */
};
enum { XZ_BLOCK_WRITE = 0, /* write the block */
       XZ_BLOCK_AHEAD,     /* a start: move the write pointer XZ_BLOCK_LEAD blocks on, then write the block */
       XZ_BLOCK_PAST };    /* its place has been played: move the write pointer one block on and do not write it */
/* Audio thread, before it writes a block of so many frames to a ring of more than two periods. */
int xz_block_ring_turn(struct xz_block_ring *, uint32_t block, uint32_t played, uint32_t written);
/* Any thread: the stream behind this file has so many periods (0: forget it). -1 no room. */
int xz_block_ring_known(int file, unsigned periods);
/* The place of a known stream among at most 8, or -1. */
int xz_block_ring_place(int file);
/* The address of a function in a library the player has loaded, as that library itself has it; NULL when it is not loaded, has no
 * such function, or the address lies in the player (its own stub for it, which leads back to whoever changed the import). */
void *xz_block_ring_library(const char *library, const char *name, uintptr_t player, uintptr_t player_end);
/* Before the player opens its streams: 0 they will be opened with the long ring, 1 switched off, -1 not this firmware or library. */
int xz_block_ring_start(void);
/* 0 when the player's call for the number of periods is the known one. */
int xz126_block_ring_check(xz126_block_read_fn read, void *context);
/* 1 the player's import of snd_pcm_writei is the known one, *original where it leads; 0 not bound yet; -1 another firmware. */
int xz126_block_order_check(xz126_block_read_fn read, void *context, uint32_t *original);
#endif
