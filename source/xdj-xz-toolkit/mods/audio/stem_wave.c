/* SPDX-License-Identifier: MIT */
/* The live STEMS waveform (stem_wave.h). The three stems go through the analysis together, one to a lane of a
   four-float vector: NEON intrinsics on the unit (built with ARM GCC: neither zig nor GCC makes NEON of generic float
   vectors without fast-math, and scalar code ran every lane one after the other), the compiler's vector extension
   elsewhere (host tests). Both multiply and add without fusing. */
#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200112L /* posix_memalign */
#endif
#include "stem_wave.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "stem_wave_coeffs.h"

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
typedef float32x4_t v4;
static inline v4 splat(float t) { return vdupq_n_f32(t); }
static inline v4 v_add(v4 a, v4 b) { return vaddq_f32(a, b); }
static inline v4 v_sub(v4 a, v4 b) { return vsubq_f32(a, b); }
static inline v4 v_mul(v4 a, v4 b) { return vmulq_f32(a, b); }
static inline v4 v_mla(v4 acc, v4 a, v4 b) { return vmlaq_f32(acc, a, b); }  /* acc + a b */
static inline v4 v_mls(v4 acc, v4 a, v4 b) { return vmlsq_f32(acc, a, b); }  /* acc - a b */
static inline v4 v_mla_n(v4 acc, v4 a, float k) { return vmlaq_n_f32(acc, a, k); }
static inline v4 v_mls_n(v4 acc, v4 a, float k) { return vmlsq_n_f32(acc, a, k); }
static inline v4 v_mul_n(v4 a, float k) { return vmulq_n_f32(a, k); }
static inline v4 v_abs(v4 a) { return vabsq_f32(a); }
static inline v4 v_max(v4 a, v4 b) { return vmaxq_f32(a, b); }
static inline v4 v_make(float a, float b, float c) { float f[4] = {a, b, c, 0}; return vld1q_f32(f); }
static inline void v_get(v4 a, float f[4]) { vst1q_f32(f, a); }
#else
typedef float v4 __attribute__((vector_size(16)));
static inline v4 splat(float t) { return (v4){t, t, t, t}; }
static inline v4 v_add(v4 a, v4 b) { return a + b; }
static inline v4 v_sub(v4 a, v4 b) { return a - b; }
static inline v4 v_mul(v4 a, v4 b) { return a * b; }
static inline v4 v_mla(v4 acc, v4 a, v4 b) { v4 t = a * b; return acc + t; }
static inline v4 v_mls(v4 acc, v4 a, v4 b) { v4 t = a * b; return acc - t; }
static inline v4 v_mla_n(v4 acc, v4 a, float k) { v4 t = a * k; return acc + t; }
static inline v4 v_mls_n(v4 acc, v4 a, float k) { v4 t = a * k; return acc - t; }
static inline v4 v_mul_n(v4 a, float k) { return a * k; }
static inline v4 v_abs(v4 a) { return (v4){fabsf(a[0]), fabsf(a[1]), fabsf(a[2]), fabsf(a[3])}; }
static inline v4 v_max(v4 a, v4 b) { return (v4){a[0] > b[0] ? a[0] : b[0], a[1] > b[1] ? a[1] : b[1], a[2] > b[2] ? a[2] : b[2], a[3] > b[3] ? a[3] : b[3]}; }
static inline v4 v_make(float a, float b, float c) { return (v4){a, b, c, 0}; }
static inline void v_get(v4 a, float f[4]) { memcpy(f, &a, sizeof a); }
#endif
/* The A9 does not fetch ahead on its own for these streams (each pass over a 3 MB band cost some 400 cycles a
   sample, r143 profile): ask for the data 16 samples (256 bytes) ahead. */
#define AHEAD 16
#define PREFETCH(p) __builtin_prefetch((const void *)(p), 0, 0)
#define PREFETCH_W(p) __builtin_prefetch((const void *)(p), 1, 0)
/* The analysis (see stem_wave.h): the mid and high bands' peak of |band| times a gain per band, measured against
   builder/stem_waveforms.py on real stems (REPORT section 9); the low band's Hilbert envelope as the app has it. */
static const float band_gain[3] = {1.0f, XZ_STEM_WAVE_GAIN_MID, XZ_STEM_WAVE_GAIN_HIGH};

