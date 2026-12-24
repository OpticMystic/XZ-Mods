/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L
#include "../overcue_stream.c"
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef NDEBUG
#error Parity test requires active assertions
#endif

/* ---- Verbatim baseline brute-force implementation for parity + speedup benchmarking ---- */
static double ref_correlation(const struct deck_capture *capture, const float *reference, int lag, unsigned step, double *scale) {
    double cross = 0, original = 0, prepared = 0;
    for (unsigned k = 0; k < capture->runs; k++) {
        const struct capture_run *run = &capture->run[k];
        const float *native = capture->pcm + (size_t)run->at * 2;
        const float *r = reference + (size_t)(run->position - capture->low + SEARCH + lag) * 2;
        for (size_t i = 0; i < run->count; i += step)
            for (unsigned c = 0; c < 2; c++) {
                double a = native[i * 2 + c], b = r[i * 2 + c];
                cross += a * b;
                original += a * a;
                prepared += b * b;
            }
    }
    if (original < 0.00001 || prepared < 0.00001) return 0;
    if (scale) *scale = cross / prepared;
    return cross / sqrt(original * prepared);
}

static double ref_fractional_correlation(const struct deck_capture *capture, const float *reference, double lag, double *scale) {
    int base = (int)floor(lag);
    double fraction = lag - base, cross = 0, original = 0, prepared = 0;
    for (unsigned k = 0; k < capture->runs; k++) {
        const struct capture_run *run = &capture->run[k];
        const float *native = capture->pcm + (size_t)run->at * 2;
        const float *r = reference + (size_t)(run->position - capture->low + SEARCH + base) * 2;
        for (size_t i = 0; i < run->count; i++)
            for (unsigned c = 0; c < 2; c++) {
                double a = native[i * 2 + c], b = r[i * 2 + c] * (1 - fraction) + r[(i + 1) * 2 + c] * fraction;
                cross += a * b;
                original += a * a;
                prepared += b * b;
            }
    }
    if (original < 0.00001 || prepared < 0.00001) return 0;
    if (scale) *scale = cross / prepared;
    return cross / sqrt(original * prepared);
}

static int ref_align_correlate(const struct deck_capture *capture, const float *reference,
                               double *offset_out, double *scale_out, double *score_out) {
    double peaks[16];
    int locations[16];
    for (unsigned i = 0; i < 16; i++) { peaks[i] = -1; locations[i] = -SEARCH * 2; }
    for (int lag = -SEARCH + 1; lag < SEARCH; lag++) {
        double score = ref_correlation(capture, reference, lag, 4, NULL);
        int slot = 0;
        for (int i = 0; i < 16; i++) {
            if (abs(locations[i] - lag) <= 3) { slot = i; break; }
            if (peaks[i] < peaks[slot]) slot = i;
        }
        if (score > peaks[slot]) { peaks[slot] = score; locations[slot] = lag; }
    }
    double best_score = -1, scale = 1, offset = 0, refined[16], positions[16];
    for (unsigned peak = 0; peak < 16; peak++) {
        refined[peak] = -1;
        positions[peak] = locations[peak];
        for (int part = -15; part <= 15; part++) {
            double candidate = locations[peak] + part * 0.05;
            if (candidate <= -SEARCH || candidate >= SEARCH) continue;
            double candidate_scale = 1, score = ref_fractional_correlation(capture, reference, candidate, &candidate_scale);
            if (score > refined[peak]) { refined[peak] = score; positions[peak] = candidate; }
            if (score > best_score) { best_score = score; offset = candidate; scale = candidate_scale; }
        }
    }
    *score_out = best_score;
    if (best_score < 0.995 || scale < 0.1 || scale > 8) return 0;
    for (unsigned peak = 0; peak < 16; peak++)
        if (fabs(positions[peak] - offset) > 4 && refined[peak] > best_score - 0.003) return 0;
    *offset_out = offset;
    *scale_out = scale;
    return 1;
}

