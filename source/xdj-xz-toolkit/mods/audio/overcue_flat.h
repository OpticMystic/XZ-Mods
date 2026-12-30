/* SPDX-License-Identifier: MIT */
#ifndef XZ_OVERCUE_FLAT_H
#define XZ_OVERCUE_FLAT_H
/* Segmented stem store ("flat stems").
 *
 * The windowed stream decodes two seconds of the selected singles on demand, so every beat jump, loop exit,
 * seek and stem change waits for a fresh decode (13 ms a page on the XZ, six to seven pages a single). This
 * store decodes the singles once, in the background, into 16-bit PCM at the deck's own reader rate with the
 * measured alignment already applied. The audio thread then indexes it by deck frame: no decode, no window and
 * no wait wherever a chunk is built.
 *
 * A track is cut into segments of 32 chunks. The memory behind a segment is one extent of the shared stem pool
 * (stem_pool.h); the pool's arbiter says how many extents this store may hold. A store granted the whole track
 * holds every segment; a shorter grant holds a bubble around the playhead and the anchors (track start, loop),
 * and slides it as the playhead moves. Inside an extent, chunk k of the segment keeps single r at byte
 * (3k + r) * 65536.
 * A raw four-stem set (RAW4.md) has four singles: a segment is then 24 chunks (8.9 s at 44.1 kHz), chunk k keeps single
 * r at byte (4k + r) * 65536, and the same 6 MiB extent is full to the last byte. `lanes` is that 3 or 4.
 *
 * Reader protocol. One writer (the stream worker), any number of readers. A segment can lose its extent, so a
 * ready flag is cleared again, and a reader must hold the store's busy count for as long as it reads samples:
 *   reader: busy += 1; per chunk: base = load(seg[c / 32]), covered only if base and ready[c]; read from the
 *           loaded bases only; busy -= 1 after the last sample.
 *   worker giving up segment s: store(seg[s], NULL); wait until busy is seen at 0; clear the segment's ready
 *           flags; only then reuse or give back the extent. A reader that loaded the base before the store is
 *           counted in busy; one that starts after it sees NULL.
 *   worker taking segment s: its flags are clear; store(seg[s], extent); per chunk write the samples of one single,
 *           then set its bit in ready[c] with release.
 *
 * What a deck plays (struct xz_oc_need). A chunk's singles are built one by one, and a reader asks for those it needs. A
 * mix is the sum of the stems at their levels, or, for a set whose stems add up to the track, the track with less of the
 * ones that are turned down: with one stem muted that takes one single instead of three. Those are built first.
 * Compiled into overcue_stream.c only: that object is built with the unit's floating-point unit enabled. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "stem_pool.h"
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#define XZ_OC_FLAT_CHUNK 16384u
#define XZ_OC_FLAT_SEGMENT 32u                                   /* chunks per segment of a store of three singles */
#define XZ_OC_FLAT_EXTENT_LANES 96u                              /* singles x chunks in an extent: 3 x 32 or 4 x 24 */
#define XZ_OC_FLAT_SEGMENT_FRAMES (XZ_OC_FLAT_CHUNK * XZ_OC_FLAT_SEGMENT)
#define XZ_OC_FLAT_SINGLE (XZ_OC_FLAT_CHUNK * 2u)                /* samples of one single in one chunk */
#define XZ_OC_FLAT_ZEROS 16
#define XZ_OC_FLAT_MAX_PHASES 1024u
#define XZ_OC_FLAT_MAX_TAPS 96u
#define XZ_OC_FLAT_LANES 3u                                      /* singles an extent is laid out for, up to three */
#define XZ_OC_FLAT_MAX_SINGLES 4u
#ifndef XZ_OC_FLAT_FLOOR /* a test may lower it to see a bubble with a short fixture */
#define XZ_OC_FLAT_FLOOR 8u        /* extents a stream asks for at least: 95 s at 44.1 kHz, 71 s of four singles; four decks'
                                      floors are 32 of the pool's 56, and what is left is shared out */
#endif
#define XZ_OC_FLAT_ANCHORS 14u /* a loop, the cue, eight hot cues, an armed loop, the start, a memory point each way */
#define XZ_OC_FLAT_ANCHOR_TAIL_S 3u /* an anchor this close to its segment's end also wants the next segment */
/* A jump to an anchor plays from here: its first seconds are built before the rest of any segment, as soon as the playhead
 * has XZ_OC_FLAT_ANCHOR_LEAD_S ahead. A jump made on the beat may land just before it. */
#define XZ_OC_FLAT_ANCHOR_S XZ_OC_FLAT_ANCHOR_TAIL_S
#define XZ_OC_FLAT_ANCHOR_LEAD_S 6u
#define XZ_OC_FLAT_ANCHOR_EARLY 2048u
/* What a store with anchors asks the pool for beyond its floor, at most: an equal share for four decks. */
#define XZ_OC_FLAT_WISH_MOST (XZ_STEM_POOL_EXTENTS / XZ_STEM_HOLDERS)
/* Forward lead built across held segments in the playing direction before back-filling behind the playhead. */
#define XZ_OC_FLAT_AHEAD_S 30u
/* Readers still inside after this long: the segment stays held and is tried again on a later pass. */
#define XZ_OC_FLAT_QUIET_MS 200u
/* A grant below this is no store at all, unless it holds the whole track: one segment cannot hold both sides of a
 * playhead near an edge, and the stream would flap between store and windows. */
#define XZ_OC_FLAT_MIN_GRANT 2u

/* Fills stem frames [first, first + frames) of one single; frames outside the file are zero. 0 on success, below 0
 * when the single cannot be read. A live source may answer above 0: the frames are not there yet; the chunk is
 * left for a later pass and nothing is counted as failed. */
typedef int (*xz_oc_flat_reader)(void *context, unsigned single, int64_t first, size_t frames, int16_t *stereo);
/* A live source's cheap test, asked before a chunk is tried: are stem frames [first, first + frames) of every
 * single there? No waiting. NULL for stems from files, which are always there. */
typedef int (*xz_oc_flat_have)(void *context, int64_t first, size_t frames);

/* What a mix needs of a chunk, as bits of singles. */
struct xz_oc_need {
    uint8_t sum;   /* the stems above the lowest level; all of them for a deck with every stem at 100 %; 0: no sum */
    uint8_t minus; /* the stems whose level is not the track's share; 0: only the sum will do */
    uint8_t below; /* those of them that are taken away: a damaged one would leave its stem in the track */
};