/* The low band is taken every `sub` samples for its envelope: the band ends at 250 Hz and its filter (applied twice)
   has put what lies above 400 Hz some 40 dB down, so 750-900 Hz holds it (44.1/88.2 kHz: 900 Hz, 48/96 kHz: 750 Hz;
   a pass's FFT is then 4096 points, not 8192). */
static unsigned low_sub(unsigned width) { return width % 6 == 0 ? width / 6 : width / 5; }
static size_t pow2_at_least(size_t n) { size_t p = 1; while (p < n) p <<= 1; return p; }

static const struct xz_sw_profile *profile(uint32_t rate)
{
    for (unsigned i = 0; i < XZ_SW_PROFILES; i++)
        if (xz_sw_profiles[i].rate == rate) return &xz_sw_profiles[i];
    return NULL;
}
int xz_stem_wave_supported(uint32_t rate) { return profile(rate) != NULL; }
uint32_t xz_stem_wave_step(uint32_t rate) { const struct xz_sw_profile *p = profile(rate); return p ? p->step : 0; }
uint32_t xz_stem_wave_context(uint32_t rate) { return xz_stem_wave_step(rate) * XZ_STEM_WAVE_CONTEXT_COLUMNS; }
uint32_t xz_stem_wave_columns(uint64_t frames, uint32_t rate)
{
    uint32_t step = xz_stem_wave_step(rate);
    return step ? (uint32_t)((frames + step - 1) / step) : 0;
}

/* 88.2 and 96 kHz: the first stage halves the rate. Live stems at those rates come from 44.1/48 kHz sources (OverCue's
   320/147 conversion), so nothing lies above 22 kHz and the mean of each frame pair is the half-rate signal: the fill
   writes it straight into stage[1], and neither the full-rate signal nor the halving filter is needed. */
static int halved_at_fill(const struct xz_sw_profile *p) { return p->stages == 2 && p->stage[0].q == 2; }

/* Columns analysed in one pass: the whole block (no full-rate signal is kept at 88.2/96 kHz, so a block's signals
   take about 7 MB at every rate). */
static uint32_t pass_columns(uint32_t rate) { (void)rate; return XZ_STEM_WAVE_BLOCK; }

struct xz_stem_wave_work {
    const struct xz_sw_profile *p;
    uint32_t context;  /* frames on each side of a pass */
    uint32_t pass;     /* columns in one pass (pass_columns) */
    v4 *stage[3];      /* the block's signals by decimation: [0] the input, [1] after stage 0, [2] after stage 1 */
    size_t stage_len[3];
    v4 *band;          /* one band's filtered signal, then its magnitude */
    v4 *re, *im;       /* the low band's analytic signal (FFT of fft_n points) */
    float *cos_t, *sin_t;
    size_t fft_n;
    v4 peak[XZ_STEM_WAVE_BLOCK];
    uint8_t lanes[XZ_STEM_WAVE_BLOCK][3][3];
};

/* Vectors want 16-byte alignment; malloc gives 8 on the unit (32-bit ARM). Zeroed. */
static void *aligned(size_t bytes)
{
    void *p = NULL;
#ifdef _WIN32
    if (!(p = _aligned_malloc(bytes ? bytes : 16, 16))) return NULL;
#else
    if (posix_memalign(&p, 16, bytes ? bytes : 16)) return NULL;
#endif
    memset(p, 0, bytes);
    return p;
}
static void aligned_free(void *p)
{
#ifdef _WIN32
    _aligned_free(p);
#else
    free(p);
#endif
}

_Static_assert(XZ_SW_SECTIONS == 6, "the cascade is written for six sections");