/* ---- Deterministic PRNG & synthetic signal generators ---- */
static uint64_t rng_state = 0x9e3779b97f4a7c15ULL;
static float rng_f32(void) {
    uint64_t x = rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_state = x;
    return (float)((int64_t)((x * 0x2545F4914F6CDD1DULL) >> 40) - (1 << 23)) / (float)(1 << 23);
}

enum signal_kind {
    SIG_MUSIC_STEM,           /* rich broadband music: bass + chords + percussion + formants */
    SIG_OVERCUE_SINES,        /* verify_overcue.py synthetic tones (193, 557, 1297, 3719 Hz) */
    SIG_WHITE_NOISE,          /* pure i.i.d. white noise (exercises exact 4-phase stride-4) */
    SIG_HIGHFREQ_NULL,        /* 11.025 kHz modulated tone at boxcar-4 null */
    SIG_BASS_PLUS_HAT,        /* periodic 120 Hz bass + unique 5 kHz transient burst */
    SIG_PERIODIC_BASS_FS8,    /* 65-cycle periodic F3 bass + fs/8 boxcar-8 null hi-hat transient */
    SIG_FM_2500HZ,            /* 2.5 kHz FM vocal/lead presence band (tests D=8 half-bin blind spot) */
    SIG_AMBIGUOUS_TECHNO_FS8, /* 160-cycle periodic synth + repeated 8008-frame fs/8 hat (must reject) */
    SIG_PERIODIC_LOOP,        /* strictly periodic 256-frame loop (must reject as ambiguous) */
    SIG_SILENCE,              /* near-silent buffer (must reject) */
    SIG_DENORMAL              /* subnormal float32 samples ~1e-42f (must reject cleanly, zero NaN) */
};

