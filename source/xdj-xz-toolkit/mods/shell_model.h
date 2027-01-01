/* SPDX-License-Identifier: MIT */
#ifndef XZ_SHELL_MODEL_H
#define XZ_SHELL_MODEL_H
/* Fills the FLAGSHIP shell model from the deck's own state, using only the read contracts proven in
   VJToolsLibrary docs/research/2026-10-18-xz-shell-abi.md section 7 (R3 stat frames, R4 settings,
   R5 title text, R6 cautions) plus what the runtime already reads (key snapshot, native clock grid,
   PWV7 waves). A field that cannot be read this tick keeps its known bit clear. */
#include <stddef.h>
#include <stdint.h>
#include "shell/shell.h"

/* The unit's own players. The native reads, the runtime's per-deck state and its frame input cover
   these; the shell model holds up to XZ_SHELL_DECKS. */
#define XZ_SHELL_NATIVE_DECKS 2

/* Everything the model points into lives here or, for the beat grid (xz_shell_model_set_grid), with the caller,
   so the model never points at native memory. */
struct xz_shell_model_storage;
size_t xz_shell_model_storage_size(void);

/* Reads native memory through this function only (the runtime passes xz_read_memory; host tests pass a
   fake image). Returns 0 on success; a failed read leaves the destination untouched. */
typedef int (*xz_shell_read_fn)(uintptr_t address, void *destination, size_t length);

/* Refreshes model and storage. Safe on the Flip thread: reads only, double-reads mutable cells, never
   calls native functions. now_ms is a monotonic clock. Returns a bitmask of decks whose loaded track
   changed (bit 0 deck 1, bit 1 deck 2) so the caller can start a waveform load. */
unsigned xz_shell_model_refresh(struct xz_shell_model *model, struct xz_shell_model_storage *storage,
                                xz_shell_read_fn read, uint32_t now_ms);

/* The most beats a deck's grid holds: ANLZ grids as anlz_extra.c reads them (GRID_CAP there), about 9.5 hours
   at 174 BPM. A two hour set at 174 BPM has 21,000. */
#define XZ_SHELL_GRID_CAP 100000u
/* The deck's beat grid, from its load until it is replaced (NULL clears it). Borrowed, not copied: a long set's
   grid is too large to copy on every refresh. The caller keeps the array unchanged until another grid is set and
   the next refresh is done, and has checked it (beats 1..4, times from 0 that never go back). More than
   XZ_SHELL_GRID_CAP beats clear the grid. Same serialized path as refresh and render. */
void xz_shell_model_set_grid(struct xz_shell_model_storage *storage, int deck,
                             const struct xz_shell_beat *beats, uint32_t count);

/* Hands decoded waveform data for one deck to the model (called by the runtime's worker after it loads
   the deck's PWV7 analysis; NULL clears it). Columns are copied into storage. */
void xz_shell_model_set_wave(struct xz_shell_model_storage *storage, int deck,
                             const struct xz_shell_column *scroll, size_t scroll_count, uint32_t scroll_span_ms,
                             const struct xz_shell_column *overview, size_t overview_count, uint32_t overview_span_ms);

/* The deck's stem layer (columns low = drums, mid = harmonics, high = vocal, from its OverCue bundle;
   NULL clears it). Published as xz_shell_deck.stems with XZ_SHELL_F_STEM_WAVE once shell.h defines
   XZ_SHELL_HAS_STEM_WAVE; a new track clears it with the other waves. */
void xz_shell_model_set_stems(struct xz_shell_model_storage *storage, int deck,
                              const struct xz_shell_column *stems, size_t count, uint32_t span_ms);
/* Partial live stem layer: same as xz_shell_model_set_stems with a validity bitset ((count + 7) / 8 bytes,
   bit i = column i analysed). valid == NULL marks all columns valid (complete waveform). */
void xz_shell_model_set_stems_partial(struct xz_shell_model_storage *storage, int deck,
                                      const struct xz_shell_column *stems, const uint8_t *valid,
                                      size_t count, uint32_t span_ms);