struct xz_oc_flat {
    uint32_t deck_rate, stem_rate, phases, taps;
    uint64_t frames;            /* deck frames held for every single */
    unsigned singles;
    unsigned lanes;             /* 3, or 4 for four singles: the layout of an extent */
    uint32_t per_segment;       /* chunks per segment: 32, or 24 for four singles */
    uint64_t segment_frames;
    int direct;                 /* same rate and a whole-frame shift: pages are copied, bit for bit */
    int64_t direct_shift;
    float *kernel;              /* phases x taps x 2: each coefficient twice, for the left and right sample */
    int32_t *phase_base, base_low, base_high;
    uint32_t chunks, segments, built; /* built: ready chunks now */
    int16_t **seg;              /* [segments], atomic: the extent behind each segment, or NULL */
    uint8_t *ready;             /* [chunks], atomic: a bit per single, set after its samples are written, cleared when the segment
                                   goes; four bits up, the same single is damaged there and was written as silence */
    uint8_t all;                /* the bits of every single */
    uint8_t marred;             /* worker only: the reader put silence for a damaged page into what it just read */
    struct xz_oc_need need;     /* worker only: what the deck plays now */
    uint16_t held;              /* segments with an extent; worker writes, any thread reads */
    int holder;                 /* pool holder */
    int busy;                   /* readers inside the store (reader protocol) */
    uint32_t drops;             /* segments given up so far (diagnostic) */
    uint32_t *rank, *place;     /* worker scratch: segments most wanted first, and each segment's place in that list */
    int16_t *scratch;
    size_t scratch_frames;
    float *work;                /* NEON builds: the scratch as float, 16-byte aligned (work_block holds it) */
    void *work_block;
    xz_oc_flat_reader read;
    xz_oc_flat_have have;       /* live sources only; set by the stream before the store is published */
    void *context;
    void (*note)(void *context, int what); /* worker, or NULL: 1 an extent is asked of the pool, 2 readers are waited for at a clear, 0 done */
    int (*leave)(void *context); /* worker, between two singles of a chunk, or NULL: the deck needs another place now. The rest
                                    of the chunk is built on a later pass */
    int32_t anchor[XZ_OC_FLAT_ANCHORS]; unsigned anchors; /* worker only: as the last pass was given them */
    int modest;                 /* worker only: somebody else needs the stick: what lies ahead of the playhead, and no more */
    unsigned wish;              /* worker only: segments the playhead and the anchors need (xz_oc_flat_anchored) */
    uint32_t moves;             /* worker only: frames the playhead moves on while a chunk is built (xz_oc_flat_aim); 0 it stands */
    unsigned lend;              /* worker only: extents of the grant that hold packed stems instead of segments (the stream's keep_ahead) */
};

static inline double xz_oc_flat_bessel(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 64; k++) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < sum * 1e-14) break;
    }
    return sum;
}

static inline const int16_t *xz_oc_flat_segment(const struct xz_oc_flat *f, uint32_t s) {
    return __atomic_load_n(&f->seg[s], __ATOMIC_SEQ_CST);
}

/* Readers wait for nothing: a writer that wants an extent back waits for them (xz_oc_flat_quiet). */
static inline void xz_oc_flat_enter(struct xz_oc_flat *f) { __atomic_add_fetch(&f->busy, 1, __ATOMIC_SEQ_CST); }
static inline void xz_oc_flat_leave(struct xz_oc_flat *f) { __atomic_sub_fetch(&f->busy, 1, __ATOMIC_SEQ_CST); }

/* Worker: has every reader that could hold a base loaded before the caller cleared a pointer left? */
static inline int xz_oc_flat_quiet(struct xz_oc_flat *f) {
    for (unsigned waited = 0;; waited++) {
        if (!__atomic_load_n(&f->busy, __ATOMIC_SEQ_CST)) return 1;
        if (waited >= XZ_OC_FLAT_QUIET_MS) return 0;
        struct timespec moment = {0, 1000000};
        nanosleep(&moment, NULL);
    }
}

/* Worker: segment s, which holds one, loses its extent; NULL when readers stayed inside too long. The caller owns it. */
static inline int16_t *xz_oc_flat_clear(struct xz_oc_flat *f, uint32_t s) {
    int16_t *extent = f->seg[s];
    __atomic_store_n(&f->seg[s], NULL, __ATOMIC_SEQ_CST);
    if (f->note) f->note(f->context, 2);
    const int quiet = xz_oc_flat_quiet(f);
    if (f->note) f->note(f->context, 0);
    if (!quiet) { __atomic_store_n(&f->seg[s], extent, __ATOMIC_SEQ_CST); return NULL; }
    uint32_t first = s * f->per_segment, end = first + f->per_segment < f->chunks ? first + f->per_segment : f->chunks, cleared = 0;
    for (uint32_t c = first; c < end; c++)
        if (f->ready[c]) { cleared += (f->ready[c] & f->all) == f->all; __atomic_store_n(&f->ready[c], 0, __ATOMIC_RELAXED); }
    __atomic_sub_fetch(&f->built, cleared, __ATOMIC_RELEASE);
    __atomic_sub_fetch(&f->held, 1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&f->drops, 1, __ATOMIC_RELAXED);
    return extent;
}
/* Worker: segment s loses its extent, which goes back to the pool. 0 when readers stayed inside too long. */
static inline int xz_oc_flat_drop(struct xz_oc_flat *f, uint32_t s) {
    if (!f->seg[s]) return 1;
    int16_t *extent = xz_oc_flat_clear(f, s);
    if (extent) xz_stem_pool_give(f->holder, extent);
    return extent != NULL;
}

static inline void xz_oc_flat_destroy(struct xz_oc_flat *f) {
    if (!f) return;
    if (f->holder >= 0) {
        struct xz_stem_want none = {XZ_STEM_IDLE, 0, 0, 0, 0};
        xz_stem_pool_want(f->holder, &none);
        if (f->seg) for (uint32_t s = 0; s < f->segments; s++) xz_oc_flat_drop(f, s);
        xz_stem_pool_leave(f->holder);
    }
    free(f->kernel); free(f->phase_base); free(f->seg); free(f->ready); free(f->rank); free(f->place); free(f->scratch);
    free(f->work_block); free(f);
}

/* Deck frames a track of this length needs, 0 when it cannot be described. */
static inline uint64_t xz_oc_flat_span(uint32_t deck_rate, uint32_t stem_rate, uint64_t stem_frames, double offset) {
    if (!deck_rate || !stem_rate || !stem_frames || !isfinite(offset)) return 0;
    double last = (double)stem_frames * deck_rate / stem_rate - offset;
    return last < 1 || last > 2147483647.0 ? 0 : (uint64_t)ceil(last);
}

/* Extents the whole track needs with three singles, 0 when it cannot be described. */
static inline uint32_t xz_oc_flat_need(uint32_t deck_rate, uint32_t stem_rate, uint64_t stem_frames, double offset) {
    uint64_t frames = xz_oc_flat_span(deck_rate, stem_rate, stem_frames, offset);
    return (uint32_t)((frames + XZ_OC_FLAT_SEGMENT_FRAMES - 1) / XZ_OC_FLAT_SEGMENT_FRAMES);
}

/* NULL when the track does not qualify or the pool has no holder free: the caller keeps the windowed stream.
 * Holds no audio memory yet. Deck frame i holds the stem at stem time (i + offset) * stem_rate / deck_rate. */
