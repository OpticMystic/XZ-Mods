/* SPDX-License-Identifier: MIT */
/* audio/stem_pool.c as built for the unit: every page of an extent is locked in memory before a deck gets it, and unlocked
   when it goes back. Built for ARM and run under qemu by verify_stem_pool_locked.py; the locks are a model. */
#undef NDEBUG
#define _GNU_SOURCE
#include <assert.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#define PIECES 16u
static struct { uintptr_t at; size_t bytes; } piece[PIECES];
static unsigned pieces, longest, refuse;
static int model_lock(const void *at, size_t bytes)
{
    if (refuse) return -1;
    assert(pieces < PIECES);
    piece[pieces].at = (uintptr_t)at; piece[pieces++].bytes = bytes;
    if (bytes > longest) longest = (unsigned)bytes;
    return 0;
}
static int model_unlock(const void *at, size_t bytes)
{
    for (unsigned i = 0; i < pieces; i++)
        if (piece[i].at == (uintptr_t)at && piece[i].bytes == bytes) { piece[i] = piece[--pieces]; break; }
    return 0;
}
#define mlock model_lock
#define munlock model_unlock
#include "../stem_pool.c"
#undef mlock
#undef munlock
static size_t locked(const void *map)
{
    size_t sum = 0;
    for (unsigned i = 0; i < pieces; i++)
        if (piece[i].at >= (uintptr_t)map && piece[i].at + piece[i].bytes <= (uintptr_t)map + XZ_STEM_EXTENT_BYTES) sum += piece[i].bytes;
    return sum;
}
int main(void)
{
    const struct xz_stem_want one = {.klass = XZ_STEM_ENGAGED, .need = 1, .floor = 1, .order = 1};
    for (refuse = 0; refuse < 2; refuse++) {
        const int holder = xz_stem_pool_join();
        assert(holder >= 0);
        xz_stem_pool_want(holder, &one);
        /* The pool's helper thread asks the system: the first answer is "not yet", and no refusal. */
        unsigned char *map = NULL;
        for (unsigned tries = 0; !map && tries < 2000; tries++) {
            map = xz_stem_pool_take(holder); assert(!xz_stem_pool_refusal());
            if (!map) { struct timespec nap = {0, 5000000}; nanosleep(&nap, NULL); }
        }
        assert(map);
        /* A lock that the system refuses costs no stems. */
        assert(locked(map) == (refuse ? 0u : XZ_STEM_EXTENT_BYTES));
        assert(longest <= 0x80000u); /* any other thread's fault waits for one piece at most */
        map[0] = 1; map[XZ_STEM_EXTENT_BYTES - 1u] = 2;
        xz_stem_pool_want(holder, &(struct xz_stem_want){0});
        xz_stem_pool_give(holder, map);
        xz_stem_pool_leave(holder);
        struct xz_stem_pool_status s; /* and the helper gives it back: at once, where nothing says there is room to keep it */
        for (unsigned tries = 0; tries < 2000; tries++) {
            xz_stem_pool_status(&s); if (!s.mapped && !__atomic_load_n(&pieces, __ATOMIC_ACQUIRE)) break; /* unlocked after it left the table */
            struct timespec nap = {0, 5000000}; nanosleep(&nap, NULL);
        }
        assert(!s.mapped && !pieces);
    }
    puts("PASS stem memory is locked, in short pieces, before a deck uses it");
    return 0;
}