#ifdef XZ_STEM_WAVE_PROFILE
/* Bench builds only (tests/stem_wave_bench.c): thread CPU seconds per stage. */
#include <time.h>
double xz_stem_wave_profile[8];
static double prof_now(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
#define PROF_START() double prof_t = prof_now()
#define PROF_MARK(i) do { double prof_n = prof_now(); xz_stem_wave_profile[i] += prof_n - prof_t; prof_t = prof_n; } while (0)
#else
#define PROF_START() do { } while (0)
#define PROF_MARK(i) do { } while (0)
#endif

struct xz_stem_wave_work *xz_stem_wave_work_new(uint32_t rate)
{
    const struct xz_sw_profile *p = profile(rate);
    if (!p) return NULL;
    struct xz_stem_wave_work *w = aligned(sizeof *w);
    if (!w) return NULL;
    w->p = p;
    w->context = p->step * XZ_STEM_WAVE_CONTEXT_COLUMNS;
    w->pass = pass_columns(rate);
    size_t len = (size_t)w->pass * p->step + 2u * w->context;
    unsigned finest = p->decimation[0];
    for (unsigned b = 1; b < 3; b++) if (p->decimation[b] < finest) finest = p->decimation[b];
    if ((!halved_at_fill(p) && !(w->stage[0] = aligned(len * sizeof(v4)))) || !(w->band = aligned((len / finest + 1) * sizeof(v4))))
        goto fail;
    for (unsigned s = 0; s < p->stages; s++) {
        size_t out = (len * p->stage[s].from + p->stage[s].to - 1) / p->stage[s].to + 1;
        if (!(w->stage[s + 1] = aligned(out * sizeof(v4)))) goto fail;
    }
    unsigned f = p->decimation[0], sub = low_sub(p->step / f);
    w->fft_n = pow2_at_least((len / f + sub - 1) / sub);
    w->re = aligned(w->fft_n * sizeof(v4));
    w->im = aligned(w->fft_n * sizeof(v4));
    w->cos_t = malloc(w->fft_n / 2 * sizeof(float));
    w->sin_t = malloc(w->fft_n / 2 * sizeof(float));
    if (!w->re || !w->im || !w->cos_t || !w->sin_t) goto fail;
    for (size_t k = 0; k < w->fft_n / 2; k++) {
        double a = -2.0 * 3.14159265358979323846 * (double)k / (double)w->fft_n;
        w->cos_t[k] = (float)cos(a);
        w->sin_t[k] = (float)sin(a);
    }
    return w;
fail:
    xz_stem_wave_work_free(w);
    return NULL;
}

void xz_stem_wave_work_free(struct xz_stem_wave_work *w)
{
    if (!w) return;
    for (unsigned s = 0; s < 3; s++) aligned_free(w->stage[s]);
    aligned_free(w->band);
    aligned_free(w->re); aligned_free(w->im); free(w->cos_t); free(w->sin_t);
    aligned_free(w);
}

/* resample_poly(x, 1, q): y[k] = sum h[i] x[k q + 10 q - i], x zero outside [0, n). Four lanes at once, four sums
   in flight. */
static size_t decimate(const v4 *x, size_t n, const struct xz_sw_stage *st, v4 *y)
{
    size_t out = (n + st->q - 1) / st->q;
    const long taps = (long)st->ntaps, half = (taps - 1) / 2;
    for (size_t k = 0; k < out; k++) {
        long centre = (long)(k * st->q) + half;
        long lo = 0, hi = taps - 1;              /* i with 0 <= centre - i < n */
        if (centre - hi < 0) hi = centre;
        if (centre - lo >= (long)n) lo = centre - (long)n + 1;
        v4 a0 = splat(0), a1 = splat(0), a2 = splat(0), a3 = splat(0);
        const v4 *at = x + centre;
        if ((size_t)centre + 4u * st->q < n) { PREFETCH(at + 2 * st->q); PREFETCH(at + 4 * st->q); }
        long i = lo;
        for (; i + 3 <= hi; i += 4) {
            a0 = v_mla_n(a0, at[-i], st->taps[i]);
            a1 = v_mla_n(a1, at[-i - 1], st->taps[i + 1]);
            a2 = v_mla_n(a2, at[-i - 2], st->taps[i + 2]);
            a3 = v_mla_n(a3, at[-i - 3], st->taps[i + 3]);
        }
        for (; i <= hi; i++) a0 = v_mla_n(a0, at[-i], st->taps[i]);
        y[k] = v_add(v_add(a0, a1), v_add(a2, a3));
    }
    return out;
}

/* The band filter: six biquads (XZ_SW_SECTIONS), run as three passes of two sections, the second a sample behind
   the first, so two recursions are in flight while all of a pass's state and coefficients stay in registers (one pass
   of six spilled its state to the stack every sample: 540 cycles a sample on the unit, r143). zero phase: forward
   over the band, then the same cascade backward; the last backward pass hands each sample, last first, to what the
   waveform keeps of it. */
#define PAIR_STEP(in, oa, ob, prev)                                                                     \
    do {                                                                                              \
        ob = v_mla_n(zb1, prev, cb[0]);                                                               \
        zb1 = v_mls_n(v_mla_n(zb2, prev, cb[1]), ob, cb[3]);                                          \
        zb2 = v_mls_n(v_mul_n(prev, cb[2]), ob, cb[4]);                                               \
        oa = v_mla_n(za1, in, ca[0]);                                                                 \
        za1 = v_mls_n(v_mla_n(za2, in, ca[1]), oa, ca[3]);                                            \
        za2 = v_mls_n(v_mul_n(in, ca[2]), oa, ca[4]);                                                 \
    } while (0)

/* Sections s and s + 1 over x[0, m) into y (in place allowed), forward or backward. */
static void pair_pass(const float *sos, const v4 *x, v4 *y, size_t m, int backward)
{
    const float ca[5] = {sos[0], sos[1], sos[2], sos[3], sos[4]}, cb[5] = {sos[5], sos[6], sos[7], sos[8], sos[9]};
    v4 za1 = splat(0), za2 = splat(0), zb1 = splat(0), zb2 = splat(0), prev = splat(0), oa, ob;
    if (!backward) {
        for (size_t k = 0; k < m; k++) {
            if (k + AHEAD < m) { PREFETCH(&x[k + AHEAD]); PREFETCH_W(&y[k + AHEAD]); }
            PAIR_STEP(x[k], oa, ob, prev);
            if (k) y[k - 1] = ob;
            prev = oa;
        }
        PAIR_STEP(splat(0), oa, ob, prev);
        y[m - 1] = ob;
    } else {
        for (size_t k = 0; k < m; k++) {
            if (k + AHEAD < m) { PREFETCH(&x[m - 1 - k - AHEAD]); PREFETCH_W(&y[m - 1 - k - AHEAD]); }
            PAIR_STEP(x[m - 1 - k], oa, ob, prev);
            if (k) y[m - k] = ob;
            prev = oa;
        }
        PAIR_STEP(splat(0), oa, ob, prev);
        y[0] = ob;
    }
}

/* One section alone (an odd cascade's last), in place, forward or backward. */
static void single_pass(const float *c, v4 *y, size_t m, int backward)
{
    const float b0 = c[0], b1 = c[1], b2 = c[2], a1 = c[3], a2 = c[4];
    v4 z1 = splat(0), z2 = splat(0);
    for (size_t k = 0; k < m; k++) {
        size_t i = backward ? m - 1 - k : k;
        if (k + AHEAD < m) PREFETCH_W(&y[backward ? i - AHEAD : i + AHEAD]);
        v4 in = y[i], out = v_mla_n(z1, in, b0);
        z1 = v_mls_n(v_mla_n(z2, in, b1), out, a1);
        z2 = v_mls_n(v_mul_n(in, b2), out, a2);
        y[i] = out;
    }
}

/* Forward: y = cascade(x) (`sections` of them), rest at the start. */
static void filter_forward(const float *sos, unsigned sections, const v4 *x, size_t m, v4 *y)
{
    const v4 *from = x;
    unsigned s = 0;
    for (; s + 2 <= sections; s += 2, from = y) pair_pass(sos + 5u * s, from, y, m, 0);
    if (s < sections) {
        if (from != y) memcpy(y, from, m * sizeof *y);
        single_pass(sos + 5u * s, y, m, 0);
    }
}

/* Backward over y in place, rest at the end: every section but the last two, which are the consumer's pass (an odd
   section goes first: a cascade's sections commute). */
static void filter_backward_but_two(const float *sos, unsigned sections, v4 *y, size_t m)
{
    if (sections & 1) single_pass(sos + 5u * (sections - 1), y, m, 1);
    for (unsigned s = 0; s + 2 < sections - (sections & 1); s += 2) pair_pass(sos + 5u * s, y, y, m, 1);
}

/* The last backward pass: |result| peaks per column into peak[0, n), for the columns [margin, margin + n * width). */
static void filter_backward_peaks(const float *sos, unsigned sections, v4 *y, size_t m, size_t margin, size_t width, uint32_t n, v4 *peak)
{
    filter_backward_but_two(sos, sections, y, m);
    const float *c = sos + 5u * ((sections & ~1u) - 2);
    const float ca[5] = {c[0], c[1], c[2], c[3], c[4]}, cb[5] = {c[5], c[6], c[7], c[8], c[9]};
    v4 za1 = splat(0), za2 = splat(0), zb1 = splat(0), zb2 = splat(0), prev = splat(0), oa, ob;
    for (uint32_t i = 0; i < n; i++) peak[i] = splat(0);
    size_t end = margin + (size_t)n * width, left = width;
    uint32_t col = n - 1;
    for (size_t k = 0; k <= m; k++) {
        if (k + AHEAD < m) PREFETCH(&y[m - 1 - k - AHEAD]);
        PAIR_STEP(k < m ? y[m - 1 - k] : splat(0), oa, ob, prev);
        prev = oa;
        if (!k) continue;
        size_t i = m - k;                     /* the sample ob belongs to */
        if (i >= end || i < margin) continue;
        peak[col] = v_max(peak[col], v_abs(ob));
        if (!--left) { left = width; col--; }
    }
}

/* The last backward pass: every sub-th sample of the result into outs[0, ceil(m / sub)). */
static void filter_backward_sub(const float *sos, unsigned sections, v4 *y, size_t m, unsigned sub, v4 *outs)
{
    filter_backward_but_two(sos, sections, y, m);
    const float *c = sos + 5u * ((sections & ~1u) - 2);
    const float ca[5] = {c[0], c[1], c[2], c[3], c[4]}, cb[5] = {c[5], c[6], c[7], c[8], c[9]};
    v4 za1 = splat(0), za2 = splat(0), zb1 = splat(0), zb2 = splat(0), prev = splat(0), oa, ob;
    size_t r = (m - 1) % sub, j = (m - 1) / sub;
    for (size_t k = 0; k <= m; k++) {
        if (k + AHEAD < m) PREFETCH(&y[m - 1 - k - AHEAD]);
        PAIR_STEP(k < m ? y[m - 1 - k] : splat(0), oa, ob, prev);
        prev = oa;
        if (!k) continue;
        if (!r) { outs[j] = ob; j--; r = sub; }
        r--;
    }
}

static void fft(struct xz_stem_wave_work *w, int inverse)
{
    v4 *re = w->re, *im = w->im;
    size_t n = w->fft_n;
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j |= bit;
        if (i < j) { v4 t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        size_t half = len / 2, stride = n / len;
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < half; k++) {
                v4 wr = splat(w->cos_t[k * stride]), wi = splat(inverse ? -w->sin_t[k * stride] : w->sin_t[k * stride]);
                size_t a = i + k, b = a + half;
                v4 tr = v_mls(v_mul(re[b], wr), im[b], wi), ti = v_mla(v_mul(re[b], wi), im[b], wr);
                re[b] = v_sub(re[a], tr); im[b] = v_sub(im[a], ti);
                re[a] = v_add(re[a], tr); im[a] = v_add(im[a], ti);
            }
    }
}

