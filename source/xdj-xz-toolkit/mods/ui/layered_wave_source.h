/* SPDX-License-Identifier: MIT */
#ifndef XZ_LAYERED_WAVE_SOURCE_H
#define XZ_LAYERED_WAVE_SOURCE_H
#include <stddef.h>
#include <stdint.h>

/* Worker-thread loaders. They read analysis already on a rekordbox USB and
 * never write: 3-band from the track's own ANLZ0000.2EX, stems from the
 * per-stem analysis an OverCue bundle carries. No preparation step. */
struct xz_wave_load {uint8_t *bands;uint32_t count,normalization;unsigned kind;};

/* source is the deck reader's absolute path, e.g. /media/usb1/sda2/Contents/... */
int xz_wave_load_three_band(const char *source,struct xz_wave_load *out);
int xz_wave_load_stems(const char *source,struct xz_wave_load *out);
/* xz_wave_load_stems for a deck that may move on: cancelled (may be NULL) is asked while the track is hashed to find its
 * stems by content, the one long read here, and ends the load with -1. */
int xz_wave_load_stems_with(const char *source,struct xz_wave_load *out,int (*cancelled)(void *),void *context);
void xz_wave_load_free(struct xz_wave_load *);
/* Rekordbox PWV6/PWV7 store low, mid, high — the runtime band order; retained as a no-op helper. */
void xz_wave_decode_bands(uint8_t *bands,uint32_t count);

/* The library's own answer to "where is this deck path's analysis" (shell_runtime.c): writes the path of its
 * ANLZ files without the extension. 0 found; -1 the library lists the track and it has no analysis (nothing to
 * search for); 1 no mounted library lists the track. Weak: a build without the shell has none. */
int xz_track_analysis(const char *source,char *base,size_t capacity);
/* State of root's USBANLZ folder and its group folders (device and modification times); 0 when there is none.
 * Unchanged means a new search of the stick would find what the last one did. */
uint64_t xz_wave_analysis_signature(const char *root);

/* Exposed for tests. */
int xz_anlz_section(const uint8_t *file,size_t n,const char tag[4],uint32_t entry_size,size_t *entries,uint32_t *count);
int xz_anlz_track_path(const uint8_t *file,size_t n,char *out,size_t capacity);
uint32_t xz_wave_normalization(const uint8_t *bands,uint32_t count,unsigned kind);
uint32_t xz_wave_normalization_masked(const uint8_t *bands,uint32_t count,unsigned kind,const uint8_t *block_done,uint32_t blocks,uint32_t block_cols);
/* Forget the cached USBANLZ index (tests, or after a USB is removed). */
void xz_wave_index_reset(void);
#endif
