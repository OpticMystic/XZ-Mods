/* SPDX-License-Identifier: MIT */
#ifndef XZ_OVERCUE_H
#define XZ_OVERCUE_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "../ram/pin.h"

#define XZ_OC_PAGE 131072u
#define XZ_OC_RATE 96000u
#define XZ_OC_PAGE_SLOTS 8u
#define XZ_OC_MAX_PAGES 4096u
#define XZ_OC_COMPRESSED_MAX (XZ_OC_PAGE * 2u)
#define XZ_OC_DECODER_AREA (1024u * 1024u)
#define XZ_OC_WINDOW_FRAMES (XZ_OC_RATE * 2u)
struct xz_oc_page { uint64_t offset; uint32_t compressed, bytes; unsigned char sha[32]; };
/* Where the pages of a live stem file come from (live_stems.h): no file on a stick, pages that appear over
 * time. Worker threads only; never the audio thread. context is the stream's for as long as it is open. */
struct xz_oc_page_source {
    /* Fills one page's table entry and its compressed bytes. 0 there; 1 not published yet, ask again later;
     * -1 the source is over for this track. */
    int (*page)(void *context, unsigned role, uint32_t index, struct xz_oc_page *entry, unsigned char *compressed, uint32_t capacity);
    /* 1 when pages [first, first + count) of a role are published. No waiting: a look at a bitmap. */
    int (*have)(void *context, unsigned role, uint32_t first, uint32_t count);
    /* The stream's worker says where it is, about every pass: the stem page under the playhead (UINT32_MAX
     * before the timeline is aligned), the store's chunks and how many are built. May be NULL. */
    void (*report)(void *context, uint32_t playhead_page, uint32_t chunks, uint32_t built);
    /* The stream closed. May be NULL. */
    void (*release)(void *context);
    /* The stream's worker, every pass after report: 1 when the store covers the playhead XZ_OC_LIVE_LEAD_S ahead
     * (or holds the whole track), so the deck plays its stems there; 0 otherwise. May be NULL. */
    void (*coverage)(void *context, int covered);
    /* The stream's worker, every pass after coverage: lined up (the store builds); the deck's position moved in the
     * last half second; not lined up yet but being lined up (from the track file, or the playing deck); and, lined
     * up, the chunks still to build before the store covers the playhead XZ_OC_LIVE_LEAD_S ahead. May be NULL. */
    void (*state)(void *context, int aligned, int moving, int lining, uint32_t need);
    /* The stream's worker, every pass after coverage: how far its store is built without a gap ahead of
     * the playhead (0 when it does not cover the playhead; UINT32_MAX when it is built to the end of the track) and
     * whether a store builds that is not whole yet. 1: the store builds nothing on the next pass, another deck has
     * the stems server first (live_priority.h); 0: it builds. May be NULL (the stream then yields only while it is
     * covered 30 s ahead and another live deck is short). */
    int (*hold)(void *context, uint32_t lead_ms, int building);
};
/* Memory for packed pieces of a stem file (xz_oc_hold): blocks of XZ_OC_HOLD_BYTES, taken and given back on the owner's worker.
   take answers NULL when there is none now. */
struct xz_oc_room { void *(*take)(void *context); void (*give)(void *context, void *memory); void *context; };
/* What a stream has learnt about asking its stick for later, shared by its files (the owner's worker only). missed: pages and
   pieces in a row that were still not in the cache XZ_OC_LATER_MS after they were asked for. Two of them, and `off` is set:
   this stick reads nothing ahead when asked (exFAT through its helper may be such), so nothing is asked any more and every
   read is waited for, as before there was any asking. The worst case there is twice the wait, once. */
struct xz_oc_later { uint32_t missed; int off; };
#define XZ_OC_LATER_MISSES 2u
/* Also a miss: a page that the deck had to read after all (it came under three seconds) this long after it was asked for, and it was
   still not there. A stick that reads nothing ahead keeps a deck at three seconds like that, and no page ever waits the full time. */
