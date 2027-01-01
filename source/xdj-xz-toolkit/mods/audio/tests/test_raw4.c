/* SPDX-License-Identifier: MIT */
/* Raw four-stem sets (audio/RAW4.md): the real loader, stream, store and mixer over sets made by verify_raw4.py.
   DECK.s16 is what the deck plays (its own decode, on its timeline); every stem file is on the set's timeline.
     sum SOURCE MIX.s16                       the four stems add up to MIX, every sample
     play SOURCE DECK.s16 STEMS_DIR SHIFT deck12|deck34
                                              every mute, level, fade, jump, loop, reverse, both ends; SHIFT frames of
                                              the deck lie before the set
     near SOURCE DECK.s16 DB deck12|deck34    another sample rate: with and without a stem, together, are the track
     prefer SOURCE four|three|none [moved]    which set the player takes, and that OverCue sets still open as before;
                                              moved: the catalog names another path, the set is found by its content
     refuse SOURCE TEXT                       no stems, and why
     bubble SOURCE DECK.s16 STEMS_DIR         a store shorter than the track: played through, hot cues, far jumps
     decks SOURCE DECK.s16 STEMS_DIR          four decks at once inside the 336 MiB pool */
#ifdef NDEBUG
#error these checks are assertions
#endif
#define _POSIX_C_SOURCE 200809L
#include "../overcue.h"
#include "../stem_media.h"
#include "../stem_pool.h"
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#define MOST 1024
enum { DRUMS, INST, VOCAL, BASS };
static const char *const stem_name[4] = {"drums", "inst", "vocal", "bass"};
static const float unity[4] = {1, 1, 1, 1};
static int16_t *deck, *stem[4];
static size_t frames, stem_frames;
static int64_t shift;

struct player { struct xz_oc_stream *s; int64_t at; unsigned checked; };

static void nap(unsigned ms) { struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L}; nanosleep(&t, NULL); }
static int16_t *load(const char *path, size_t *count) {
    FILE *f = fopen(path, "rb"); if (!f) perror(path);
    assert(f);
    fseek(f, 0, SEEK_END); long bytes = ftell(f); rewind(f); assert(bytes > 0 && bytes % 4 == 0);
    int16_t *pcm = malloc((size_t)bytes); assert(pcm && fread(pcm, 1, (size_t)bytes, f) == (size_t)bytes); fclose(f);
    *count = (size_t)bytes / 4; return pcm;
}
static void load_stems(const char *folder) {
    char path[4096];
    for (unsigned r = 0; r < 4; r++) {
        size_t count; snprintf(path, sizeof path, "%s/%s.s16", folder, stem_name[r]);
        stem[r] = load(path, &count); assert(!r || count == stem_frames); stem_frames = count;
    }
}
static struct xz_oc_status status(struct xz_oc_stream *s) { struct xz_oc_status now; xz_oc_stream_status(s, &now); return now; }
static int16_t sample_of(unsigned r, int64_t at, unsigned c) {
    at -= shift;
    return at < 0 || (size_t)at >= stem_frames ? 0 : stem[r][at * 2 + c];
}
static float clamp(float v) { return v > 1 ? 1 : v < -1 ? -1 : v; }
/* What must be heard at a deck frame: the stems at their levels. */
static double wanted(const float level[4], int64_t at, unsigned c) {
    double sum = 0;
    for (unsigned r = 0; r < 4; r++) sum += (double)level[r] * sample_of(r, at, c);
    return sum;
}
static int whole(const float level[4]) { for (unsigned r = 0; r < 4; r++) if (level[r] != 0 && level[r] != 1) return 0; return 1; }
static void fill(float *pcm, int64_t at, size_t n) {
    assert(at >= 0 && (size_t)at + n <= frames);
    for (size_t i = 0; i < n * 2; i++) pcm[i] = deck[at * 2 + (int64_t)i] / 32768.f;
}
/* One block, levels already in force. Muted and full stems: the sum of the rest, to the last bit. Other levels: to a
   hundredth of a 16-bit step (float32). */