static void fill_reference(float *ref, size_t frames, enum signal_kind kind, double rate, uint64_t seed) {
    rng_state = seed;
    double phase_mod = 0.0, ph2 = 0.0;
    for (size_t i = 0; i < frames; i++) {
        double t = (double)i / rate;
        double l = 0, r = 0;
        switch (kind) {
        case SIG_MUSIC_STEM: {
            /* Non-stationary broadband stem mix: drifting FM bass, chord progression, transient hits */
            phase_mod += 2.0 * 3.14159265358979323846 * (65.0 + 18.0 * sin(2.0 * 3.14159265358979323846 * 1.7 * t)) / rate;
            double bass = 0.35 * sin(phase_mod) + 0.15 * sin(2.0 * phase_mod + 0.4);
            double chord_env = 0.5 + 0.5 * sin(2.0 * 3.14159265358979323846 * 2.3 * t + 0.7);
            double chord = chord_env * (0.18 * sin(2.0 * 3.14159265358979323846 * (261.6 + 15.0 * sin(1.1 * t)) * t) +
                                        0.14 * sin(2.0 * 3.14159265358979323846 * (329.6 + 21.0 * cos(0.9 * t)) * t + 0.5) +
                                        0.12 * sin(2.0 * 3.14159265358979323846 * (523.2 + 37.0 * sin(2.9 * t)) * t + 1.1));
            double perc_env = exp(-fmod(t * 7.3, 1.0) * 18.0);
            double n0 = rng_f32(), n1 = rng_f32();
            l = bass + chord + 0.25 * perc_env * n0 + 0.08 * n0;
            r = bass * 0.95 + chord * 1.05 + 0.25 * perc_env * n1 + 0.08 * n1;
            break;
        }
        case SIG_OVERCUE_SINES: {
            static const double freqs[4] = {193.0, 557.0, 1297.0, 3719.0};
            for (unsigned f = 0; f < 4; f++) {
                double a = 0.12 * sin(2.0 * 3.14159265358979323846 * freqs[f] * t + freqs[f] / 100.0);
                double b = 0.12 * sin(2.0 * 3.14159265358979323846 * freqs[f] * (t + 17.0 / 96000.0) + freqs[f] / 100.0);
                l += a; r += b;
            }
            break;
        }
        case SIG_WHITE_NOISE:
            l = 0.4 * rng_f32();
            r = 0.4 * rng_f32();
            break;
        case SIG_HIGHFREQ_NULL: {
            /* Carrier at exact fs/4 (period 4 samples: boxcar-4 sum == 0) with random per-group amplitude
               so the signal is completely broadband-unique while having zero boxcar-4 energy. */
            static const double c4[4] = {0.0, 1.0, 0.0, -1.0};
            static double gl = 0.0, gr = 0.0;
            if ((i & 3u) == 0) { gl = 0.5 * rng_f32(); gr = 0.5 * rng_f32(); }
            l = gl * c4[i & 3];
            r = gr * c4[(i + 1) & 3];
            break;
        }
        case SIG_BASS_PLUS_HAT: {
            /* Strictly periodic 120 Hz bass + unique 5 kHz modulated transient */
            double bass = 0.45 * sin(2.0 * 3.14159265358979323846 * 120.0 * t);
            double hat_env = exp(-pow(((double)i - 8400.0) / 350.0, 2.0));
            double hat = 0.35 * hat_env * sin(2.0 * 3.14159265358979323846 * 5137.0 * t) * (0.6 + 0.4 * rng_f32());
            l = bass + hat;
            r = bass - hat * 0.8;
            break;
        }
        case SIG_PERIODIC_BASS_FS8: {
            /* >65 cycles of periodic 250-frame bass across +-8192 + unique fs/8 (boxcar-8 null) transient */
            double bass = 0.45 * sin(2.0 * 3.14159265358979323846 * (double)i / 250.0);
            double env = exp(-pow(((double)i - 14000.0) / 500.0, 2.0));
            double hat = 0.28 * env * sin(2.0 * 3.14159265358979323846 * (double)i / 8.0) * (0.7 + 0.3 * rng_f32());
            l = bass + hat;
            r = bass * 0.9 - hat;
            break;
        }
        case SIG_FM_2500HZ: {
            double n = rng_f32();
            double fm = 2500.0 + 350.0 * sin(2.0 * 3.14159265358979323846 * 19.0 * t) + 120.0 * n;
            phase_mod += 2.0 * 3.14159265358979323846 * fm / rate;
            ph2 += 2.0 * 3.14159265358979323846 * (fm * 1.03) / rate;
            double am = 0.5 + 0.45 * sin(2.0 * 3.14159265358979323846 * 31.0 * t + 0.3 * cos((double)i / 170.0));
            l = 0.5 * am * sin(phase_mod);
            r = 0.5 * am * cos(ph2);
            break;
        }
        case SIG_AMBIGUOUS_TECHNO_FS8: {
            double bass = 0.45 * sin(2.0 * 3.14159265358979323846 * (double)i / 104.0);
            size_t j = i % 8008u;
            double env = exp(-pow(((double)j - 5000.0) / 400.0, 2.0));
            double hat = 0.28 * env * sin(2.0 * 3.14159265358979323846 * (double)j / 8.0);
            l = bass + hat;
            r = bass * 0.9 - hat;
            break;
        }
        case SIG_PERIODIC_LOOP: {
            size_t p = i & 255u;
            double th = 2.0 * 3.14159265358979323846 * (double)p / 256.0;
            l = 0.3 * sin(th) + 0.2 * sin(3.0 * th + 0.5) + 0.15 * cos(7.0 * th);
            r = 0.3 * cos(th) + 0.2 * sin(5.0 * th + 0.2);
            break;
        }
        case SIG_SILENCE:
            l = 1e-6 * rng_f32();
            r = 1e-6 * rng_f32();
            break;
        case SIG_DENORMAL:
            ref[i * 2] = 1e-42f * (rng_f32() >= 0.0f ? 1.0f : -1.0f);
            ref[i * 2 + 1] = -1e-42f * (rng_f32() >= 0.0f ? 1.0f : -1.0f);
            continue;
        }
        ref[i * 2] = (float)l;
        ref[i * 2 + 1] = (float)r;
    }
}