/* |analytic signal| of the k samples in w->re (scipy.signal.hilbert zero padded to fft_n), into y[0, k). */
static void envelope(struct xz_stem_wave_work *w, size_t k, v4 *y)
{
    size_t n = w->fft_n;
    for (size_t i = 0; i < n; i++) { if (i >= k) w->re[i] = splat(0); w->im[i] = splat(0); }
    fft(w, 0);
    for (size_t i = 1; i < n / 2; i++) { w->re[i] = v_mul(w->re[i], splat(2)); w->im[i] = v_mul(w->im[i], splat(2)); }
    for (size_t i = n / 2 + 1; i < n; i++) w->re[i] = w->im[i] = splat(0);
    fft(w, 1);
    v4 scale = splat(1.0f / (float)n);
    for (size_t i = 0; i < k; i++) {
        v4 r = v_mul(w->re[i], scale), q = v_mul(w->im[i], scale);
        float e2[4];
        v_get(v_mla(v_mul(r, r), q, q), e2);
        y[i] = v_make(sqrtf(e2[0]), sqrtf(e2[1]), sqrtf(e2[2]));
    }
}

/* The low band's height at column c: the peak of its envelope over the column. */
static void column_peaks(const v4 *mag, size_t margin, size_t width, uint32_t n, v4 *peak)
{
    for (uint32_t c = 0; c < n; c++) {
        size_t lo = margin + (size_t)c * width, hi = lo + width;
        v4 most = splat(0);
        for (size_t i = lo; i < hi; i++) most = v_max(most, mag[i]);
        peak[c] = most;
    }
}