static inline struct xz_oc_flat *xz_oc_flat_create(uint32_t deck_rate, uint32_t stem_rate, uint64_t stem_frames, double offset,
                                            unsigned singles, xz_oc_flat_reader read, void *context) {
    uint64_t frames = xz_oc_flat_span(deck_rate, stem_rate, stem_frames, offset);
    if (!frames || !read || !singles || singles > XZ_OC_FLAT_MAX_SINGLES) return NULL;
    struct xz_oc_flat *f = calloc(1, sizeof(*f));
    if (!f) return NULL;
    f->holder = -1;
    f->all = (uint8_t)((1u << singles) - 1u); f->need = (struct xz_oc_need){f->all, 0, 0};
    f->deck_rate = deck_rate; f->stem_rate = stem_rate; f->singles = singles; f->read = read; f->context = context;
    f->frames = frames;
    f->chunks = (uint32_t)((f->frames + XZ_OC_FLAT_CHUNK - 1) / XZ_OC_FLAT_CHUNK);
    f->lanes = singles > XZ_OC_FLAT_LANES ? singles : XZ_OC_FLAT_LANES;
    f->per_segment = XZ_OC_FLAT_EXTENT_LANES / f->lanes;
    f->segment_frames = (uint64_t)f->per_segment * XZ_OC_FLAT_CHUNK;
    f->segments = (f->chunks + f->per_segment - 1) / f->per_segment;
    double ratio = (double)stem_rate / deck_rate, shift = offset * ratio, whole = floor(shift + 0.5);
    f->direct = stem_rate == deck_rate && fabs(shift - whole) < 0.002;
    f->direct_shift = (int64_t)whole;
    if (!f->direct) {
        uint32_t a = deck_rate, b = stem_rate;
        while (b) { uint32_t t = a % b; a = b; b = t; }
        f->phases = deck_rate / a;
        /* Cut-off in cycles per stem frame: the lower Nyquist limit, with room for the transition band
           when the stems run faster than the deck. */
        double cutoff = stem_rate > deck_rate ? 0.5 * deck_rate / stem_rate * 0.92 : 0.5;
        double half = XZ_OC_FLAT_ZEROS / (2.0 * cutoff), beta = 8.6, bottom = xz_oc_flat_bessel(beta);
        f->taps = 2u * (uint32_t)ceil(half);
        if (f->phases > XZ_OC_FLAT_MAX_PHASES || f->taps > XZ_OC_FLAT_MAX_TAPS) { xz_oc_flat_destroy(f); return NULL; }
        f->kernel = malloc((size_t)f->phases * f->taps * 2 * sizeof(float));
        f->phase_base = malloc((size_t)f->phases * sizeof(int32_t));
        if (!f->kernel || !f->phase_base) { xz_oc_flat_destroy(f); return NULL; }
        for (uint32_t j = 0; j < f->phases; j++) {
            double point = (double)(((uint64_t)j * stem_rate) % deck_rate) / deck_rate + shift, base = floor(point);
            double fraction = point - base, sum = 0, row[XZ_OC_FLAT_MAX_TAPS];
            f->phase_base[j] = (int32_t)base;
            if (!j || f->phase_base[j] < f->base_low) f->base_low = f->phase_base[j];
            if (!j || f->phase_base[j] > f->base_high) f->base_high = f->phase_base[j];
            for (uint32_t k = 0; k < f->taps; k++) {
                double x = (double)((int)k - (int)(f->taps / 2) + 1) - fraction, edge = x / half;
                double window = fabs(edge) < 1 ? xz_oc_flat_bessel(beta * sqrt(1 - edge * edge)) / bottom : 0;
                double angle = 3.14159265358979323846 * 2.0 * cutoff * x;
                row[k] = (fabs(angle) < 1e-9 ? 1.0 : sin(angle) / angle) * window;
                sum += row[k];
            }
            for (uint32_t k = 0; k < f->taps; k++)
                f->kernel[((size_t)j * f->taps + k) * 2] = f->kernel[((size_t)j * f->taps + k) * 2 + 1] = (float)(row[k] / sum);
        }
    }
    f->scratch_frames = (size_t)ceil(XZ_OC_FLAT_CHUNK * ratio) + f->taps + 16;
    f->scratch = malloc(f->scratch_frames * 2 * sizeof(int16_t));
#if defined(__ARM_NEON)
    if (!f->direct) {
        f->work_block = malloc(f->scratch_frames * 2 * sizeof(float) + 16);
        if (!f->work_block) { xz_oc_flat_destroy(f); return NULL; }
        f->work = (float *)(((uintptr_t)f->work_block + 15u) & ~(uintptr_t)15u);
    }
#endif
    f->ready = calloc(f->chunks, 1);
    f->seg = calloc(f->segments, sizeof(*f->seg));
    f->rank = malloc(f->segments * sizeof(*f->rank));
    f->place = malloc(f->segments * sizeof(*f->place));
    if (!f->scratch || !f->ready || !f->seg || !f->rank || !f->place || f->segments > UINT16_MAX) { xz_oc_flat_destroy(f); return NULL; }
    f->holder = xz_stem_pool_join();
    if (f->holder < 0) { xz_oc_flat_destroy(f); return NULL; }
    return f;
}

/* Worker: what this store asks of the pool. need is the whole track; order is when the class last rose. */
static inline void xz_oc_flat_want(struct xz_oc_flat *f, uint8_t klass, uint32_t order) {
    struct xz_stem_want want = {klass, (uint16_t)f->segments, XZ_OC_FLAT_FLOOR, order, (uint16_t)f->wish};
    xz_stem_pool_want(f->holder, &want);
}

static inline int16_t xz_oc_flat_round(float value) {
    return value >= 32767.f ? 32767 : value <= -32768.f ? -32768 : (int16_t)(int32_t)(value + (value >= 0 ? 0.5f : -0.5f));
}

/* The stem frames [*low, *low + *count) a chunk is built from. */
static inline void xz_oc_flat_chunk_span(const struct xz_oc_flat *f, uint32_t chunk, int64_t *low, size_t *count) {
    uint64_t begin = (uint64_t)chunk * XZ_OC_FLAT_CHUNK, end = begin + XZ_OC_FLAT_CHUNK;
    if (end > f->frames) end = f->frames;
    if (f->direct) { *low = (int64_t)begin + f->direct_shift; *count = (size_t)(end - begin); return; }
    *low = (int64_t)(begin * f->stem_rate / f->deck_rate) + f->base_low - (int64_t)(f->taps / 2) + 1;
    *count = (size_t)((int64_t)((end - 1) * f->stem_rate / f->deck_rate) + f->base_high + (int64_t)(f->taps / 2) + 1 - *low);
}

