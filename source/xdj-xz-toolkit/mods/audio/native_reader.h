/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ126_NATIVE_READER_H
#define XZ126_NATIVE_READER_H
#include <stddef.h>
#include <stdint.h>

#define XZ126_PLAY_ENGINE_CELL UINT32_C(0x010e9688)
#define XZ126_READER_PATH_MAX 1024

/* Return zero only when all requested bytes were copied. The native adapter
 * supplies a guarded process reader. This helper never dereferences addresses
 * itself, installs hooks, calls firmware functions or writes native objects. */
typedef int (*xz126_read_fn)(void *context, uint32_t address, void *out, size_t n);
struct xz126_deck_source {
    uint32_t player;
    uint32_t manager;
    uint32_t reader;
    uint32_t reader_impl;
    uint32_t file_reader;
    uint32_t converter;
    uint32_t reader_rate;
    uint32_t reader_frames;
    uint32_t file_rate;
    uint32_t file_frames;
    unsigned deck_count;
    int manager_bound;
    char path[XZ126_READER_PATH_MAX];
};

/* Worker only. play_engine is *XZ126_PLAY_ENGINE_CELL, not DjEngineIF `this`.
 * Deck indices are zero-based. Returns 0 for a complete consistent snapshot;
 * -1 for missing, invalid or changing state. A loaded source is not proof that
 * its PCM ring currently covers an audio read after a seek. */
int xz126_deck_source_read(xz126_read_fn read, void *context,
                           uint32_t play_engine, unsigned deck,
                           struct xz126_deck_source *out);

/* Worker only: where the DJ can jump to on a deck, in frames of its reader, from stock's own tables; -1 where there is
 * none. cue[0] is the current cue (the IN point while a loop is set), cue[1..8] hot cues A to H as the pads play them:
 * with HOT CUE AUTO LOAD off they are there once called. armed is the IN point of the track's active loop. From
 * common::PcmReader::getCue 0x393fc (nine of 68 bytes behind +0xa8, IN at +0x24), written by
 * Player::setMemoryCuePosition 0x63adc and clearCuePosition 0x5fffc, and playengine::ActiveLoop (Player +0xf08, IN at +8;
 * setActiveLoopParam 0x7f1d0). Returns 0, or -1 with everything -1 when stock's memory cannot be read. */
#define XZ126_CUES 9u
struct xz126_deck_cues { int32_t cue[XZ126_CUES], armed; };
int xz126_deck_cues_read(xz126_read_fn read, void *context, uint32_t player, uint32_t reader, struct xz126_deck_cues *out);
/* Worker only: does the deck play, and where is it, in frames of its reader: the place it was sent to when stock has not
 * taken it there yet, as arcade/native_clock.c reads both. Returns 0, or -1 when that cannot be read. */
int xz126_deck_place_read(xz126_read_fn read, void *context, uint32_t player, int *playing, int32_t *frame);
/* Worker only: the memory points of the loaded track in ms, as stock took them at the load (ReaderImpl +0x6a4,
 * updateMemoryCueInfo 0x39a3c: a vector of 36 bytes each, the time at +4). *at tells one list from the next: call with 0
 * first; while it is still the same list the answer is -1 and nothing is copied. Else the number of points (at most most). */
int xz126_memory_points_read(xz126_read_fn read, void *context, uint32_t reader_impl, uint32_t at[3], uint32_t *ms, unsigned most);

/* Compute source interval that stock TimeStretch::getStreamAt fills with track
 * content. Leading/trailing samples outside [0,length) are stock zero fill.
 * Does not establish PcmReader readiness. frame_count is the requested count,
 * not the original function's return register. */
struct xz126_source_extent { uint32_t skip, frames, source_position; };
struct xz126_source_extent xz126_source_extent(int32_t position,
                                               uint32_t frame_count,
                                               uint32_t source_length);
#endif