/* Band values (0..127) of up to three signals at once: lanes 0-2 of stage[0][0, n * step + 2 * context), or of
   stage[1][0, half that) when halved_at_fill. */
static void analyse_lanes(struct xz_stem_wave_work *w, uint32_t n)
{
    const struct xz_sw_profile *p = w->p;
    size_t len = (size_t)n * p->step + 2u * w->context;
    w->stage_len[0] = len;
    unsigned factor_of[3] = {1, 0, 0};
    PROF_START();
    unsigned first = 0;
    if (halved_at_fill(p)) { w->stage_len[1] = len / 2; factor_of[1] = 2; first = 1; }
    for (unsigned s = first; s < p->stages; s++) {
        unsigned from = 0;
        for (unsigned k = 0; k <= s; k++) if (factor_of[k] == p->stage[s].from) from = k;
        w->stage_len[s + 1] = decimate(w->stage[from], w->stage_len[from], &p->stage[s], w->stage[s + 1]);
        factor_of[s + 1] = p->stage[s].to;
    }
    PROF_MARK(0);
    for (unsigned b = 0; b < 3; b++) {
        unsigned f = p->decimation[b], k = 0;
        for (unsigned i = 0; i <= p->stages; i++) if (factor_of[i] == f) k = i;
        size_t m = len / f, margin = w->context / f, width = p->step / f;
        filter_forward(p->sos[b], p->sections[b], w->stage[k], m, w->band);
        PROF_MARK(1 + 2 * b);
        if (b == 0) {
            unsigned sub = low_sub((unsigned)width);
            filter_backward_sub(p->sos[b], p->sections[b], w->band, m, sub, w->re);
            envelope(w, (m + sub - 1) / sub, w->band);
            column_peaks(w->band, margin / sub, width / sub, n, w->peak);
        } else {
            filter_backward_peaks(p->sos[b], p->sections[b], w->band, m, margin, width, n, w->peak);
        }
        PROF_MARK(2 + 2 * b);
        for (uint32_t c = 0; c < n; c++) {
            float v4f[4];
            v_get(w->peak[c], v4f);
            for (unsigned s = 0; s < 3; s++) {
                float v = rintf(v4f[s] * band_gain[b] * 127.0f);
                w->lanes[c][s][b] = (uint8_t)(v > 127 ? 127 : v < 0 ? 0 : v);
            }
        }
    }
}