/* Bits `ready` of a chunk hold what a mix needs. */
static inline int xz_oc_flat_plays(unsigned ready, const struct xz_oc_need *need) {
    return (need->sum && (ready & need->sum) == need->sum) || (need->minus && (ready & need->minus) == need->minus && !(ready >> 4 & need->below));
}
static inline int xz_oc_flat_done(const struct xz_oc_flat *f, uint32_t c) { return (f->ready[c] & f->all) == f->all; }
/* Worker: the extents its segments may hold: the pool's grant less what the stream uses of it for packed stems. */
static inline unsigned xz_oc_flat_grant(const struct xz_oc_flat *f) {
    const unsigned grant = xz_stem_pool_grant(f->holder);
    return grant > f->lend ? grant - f->lend : 0u;
}
/* Worker: a single of the chunk is written. */
static inline void xz_oc_flat_mark(struct xz_oc_flat *f, uint32_t chunk, unsigned single) {
    const uint8_t now = (uint8_t)(f->ready[chunk] | 1u << single | (f->marred ? 16u << single : 0u));
    __atomic_store_n(&f->ready[chunk], now, __ATOMIC_RELEASE);
    if ((now & f->all) == f->all) __atomic_fetch_add(&f->built, 1, __ATOMIC_RELEASE);
}

/* Worker: writes the singles `which` of chunk `chunk` that are not there yet into its segment's extent `extent`, and marks
 * each. 0 built; 1 its stem frames are not there yet (live sources only); -1 the reader failed. */
static inline int xz_oc_flat_build_some(struct xz_oc_flat *f, uint32_t chunk, int16_t *extent, unsigned which) {
    uint64_t begin = (uint64_t)chunk * XZ_OC_FLAT_CHUNK, end = begin + XZ_OC_FLAT_CHUNK;
    if (end > f->frames) end = f->frames;
    int16_t *base = extent + (size_t)(chunk % f->per_segment) * f->lanes * XZ_OC_FLAT_SINGLE;
    int some = 0;
    for (unsigned r = 0; r < f->singles; r++) {
        if (!(which >> r & 1u) || f->ready[chunk] >> r & 1u) continue;
        if (some++ && f->leave && f->leave(f->context)) return 0;
        int16_t *out = base + (size_t)r * XZ_OC_FLAT_SINGLE;
        int got;
        f->marred = 0;
        if (f->direct) {
            if ((got = f->read(f->context, r, (int64_t)begin + f->direct_shift, (size_t)(end - begin), out))) return got < 0 ? -1 : 1;
            xz_oc_flat_mark(f, chunk, r);
            continue;
        }
        int64_t low = (int64_t)(begin * f->stem_rate / f->deck_rate) + f->base_low - (int64_t)(f->taps / 2) + 1;
        int64_t high = (int64_t)((end - 1) * f->stem_rate / f->deck_rate) + f->base_high + (int64_t)(f->taps / 2) + 1;
        if (high - low > (int64_t)f->scratch_frames) return -1;
        if ((got = f->read(f->context, r, low, (size_t)(high - low), f->scratch))) return got < 0 ? -1 : 1;
        /* Stem frame of deck frame i is floor(i * stem_rate / deck_rate): carried by addition, exactly. */
        uint32_t phase = (uint32_t)(begin % f->phases), rest = (uint32_t)(begin * f->stem_rate % f->deck_rate);
        uint32_t step = f->stem_rate / f->deck_rate, step_rest = f->stem_rate % f->deck_rate;
        int32_t whole = (int32_t)((int64_t)(begin * f->stem_rate / f->deck_rate) - (int64_t)(f->taps / 2) + 1 - low);
        uint64_t i = begin;
#if defined(__ARM_NEON)
        /* The scratch as float once (exact), then four output frames per pass, each its own accumulator, so the
           multiply-adds of one frame do not wait on each other's latency. Each frame's sum is the same sequence of
           operations as the one-frame loop below: the store is bit for bit what it was. Before (r145, unit,
           96 kHz -> 44.1 kHz): every tap converted its sample again, about 35 times per sample, 89 ms of a chunk's
           131 ms (zig, no NEON at all) or 61 of 101 (GCC). */
        if (f->work) {
            size_t samples = (size_t)(high - low) * 2, at = 0;
            for (; at + 8 <= samples; at += 8) {
                int16x8_t v = vld1q_s16(f->scratch + at);
                vst1q_f32(f->work + at, vcvtq_f32_s32(vmovl_s16(vget_low_s16(v))));
                vst1q_f32(f->work + at + 4, vcvtq_f32_s32(vmovl_s16(vget_high_s16(v))));
            }
            for (; at < samples; at++) f->work[at] = (float)f->scratch[at];
            const uint32_t span = f->taps * 2;
            for (; i + 4 <= end; i += 4) {
                const float *in[4], *k[4];
                for (unsigned j = 0; j < 4; j++) {
                    in[j] = f->work + 2 * (whole + f->phase_base[phase]);
                    k[j] = f->kernel + (size_t)phase * span;
                    whole += (int32_t)step; rest += step_rest;
                    if (rest >= f->deck_rate) { rest -= f->deck_rate; whole++; }
                    if (++phase == f->phases) phase = 0;
                }
                float32x4_t s0 = vdupq_n_f32(0), s1 = s0, s2 = s0, s3 = s0;
                /* The next four frames' kernel rows, two cache lines per step: the table is 89 KB at 96 -> 44.1 kHz,
                   larger than the A9's L1, and the A9 fetches nothing ahead by itself (unit: resampler 23.1 -> 18.8
                   CPU-s for 180 s; all four rows at once before the loop made it slower, 26.1). */
                const char *next = phase + 4 <= f->phases ? (const char *)(f->kernel + (size_t)phase * span) : NULL;
                for (uint32_t t = 0; t < span; t += 4) {
                    if (next) { __builtin_prefetch(next + t * 16); __builtin_prefetch(next + t * 16 + 32); }
                    s0 = vmlaq_f32(s0, vld1q_f32(in[0] + t), vld1q_f32(k[0] + t));
                    s1 = vmlaq_f32(s1, vld1q_f32(in[1] + t), vld1q_f32(k[1] + t));
                    s2 = vmlaq_f32(s2, vld1q_f32(in[2] + t), vld1q_f32(k[2] + t));
                    s3 = vmlaq_f32(s3, vld1q_f32(in[3] + t), vld1q_f32(k[3] + t));
                }
                int16_t *o = out + (i - begin) * 2;
                o[0] = xz_oc_flat_round(vgetq_lane_f32(s0, 0) + vgetq_lane_f32(s0, 2)); o[1] = xz_oc_flat_round(vgetq_lane_f32(s0, 1) + vgetq_lane_f32(s0, 3));
                o[2] = xz_oc_flat_round(vgetq_lane_f32(s1, 0) + vgetq_lane_f32(s1, 2)); o[3] = xz_oc_flat_round(vgetq_lane_f32(s1, 1) + vgetq_lane_f32(s1, 3));
                o[4] = xz_oc_flat_round(vgetq_lane_f32(s2, 0) + vgetq_lane_f32(s2, 2)); o[5] = xz_oc_flat_round(vgetq_lane_f32(s2, 1) + vgetq_lane_f32(s2, 3));
                o[6] = xz_oc_flat_round(vgetq_lane_f32(s3, 0) + vgetq_lane_f32(s3, 2)); o[7] = xz_oc_flat_round(vgetq_lane_f32(s3, 1) + vgetq_lane_f32(s3, 3));
            }
        }
#endif
        for (; i < end; i++) {
            const int16_t *in = f->scratch + 2 * (whole + f->phase_base[phase]);
            const float *k = f->kernel + (size_t)phase * f->taps * 2;
            float left, right;
#if defined(__ARM_NEON)
            float32x4_t sum = vdupq_n_f32(0);
            for (uint32_t t = 0; t < f->taps * 2; t += 4)
                sum = vmlaq_f32(sum, vcvtq_f32_s32(vmovl_s16(vld1_s16(in + t))), vld1q_f32(k + t));
            left = vgetq_lane_f32(sum, 0) + vgetq_lane_f32(sum, 2); right = vgetq_lane_f32(sum, 1) + vgetq_lane_f32(sum, 3);
#else
            float l0 = 0, r0 = 0, l1 = 0, r1 = 0;
            for (uint32_t t = 0; t < f->taps * 2; t += 4) {
                l0 += k[t] * in[t]; r0 += k[t + 1] * in[t + 1]; l1 += k[t + 2] * in[t + 2]; r1 += k[t + 3] * in[t + 3];
            }
            left = l0 + l1; right = r0 + r1;
#endif
            out[(i - begin) * 2] = xz_oc_flat_round(left); out[(i - begin) * 2 + 1] = xz_oc_flat_round(right);
            whole += (int32_t)step; rest += step_rest;
            if (rest >= f->deck_rate) { rest -= f->deck_rate; whole++; }
            if (++phase == f->phases) phase = 0;
        }
        xz_oc_flat_mark(f, chunk, r);
    }
    return 0;
}
static inline int xz_oc_flat_build(struct xz_oc_flat *f, uint32_t chunk, int16_t *extent) { return xz_oc_flat_build_some(f, chunk, extent, f->all); }