static void extract_capture_runs(struct deck_capture *cap, const float *ref, size_t ref_frames,
                                 const struct capture_run *layout, unsigned nruns,
                                 double true_lag, double gain, double noise_amp, uint64_t noise_seed) {
    memset(cap, 0, sizeof(*cap));
    cap->runs = nruns;
    cap->low = layout[0].position;
    cap->high = layout[0].position + (int64_t)layout[0].count;
    for (unsigned k = 0; k < nruns; k++) {
        cap->run[k] = layout[k];
        cap->count += layout[k].count;
        if (layout[k].position < cap->low) cap->low = layout[k].position;
        int64_t end = layout[k].position + (int64_t)layout[k].count;
        if (end > cap->high) cap->high = end;
    }
    rng_state = noise_seed;
    for (unsigned k = 0; k < nruns; k++) {
        const struct capture_run *run = &cap->run[k];
        float *dst = cap->pcm + (size_t)run->at * 2;
        for (size_t i = 0; i < run->count; i++) {
            double at = (double)(run->position - cap->low + SEARCH) + (double)i + true_lag;
            for (unsigned c = 0; c < 2; c++) {
                float s = sample(ref, ref_frames, at, (int)c);
                dst[i * 2 + c] = (float)(s * gain + noise_amp * rng_f32());
            }
        }
    }
}

static void check_case(const char *name, enum signal_kind kind, double rate,
                       const struct capture_run *layout, unsigned nruns,
                       double true_lag, double gain, double noise_amp,
                       int expect_match, uint64_t seed) {
    struct deck_capture cap;
    int64_t low = layout[0].position, high = layout[0].position + (int64_t)layout[0].count;
    for (unsigned k = 0; k < nruns; k++) {
        if (layout[k].position < low) low = layout[k].position;
        if (layout[k].position + (int64_t)layout[k].count > high) high = layout[k].position + (int64_t)layout[k].count;
    }
    size_t native_count = (size_t)(high - low) + SEARCH * 2 + 2;
    float *ref = malloc(native_count * 2 * sizeof(float));
    assert(ref);
    fill_reference(ref, native_count, kind, rate, seed);
    extract_capture_runs(&cap, ref, native_count, layout, nruns, true_lag, gain, noise_amp, seed ^ 0x55aa55aaULL);

    double ref_off = 0, ref_scale = 1, ref_score = -1;
    double new_off = 0, new_scale = 1, new_score = -1;
    int ref_got = ref_align_correlate(&cap, ref, &ref_off, &ref_scale, &ref_score);
    int new_got = align_correlate(&cap, ref, native_count, &new_off, &new_scale, &new_score);

    int ok_tie_win = (expect_match < 0 && ref_got == 0 && new_got == 1 &&
                      new_score >= 0.999 && ref_score < 0.995 && fabs(new_off - true_lag) <= 0.0501);
    if ((!ok_tie_win && ref_got != new_got) || (expect_match >= 0 && new_got != expect_match)) {
        fprintf(stderr, "FAIL [%s]: ref_got=%d (off=%.3f score=%.6f) vs new_got=%d (off=%.3f score=%.6f) expect=%d\n",
                name, ref_got, ref_off, ref_score, new_got, new_off, new_score, expect_match);
        free(ref);
        exit(1);
    }
    if (new_got == 1 && ref_got == 1) {
        double off_diff = fabs(new_off - ref_off);
        double true_diff = fabs(new_off - true_lag);
        double scale_diff = fabs(new_scale - ref_scale);
        double score_diff = fabs(new_score - ref_score);
        if (off_diff > 1e-9 || true_diff > 0.06 || scale_diff > 1e-3 || score_diff > 1e-4) {
            fprintf(stderr, "FAIL [%s]: parity mismatch! true=%.3f ref=(off=%.3f scale=%.5f score=%.6f) new=(off=%.3f scale=%.5f score=%.6f)\n",
                    name, true_lag, ref_off, ref_scale, ref_score, new_off, new_scale, new_score);
            free(ref);
            exit(1);
        }
    }
    printf("PASS %-36s got=%d off=%9.3f (ref=%9.3f) score=%.6f\n",
           name, new_got, new_got ? new_off : 0.0, ref_got ? ref_off : 0.0, new_score);
    free(ref);
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec * 1e-6;
}

