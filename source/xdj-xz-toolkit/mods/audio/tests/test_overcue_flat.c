/* SPDX-License-Identifier: MIT */
/* Stem store: the resampler and build order on their own ("kernel"), and through a real stream
 * ("stream <source> [lag]"): once the store is built, a selection or a position never used before is mixed
 * on the very next block, with no miss and no starvation. "yield <source>": a store whose grant falls to nothing
 * hands the playhead to the windows without a starved block, and a closed stream leaves the pool empty.
 * "gone-whole|gone-bubble|gone-none <source> <stick/>": the stick under <stick/> goes (USB STOP); a whole store plays
 * on with its files closed, a bubble or windows end the stems through the ramp, and no file stays open on the stick. */
#define _POSIX_C_SOURCE 200809L
#include "../overcue.h"
#include "../overcue_flat.h"
#include <assert.h>
#include <dirent.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef NDEBUG
#error Overcue acceptance requires active assertions
#endif
#define PI 3.14159265358979323846
struct tone { double hz, amplitude; uint32_t rate; uint64_t frames; };
static int tone_read(void *context, unsigned single, int64_t first, size_t frames, int16_t *stereo) {
    const struct tone *t = context;
    for (size_t i = 0; i < frames; i++) {
        int64_t n = first + (int64_t)i;
        int16_t value = n < 0 || (uint64_t)n >= t->frames ? 0 :
            (int16_t)lrint(t->amplitude * sin(2 * PI * t->hz * (double)n / t->rate + single));
        stereo[i * 2] = value; stereo[i * 2 + 1] = (int16_t)-value;
    }
    return 0;
}
/* Sample of a built store at deck frame i, through the chunk base a reader would use. */
static int16_t stored(const struct xz_oc_flat *f, unsigned single, uint64_t i, unsigned channel) {
    const int16_t *base = xz_oc_flat_chunk(f, i / XZ_OC_FLAT_CHUNK);
    assert(base);
    return base[single * XZ_OC_FLAT_SINGLE + (i % XZ_OC_FLAT_CHUNK) * 2 + channel];
}
/* The store alone in the pool asks for the whole track; these tracks are one segment. */
static struct xz_oc_flat *whole(struct xz_oc_flat *f) {
    assert(f && f->segments == 1);
    xz_oc_flat_want(f, XZ_STEM_PRELOAD, 1);
    return f;
}
/* RMS error of single 0 against the ideal resampled tone, as a share of the amplitude. */
static double tone_error(uint32_t deck_rate, uint32_t stem_rate, double offset, double hz, int expect_direct) {
    struct tone t = {hz, 20000, stem_rate, (uint64_t)stem_rate * 3};
    struct xz_oc_flat *f = whole(xz_oc_flat_create(deck_rate, stem_rate, t.frames, offset, 3, tone_read, &t));
    assert(f->direct == expect_direct);
    while (xz_oc_flat_pass(f, 0, 0, NULL, 0) == 1) {}
    assert(xz_oc_flat_complete(f) && xz_oc_flat_covers(f, 0, (size_t)f->frames));
    double sum = 0; uint64_t count = 0;
    for (uint64_t i = 2000; i + 2000 < f->frames; i++) {
        double at = ((double)i + offset) * stem_rate / deck_rate, ideal = t.amplitude * sin(2 * PI * hz * at / stem_rate);
        double left = stored(f, 0, i, 0) - ideal, right = stored(f, 0, i, 1) + ideal;
        sum += left * left + right * right; count += 2;
    }
    xz_oc_flat_destroy(f);
    return sqrt(sum / (double)count) / t.amplitude;
}
static void kernel(void) {
    const double audible[] = {1000, 10000, 15000};
    for (unsigned i = 0; i < 3; i++) {
        double down = tone_error(44100, 96000, 29.4, audible[i], 0), same = tone_error(44100, 44100, 29.4, audible[i], 0);
        printf("tone %5.0f Hz: 96k->44.1k error %.5f, 44.1k shifted 0.4 frame error %.5f\n", audible[i], down, same);
        assert(down < 0.003 && same < 0.003);
    }
    /* A 30 kHz tone cannot exist at 44.1 kHz: it must be removed, not folded back into the audible band. */
    struct tone high = {30000, 20000, 96000, 96000u * 3};
    struct xz_oc_flat *f = whole(xz_oc_flat_create(44100, 96000, high.frames, 0, 3, tone_read, &high));
    while (xz_oc_flat_pass(f, 0, 0, NULL, 0) == 1) {}
    double energy = 0;
    for (uint64_t i = 2000; i + 2000 < f->frames; i++) energy += (double)stored(f, 0, i, 0) * stored(f, 0, i, 0);
    double leak = sqrt(energy / (double)(f->frames - 4000)) / high.amplitude;
    printf("30 kHz tone left after 96k->44.1k: %.6f of its level\n", leak);
    assert(leak < 0.001);
    xz_oc_flat_destroy(f);
    /* Same rate and a whole-frame shift: the stored samples are the decoded ones. */
    assert(tone_error(44100, 44100, 30.0, 16000, 1) < 0.00005);
    /* The chunk at the playhead is built first, then the ones ahead, then the ones behind. */
    struct tone low = {440, 9000, 44100, 44100u * 8};
    f = whole(xz_oc_flat_create(44100, 44100, low.frames, 0, 3, tone_read, &low));
    assert(f->chunks > 8);
    int64_t playhead = (int64_t)5 * XZ_OC_FLAT_CHUNK + 10;
    assert(!xz_oc_flat_covers(f, playhead, 512) && xz_oc_flat_pass(f, playhead, 0, NULL, 0) == 1);
    assert(xz_oc_flat_covers(f, playhead, 512) && f->ready[5] && !f->ready[4] && !f->ready[6] && f->built == 1);
    assert(!xz_oc_flat_covers(f, playhead, XZ_OC_FLAT_CHUNK));
    assert(xz_oc_flat_pass(f, playhead, 0, NULL, 0) == 1 && f->ready[6] && !f->ready[4]);
    unsigned steps = 2;
    while (xz_oc_flat_pass(f, playhead, 0, NULL, 0) == 1) steps++;
    assert(steps == f->chunks && xz_oc_flat_complete(f) && !xz_oc_flat_pass(f, playhead, 0, NULL, 0));
    assert(xz_oc_flat_covers(f, (int64_t)f->frames + 50, 64) && !xz_oc_flat_covers(f, -1, 64));
    xz_oc_flat_destroy(f);
    /* No length limit any more: a track longer than the pool holds gets a bubble. Twenty minutes need 101 segments. */
    assert(xz_oc_flat_need(44100, 96000, (uint64_t)96000 * 60 * 20, 0) == 101 && xz_oc_flat_need(44100, 96000, (uint64_t)96000 * 60 * 4, 0) == 21);
    /* Multi-segment build order: playhead near the end of segment 0 (chunk 30) builds ahead across held segments
       for XZ_OC_FLAT_AHEAD_S (30 s = 81 chunks at 44.1 kHz: chunks 30..110 across segments 0..3) BEFORE filling
       chunk 29 behind the playhead inside segment 0. */
    {
        struct tone long_t = {440, 9000, 44100, (uint64_t)XZ_OC_FLAT_SEGMENT_FRAMES * 5};
        f = xz_oc_flat_create(44100, 44100, long_t.frames, 0, 3, tone_read, &long_t);
        assert(f && f->segments == 5 && f->chunks == 160);
        xz_oc_flat_want(f, XZ_STEM_ENGAGED, 1);
        int64_t near_end = (int64_t)30 * XZ_OC_FLAT_CHUNK + 100;
        /* Slide in all 5 segments first, then watch the exact build order. */
        xz_oc_flat_rank(f, near_end, 0, NULL, 0, f->rank, f->place);
        for (unsigned i = 0; i < 5; i++) xz_oc_flat_slide(f, 5, 0);
        assert(f->held == 5);
        uint32_t ahead = (uint32_t)(((uint64_t)XZ_OC_FLAT_AHEAD_S * 44100u + XZ_OC_FLAT_CHUNK - 1) / XZ_OC_FLAT_CHUNK);
        assert(ahead == 81u);
        for (uint32_t k = 0; k < ahead; k++) {
            assert(xz_oc_flat_build_next(f, near_end, 0) == 1);
            assert(f->ready[30 + k] && !f->ready[29]);
        }
        /* Once the 30 s forward lead (chunks 30..110) is built, behind-playhead chunk 29 in segment 0 builds next. */
        assert(xz_oc_flat_build_next(f, near_end, 0) == 1 && f->ready[29]);
        xz_oc_flat_destroy(f);
    }
    /* Reverse play near the start of segment 1 (chunk 33): crosses into segment 0 (33, 32, 31, ..., 0) BEFORE chunk 34. */
    {
        struct tone long_t = {440, 9000, 44100, (uint64_t)XZ_OC_FLAT_SEGMENT_FRAMES * 3};
        f = xz_oc_flat_create(44100, 44100, long_t.frames, 0, 3, tone_read, &long_t);
        assert(f && f->segments == 3);
        xz_oc_flat_want(f, XZ_STEM_ENGAGED, 1);
        int64_t near_start = (int64_t)33 * XZ_OC_FLAT_CHUNK + 100;
        xz_oc_flat_rank(f, near_start, 1, NULL, 0, f->rank, f->place);
        for (unsigned i = 0; i < 3; i++) xz_oc_flat_slide(f, 3, 0);
        for (uint32_t k = 0; k <= 33; k++) {
            assert(xz_oc_flat_build_next(f, near_start, 1) == 1);
            assert(f->ready[33 - k] && !f->ready[34]);
        }
        assert(xz_oc_flat_build_next(f, near_start, 1) == 1 && f->ready[34]);
        xz_oc_flat_destroy(f);
    }
    /* Unheld future segments are skipped cleanly, and unavailable live chunks ahead fall through to available chunks behind. */
    {
        struct tone long_t = {440, 9000, 44100, (uint64_t)XZ_OC_FLAT_SEGMENT_FRAMES * 4};
        f = xz_oc_flat_create(44100, 44100, long_t.frames, 0, 3, tone_read, &long_t);
        assert(f && f->segments == 4);
        xz_oc_flat_want(f, XZ_STEM_ENGAGED, 1);
        int64_t near_end = (int64_t)30 * XZ_OC_FLAT_CHUNK + 100;
        xz_oc_flat_rank(f, near_end, 0, NULL, 0, f->rank, f->place);
        /* Only hold segments 0 and 1 (bubble of 2). */
        for (unsigned i = 0; i < 2; i++) xz_oc_flat_slide(f, 2, 0);
        assert(f->held == 2 && f->seg[0] && f->seg[1] && !f->seg[2]);
        /* Chunks 30..63 (all held chunks ahead) build before 29. */
        for (uint32_t c = 30; c < 64; c++) {
            assert(xz_oc_flat_build_next(f, near_end, 0) == 1 && f->ready[c] && !f->ready[29]);
        }
        /* Next builds chunk 29 in segment 0 cleanly. */
        assert(xz_oc_flat_build_next(f, near_end, 0) == 1 && f->ready[29]);
        xz_oc_flat_destroy(f);
    }
    /* At every edge of a track longer than its grant the next segment in the playing direction is held before the playhead
       arrives. With a margin (decks 1 and 2 with an OverCue set, until 2026-12-28) the last segment in the playing direction
       was taken only once the playhead was inside it: nothing lies beyond it to push the segments behind down the ranking. */
    {
        static const unsigned sizes[][2] = {{5, 3}, {9, 8}, {12, 8}, {31, 14}, {31, 28}}; /* segments, granted */
        for (unsigned k = 0; k < sizeof sizes / sizeof *sizes; k++) for (int reverse = 0; reverse < 2; reverse++) {
                unsigned segments = sizes[k][0], grant = sizes[k][1], late = 0;
                struct tone long_t = {440, 9000, 44100, (uint64_t)XZ_OC_FLAT_SEGMENT_FRAMES * segments};
                f = xz_oc_flat_create(44100, 44100, long_t.frames, 0, 3, tone_read, &long_t);
                assert(f && f->segments == segments);
                xz_oc_flat_want(f, XZ_STEM_ENGAGED, 1);
                const int32_t anchors[2] = {0, (int32_t)(XZ_OC_FLAT_SEGMENT_FRAMES * (segments / 2) + 7)};
                for (unsigned step = 0; step < segments; step++) {
                    unsigned at = reverse ? segments - 1 - step : step;
                    int64_t near = (int64_t)at * XZ_OC_FLAT_SEGMENT_FRAMES + 100;
                    if (step && !f->seg[at]) late++;
                    /* The passes of a worker while the deck plays through this segment. */
                    for (unsigned pass = 0; pass < (step ? 6u : grant); pass++) {
                        xz_oc_flat_rank(f, near, reverse, anchors, 2, f->rank, f->place);
                        xz_oc_flat_slide(f, grant, 0);
                    }
                    assert(f->held == grant && f->seg[at]);
                }
                assert(late == 0 && f->drops <= segments);
                /* Rocking across an edge swaps nothing after the first crossings, with or without the margin, in a
                   grant a stream is given (XZ_OC_FLAT_FLOOR and up; three segments cannot hold both sides of an edge,
                   the segments after them and an anchor). */
                uint32_t drops = 0;
                for (unsigned turn = 0; turn < 12; turn++) {
                    unsigned at = segments / 2 + (turn & 1u);
                    int64_t near = (int64_t)at * XZ_OC_FLAT_SEGMENT_FRAMES + 100;
                    for (unsigned pass = 0; pass < 6; pass++) {
                        xz_oc_flat_rank(f, near, 0, anchors, 2, f->rank, f->place);
                        xz_oc_flat_slide(f, grant, 0);
                    }
                    if (turn == 5) drops = f->drops;
                }
                assert(f->drops == drops || grant < XZ_OC_FLAT_FLOOR);
                xz_oc_flat_destroy(f);
            }
        /* Minimum grant (grant == 2): the next segment at place 1 still preloads
           before crossing every segment boundary. */
        for (int reverse = 0; reverse < 2; reverse++) {
            unsigned segments = 6, grant = XZ_OC_FLAT_MIN_GRANT, late = 0;
            struct tone long_t = {440, 9000, 44100, (uint64_t)XZ_OC_FLAT_SEGMENT_FRAMES * segments};
            f = xz_oc_flat_create(44100, 44100, long_t.frames, 0, 3, tone_read, &long_t);
            assert(f && f->segments == segments);
            xz_oc_flat_want(f, XZ_STEM_ENGAGED, 1);
            const int32_t anchors[1] = {0};
            for (unsigned step = 0; step < segments; step++) {
                unsigned at = reverse ? segments - 1 - step : step;
                int64_t near = (int64_t)at * XZ_OC_FLAT_SEGMENT_FRAMES + 100;
                if (step && !f->seg[at]) late++;
                for (unsigned pass = 0; pass < (step ? 6u : grant); pass++) {
                    xz_oc_flat_rank(f, near, reverse, anchors, 1, f->rank, f->place);
                    xz_oc_flat_slide(f, grant, 0);
                }
                assert(f->held == grant && f->seg[at]);
            }
            assert(late == 0 && f->drops <= segments);
            xz_oc_flat_destroy(f);
        }
    }
    /* Hot cues all over a track longer than the grant, in both layouts. The playhead's first seconds come first, then the
       first three seconds at every cue, of what the deck plays, and only then the rest; a cue set later is there too. */
    for (unsigned singles = 3; singles < 5; singles++) for (int muted = 0; muted < 2; muted++) {
        enum { SEGMENTS = 40, CUES = 8 };
        const int64_t segment = (int64_t)(XZ_OC_FLAT_EXTENT_LANES / singles) * XZ_OC_FLAT_CHUNK, near = 20 * segment + 3 * XZ_OC_FLAT_CHUNK;
        struct tone long_t = {440, 9000, 44100, (uint64_t)segment * SEGMENTS};
        f = xz_oc_flat_create(44100, 44100, long_t.frames, 0, singles, tone_read, &long_t);
        assert(f && f->segments == SEGMENTS);
        if (muted) f->need = (struct xz_oc_need){(uint8_t)(f->all & ~4u), 4, 4}; /* the track less a stem */
        int32_t cue[CUES + 1];
        for (int i = 0; i < CUES; i++) cue[i] = (int32_t)(segment * (4 * i + 2) + segment / 2 + i); /* the middle of a segment each */
        cue[CUES] = 0;
        /* The pool: the deck is alone and asks for what it needs, in a pool of so many. */
        const unsigned grant = 14;
        f->wish = 0; xz_oc_flat_take_anchors(f, cue, CUES + 1);
        assert(f->wish == 4 + CUES + 1);
        xz_oc_flat_want(f, XZ_STEM_ENGAGED, 1);
        unsigned built = 0, playhead_at = 0, cues_at = 0;
        for (;; built++) {
            xz_oc_flat_rank(f, near, 0, cue, CUES + 1, f->rank, f->place);
            for (unsigned i = 0; i < grant; i++) xz_oc_flat_slide(f, grant, 0);
            uint64_t lead, behind;
            xz_oc_flat_reach(f, near, 0, &lead, &behind);
            if (!playhead_at && lead >= 44100u * 3u) playhead_at = built;
            unsigned there = 0;
            for (int i = 0; i <= CUES; i++) there += (unsigned)xz_oc_flat_covers_for(f, cue[i], 44100 * 3, &f->need);
            if (there && !playhead_at) assert(!"a cue before the playhead");
            if (there == CUES + 1) { cues_at = built; break; }
            assert(xz_oc_flat_build_next(f, near, 0) == 1);
        }
        const unsigned chunks = 3 * 44100 / XZ_OC_FLAT_CHUNK + 3; /* three seconds and an edge at either end */
        printf("  %u stems%s: the playhead after %u steps, %u cues after %u, a whole segment each would be %u\n", singles,
               muted ? ", one muted" : "", playhead_at, CUES + 1, cues_at, (CUES + 1) * f->per_segment);
        assert(playhead_at && cues_at <= 2 * (6 * 44100 / XZ_OC_FLAT_CHUNK + 2) + (CUES + 1) * chunks);
        /* Everything it has room for is built and nothing is left to move. Then hot cue D is set somewhere else. */
        for (int made = 1; made;) { made = xz_oc_flat_build_next(f, near, 0); assert(made >= 0); }
        cue[3] = (int32_t)(36 * segment + 9);
        assert(!f->seg[36]);
        uint32_t drops = f->drops;
        unsigned steps = 0;
        do {
            xz_oc_flat_take_anchors(f, cue, CUES + 1);
            xz_oc_flat_rank(f, near, 0, cue, CUES + 1, f->rank, f->place);
            xz_oc_flat_slide(f, grant, 0);
            assert(xz_oc_flat_build_next(f, near, 0) >= 0 && ++steps < 30);
        } while (!xz_oc_flat_covers_for(f, cue[3], 44100 * 3, &f->need));
        assert(f->drops == drops + 1);
        for (int i = 0; i <= CUES; i++) assert(xz_oc_flat_covers_for(f, cue[i], 44100 * 3, &f->need));
        xz_oc_flat_destroy(f);
    }
    puts("PASS stem store: every hot cue has its first seconds, after the playhead's and before the rest");
    puts("PASS stem store: resampling accuracy, alias rejection, exact copy, playhead-first ahead-across-segments order, any length, next segment first");
}
static double lag = 29.4;
/* Stands in for the RAM ledger's count of refused track loads (ram/budget.h): the pool watches it (tracks first). */
static uint32_t track_refusals;
uint32_t xz_ram_track_refusals(void) { return __atomic_load_n(&track_refusals, __ATOMIC_ACQUIRE); }
static void pool_empty(void) {
    struct xz_stem_pool_status pool;
    xz_stem_pool_status(&pool);
    assert(!pool.mapped && !pool.lost && !pool.spare);
}
static void nap(void) { struct timespec t = {0, 20000000}; nanosleep(&t, NULL); }
/* The fixture's native audio: the prepared full mix at 1.5 times its level, `lag` deck frames late. */
static void native(struct xz_oc_assets *a, int64_t at, float pcm[4096]) {
    double first = (at + lag) * a->sample_rate / 44100; int64_t base = (int64_t)floor(first); int16_t raw[10000];
    assert(!xz_oc_read(&a->reference, base, 5000, raw));
    for (unsigned i = 0; i < 2048; i++) for (unsigned c = 0; c < 2; c++) {
        double t = first + i * (double)a->sample_rate / 44100 - base; size_t k = (size_t)t; double f = t - k;
        pcm[i * 2 + c] = (float)((raw[k * 2 + c] * (1 - f) + raw[(k + 1) * 2 + c] * f) / 32768 * 1.5);
    }
}
/* RMS distance between a mixed block and the given singles at 1.5 times their level, ramp excluded. */
static double distance(struct xz_oc_assets *a, int64_t at, const float pcm[4096], unsigned mask) {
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
static void stream(const char *source) {
    unsetenv("XZ_MODS_STEMS_FLAT");
    struct xz_oc_assets assets; char error[256];
    assert(!xz_oc_open(source, &assets, error, sizeof(error)));
    struct xz_oc_stream *s = xz_oc_stream_open(source, 44100, error, sizeof(error)); assert(s);
    float pcm[4096], before[4096]; const float unity[3] = {1, 1, 1}; struct xz_oc_status status;
    for (unsigned attempt = 0; attempt < 400; attempt++) {
        int64_t position = 10000 + (attempt % 8) * 3000; native(&assets, position, pcm);
        for (unsigned chunk = 0; chunk < 2048; chunk += 64) xz_oc_stream_mix(s, pcm + chunk * 2, 64, position + chunk, unity);
        nap(); xz_oc_stream_status(s, &status);
        if (status.state == XZ_OC_READY && status.flat_chunks && status.flat_built == status.flat_chunks) break;
    }
    assert(status.flat_chunks && status.flat_built == status.flat_chunks && status.state == XZ_OC_READY);
    /* The store's segments count as RAM held as soon as they are taken. */
    size_t held = 0;
    for (unsigned attempt = 0; attempt < 200 && !held; attempt++) { held = xz_oc_stream_ram_bytes(s); if (!held) nap(); }
    assert(held >= (size_t)status.flat_chunks * 3 * 4 * (XZ_OC_FLAT_CHUNK - 1) / 2);
    uint32_t misses = status.misses;
    /* Jumps to places never played, with selections never used: every block is mixed at once and matches. */
    const int64_t places[] = {15000, 250000, 40000, 330000, 120000, 15000, 200123};
    const float choice[][3] = {{1, 1, 0}, {0, 0, 1}, {1, 0, 1}, {0, 1, 0}, {0, 1, 1}, {1, 0, 0}, {1, 1, 0}};
    const unsigned masks[] = {3, 4, 5, 2, 6, 1, 3};
    for (unsigned i = 0; i < 7; i++) {
        native(&assets, places[i], pcm);
        assert(xz_oc_stream_mix(s, pcm, 2048, places[i], choice[i]) == 2048);
        double apart = distance(&assets, places[i], pcm, masks[i]);
        printf("jump to %7lld, stems %u: mixed at once, rms distance %.5f\n", (long long)places[i], masks[i], apart);
        assert(apart < 0.006);
    }
    /* Back to all stems: the stock samples pass through untouched once the short ramp is over. */
    native(&assets, 60000, pcm); xz_oc_stream_mix(s, pcm, 2048, 60000, unity);
    native(&assets, 62048, pcm); memcpy(before, pcm, sizeof(pcm));
    assert(!xz_oc_stream_mix(s, pcm, 2048, 62048, unity) && !memcmp(pcm, before, sizeof(pcm)));
    /* Past the end of the prepared audio only the native share remains: muted stems are silent. */
    for (unsigned i = 0; i < 4096; i++) pcm[i] = 0.25f;
    const float mute[3] = {0, 0, 0};
    xz_oc_stream_mix(s, pcm, 2048, 5000000, mute); for (unsigned i = 0; i < 4096; i++) pcm[i] = 0.25f;
    assert(xz_oc_stream_mix(s, pcm, 2048, 5002048, mute) == 2048);
    for (unsigned i = 0; i < 4096; i++) assert(pcm[i] == 0);
    xz_oc_stream_status(s, &status);
    assert(status.misses == misses && !status.starve_runs && status.state == XZ_OC_READY);
    printf("store %u of %u chunks, built in %u ms; misses %u, starved runs %u\n", status.flat_built, status.flat_chunks, status.flat_ms,
           status.misses - misses, status.starve_runs);
    xz_oc_stream_close(s); xz_oc_close(&assets);
    pool_empty();
    puts("PASS whole-track store in a stream: jumps and new selections are mixed on the next block, unity stays untouched");
}
/* Tracks first while stems are in use: a refused track load takes the store's whole grant. The store gives up the
 * playhead's segments only after the windows hold the playhead, so the deck plays on without a starved block. The
 * playhead is somewhere the windows never held: until the store goes, the store alone covers it. */
static void yield(const char *source) {
    unsetenv("XZ_MODS_STEMS_FLAT");
    struct xz_oc_assets assets; char error[256];
    assert(!xz_oc_open(source, &assets, error, sizeof(error)));
    struct xz_oc_stream *s = xz_oc_stream_open(source, 44100, error, sizeof(error)); assert(s);
    float pcm[4096]; const float unity[3] = {1, 1, 1}, no_vocals[3] = {1, 1, 0}; struct xz_oc_status status;
    for (unsigned attempt = 0; attempt < 400; attempt++) {
        int64_t position = 10000 + (attempt % 8) * 3000; native(&assets, position, pcm);
        for (unsigned chunk = 0; chunk < 2048; chunk += 64) xz_oc_stream_mix(s, pcm + chunk * 2, 64, position + chunk, unity);
        nap(); xz_oc_stream_status(s, &status);
        if (status.state == XZ_OC_READY && status.flat_chunks && status.flat_built == status.flat_chunks) break;
    }
    assert(status.flat_chunks && status.flat_built == status.flat_chunks && status.store_held);
    const int64_t at = 250000;
    for (unsigned block = 0; block < 10; block++) {
        native(&assets, at, pcm); assert(xz_oc_stream_mix(s, pcm, 2048, at, no_vocals) == 2048); nap();
    }
    xz_oc_stream_status(s, &status);
    const uint32_t misses = status.misses, starved = status.starve_runs, held = status.store_held;
    assert(!starved && status.store_grant >= held);
    __atomic_add_fetch(&track_refusals, 1, __ATOMIC_RELEASE);
    unsigned blocks = 0, after = 0;
    for (; blocks < 20000 && after < 50; blocks++) {
        native(&assets, at, pcm);
        assert(xz_oc_stream_mix(s, pcm, 2048, at, no_vocals) == 2048);
        xz_oc_stream_status(s, &status);
        if (status.misses != misses || status.starve_runs != starved) {
            fprintf(stderr, "block %u after the refusal: misses %u -> %u, starved runs %u -> %u, store held %u grant %u\n", blocks,
                    misses, status.misses, starved, status.starve_runs, status.store_held, status.store_grant);
            assert(0);
        }
        after += !status.store_held;
        struct timespec t = {0, 1000000}; nanosleep(&t, NULL);
    }
    assert(!status.store_held && !status.store_grant);
    double apart = distance(&assets, at, pcm, 3);
    printf("store of %u segments given up for a refused track load after %u blocks; windows play on, rms distance %.5f\n", held,
           blocks - after, apart);
    assert(apart < 0.006);
    xz_oc_stream_close(s); xz_oc_close(&assets);
    pool_empty();
    puts("PASS a store that loses its grant hands the playhead to the windows first: no miss, no starved block");
}
/* ---- USB STOP: the stream lets go of the stick its stem files are on (xz_oc_stream_source_gone) ---- */
static const char *stick;
/* Open descriptors of this process under the stick's folder. */
static int stick_fds(void) {
    DIR *dir = opendir("/proc/self/fd");
    assert(dir);
    int n = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        char link[300], target[1024];
        if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
        snprintf(link, sizeof link, "/proc/self/fd/%s", entry->d_name);
        ssize_t got = readlink(link, target, sizeof target - 1);
        if (got <= 0) continue;
        target[got] = 0;
        n += !strncmp(target, stick, strlen(stick));
    }
    closedir(dir);
    return n;
}
static int gone_outcome = -1;
static uint32_t gone_token;
static char gone_why[128];
static void gone_done(uint32_t token, int outcome, const char *why) {
    gone_token = token; snprintf(gone_why, sizeof gone_why, "%s", why ? why : "");
    __atomic_store_n(&gone_outcome, outcome, __ATOMIC_RELEASE);
}
static const float no_vocals[3] = {1, 1, 0};
static struct xz_oc_stream *s_under_test;
/* The stick goes; the audio thread keeps mixing at `at` while the worker answers. */
static int stick_goes(struct xz_oc_assets *a, struct xz_oc_stream *s, const char *prefix, uint32_t token, int64_t at) {
    __atomic_store_n(&gone_outcome, -1, __ATOMIC_RELEASE);
    xz_oc_stream_source_gone(s, prefix, gone_done, token);
    float pcm[4096];
    for (unsigned i = 0; i < 1000 && __atomic_load_n(&gone_outcome, __ATOMIC_ACQUIRE) < 0; i++) {
        native(a, at, pcm); xz_oc_stream_mix(s, pcm, 2048, at, no_vocals);
        struct timespec t = {0, 2000000}; nanosleep(&t, NULL);
    }
    int outcome = __atomic_load_n(&gone_outcome, __ATOMIC_ACQUIRE);
    assert(outcome >= 0 && gone_token == token);
    printf("  stick %s: outcome %d (%s)\n", prefix, outcome, gone_why);
    return outcome;
}
/* What ends the stems: the stick goes (prefix and token), or tracks first takes the pool (prefix NULL). */
struct ending { const char *prefix; uint32_t token; };
static void trigger(const struct ending *e) {
    if (!e->prefix) { __atomic_add_fetch(&track_refusals, 1, __ATOMIC_RELEASE); return; }
    __atomic_store_n(&gone_outcome, -1, __ATOMIC_RELEASE);
    xz_oc_stream_source_gone(s_under_test, e->prefix, gone_done, e->token);
}
/* Mixes no-vocals blocks at `at`; after the first (which carries the stems) the ending is triggered. Blocks before
 * the end carry the stems (drums and harmonics), exactly one block ramps from the last sample given out to the
 * native audio over 128 frames (the stream's own ramp: no click), and every block after it is the native audio,
 * untouched. */