#define XZ_OC_LATER_SLOW_MS 300u
struct xz_oc_file {
    FILE *file;
    const struct xz_oc_page_source *live; void *live_context; unsigned live_role; /* a live file: file is NULL */
    struct xz_oc_page *pages;
    uint32_t page_count, cached_page[XZ_OC_PAGE_SLOTS], age[XZ_OC_PAGE_SLOTS], clock;
    uint64_t bytes;
    unsigned codec, sample_rate, has_pcm_sha;
    unsigned char pcm_sha[32];
    unsigned char *raw, *compressed;
    /* The owner's worker: a playing deck has little built ahead, so a FLAC page is held to the checksums of its own
       frames (CRC-8 and CRC-16) and its length, not to its SHA-256, which costs twice what decoding it does. */
    int hurry;
    /* The owner's worker, or NULL: called while a page is read and decoded, every few milliseconds of work. It may set hurry. */
    void (*poll)(void *context); void *poll_context;
    /* The owner's worker, or NULL: told what a page is waiting for or costing now: 1 its read from the stick, 2 decoding,
       3 its SHA-256, 0 done (STEM_WAIT doing=). noted: a call above 0 was made for the page at hand. */
    void (*note)(void *context, int what); void *note_context; int noted;
    /* The owner's worker: the pages read now are for later (the deck has seconds ahead). One that is not in the kernel's cache
       is asked of the stick and not waited for: xz_oc_read answers 1, as for a live page that has not come, and the worker
       stays free to see its deck jump. Before, it sat in such a read for as long as the stick took: 0.4 to 1.1 s behind another
       deck's track load (unit, 2026-12-30). */
    void *probe; /* the owner's window for xz_oc_cache_has, or NULL: every read is waited for, as before */
    struct xz_oc_later *later; /* the owner's, or NULL */
    uint32_t damaged_now; /* the page last found damaged, plus one: read again at once, never for later */
    int patient; uint32_t later_page, later_piece, later_ms, later_again_ms; /* the page and the piece asked for in this way, plus one; since when; when last */
    uint32_t asked_from, asked_to; /* the owner's worker: pages the stick was asked for ahead (xz_oc_ask) */
    uint32_t stick_ms, stick_bytes; /* the owner's worker: time in the reads of pages from the file so far, and their bytes (STEM_WAIT) */
    /* The owner's worker (xz_oc_hold): a bit per piece of the file that is in memory, packed as on the stick; the memory, one block
       of XZ_OC_HOLD_BYTES for every XZ_OC_HOLD_PIECES pieces, or NULL; a bit per page that was decoded from it and had the right
       SHA-256; keep_room: more of it is wanted, so pages read meanwhile stay in the kernel's cache; from_hold: the page just
       looked at came from that memory. */
    unsigned char *kept; uint32_t kept_count; int keep_room;
    void **held_at; unsigned char *proven; struct xz_oc_room room; int from_hold;
    /* The owner's worker (xz_oc_near): a bit per piece that was read into the kernel's cache and is left there, for a file that
       has no room in memory; near_room: more of it is wanted. */
    unsigned char *near_kept; uint32_t near_count; int near_room;
    unsigned char *arena; size_t arena_used; /* the FLAC decoder's working area, reused for every page */
    struct xz_ram_file_pin ram;
};
/* An OverCue set: drums, harmonics and vocal singles plus the prepared full mix (reference). Pair files
 * (instrumental, vocals-drums, vocals-harmonics) are never opened: four-file
 * bundles omit them, and every pair is mixed from the singles.
 * A raw set (RAW4.md): drums, inst, vocal and bass, and no full mix (reference stays empty), because the four add up
 * to the track sample for sample. */
#define XZ_OC_MAX_ROLES 4u
struct xz_oc_assets {
    struct xz_oc_file role[XZ_OC_MAX_ROLES], reference;
    unsigned roles; /* singles: 4 for a raw set; 3, or 0 in a structure nobody opened, for an OverCue set */
    uint64_t frames;
    unsigned sample_rate;
    float gain[XZ_OC_MAX_ROLES];
    unsigned char *wave[3];
    uint32_t wave_count[3];
    unsigned source_hash_verified, pair_files;
    /* xz_oc_open_with defer_source_hash: the source file's SHA-256 is still to be compared (xz_oc_source_check). */
    int source_hash_pending;
    unsigned char source_sha[32];
    struct xz_oc_source_check *source_check;
};
static inline unsigned xz_oc_roles(const struct xz_oc_assets *a) { return a->roles == 4 ? 4u : 3u; }
/* Worker-only immutable USB reader. Opens only the source's exact indexed bundle,
 * verifies source identity, metadata/table hashes, and each decoded page.
 * A stick can hold OverCue sets (CDJMODS/index.json) and raw four-stem sets (XZ_STEMS/index.json, RAW4.md) side by
 * side. A track with both plays its raw set; a raw set that cannot be used leaves the track its OverCue set. */
