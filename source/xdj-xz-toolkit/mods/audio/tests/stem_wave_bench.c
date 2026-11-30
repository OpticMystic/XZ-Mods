/* SPDX-License-Identifier: MIT */
/* CPU cost of the live stem waveform (stem_wave.c) for a whole track, as the unit's worker builds it: block by block,
   three stems of 16-bit stereo. Built as a static ARM binary for the unit and run there at nice 19.

     stem_wave_bench RATE SECONDS [SEED]

   Prints the process CPU time for the whole track, per second of track, and a checksum of the heights. The stems
   are synthetic (a kick, a bass, chords and a voice-like tone with noise): the cost does not depend on the music. */
#define _POSIX_C_SOURCE 200809L
#include "../stem_wave.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static uint32_t rng = 12345;
static float noise(void) { rng = rng * 1664525u + 1013904223u; return (float)((int32_t)rng >> 8) / 8388608.0f; }

static double cpu_s(void)
{
#ifdef _WIN32
    return (double)clock() / CLOCKS_PER_SEC;
#else
    struct timespec t;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
#endif
}

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    uint32_t rate = (uint32_t)atoi(argv[1]), seconds = (uint32_t)atoi(argv[2]);
    if (argc > 3) rng = (uint32_t)atoi(argv[3]);
    if (!xz_stem_wave_supported(rate)) return 3;
    size_t frames = (size_t)rate * seconds;
    int16_t *stem[3];
    for (int s = 0; s < 3; s++) if (!(stem[s] = malloc(frames * 4))) return 4;
    /* Integer noise shaped per stem (cheap to make on the unit; the cost of the analysis does not depend on it). */
    int16_t lp[3] = {0, 0, 0};
    for (size_t i = 0; i < frames; i++) {
        int beat = (int)(i % (rate / 2)) < (int)(rate / 20);
        for (int s = 0; s < 3; s++) {
            int r = (int)(noise() * 8000);
            lp[s] = (int16_t)(s == 0 ? (beat ? lp[s] + (r - lp[s]) / 8 : lp[s] / 2) : s == 1 ? lp[s] + (r - lp[s]) / 4 : r / 3);
            stem[s][2 * i] = stem[s][2 * i + 1] = lp[s];
        }
    }
    struct xz_stem_wave_live l = {0};
    if (xz_stem_wave_live_reset(&l, 1, rate, frames, "/bench")) return 5;
    struct xz_stem_wave_work *w = xz_stem_wave_work_new(rate);
    size_t most = (size_t)XZ_STEM_WAVE_BLOCK * l.step + 2u * xz_stem_wave_context(rate);
    int16_t *pcm[3];
    for (int s = 0; s < 3; s++) pcm[s] = malloc(most * 4);
    float *mono = malloc(most * sizeof *mono);
    if (!w || !mono || !pcm[0] || !pcm[1] || !pcm[2]) return 6;
    double t0 = cpu_s();
    uint32_t b = 0;
    while ((b = xz_stem_wave_live_next(&l, b)) != UINT32_MAX) {
        int64_t first;
        size_t n;
        xz_stem_wave_live_span(&l, b, &first, &n);
        for (int s = 0; s < 3; s++)
            for (size_t i = 0; i < n; i++) {
                int64_t f = first + (int64_t)i;
                int inside = f >= 0 && (size_t)f < frames;
                pcm[s][2 * i] = inside ? stem[s][2 * f] : 0;
                pcm[s][2 * i + 1] = inside ? stem[s][2 * f + 1] : 0;
            }
        xz_stem_wave_live_add(&l, w, b, (const int16_t *const *)pcm, mono);
    }
    double spent = cpu_s() - t0;
    uint32_t sum = 0;
    for (uint32_t i = 0; i < l.columns * 3; i++) sum = sum * 31u + l.bands[i];
    printf("rate %u track %u s columns %u blocks %u cpu %.2f s per track-second %.4f checksum %08x\n", rate, seconds, l.columns,
           l.blocks, spent, spent / seconds, sum);
#ifdef XZ_STEM_WAVE_PROFILE
    extern double xz_stem_wave_profile[8];
    printf("profile s: fill+decimate %.2f low-fwd %.2f low-bwd+fft %.2f mid-fwd %.2f mid-bwd %.2f high-fwd %.2f high-bwd %.2f\n",
           xz_stem_wave_profile[0], xz_stem_wave_profile[1], xz_stem_wave_profile[2], xz_stem_wave_profile[3], xz_stem_wave_profile[4],
           xz_stem_wave_profile[5], xz_stem_wave_profile[6]);
#endif
    return 0;
}