static void steady(struct xz_oc_stream *s, const float level[4], int64_t at, size_t n) {
    float pcm[MOST * 2]; fill(pcm, at, n);
    xz_oc_stream_mix4_trace(s, pcm, n, at, level, NULL);
    const int exact = whole(level);
    for (size_t i = 0; i < n * 2; i++) {
        double want = wanted(level, at + (int64_t)(i / 2), (unsigned)(i & 1));
        if (exact) {
            if (pcm[i] != clamp((float)want / 32768.f)) fprintf(stderr, "frame %lld: %.9g, not %.9g\n", (long long)at + (long long)(i / 2), (double)pcm[i], want / 32768);
            assert(pcm[i] == clamp((float)want / 32768.f));
        } else assert(fabs(pcm[i] * 32768.0 - 32768.0 * (double)clamp((float)(want / 32768))) < 0.01);
    }
}
/* A change of levels: 128 frames in a straight line from the old mix to the new one, with no step in it. */
static void fade(struct xz_oc_stream *s, const float from[4], const float to[4], int64_t at, size_t n) {
    float pcm[MOST * 2]; fill(pcm, at, n); assert(n >= 256);
    xz_oc_stream_mix4_trace(s, pcm, n, at, to, NULL);
    for (size_t i = 0; i < n * 2; i++) {
        size_t f = i / 2; double x = f < 128 ? (double)(f + 1) / 128 : 1;
        double want = wanted(from, at + (int64_t)f, (unsigned)(i & 1)) * (1 - x) + wanted(to, at + (int64_t)f, (unsigned)(i & 1)) * x;
        assert(fabs(pcm[i] * 32768.0 - 32768.0 * (double)clamp((float)(want / 32768))) < 0.02);
    }
}
static struct xz_oc_stream *open_deck(const char *source, int owned, int media) {
    char error[256] = "";
    struct xz_stem_media *m = xz_stem_media_open(source, owned ? media : XZ_STEM_MEDIA_UNTRIMMED_ALL); assert(m);
    uint32_t rate = xz_stem_media_rate(m); uint64_t length = xz_stem_media_frames(m);
    xz_stem_media_close(m);
    struct xz_oc_stream *s = owned ? xz_oc_stream_open_owned(source, rate, frames, media, error, sizeof error, NULL, NULL)
                                   : xz_oc_stream_open(source, rate, error, sizeof error);
    if (!s) fprintf(stderr, "%s\n", error);
    assert(s && (owned || length));
    if (!owned) xz_oc_stream_track_frames(s, frames);
    xz_oc_stream_position(s, 0);
    assert(xz_oc_stream_stem_count(s) == 4 && !strcmp(xz_oc_stream_format(s), "XZ RAW 4"));
    return s;
}
static void ready(struct xz_oc_stream *s, int all) {
    struct xz_oc_status now = status(s);
    for (int i = 0; i < 6000 && !(now.aligned_from && now.flat_chunks && (all ? now.flat_built == now.flat_chunks : now.store_lead_ms >= 1500)); i++) {
        assert(now.state != XZ_OC_ERROR); nap(5); now = status(s);
    }
    if (!now.aligned_from) fprintf(stderr, "not lined up: %d estimates, %d without a clear peak, best %d\n", (int)now.diag[4], (int)now.diag[7], (int)now.diag[8]);
    assert(now.aligned_from == XZ_OC_ALIGNED_FILE || now.aligned_from == XZ_OC_ALIGNED_FILE_CHECKED);
    if (all) assert(now.flat_built == now.flat_chunks);
}
static uint32_t dice(void) { static uint32_t x = 2463534242u; x ^= x << 13; x ^= x >> 17; return x ^= x << 5; }