int xz_oc_open(const char *source, struct xz_oc_assets *, char *error, size_t capacity);
/* xz_oc_open for a deck that waits for its stems.
 * cancelled (may be NULL): asked while a whole source file is hashed, the one long read an open can make.
 * defer_source_hash: when the catalog names this very path, do not read the whole track (tens of MB, at the stick's
 * 2.7 MB/s) before the stems may be used. A size in the catalog that differs refuses the set at once; otherwise
 * source_hash_pending is set and the owner calls xz_oc_source_check when the stick is idle. Until then the stems are
 * held to what the stream asks of every set: the full mix must match the track's audio (correlation above 0.995 at
 * two places) before a stem is heard. A set found by content instead of path is always hashed first. */
/* cached_hash_only: a set that only the content can name is found when the track was hashed before; the track is not read for it. */
struct xz_oc_open_options { int (*cancelled)(void *); void *context; int defer_source_hash, cached_hash_only; };
int xz_oc_open_with(const char *source, struct xz_oc_assets *, char *error, size_t capacity, const struct xz_oc_open_options *);
/* Owning worker: reads and hashes one more piece (128 KiB) of the source. 0 more to do; 1 done or nothing to do;
 * -1 the file is not the one the stems were made from; -2 it could not be read to the end (no verdict). */
int xz_oc_source_check(struct xz_oc_assets *, const char *source);
/* Gives the check up and closes its file (the stick goes, or the stream closes). */
void xz_oc_source_check_stop(struct xz_oc_assets *);
/* Worker only: 1 when a catalog of source's stick names exactly this path. Reads the catalogs, no track or stem. */
int xz_oc_listed(const char *source);
int xz_oc_assets_pin(struct xz_oc_assets *);
/* 1 where the RAM pin service exists (the unit); 0 in host builds, which read the files directly. */
int xz_oc_assets_pin_supported(void);
/* xz_oc_assets_pin with a poll asked during the copy: 0 carry on, above 0 wait, below 0 abandon (returns 0). */
int xz_oc_assets_pin_polled(struct xz_oc_assets *,int (*poll)(void *),void *context);
size_t xz_oc_assets_ram_bytes(const struct xz_oc_assets *);
void xz_oc_close(struct xz_oc_assets *);
/* Owning worker only: closes the audio files and returns their RAM. Frame count, gains and waveform
 * bins stay; later reads return silence. For a stream whose audio is fully held elsewhere. */
void xz_oc_assets_release_audio(struct xz_oc_assets *);
/* Worker-only bundle lookup. A missing exact path falls back to the complete
 * source SHA-256; no stem audio is decoded. Conflicting identities are refused. */
int xz_oc_bundle(const char *source, char *folder, size_t capacity);
/* xz_oc_bundle for a load that may be superseded: options->cancelled (options may be NULL) is asked while the source is
 * hashed, and ends the lookup with -1. defer_source_hash is not read. */
int xz_oc_bundle_with(const char *source, char *folder, size_t capacity, const struct xz_oc_open_options *);
/* Waveform worker: the folder of a prepared set that audio can use. after 0: the very set the audio loader selects; 4 or 3
 * (what that call returned): the track's other set, for when the first has no readable waveform. Returns the set's stems,
 * 4 or 3, or 0 for none. Same source, format and table checks as audio, with deferred whole-source hashing; no decoder
 * buffers and no stem payload. The other set is looked up without reading the track (cached_hash_only). */
int xz_oc_wave_folder(const char *source, int after, char folder[4096], const struct xz_oc_open_options *);
/* Worker only: the SHA-256 of a whole file, from the cache every lookup shares when it was hashed before. 1, or 0 when it
 * cannot be read or options->cancelled ended it. */
int xz_oc_file_hash(const char *path, unsigned char sum[32], const struct xz_oc_open_options *);
/* Invalidate cached CDJMODS/index.json (and source SHA-256 cache) entries whose path starts with
 * prefix (e.g. "/media/usb1/"), or all entries when prefix is NULL or empty. Worker/control threads only. */
