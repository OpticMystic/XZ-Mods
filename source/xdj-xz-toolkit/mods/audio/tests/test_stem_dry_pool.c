/* SPDX-License-Identifier: MIT */
/* The stem pool has nothing left while a deck below its grant needs its playhead's segment (verify_stem_dry_pool.py).
     swap    two stores share a pool that is too small for both; the one whose grant just rose jumps while the other has not
             given anything back: one pass and the playhead's segment is held, 4 s built and the next one is, and no more than that
     shed    the other store stands back: it gives back all it holds beyond its grant, and keeps its playhead
     race    a reader plays and jumps while the swaps go on: no sample is ever read through a segment's old memory */
#define _POSIX_C_SOURCE 200809L
#include "../overcue_flat.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef NDEBUG
#error these checks are assertions
#endif
#define SEGMENTS 30u
#define SEG_FRAMES ((int64_t)XZ_OC_FLAT_CHUNK * 24)
#define FRAMES ((uint64_t)(SEGMENTS * SEG_FRAMES) - 777u)

static int16_t part(int64_t n, unsigned r, unsigned c) { uint32_t x = (uint32_t)n * 8u + r * 2u + c + 0x9e3779b9u; x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; return (int16_t)(x & 0xffffu); }
static int fill(void *context, unsigned r, int64_t first, size_t frames, int16_t *out) {
    (void)context;
    for (size_t i = 0; i < frames * 2; i++) { const int64_t n = first + (int64_t)(i / 2); out[i] = n < 0 || n >= (int64_t)FRAMES ? 0 : part(n, r, i & 1u); }
    return 0;
}
static struct xz_oc_flat *make(void) {
    struct xz_oc_flat *f = xz_oc_flat_create(44100, 44100, FRAMES, 0, 4, fill, NULL);
    assert(f && f->segments == SEGMENTS && f->segment_frames == (uint64_t)SEG_FRAMES);
    return f;
}
static unsigned holds(const struct xz_oc_flat *f) { unsigned n = 0; for (uint32_t s = 0; s < f->segments; s++) n += f->seg[s] != NULL; assert(n == f->held); return n; }
/* What is marked as built is held, and is the track. */
static void sound(const struct xz_oc_flat *f) {
    unsigned built = 0;
    for (uint32_t c = 0; c < f->chunks; c++) {
        if (!f->ready[c]) continue;
        const int16_t *extent = f->seg[c / f->per_segment]; assert(extent);
        const int16_t *base = extent + (size_t)(c % f->per_segment) * f->lanes * XZ_OC_FLAT_SINGLE;
        for (unsigned r = 0; r < 4; r++) for (unsigned i = 0; i < 1000; i += 37) if (f->ready[c] >> r & 1u) assert(base[(size_t)r * XZ_OC_FLAT_SINGLE + i] == part((int64_t)c * XZ_OC_FLAT_CHUNK + i / 2, r, i & 1u));
        built += (f->ready[c] & f->all) == f->all;
    }
    assert(built == f->built); (void)holds(f);
}
static unsigned spare(void) { struct xz_stem_pool_status s; xz_stem_pool_status(&s); return s.spare; }
static void pass(struct xz_oc_flat *f, int64_t near) { assert(xz_oc_flat_pass(f, near, 0, NULL, 0) >= 0); }