/* Every chunk of the track is held and built. */
static inline int xz_oc_flat_complete(const struct xz_oc_flat *f) {
    return __atomic_load_n(&f->built, __ATOMIC_ACQUIRE) >= f->chunks;
}

static inline uint32_t xz_oc_flat_segment_of(const struct xz_oc_flat *f, int64_t frame) {
    if (frame <= 0) return 0;
    uint64_t s = (uint64_t)frame / f->segment_frames;
    return s >= f->segments ? f->segments - 1 : (uint32_t)s;
}

/* Which segments to hold, most wanted first (pure; fills rank and place, each `segments` long):
 *  1. the playhead's segment and the next one in the playing direction;
 *  2. with anchors, the segment behind the playhead (a jump back of a few beats); then each anchor's segment, in the order
 *     given, and the one after it when the anchor lies in the last 3 s of its segment;
 *  3. the rest by cost: d segments ahead cost d, d behind cost 3d (about three quarters of a bubble lies ahead).
 * A grant of g extents wants the first g. With the whole track granted this is only the build order. */
static inline void xz_oc_flat_rank(const struct xz_oc_flat *f, int64_t near, int reverse, const int32_t *anchors, unsigned count,
                            uint32_t *rank, uint32_t *place) {
    uint32_t n = 0, segments = f->segments, p = xz_oc_flat_segment_of(f, near);
    for (uint32_t s = 0; s < segments; s++) place[s] = UINT32_MAX;
#define XZ_OC_FLAT_RANK(s) do { uint32_t at_ = (s); if (at_ < segments && place[at_] == UINT32_MAX) { place[at_] = n; rank[n++] = at_; } } while (0)
    XZ_OC_FLAT_RANK(p);
    if (reverse) { if (p) XZ_OC_FLAT_RANK(p - 1); } else XZ_OC_FLAT_RANK(p + 1);
    uint64_t tail = (uint64_t)XZ_OC_FLAT_ANCHOR_TAIL_S * f->deck_rate;
    if (count) { if (reverse) XZ_OC_FLAT_RANK(p + 1); else if (p) XZ_OC_FLAT_RANK(p - 1); }
    for (unsigned i = 0; i < count && i < XZ_OC_FLAT_ANCHORS; i++) {
        if (anchors[i] < 0 || (uint64_t)anchors[i] >= f->frames) continue;
        uint32_t s = (uint32_t)((uint64_t)anchors[i] / f->segment_frames);
        XZ_OC_FLAT_RANK(s);
        if ((uint64_t)anchors[i] % f->segment_frames + tail >= f->segment_frames) XZ_OC_FLAT_RANK(s + 1);
    }
    for (uint32_t forward = 1, backward = 1; n < segments;) {
        /* Equal costs go ahead first. */
        int ahead = (uint64_t)forward <= 3u * (uint64_t)backward;
        uint32_t d = ahead ? forward++ : backward++;
        int up = ahead != !!reverse;
        if (up) { if (p + d < segments) XZ_OC_FLAT_RANK(p + d); }
        else if (d <= p) XZ_OC_FLAT_RANK(p - d);
        if (forward > segments && backward > segments) break;
    }
#undef XZ_OC_FLAT_RANK
}

/* Segment s is one an anchor wants, as in xz_oc_flat_rank. */
static inline int xz_oc_flat_anchored(const struct xz_oc_flat *f, uint32_t s) {
    const uint64_t tail = (uint64_t)XZ_OC_FLAT_ANCHOR_TAIL_S * f->deck_rate;
    for (unsigned i = 0; i < f->anchors; i++) {
        if (f->anchor[i] < 0 || (uint64_t)f->anchor[i] >= f->frames) continue;
        const uint64_t at = (uint64_t)f->anchor[i];
        if (at / f->segment_frames == s || (at / f->segment_frames + 1 == s && at % f->segment_frames + tail >= f->segment_frames)) return 1;
    }
    return 0;
}
/* Worker: the anchors of this pass. What they need of the pool changes only when they do: the playhead's segment, the one
 * on either side, one for the margin of xz_oc_flat_slide_limit, and theirs. */
static inline void xz_oc_flat_take_anchors(struct xz_oc_flat *f, const int32_t *anchors, unsigned count) {
    if (count > XZ_OC_FLAT_ANCHORS) count = XZ_OC_FLAT_ANCHORS;
    if (count == f->anchors && (!count || !memcmp(f->anchor, anchors, count * sizeof *anchors))) return;
    if (count) memcpy(f->anchor, anchors, count * sizeof *anchors);
    f->anchors = count;
    unsigned wish = 4;
    for (uint32_t s = 0; s < f->segments && wish < XZ_OC_FLAT_WISH_MOST; s++) wish += (unsigned)xz_oc_flat_anchored(f, s);
    f->wish = count ? wish : 0;
}