static void ends_through_the_ramp(struct xz_oc_assets *a, struct xz_oc_stream *s, int64_t at, struct ending e) {
    float pcm[4096], plain[4096], last[2] = {0, 0};
    unsigned stems = 0, ramps = 0, natives = 0;
    s_under_test = s;
    for (unsigned block = 0; block < 3000 && natives < 25; block++) {
        if (block == 1) { assert(stems == 1); trigger(&e); }
        native(a, at, plain); memcpy(pcm, plain, sizeof pcm);
        size_t mixed = xz_oc_stream_mix(s, pcm, 2048, at, no_vocals);
        if (!mixed && !memcmp(pcm, plain, sizeof pcm)) { assert(ramps == 1); natives++; }
        else if (!ramps && distance(a, at, pcm, 3) < 0.006) stems++;
        else {
            assert(!ramps && stems && mixed == 2048);
            for (unsigned i = 0; i < 2048; i++) for (unsigned c = 0; c < 2; c++) {
                float want = plain[i * 2 + c];
                if (i < 128) { float f = (float)(i + 1) / 128.f; want = last[c] * (1 - f) + want * f; }
                want = want > 1 ? 1 : want < -1 ? -1 : want;
                if (fabsf(pcm[i * 2 + c] - want) > 1e-6f) {
                    fprintf(stderr, "ramp block frame %u channel %u: %.7f, expected %.7f\n", i, c, pcm[i * 2 + c], want);
                    assert(0);
                }
            }
            ramps++;
        }
        memcpy(last, pcm + 4094, sizeof last);
        struct timespec t = {0, 1000000}; nanosleep(&t, NULL);
    }
    printf("  %u block(s) with stems, then one ramp block, then %u native block(s) untouched\n", stems, natives);
    assert(stems && ramps == 1 && natives >= 25);
}
/* Aligns the stream and plays no vocals at `at` until the stems mix there. built: 0 for a stream without a store,
 * UINT32_MAX for the whole track built, otherwise at least that many chunks built. */
