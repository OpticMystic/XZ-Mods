// SPDX-License-Identifier: GPL-2.0-only
#ifndef XZ_EXTRA_STEMS_H
#define XZ_EXTRA_STEMS_H
/* Prepared OverCue stems for DECK 3 / DECK 4 (extra_player.h). Decks 1 and 2 have audio/runtime.c, which mixes into
   the stock reader's blocks and has to find out where they lie. A software deck decodes its own track, so every
   frame it mixes is known exactly: the stems are lined up from the track file at the load (audio/overcue.h
   xz_oc_stream_open_owned) and mixed at the source frame each output sample is made from, before tempo, key lock,
   scratch and reverse, whatever moved the playhead there.

   Threads:
     loader       prepare(): offers a track, on the players' normal-priority loader. May wait.
     deck worker  commit(), begin(), hint(), mix(), end(): real-time. Atomics and one futex wake; no lock, no
                  allocation, no file, no wait.
     stem worker  opens and closes the streams (its own thread, on the stem cores, last in line there).
     interface    levels, mutes, BYPASS, status: under one priority-inheriting mutex no deck worker ever takes.
   A stream is freed only after it was taken off its deck and the deck worker was seen outside begin()..end(). */
#include <stddef.h>
#include <stdint.h>
#include "extra_decks.h"
#include "audio/runtime.h"

/* ---- the player's side (extra_player.c), as a table so the player links without the stem engine ---- */
#define XZ_XP_STEMS 4
#define XZ_XP_STEM_ANCHORS XZ_OC_STREAM_ANCHORS /* cue, armed loop, eight hot cues, start, a memory point each way */
struct xz_xp_stem_block {
 void *stream;                 /* held from begin() to end(); NULL: no stems, the block is the track itself */
 float level[XZ_XP_STEMS];     /* what the DJ asked for, read once for the block */
 int active;                   /* 0: every level is at unity and nothing is left to fade: mix nothing */
};
struct xz_xp_stem_service {
 void *context;
 /* Loader: the track a load is about to commit, as the deck decodes it (media: its xz_stem_media_open mode).
    Returns its token, never 0. */
 uint32_t (*prepare)(void *context, int deck, const char *path, uint32_t rate, uint64_t frames, int media);
 /* Deck worker: this token's track is on the deck now; 0: no track. */
 void (*commit)(void *context, int deck, uint32_t token);
 void (*begin)(void *context, int deck, struct xz_xp_stem_block *);
 /* Mixes frames of the track at source frame first, in place. */
 void (*mix)(void *context, struct xz_xp_stem_block *, float *stereo, size_t frames, int64_t first, const float level[XZ_XP_STEMS]);
 /* Where the deck is, for the store: its head, whether it plays, an active loop's start (or -1), and the places a
    press may jump to. */
 void (*hint)(void *context, struct xz_xp_stem_block *, int64_t frame, int playing, int64_t loop_in,
              const int32_t *anchor, unsigned anchors);
 void (*end)(void *context, int deck, struct xz_xp_stem_block *);
};
const struct xz_xp_stem_service *xz_extra_stems_service(void);

/* ---- the engine ---- */
int xz_extra_stems_start(void);
/* After the players stopped. */
void xz_extra_stems_stop(void);
/* MODS USB STEMS, as xz_audio_set_enabled. Off: the decks play their tracks; levels return to unity first. */
void xz_extra_stems_set_enabled(int on);

/* ---- the interfaces' side; deck 0 = DECK 3, 1 = DECK 4 ---- */
/* What the DJ set on the loaded track. generation names that track (0: none); a new track starts at unity. */
struct xz_extra_stem_controls {
 uint32_t generation;
 enum xz_audio_state state;
 int on_track;                 /* the track has stems (loading or ready): pads and buttons act on them */
 int loading;                  /* being lined up, or the part under the playhead is not in memory yet */
 unsigned stems;               /* 3 of an OverCue set (and until a set is open), 4 of a raw one (audio/RAW4.md) */
 unsigned muted;               /* bit 0 drums, 1 harmonics (INST of four stems), 2 vocal, 3 bass of four stems */
 float level[XZ_XP_STEMS];
 int bypass;
};
int xz_extra_stems_controls(int deck, struct xz_extra_stem_controls *);
/* The same without waiting, for the LED hook: 0 when the state is being changed right now. */
int xz_extra_stems_controls_try(int deck, struct xz_extra_stem_controls *);
/* 1 done; 0 refused (another track by now, no stems, a stem its set does not have, a value out of range). */
int xz_extra_stems_set_mute(int deck, uint32_t generation, unsigned stem, int muted);
int xz_extra_stems_set_level(int deck, uint32_t generation, unsigned stem, float level); /* above 0 unmutes */
int xz_extra_stems_set_bypass(int deck, uint32_t generation, int on);
int xz_extra_stems_get_status(int deck, struct xz_audio_status *);
/* Both decks as a JSON array, for the stem status document (ui_runtime.c); 0 when it does not fit. No track text. */
size_t xz_extra_stems_status_json(char *, size_t);
#endif