static void sum(const char *source, const char *mix) {
    struct xz_oc_assets a; char error[256] = ""; size_t count; int16_t *want = load(mix, &count);
    int rc = xz_oc_open(source, &a, error, sizeof error);
    if (rc) fprintf(stderr, "%s\n", error);
    assert(!rc && xz_oc_roles(&a) == 4 && a.source_hash_verified && a.frames == count && a.sample_rate == 44100);
    for (unsigned r = 0; r < 4; r++) assert(!xz_oc_verify(&a.role[r]) && xz_oc_mix_file(&a, 1u << r) == &a.role[r]);
    assert(!xz_oc_mix_file(&a, 7) && !xz_oc_mix_file(&a, 15));
    static int16_t pcm[4096 * 2]; static int32_t total[4096 * 2];
    for (size_t at = 0, n; at < count; at += n) {
        n = count - at < 4096 ? count - at : 4096; memset(total, 0, sizeof total);
        for (unsigned r = 0; r < 4; r++) { assert(!xz_oc_read(&a.role[r], (int64_t)at, n, pcm)); for (size_t i = 0; i < n * 2; i++) total[i] += pcm[i]; }
        for (size_t i = 0; i < n * 2; i++) assert(total[i] == want[at * 2 + i]);
    }
    xz_oc_close(&a); free(want);
    printf("PASS vocal + drums + bass + inst is the track, %zu frames bit for bit\n", count);
}

static void play(const char *source, int owned) {
    struct xz_oc_stream *s = open_deck(source, owned, XZ_STEM_MEDIA_STOCK_GRID);
    ready(s, 1);
    struct xz_oc_status now = status(s);
    printf("  lined up from the file while cued: %.3f frames, score %.5f; store %u chunks in %u segments\n", (double)now.aligned_offset,
           (double)now.correlation, now.flat_chunks, now.store_need);
    assert((double)now.aligned_offset == (double)-shift);
    assert(now.store_need == (now.flat_chunks + 23) / 24);
    /* Unity: the deck's own samples pass untouched. */
    float pcm[MOST * 2]; int64_t at = 3000;
    for (int i = 0; i < 200; i++, at += 512) {
        fill(pcm, at, 512);
        assert(!xz_oc_stream_mix4_trace(s, pcm, 512, at, unity, NULL));
        for (int k = 0; k < 1024; k++) assert(pcm[k] == deck[at * 2 + k] / 32768.f);
    }
    if (!owned) for (int i = 0; i < 400 && status(s).aligned_from == XZ_OC_ALIGNED_FILE; i++) { /* the playing deck confirms it */
        fill(pcm, at, 512); xz_oc_stream_mix4_trace(s, pcm, 512, at, unity, NULL); at += 512; nap(5);
        if ((size_t)at + 512 > frames) at = 3000;
    }
    assert(status(s).aligned_from != XZ_OC_ALIGNED_FILE_CORRECTED);
    const uint32_t misses = status(s).misses;
    /* All sixteen mutes: each at once, a 128-frame fade, then the exact sum; at block sizes a deck asks for. */
    const size_t sizes[] = {512, 256, 640, 1024, 300};
    float before[4], after[4]; memcpy(before, unity, sizeof before);
    size_t heard = 0;
    at = 20000;
    for (unsigned turn = 0; turn < 48; turn++) {
        unsigned muted = turn < 16 ? turn : dice() & 15u;
        for (unsigned r = 0; r < 4; r++) after[r] = muted & 1u << r ? 0.f : 1.f;
        size_t n = sizes[turn % 5];
        fade(s, before, after, at, n); at += (int64_t)n;
        for (int i = 0; i < 6; i++, at += (int64_t)n, heard += n) steady(s, after, at, n);
        memcpy(before, after, sizeof before);
        if ((size_t)at + 40000 > frames) at = 20000;
    }
    /* Faders: any level from 0 to 100 % on all four at once, in single steps and as a sweep of one block each. */
    for (unsigned turn = 0; turn < 60; turn++) {
        for (unsigned r = 0; r < 4; r++) after[r] = (float)(dice() % 101u) / 100.f;
        fade(s, before, after, at, 512); at += 512; steady(s, after, at, 512); at += 512; heard += 512;
        memcpy(before, after, sizeof before);
        if ((size_t)at + 40000 > frames) at = 20000;
    }
    for (unsigned r = 0; r < 4; r++) for (int up = 0; up < 2; up++) {
        for (unsigned step = 0; step <= 100; step += 4) {
            memcpy(after, before, sizeof after); after[r] = (float)(up ? step : 100 - step) / 100.f;
            fade(s, before, after, at, 256); at += 256; memcpy(before, after, sizeof before);
            if ((size_t)at + 40000 > frames) at = 20000;
        }
    }
    /* Vocals and bass out: hot cues, beat jumps, a loop, reverse, both ends of the track; right from the first frame. */
    const float cut[4] = {1, 1, 0, 0};
    fade(s, before, cut, at, 512);
    const int64_t beat = 22050, place[] = {0, 7 * beat, 3 * beat + 17, 9 * beat, 9 * beat - 1021, 1, (int64_t)frames - 30 * 512, 5 * beat, 2 * beat};
    for (size_t p = 0; p < sizeof place / sizeof *place; p++) {
        at = place[p] % ((int64_t)frames - 12 * 512); if (at < 0) at = 0;
        for (int i = 0; i < 10; i++, at += 512, heard += 512) steady(s, cut, at, 512);
    }
    for (int i = 0; i < 40; i++, at -= 128, heard += 128) steady(s, cut, at, 128);
    xz_oc_stream_loop_start(s, (int32_t)(4 * beat));
    for (int turn = 0; turn < 12; turn++) for (int64_t i = 0; i < 6; i++, heard += 512) steady(s, cut, 4 * beat + i * 512, 512);
    at = (int64_t)frames - 1000; for (int i = 0; i < 10; i++, at += 100) steady(s, cut, at, 100);
    now = status(s);
    assert(now.misses == misses && !now.starve_runs);
    fade(s, cut, unity, 30000, 512);
    fill(pcm, 30512, 512); assert(!xz_oc_stream_mix4_trace(s, pcm, 512, 30512, unity, NULL));
    for (int k = 0; k < 1024; k++) assert(pcm[k] == deck[30512 * 2 + k] / 32768.f);
    xz_oc_stream_close(s);
    printf("PASS %s: 16 mutes bit for bit, levels 0 to 100 %%, 128-frame fades, jumps, loop, reverse, both ends: %zu frames, 0 misses\n",
           owned ? "decks 3/4" : "decks 1/2", heard);
}

