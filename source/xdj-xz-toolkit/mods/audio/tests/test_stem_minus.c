/* SPDX-License-Identifier: MIT */
/* A mute played as the track less the muted stem while the other stems are not decoded (verify_stem_minus.py). The store and
   the mix are the real ones; the stems are made here, loud enough that the sum of three passes full scale.
     run SEED ROUNDS      random parts of random stems there, some damaged, levels, block sizes: a muted stem is never heard, and
                          at 0 and 100 % every sample is the sum of the stems that are on, whichever way it was made
     order                what is built first, and that the rest waits for every playing deck
     sure SOURCE deck12|deck34 yes|no [converted]    whether the player may do it with this track before it plays */
#ifdef NDEBUG
#error these checks are assertions
#endif
#define _GNU_SOURCE
#include "../overcue_stream.c"
#include <assert.h>
#include <stdio.h>
#define CHUNKS 40u
#define FRAMES (CHUNKS * XZ_OC_FLAT_CHUNK - 777u)
static uint32_t dice(uint32_t *x) { *x ^= *x << 13; *x ^= *x >> 17; return *x ^= *x << 5; }
/* A clipped track in four parts: three of them alone can pass full scale. */
static int32_t part(unsigned r, int64_t frame, unsigned c) {
    uint32_t x = (uint32_t)frame * 2654435761u + c * 40503u + 1u; x ^= x >> 15;
    const int32_t a = (int32_t)(x % 24001u) - 12000, b = (int32_t)(x / 7u % 20001u) - 10000, d = (int32_t)(x / 13u % 16001u) - 8000;
    int32_t track = (int32_t)(x / 3u % 80001u) - 40000; track = track > 32767 ? 32767 : track < -32768 ? -32768 : track;
    int32_t rest = track - a - b - d; /* what does not fit 16 bits goes back into the other three, as builder/raw4_render.py does */
    const int32_t held = rest > 32767 ? 32767 : rest < -32768 ? -32768 : rest;
    const int32_t over = rest - held, third = over / 3;
    return r == 0 ? a + third : r == 1 ? held : r == 2 ? b + third : d + over - 2 * third;
}
static float track_at(int64_t frame, unsigned c) { int32_t sum = 0; for (unsigned r = 0; r < 4; r++) sum += part(r, frame, c); return frame < (int64_t)FRAMES ? (float)sum / 32768.f : .5f; }
static uint32_t spoiled[4]; /* pages (two chunks) of each stem that are damaged */
static struct xz_oc_flat *store;
static unsigned built_order[256], orders;
static int fill(void *context, unsigned r, int64_t first, size_t frames, int16_t *out) {
    (void)context;
    const uint32_t c = (uint32_t)(first / XZ_OC_FLAT_CHUNK); const int bad = spoiled[r] >> (c / 2) & 1u;
    if (orders < 256) built_order[orders++] = c * 4u + r;
    if (bad) store->marred = 1;
    for (size_t i = 0; i < frames * 2; i++) { const int32_t v = bad ? 0 : part(r, first + (int64_t)(i / 2), i & 1); assert(v >= -32768 && v <= 32767); out[i] = (int16_t)v; }
    return 0;
}
static struct xz_oc_stream *make(void) {
    struct xz_oc_stream *s = calloc(1, sizeof *s); assert(s);
    s->rate = s->source_rate = 44100; s->role_count = 4; s->assets.roles = 4; s->assets.frames = FRAMES; s->assets.sample_rate = 44100; s->owned = 1;
    for (unsigned r = 0; r < 4; r++) { s->assets.gain[r] = 1; s->previous_levels[r] = UINT32_C(0x3f800000); }
    s->published = s->loop_published = -1; s->loop_start = -1; s->last_position = -1; s->scale = 1; s->state = XZ_OC_READY; publish_alignment(s); s->capture_state = 3;
    store = xz_oc_flat_create(44100, 44100, FRAMES, 0, 4, fill, NULL); assert(store && store->direct);
    xz_oc_flat_want(store, XZ_STEM_ENGAGED, 1);
    for (uint32_t g = 0; g < store->segments; g++) { store->seg[g] = xz_stem_pool_take(store->holder); assert(store->seg[g]); store->held++; }
    s->flat = store;
    return s;
}
static void put(uint32_t c, unsigned which) { assert(!xz_oc_flat_build_some(store, c, store->seg[c / store->per_segment], which)); }
static void forget(uint32_t c) { if (xz_oc_flat_done(store, c)) store->built--; store->ready[c] = 0; }

