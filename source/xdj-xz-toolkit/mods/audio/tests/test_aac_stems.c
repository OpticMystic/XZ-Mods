/* SPDX-License-Identifier: MIT */
/* Stems of an M4A track on decks 1 and 2: the real stream, store and AAC reader. The deck's own audio is a file of
   samples, block by block, as the stock decoder gives them. Driven by verify_aac_stems.py.
     play M4A DECK.s16 REST.s16|- OFFSET_MILLI TOLERANCE_MILLI quick|any
     changed M4A DECK.s16     the file is no longer the one the stems were made from, at the same size
     never M4A DECK.s16       no place that can be told from another: the stems stay off, the deck plays its track
     refuse M4A               the catalog's size differs: no stems, and why */
#ifdef NDEBUG
#error these checks are assertions
#endif
#define _POSIX_C_SOURCE 200809L
#include "../overcue.h"
#include "../stem_media.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define BLOCK 64
static int16_t *deck, *rest;
static size_t frames;
static uint32_t rate;
static struct xz_oc_stream *s;
static const float unity[3] = {1, 1, 1}, no_vocal[3] = {1, 1, 0};

static void nap(unsigned ms) { struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L}; nanosleep(&t, NULL); }
static int16_t *load(const char *path, size_t *count) {
    FILE *f = fopen(path, "rb"); assert(f);
    fseek(f, 0, SEEK_END); long bytes = ftell(f); rewind(f); assert(bytes > 0 && bytes % 4 == 0);
    int16_t *pcm = malloc((size_t)bytes); assert(pcm && fread(pcm, 1, (size_t)bytes, f) == (size_t)bytes); fclose(f);
    *count = (size_t)bytes / 4; return pcm;
}
static struct xz_oc_status status(void) { struct xz_oc_status now; xz_oc_stream_status(s, &now); return now; }
/* What decks 3 and 4 decode is what the desktop app decoded for the set, bit for bit. */
static void same_decode(const char *path) {
    struct xz_stem_media *m = xz_stem_media_open(path, XZ_STEM_MEDIA_STOCK_GRID); assert(m);
    static float pcm[4096 * 2];
    for (size_t at = 0, n; at < frames; at += n) {
        n = frames - at < 4096 ? frames - at : 4096;
        assert(!xz_stem_media_read(m, (int64_t)at, n, pcm));
        for (size_t i = 0; i < n * 2; i++) assert(pcm[i] * 32768.f == deck[at * 2 + i]);
    }
    xz_stem_media_close(m);
}
/* One block of the deck through the mix. The largest error against want (what must be heard), in LSB of 16 bits. */
static float block(int64_t at, const float levels[3], const int16_t *want) {
    float pcm[BLOCK * 2], worst = 0;
    assert(at >= 0 && (size_t)at + BLOCK <= frames);
    for (int i = 0; i < BLOCK * 2; i++) pcm[i] = deck[at * 2 + i] / 32768.f;
    xz_oc_stream_mix(s, pcm, BLOCK, at, levels);
    for (int i = 0; i < BLOCK * 2 && want; i++) { float e = fabsf(pcm[i] * 32768.f - want[at * 2 + i]); if (e > worst) worst = e; }
    return worst;
}
static void open_deck(const char *path, int lines_up) {
    char error[256] = "";
    struct xz_stem_media *m = xz_stem_media_open(path, XZ_STEM_MEDIA_UNTRIMMED_ALL); assert(m);
    rate = xz_stem_media_rate(m); assert(xz_stem_media_aac(m) && !xz_stem_media_lossless(m) && xz_stem_media_frames(m) == frames);
    xz_stem_media_close(m);
    s = xz_oc_stream_open(path, rate, error, sizeof error);
    if (!s) fprintf(stderr, "%s\n", error);
    assert(s);
    xz_oc_stream_track_frames(s, frames);
    /* The deck is cued and plays nothing: the stems line up from the file. */
    for (int i = 0; i < (lines_up ? 6000 : 600) && !status().aligned_from; i++) nap(5);
    struct xz_oc_status now = status();
    if (!lines_up) { assert(!now.aligned_from && now.diag[4] >= 2); return; }
    if (!now.aligned_from) fprintf(stderr, "not lined up: %d estimates, %d without a clear peak, best %d\n", (int)now.diag[4], (int)now.diag[7], (int)now.diag[8]);
    assert(now.aligned_from == XZ_OC_ALIGNED_FILE);
}
static void play(const char *offset, const char *tolerance, int quick) {
    struct xz_oc_status now = status();
    long milli = lround((double)now.aligned_offset * 1000);
    printf("  lined up from the file while cued: %.3f frames, score %.5f, %d estimates\n", (double)now.aligned_offset, (double)now.correlation, (int)now.diag[4]);
    assert(labs(milli - atol(offset)) <= atol(tolerance));
    if (quick) assert(now.diag[4] == 2); /* the first two places settle it */
    /* Unity is the deck's own audio, bit for bit, while the playing deck checks the alignment. */
    int64_t at = 0;
    for (int i = 0; i < 4000; i++, at += BLOCK) {
        if ((size_t)at + BLOCK > frames) at = 0;
        assert(block(at, unity, deck) == 0);
        if (i % 16 == 15) nap(1);
        now = status();
        if (now.aligned_from == XZ_OC_ALIGNED_FILE_CHECKED && now.flat_chunks && now.flat_built == now.flat_chunks) break;
    }
    assert(now.aligned_from != XZ_OC_ALIGNED_FILE_CORRECTED);
    for (int i = 0; i < 6000 && !(now.flat_chunks && now.flat_built == now.flat_chunks); i++) { nap(5); now = status(); }
    assert(now.flat_built == now.flat_chunks && now.state == XZ_OC_READY);
    printf("  playing deck: %s, store %u of %u chunks\n", now.aligned_from == XZ_OC_ALIGNED_FILE_CHECKED ? "confirms it" : "no verdict, kept", now.flat_built, now.flat_chunks);
    if (rest) {
        /* Muted: 128 frames of fade, then the other two stems at the exact frame, also at once after every jump. */
        uint32_t misses = now.misses;
        at = rate; for (int i = 0; i < 2; i++, at += BLOCK) block(at, no_vocal, NULL);
        const int64_t beat = rate / 2, jump[] = {0, 4 * beat, -8 * beat, 1, -1, 3 * beat + 17, 1021, -5 * beat - 1023, beat / 32, 6 * beat};
        float worst = 0; size_t heard = 0;
        for (size_t j = 0; j < sizeof jump / sizeof *jump; j++) {
            at += jump[j]; if (at < 0) at = 0;
            for (int i = 0; i < 100; i++, at += BLOCK, heard += BLOCK) { float e = block(at, no_vocal, rest); if (e > worst) worst = e; }
        }
        for (int i = 0; i < 60; i++, at -= BLOCK, heard += BLOCK) { float e = block(at, no_vocal, rest); if (e > worst) worst = e; } /* reverse */
        for (int loop = 0; loop < 6; loop++) for (int64_t i = 0; i < 20; i++, heard += BLOCK) { float e = block(3 * beat + i * BLOCK, no_vocal, rest); if (e > worst) worst = e; }
        at = 0; for (int i = 0; i < 40; i++, at += BLOCK, heard += BLOCK) { float e = block(at, no_vocal, rest); if (e > worst) worst = e; }
        at = (int64_t)(frames - 60 * BLOCK); for (int i = 0; i < 60; i++, at += BLOCK, heard += BLOCK) { float e = block(at, no_vocal, rest); if (e > worst) worst = e; }
        now = status();
        printf("  vocals muted through jumps, reverse, a loop and both ends: %zu frames, within %.3f LSB\n", heard, (double)worst);
        assert(worst < 1.01f && now.misses == misses && !now.starve_runs);
        at = 2 * rate; for (int i = 0; i < 2; i++, at += BLOCK) block(at, unity, NULL);
        for (int i = 0; i < 40; i++, at += BLOCK) assert(block(at, unity, deck) == 0); /* BYPASS */
    }
}
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    assert(argc > 2);
    if (!strcmp(argv[1], "refuse")) {
        char error[256] = ""; struct xz_oc_assets a;
        assert(xz_oc_open(argv[2], &a, error, sizeof error) && strstr(error, "do not match this source file"));
        s = xz_oc_stream_open(argv[2], 44100, error, sizeof error);
        assert(!s && strstr(error, "do not match this source file"));
        puts("PASS refused before a stem is read"); return 0;
    }
    deck = load(argv[3], &frames);
    if (!strcmp(argv[1], "changed")) {
        open_deck(argv[2], 1);
        for (int i = 0; i < 6000 && status().state != XZ_OC_ERROR; i++) nap(5);
        assert(status().state == XZ_OC_ERROR);
        int64_t at = 1000; for (int i = 0; i < 40; i++, at += BLOCK) block(at, no_vocal, NULL);
        for (int i = 0; i < 40; i++, at += BLOCK) assert(block(at, no_vocal, deck) == 0);
        puts("PASS the finished hash ends the stems; the deck plays its track");
    } else if (!strcmp(argv[1], "never")) {
        open_deck(argv[2], 0);
        for (int i = 0; i < 40; i++) assert(block(i * BLOCK, no_vocal, deck) == 0);
        puts("PASS a set that only seems to fit is not used");
    } else {
        assert(argc == 8);
        size_t count = 0;
        if (strcmp(argv[4], "-")) { rest = load(argv[4], &count); assert(count == frames); }
        if (rest) same_decode(argv[2]);
        open_deck(argv[2], 1); play(argv[5], argv[6], !strcmp(argv[7], "quick"));
        puts("PASS deck 1/2 stems of an M4A");
    }
    xz_oc_stream_close(s); free(deck); free(rest); return 0;
}
