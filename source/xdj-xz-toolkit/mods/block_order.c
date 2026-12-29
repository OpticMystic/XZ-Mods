/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "block_order.h"
#include <poll.h>
#include <stdio.h>
#include <string.h>

/* Decks 1 and 2 go out through two ALSA streams of card 0, one each, with a ring of two blocks of 64 frames (1.45 ms). When a
 * block has played, the DMA interrupt counts it and ALSA fills its place with silence (stock asks for that with
 * silence_size = boundary), for the audio thread to write the next but one there. The audio thread does not wait for that: it is
 * woken by the input's block, and where the outputs' blocks end after the input's, a thread that has little to do writes before
 * the old block is counted. The silence then goes over the new block: a hole of 64 frames on that deck.
 *
 * How long after the input the outputs' blocks end is settled when the streams start and stays. Measured on a unit on 2026-12-29:
 * 40 to 150 us after most starts; with one deck playing the thread writes after some 200 us. In one start of the player there were
 * over 50 holes in 36 loads of the other deck, in others none. The less the thread has to do, the more of them.
 *
 * So the thread looks whether the block is counted (an ioctl that only reads, 1 us) and naps until it is. A thread that is late
 * writes at once, as before. */
unsigned xz_block_order_wait(const struct xz_block_ops *ops, void *context)
{
    unsigned naps = 0;
    uint32_t played, written;
    /* Counted: what was played is a block or more ahead of what was written, for the ring starts empty. */
    while (!ops->look(context, &played, &written) && written - played <= XZ_BLOCK_RING && naps < XZ_BLOCK_NAPS) {
        ops->nap(context, XZ_BLOCK_NAP_US);
        naps++;
    }
    return naps;
}
#define IMPORT 0x4b590cu      /* snd_pcm_writei */
#define PLAYER_END 0x4b5000u  /* below: the player itself. An import that points there is not bound yet. */
int xz126_block_order_check(xz126_block_read_fn read, void *context, uint32_t *original)
{
    static const struct { uint32_t address, word; } guards[] = {
        {0x00f1acu, 0xe28fc604u}, {0x00f1b0u, 0xe28ccaa6u}, {0x00f1b4u, 0xe5bcf758u}, /* the import */
        {0x35c934u, 0xebf2ca1cu}, {0x35ca2cu, 0xebf2c9deu},                           /* ALSAThread::run's two calls */
    };
    uint32_t word;
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++)
        if (read(context, guards[i].address, &word, sizeof word) || word != guards[i].word) return -1;
    if (read(context, IMPORT, original, sizeof *original)) return -1;
    return *original >= PLAYER_END;
}
#ifndef XZ_BLOCK_ORDER_NO_RUNTIME
#include "runtime.h"
#include <sys/ioctl.h>
#include <time.h>

/* sound/asound.h of Linux 3.0 for 32-bit ARM. Without HWSYNC the call changes nothing. */
struct pointers {
    uint32_t flags;
    union { struct { int32_t state, pad; uint32_t hardware; } status; uint8_t room[64]; } s;
    union { struct { uint32_t application, least; } control; uint8_t room[64]; } c;
};
_Static_assert(sizeof(struct pointers) == 132, "snd_pcm_sync_ptr");
#define POINTERS_READ_ONLY 6u
#define PCM_POINTERS _IOWR('A', 0x23, struct pointers)
#define PCM_RUNNING 3

extern int snd_pcm_poll_descriptors(void *pcm, struct pollfd *files, unsigned room) __attribute__((weak)); /* libasound, which the player brings */
static long (*player_write)(void *pcm, const void *sound, unsigned long frames);
static uint32_t waited, longest; /* the audio thread's; atomics */

static int look(void *context, uint32_t *played, uint32_t *written)
{
    struct pointers p;
    memset(&p, 0, sizeof p);
    p.flags = POINTERS_READ_ONLY;
    if (ioctl(*(const int *)context, PCM_POINTERS, &p) || p.s.status.state != PCM_RUNNING) return -1;
    *played = p.s.status.hardware;
    *written = p.c.control.application;
    return 0;
}
static void nap(void *context, unsigned us)
{
    struct timespec t = {0, (long)us * 1000L};
    (void)context;
    nanosleep(&t, NULL);
}
static long write_in_turn(void *pcm, const void *sound, unsigned long frames)
{
    static const struct xz_block_ops ops = {look, nap};
    struct pollfd file = {-1, 0, 0};
    if (frames == XZ_BLOCK_FRAMES && snd_pcm_poll_descriptors(pcm, &file, 1) == 1 && file.fd >= 0) {
        const unsigned naps = xz_block_order_wait(&ops, &file.fd);
        if (naps) {
            __atomic_store_n(&waited, waited + 1u, __ATOMIC_RELAXED);
            if (naps > longest) __atomic_store_n(&longest, naps, __ATOMIC_RELAXED);
        }
    }
    return player_write(pcm, sound, frames);
}
static int runtime_read(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    return xz_read_memory(address, out, n);
}
void xz_block_order_service(void)
{
    static int state;
    static uint32_t told;
    if (state < 0) return;
    if (!state) {
        uint32_t original;
        state = snd_pcm_poll_descriptors ? xz126_block_order_check(runtime_read, NULL, &original) : -1;
        if (state < 0) xz_log("BLOCK ORDER not used: another firmware; a block of DECK 1/2 may be lost to silence");
        if (state <= 0) return;
        player_write = (long (*)(void *, const void *, unsigned long))(uintptr_t)original;
        __atomic_store_n((uint32_t *)(uintptr_t)IMPORT, (uint32_t)(uintptr_t)write_in_turn, __ATOMIC_SEQ_CST);
        xz_log("BLOCK ORDER in place: DECK 1/2 write a block when the one before it there has been counted");
        return;
    }
    const uint32_t most = __atomic_load_n(&longest, __ATOMIC_RELAXED);
    if (most <= told) return;
    char line[160];
    snprintf(line, sizeof line, "BLOCK ORDER: %u blocks waited for their place so far, the longest %u naps%s",
             __atomic_load_n(&waited, __ATOMIC_RELAXED), most, most >= XZ_BLOCK_NAPS ? "; not every one got it" : "");
    xz_log(line);
    told = most;
}
#endif