static void benchmark_case(const char *label, enum signal_kind kind, const struct capture_run *layout,
                           unsigned nruns, double true_lag, int iters, uint64_t seed) {
    struct deck_capture cap;
    int64_t low = layout[0].position, high = layout[0].position + (int64_t)layout[0].count;
    for (unsigned k = 0; k < nruns; k++) {
        if (layout[k].position < low) low = layout[k].position;
        if (layout[k].position + (int64_t)layout[k].count > high) high = layout[k].position + (int64_t)layout[k].count;
    }
    size_t native_count = (size_t)(high - low) + SEARCH * 2 + 2;
    float *ref = malloc(native_count * 2 * sizeof(float));
    assert(ref);
    fill_reference(ref, native_count, kind, 44100.0, seed);
    extract_capture_runs(&cap, ref, native_count, layout, nruns, true_lag, 1.3, 0.0, seed ^ 0x1234ULL);

    double off = 0, sc = 1, score = 0;
    /* warm-up */
    assert(ref_align_correlate(&cap, ref, &off, &sc, &score) == 1);
    assert(align_correlate(&cap, ref, native_count, &off, &sc, &score) == 1);

    double t0 = now_ms();
    int ref_iters = iters > 5 ? 5 : iters;
    for (int i = 0; i < ref_iters; i++) {
        int g = ref_align_correlate(&cap, ref, &off, &sc, &score);
        assert(g == 1);
    }
    double ref_ms = (now_ms() - t0) / ref_iters;

    t0 = now_ms();
    for (int i = 0; i < iters; i++) {
        int g = align_correlate(&cap, ref, native_count, &off, &sc, &score);
        assert(g == 1);
    }
    double new_ms = (now_ms() - t0) / iters;

    printf("BENCH %-30s brute=%7.3f ms  new=%7.3f ms  speedup=%6.1fx  off=%.3f\n",
           label, ref_ms, new_ms, ref_ms / new_ms, off);
    free(ref);
}