static void run(uint32_t seed, unsigned rounds) {
    struct xz_oc_stream *s = make(); uint32_t x = seed * 2 + 1; static float pcm[1024]; unsigned long ends = 0, all = 0, less = 0, sums = 0, held = 0; double most = 0;
    float level[4] = {1, 1, 1, 1};
    for (unsigned n = 0; n < rounds; n++) {
        if (!(dice(&x) % 40)) for (unsigned r = 0; r < 4; r++) { spoiled[r] = 0; if (!(dice(&x) % 3)) spoiled[r] = dice(&x) & dice(&x) & dice(&x); for (uint32_t c = 0; c < CHUNKS && !r; c++) forget(c); }
        for (unsigned k = 0; k < 3; k++) { const uint32_t c = dice(&x) % CHUNKS; if (dice(&x) & 3) put(c, dice(&x) & 15u); else forget(c); }
        const int whole = dice(&x) % 4 != 0;
        if (!(dice(&x) % 3)) for (unsigned r = 0; r < 4; r++) level[r] = whole ? (float)(dice(&x) % 4 != 0) : (float)(dice(&x) % 8) / 7;
        __atomic_store_n(&s->minus_ok, dice(&x) % 8 != 0, __ATOMIC_RELEASE);
        int64_t at = (int64_t)(dice(&x) % (FRAMES + 200)); size_t size = dice(&x) & 1 ? 1 + dice(&x) % 3 : 1 + dice(&x) % 512;
        for (unsigned turn = 0; turn < 4; turn++, at += (int64_t)size) {
            for (size_t i = 0; i < size * 2; i++) pcm[i] = track_at(at + (int64_t)(i / 2), i & 1);
            const uint32_t blocks = s->blocks; float before[4]; memcpy(before, s->previous_levels, sizeof before); const int out = s->starved;
            xz_oc_stream_mix4_trace(s, pcm, size, at, level, NULL); all++;
            float force[4]; memcpy(force, s->previous_levels, sizeof force);
            /* A fade over the first 128 frames: what comes after it is the new mix. */
            const size_t faded = memcmp(before, force, sizeof force) || out != s->starved ? 128 : 0;
            if (s->starved) { held++; float low = 1; for (unsigned r = 0; r < 4; r++) if (force[r] < low) low = force[r]; /* the share every stem has */
                if (s->starved == XZ_OC_STARVE_HELD) for (size_t i = faded * 2; i < size * 2; i++) assert(fabsf(pcm[i] - track_at(at + (int64_t)(i / 2), i & 1) * low) < 1e-6f); continue; }
            if (s->blocks == blocks) continue;
            if (s->fast.kind != MIX_STORE) { /* a block that ends past the stems: there the share every stem has, and nothing more */
                float share = 1; for (unsigned r = 0; r < 4; r++) if (force[r] < share) share = force[r];
                for (size_t i = faded * 2; i < size * 2; i++) if (at + (int64_t)(i / 2) >= (int64_t)FRAMES) { assert(fabsf(pcm[i] - .5f * share) < 1e-6f); ends++; }
                continue;
            }
            const int minus = s->fast.need.minus != 0; less += (unsigned)minus; sums += (unsigned)!minus;
            int flat_levels = 1; float low = 1; for (unsigned r = 0; r < 4; r++) { flat_levels &= force[r] == 0 || force[r] == 1; if (force[r] < low) low = force[r]; }
            const float base = minus ? s->fast.render.source : low; /* the track's share in this mix */
            for (size_t i = faded * 2; i < size * 2; i++) {
                const int64_t f = at + (int64_t)(i / 2); const uint32_t c = (uint32_t)(f / XZ_OC_FLAT_CHUNK); double want = 0; int bad = 0;
                if (f >= (int64_t)FRAMES) { assert(fabsf(pcm[i] - .5f * low) < 1e-6f); continue; } /* past the stems: the share, nothing more */
                /* A damaged stem is silent in the store: of it only the track's share is left, which is never more than was asked for. */
                for (unsigned r = 0; r < 4; r++) {
                    const int gone = force[r] != base && spoiled[r] >> (c / 2) & 1u; bad |= gone; assert(!gone || base < force[r]);
                    want += (double)(gone ? base : force[r]) * part(r, f, i & 1);
                }
                want /= 32768; want = want > 1 ? 1 : want < -1 ? -1 : want;
                if (flat_levels && !bad) { if (pcm[i] != (float)want) fprintf(stderr, "frame %lld: %.9g, not %.9g (levels %g %g %g %g, %s)\n", (long long)f, (double)pcm[i], want, (double)force[0], (double)force[1], (double)force[2], (double)force[3], minus ? "less" : "sum"); assert(pcm[i] == (float)want); }
                else { const double off = fabs(pcm[i] - want); if (off > most) most = off; assert(off < 2e-6); }
            }
        }
    }
    printf("PASS seed %u: %lu blocks; %lu as the track less a stem, %lu as a sum, %lu held; at 0 and 100 %% the same samples, else within %.1e\n", seed, all, less, sums, held, most);
    assert(less > all / 40 && sums > all / 40 && held > all / 40 && ends);
    xz_oc_stream_close(s);
}
static void order(void) {
    struct xz_oc_stream *s = make(); const int64_t near = 10 * XZ_OC_FLAT_CHUNK + 5; const uint32_t first = 10;
    store->need = (struct xz_oc_need){7, 8, 8}; orders = 0; /* BASS muted */
    const unsigned some = (3u * 44100u + XZ_OC_FLAT_CHUNK - 1) / XZ_OC_FLAT_CHUNK + 1u;
    for (unsigned i = 0; i < some + 2; i++) assert(xz_oc_flat_build_next(store, near, 0) == 1);
    for (unsigned i = 0; i < some; i++) assert(built_order[i] == (first + i) * 4 + 3); /* the bass alone, three seconds of it */
    for (unsigned i = 0; i < 6; i++) assert(built_order[some + i] == (first + i / 3) * 4 + i % 3); /* then the others, from the playhead on */
    uint64_t lead, behind; for (uint32_t c = 0; c < CHUNKS; c++) forget(c);
    put(first, 8); xz_oc_flat_reach(store, near, 0, &lead, &behind); assert(lead > 16000 && lead < XZ_OC_FLAT_CHUNK);
    /* Its page is damaged: the muted stem would stay in the track. The sum of the others is built, there and beside it. */
    for (uint32_t c = 0; c < CHUNKS; c++) forget(c);
    spoiled[3] = 1u << 5; orders = 0;
    for (unsigned i = 0; i < 3; i++) assert(xz_oc_flat_build_next(store, near, 0) == 1);
    assert(built_order[0] == first * 4 + 3 && built_order[1] == first * 4 && built_order[2] == first * 4 + 1 && built_order[3] == first * 4 + 2 && built_order[4] == (first + 1) * 4);
    assert(xz_oc_flat_plays(store->ready[first], &store->need) && !(store->ready[first] >> 4 & 7)); spoiled[3] = 0;
    xz_oc_stream_close(s);
    puts("PASS the muted stem first, three seconds of it; the others after it, or at once where it is damaged");
}
static void sure(const char *source, int owned, int yes, int converted) {
    char error[200] = ""; struct xz_stem_media *m = xz_stem_media_open(source, owned ? XZ_STEM_MEDIA_STOCK_GRID : XZ_STEM_MEDIA_UNTRIMMED_ALL); assert(m);
    const uint64_t length = xz_stem_media_frames(m); const uint32_t rate = xz_stem_media_rate(m); xz_stem_media_close(m);
    struct xz_oc_stream *s = owned ? xz_oc_stream_open_owned(source, rate, length, XZ_STEM_MEDIA_STOCK_GRID, error, sizeof error, NULL, NULL) : xz_oc_stream_open(source, rate, error, sizeof error);
    if (!s) fprintf(stderr, "%s\n", error);
    assert(s); if (converted) xz_oc_stream_converted(s);
    if (!owned) xz_oc_stream_track_frames(s, length);
    xz_oc_stream_position(s, 0); struct xz_oc_status now; struct timespec t = {0, 5000000}; int i = 0;
    do { nanosleep(&t, NULL); xz_oc_stream_status(s, &now); assert(now.state != XZ_OC_ERROR && ++i < 4000); } while (!now.aligned_from || now.store_lead_ms < 1000);
    nanosleep(&(struct timespec){0, 100000000}, NULL);
    assert(__atomic_load_n(&s->minus_ok, __ATOMIC_ACQUIRE) == yes);
    xz_oc_stream_close(s); printf("PASS %s%s before it plays: %s\n", owned ? "decks 3/4" : "decks 1/2", converted ? ", converted by stock," : "", yes ? "the track less a stem will do" : "only the sum of the others");
}
int main(int argc, char **argv) {
    assert(argc > 1);
    if (!strcmp(argv[1], "run")) run((uint32_t)atoi(argv[2]), (unsigned)atoi(argv[3]));
    else if (!strcmp(argv[1], "order")) order();
    else sure(argv[2], !strcmp(argv[3], "deck34"), !strcmp(argv[4], "yes"), argc > 5);
    return 0;
}