/* The set is 44.1 kHz and the deck is not: what the store resamples, with and without a stem, must add up to the track. */
static void near(const char *source, double least, int owned) {
    struct xz_oc_stream *s = open_deck(source, owned, XZ_STEM_MEDIA_STOCK_GRID);
    ready(s, 1);
    double worst = 1e9; static float one[MOST * 2], rest[MOST * 2];
    for (unsigned r = 0; r < 4; r++) {
        double signal = 0, noise = 0; float solo[4] = {0, 0, 0, 0}, without[4] = {1, 1, 1, 1}; solo[r] = 1; without[r] = 0;
        int64_t at = 40000;
        for (int i = 0; i < 100; i++, at += 512) {
            for (int twice = 0; twice < 2; twice++) { /* the first pass fades */
                fill(one, at, 512); xz_oc_stream_mix4_trace(s, one, 512, at, solo, NULL);
            }
            for (int twice = 0; twice < 2; twice++) { fill(rest, at, 512); xz_oc_stream_mix4_trace(s, rest, 512, at, without, NULL); }
            for (int k = 0; k < 1024; k++) { double want = deck[at * 2 + k] / 32768.0, e = one[k] + rest[k] - want; signal += want * want; noise += e * e; }
        }
        double db = 10 * log10(signal / (noise + 1e-30)); if (db < worst) worst = db;
    }
    xz_oc_stream_close(s);
    printf("PASS each stem and the track without it add up to the track: worst %.1f dB\n", worst);
    assert(worst >= least);
}