void xz_oc_index_cache_invalidate(const char *prefix);
struct xz_oc_index_cache_stats { uint64_t hits, misses, invalidations; size_t slots_used, entries, bytes; };
void xz_oc_index_cache_stats(struct xz_oc_index_cache_stats *out);
/* 0 the frames; -1 the file cannot be read; XZ_OC_DAMAGED a page among them was read and holds other bytes than were
 * written (a second look said the same): the pages beside it are good. A live file can also answer 1: a page is not
 * published yet, the frames are not written, ask again later. */
#define XZ_OC_DAMAGED (-3)
int xz_oc_read(struct xz_oc_file *, int64_t first, size_t frames, int16_t *stereo);
/* The owner's worker: asks the stick for the pages of frames [first, first + frames), all at once, and does not wait. A page
 * that was asked for since the last xz_oc_ask_over is not asked for again: once decoded it leaves the kernel's cache. */
#define XZ_OC_ASK_PAGES 8u
void xz_oc_ask(struct xz_oc_file *, int64_t first, size_t frames);
static inline void xz_oc_ask_over(struct xz_oc_file *f) { f->asked_from = f->asked_to = 0; }
/* The owner's worker: holds the file in memory, packed as it is on the stick, around the page of `frame`: at most `most` blocks
 * of XZ_OC_HOLD_BYTES from `room`, the block of that page first, then what comes next, a third as far behind. A page whose
 * bytes are all held is read from there and never from the stick; the first time, its SHA-256 is checked whatever the hurry
 * (once: a page that is wrong there is given back and read from the stick). The file is read in pieces of XZ_OC_KEEP_PIECE
 * bytes (one command of the stick's driver). One step a call, and it waits for the stick once at most, and only with `read`:
 * 0 nothing to do; 1 blocks that are not wanted any more were given back; 2 a piece was read; 3 the room has no block now;
 * -1 the piece cannot be read. Nobody takes this memory away: the owner gives it back, with `most`, or all of it. */
#define XZ_OC_KEEP_PIECE 122880u
#define XZ_OC_LATER_MS 2000u /* a page or piece asked of the stick for later is waited for after this long */
#define XZ_OC_LATER_AGAIN_MS 100u /* and asked for again after this long: another deck with the same track may have dropped it from the cache */
#define XZ_OC_HOLD_BYTES (6u * 1024u * 1024u)
#define XZ_OC_HOLD_PIECES (XZ_OC_HOLD_BYTES / XZ_OC_KEEP_PIECE)
int xz_oc_hold(struct xz_oc_file *, const struct xz_oc_room *, int64_t frame, uint32_t most, int read);
void xz_oc_hold_over(struct xz_oc_file *); /* gives all of it back; closing the file does */
uint32_t xz_oc_hold_need(const struct xz_oc_file *); /* blocks the whole file takes */
uint32_t xz_oc_hold_have(const struct xz_oc_file *); /* blocks it has */
int xz_oc_hold_whole(const struct xz_oc_file *);     /* every piece of it is in memory */
/* The owner's worker: where xz_oc_hold has no room, the file stays in the kernel's cache instead, around the page of `frame`, at
 * most `most` pieces: what comes next first, a third as far behind. Pieces that are in memory are left out. One step a call,
 * and it waits for the stick once at most, and only with `read`: 0 nothing to do; 1 what was too much was given back; 2 one was
 * read; -1 it cannot be read. The kernel may drop the pages when it needs the memory; they are read again then, like any other. */
/* Both, with `read`, may also answer 4: the piece is asked of the stick and has not come; nothing is waited for. */
/* Are these bytes of the file in the kernel's cache, so that reading them waits for no stick? 1 also when that cannot be told.
 * `window` is XZ_OC_PROBE_BYTES of address space that the caller owns and nothing else uses: the range is mapped there, asked
 * about (mincore) and covered again; nothing is read through it. A fixed window, because the player is short of address space
 * and a mapping placed by the kernel, however short-lived, lands among its thread stacks. */
#define XZ_OC_PROBE_BYTES (256u * 1024u)
int xz_oc_cache_has(void *window, int fd, uint64_t offset, uint64_t bytes);
int xz_oc_near(struct xz_oc_file *, int64_t frame, uint32_t most, int read);
void xz_oc_near_over(struct xz_oc_file *);
int xz_oc_hold_has(const struct xz_oc_file *, int64_t first, size_t frames); /* the pages of these frames are all in memory: no stick */
/* A live bundle: the four files of a track as a provider describes them (live_stems.h). Role 0 drums,
 * 1 harmonics, 2 vocal, 3 full mix. codec 1 zlib pages, 3 FLAC pages at 96 kHz, 4 FLAC pages at 44.1 kHz. */