void xz_stem_wave_analyse(struct xz_stem_wave_work *w, const float *mono, uint32_t n, uint8_t *detail)
{
    for (uint32_t c0 = 0; c0 < n; c0 += w->pass) {
        uint32_t cols = n - c0 < w->pass ? n - c0 : w->pass;
        size_t len = (size_t)cols * w->p->step + 2u * w->context;
        const float *in = mono + (size_t)c0 * w->p->step;
        if (halved_at_fill(w->p))
            for (size_t i = 0; i < len / 2; i++) w->stage[1][i] = v_make((in[2 * i] + in[2 * i + 1]) * 0.5f, 0, 0);
        else
            for (size_t i = 0; i < len; i++) w->stage[0][i] = v_make(in[i], 0, 0);
        analyse_lanes(w, cols);
        for (uint32_t c = 0; c < cols; c++)
            for (unsigned b = 0; b < 3; b++) detail[(size_t)(c0 + c) * 3 + b] = w->lanes[c][0][b];
    }
}

/* ---- live builder ---- */
void xz_stem_wave_live_free(struct xz_stem_wave_live *l)
{
    free(l->bands);
    free(l->block_done);
    memset(l, 0, sizeof *l);
}

int xz_stem_wave_live_reset(struct xz_stem_wave_live *l, uint32_t generation, uint32_t rate, uint64_t frames, const char *path)
{
    uint32_t delivered = l->delivered;
    xz_stem_wave_live_free(l);
    l->delivered = delivered == generation ? delivered : 0;
    l->generation = generation;
    if (!xz_stem_wave_supported(rate) || !frames || frames > (uint64_t)rate * 3600u) return -1;
    l->rate = rate;
    l->frames = frames;
    l->step = xz_stem_wave_step(rate);
    l->columns = xz_stem_wave_columns(frames, rate);
    l->blocks = (l->columns + XZ_STEM_WAVE_BLOCK - 1) / XZ_STEM_WAVE_BLOCK;
    l->bands = calloc(l->columns, 3);
    l->block_done = calloc(l->blocks, 1);
    if (!l->bands || !l->block_done) { xz_stem_wave_live_free(l); l->generation = generation; return -1; }
    if (path) {
        size_t n = strlen(path);
        if (n >= sizeof l->path) n = sizeof l->path - 1;
        memcpy(l->path, path, n);
        l->path[n] = 0;
    }
    return 0;
}

