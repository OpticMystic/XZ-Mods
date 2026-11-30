/* SPDX-License-Identifier: MIT */
/* Host tool for verify_stem_wave.py: the live stem waveform of three raw 16-bit stereo files, as the unit builds it
 * block by block, written as columns x 3 heights; with --detail, one file's columns x 3 band values instead.
 *   stem_wave_cli RATE OUT DRUMS HARMONICS VOCAL
 *   stem_wave_cli --detail RATE OUT PCM */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../stem_wave.h"

static int16_t *load(const char *path, size_t *frames)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    int16_t *pcm = malloc((size_t)n);
    if (pcm && fread(pcm, 1, (size_t)n, f) != (size_t)n) { free(pcm); pcm = NULL; }
    fclose(f);
    *frames = (size_t)n / 4;
    return pcm;
}

/* The store's copy: zeros outside the track. */
static void span(const int16_t *pcm, size_t total, int64_t first, size_t frames, int16_t *out)
{
    memset(out, 0, frames * 4);
    for (size_t i = 0; i < frames; i++) {
        int64_t f = first + (int64_t)i;
        if (f >= 0 && (size_t)f < total) { out[2 * i] = pcm[2 * f]; out[2 * i + 1] = pcm[2 * f + 1]; }
    }
}

static int test_outward(void)
{
    struct xz_stem_wave_live live;
    memset(&live, 0, sizeof live);
    /* 10 blocks at 44100 Hz (40 s): step=294, block=600 cols = 176400 frames. */
    uint64_t frames = (uint64_t)10 * XZ_STEM_WAVE_BLOCK * 294u;
    if (xz_stem_wave_live_reset(&live, 7, 44100, frames, "/track.flac")) return 10;
    if (live.blocks != 10) return 11;
    /* block_of clamps negative, maps exact block boundaries, clamps past end. */
    if (xz_stem_wave_live_block_of(&live, -500) != 0) return 12;
    if (xz_stem_wave_live_block_of(&live, 0) != 0) return 13;
    if (xz_stem_wave_live_block_of(&live, (int64_t)3 * XZ_STEM_WAVE_BLOCK * 294 + 100) != 3) return 14;
    if (xz_stem_wave_live_block_of(&live, (int64_t)frames + 999999) != 9) return 15;
    /* Outward walk from center=3 visits 3,4,2,5,1,6,0,7,8,9 (every block once, forward first). */
    const uint32_t want_mid[10] = {3, 4, 2, 5, 1, 6, 0, 7, 8, 9};
    uint32_t step = 0;
    for (int i = 0; i < 10; i++) {
        uint32_t b = xz_stem_wave_live_next_outward(&live, 3, &step);
        if (b != want_mid[i]) return 20 + i;
    }
    if (xz_stem_wave_live_next_outward(&live, 3, &step) != UINT32_MAX) return 30;
    /* Start edge (center=0): 0,1,2,...,9. End edge (center=9): 9,8,7,...,0. */
    step = 0;
    for (uint32_t i = 0; i < 10; i++) if (xz_stem_wave_live_next_outward(&live, 0, &step) != i) return 31;
    if (xz_stem_wave_live_next_outward(&live, 0, &step) != UINT32_MAX) return 32;
    step = 0;
    for (uint32_t i = 0; i < 10; i++) if (xz_stem_wave_live_next_outward(&live, 9, &step) != 9u - i) return 33;
    if (xz_stem_wave_live_next_outward(&live, 9, &step) != UINT32_MAX) return 34;
    /* Playhead jump + RAM-refused partial store: store blocks 3, 4, then jump playhead to 8; next outward picks 8,9,7,6,5,2,1,0. */
    uint8_t dummy[XZ_STEM_WAVE_BLOCK * 3];
    memset(dummy, 42, sizeof dummy);
    xz_stem_wave_live_store(&live, 3, dummy, XZ_STEM_WAVE_BLOCK);
    xz_stem_wave_live_store(&live, 4, dummy, XZ_STEM_WAVE_BLOCK);
    if (live.done != 2 || live.version != 2) return 35;
    const uint32_t want_jump[8] = {8, 9, 7, 6, 5, 2, 1, 0};
    step = 0;
    for (int i = 0; i < 8; i++) {
        uint32_t b = xz_stem_wave_live_next_outward(&live, 8, &step);
        if (b != want_jump[i]) return 40 + i;
    }
    if (xz_stem_wave_live_next_outward(&live, 8, &step) != UINT32_MAX) return 49;
    xz_stem_wave_live_free(&live);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--outward")) return test_outward();
    int detail = argc > 1 && !strcmp(argv[1], "--detail");
    if (argc != (detail ? 5 : 6)) return 2;
    uint32_t rate = (uint32_t)atoi(argv[detail ? 2 : 1]);
    const char *out_path = argv[detail ? 3 : 2];
    size_t frames[3] = {0};
    int16_t *pcm[3];
    for (int s = 0; s < 3; s++) {
        pcm[s] = load(argv[detail ? 4 : 3 + s], &frames[s]);
        if (!pcm[s]) return 3;
        if (detail) { for (int t = 1; t < 3; t++) { pcm[t] = pcm[0]; frames[t] = frames[0]; } break; }
    }
    struct xz_stem_wave_live live;
    memset(&live, 0, sizeof live);
    if (xz_stem_wave_live_reset(&live, 1, rate, frames[0], "/x")) return 4;
    struct xz_stem_wave_work *w = xz_stem_wave_work_new(rate);
    if (!w) return 5;
    size_t most = (size_t)XZ_STEM_WAVE_BLOCK * live.step + 2u * xz_stem_wave_context(rate);
    int16_t *buf[3];
    for (int s = 0; s < 3; s++) buf[s] = malloc(most * 4);
    float *mono = malloc(most * sizeof(float));
    FILE *out = fopen(out_path, "wb");
    if (!out) return 6;
    clock_t t0 = clock();
    if (detail) {
        uint8_t *d = malloc((size_t)live.columns * 3);
        for (uint32_t b = 0; b < live.blocks; b++) {
            int64_t first; size_t n;
            xz_stem_wave_live_span(&live, b, &first, &n);
            span(pcm[0], frames[0], first, n, buf[0]);
            for (size_t i = 0; i < n; i++) mono[i] = ((float)buf[0][2 * i] + (float)buf[0][2 * i + 1]) / 65536.0f;
            uint32_t cols = (uint32_t)((n - 2u * xz_stem_wave_context(rate)) / live.step);
            xz_stem_wave_analyse(w, mono, cols, d + (size_t)b * XZ_STEM_WAVE_BLOCK * 3);
        }
        fwrite(d, 3, live.columns, out);
        free(d);
    } else {
        /* Blocks in a scattered order, as a store that fills from the playhead might give them. */
        uint32_t b = live.blocks / 2;
        while ((b = xz_stem_wave_live_next(&live, b)) != UINT32_MAX) {
            int64_t first; size_t n;
            xz_stem_wave_live_span(&live, b, &first, &n);
            for (int s = 0; s < 3; s++) span(pcm[s], frames[s], first, n, buf[s]);
            xz_stem_wave_live_add(&live, w, b, (const int16_t *const *)buf, mono);
        }
        fwrite(live.bands, 3, live.columns, out);
    }
    fclose(out);
    fprintf(stderr, "columns %u cpu_ms %.0f\n", live.columns, (double)(clock() - t0) * 1000.0 / CLOCKS_PER_SEC);
    xz_stem_wave_live_free(&live);
    xz_stem_wave_work_free(w);
    for (int s = 0; s < 3; s++) free(buf[s]);
    free(mono);
    free(pcm[0]);
    if (!detail) { free(pcm[1]); free(pcm[2]); }
    return 0;
}
