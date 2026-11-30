/* SPDX-License-Identifier: MIT */
#ifndef XZ_LIVE_COMMON_H
#define XZ_LIVE_COMMON_H
/* What the live stems tests share: the stream engine itself (its store is read through the stream's own
   fields), the fixture's deck audio, and playing a stream until it is aligned or whole. */
#include "../overcue_stream.c" /* the store is read through the stream's own fields */
#include <assert.h>
#include <fcntl.h>
#include <unistd.h>
#ifdef NDEBUG
#error Live stems acceptance requires active assertions
#endif

static double lag = 29.4;
static uint32_t track_refusals;
uint32_t xz_ram_track_refusals(void) { return __atomic_load_n(&track_refusals, __ATOMIC_ACQUIRE); }
static inline void pool_empty(void) {
    struct xz_stem_pool_status pool;
    xz_stem_pool_status(&pool);
    assert(!pool.mapped && !pool.lost && !pool.spare);
}
static inline void nap(void) { struct timespec t = {0, 20000000}; nanosleep(&t, NULL); }
/* The store as a reader sees it: published once by the stream's worker. */
static inline struct xz_oc_flat *flat_of(struct xz_oc_stream *s) { return __atomic_load_n(&s->flat, __ATOMIC_SEQ_CST); }
static inline uint32_t built_of(struct xz_oc_stream *s) { struct xz_oc_flat *f = flat_of(s); return f ? __atomic_load_n(&f->built, __ATOMIC_ACQUIRE) : 0; }

/* The fixture's native audio: the prepared full mix at 1.5 times its level, `lag` deck frames late. */
static inline void native(struct xz_oc_assets *a, int64_t at, float pcm[4096]) {
    double first = (at + lag) * a->sample_rate / 44100; int64_t base = (int64_t)floor(first); int16_t raw[10000];
    assert(!xz_oc_read(&a->reference, base, 5000, raw));
    for (unsigned i = 0; i < 2048; i++) for (unsigned c = 0; c < 2; c++) {
        double t = first + i * (double)a->sample_rate / 44100 - base; size_t k = (size_t)t; double f = t - k;
        pcm[i * 2 + c] = (float)((raw[k * 2 + c] * (1 - f) + raw[(k + 1) * 2 + c] * f) / 32768 * 1.5);
    }
}
/* RMS distance between a mixed block and the given singles at 1.5 times their level, ramp excluded. */
static inline double distance(struct xz_oc_assets *a, int64_t at, const float pcm[4096], unsigned mask) {
    double first = (at + lag) * a->sample_rate / 44100; int64_t base = (int64_t)floor(first); int16_t raw[10000], sum[10000] = {0};
    for (unsigned r = 0; r < 3; r++) if (mask & (1u << r)) {
        assert(!xz_oc_read(&a->role[r], base, 5000, raw));
        for (unsigned i = 0; i < 10000; i++) sum[i] = (int16_t)(sum[i] + raw[i]);
    }
    double total = 0;
    for (unsigned i = 160; i < 2048; i++) for (unsigned c = 0; c < 2; c++) {
        double t = first + i * (double)a->sample_rate / 44100 - base; size_t k = (size_t)t; double f = t - k;
        double delta = pcm[i * 2 + c] - (sum[k * 2 + c] * (1 - f) + sum[(k + 1) * 2 + c] * f) / 32768 * 1.5;
        total += delta * delta;
    }
    return sqrt(total / (1888 * 2));
}
/* Plays unity blocks at the alignment positions until the stream is aligned; then until `done` holds. */
static inline void play(struct xz_oc_stream *s, struct xz_oc_assets *a, int (*done)(struct xz_oc_stream *), unsigned limit) {
    float pcm[4096]; const float unity[3] = {1, 1, 1};
    for (unsigned attempt = 0; attempt < limit; attempt++) {
        int64_t position = 10000 + (attempt % 8) * 3000; native(a, position, pcm);
        for (unsigned chunk = 0; chunk < 2048; chunk += 64) xz_oc_stream_mix(s, pcm + chunk * 2, 64, position + chunk, unity);
        nap();
        if (done(s)) return;
    }
    assert(!"the stream did not get there in time");
}
static inline int aligned(struct xz_oc_stream *s) { return __atomic_load_n(&s->capture_state, __ATOMIC_ACQUIRE) == 3; }
static inline int complete(struct xz_oc_stream *s) {
    struct xz_oc_status status; xz_oc_stream_status(s, &status);
    return status.state == XZ_OC_READY && status.flat_chunks && status.flat_built == status.flat_chunks;
}
/* The store's valid samples, chunk after chunk, single after single. */
static inline int16_t *snapshot(struct xz_oc_stream *s, size_t *samples) {
    struct xz_oc_flat *f = flat_of(s); assert(f && xz_oc_flat_complete(f));
    int16_t *copy = malloc((size_t)f->frames * 2 * 3 * sizeof(int16_t)), *out = copy; assert(copy);
    xz_oc_flat_enter(f);
    for (uint32_t c = 0; c < f->chunks; c++) {
        const int16_t *base = xz_oc_flat_chunk(f, c); assert(base);
        uint64_t begin = (uint64_t)c * XZ_OC_FLAT_CHUNK, end = begin + XZ_OC_FLAT_CHUNK; if (end > f->frames) end = f->frames;
        for (unsigned r = 0; r < 3; r++) { memcpy(out, base + (size_t)r * XZ_OC_FLAT_SINGLE, (size_t)(end - begin) * 2 * sizeof(int16_t)); out += (end - begin) * 2; }
    }
    xz_oc_flat_leave(f);
    *samples = (size_t)(out - copy);
    return copy;
}
/* Muted stems at `position`: 1 when the block came back as the untouched full mix. */
static inline int full_mix(struct xz_oc_stream *s, struct xz_oc_assets *a, int64_t position) {
    float pcm[4096], before[4096]; const float mute[3] = {0, 0, 0};
    native(a, position, pcm); xz_oc_stream_mix(s, pcm, 2048, position, mute);          /* may carry the 128-frame ramp */
    native(a, position + 2048, pcm); memcpy(before, pcm, sizeof(pcm));
    xz_oc_stream_mix(s, pcm, 2048, position + 2048, mute);
    return !memcmp(pcm, before, sizeof(pcm));
}
#endif