uint32_t xz_stem_wave_live_next(const struct xz_stem_wave_live *l, uint32_t from)
{
    for (uint32_t i = 0; i < l->blocks; i++) {
        uint32_t b = (from + i) % l->blocks;
        if (!l->block_done[b]) return b;
    }
    return UINT32_MAX;
}

uint32_t xz_stem_wave_live_block_of(const struct xz_stem_wave_live *l, int64_t frame)
{
    if (!l || !l->blocks || !l->step || frame <= 0) return 0;
    uint64_t col = (uint64_t)frame / l->step;
    uint64_t blk = col / XZ_STEM_WAVE_BLOCK;
    return blk >= l->blocks ? l->blocks - 1 : (uint32_t)blk;
}

uint32_t xz_stem_wave_live_next_outward(const struct xz_stem_wave_live *l, uint32_t center, uint32_t *step)
{
    if (!l || !l->block_done || !l->blocks || l->done >= l->blocks) return UINT32_MAX;
    if (center >= l->blocks) center = l->blocks - 1;
    uint32_t k = step ? *step : 0;
    for (;; k++) {
        uint32_t b;
        if (k == 0) {
            b = center;
        } else {
            uint32_t d = (k + 1u) / 2u;
            if (d >= l->blocks) {
                if (step) *step = k;
                return UINT32_MAX;
            }
            if (k & 1u) {
                if (d > l->blocks - 1u - center) continue;
                b = center + d;
            } else {
                if (d > center) continue;
                b = center - d;
            }
        }
        if (!l->block_done[b]) {
            if (step) *step = k + 1u;
            return b;
        }
    }
}

void xz_stem_wave_live_span(const struct xz_stem_wave_live *l, uint32_t b, int64_t *first, size_t *frames)
{
    uint32_t c0 = b * XZ_STEM_WAVE_BLOCK, n = l->columns - c0 < XZ_STEM_WAVE_BLOCK ? l->columns - c0 : XZ_STEM_WAVE_BLOCK;
    uint32_t context = xz_stem_wave_context(l->rate);
    *first = (int64_t)c0 * l->step - context;
    *frames = (size_t)n * l->step + 2u * context;
}