struct xz_oc_live {
    uint64_t frames;
    unsigned codec;
    uint32_t page_count;
    const struct xz_oc_page_source *source;
    void *context;
    uint64_t deck_frames; /* the stock reader's frames of the track, 0 unknown: checked against the file's decode */
};
/* Worker/desktop verification: checks every page and the complete indexed PCM hash. */
int xz_oc_verify(struct xz_oc_file *);
int xz_oc_verify_role(const char *path, uint64_t frames, const char *table_sha, const char *pcm_sha);
/* Masks 1, 2 and 4 select a single, and 8 the bass of a raw set; 7 selects an OverCue set's full mix. Others are NULL. */
struct xz_oc_file *xz_oc_mix_file(struct xz_oc_assets *, unsigned mask);
float xz_oc_mix_gain(const struct xz_oc_assets *, unsigned mask);
struct xz_oc_plan { float source, gain[3]; unsigned mask[3]; };
int xz_oc_plan_levels(const float levels[3], struct xz_oc_plan *);
int xz_oc_plan_levels4(const float levels[4], struct xz_oc_plan *);
/* Call only on an owned background worker, never a native/audio thread. */
int xz_oc_worker_schedule(void);
/* A deck's stems are being opened (1, then 0). While any deck's are, xz_oc_stems_urgent() is 1 and the RAM copies of
 * the tracks (ram/cache.c) leave the stick to it, as they do while a stream builds its first seconds. */
void xz_oc_stems_opening(int on);
int xz_oc_stems_opening_held(void);
int xz_oc_stems_urgent(void);
/* Any thread: a playing deck has no stems built at its playhead, just after a jump (3 s of it at most). The recording leaves
 * the stick to it (rec_flush.c). */
int xz_oc_stems_out(void);

struct xz_oc_stream;
enum xz_oc_state { XZ_OC_ALIGNING, XZ_OC_READY, XZ_OC_BUFFERING, XZ_OC_ERROR };
enum xz_oc_starvation { XZ_OC_STARVE_NONE, XZ_OC_STARVE_HELD, XZ_OC_STARVE_UNITY };
struct xz_oc_status {
    enum xz_oc_starvation starvation, starve_fallback;
    /* Durations include the active run; frames count source callback work. */
    uint32_t starve_runs, starve_last_frames, starve_max_frames, starve_last_ms, starve_max_ms;
    enum xz_oc_state state;
    int lag; float correlation; uint32_t blocks, misses;
    /* Segmented store: chunks of the track and chunks built now, and how long the first whole build took. 0 chunks:
       no store. Segments held, granted by the stem pool and needed for the whole track; the pool class
       (enum xz_stem_class); built audio ahead of and behind the playhead in the playing direction. */
    uint32_t flat_chunks, flat_built, flat_ms;
    uint32_t store_held, store_grant, store_need, store_class, store_lead_ms, store_behind_ms;
    /* The stems need nothing more from the stick: the store holds the whole track built, or the files are in RAM. */
    int stems_whole;
    /* The compressed files did not fit in RAM yet: stems stay off for this deck and nothing is read from the USB. */
    int waiting_ram;
    /* How the timeline was lined up (live streams): enum xz_oc_aligned_from; the offset used (deck frames) and the
       one the playing deck measured to check a track file's (0 until checked). */
    int aligned_from;
    float aligned_offset, checked_offset;
    /* xz_oc_stream_diag: worker phase, ms in it, capture state, captured frames, estimates, confirmations, estimates
       without the full mix, without a clear peak, best score x1e6, flags, USB waiters, USB busy. */
    int32_t diag[12];
};
/* A live stream lines its stems up with the deck's own audio: from the playing deck, or (a deck cued and paused)
   from the track file decoded on the stems worker as the stock player decodes it, then checked once the deck plays. */
enum xz_oc_aligned_from { XZ_OC_ALIGNED_NOT, XZ_OC_ALIGNED_PLAYING, XZ_OC_ALIGNED_FILE, XZ_OC_ALIGNED_FILE_CHECKED,
                          XZ_OC_ALIGNED_FILE_CORRECTED };