int main(void) {
    struct capture_run single2048[1] = {{10000, 0, CAPTURE}};
    struct capture_run odd2047[1] = {{10000, 0, 2047}};
    struct capture_run tiny128[1] = {{10000, 0, 128}};
    struct capture_run odd513[1] = {{10000, 0, 513}};
    /* MASTER TEMPO multi-run layout: 7 non-contiguous 280-frame runs (1960 frames) with unaligned offsets */
    struct capture_run master_tempo[7] = {
        {10000,    0, 280},
        {11317,  280, 280},
        {12891,  560, 280},
        {15003,  840, 280},
        {17419, 1120, 280},
        {20111, 1400, 280},
        {23777, 1680, 280},
    };
    /* Edge multi-run including a tiny 3-frame run (< D) */
    struct capture_run mixed_runs[4] = {
        {10000,   0, 700},
        {10901, 700,   3},
        {11505, 703, 600},
        {14002, 1303, 745},
    };

    /* 1. Zero-lag, positive & negative offsets (integer and fractional) on music stem */
    check_case("music_zero_lag",            SIG_MUSIC_STEM,    44100.0, single2048, 1,     0.00, 1.0, 0.0,   1, 101);
    check_case("music_pos_29_4",            SIG_MUSIC_STEM,    44100.0, single2048, 1,    29.40, 1.5, 0.0,   1, 102);
    check_case("music_pos_2257_4",          SIG_MUSIC_STEM,    44100.0, single2048, 1,  2257.40, 1.2, 0.0,   1, 103);
    check_case("music_pos_4096_25",         SIG_MUSIC_STEM,    44100.0, single2048, 1,  4096.25, 0.8, 0.0,   1, 104);
    check_case("music_pos_edge_8190_75",    SIG_MUSIC_STEM,    44100.0, single2048, 1,  8190.75, 1.0, 0.0,   1, 105);
    check_case("music_pos_edge_8191_5",     SIG_MUSIC_STEM,    44100.0, single2048, 1,  8191.50, 1.0, 0.0,   1, 106);
    check_case("music_neg_1_35",            SIG_MUSIC_STEM,    44100.0, single2048, 1,    -1.35, 1.0, 0.0,   1, 107);
    check_case("music_neg_512_7",           SIG_MUSIC_STEM,    44100.0, single2048, 1,  -512.70, 2.5, 0.0,   1, 108);
    check_case("music_neg_3333_15",         SIG_MUSIC_STEM,    44100.0, single2048, 1, -3333.15, 0.3, 0.0,   1, 109);
    check_case("music_neg_edge_8190_75",    SIG_MUSIC_STEM,    44100.0, single2048, 1, -8190.75, 1.0, 0.0,   1, 110);
    check_case("music_neg_edge_8191_5",     SIG_MUSIC_STEM,    44100.0, single2048, 1, -8191.50, 1.0, 0.0,   1, 111);

    /* 2. Synthetic verify_overcue.py tones across deck sample rates */
    check_case("overcue_sines_32k",         SIG_OVERCUE_SINES, 32000.0, single2048, 1,    29.40, 1.5, 0.0,   1, 201);
    check_case("overcue_sines_44k",         SIG_OVERCUE_SINES, 44100.0, single2048, 1,    29.40, 1.5, 0.0,   1, 202);
    check_case("overcue_sines_48k",         SIG_OVERCUE_SINES, 48000.0, single2048, 1,  2257.40, 1.5, 0.0,   1, 203);
    check_case("overcue_sines_96k",         SIG_OVERCUE_SINES, 96000.0, single2048, 1, -1023.60, 1.5, 0.0,   1, 204);

    /* 3. Noisy signals, gain bounds, inverted polarity, silence, ambiguous periodic */
    check_case("music_mild_noise_match",    SIG_MUSIC_STEM,    44100.0, single2048, 1,   317.25, 1.0, 0.015, 1, 301);
    check_case("music_heavy_noise_reject",  SIG_MUSIC_STEM,    44100.0, single2048, 1,   317.25, 1.0, 0.15,  0, 302);
    check_case("music_low_gain_reject",     SIG_MUSIC_STEM,    44100.0, single2048, 1,    42.00, 0.05, 0.0,  0, 303);
    check_case("music_high_gain_reject",    SIG_MUSIC_STEM,    44100.0, single2048, 1,    42.00, 9.0,  0.0,  0, 304);
    check_case("music_inverted_reject",     SIG_MUSIC_STEM,    44100.0, single2048, 1,    42.00, -1.0, 0.0,  0, 305);
    check_case("periodic_ambiguous_reject", SIG_PERIODIC_LOOP, 44100.0, single2048, 1,   100.00, 1.0,  0.0,  0, 306);
    check_case("silence_reject",            SIG_SILENCE,       44100.0, single2048, 1,     0.00, 1.0,  0.0,  0, 307);

    /* 4. Tier 2 (white noise, worst-case half-bin & fractional) + Tier 3 (boxcar-4 null) + periodic bass+hat */
    check_case("white_noise_zero",          SIG_WHITE_NOISE,   44100.0, single2048, 1,     0.00, 1.0,  0.0,  1, 401);
    check_case("white_noise_half_bin_pos",  SIG_WHITE_NOISE,   44100.0, single2048, 1,   138.00, 1.0,  0.0,  1, 402);
    check_case("white_noise_frac_neg",      SIG_WHITE_NOISE,   44100.0, single2048, 1, -2049.60, 1.2,  0.0,  1, 403);
    check_case("white_noise_noisy_match",   SIG_WHITE_NOISE,   44100.0, single2048, 1,  4502.35, 1.0, 0.015, 1, 404);
    check_case("highfreq_boxcar4_null",     SIG_HIGHFREQ_NULL, 44100.0, single2048, 1,   613.25, 1.0,  0.0,  1, 405);
    check_case("periodic_bass_unique_hat",  SIG_BASS_PLUS_HAT, 44100.0, single2048, 1,  -777.30, 1.0,  0.0,  1, 406);

    /* 5. Multi-run MASTER TEMPO & edge buffers (odd lengths, tiny capture, mixed run sizes) */
    check_case("master_tempo_music_pos",    SIG_MUSIC_STEM,    44100.0, master_tempo, 7,  1234.45, 1.1, 0.0, 1, 501);
    check_case("master_tempo_music_neg",    SIG_MUSIC_STEM,    44100.0, master_tempo, 7, -4321.65, 0.9, 0.0, 1, 502);
    check_case("master_tempo_white_noise",  SIG_WHITE_NOISE,   44100.0, master_tempo, 7,   777.20, 1.0, 0.0, 1, 503);
    check_case("edge_mixed_tiny_run",       SIG_MUSIC_STEM,    44100.0, mixed_runs,   4,  -987.35, 1.0, 0.0, 1, 504);
    check_case("edge_odd_2047_frames",      SIG_MUSIC_STEM,    44100.0, odd2047,      1,   411.80, 1.0, 0.0, 1, 505);
    check_case("edge_odd_513_frames",       SIG_WHITE_NOISE,   44100.0, odd513,       1,  -222.40, 1.0, 0.0, 1, 506);
    check_case("edge_tiny_128_frames",      SIG_MUSIC_STEM,    44100.0, tiny128,      1,   555.25, 1.0, 0.0, 1, 507);

    /* 6. Regression cases: D=8 half-bin 2.5 kHz FM blind spot, 65-cycle periodic bass + fs/8 hat, ambiguous techno, denormals */
    check_case("fm_2500hz_half_bin_100",    SIG_FM_2500HZ,            44100.0, single2048,   1,   100.00, 1.0, 0.0, 1, 601);
    check_case("fm_2500hz_half_bin_100_4",  SIG_FM_2500HZ,            44100.0, single2048,   1,   100.40, 1.0, 0.0, 1, 602);
    check_case("fm_2500hz_master_tempo",    SIG_FM_2500HZ,            44100.0, master_tempo, 7, -1988.35, 1.2, 0.0, 1, 603);
    check_case("periodic_bass_fs8_hat",     SIG_PERIODIC_BASS_FS8,    44100.0, single2048,   1,  5123.35, 1.0, 0.0, 1, 604);
    check_case("ambig_techno_fs8_4123",     SIG_AMBIGUOUS_TECHNO_FS8, 44100.0, single2048,   1,  4123.35, 1.0, 0.0, 0, 605);
    check_case("ambig_techno_fs8_1123",     SIG_AMBIGUOUS_TECHNO_FS8, 44100.0, single2048,   1,  1123.35, 1.0, 0.0, 0, 606);
    check_case("denormal_reject",           SIG_DENORMAL,             44100.0, single2048,   1,     0.00, 1.0, 0.0, 0, 607);

    /* 7. NaN / Inf / overflow / all-zero / malformed deck_capture safety checks */
    {
        size_t nc = CAPTURE + SEARCH * 2 + 2;
        float *ref = calloc(nc * 2, sizeof(float));
        assert(ref);
        struct deck_capture cap;
        memset(&cap, 0, sizeof(cap));
        cap.runs = 1; cap.count = CAPTURE; cap.low = 10000; cap.high = 10000 + CAPTURE;
        cap.run[0] = (struct capture_run){10000, 0, CAPTURE};
        double off = -99, sc = -99, score = -99;
        /* All-zero input */
        assert(align_correlate(&cap, ref, nc, &off, &sc, &score) == 0 && score == 0.0);
        /* Capture NaN / Inf / huge float32 overflow */
        fill_reference(ref, nc, SIG_MUSIC_STEM, 44100.0, 701);
        extract_capture_runs(&cap, ref, nc, single2048, 1, 123.45, 1.0, 0.0, 702);
        cap.pcm[17] = (float)NAN;
        score = -99;
        assert(align_correlate(&cap, ref, nc, &off, &sc, &score) == 0 && score == 0.0);
        extract_capture_runs(&cap, ref, nc, single2048, 1, 123.45, 1.0, 0.0, 702);
        cap.pcm[17] = INFINITY;
        score = -99;
        assert(align_correlate(&cap, ref, nc, &off, &sc, &score) == 0 && score == 0.0);
        extract_capture_runs(&cap, ref, nc, single2048, 1, 123.45, 1.0, 0.0, 702);
        cap.pcm[17] = 1e20f;
        score = -99;
        assert(align_correlate(&cap, ref, nc, &off, &sc, &score) == 0 && score == 0.0);
        /* Isolated NaN / Inf / huge spike in reference outside match window must not poison prefix sum */
        extract_capture_runs(&cap, ref, nc, single2048, 1, 123.45, 1.0, 0.0, 702);
        float saved0 = ref[0], saved1 = ref[1], saved2 = ref[2];
        ref[0] = (float)NAN; ref[1] = INFINITY; ref[2] = -1e20f;
        assert(align_correlate(&cap, ref, nc, &off, &sc, &score) == 1 && fabs(off - 123.45) < 1e-9);
        ref[0] = saved0; ref[1] = saved1; ref[2] = saved2;
        /* Malformed deck_capture bounds must reject cleanly with 0 */
        struct deck_capture bad = cap;
        bad.runs = 0;
        assert(align_correlate(&bad, ref, nc, &off, &sc, &score) == 0);
        bad = cap; bad.runs = CAPTURE_RUNS + 1;
        assert(align_correlate(&bad, ref, nc, &off, &sc, &score) == 0);
        bad = cap; bad.high = bad.low;
        assert(align_correlate(&bad, ref, nc, &off, &sc, &score) == 0);
        bad = cap; bad.run[0].at = 100; bad.run[0].count = CAPTURE;
        assert(align_correlate(&bad, ref, nc, &off, &sc, &score) == 0);
        free(ref);
        puts("PASS nan_inf_denorm_zero_bounds_checks");
    }

    /* 8. Randomized 80-case exact 0.000-frame parity sweep */
    {
        static const enum signal_kind sweep_kinds[] = {
            SIG_MUSIC_STEM, SIG_OVERCUE_SINES, SIG_WHITE_NOISE, SIG_HIGHFREQ_NULL,
            SIG_BASS_PLUS_HAT, SIG_PERIODIC_BASS_FS8, SIG_FM_2500HZ, SIG_AMBIGUOUS_TECHNO_FS8
        };
        for (unsigned s_idx = 0; s_idx < 80; s_idx++) {
            rng_state = 0xdeadbeef0000ULL + s_idx * 1337ULL;
            int step20 = (int)((int64_t)(rng_f32() * 163800.0f));
            if (step20 <= -163820) step20 = -163819;
            if (step20 >= 163820) step20 = 163819;
            double lag = (double)step20 * 0.05;
            enum signal_kind k = sweep_kinds[s_idx % 8];
            const struct capture_run *lay = (s_idx & 1u) ? master_tempo : single2048;
            unsigned nr = (s_idx & 1u) ? 7u : 1u;
            char label[48];
            snprintf(label, sizeof(label), "fuzz_%02u_kind%u", s_idx, (unsigned)k);
            check_case(label, k, 44100.0, lay, nr, lag, 0.7 + 0.1 * (s_idx % 9), 0.0, -1, 10000ULL + s_idx);
        }
    }

    puts("\n--- Speedup Benchmarks ---");
    benchmark_case("Music stem (Tier 1 D=8->2->1)", SIG_MUSIC_STEM,        single2048,   1,  2257.40, 100, 901);
    benchmark_case("MASTER TEMPO 7 runs (Tier 1)",  SIG_MUSIC_STEM,        master_tempo, 7, -1234.55, 100, 902);
    benchmark_case("White noise (Exact S4 8-lag)",  SIG_WHITE_NOISE,       single2048,   1,   138.30,  50, 903);
    benchmark_case("High-freq null (Exact S4)",     SIG_HIGHFREQ_NULL,     single2048,   1,   613.25,  50, 904);
    benchmark_case("Periodic bass+fs/8 hat (S4)",   SIG_PERIODIC_BASS_FS8, single2048,   1,  5123.35,  50, 905);

    puts("\nALL PARITY & BENCHMARK CHECKS PASSED");
    return 0;
}