/* Worker: move the held segments toward the first `grant` places of the ranking (rank and place as filled by
 * xz_oc_flat_rank). Gives up at most one segment and takes at most one extent per call. The margin of one place on
 * each side keeps a playhead rocking across a segment edge from swapping segments back and forth. The playhead's
 * own segment needs no margin: held segments in places 1 to grant would otherwise keep it out for good (grant 2
 * holding the next segment and the track start after a jump back across an edge).
 * The next segment in the playing direction needs no margin either. With the margin it stays out whenever the held segments are the grant's places but that one, which is how a deck
 * arrives at the last segment of a track longer than its grant (no segment further on pushes the ones behind down
 * the ranking): the store took it only once the playhead was inside, and a deck with a stem muted went silent there
 * until its first chunk was built. (Decks 1 and 2 kept the margin for OverCue sets until 2026-12-28, for windows that are not
 * filled while the pool grants a store.)
 * An anchor's segment that is well inside the grant is taken for whatever lies outside it: nothing pushes the segments held
 * further down the ranking when a hot cue is set, so with the margin it would wait for the playhead to move on.
 * keep_near: do not give up the playhead's segment or the next one (places 0 and 1). A grant of 2 or more never
 * asks for that; a smaller one takes the whole store, and the stream sets keep_near until its windows hold the
 * playhead, so the deck plays on from the windows instead of starving. */
static inline void xz_oc_flat_slide_limit(struct xz_oc_flat *f, unsigned grant, int keep_near, unsigned take_places) {
    uint32_t held = __atomic_load_n(&f->held, __ATOMIC_RELAXED), worst = UINT32_MAX, best_missing = UINT32_MAX;
    if (grant < XZ_OC_FLAT_MIN_GRANT && grant < f->segments) grant = 0;
    for (uint32_t s = 0; s < f->segments; s++) {
        if (f->seg[s]) { if (worst == UINT32_MAX || f->place[s] > f->place[worst]) worst = s; }
        else if (best_missing == UINT32_MAX || f->place[s] < f->place[best_missing]) best_missing = s;
    }
    int can_take = !take_places || (best_missing != UINT32_MAX && f->place[best_missing] < take_places);
    unsigned margin = best_missing != UINT32_MAX && f->place[best_missing] > 1u ? 1u : 0u;
    if (held > grant) { if (!(keep_near && f->place[worst] < 2u) && xz_oc_flat_drop(f, worst)) held--; }
    else if (can_take && best_missing != UINT32_MAX && f->place[best_missing] + 1u + margin <= grant && worst != UINT32_MAX &&
             f->place[worst] >= grant + (xz_oc_flat_anchored(f, best_missing) ? 0u : margin)) {
        if (xz_oc_flat_drop(f, worst)) held--;
    }
    if (can_take && held < grant && best_missing != UINT32_MAX) {
        if (f->note) f->note(f->context, 1);
        int16_t *extent = xz_stem_pool_take(f->holder);
        if (f->note) f->note(f->context, 0);
        /* The pool has none left, although the grant allows one more: other decks have not given theirs back yet, or the system
           refused. The playhead does not wait for them (it did, 3 to 7 s in full mixes with every deck's stems on): its
           segment, and the next, take the place of the one this deck wants least. */
        if (!extent && f->place[best_missing] < 2u && worst != UINT32_MAX && f->seg[worst] && f->place[worst] > f->place[best_missing])
            extent = xz_oc_flat_clear(f, worst);
        if (extent) {
            __atomic_store_n(&f->seg[best_missing], extent, __ATOMIC_SEQ_CST);
            __atomic_add_fetch(&f->held, 1, __ATOMIC_RELEASE);
        }
    }
}
/* Worker of a deck that stands back for another: what it holds beyond its grant goes to the pool now, all of it. The deck it
 * stands back for may be waiting for just that. The playhead's segment and the next stay (a grant is 2 at least); a smaller one is
 * the pass's own matter (keep_near above). Returns the segments given back. */
static inline unsigned xz_oc_flat_shed(struct xz_oc_flat *f, int64_t near, int reverse) {
    const unsigned grant = xz_oc_flat_grant(f);
    unsigned given = 0;
    if ((grant < XZ_OC_FLAT_MIN_GRANT && grant < f->segments) || __atomic_load_n(&f->held, __ATOMIC_RELAXED) <= grant) return 0;
    xz_oc_flat_rank(f, near, reverse, f->anchor, f->anchors, f->rank, f->place);
    while (__atomic_load_n(&f->held, __ATOMIC_RELAXED) > grant) {
        uint32_t worst = UINT32_MAX;
        for (uint32_t s = 0; s < f->segments; s++) if (f->seg[s] && (worst == UINT32_MAX || f->place[s] > f->place[worst])) worst = s;
        if (worst == UINT32_MAX || !xz_oc_flat_drop(f, worst)) break;
        given++;
    }
    return given;
}
static inline void xz_oc_flat_slide(struct xz_oc_flat *f, unsigned grant, int keep_near) {
    xz_oc_flat_slide_limit(f, grant, keep_near, 0);
}

/* Worker: one chunk. 1 built; 0 not now: a live source does not have its stem frames yet, so the caller goes on
 * to the next chunk in its order; -1 the reader failed. With stems from files the answer is 1 or -1, as before
 * live sources existed. */
static inline int xz_oc_flat_try_some(struct xz_oc_flat *f, uint32_t chunk, int16_t *extent, unsigned which) {
    if (f->have) {
        int64_t low; size_t count;
        xz_oc_flat_chunk_span(f, chunk, &low, &count);
        if (!f->have(f->context, low, count)) return 0;
    }
    int built = xz_oc_flat_build_some(f, chunk, extent, which);
    return built < 0 ? -1 : built ? 0 : 1;
}
static inline int xz_oc_flat_try(struct xz_oc_flat *f, uint32_t chunk, int16_t *extent) { return xz_oc_flat_try_some(f, chunk, extent, f->all); }
/* The singles to build for a chunk that is to play as soon as can be: those taken from the track; those of the sum where
 * one of them is damaged, and beside such a chunk, so that a block across the edge is one mix. */
static inline unsigned xz_oc_flat_wanted(const struct xz_oc_flat *f, uint32_t c) {
    unsigned bad = f->ready[c] | (c ? f->ready[c - 1] : 0u) | (c + 1 < f->chunks ? f->ready[c + 1] : 0u);
    return !f->need.minus ? f->all : bad >> 4 & f->need.below ? (unsigned)(f->need.sum | f->need.minus) : f->need.minus;
}
#define XZ_OC_FLAT_WANTED_S 3u /* built of what the deck plays, before the other singles follow */

/* Worker: the segment of `frame` is not held and a grant of this many does not reach it, as the last pass ranked them. */
static inline int xz_oc_flat_no_room(const struct xz_oc_flat *f, int64_t frame, unsigned grant) {
    const uint32_t s = xz_oc_flat_segment_of(f, frame);
    return !f->seg[s] && f->place[s] + 1u >= grant && f->place[s] > 1u;
}

/* Worker: a chunk of the first seconds at the anchors, in their order; `every` all of its singles, else what the deck plays
 * now. As xz_oc_flat_build_next. */