struct xz_oc_stream *xz_oc_stream_open(const char *source, uint32_t rate, char *error, size_t capacity);
/* A stream whose stems come from a live source. It has a store and nothing else: no windows, no RAM copy, no
 * file on a stick. Where the store is not built the deck plays the full mix; the audio thread never waits for
 * a page and none is fetched for the block being played. source is the track's path, for the log. On failure
 * the source's release was called. */
struct xz_oc_stream *xz_oc_stream_open_live(const struct xz_oc_live *, uint32_t rate, const char *source, char *error, size_t capacity);
/* A software deck's stream (DECK 3/4): the deck decodes its track itself, through xz_stem_media_open(source, media), and
 * passes xz_oc_stream_mix4_trace the exact frame of that decode, so the stems are lined up from the file at the load
 * and never from played audio. Prepared OverCue sets only. Store only: no windows and no RAM copy of the files, so an
 * open costs the pool's share and little else; where the store is not built a mix waits as a prepared stream's does
 * with no window. cancelled (may be NULL) ends an open whose track left the deck, as in xz_oc_open_options. */
struct xz_oc_stream *xz_oc_stream_open_owned(const char *source, uint32_t rate, uint64_t deck_frames, int media, char *error, size_t capacity,
                                             int (*cancelled)(void *), void *context);
/* Seconds of built store ahead of the playhead before a live stream's stems switch in. Prepared stems use one
 * second; a provider slower than playback would otherwise switch them in and out several times a second. */
#define XZ_OC_LIVE_LEAD_S 4u
struct xz_oc_open_diagnostics { unsigned failures; char failure[3][160]; };
/* Preparation worker only; at most 3 attempts for ENOMEM/EAGAIN setup failures.
 * Cancellation is checked before/after each attempt and throughout backoff. */
struct xz_oc_stream *xz_oc_stream_open_retry(const char *,uint32_t,char *,size_t,int (*cancelled)(void *),void *,struct xz_oc_open_diagnostics *);
void xz_oc_stream_close(struct xz_oc_stream *);
/* Audio thread: no allocation, I/O, mutex or waiting. Stock unity is bit-exact.
 * An unverified timeline stays on stock audio. Pending selections retain the
 * current covered mix. A seek miss holds its native coefficient with short
 * entry/recovery fades until the part is decoded, however long that takes; a
 * selection still pending at a jump is held the same way. Native unity comes
 * back when the reader fails, and after 1500 ms without coverage while a RAM
 * copy is refused or, on decks 3/4, the pool has no room for a store. Readiness remains buffering until the
 * requested mix fits. */
void xz_oc_stream_loop_start(struct xz_oc_stream *,int32_t position);
/* Engine, on a control thread, never the audio thread (it reads the clock): a stem level of this deck is off unity.
 * The stream stays engaged for XZ_OC_ENGAGED_DECAY_MS after the levels return to unity. */
#define XZ_OC_ENGAGED_DECAY_MS 120000u
void xz_oc_stream_engaged(struct xz_oc_stream *,int on);
/* Engine: deck frames the store keeps ready besides the playhead (cue, hot cues, track start), at most
 * XZ_OC_STREAM_ANCHORS, the most wanted first: the first seconds at each are built before the rest of any segment. The
 * loop start passed to xz_oc_stream_loop_start goes before them all. Atomics only. */
#define XZ_OC_STREAM_ANCHORS 13u
void xz_oc_stream_anchors(struct xz_oc_stream *,const int32_t *deck_frames,unsigned count);
/* USB STOP or a pull of a stick (usb_release.h). Any thread, atomics only, never waits. When the stream's stem
 * files lie on prefix (a port "/media/usb1/" or one stick of it "/media/usb1/sdb", usb_stick.h; the text lives as
 * long as the process), its worker lets go
 * of them:
 *  KEPT: the store holds the whole track with every chunk built. The files are closed and nothing is read or built
 *        again for this track; the store asks the pool for exactly what it holds, ahead of every other claim. If
 *        the pool must take memory back all the same, the stems end then, as below.
 *  ENDED: anything else (a bubble, an unfinished store, windows only, foreign stems): the files are closed, the
 *        store is given back, and the deck plays on without stems; levels return to unity through the usual ramp.
 *  NOTHING: no open file of the stream is on that stick (other stick, already let go, or every file copied to RAM).
 * The audio thread's side is unchanged: it reads the store only between xz_oc_flat_enter and leave.
 * done(token, outcome, why) runs once per request, on the worker, or in close (CLOSED) if the worker never saw it.
 * why is a short reason, valid during the call. */