int xz_shell_model_has_stems(const struct xz_shell_model_storage *storage, int deck);
/* The names of the loaded track's hot cues, copied (NULL clears them; a new track clears them too). A cue gets its name
   as its comment while it is still where the name was given (shell.h xz_shell_hot_name). */
void xz_shell_model_set_hot_names(struct xz_shell_model_storage *storage, int deck,
                                  const struct xz_shell_hot_name names[XZ_SHELL_HOT_CUES]);

/* Legacy raw browse caution ID for diagnostics. Visibility is owned by stock_dialog.c live-window reads. */
uint32_t xz_shell_model_caution(const struct xz_shell_model_storage *storage);

/* Values the runtime already reads elsewhere (key snapshot, native clock bar phase, loaded and
   playing, source device kind 2/3). Copied on the next refresh; call it on the same serialized path as
   refresh and render. */
void xz_shell_model_set_input(struct xz_shell_model_storage *storage, int deck,
                              const struct xz_shell_deck *input, unsigned device_kind);

/* Guard failures counted per read family: [0] R3 stat frames, [1] R4 settings, [2] R5 title, [3] R6 caution. */
void xz_shell_model_diagnostics(const struct xz_shell_model_storage *storage, uint32_t out[4]);

/* BEAT FX guard failures (getBfxState and its field loads), and how many deck refreshes republished the
   last complete snapshot because a read was torn or unstable (at most 250 ms per snapshot). */
uint32_t xz_shell_model_fx_failures(const struct xz_shell_model_storage *storage);
uint32_t xz_shell_model_holds(const struct xz_shell_model_storage *storage);
/* The last stable BEAT FX record (12 bytes, as getBfxState copies it). 0 when none was read yet. Debug: the
   channel selector byte (+1) and LEVEL/DEPTH have no proven label mapping; the runtime logs the raw record
   so a selector sweep on the deck can prove one. */
int xz_shell_model_fx_raw(const struct xz_shell_model_storage *storage, unsigned char out[12]);

/* The playing BPM x100 of the native deck that is MASTER, from the same stat frames and guard as the refresh,
   for DECK 3 / 4 SYNC. 0 when neither deck is master or a read fails. Reads only and keeps no state, so any
   thread may call it, with or without the shell running. */
int32_t xz_shell_model_master_bpm(xz_shell_read_fn read);

/* The title stock shows for native deck 0/1 (the R5 record), as UTF-8 cut at a character boundary to fit cap.
   1 = title, 0 = none or malformed, -1 = the record could not be read stably. Reads only and keeps no state,
   so any thread may call it (the tracklist sampler does). */
int xz_shell_model_title(xz_shell_read_fn read, unsigned deck, char *out, size_t cap);

/* A native deck's position now, for a view that draws more often than the model is refreshed: five short reads
   instead of a refresh. total_ms is the model's: 0, with *elapsed_ms untouched, when the stat frame has another
   track's or cannot be read. Only for a deck whose model has ELAPSED (the refresh checked the guard). */
int xz_shell_model_elapsed(xz_shell_read_fn read, unsigned deck, int32_t total_ms, int32_t *elapsed_ms);

/* Qualified Utility quantize subdivision: denominator 1,2,4,8. Unknown returns
 * zero and clears *denominator; this does not infer a deck's QUANTIZE on/off. */
int xz_shell_model_quantize_grid(xz_shell_read_fn read, unsigned *denominator);

/* Qualified stock TIME MODE for native decks 1 and 2 (settings 0x10000003 and 0x10000004: 0x101 = REMAIN,
 * 0x100 = ELAPSED). Returns 1 with remain_out[0..1] set to 0/1 when both are stably read; 0 otherwise. */
int xz_shell_model_time_modes(xz_shell_read_fn read, int remain_out[XZ_SHELL_NATIVE_DECKS]);

/* Hot cue OUT time (loop hot cues); returns 0 when not known. */
int xz_shell_model_hot_cue_out(const struct xz_shell_model_storage *storage, int deck, int cue, int32_t *out_ms);
#endif