static void until_mixed(struct xz_oc_assets *a, struct xz_oc_stream *s, int64_t at, uint32_t built) {
    float pcm[4096]; const float unity[3] = {1, 1, 1}; struct xz_oc_status status;
    for (unsigned attempt = 0; attempt < 1500; attempt++) {
        int64_t position = at + (attempt % 8) * 3000; native(a, position, pcm);
        for (unsigned chunk = 0; chunk < 2048; chunk += 64) xz_oc_stream_mix(s, pcm + chunk * 2, 64, position + chunk, unity);
        native(a, at, pcm);
        int stems = xz_oc_stream_mix(s, pcm, 2048, at, no_vocals) == 2048 && distance(a, at, pcm, 3) < 0.006;
        xz_oc_stream_status(s, &status);
        if (stems && status.state == XZ_OC_READY &&
            (!built ? !status.flat_chunks : status.flat_chunks && (built == UINT32_MAX ? status.flat_built == status.flat_chunks : status.flat_built >= built)))
            return;
        nap();
    }
    fprintf(stderr, "stems never ready: state %d built %u of %u held %u grant %u need %u\n", status.state, status.flat_built,
            status.flat_chunks, status.store_held, status.store_grant, status.store_need);
    assert(0);
}
static uint32_t multi_tokens[4];
static int multi_outcomes[4];
static unsigned multi_answered;
static void multi_gone_done(uint32_t token, int outcome, const char *why) {
    (void)why;
    unsigned idx = __atomic_load_n(&multi_answered, __ATOMIC_RELAXED);
    assert(idx < 4);
    multi_tokens[idx] = token;
    multi_outcomes[idx] = outcome;
    __atomic_store_n(&multi_answered, idx + 1, __ATOMIC_RELEASE);
}
/* A store with the whole track built: it plays on with no file open; a later lack of pool memory ends it cleanly. */
static void gone_whole(const char *source) {
    unsetenv("XZ_MODS_STEMS_FLAT");
    struct xz_oc_assets assets; char error[256];
    assert(!xz_oc_open(source, &assets, error, sizeof(error)));
    const int base = stick_fds();
    struct xz_oc_stream *s = xz_oc_stream_open(source, 44100, error, sizeof(error)); assert(s);
    const int64_t at = 250000;
    until_mixed(&assets, s, at, UINT32_MAX);
    struct xz_oc_status status; xz_oc_stream_status(s, &status);
    const uint32_t misses = status.misses, starved = status.starve_runs;
    assert(stick_fds() == base + 4);
    /* Back-to-back multi-stick/hub release requests must all be answered in FIFO order without clobbering. */
    __atomic_store_n(&multi_answered, 0, __ATOMIC_RELEASE);
    xz_oc_stream_source_gone(s, "/media/usb9/sda", multi_gone_done, 201);
    xz_oc_stream_source_gone(s, "/media/usb9/sdb", multi_gone_done, 202);
    xz_oc_stream_source_gone(s, "/media/usb9/sdc", multi_gone_done, 203);
    for (unsigned waited = 0; waited < 200 && __atomic_load_n(&multi_answered, __ATOMIC_ACQUIRE) < 3; waited++) nap();
    assert(__atomic_load_n(&multi_answered, __ATOMIC_ACQUIRE) == 3);
    for (unsigned i = 0; i < 3; i++) assert(multi_tokens[i] == 201 + i && multi_outcomes[i] == XZ_OC_GONE_NOTHING);
    assert(stick_fds() == base + 4);
    assert(stick_goes(&assets, s, "/media/usb9/", 5, at) == XZ_OC_GONE_NOTHING && stick_fds() == base + 4);
    assert(stick_goes(&assets, s, stick, 9, at) == XZ_OC_GONE_KEPT && stick_fds() == base);
    /* Jumps and new selections still mix from the store at once; nothing reopens the stick. */
    const int64_t places[] = {15000, 250000, 40000, 330000, 120000};
    const float choice[][3] = {{1, 1, 0}, {0, 0, 1}, {1, 0, 1}, {0, 1, 0}, {0, 1, 1}};
    const unsigned masks[] = {3, 4, 5, 2, 6};
    float pcm[4096];
    for (unsigned round = 0; round < 3; round++) for (unsigned i = 0; i < 5; i++) {
        native(&assets, places[i], pcm);
        assert(xz_oc_stream_mix(s, pcm, 2048, places[i], choice[i]) == 2048);
        assert(distance(&assets, places[i], pcm, masks[i]) < 0.006);
        nap();
    }
    xz_oc_stream_status(s, &status);
    assert(status.state == XZ_OC_READY && status.misses == misses && status.starve_runs == starved && stick_fds() == base);
    assert(status.store_held == status.store_need && status.store_grant >= status.store_held && status.stems_whole);
    printf("  kept: %u of %u chunks in %u segments, granted %u; jumps and selections mixed with no miss\n", status.flat_built,
           status.flat_chunks, status.store_held, status.store_grant);
    assert(stick_goes(&assets, s, stick, 13, at) == XZ_OC_GONE_NOTHING); /* already let go */
    /* Tracks first takes the pool below what the store holds: the stems end, through the ramp. */
    ends_through_the_ramp(&assets, s, at, (struct ending){NULL, 0});
    xz_oc_stream_status(s, &status);
    assert(status.state == XZ_OC_ERROR && !status.store_held && stick_fds() == base);
    xz_oc_stream_close(s); xz_oc_close(&assets);
    pool_empty();
    assert(!stick_fds());
    puts("PASS USB STOP, whole store: the stems play on from RAM with every stem file closed; a pool that must take the memory ends them through the ramp");
}
/* A bubble (the pool holds 2 of the track's 3 segments): the stems end through the ramp and the files close. */
static void gone_bubble(const char *source) {
    unsetenv("XZ_MODS_STEMS_FLAT");
    setenv("XZ_MODS_STEM_POOL_EXTENTS", "2", 1);
    struct xz_oc_assets assets; char error[256];
    assert(!xz_oc_open(source, &assets, error, sizeof(error)));
    const int base = stick_fds();
    struct xz_oc_stream *s = xz_oc_stream_open(source, 44100, error, sizeof(error)); assert(s);
    const int64_t at = 600000;
    until_mixed(&assets, s, at, 36); /* segments 1 and 2 of this track: 32 + 4 chunks */
    struct xz_oc_status status; xz_oc_stream_status(s, &status);
    printf("  bubble: %u of %u segments held (granted %u), %u of %u chunks built\n", status.store_held, status.store_need,
           status.store_grant, status.flat_built, status.flat_chunks);
    assert(status.store_need == 3 && status.store_held == 2 && status.flat_built == 36 && status.flat_built < status.flat_chunks);
    assert(stick_fds() == base + 4);
    ends_through_the_ramp(&assets, s, at, (struct ending){stick, 21});
    assert(__atomic_load_n(&gone_outcome, __ATOMIC_ACQUIRE) == XZ_OC_GONE_ENDED && gone_token == 21);
    printf("  stick %s: outcome %d (%s)\n", stick, gone_outcome, gone_why);
    xz_oc_stream_status(s, &status);
    assert(status.state == XZ_OC_ERROR && !status.store_held && stick_fds() == base);
    xz_oc_stream_close(s); xz_oc_close(&assets);
    pool_empty();
    assert(!stick_fds());
    puts("PASS USB STOP, bubble: the stems end through the ramp, the store goes back to the pool, no stem file stays open");
}
/* No store (windows only): the stems end through the ramp and the files close. */
static void gone_none(const char *source) {
    setenv("XZ_MODS_STEMS_FLAT", "0", 1);
    struct xz_oc_assets assets; char error[256];
    assert(!xz_oc_open(source, &assets, error, sizeof(error)));
    const int base = stick_fds();
    struct xz_oc_stream *s = xz_oc_stream_open(source, 44100, error, sizeof(error)); assert(s);
    const int64_t at = 250000;
    until_mixed(&assets, s, at, 0);
    struct xz_oc_status status; xz_oc_stream_status(s, &status);
    assert(!status.flat_chunks && stick_fds() == base + 4);
    ends_through_the_ramp(&assets, s, at, (struct ending){stick, 33});
    assert(__atomic_load_n(&gone_outcome, __ATOMIC_ACQUIRE) == XZ_OC_GONE_ENDED && gone_token == 33);
    printf("  stick %s: outcome %d (%s)\n", stick, gone_outcome, gone_why);
    xz_oc_stream_status(s, &status);
    assert(status.state == XZ_OC_ERROR && stick_fds() == base);
    xz_oc_stream_close(s); xz_oc_close(&assets);
    assert(!stick_fds());
    puts("PASS USB STOP, windows only: the stems end through the ramp and no stem file stays open");
}
int main(int argc, char **argv) {
    if (argc == 4 && !strncmp(argv[1], "gone-", 5)) {
        stick = argv[3];
        if (!strcmp(argv[1], "gone-whole")) gone_whole(argv[2]);
        else if (!strcmp(argv[1], "gone-bubble")) gone_bubble(argv[2]);
        else if (!strcmp(argv[1], "gone-none")) gone_none(argv[2]);
        else return 2;
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "kernel")) { kernel(); return 0; }
    if (argc >= 3 && !strcmp(argv[1], "stream")) { if (argc == 4) lag = atof(argv[3]); stream(argv[2]); return 0; }
    if (argc == 3 && !strcmp(argv[1], "yield")) { yield(argv[2]); return 0; }
    return 2;
}
