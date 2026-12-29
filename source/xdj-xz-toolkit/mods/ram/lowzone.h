/* SPDX-License-Identifier: MIT */
#ifndef XZ_RAM_LOWZONE_H
#define XZ_RAM_LOWZONE_H
/* The XZ kernel splits user and kernel space at 2 GiB and places every unhinted
 * mapping upward from 0x2aaab000. About a hundred native 8 MiB thread stacks
 * live there, which leaves 40-180 MiB free. MODS bulk mappings in that range
 * exhausted it: the player exited with std::bad_alloc and stem workers failed
 * with EAGAIN. The kernel never chooses the range between the brk heap and
 * 0x2aaab000 on its own, so bulk MODS mappings ask for it by address and keep
 * the kernel's own choice as the fallback. The floor leaves the heap room to
 * double (it ends near 73 MiB with four decks and two stem tracks loaded); the
 * ceiling is the base address the runtime library is linked at.
 * Mappings start on a 1 MiB step. On a 4 MiB step sixteen 1.5 MiB buffers took
 * 64 MiB of the zone, and the second deck's stem store had no room (r42). */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#define XZ_LOWZONE_FLOOR 0x0a000000u
#define XZ_LOWZONE_CEILING 0x26000000u
#define XZ_LOWZONE_STEP 0x00100000u
/* Stem stores stay below this line. The 112 MiB above it are for what a deck needs first: the RAM copies of the
 * tracks of DECKS 1/2 (up to 64 MiB each; those of DECKS 3/4 are not mapped, ram/file.c) and the stream buffers. */
#define XZ_LOWZONE_STORE_CEILING (XZ_LOWZONE_CEILING - 0x07000000u)
static inline int xz_lowzone_contains(const void *address) {
    return (uintptr_t)address >= XZ_LOWZONE_FLOOR && (uintptr_t)address < XZ_LOWZONE_CEILING;
}
#if defined(__linux__)
#include <sys/mman.h>
#include <sys/types.h>
static inline void *xz_lowzone_mmap(size_t bytes, int protection, int flags, int fd, off_t offset) {
#if defined(__arm__) && defined(__linux__)
    size_t span = (bytes + 0xfffu) & ~(size_t)0xfffu;
    if (span && span <= XZ_LOWZONE_CEILING - XZ_LOWZONE_FLOOR)
        for (uintptr_t at = (XZ_LOWZONE_CEILING - span) & ~(uintptr_t)(XZ_LOWZONE_STEP - 1);
             at >= XZ_LOWZONE_FLOOR; at -= XZ_LOWZONE_STEP) {
            void *map = mmap((void *)at, bytes, protection, flags, fd, offset);
            if (map == (void *)at) return map;
            if (map != MAP_FAILED) munmap(map, bytes);
        }
#endif
    return mmap(NULL, bytes, protection, flags, fd, offset);
}
/* The same zone from the floor upward, for the few very large mappings (a whole-track stem store is three of
 * about 50 MiB). Everything else is placed from the ceiling downward, so the two kinds do not cut each other's
 * free room into pieces: on r40 the zone had 117 MiB free and no gap above 20 MiB, and the second deck's store
 * had nowhere to go. MAP_FAILED when the zone has no room below XZ_LOWZONE_STORE_CEILING: there is no fall-back
 * to the kernel's own choice, which on the unit is the player's crowded region. */
static inline void *xz_lowzone_mmap_low(size_t bytes, int protection, int flags, int fd, off_t offset) {
#if defined(__arm__) && defined(__linux__)
    size_t span = (bytes + 0xfffu) & ~(size_t)0xfffu;
    if (span && span <= XZ_LOWZONE_STORE_CEILING - XZ_LOWZONE_FLOOR)
        for (uintptr_t at = XZ_LOWZONE_FLOOR; at + span <= XZ_LOWZONE_STORE_CEILING; at += XZ_LOWZONE_STEP) {
            void *map = mmap((void *)at, bytes, protection, flags, fd, offset);
            if (map == (void *)at) return map;
            if (map != MAP_FAILED) munmap(map, bytes);
        }
    return MAP_FAILED;
#else
    return mmap(NULL, bytes, protection, flags, fd, offset);
#endif
}
#endif
/* Pinning and releasing a large mapping from a background worker.
 *
 * mlock, munlock and munmap hold the process's memory-map lock for their whole range: 2560 pages for a 10 MiB
 * track, 22000 for a stem set. MODS workers run at idle or normal priority, so the scheduler can take the
 * processor away while one holds that lock. Every thread that then faults a page or maps memory waits behind
 * it: the display thread and both DECK 3/4 players stalled together for about 300 ms (a display hitch and a
 * quarter-second dropout). These helpers work in pieces of 512 KiB, a millisecond or less each, sleep between
 * them, and nothing takes the processor away during one: until 2026-12-29 they ran at the lowest real-time priority,
 * on core 0 behind the threads of the mixer, the jogs and the user interface, and stock's audio thread, at the
 * first use of new memory, waited 38 ms for one. So a piece runs above all of those (FIFO 98; only the audio
 * thread has 99) on core 1, which has the display and no audio. The worker returns to its own place at the end. */
