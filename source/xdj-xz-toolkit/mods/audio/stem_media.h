/* SPDX-License-Identifier: MIT */
#ifndef XZ_STEM_MEDIA_H
#define XZ_STEM_MEDIA_H
#include <stddef.h>
#include <stdint.h>
struct xz_stem_media;
/* Worker-only seekable stereo decoder. Reads are normalized float PCM with
 * zero padding outside the file. MP3 untrimmed selects the RX3 decoder grid.
 * AAC-LC in MP4/M4A always plays on the stock player's timeline (aac_reader.h), whatever untrimmed says. */
/* untrimmed 2 (XZ_STEM_MEDIA_STOCK_GRID): the stock player's MP3 timeline, untrimmed with a Xing/Info frame's samples
 * (silence) in front, as the stock decks and rekordbox's grid count them. */
#define XZ_STEM_MEDIA_STOCK_GRID 2
struct xz_stem_media *xz_stem_media_open(const char *path, int untrimmed);
/* untrimmed 3: an MP3's tag delay is never trimmed, whoever wrote the tag, and no lead (the stock decks 1/2 reader,
 * as measured by the live stems alignment). It was 2 on feat/060-stems-server, which is STOCK_GRID here. */
#define XZ_STEM_MEDIA_UNTRIMMED_ALL 3
/* Why a file was refused. The AAC reasons name an M4A track this decoder does not play. */
enum xz_media_refusal {
    XZ_MEDIA_UNREADABLE,  /* missing, damaged, or not a format the reader knows */
    XZ_MEDIA_ALAC,        /* Apple Lossless in an M4A file */
    XZ_MEDIA_HE_AAC,      /* HE-AAC (SBR, with or without parametric stereo) */
    XZ_MEDIA_AAC_TYPE     /* protected, more than two channels, below 32 kHz, raw ADTS, or another codec in MP4 */
};
/* As xz_stem_media_open; *why (may be NULL) is set to an xz_media_refusal when it returns NULL. */
struct xz_stem_media *xz_stem_media_open_why(const char *path, int untrimmed, int *why);
void xz_stem_media_close(struct xz_stem_media *);
/* Intrusive LIFO retirement list so real-time callers never fall back to closing stick descriptors inline. */
void xz_stem_media_dispose_push(struct xz_stem_media **head, struct xz_stem_media *media);
void xz_stem_media_close_list(struct xz_stem_media *head);
/* A second reader of a file one reader is already open on, without reading the whole file again (an MP3's length and
 * seek table come from a scan of all of it). Not on a real-time thread. The index is a copy, for MP3 at most 192 KiB
 * of seek table: take it while the first reader is still its opener's. NULL: the file has none to give. The second
 * reader has the same timeline and samples (open it with the same untrimmed), and is refused when the file at path is
 * no longer the one that was indexed.
 * An MP3's index is not copied but shared: xz_stem_media_open itself finds the one of a reader that is still open on
 * the same file with the same untrimmed, or that somebody still holds, and then does not scan the file (the stem
 * alignment of a deck, Instant Doubles). */
struct xz_media_index;
struct xz_media_index *xz_stem_media_index(const struct xz_stem_media *);
void xz_media_index_free(struct xz_media_index *);
struct xz_stem_media *xz_stem_media_open_indexed(const char *path, int untrimmed, struct xz_media_index *);
uint32_t xz_stem_media_rate(const struct xz_stem_media *);
uint64_t xz_stem_media_frames(const struct xz_stem_media *);
/* Frames of silence read in front of the file (STOCK_GRID: a Xing/Info frame); 0 otherwise. */
uint32_t xz_stem_media_lead(const struct xz_stem_media *);
/* 1 for a format that decodes to the samples it was made from (WAV, AIFF, FLAC). */
int xz_stem_media_lossless(const struct xz_stem_media *);
/* 1 for AAC in MP4/M4A. The desktop app makes a set from this same decode (builder/audio_helper.c), so its stems start
 * where the track does and are as long; a set made from another decoder's audio lacks the encoder's delay in front. */
int xz_stem_media_aac(const struct xz_stem_media *);
int xz_stem_media_read(struct xz_stem_media *, int64_t first, size_t frames, float *stereo);
/* Pre-decode up to tiles MP3 or AAC PCM cache tiles starting at logical frame first. Off-RT loader path only;
 * no-op for formats without an internal PCM tile cache. */
void xz_stem_media_warm(struct xz_stem_media *, uint64_t first, unsigned tiles);
/* Where the decoder's last read of its source file ended, plus one; 0 before the first read. Owner's thread. */
uint64_t xz_stem_media_source_offset(const struct xz_stem_media *);
/* Stable file ownership, called only between decoder reads by its owner. */
struct xz_media_identity {
    uint64_t device, inode, bytes;
    int64_t modified, changed, modified_ns, changed_ns;
};
int xz_media_identify(int fd, struct xz_media_identity *);
int xz_media_same(const struct xz_media_identity *, const struct xz_media_identity *);
/* The source file as it was when the reader was opened; all zero when it could not be told. Remembered from the
 * open, which is never on a real-time thread: this asks the file system nothing, so a real-time thread may call it. */
void xz_stem_media_source_identity(const struct xz_stem_media *, struct xz_media_identity *);
int xz_stem_media_source_snapshot(struct xz_stem_media *, struct xz_media_identity *, int *owned_fd);
/* A close-on-exec duplicate of the source descriptor, or -1. Unlike the snapshot it asks the file system nothing
 * (an fstat on the stick waits behind the stick's whole request queue), so a real-time thread may call it. */
int xz_stem_media_source_dup(struct xz_stem_media *);
/* 1 replaced, 0 unchanged, -1 rollback failed: retain both backings until unload.
 * old_fd is always caller-owned when nonnegative, including failure.
 * expected names the file the reader must still be on. It may be NULL when the caller made its copy from a
 * duplicate of this reader's own descriptor: then the reader is on that file by construction, and nothing is
 * asked of the file system (an fstat on the stick waits behind the stick's whole request queue, and the deck's
 * real-time thread makes this call). Nor does it close anything: the reader's previous descriptor comes back as
 * old_fd, for the caller to close off the real-time thread (a close on the stick is a FLUSH request that waits
 * behind the stick's queue). The reader's descriptor number changes (glibc). */
int xz_stem_media_replace_file(struct xz_stem_media *, const struct xz_media_identity *expected,
                               int prepared_fd, int *old_fd);
#endif