uint32_t xz_stem_wave_live_compute(const struct xz_stem_wave_live *l, struct xz_stem_wave_work *w, uint32_t b, const int16_t *const stereo[3],
                                   float *mono, uint8_t *heights)
{
    int64_t first;
    size_t frames;
    xz_stem_wave_live_span(l, b, &first, &frames);
    uint32_t n = (uint32_t)((frames - 2u * xz_stem_wave_context(l->rate)) / l->step);
    /* stem_waveforms.py: the sum of both channels over 2 x 32768 is full scale (the store holds the stems as the
       server wrote them; a server's headroom gain is one level for the whole track, which the display's own
       normalization takes out). The three stems go through the analysis together, one to a lane. */
    (void)mono;
    const float scale = 1.0f / 65536.0f;
    int halve = halved_at_fill(w->p);
    v4 *x = halve ? w->stage[1] : w->stage[0];
    (void)frames;
    for (uint32_t c0 = 0; c0 < n; c0 += w->pass) {
        uint32_t cols = n - c0 < w->pass ? n - c0 : w->pass;
        size_t len = (size_t)cols * l->step + 2u * w->context, at = (size_t)c0 * l->step;
        const int16_t *d = stereo[0] + 2 * at, *h = stereo[1] + 2 * at, *v = stereo[2] + 2 * at;
        size_t i = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
        /* Four frames at a time: each stem's L + R (exact in 32 bits), to float, scaled, then turned so that each
           frame is one vector of the three stems (the same numbers as the loop below). */
        for (; i + 4 <= len; i += 4) {
            if (i + 4 * AHEAD < len) { PREFETCH(d + 2 * (i + 4 * AHEAD)); PREFETCH(h + 2 * (i + 4 * AHEAD)); PREFETCH(v + 2 * (i + 4 * AHEAD)); PREFETCH_W(&x[i + AHEAD]); }
            int16x4x2_t sd = vld2_s16(d + 2 * i), sh = vld2_s16(h + 2 * i), sv = vld2_s16(v + 2 * i);
            float32x4_t fd = vmulq_n_f32(vcvtq_f32_s32(vaddl_s16(sd.val[0], sd.val[1])), scale);
            float32x4_t fh = vmulq_n_f32(vcvtq_f32_s32(vaddl_s16(sh.val[0], sh.val[1])), scale);
            float32x4_t fv = vmulq_n_f32(vcvtq_f32_s32(vaddl_s16(sv.val[0], sv.val[1])), scale);
            float32x4x2_t t0 = vtrnq_f32(fd, fh), t1 = vtrnq_f32(fv, vdupq_n_f32(0));
            v4 f0 = vcombine_f32(vget_low_f32(t0.val[0]), vget_low_f32(t1.val[0]));
            v4 f1 = vcombine_f32(vget_low_f32(t0.val[1]), vget_low_f32(t1.val[1]));
            v4 f2 = vcombine_f32(vget_high_f32(t0.val[0]), vget_high_f32(t1.val[0]));
            v4 f3 = vcombine_f32(vget_high_f32(t0.val[1]), vget_high_f32(t1.val[1]));
            if (halve) {
                x[i / 2] = vmulq_n_f32(vaddq_f32(f0, f1), 0.5f);
                x[i / 2 + 1] = vmulq_n_f32(vaddq_f32(f2, f3), 0.5f);
            } else {
                x[i] = f0; x[i + 1] = f1; x[i + 2] = f2; x[i + 3] = f3;
            }
        }
#endif
        for (; i < len; i++) {
            if (halve) {
                if (i & 1) continue;
                v4 a = v_make(((float)d[2 * i] + (float)d[2 * i + 1]) * scale, ((float)h[2 * i] + (float)h[2 * i + 1]) * scale,
                              ((float)v[2 * i] + (float)v[2 * i + 1]) * scale);
                v4 b = v_make(((float)d[2 * i + 2] + (float)d[2 * i + 3]) * scale, ((float)h[2 * i + 2] + (float)h[2 * i + 3]) * scale,
                              ((float)v[2 * i + 2] + (float)v[2 * i + 3]) * scale);
                x[i / 2] = v_mul_n(v_add(a, b), 0.5f);
                continue;
            }
            if (i + 4 * AHEAD < len) { PREFETCH(d + 2 * (i + 4 * AHEAD)); PREFETCH(h + 2 * (i + 4 * AHEAD)); PREFETCH(v + 2 * (i + 4 * AHEAD)); PREFETCH_W(&x[i + AHEAD]); }
            x[i] = v_make(((float)d[2 * i] + (float)d[2 * i + 1]) * scale, ((float)h[2 * i] + (float)h[2 * i + 1]) * scale,
                          ((float)v[2 * i] + (float)v[2 * i + 1]) * scale);
        }
        analyse_lanes(w, cols);
        for (uint32_t c = 0; c < cols; c++)
            for (unsigned s = 0; s < 3; s++) {
                unsigned e = w->lanes[c][s][0] + w->lanes[c][s][1] + w->lanes[c][s][2];
                heights[(size_t)(c0 + c) * 3 + s] = (uint8_t)(e > 255 ? 255 : e);
            }
    }
    return n;
}

void xz_stem_wave_live_store(struct xz_stem_wave_live *l, uint32_t b, const uint8_t *heights, uint32_t n)
{
    if (b >= l->blocks || l->block_done[b]) return;
    memcpy(l->bands + (size_t)b * XZ_STEM_WAVE_BLOCK * 3, heights, (size_t)n * 3);
    l->block_done[b] = 1;
    l->done++;
    l->version++;
}

void xz_stem_wave_live_add(struct xz_stem_wave_live *l, struct xz_stem_wave_work *w, uint32_t b, const int16_t *const stereo[3], float *mono)
{
    uint8_t heights[XZ_STEM_WAVE_BLOCK * 3];
    xz_stem_wave_live_store(l, b, heights, xz_stem_wave_live_compute(l, w, b, stereo, mono, heights));
}