#if defined(__arm__) && defined(__linux__)
#include <sched.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#define XZ_LOWZONE_PIECE 0x00080000u
#define XZ_LOWZONE_PRIORITY 98
struct xz_lowzone_prompt { int policy, raised, moved; unsigned long cores; struct sched_param parameter; };
static inline void xz_lowzone_prompt_begin(struct xz_lowzone_prompt *p) {
    const unsigned long display = 1ul << 1;
    p->raised = p->moved = 0;
    p->policy = sched_getscheduler(0);
    if (p->policy < 0 || p->policy == SCHED_FIFO || p->policy == SCHED_RR || sched_getparam(0, &p->parameter)) return;
    /* Urgent before it goes to the display's core, and until it has left: with its own priority there the worker gets no
     * turn for 100 to 250 ms (xz_thread.c), and so cannot make the next call. */
    struct sched_param prompt = {.sched_priority = XZ_LOWZONE_PRIORITY}, lowest = {.sched_priority = 1};
    const int known = syscall(SYS_sched_getaffinity, 0, sizeof p->cores, &p->cores) > 0;
    p->raised = !sched_setscheduler(0, SCHED_FIFO, &prompt);
    p->moved = p->raised && known && !syscall(SYS_sched_setaffinity, 0, sizeof display, &display);
    /* No work on another core at that priority: core 3 has the audio, core 2 DECK 3/4. */
    if (p->raised && !p->moved) sched_setscheduler(0, SCHED_FIFO, &lowest);
}
static inline void xz_lowzone_prompt_end(const struct xz_lowzone_prompt *p) {
    if (p->moved) syscall(SYS_sched_setaffinity, 0, sizeof p->cores, &p->cores);
    if (p->raised) sched_setscheduler(0, p->policy, &p->parameter);
}
static inline void xz_lowzone_rest(void) { struct timespec nap = {0, 500000}; nanosleep(&nap, NULL); }
static inline int xz_lowzone_mlock(void *address, size_t bytes) {
    struct xz_lowzone_prompt prompt;
    int result = 0;
    xz_lowzone_prompt_begin(&prompt);
    for (size_t at = 0; at < bytes && !result; at += XZ_LOWZONE_PIECE) {
        size_t piece = bytes - at < XZ_LOWZONE_PIECE ? bytes - at : XZ_LOWZONE_PIECE;
        result = mlock((char *)address + at, piece);
        xz_lowzone_rest();
    }
    xz_lowzone_prompt_end(&prompt);
    return result;
}
static inline void xz_lowzone_release(void *address, size_t bytes) {
    struct xz_lowzone_prompt prompt;
    if (!address) return;
    xz_lowzone_prompt_begin(&prompt);
    for (size_t at = 0; at < bytes; at += XZ_LOWZONE_PIECE) {
        size_t piece = bytes - at < XZ_LOWZONE_PIECE ? bytes - at : XZ_LOWZONE_PIECE;
        munlock((char *)address + at, piece);
        munmap((char *)address + at, piece);
        xz_lowzone_rest();
    }
    xz_lowzone_prompt_end(&prompt);
}
#elif defined(__linux__)
static inline int xz_lowzone_mlock(void *address, size_t bytes) { return mlock(address, bytes); }
static inline void xz_lowzone_release(void *address, size_t bytes) { if (address) { munlock(address, bytes); munmap(address, bytes); } }
#endif
#if defined(__arm__) && defined(__linux__)
static inline void *xz_lowzone_alloc(size_t bytes) {
    void *map = xz_lowzone_mmap(bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED) return NULL;
    if (!xz_lowzone_contains(map)) { munmap(map, bytes); return NULL; }
    return map;
}
static inline void xz_lowzone_free(void *map, size_t bytes) {
    if (map) munmap(map, bytes);
}
#else
/* Host builds keep the heap so sanitizers still see every buffer bound. */
static inline void *xz_lowzone_alloc(size_t bytes) { return malloc(bytes); }
static inline void xz_lowzone_free(void *map, size_t bytes) { (void)bytes; free(map); }
#endif
#endif