static void prefer(const char *source, const char *want, int moved) {
    char error[256] = "", folder[4096] = ""; struct xz_oc_assets a;
    int rc = xz_oc_open(source, &a, error, sizeof error), four = !strcmp(want, "four"), none = !strcmp(want, "none");
    if (none) { assert(rc && !xz_oc_listed(source) && xz_oc_bundle(source, folder, sizeof folder)); puts("PASS no set"); return; }
    if (rc) fprintf(stderr, "%s\n", error);
    assert(!rc && xz_oc_roles(&a) == (four ? 4u : 3u) && !error[0] && xz_oc_listed(source) == !moved);
    assert(!!a.reference.file == !four);
    assert(!xz_oc_bundle(source, folder, sizeof folder));
    struct stat there; assert(!stat(folder, &there) && S_ISDIR(there.st_mode)); /* the STEMS waveform is read from it */
    xz_oc_close(&a);
    struct xz_oc_stream *s = xz_oc_stream_open(source, 44100, error, sizeof error);
    assert(s && xz_oc_stream_stem_count(s) == (four ? 4u : 3u) && !strcmp(xz_oc_stream_format(s), four ? "XZ RAW 4" : "OVERCUE 3"));
    xz_oc_stream_close(s);
    printf("PASS plays its %s\n", four ? "four-stem set" : "OverCue set");
}
static void refuse(const char *source, const char *text) {
    char error[256] = ""; struct xz_oc_assets a;
    assert(xz_oc_open(source, &a, error, sizeof error));
    if (!strstr(error, text)) fprintf(stderr, "%s\n", error);
    assert(strstr(error, text));
    printf("PASS refused: %s\n", error);
}

/* Wall-clock playing, as the worker has to keep up with it, with a stem out all the time. */
static void run(struct player *p, const float level[4], double seconds, double speed) {
    struct timespec from, now; clock_gettime(CLOCK_MONOTONIC, &from);
    for (size_t done = 0; done < (size_t)(seconds * 44100) && (size_t)p->at + 512 <= frames; done += 512, p->at += 512, p->checked += 512) {
        steady(p->s, level, p->at, 512);
        for (;;) {
            clock_gettime(CLOCK_MONOTONIC, &now);
            if ((double)(now.tv_sec - from.tv_sec) + (double)(now.tv_nsec - from.tv_nsec) / 1e9 >= (double)done / 44100 / speed) break;
            nap(1);
        }
    }
}
static void bubble(const char *source) {
    /* The caller lowered the pool below what this track needs (XZ_MODS_STEM_POOL_EXTENTS). */
    struct player p = {open_deck(source, 0, 0), 0, 0};
    const float cut[4] = {1, 1, 0, 1}; const int32_t cues[] = {0, 44100 * 30, 44100 * 61};
    xz_oc_stream_engaged(p.s, 1); xz_oc_stream_anchors(p.s, cues, 3);
    ready(p.s, 0);
    struct xz_oc_status now = status(p.s);
    printf("  the track needs %u segments, the pool gives %u\n", now.store_need, now.store_grant);
    assert(now.store_need > now.store_grant);
    fade(p.s, unity, cut, p.at, 512); p.at += 512;
    run(&p, cut, (double)(frames - 1024) / 44100, 6); /* to the end at six times the speed: every slide of the window */
    now = status(p.s);
    printf("  played through: %u frames, %u misses, lead %u ms at the end\n", p.checked, now.misses, now.store_lead_ms);
    assert(!now.misses && !now.starve_runs && now.store_held <= now.store_grant);
    /* Hot cues the store keeps ready: at once from wherever the deck is. */
    for (int i = 0; i < 600 && status(p.s).flat_built < 24u * 3u; i++) nap(5);
    nap(400);
    for (int turn = 0; turn < 6; turn++) { p.at = cues[turn % 3]; run(&p, cut, 0.4, 1); }
    assert(!status(p.s).misses);
    puts("  hot cues to three places outside the window: at once");
    /* A jump to a part that is not decoded: the mute holds, no vocal sample gets out, and the stems come back by themselves. */
    int64_t far = 44100 * 15; float pcm[MOST * 2]; size_t waited = 0; int back = 0;
    for (; waited < 44100 * 8 && !back; waited += 512) {
        fill(pcm, far, 512); xz_oc_stream_mix4_trace(p.s, pcm, 512, far, cut, NULL);
        struct xz_oc_status s = status(p.s);
        back = !s.starvation && waited > 0;
        far += 512; nap(2);
    }
    assert(back);
    for (int i = 0; i < 40; i++, far += 512) { steady(p.s, cut, far, 512); nap(11); } /* no faster than it plays: the store is built as it goes */
    printf("  a far jump outside every kept part: stems back after %.0f ms of audio, exact from then on\n", (double)waited / 44.1);
    xz_oc_stream_close(p.s);
    puts("PASS rolling window: plays through, hot cues, far jump");
}