enum xz_oc_gone { XZ_OC_GONE_NOTHING, XZ_OC_GONE_KEPT, XZ_OC_GONE_ENDED, XZ_OC_GONE_CLOSED };
typedef void (*xz_oc_gone_done)(uint32_t token, int outcome, const char *why);
void xz_oc_stream_source_gone(struct xz_oc_stream *, const char *prefix, xz_oc_gone_done done, uint32_t token);
size_t xz_oc_stream_mix(struct xz_oc_stream *, float *stereo, size_t frames, int64_t position, const float levels[3]);
void xz_oc_stream_status(struct xz_oc_stream *, struct xz_oc_status *);
void xz_oc_stream_diag(struct xz_oc_stream *, int32_t out[12]);
void xz_oc_stream_wave(struct xz_oc_stream *, unsigned role, unsigned char *bins, size_t count, float *progress);
void xz_oc_stream_trace_state(struct xz_oc_stream *,uint32_t out[10]);
size_t xz_oc_stream_mix_trace(struct xz_oc_stream *,float *,size_t,int64_t,const float[3],uint32_t out[16]);
size_t xz_oc_stream_mix4_trace(struct xz_oc_stream *,float *,size_t,int64_t,const float[4],uint32_t out[16]);
/* Audio thread: xz_oc_stream_mix4_trace for a block just like the last, or -1 with nothing done when it is not. It is asked
 * there first; a caller with very short blocks asks it itself. */
int xz_oc_stream_mix_again(struct xz_oc_stream *,float *,size_t,int64_t,const float[4]);
/* Audio thread, decks 1/2: a block that may not be the track's audio at `position` (runtime.c prove_source), so no stem
 * can be mixed into it. With a stem muted or turned down it keeps only the share of it that every stem has; otherwise it
 * is left alone. Returns the frames changed. */
size_t xz_oc_stream_unproven(struct xz_oc_stream *,float *stereo,size_t frames,int64_t position,const float levels[4]);
/* A prepared stream: the stock reader's track length in deck frames. From then on, while not lined up, the stream
   lines up from the track file (as a live stream does), so stems apply before the deck has played. Once. */
void xz_oc_stream_track_frames(struct xz_oc_stream *,uint64_t deck_frames);
/* Decks 1/2: the stock player converts the track to the reader's rate. Its audio is then not the sum of the stems, whose
   converter was another, so a mute is always made from the other stems and never from the track less the muted one. Before
   the first block. */
void xz_oc_stream_converted(struct xz_oc_stream *);
unsigned xz_oc_stream_stem_count(const struct xz_oc_stream *);
const char *xz_oc_stream_format(const struct xz_oc_stream *);
int xz_oc_stream_has_wave(const struct xz_oc_stream *, unsigned role);
int xz_oc_stream_neutral(const struct xz_oc_stream *);
size_t xz_oc_stream_ram_bytes(const struct xz_oc_stream *);
size_t xz_oc_stream_window_bytes(const struct xz_oc_stream *);
void xz_oc_stream_position(struct xz_oc_stream *,int32_t);
void xz_oc_stream_paused(struct xz_oc_stream *,int paused);
/* Decks 3/4, on the thread that mixes: every stem is at unity, so the deck plays (or stands) at `position` without asking
 * for a mix. A mute pressed next is then one without a jump before it, as on decks 1/2, whose every block passes the mix. */
void xz_oc_stream_unmixed(struct xz_oc_stream *,int32_t position);
/* The store, for the stem waveform drawn from it (stem_wave.h). Worker threads only, never the audio thread.
 * info: 0 with the deck rate, the deck frames held and whether the stems come live; -1 no store yet.
 * copy: deck frames [first, first + frames) of single 0-2 (0-3 of a raw set) as 16-bit stereo, zeros outside the track; 1 copied,
 * 0 not all built yet (nothing to use), -1 no store. Holds the store's reader count only for the copy. */
int xz_oc_stream_store_info(struct xz_oc_stream *,uint32_t *rate,uint64_t *frames,int *live);
int xz_oc_stream_store_copy(struct xz_oc_stream *,unsigned single,int64_t first,size_t frames,int16_t *stereo);
int64_t xz_oc_stream_playhead(const struct xz_oc_stream *);
#endif
