/* SPDX-License-Identifier: MIT */
#ifndef XZ_STEM_WAVE_H
#define XZ_STEM_WAVE_H
/* The three-layer STEMS waveform of a deck whose stems come live from a stems server.

   Prepared stems carry their waveform in the stem folder (stems-<stem>-waveform.2EX, written by the app with
   builder/stem_waveforms.py). Live stems have no folder, and the servers measured publish none (OverCue Desktop
   2.2.74 makes them only from the track's rekordbox analysis, after the audio; the phone and the XZ Mods app's
   server send none). So the XZ draws them itself, from the deck's own stem store: the audio the deck plays, at
   the deck's rate, with the measured alignment to the deck's own audio already applied. A column is therefore on
   the same timeline as the audio and the stock waveform by construction.

   The analysis follows stem_waveforms.py: per stem, the mono sum of both channels; three Butterworth band-passes of
   order 6 (30-250 Hz, 250 Hz-2 kHz, 2-16 kHz), zero phase, at the same lower rates; one value per band and 1/150 s
   column on 0..127; the three summed into the stem's height as xz_shana_stems_load sums a prepared file's bands.
   Where it differs, for cost (the app's exact analysis took 236 CPU-seconds for a 187 s track on the unit, r136):
   the mid and high bands' value is the peak of |band| in the column times a gain per band, not the peak of their
   Hilbert envelope (their cycles are short against a column); the low band keeps the Hilbert envelope (its cycles
   are longer than a column), computed on the band taken at 750-900 Hz, so its FFT is 1/64 of the old one and the
   only one left; the high band is a 2 kHz high-pass (3 sections, not 6); the decimation filters
   are half as long; each pass has 19 columns of context on each side, not 112; the three stems run together in
   three lanes of one vector (NEON on the unit, built by ARM GCC). It looks the same to a DJ within the tolerance of
   REPORT section 9; column positions are exact (verify_stem_wave.py). Filters: stem_wave_coeffs.h
   (gen_stem_wave_coeffs.py, from scipy).

   Threads: a builder belongs to one worker (runtime.c's stem waveform thread, nice 19); snapshots are taken under
   its lock by any thread. Never the audio thread or a deck thread. */
#include <stddef.h>
#include <stdint.h>

#define XZ_STEM_WAVE_PER_SECOND 150u
#define XZ_STEM_WAVE_BLOCK 600u /* columns analysed in one go: 4 s */
#define XZ_STEM_WAVE_CONTEXT_COLUMNS 19u /* context on each side of a pass, in columns (127 ms): the filters settle */
#ifndef XZ_STEM_WAVE_GAIN_MID
#define XZ_STEM_WAVE_GAIN_MID 1.0f
#endif
#ifndef XZ_STEM_WAVE_GAIN_HIGH
#define XZ_STEM_WAVE_GAIN_HIGH 1.0f
#endif

/* 1 when the store's rate has a profile (44.1, 48, 88.2 and 96 kHz). */
int xz_stem_wave_supported(uint32_t rate);
uint32_t xz_stem_wave_step(uint32_t rate);    /* deck frames per column */
uint32_t xz_stem_wave_context(uint32_t rate); /* deck frames of audio needed on each side of a block (step x 38) */
uint32_t xz_stem_wave_columns(uint64_t frames, uint32_t rate);

struct xz_stem_wave_work;
struct xz_stem_wave_work *xz_stem_wave_work_new(uint32_t rate);
void xz_stem_wave_work_free(struct xz_stem_wave_work *);
/* One stem, columns [0, n) of a block, n <= XZ_STEM_WAVE_BLOCK. mono: n * step + 2 * context samples from the
   block's first frame minus the context, full scale 1.0, zeros outside the track. detail: n x 3 band values. */
void xz_stem_wave_analyse(struct xz_stem_wave_work *, const float *mono, uint32_t n, uint8_t *detail);

/* ---- a deck's live stem waveform, built block by block as its store fills ---- */
struct xz_stem_wave_live {
    uint32_t generation;      /* the deck's publication it belongs to; 0: none */
    uint32_t rate, step, columns, blocks, done;
    uint64_t frames;
    uint8_t *bands;           /* columns x 3: drums, harmonics, vocal heights (each the sum of its three bands, <= 255) */
    uint8_t *block_done;      /* blocks */
    uint32_t version;         /* rises with every block added */
    uint32_t delivered;       /* generation whose complete waveform a screen took (WAVEFORMS_READY) */
    uint64_t cpu_us;          /* analysis time spent on this generation, for the log */
    char path[1024];          /* the track's path, so a screen never takes another track's waveform */
};
/* Starts over for a new generation (frees what it held). 0 done; -1 unsupported rate or no memory (stays empty). */
int xz_stem_wave_live_reset(struct xz_stem_wave_live *, uint32_t generation, uint32_t rate, uint64_t frames, const char *path);
void xz_stem_wave_live_free(struct xz_stem_wave_live *);
/* The next block not done yet, from `from` on, wrapping; UINT32_MAX when all are done. */
uint32_t xz_stem_wave_live_next(const struct xz_stem_wave_live *, uint32_t from);
/* The block containing deck frame `frame` (clamped into [0, blocks), or 0 when empty). */
uint32_t xz_stem_wave_live_block_of(const struct xz_stem_wave_live *, int64_t frame);
/* The next unfinished block walking outward from `center`: center, center+1, center-1, center+2, center-2, ...
   `*step` holds the caller's index in that walk (start at 0); returns UINT32_MAX when none remains. */
uint32_t xz_stem_wave_live_next_outward(const struct xz_stem_wave_live *, uint32_t center, uint32_t *step);
/* The deck frames block b needs: [*first, *first + *frames). */
void xz_stem_wave_live_span(const struct xz_stem_wave_live *, uint32_t b, int64_t *first, size_t *frames);
/* Analyses block b from three singles' 16-bit stereo audio of its span into heights (XZ_STEM_WAVE_BLOCK x 3); reads
   only what reset set, so it may run outside the lock that guards the builder. Returns the block's columns. */
uint32_t xz_stem_wave_live_compute(const struct xz_stem_wave_live *, struct xz_stem_wave_work *, uint32_t b, const int16_t *const stereo[3],
                                   float *mono, uint8_t *heights);
/* Stores a computed block (under the builder's lock). */
void xz_stem_wave_live_store(struct xz_stem_wave_live *, uint32_t b, const uint8_t *heights, uint32_t n);
/* compute then store, for a single thread. */
void xz_stem_wave_live_add(struct xz_stem_wave_live *, struct xz_stem_wave_work *, uint32_t b, const int16_t *const stereo[3], float *mono);
#endif
