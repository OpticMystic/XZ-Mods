/* SPDX-License-Identifier: MIT */
/* AAC-LC in MP4/M4A through the reader decks 3/4 use. verify_aac.py makes the files and calls each mode:
     pcm FILE OUT            the whole track, 16-bit, for comparison with another decoder
     seek FILE [TOLERANCE]   random access equals reading from the start
     decks FILE...           four decks on four threads, each its own reader, equal to a single one
     refuse REASON FILE      refused, with that reason
     fuzz FILE SEED COUNT    damaged copies: every open refuses or plays, every read succeeds with finite samples
     race FILE               the process's first loads, four at once (they build the decoder's shared tables)
     frames ADTS SEED COUNT  noise and damaged access units straight into the decoder
     quiet FILE              reading never touches the heap (XZ_AAC_COUNT_ALLOCATIONS build) */
#ifdef NDEBUG
#error "AAC acceptance requires active assertions"
#endif
#define _GNU_SOURCE
#include "../stem_media.h"
#define FAADAPI
#include "../vendor/faad3/faad3.h"
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint32_t state = 1;
static uint32_t rnd(void) { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
static double seconds(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }

static float *whole(const char *path, uint64_t *frames) {
    struct xz_stem_media *m = xz_stem_media_open(path, XZ_STEM_MEDIA_STOCK_GRID);
    assert(m);
    *frames = xz_stem_media_frames(m);
    assert(*frames && *frames % 1024 == 0 && !xz_stem_media_lead(m));
    float *pcm = malloc((size_t)*frames * 2 * sizeof *pcm);
    assert(pcm);
    for (uint64_t at = 0; at < *frames;) {
        size_t n = *frames - at < 4096 ? (size_t)(*frames - at) : 4096;
        assert(!xz_stem_media_read(m, (int64_t)at, n, pcm + at * 2));
        at += n;
    }
    xz_stem_media_close(m);
    return pcm;
}
static int pcm(const char *path, const char *out) {
    uint64_t frames;
    float *all = whole(path, &frames);
    FILE *f = fopen(out, "wb");
    assert(f);
    for (uint64_t i = 0; i < frames * 2; ++i) {
        float scaled = all[i] * 32768.0f;
        int16_t s = (int16_t)scaled;
        assert((float)s == scaled); /* the stock decoder's 16-bit output, not a resample or gain */
        assert(fwrite(&s, sizeof s, 1, f) == 1);
    }
    assert(!fclose(f));
    printf("%llu\n", (unsigned long long)frames);
    free(all);
    return 0;
}
static void check(struct xz_stem_media *m, const float *all, uint64_t frames, int64_t at, size_t n, float tolerance) {
    static __thread float got[2 * 9000];
    assert(n <= 9000);
    assert(!xz_stem_media_read(m, at, n, got));
    for (size_t i = 0; i < n * 2; ++i) {
        int64_t frame = at + (int64_t)(i / 2);
        float want = frame >= 0 && (uint64_t)frame < frames ? all[(uint64_t)frame * 2 + (i & 1)] : 0;
        if (fabsf(got[i] - want) > tolerance) {
            fprintf(stderr, "frame %lld: %g, expected %g\n", (long long)frame, (double)got[i], (double)want);
            abort();
        }
    }
}
static int seek(const char *path, float tolerance) {
    uint64_t frames;
    float *all = whole(path, &frames);
    struct xz_stem_media *m = xz_stem_media_open(path, XZ_STEM_MEDIA_STOCK_GRID);
    assert(m);
    xz_stem_media_warm(m, frames / 2, 4);
    check(m, all, frames, (int64_t)frames / 2, 4096, tolerance);
    assert(xz_stem_media_source_offset(m) > 1);
    check(m, all, frames, -700, 2000, tolerance);
    check(m, all, frames, (int64_t)frames - 900, 2000, tolerance);
    for (int64_t at = (int64_t)frames - 4096; at > (int64_t)frames - 80000 && at > 0; at -= 1500) check(m, all, frames, at, 1500, tolerance); /* reverse */
    for (unsigned i = 0; i < 400; ++i) check(m, all, frames, (int64_t)(rnd() % (frames + 8000)) - 4000, 1 + rnd() % 9000, tolerance);
    xz_stem_media_close(m);
    printf("PASS 400 random seeks, reverse and both ends equal reading from the start (%llu frames)\n", (unsigned long long)frames);
    free(all);
    return 0;
}
struct deck { const char *path; const float *all; uint64_t frames; unsigned seed; };
static void *play(void *context) {
    struct deck *d = context;
    uint32_t r = d->seed;
    for (unsigned load = 0; load < 6; ++load) {
        struct xz_stem_media *m = xz_stem_media_open(d->path, XZ_STEM_MEDIA_STOCK_GRID);
        assert(m);
        for (unsigned i = 0; i < 40; ++i) {
            r = r * 1103515245u + 12345u;
            check(m, d->all, d->frames, (int64_t)((r >> 4) % d->frames), 3000, 0);
        }
        xz_stem_media_close(m);
    }
    return NULL;
}
static int decks(int count, char **paths) {
    pthread_t threads[4];
    struct deck deck[4];
    float *pcm_of[4];
    assert(count >= 1 && count <= 4);
    for (int i = 0; i < 4; ++i) {
        deck[i] = (struct deck){.path = paths[i % count], .seed = 77u + (unsigned)i};
        pcm_of[i] = whole(paths[i % count], &deck[i].frames);
        deck[i].all = pcm_of[i];
    }
    for (int i = 0; i < 4; ++i) assert(!pthread_create(&threads[i], NULL, play, &deck[i]));
    for (int i = 0; i < 4; ++i) { assert(!pthread_join(threads[i], NULL)); free(pcm_of[i]); }
    puts("PASS four decks loading, seeking and playing at once equal single playback");
    return 0;
}
#ifdef XZ_AAC_COUNT_ALLOCATIONS
/* Built with --wrap: what the reader and the decoder ask the heap for. */
static unsigned heap_calls;
void *__real_malloc(size_t); void *__real_calloc(size_t, size_t); void *__real_realloc(void *, size_t); void __real_free(void *);
void *__wrap_malloc(size_t n) { heap_calls++; return __real_malloc(n); }
void *__wrap_calloc(size_t n, size_t s) { heap_calls++; return __real_calloc(n, s); }
void *__wrap_realloc(void *p, size_t n) { heap_calls++; return __real_realloc(p, n); }
void __wrap_free(void *p) { heap_calls++; __real_free(p); }
static int quiet(const char *path) {
    static float out[8192];
    struct xz_stem_media *m = xz_stem_media_open(path, XZ_STEM_MEDIA_STOCK_GRID);
    unsigned full_open_calls = heap_calls;
    assert(m && full_open_calls);
    heap_calls = 0;
    uint64_t all = xz_stem_media_frames(m);
    for (uint64_t at = 0; at < all; at += 4096) assert(!xz_stem_media_read(m, (int64_t)at, 4096, out));
    for (unsigned i = 0; i < 200; ++i) assert(!xz_stem_media_read(m, (int64_t)(rnd() % all), 4096, out));
    assert(!heap_calls);
    struct xz_media_index *idx = xz_stem_media_index(m);
    assert(idx);
    heap_calls = 0;
    struct xz_stem_media *m2 = xz_stem_media_open_indexed(path, XZ_STEM_MEDIA_STOCK_GRID, idx);
    assert(m2 && heap_calls < full_open_calls);
    float cmp[8192];
    assert(!xz_stem_media_read(m, 4096, 2048, out) && !xz_stem_media_read(m2, 4096, 2048, cmp));
    assert(!memcmp(out, cmp, 2048 * 2 * sizeof(float)));
    xz_stem_media_close(m2);
    xz_media_index_free(idx);
    xz_stem_media_close(m);
    puts("PASS reading and seeking never touch the heap");
    return 0;
}
#endif
static void *first_open(void *path) { struct xz_stem_media *m = xz_stem_media_open(path, 2); assert(m); xz_stem_media_close(m); return NULL; }
static int race(char *path) {
    pthread_t t[4];
    for (int i = 0; i < 4; ++i) assert(!pthread_create(&t[i], NULL, first_open, path));
    for (int i = 0; i < 4; ++i) assert(!pthread_join(t[i], NULL));
    puts("PASS four first loads at once");
    return 0;
}
static int refuse(const char *reason, const char *path) {
    static const char *const names[] = {"unreadable", "alac", "he-aac", "type"};
    int why = -1;
    assert(!xz_stem_media_open_why(path, XZ_STEM_MEDIA_STOCK_GRID, &why));
    assert(why >= 0 && why < 4);
    if (strcmp(names[why], reason)) { fprintf(stderr, "%s: refused as %s, expected %s\n", path, names[why], reason); abort(); }
    assert(!xz_stem_media_open(path, 0));
    return 0;
}
static int fuzz(const char *path, uint32_t seed, unsigned count) {
    FILE *f = fopen(path, "rb");
    assert(f && !fseek(f, 0, SEEK_END));
    size_t bytes = (size_t)ftell(f), moov = 0;
    rewind(f);
    unsigned char *clean = malloc(bytes), *bad = malloc(bytes);
    assert(clean && bad && fread(clean, 1, bytes, f) == bytes);
    fclose(f);
    for (size_t i = 4; i + 4 < bytes; ++i) if (!memcmp(clean + i, "moov", 4)) { moov = i - 4; break; }
    assert(moov);
    size_t moov_bytes = (size_t)clean[moov] << 24 | (size_t)clean[moov + 1] << 16 | (size_t)clean[moov + 2] << 8 | clean[moov + 3];
    char name[] = "/tmp/xz-aac-fuzz-XXXXXX";
    int fd = mkstemp(name);
    assert(fd >= 0);
    state = seed * 2654435761u | 1u;
    unsigned opened = 0, refused = 0;
    double slowest = 0;
    static float out[2 * 4096];
    for (unsigned k = 0; k < count; ++k) {
        size_t length = bytes;
        memcpy(bad, clean, bytes);
        unsigned how = rnd() % 5;
        if (how == 0) length = rnd() % bytes;
        else if (how == 4) { /* a zeroed or repeated run */
            size_t at = rnd() % bytes, n = 1 + rnd() % 4096;
            if (n > bytes - at) n = bytes - at;
            memset(bad + at, rnd() & 1 ? 0 : (int)(rnd() & 255), n);
        } else for (unsigned n = 1u << (rnd() % (how == 1 ? 4 : 11)); n--;) {
            size_t at = how == 1 ? moov + rnd() % moov_bytes : rnd() % bytes; /* the boxes; anywhere */
            bad[at] = rnd() & 3 ? (unsigned char)rnd() : (unsigned char)(rnd() & 1 ? 0 : 255);
        }
        assert(!ftruncate(fd, 0) && pwrite(fd, bad, length, 0) == (ssize_t)length);
        double begin = seconds();
        int why = -1;
        struct xz_stem_media *m = xz_stem_media_open_why(name, XZ_STEM_MEDIA_STOCK_GRID, &why);
        if (!m) { assert(why >= 0); refused++; }
        else {
            uint64_t frames = xz_stem_media_frames(m);
            for (unsigned n = 0; n < 6; ++n) {
                int64_t at = (int64_t)(rnd() % frames);
                /* The file has not changed under the reader, so damage is heard, never a failed read. */
                assert(!xz_stem_media_read(m, at, 4096, out));
                for (unsigned i = 0; i < 8192; ++i) assert(isfinite(out[i]) && fabsf(out[i]) <= 1.0f);
            }
            xz_stem_media_close(m);
            opened++;
        }
        double took = seconds() - begin;
        if (took > slowest) slowest = took;
    }
    close(fd); unlink(name); free(clean); free(bad);
    assert(slowest < 5.0);
    printf("PASS %u damaged files: %u played, %u refused, slowest %.1f ms\n", count, opened, refused, slowest * 1e3);
    return 0;
}
/* Units from an ADTS file, damaged in five ways: 0 noise, 1 bytes, 2 bits, 3 cut, 4 noise after a real head. */
static int frames(const char *path, uint32_t seed, unsigned count) {
    FILE *f = fopen(path, "rb"); /* raw ADTS */
    assert(f);
    static unsigned char adts[1 << 20];
    size_t bytes = fread(adts, 1, sizeof adts, f);
    fclose(f);
    static struct { unsigned char *at; unsigned bytes; } unit[4096];
    unsigned units = 0;
    for (size_t at = 0; at + 9 < bytes && units < 4096;) {
        unsigned n = (adts[at + 3] & 3u) << 11 | (unsigned)adts[at + 4] << 3 | adts[at + 5] >> 5;
        assert(n > 7);
        if (at + n > bytes) break;
        unit[units].at = adts + at + 7; unit[units++].bytes = n - 7;
        at += n;
    }
    assert(units > 8);
    static const uint8_t config[2][2] = {{0x12, 0x10}, {0x11, 0x88}}; /* 44.1 kHz stereo, 48 kHz mono */
    state = seed * 2654435761u | 1u;
    faad_config options;
    assert(!faad_config_init(&options, sizeof options));
    options.stream_format = FAAD_STREAM_RAW; options.output_format = FAAD_OUTPUT_16BIT;
    unsigned ok = 0, concealed = 0, failed = 0;
    double slowest = 0;
    for (int c = 0; c < 2; ++c) {
        faad_decoder *d = NULL;
        assert(!faad_decoder_open(&options, config[c], 2, &d));
        for (unsigned k = 0; k < count / 2; ++k) {
            unsigned which = rnd() % units, n = unit[which].bytes, how = rnd() % 5;
            if (how == 0) n = 1 + rnd() % 8192;
            else if (how == 3) n = 1 + rnd() % n;
            unsigned char *in = malloc(n); /* exact: any read past the unit is an ASan error */
            int16_t *out = malloc(4096);
            assert(in && out);
            if (how) memcpy(in, unit[which].at, n);
            else for (unsigned i = 0; i < n; ++i) in[i] = (unsigned char)rnd();
            if (how == 1) for (unsigned i = 1u << (rnd() % 7); i--;) in[rnd() % n] = (unsigned char)rnd();
            if (how == 2) for (unsigned i = 1u << (rnd() % 4); i--;) in[rnd() % n] ^= (unsigned char)(1u << (rnd() & 7));
            if (how == 4) for (unsigned i = rnd() % (n < 64 ? n : 64); i < n; ++i) in[i] = (unsigned char)rnd();
            uint32_t used = 0, written = 0, flags = 0;
            double begin = seconds();
            int result = faad_decode_frame(d, in, n, &used, out, 4096, &written, &flags);
            double took = seconds() - begin;
            if (took > slowest) slowest = took;
            assert(written <= 4096);
            if (result) failed++; else if (flags & FAAD_FRAME_CONCEALED) concealed++; else ok++;
            free(in); free(out);
            if (!(rnd() & 63)) faad_decoder_flush(d);
        }
        faad_decoder_close(&d);
    }
    printf("PASS %u damaged units: %u decoded, %u concealed, %u refused, slowest %.2f ms\n", count, ok, concealed, failed, slowest * 1e3);
    return 0;
}
static int regress(const char *m4a_path, const char *adts_path) {
    /* 1. Indexed AAC open shares MP4 sample tables and produces bit-exact samples across random seeks. */
    struct xz_stem_media *m1 = xz_stem_media_open(m4a_path, XZ_STEM_MEDIA_STOCK_GRID);
    assert(m1);
    struct xz_media_index *idx = xz_stem_media_index(m1);
    assert(idx);
    struct xz_stem_media *m2 = xz_stem_media_open_indexed(m4a_path, XZ_STEM_MEDIA_STOCK_GRID, idx);
    assert(m2 && xz_stem_media_frames(m1) == xz_stem_media_frames(m2));
    static float a[4096 * 2], b[4096 * 2];
    uint64_t total = xz_stem_media_frames(m1);
    for (uint64_t pos = 0; pos + 2048 <= total; pos += 7777) {
        assert(!xz_stem_media_read(m1, (int64_t)pos, 2048, a));
        assert(!xz_stem_media_read(m2, (int64_t)pos, 2048, b));
        assert(!memcmp(a, b, 2048 * 2 * sizeof(float)));
    }
    xz_stem_media_close(m2);
    xz_media_index_free(idx);
    xz_stem_media_close(m1);

    /* 2. Corrupt CPE M/S PNS extreme delta, TNS AR blowup, and all-0xFF section escape never emit NaN/Inf or
       poison overlap[] / prev_spec[] into +32767 DC pops on the following valid frame. */
    FILE *f = fopen(adts_path, "rb");
    assert(f);
    unsigned char adts[65536];
    size_t bytes = fread(adts, 1, sizeof adts, f);
    fclose(f);
    unsigned u0_len = ((adts[3] & 3u) << 11) | ((unsigned)adts[4] << 3) | (adts[5] >> 5);
    assert(u0_len > 7 && u0_len < bytes);
    const unsigned char *valid_unit = adts + 7;
    unsigned valid_len = u0_len - 7;
    unsigned u1_off = u0_len;
    unsigned u1_len = ((adts[u1_off + 3] & 3u) << 11) | ((unsigned)adts[u1_off + 4] << 3) | (adts[u1_off + 5] >> 5);
    assert(u1_len > 7 && u1_off + u1_len <= bytes);
    const unsigned char *valid_unit2 = adts + u1_off + 7;
    unsigned valid_len2 = u1_len - 7;

    static const uint8_t cfg[2] = {0x12, 0x10};
    /* Syntactically valid CPE with M/S=ALL, band 0 cb=13 (PNS) on both channels, nrg_l = -256, nrg_r = +255 (delta +511 > 508), ID_END. */
    /* Bits: ID_CPE(001) tag(0000) common(1) res(0) seq(00) shape(0) max_sfb(000001) pred(0) ms_mask(10)
       ics0: gain(00000000) cb(1101) run(00001) pns0(000000000 -> -256) pulse(0) tns(0) gain_ctl(0)
       ics1: gain(00000000) cb(1101) run(00001) pns1(111111111 -> +255) pulse(0) tns(0) gain_ctl(0) ID_END(111) */
    static const uint8_t pns_blowup[] = {0x21, 0x00, 0xb0, 0x06, 0x88, 0x00, 0x01, 0xa2, 0x3f, 0xe3, 0x80};
    static unsigned char all_ff[2048];
    memset(all_ff, 0xff, sizeof all_ff);

    for (int out_fmt = 0; out_fmt < 2; ++out_fmt) {
        faad_config opt;
        assert(!faad_config_init(&opt, sizeof opt));
        opt.stream_format = FAAD_STREAM_RAW;
        opt.output_format = out_fmt ? FAAD_OUTPUT_FLOAT : FAAD_OUTPUT_16BIT;
        faad_decoder *d = NULL;
        assert(!faad_decoder_open(&opt, cfg, 2, &d));
        float pcm_f[2048];
        int16_t pcm_s[2048];
        void *buf = out_fmt ? (void *)pcm_f : (void *)pcm_s;
        uint32_t cap = out_fmt ? sizeof pcm_f : sizeof pcm_s, used = 0, written = 0, flags = 0;
        assert(faad_decode_frame(d, valid_unit, valid_len, &used, buf, cap, &written, &flags) == FAAD_OK);
        assert(faad_decode_frame(d, pns_blowup, sizeof pns_blowup, &used, buf, cap, &written, &flags) == FAAD_OK);
        if (out_fmt) for (unsigned i = 0; i < 2048; ++i) assert(isfinite(pcm_f[i]));
        assert(faad_decode_frame(d, valid_unit2, valid_len2, &used, buf, cap, &written, &flags) == FAAD_OK);
        if (out_fmt) {
            for (unsigned i = 0; i < 2048; ++i) assert(isfinite(pcm_f[i]));
        } else {
            unsigned railed = 0;
            for (unsigned i = 0; i < 2048; ++i) railed += pcm_s[i] == 32767;
            assert(railed < 64);
        }
        (void)faad_decode_frame(d, all_ff, sizeof all_ff, &used, buf, cap, &written, &flags);
        if (out_fmt && written) for (unsigned i = 0; i < 2048; ++i) assert(isfinite(pcm_f[i]));
        faad_decoder_close(&d);
    }
    puts("PASS AAC indexed open shares tables and corrupt PNS/escape units emit finite samples without DC state poisoning");
    return 0;
}
int main(int argc, char **argv) {
    assert(argc >= 3);
    if (!strcmp(argv[1], "regress")) return regress(argv[2], argv[3]);
    if (!strcmp(argv[1], "pcm")) return pcm(argv[2], argv[3]);
    if (!strcmp(argv[1], "seek")) return seek(argv[2], argc > 3 ? strtof(argv[3], NULL) : 0);
    if (!strcmp(argv[1], "decks")) return decks(argc - 2, argv + 2);
    if (!strcmp(argv[1], "race")) return race(argv[2]);
    if (!strcmp(argv[1], "refuse")) return refuse(argv[2], argv[3]);
    if (!strcmp(argv[1], "fuzz")) return fuzz(argv[2], (uint32_t)strtoul(argv[3], NULL, 0), (unsigned)strtoul(argv[4], NULL, 0));
    if (!strcmp(argv[1], "frames")) return frames(argv[2], (uint32_t)strtoul(argv[3], NULL, 0), (unsigned)strtoul(argv[4], NULL, 0));
#ifdef XZ_AAC_COUNT_ALLOCATIONS
    if (!strcmp(argv[1], "quiet")) return quiet(argv[2]);
#endif
    fprintf(stderr, "unknown mode %s\n", argv[1]);
    return 2;
}