struct lane { struct player p; float cut[4]; unsigned slides; };
static void *lane_main(void *context) {
    struct lane *l = context;
    fade(l->p.s, unity, l->cut, l->p.at, 512); l->p.at += 512;
    run(&l->p, l->cut, 60, 4);
    return NULL;
}
static void decks(const char *source) {
    static struct lane lane[4]; pthread_t thread[4];
    for (unsigned d = 0; d < 4; d++) {
        lane[d].p = (struct player){open_deck(source, d > 1, XZ_STEM_MEDIA_STOCK_GRID), (int64_t)d * 44100 * 20, 0};
        for (unsigned r = 0; r < 4; r++) lane[d].cut[r] = r == d ? 0.f : 1.f; /* each deck another stem */
        xz_oc_stream_engaged(lane[d].p.s, 1); xz_oc_stream_position(lane[d].p.s, (int32_t)lane[d].p.at);
    }
    for (unsigned d = 0; d < 4; d++) ready(lane[d].p.s, 0);
    for (unsigned d = 0; d < 4; d++) assert(!pthread_create(&thread[d], NULL, lane_main, &lane[d]));
    unsigned most = 0;
    for (int i = 0; i < 100; i++) { struct xz_stem_pool_status pool; xz_stem_pool_status(&pool); if (pool.mapped > most) most = pool.mapped; nap(100); }
    for (unsigned d = 0; d < 4; d++) pthread_join(thread[d], NULL);
    unsigned held = 0, need = 0;
    for (unsigned d = 0; d < 4; d++) {
        struct xz_oc_status now = status(lane[d].p.s);
        printf("  deck %u without its %s: %u frames exact, %u misses, %u of %u segments\n", d + 1, stem_name[d], lane[d].p.checked, now.misses, now.store_held, now.store_need);
        assert(!now.misses && !now.starve_runs && now.store_grant >= 8);
        held += now.store_held; need += now.store_need;
    }
    assert(most <= XZ_STEM_POOL_EXTENTS && held <= XZ_STEM_POOL_EXTENTS && need > XZ_STEM_POOL_EXTENTS);
    for (unsigned d = 0; d < 4; d++) xz_oc_stream_close(lane[d].p.s);
    struct xz_stem_pool_status pool; xz_stem_pool_status(&pool); assert(!pool.mapped && !pool.lost);
    printf("PASS four decks, 16 stems: at most %u MiB of the 336 MiB pool, all given back\n", most * (XZ_STEM_EXTENT_BYTES >> 20));
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    assert(argc > 2);
    const char *mode = argv[1], *source = argv[2];
    if (!strcmp(mode, "prefer")) { prefer(source, argv[3], argc > 4); return 0; }
    if (!strcmp(mode, "refuse")) { refuse(source, argv[3]); return 0; }
    if (!strcmp(mode, "sum")) { sum(source, argv[3]); return 0; }
    deck = load(argv[3], &frames);
    int owned = !strcmp(argv[argc - 1], "deck34");
    if (!strcmp(mode, "near")) near(source, atof(argv[4]), owned);
    else {
        load_stems(argv[4]);
        if (!strcmp(mode, "play")) { shift = atoll(argv[5]); play(source, owned); }
        else if (!strcmp(mode, "bubble")) bubble(source);
        else if (!strcmp(mode, "decks")) decks(source);
        else assert(!"mode");
    }
    free(deck); for (unsigned r = 0; r < 4; r++) free(stem[r]);
    return 0;
}