/* a was granted more than half while b asked for little; now b asks for its whole track, and a has not given anything back. */
static void contended(struct xz_oc_flat *a, struct xz_oc_flat *b) {
    struct xz_stem_want little = {XZ_STEM_ENGAGED, 6, 6, 2, 0};
    xz_oc_flat_want(a, XZ_STEM_ENGAGED, 1); xz_stem_pool_want(b->holder, &little);
    for (unsigned n = 0; n < 3 * SEGMENTS; n++) { pass(a, 4 * SEG_FRAMES + 9); pass(b, 9); }
    assert(holds(a) == xz_stem_pool_grant(a->holder) && holds(b) == 6);
    xz_oc_flat_want(b, XZ_STEM_ENGAGED, 2);
    assert(holds(a) > xz_stem_pool_grant(a->holder) && holds(b) < xz_stem_pool_grant(b->holder) && !spare());
}
static void swap(void) {
    struct xz_oc_flat *a = make(), *b = make();
    contended(a, b);
    const unsigned had = holds(b), grant = xz_stem_pool_grant(b->holder); const int64_t at = 20 * SEG_FRAMES + 5 * XZ_OC_FLAT_CHUNK + 3;
    assert(!b->seg[20]);
    pass(b, at); /* a jump */
    assert(b->seg[20] && holds(b) == had); sound(b);
    assert(xz_oc_flat_covers(b, at, 512)); /* and built there in the same pass */
    unsigned passes = 1; while (!b->seg[21]) { pass(b, at); passes++; assert(b->seg[20] && holds(b) == had && passes < 16); } /* once 4 s are built */
    sound(b);
    /* What lies beyond the grant goes for what lies within it, as ever; what is within it is not given up for something nearer that is
       not the playhead's or the next: the memory for that is on its way, and each swap is 24 chunks to decode again. */
    const int64_t near = 7 * SEG_FRAMES + 3; struct xz_oc_flat *c = b;
    for (unsigned n = 0; n < 400; n++) pass(c, 9);
    for (uint32_t g = 0; g < 6; g++) assert(c->seg[g]);
    for (unsigned n = 0; n < 400; n++) pass(c, near);
    assert(c->seg[5] && c->place[5] == 8 && !c->seg[11] && c->place[11] == 5 && c->seg[7] && c->seg[8] && holds(c) == had);
    sound(b); for (unsigned n = 0; n < 400; n++) pass(b, at);
    /* Playing on to the end of the track: at every edge the next segment is held before the playhead is there. */
    for (int64_t n = at; n < (int64_t)FRAMES; n += XZ_OC_FLAT_CHUNK / 2) { pass(b, n); pass(b, n); assert(xz_oc_flat_covers(b, n, 512)); }
    sound(b);
    printf("PASS swap: %u held of %u granted and none to be had: the playhead's segment after one pass, the next after %u, nothing else moves\n", had, grant, passes);

    /* The first store stands back. */
    const unsigned most = holds(a), keep = xz_stem_pool_grant(a->holder), moves = a->drops;
    assert(xz_oc_flat_shed(a, 4 * SEG_FRAMES + 9, 0) == most - keep && holds(a) == keep && a->drops == moves + most - keep);
    assert(a->seg[4] && a->seg[5] && spare() == most - keep); sound(a);
    assert(!xz_oc_flat_shed(a, 4 * SEG_FRAMES + 9, 0)); /* at the grant there is nothing to give */
    for (unsigned n = 0; n < SEGMENTS; n++) pass(b, at);
    assert(holds(b) == grant && !spare()); sound(b);
    /* It jumped, and has not had a pass since: what it gives is never the place it is at. */
    struct xz_stem_want two = {XZ_STEM_PRELOAD, 2, 2, 1, 0}; xz_stem_pool_want(a->holder, &two);
    uint32_t last = UINT32_MAX; for (uint32_t s = 0; s < SEGMENTS; s++) if (a->seg[s]) last = s;
    assert(last < SEGMENTS - 1); xz_oc_flat_shed(a, last * SEG_FRAMES + 5, 0); assert(a->seg[last] && holds(a) == 2);
    /* No grant for a store: that is for the pass, which waits until the windows hold the playhead. */
    struct xz_stem_want none = {XZ_STEM_IDLE, 0, 0, 1, 0}; xz_stem_pool_want(a->holder, &none);
    assert(!xz_oc_flat_shed(a, last * SEG_FRAMES + 5, 0) && holds(a) == 2);
    xz_oc_flat_destroy(a); xz_oc_flat_destroy(b);
    printf("PASS shed: %u of %u given back at once, the playhead kept, the other store at its grant\n", most - keep, most);
}

static struct xz_oc_flat *shared; static int64_t playhead; static int stop; static unsigned long blocks;
static uint32_t dice(uint32_t *x) { *x ^= *x << 13; *x ^= *x >> 17; return *x ^= *x << 5; }
static void *reader(void *seedp) {
    uint32_t x = *(uint32_t *)seedp; int64_t at = 0;
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
        at = dice(&x) % 100 < 8 ? (int64_t)(dice(&x) % (FRAMES - 600)) : (at + 512) % (int64_t)(FRAMES - 600);
        __atomic_store_n(&playhead, at, __ATOMIC_RELEASE);
        /* Where it plays, and somewhere in a segment that may be on its way out. */
        for (unsigned k = 0; k < 2; k++) {
            const int64_t from = k ? (int64_t)(dice(&x) % (FRAMES - 600)) : at; const int16_t *base[XZ_OC_FLAT_BLOCK_CHUNKS];
            xz_oc_flat_enter(shared);
            if (xz_oc_flat_bases(shared, from, 512, base)) {
                for (unsigned i = 0; i < 512; i++) { const int64_t n = from + i, c0 = from / XZ_OC_FLAT_CHUNK;
                    for (unsigned r = 0; r < 4; r++) assert(base[n / XZ_OC_FLAT_CHUNK - c0][(size_t)r * XZ_OC_FLAT_SINGLE + (size_t)(n % XZ_OC_FLAT_CHUNK) * 2] == part(n, r, 0)); }
                __atomic_add_fetch(&blocks, 1, __ATOMIC_RELAXED);
            }
            xz_oc_flat_leave(shared);
        }
        struct timespec nap = {0, 50000}; nanosleep(&nap, NULL);
    }
    return NULL;
}
static void race(unsigned swaps) {
    struct xz_oc_flat *a = make(), *b = make(); contended(a, b); shared = b;
    uint32_t seed = 4711; pthread_t t; assert(!pthread_create(&t, NULL, reader, &seed));
    const uint32_t from = b->drops; const unsigned had = holds(b);
    while (b->drops - from < swaps) { pass(b, __atomic_load_n(&playhead, __ATOMIC_ACQUIRE)); assert(holds(b) == had); }
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE); pthread_join(t, NULL); sound(b);
    assert(blocks > 100); printf("PASS race: %u swaps under a reader, %lu blocks all the track's\n", swaps, blocks);
    xz_oc_flat_destroy(a); xz_oc_flat_destroy(b);
}
int main(int argc, char **argv) {
    setenv("XZ_MODS_STEM_POOL_EXTENTS", "20", 1);
    if (argc > 2 && !strcmp(argv[1], "race")) race((unsigned)atoi(argv[2])); else swap();
    return 0;
}
