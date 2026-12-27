/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "recorder_ring.h"
#include "recorder_state.h"
#include "runtime.h"
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>

/* Crackling on every deck from the moment MASTER REC starts.
 *
 * Stock's audio thread (FIFO, core 3; two periods of 64 frames, 2.9 ms in all) copies the master into the recorder's
 * ring: 1,000,000 frames of 8 bytes, 1954 pages, 22.7 s. When the player has forked since those pages were last
 * written, they are write-protected, and the audio thread takes a page fault on each page it enters: every 512 frames,
 * for the first 22.7 s of a recording. A fault needs the memory-map lock, which any other thread of the player may
 * hold for tens of milliseconds (xz_spawn.h). The audio thread then stands still, and what is heard is its last 128
 * frames over and over.
 *
 * Measured in recordings of a unit on 2026-12-26 (REC001, 002 and 004 of the all-17 stick): 48 such stalls, up to about 60 ms;
 * 47 of them where the copy enters a new page, all within the first 22.7 s, none after it in a recording of 193 s.
 * The stock recorder run in an emulator takes no fault, and after one fork takes them at that same place.
 *
 * So the pages are written here, by a thread that may wait, before the audio thread gets to them, and are kept out of
 * any later fork. Nothing on the audio path changes and the recorder's own code is not touched. */
#define RING_BYTES 8000000u
#define PAGE 4096u
#define CHECK_EVERY 10u /* services: a ring that is ready costs one atomic operation a page */

static const struct { uint32_t address; uint8_t length; uint8_t bytes[16]; } guards[] = {
    /* Compressor::stockData, audio thread: destination = [Compressor +4] + write index * 8 */
    {0x99a84u, 12, {0x04,0x00,0x94,0xe5,0x85,0x21,0xa0,0xe1,0x83,0x01,0x80,0xe0}},
    /* Compressor::initResources: new[8000000], kept at +4 */
    {0x99b34u, 8, {0x12,0x0c,0xa0,0xe3,0x7a,0x00,0x40,0xe3}},
    {0x99b60u, 4, {0x04,0x00,0x84,0xe5}},
};
#define WRITER_COMPRESSOR 0x84u
#define COMPRESSOR_RING 4u

static int pointer(xz126_ring_read_fn read, void *context, uint32_t at, uint32_t *out)
{
    return read(context, at, out, sizeof *out) || *out < 0x10000u || (*out & 3u) ? -1 : 0;
}
int xz126_recorder_ring(xz126_ring_read_fn read, void *context, uint32_t *ring)
{
    uint32_t engine, input, writer, compressor, vtable;
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++) {
        unsigned char code[16];
        if (read(context, guards[i].address, code, guards[i].length) || memcmp(code, guards[i].bytes, guards[i].length)) return -1;
    }
    /* The same chain as recorder_state.c. */
    if (pointer(read, context, XZ126_REC_PLAY_ENGINE_CELL, &engine) ||
        pointer(read, context, engine + XZ126_REC_ENGINE_INPUT, &input) ||
        pointer(read, context, input + XZ126_REC_INPUT_WRITER, &writer) ||
        read(context, writer, &vtable, sizeof vtable) || vtable != XZ126_REC_WRITER_VTABLE ||
        pointer(read, context, writer + WRITER_COMPRESSOR, &compressor) ||
        pointer(read, context, compressor + COMPRESSOR_RING, ring)) return -1;
    return *ring > UINT32_MAX - RING_BYTES ? -1 : 0;
}
static long faults(void)
{
    struct rusage used;
#ifndef RUSAGE_THREAD
#define RUSAGE_THREAD 1
#endif
    return getrusage(RUSAGE_THREAD, &used) ? 0 : used.ru_minflt + used.ru_majflt;
}
long xz_recorder_ring_ready(void *ring, size_t bytes)
{
    uintptr_t from = (uintptr_t)ring, to = from + bytes, inside = (from + PAGE - 1) & ~(uintptr_t)(PAGE - 1);
    uintptr_t end = to & ~(uintptr_t)(PAGE - 1);
    long before = faults();
    /* Whole pages only. malloc maps a block this large on its own, 8 bytes into its first page: its first and last
       pages are the ring's too. */
    if ((from & (PAGE - 1)) == 2 * sizeof(size_t)) {
        inside = from & ~(uintptr_t)(PAGE - 1);
        end = (to + PAGE - 1) & ~(uintptr_t)(PAGE - 1);
    }
    if (inside < end)
        (void)madvise((void *)inside, end - inside, MADV_DONTFORK);
    /* A write that changes nothing. The audio thread may be recording into the ring meanwhile: when it writes the same
       word first, the exchange fails, its value stays and the page is just as ready. */
    for (uintptr_t at = (from + 3) & ~(uintptr_t)3; at + 4 <= to; at = (at & ~(uintptr_t)(PAGE - 1)) + PAGE) {
        uint32_t *word = (uint32_t *)at, value = __atomic_load_n(word, __ATOMIC_RELAXED);
        (void)__atomic_compare_exchange_n(word, &value, value, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    }
    return faults() - before;
}
#ifndef XZ_RECORDER_RING_NO_RUNTIME
static int runtime_read(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    return xz_read_memory(address, out, n);
}
void xz_recorder_ring_service(void)
{
    static uint32_t known;
    static unsigned skip, lines;
    uint32_t ring;
    if (known && ++skip < CHECK_EVERY) return;
    skip = 0;
    if (xz126_recorder_ring(runtime_read, NULL, &ring)) return; /* the player has not made its recorder yet */
    long taken = xz_recorder_ring_ready((void *)(uintptr_t)ring, RING_BYTES);
    if (ring == known && (!taken || lines >= 20u)) return;
    known = ring; lines++;
    char line[112];
    snprintf(line, sizeof line, "MASTER REC memory ready: %ld page faults taken here, not by the audio thread", taken);
    xz_log(line);
}
#endif
