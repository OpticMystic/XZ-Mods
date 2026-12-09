/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_AUDIO_RUNTIME_H
#define XZ_AUDIO_RUNTIME_H
#include "stems.h"
#include "overcue.h"
#include <stdint.h>
struct xz_audio_batch {void *previous,*deck,*publication;uint32_t generation;};
void xz_audio_batch_begin(int deck,int32_t position,struct xz_audio_batch *);
void xz_audio_batch_end(struct xz_audio_batch *);
void xz_audio_hint_position(int deck,int32_t frame);
void xz_audio_hint_paused(int deck,int paused);

enum xz_audio_state {
    XZ_AUDIO_STOPPED, XZ_AUDIO_WAITING_TRACK, XZ_AUDIO_LOADING_TRACK,
    XZ_AUDIO_SOURCE_UNSUPPORTED, XZ_AUDIO_CACHE_MISSING,
    XZ_AUDIO_CACHE_AMBIGUOUS, XZ_AUDIO_DECODING, XZ_AUDIO_DECODE_FAILED,
    XZ_AUDIO_ALIGNMENT_BLOCKED, XZ_AUDIO_EXPERIMENTAL_READY,
    XZ_AUDIO_HOOK_FAILED, XZ_AUDIO_DISABLED, XZ_AUDIO_CACHE_CHOICE_INVALID,
    XZ_AUDIO_PREPARED_ALIGNING, XZ_AUDIO_PREPARED_BUFFERING, XZ_AUDIO_PREPARED_ERROR
};
struct xz_audio_status {
    enum xz_audio_state state;
    uint32_t generation;
    uint32_t reader_rate;
    uint32_t reader_frames;
    uint32_t mixed_blocks;
    uint32_t skipped_blocks; /* not mixed after the native read, plus stream_miss_blocks */
    /* Stream-hook blocks by what proved or failed to prove the native audio (runtime.c prove_source).
     * moved: the ring window moved during the read, span covered before and after, mixed.
     * cue: the ring did not cover, an unchanged stored cue buffer did, mixed.
     * miss: the stock zero-filled the block, left as stock. unproven: no source proven, left as stock.
     * identity: track, generation or stem engine changed during the read, left as stock.
     * stream_miss: the stream had no stem audio for a mixed block (overcue_stream.c). */
    uint32_t moved_blocks, cue_blocks, miss_blocks, unproven_blocks, identity_blocks, stream_miss_blocks;
    size_t pcm_bytes;
    char path[1024];
    int prepared, alignment_frames;
    float alignment_correlation;
    size_t retained_stems_bytes;
    unsigned stem_count;
    uint32_t starve_runs, starve_last_frames, starve_max_frames, starve_last_ms, starve_max_ms;
    uint32_t flat_chunks, flat_built, flat_ms; /* stem store: chunks of the track, built now, first whole build time */
    /* Stem store: segments held, granted, needed for the whole track; pool class; built audio ahead and behind. */
    uint32_t store_held, store_grant, store_need, store_class, store_lead_ms, store_behind_ms;
    int stems_whole; /* the stems need nothing more from the stick */
    int stems_wait_ram; /* stems held back until their files fit in RAM; nothing is read from the USB */
    /* Live stems: how the timeline was lined up (enum xz_oc_aligned_from), its offset and the playing deck's check, in
       1/1000 deck frames (0 until known). */
    int aligned_from;
    int32_t aligned_milli, checked_milli;
    int32_t stem_diag[12]; /* xz_oc_stream_diag of a prepared stream */
    enum xz_oc_starvation starvation, starve_fallback;
    char format_name[32], error[160];
};
int xz_audio_start(void);
void xz_audio_stop(void);
void xz_audio_set_enabled(int enabled);
void xz_audio_set_levels(int deck, struct xz_stem_levels levels);
void xz_audio_set_levels4(int deck, const float levels[4]);
/* UI controls bind to a source generation; a late command cannot affect the next track. */
int xz_audio_set_levels4_for_generation(int deck,uint32_t generation,const float levels[4]);
/* Places the deck's stem store keeps ready besides the playhead, in ms of the track (cue point, hot cues): at most
 * XZ_AUDIO_ANCHORS - 1 of them; the track start is always kept. Control threads only. */
#define XZ_AUDIO_ANCHORS 11u
int xz_audio_set_anchors(int deck,uint32_t generation,const uint32_t *ms,unsigned count);
int xz_audio_get_status(int deck, struct xz_audio_status *out);
int xz_audio_waveform(int deck, unsigned role, unsigned char *bins, size_t count, float *progress);
/* The live STEMS waveform of a deck whose stems come live (stem_wave.h), for the screen drawing `path`. 1: a copy of
   the whole track's columns (150 a second; drums, harmonics, vocal heights; *bands malloc'd, the caller frees);
   0: this track's live stems are on their way and the waveform is not all in yet (ask again); -1: none for this
   track (no live stems, another track, prepared stems). Any thread but the audio and deck threads. */
int xz_audio_live_stem_wave(int deck, const char *path, uint8_t **bands, uint32_t *count);
/* Progressive live STEMS waveform snapshot (stem_wave.h): delivers analysed blocks as they finish, even before the
   whole track is complete (or when RAM caps keep only a window). *version is in/out (0 for none; updated on return 1).
   Returns: 1 newer snapshot copied (*bands: *count x 3 malloc'd; *block_done: *blocks malloc'd if non-NULL;
   *complete = 1 when all blocks are done); 2 unchanged version (no allocation); 0 live stems active, 0 blocks yet;
   -1 none for this track. Marks WAVEFORMS_READY only when *complete == 1. Any thread but the audio and deck threads. */
int xz_audio_live_stem_wave_snapshot(int deck, const char *path, uint32_t *version,
                                     uint8_t **bands, uint32_t *count,
                                     uint8_t **block_done, uint32_t *blocks,
                                     uint32_t *done_blocks, int *complete);
/* The generation whose complete live stem waveform a screen took (WAVEFORMS_READY); 0 none. */
uint32_t xz_audio_live_stem_wave_delivered(int deck);
/* 1 when the live STEMS waveform is switched on (XZ_MODS_LIVE_STEM_WAVE, else the build's default); read at start. */
int xz_audio_live_stem_wave_wanted(void);
/* Audio-thread lookup for a manager captured by the successful load snapshot.
 * Atomic 32-bit reads only. The returned generation changes only for a true
 * stream discontinuity: load, unload, or runtime stop. Stem enable/disable does
 * not invalidate the identity. */
uint32_t xz_audio_output_epoch(unsigned deck); /* Published owner only; no native reads. */
int xz_audio_output_deck(const void *manager, uint32_t *rate_out,
                         uint32_t *generation_out);
const char *xz_audio_state_name(enum xz_audio_state state);
/* Host/target self-test for publication and load-generation cancellation.
 * Does not install hooks, read firmware or access any device. */
int xz_audio_lifecycle_self_test(void);
#endif
