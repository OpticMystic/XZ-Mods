/* SPDX-License-Identifier: MIT */
/* The mix for a deck that asks for it a frame at a time, as the stock player does with MASTER TEMPO off
   (verify_short_blocks.py). No worker and no files: the store is filled here.
     cost STATE CALLS          one-frame calls in one state (steady, held, muted, unity, windows, waits, and a deck just loaded that
                               stands: fresh, no store yet; check, its line-up not checked yet; lining, not lined up yet); counted under qemu-arm
     run SEED CALLS            random blocks, levels, jumps, reverse, pauses, parts that come and go, on two streams: one may
                               use what its last pass found (xz_oc_stream_mix_again), one never; every sample and counter is the same
     race SECONDS              the same beside a worker that takes parts away and builds them again */
#ifdef NDEBUG
#error these checks are assertions
#endif
#define _GNU_SOURCE
#include "../overcue_stream.c"
#include <assert.h>
#include <stdio.h>
#ifdef SHORT_HOOK
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define CHUNKS 96u
#define FRAMES (CHUNKS * XZ_OC_FLAT_CHUNK - 1000u)
static int16_t part(unsigned r, int64_t frame, unsigned c) { return (int16_t)((int32_t)((uint32_t)frame * 2654435761u + r * 40503u + c * 9973u) >> 19); }
static float native(int64_t frame, unsigned c) { int sum = 0; for (unsigned r = 0; r < 4; r++) sum += part(r, frame, c); return (float)sum / 32768.f; }
static int quick; /* cost: silence, and only the chunks around the playhead */
static int fill(void *context, unsigned single, int64_t first, size_t frames, int16_t *out) {
    (void)context;
    if (quick) { memset(out, 0, frames * 4); return 0; }
    for (size_t i = 0; i < frames * 2; i++) out[i] = first + (int64_t)(i / 2) < (int64_t)FRAMES ? part(single, first + (int64_t)(i / 2), i & 1) : 0;
    return 0;
}
static struct xz_oc_stream *make(int store, int owned) {
    struct xz_oc_stream *s = calloc(1, sizeof *s); assert(s);
    s->rate = s->source_rate = 44100; s->role_count = 4; s->assets.roles = 4; s->assets.frames = FRAMES; s->assets.sample_rate = 44100; s->owned = owned;
    for (unsigned r = 0; r < 4; r++) { s->assets.gain[r] = 1; s->previous_levels[r] = UINT32_C(0x3f800000); }
    s->published = s->loop_published = -1; s->loop_start = -1; s->last_position = -1; s->scale = 1; s->state = XZ_OC_READY; publish_alignment(s); s->capture_state = 3;
    if (store) {
        struct xz_oc_flat *f = xz_oc_flat_create(44100, 44100, FRAMES, 0, 4, fill, NULL); assert(f && f->direct);
        xz_oc_flat_want(f, XZ_STEM_ENGAGED, 1);
        if (quick) for (int i = 0; i < 4; i++) assert(xz_oc_flat_pass(f, 300000, 0, NULL, 0) == 1);
        else { while (xz_oc_flat_pass(f, 0, 0, NULL, 0) == 1) {} assert(xz_oc_flat_complete(f)); }
        s->flat = f;
    }
    return s;
}
static void lose(struct xz_oc_flat *f, uint32_t c) { if (f->ready[c]) { __atomic_store_n(&f->ready[c], 0, __ATOMIC_RELEASE); __atomic_sub_fetch(&f->built, 1, __ATOMIC_RELAXED); } }
static void cost(const char *state, int calls) {
    quick = 1;
    const int fresh = !strcmp(state, "fresh"), lining = !strcmp(state, "lining"), stands = fresh || lining || !strcmp(state, "check");
    struct xz_oc_stream *s = make(strcmp(state, "windows") && strcmp(state, "waits") && !fresh && !lining, 0);
    float level[4] = {1, 1, 1, 0}, pcm[2]; int64_t at = 300000;
    if (!strcmp(state, "unity") || stands) level[3] = 1;
    if (stands) { s->verify_wanted = 1; xz_oc_stream_paused(s, 1); }
    if (lining) s->capture_state = 0;
    if (!strcmp(state, "held") || !strcmp(state, "muted")) for (uint32_t c = 0; c < CHUNKS; c++) lose(s->flat, c);
    if (!strcmp(state, "muted")) level[0] = level[1] = level[2] = .5f;
    if (!strcmp(state, "windows")) {
        assert(!ensure_windows(s)); s->window[0].first = at - 9600; s->window[0].masks = 1u | 2u << 4 | 4u << 8; s->window[0].valid = 1; s->published = 0;
        for (unsigned r = 0; r < 3; r++) for (size_t i = 0; i < WINDOW * 2; i++) s->window[0].pcm[r][i] = (float)part(r, s->window[0].first + (int64_t)(i / 2), i & 1) / 32768.f;
    }
    for (int i = 0; i < calls; i++, at += !stands) {
        pcm[0] = pcm[1] = .25f;
        xz_oc_stream_mix4_trace(s, pcm, 1, at, level, NULL);
    }
    _exit(0);
}
static uint32_t dice(uint32_t *x) { *x ^= *x << 13; *x ^= *x >> 17; return *x ^= *x << 5; }
/* One player: mostly runs of short blocks with a tempo, now and then something else. */
struct hand { uint32_t x; int64_t at; float level[4]; unsigned size, back; double step, place; };
static size_t next(struct hand *h, struct xz_oc_stream *s, float *pcm) {
    const uint32_t what = dice(&h->x) % 4000;
    if (what < 6) h->place = (double)(dice(&h->x) % (FRAMES + 3000));
    else if (what < 12) h->back = !h->back;
    else if (what < 22) h->level[dice(&h->x) & 3] = (float)(dice(&h->x) % 5) / 4;
    else if (what < 26) { h->level[0] = h->level[1] = h->level[2] = h->level[3] = 1; }
    else if (what < 34) { static const unsigned sizes[] = {1, 1, 1, 1, 2, 3, 16, 64, 127, 128, 129, 512}; h->size = sizes[dice(&h->x) % 12]; }
    else if (what < 40) h->step = (double)(dice(&h->x) % 5) / 4;
    else if (what < 44) xz_oc_stream_paused(s, (int)(dice(&h->x) & 1));
    else if (what < 48) xz_oc_stream_loop_start(s, dice(&h->x) & 1 ? (int32_t)(dice(&h->x) % FRAMES) : -1);
    else if (what < 50) __atomic_store_n(&s->state, dice(&h->x) & 7 ? XZ_OC_READY : XZ_OC_ERROR, __ATOMIC_RELEASE);
    else if (what < 54) { s->verify.count = 0; s->verify_state = 0; s->verify_wanted = 1; }             /* the deck's own audio is to check the line-up */
    else if (what < 56) { s->capture.count = 0; s->capture_state = 0; h->level[0] = h->level[1] = h->level[2] = h->level[3] = 1; } /* or to find it */
    else if (what < 62) s->capture_state = 3;
    else if (what < 63) s->verify_wanted = 0;
    const size_t n = h->size;
    h->place += (h->back ? -1 : 1) * h->step * (double)n;
    if (h->place < 0) h->place = 0;
    if (h->place > FRAMES + 3000.) h->place = 0;
    h->at = (int64_t)h->place;
    for (size_t i = 0; i < n * 2; i++) pcm[i] = native(h->at + (int64_t)(i / 2), i & 1);
    return n;
}
static void run(uint32_t seed, unsigned calls) {
    static float pcm[2][1024];
    for (int kind = 0; kind < 3; kind++) {
        const int owned = kind == 1; /* 2: the store comes and goes */
        struct xz_oc_stream *s[2] = {make(1, owned), make(1, owned)}; unsigned again = 0, heard = 0, found = 0, bare = 0; struct xz_oc_flat *store[2] = {s[0]->flat, s[1]->flat};
        struct hand h[2] = {{.x = seed * 2 + 1, .size = 1, .step = 1, .level = {1, 1, 1, 0}, .place = 200000}}; h[1] = h[0];
        for (unsigned i = 0; i < calls; i++) {
            size_t n[2], mixed[2]; uint32_t count[2][9];
            for (int k = 0; k < 2; k++) {
                struct xz_oc_flat *f = store[k];
                if (kind == 2 && dice(&h[k].x) % 3000 == 0) s[k]->flat = s[k]->flat ? NULL : f;
                const uint32_t worker = dice(&h[k].x) % 3000, c = dice(&h[k].x) & 1 ? dice(&h[k].x) % CHUNKS : (uint32_t)(h[k].at / XZ_OC_FLAT_CHUNK) % CHUNKS;
                if (worker < 3) lose(f, c);
                else if (worker < 12) (void)xz_oc_flat_pass(f, h[k].at < (int64_t)FRAMES ? h[k].at : 0, 0, NULL, 0);
                n[k] = next(&h[k], s[k], pcm[k]);
                const int fast = k ? -1 : xz_oc_stream_mix_again(s[k], pcm[k], n[k], h[k].at, h[k].level);
                again += fast >= 0; if (k) s[k]->fast.kind = MIX_FULL;
                mixed[k] = fast >= 0 ? (size_t)fast : xz_oc_stream_mix4_trace(s[k], pcm[k], n[k], h[k].at, h[k].level, NULL);
                struct xz_oc_status now; xz_oc_stream_status(s[k], &now);
                const uint32_t all[9] = {now.blocks, now.misses, now.starve_runs, now.starve_last_frames, now.starve_max_frames, (uint32_t)now.starvation, (uint32_t)now.state, (uint32_t)s[k]->reverse, s[k]->request_masks};
                memcpy(count[k], all, sizeof all);
            }
            assert(n[0] == n[1] && h[0].at == h[1].at && mixed[0] == mixed[1] && !memcmp(pcm[0], pcm[1], n[0] * 8) && !memcmp(count[0], count[1], sizeof count[0]));
            assert(!memcmp(s[0]->last_output, s[1]->last_output, sizeof s[0]->last_output) && s[0]->direction_run == s[1]->direction_run && s[0]->last_position == s[1]->last_position);
            for (int c = 0; c < 2; c++) {
                const struct deck_capture *a = c ? &s[0]->capture : &s[0]->verify, *b = c ? &s[1]->capture : &s[1]->verify; int *full = c ? &s[0]->capture_state : &s[0]->verify_state;
                assert(a->count == b->count && a->runs == b->runs && a->stray == b->stray && *full == (c ? s[1]->capture_state : s[1]->verify_state));
                if (*full != 2) continue;
                assert(!memcmp(a->pcm, b->pcm, a->count * 8) && !memcmp(a->run, b->run, a->runs * sizeof *a->run)); /* what the worker would look at */
                if (c) { found++; for (int k = 0; k < 2; k++) s[k]->capture_state = 3; } else { heard++; for (int k = 0; k < 2; k++) { s[k]->verify.count = 0; s[k]->verify_state = 0; } }
            }
            assert(s[0]->wake.count == s[1]->wake.count || again); bare += !s[0]->flat;
            assert(llabs(s[0]->desired - s[1]->desired) < (long long)MIX_NEWS_FRAMES + 512); /* the worker may hear of the way a moment later */
        }
        printf("PASS %s, seed %u: %u calls the same, %u without stems, %.0f %% of them short; %u checks and %u line-ups heard\n", owned ? "decks 3/4" : kind ? "decks 1/2, a store that comes and goes" : "decks 1/2", seed, calls, s[0]->misses, 100. * again / calls, heard, found);
        assert(again > calls / (kind == 2 ? 4 : 2) && s[0]->misses > calls / 100 && heard && (owned ? !found : found) && (kind < 2) == !bare);
        for (int k = 0; k < 2; k++) { s[k]->flat = store[k]; xz_oc_stream_close(s[k]); }
    }
}
static int over; /* atomic */
static void *worker(void *context) {
    struct xz_oc_flat *f = context; uint32_t x = 77;
    while (!__atomic_load_n(&over, __ATOMIC_ACQUIRE)) { xz_oc_flat_drop(f, dice(&x) % f->segments); for (int i = 0; i < 8; i++) (void)xz_oc_flat_pass(f, (int64_t)(dice(&x) % FRAMES), 0, NULL, 0); }
    return NULL;
}
static void race(double seconds) {
    struct xz_oc_stream *s = make(1, 1); struct hand h = {.x = 5, .size = 1, .step = 1, .level = {1, 1, 0, 1}, .place = 200000};
    static float pcm[1024], was[1024]; pthread_t t; assert(!pthread_create(&t, NULL, worker, s->flat)); unsigned long mixed = 0, all = 0; const float *l = h.level; float before[4]; unsigned settled = 0;
    struct timespec from, now; clock_gettime(CLOCK_MONOTONIC, &from);
    do {
        memcpy(before, l, sizeof before); const size_t n = next(&h, s, pcm); memcpy(was, pcm, n * 8); __atomic_store_n(&s->state, XZ_OC_READY, __ATOMIC_RELEASE);
        s->deck_paused = s->pause_seen = 0; /* a paused deck holds the share every stem has */
        settled = memcmp(before, l, sizeof before) ? 0 : settled + 1;
        uint32_t force[4]; memcpy(force, s->previous_levels, sizeof force); const uint32_t blocks = s->blocks; const int starved = s->starved; xz_oc_stream_mix4_trace(s, pcm, n, h.at, l, NULL); all++;
        /* A block of the store, with no fade in it: its own stems and nothing else, whatever the worker took away meanwhile. */
        uint32_t asked[4]; memcpy(asked, l, sizeof asked); /* levels whose part is not built yet wait with the mix before them */
        if (s->blocks != blocks && settled > 2 && !memcmp(asked, force, sizeof asked) && !memcmp(asked, s->previous_levels, sizeof asked) && !starved && !s->starved && h.at + (int64_t)n <= (int64_t)FRAMES) {
            for (size_t i = 0; i < n * 2; i++) {
                double want = 0; for (unsigned r = 0; r < 4; r++) want += (double)l[r] * part(r, h.at + (int64_t)(i / 2), i & 1);
                if (fabs(pcm[i] * 32768. - want) >= .02) { fprintf(stderr, "frame %lld (+%zu of %zu): %.4f, not %.4f; the track %.4f; levels %g %g %g %g\n", (long long)h.at, i / 2, n, pcm[i] * 32768., want, was[i] * 32768., (double)l[0], (double)l[1], (double)l[2], (double)l[3]); abort(); }
            }
            mixed++;
        }
        clock_gettime(CLOCK_MONOTONIC, &now);
    } while ((double)(now.tv_sec - from.tv_sec) + (double)(now.tv_nsec - from.tv_nsec) / 1e9 < seconds);
    __atomic_store_n(&over, 1, __ATOMIC_RELEASE); pthread_join(t, NULL); xz_oc_stream_close(s);
    printf("PASS %lu of %lu blocks came from the store beside the worker, each its own stems\n", mixed, all); assert(mixed > all / 20);
}
#ifdef SHORT_HOOK /* for test_short_hook.c, which includes runtime.c */
struct xz_oc_stream *short_stream(int all) { quick = !all; return make(1, 0); }
float short_native(int64_t frame, unsigned c) { return quick ? .25f : native(frame, c); }
void short_fresh(struct xz_oc_stream *s) { s->verify_wanted = 1; s->flat = NULL; }
void short_check(struct xz_oc_stream *s) { s->verify.count = 0; s->verify_state = 0; s->verify_wanted = !s->verify_wanted; }
void short_part(struct xz_oc_stream *s, uint32_t what, int64_t at) {
    if (what < 3) lose(s->flat, (uint32_t)(at / XZ_OC_FLAT_CHUNK) % CHUNKS);
    else (void)xz_oc_flat_pass(s->flat, at < (int64_t)FRAMES ? at : 0, 0, NULL, 0);
}
#else
int main(int argc, char **argv) {
    assert(argc > 2);
    if (!strcmp(argv[1], "cost")) cost(argv[2], atoi(argv[3]));
    else if (!strcmp(argv[1], "run")) run((uint32_t)atoi(argv[2]), (unsigned)atoi(argv[3]));
    else race(atof(argv[2]));
    return 0;
}
#endif