static inline int xz_oc_flat_build_anchors(struct xz_oc_flat *f, int every) {
    for (unsigned i = 0; i < f->anchors; i++) {
        if (f->anchor[i] < 0 || (uint64_t)f->anchor[i] >= f->frames) continue;
        const uint64_t at = (uint64_t)f->anchor[i], from = at > XZ_OC_FLAT_ANCHOR_EARLY ? at - XZ_OC_FLAT_ANCHOR_EARLY : 0;
        uint64_t to = at + (uint64_t)XZ_OC_FLAT_ANCHOR_S * f->deck_rate;
        if (to >= f->frames) to = f->frames - 1;
        for (uint32_t c = (uint32_t)(from / XZ_OC_FLAT_CHUNK); c <= to / XZ_OC_FLAT_CHUNK; c++) {
            int16_t *extent = f->seg[c / f->per_segment];
            const unsigned which = every ? f->all : xz_oc_flat_wanted(f, c);
            int tried;
            if (extent && (f->ready[c] & which) != which && (tried = xz_oc_flat_try_some(f, c, extent, which))) return tried;
        }
    }
    return 0;
}

/* Worker: builds one missing chunk. First builds ahead across held segments from the playhead in the playing
 * direction up to XZ_OC_FLAT_AHEAD_S (30 s) so a playhead near the end of a 6 MiB segment never waits behind
 * up to 31 backward-fill chunks, and after the first XZ_OC_FLAT_ANCHOR_LEAD_S of it the first seconds at the anchors;
 * once the forward lead window is built (or unavailable on a live source),
 * fills remaining chunks by segment rank, playhead-nearest first. 1 built one, 0 nothing to build (or, with a
 * live source, nothing that is there yet), -1 the reader failed. */
static inline int xz_oc_flat_build_next(struct xz_oc_flat *f, int64_t near, int reverse) {
    uint32_t pc = near <= 0 ? 0 : (uint64_t)near / XZ_OC_FLAT_CHUNK >= f->chunks ? f->chunks - 1 : (uint32_t)((uint64_t)near / XZ_OC_FLAT_CHUNK);
    uint32_t ahead = (uint32_t)(((uint64_t)XZ_OC_FLAT_AHEAD_S * f->deck_rate + XZ_OC_FLAT_CHUNK - 1) / XZ_OC_FLAT_CHUNK);
    if (!ahead) ahead = 1;
    int tried;
    if (f->need.minus) {
        const uint32_t some = (uint32_t)(((uint64_t)XZ_OC_FLAT_WANTED_S * f->deck_rate + XZ_OC_FLAT_CHUNK - 1) / XZ_OC_FLAT_CHUNK) + 1u;
        for (uint32_t n = 0; n < some && (reverse ? n <= pc : pc + n < f->chunks); n++) {
            const uint32_t c = reverse ? pc - n : pc + n;
            int16_t *extent = f->seg[c / f->per_segment];
            const unsigned which = xz_oc_flat_wanted(f, c);
            if (extent && (f->ready[c] & which) != which && (tried = xz_oc_flat_try_some(f, c, extent, which))) return tried;
        }
    }
    const uint32_t before = (uint32_t)(((uint64_t)XZ_OC_FLAT_ANCHOR_LEAD_S * f->deck_rate + XZ_OC_FLAT_CHUNK - 1) / XZ_OC_FLAT_CHUNK);
    for (uint32_t n = 0; n < ahead; n++) {
        if (n == before && f->anchors && !f->modest && (tried = xz_oc_flat_build_anchors(f, 0))) return tried;
        if (reverse ? n > pc : pc + n >= f->chunks) continue; /* the anchors still, at an end of the track */
        const uint32_t c = reverse ? pc - n : pc + n;
        int16_t *extent = f->seg[c / f->per_segment];
        if (extent && !xz_oc_flat_done(f, c) && (tried = xz_oc_flat_try(f, c, extent))) return tried;
    }
    if (f->modest) return 0;
    if (f->anchors && (tried = xz_oc_flat_build_anchors(f, 1))) return tried;
    for (uint32_t n = 0; n < f->segments; n++) {
        uint32_t s = f->rank[n];
        int16_t *extent = f->seg[s];
        if (!extent) continue;
        uint32_t first = s * f->per_segment, end = first + f->per_segment < f->chunks ? first + f->per_segment : f->chunks;
        uint32_t start = pc < first ? first : pc >= end ? end - 1 : pc;
        if (!xz_oc_flat_done(f, start) && (tried = xz_oc_flat_try(f, start, extent))) return tried;
        if (reverse) for (uint32_t c = start; c-- > first;) if (!xz_oc_flat_done(f, c) && (tried = xz_oc_flat_try(f, c, extent))) return tried;
        for (uint32_t c = start; c < end; c++) if (!xz_oc_flat_done(f, c) && (tried = xz_oc_flat_try(f, c, extent))) return tried;
        for (uint32_t c = start; c-- > first;) if (!xz_oc_flat_done(f, c) && (tried = xz_oc_flat_try(f, c, extent))) return tried;
    }
    return 0;
}

static inline void xz_oc_flat_reach(const struct xz_oc_flat *f, int64_t at, int reverse, uint64_t *lead, uint64_t *behind);
/* Worker: the place to build from. After a jump of a playing deck the playhead's chunk is not built, and when the
 * playhead leaves it sooner than it can be built (slow cores, the other decks' work), it is built for nothing. Built
 * chunk after chunk like that, the store followed the playhead for as long as the deck played and never had what it
 * needed. So the first chunk is the one the playhead will be in when it is ready; those before it come after it. */
#define XZ_OC_FLAT_AIM_CHUNKS 12u /* 4.5 s at 44.1 kHz */
static inline int64_t xz_oc_flat_aim(const struct xz_oc_flat *f, int64_t near, int reverse) {
    if (reverse || !f->moves || near < 0 || (uint64_t)near >= f->frames) return near;
    uint32_t c = (uint32_t)((uint64_t)near / XZ_OC_FLAT_CHUNK), to = (uint32_t)(((uint64_t)near + f->moves - 1) / XZ_OC_FLAT_CHUNK);
    if (to > c + XZ_OC_FLAT_AIM_CHUNKS) to = c + XZ_OC_FLAT_AIM_CHUNKS;
    if (to >= f->chunks) to = f->chunks - 1;
    /* From the first chunk on the way that is not built: the ones before it play. */
    for (uint32_t n = c; n <= to; n++) {
        if (xz_oc_flat_plays(f->ready[n], &f->need)) continue;
        for (n = to; n > c && (xz_oc_flat_plays(f->ready[n], &f->need) || !f->seg[n / f->per_segment]); n--) {}
        return n == c ? near : (int64_t)((uint64_t)n * XZ_OC_FLAT_CHUNK);
    }
    return near;
}
/* Worker, each pass: rank, slide toward the pool's grant, build one chunk. As xz_oc_flat_build_next. keep_near as
 * xz_oc_flat_slide. While priming (< 4 s lead ahead of `near`), defer far-away segment allocations (`take_places`)
 * so synchronous pool extents (`posix_fallocate`) never delay the playhead's first chunks. */
static inline int xz_oc_flat_pass_keep(struct xz_oc_flat *f, int64_t near, int reverse, const int32_t *anchors, unsigned count,
                                       int keep_near) {
    xz_oc_flat_take_anchors(f, anchors, count);
    xz_oc_flat_rank(f, near, reverse, anchors, count, f->rank, f->place);
    unsigned take_places = 0;
    if (near >= 0 && (uint64_t)near < f->frames && !(reverse && near == 0)) {
        uint64_t lead = 0, behind = 0, want = (uint64_t)f->deck_rate * 4u;
        xz_oc_flat_reach(f, near, reverse, &lead, &behind);
        int to_end = lead && (reverse ? (uint64_t)near <= lead : (uint64_t)near + lead >= f->frames);
        if (!to_end && lead < want) {
            uint32_t p = xz_oc_flat_segment_of(f, near);
            uint64_t seg_start = (uint64_t)p * f->segment_frames;
            uint64_t seg_end = seg_start + f->segment_frames;
            if (seg_end > f->frames) seg_end = f->frames;
            uint64_t seg_rem = reverse ? ((uint64_t)near >= seg_start ? (uint64_t)near - seg_start + 1 : 0)
                                       : ((uint64_t)near < seg_end ? seg_end - (uint64_t)near : 0);
            take_places = seg_rem < want ? 2u : 1u;
        }
    }
    xz_oc_flat_slide_limit(f, xz_oc_flat_grant(f), keep_near, take_places);
    return xz_oc_flat_build_next(f, xz_oc_flat_aim(f, near, reverse), reverse);
}
static inline int xz_oc_flat_pass(struct xz_oc_flat *f, int64_t near, int reverse, const int32_t *anchors, unsigned count) {
    return xz_oc_flat_pass_keep(f, near, reverse, anchors, count, 0);
}

/* Reader, inside xz_oc_flat_enter/leave: the base of chunk c (single r at + r * XZ_OC_FLAT_SINGLE), or NULL when
 * it is not held or not built. Read samples only through a base this returned during the same visit. */
static inline const int16_t *xz_oc_flat_chunk_for(const struct xz_oc_flat *f, uint64_t c, const struct xz_oc_need *need) {
    const int16_t *extent = xz_oc_flat_segment(f, (uint32_t)(c / f->per_segment));
    if (!extent || !xz_oc_flat_plays(__atomic_load_n(&f->ready[c], __ATOMIC_ACQUIRE), need)) return NULL;
    return extent + (size_t)(c % f->per_segment) * f->lanes * XZ_OC_FLAT_SINGLE;
}
/* The same with every single there. */
static inline const int16_t *xz_oc_flat_chunk(const struct xz_oc_flat *f, uint64_t c) {
    const struct xz_oc_need all = {f->all, 0, 0};
    return xz_oc_flat_chunk_for(f, c, &all);
}

/* Most chunks a block of up to 65536 frames touches. */
#define XZ_OC_FLAT_BLOCK_CHUNKS (65536u / XZ_OC_FLAT_CHUNK + 1u)
/* Reader, inside enter/leave: every deck frame of [first, first + frames) is built; fills base[] with the bases of
 * the chunks it touches (frames past the end read as silence and need none). */
static inline int xz_oc_flat_bases_for(const struct xz_oc_flat *f, int64_t first, size_t frames, const int16_t **base, const struct xz_oc_need *need) {
    if (first < 0 || !frames || frames > 65536) return 0;
    if ((uint64_t)first >= f->frames) return 1;
    uint64_t last = (uint64_t)first + frames - 1;
    if (last >= f->frames) last = f->frames - 1;
    for (uint64_t c = (uint64_t)first / XZ_OC_FLAT_CHUNK, i = 0; c <= last / XZ_OC_FLAT_CHUNK; c++, i++)
        if (!(base[i] = xz_oc_flat_chunk_for(f, c, need))) return 0;
    return 1;
}
static inline int xz_oc_flat_bases(const struct xz_oc_flat *f, int64_t first, size_t frames, const int16_t **base) {
    const struct xz_oc_need all = {f->all, 0, 0};
    return xz_oc_flat_bases_for(f, first, frames, base, &all);
}

/* Reader or worker: every deck frame of [first, first + frames) is built. Frames past the end read as silence.
 * A worker may ask it without entering: it only decides, it reads no samples. */
static inline int xz_oc_flat_covers_for(const struct xz_oc_flat *f, int64_t first, size_t frames, const struct xz_oc_need *need) {
    if (first < 0 || !frames) return 0;
    if ((uint64_t)first >= f->frames) return 1;
    uint64_t last = (uint64_t)first + frames - 1;
    if (last >= f->frames) last = f->frames - 1;
    for (uint64_t c = (uint64_t)first / XZ_OC_FLAT_CHUNK; c <= last / XZ_OC_FLAT_CHUNK; c++)
        if (!xz_oc_flat_chunk_for(f, c, need)) return 0;
    return 1;
}
static inline int xz_oc_flat_covers(const struct xz_oc_flat *f, int64_t first, size_t frames) {
    const struct xz_oc_need all = {f->all, 0, 0};
    return xz_oc_flat_covers_for(f, first, frames, &all);
}
/* `span` frames from `at` in the playing direction are built (reverse: the span ending at `at`). */
static inline int xz_oc_flat_covers_toward(const struct xz_oc_flat *f, int64_t at, size_t span, int reverse, const struct xz_oc_need *need) {
    if (!reverse) return xz_oc_flat_covers_for(f, at, span, need);
    int64_t first = at - (int64_t)span + 1;
    if (first < 0) { span -= (size_t)-first; first = 0; }
    return at >= 0 && xz_oc_flat_covers_for(f, first, span, need);
}

/* Worker: built frames without a gap ahead of `at` in the playing direction, and behind it: of what the deck plays. */
static inline void xz_oc_flat_reach(const struct xz_oc_flat *f, int64_t at, int reverse, uint64_t *lead, uint64_t *behind) {
    *lead = *behind = 0;
    if (at < 0 || (uint64_t)at >= f->frames) return;
    uint64_t c0 = (uint64_t)at / XZ_OC_FLAT_CHUNK, up = 0, down = 0;
    if (!xz_oc_flat_chunk_for(f, c0, &f->need)) return;
    uint64_t c = c0;
    while (c + 1 < f->chunks && xz_oc_flat_chunk_for(f, c + 1, &f->need)) c++;
    up = (c + 1) * XZ_OC_FLAT_CHUNK; if (up > f->frames) up = f->frames;
    c = c0;
    while (c > 0 && xz_oc_flat_chunk_for(f, c - 1, &f->need)) c--;
    down = c * XZ_OC_FLAT_CHUNK;
    uint64_t above = up - (uint64_t)at, below = (uint64_t)at - down;
    *lead = reverse ? below : above; *behind = reverse ? above : below;
}
#endif
