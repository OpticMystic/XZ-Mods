/* SPDX-License-Identifier: MIT */
#ifndef XZ_SHELL_ARTWORK_H
#define XZ_SHELL_ARTWORK_H
/* Asynchronous USB album artwork decoder and bounded RGB565 LRU cache.
 *
 * Decoding runs on a normal-priority background worker woken with xz_wake.
 * UI/model callers look up cached pixels via pthread_mutex_trylock so rendering
 * and audio paths never block. Paths are validated to remain inside usb_root
 * without following escaping symlinks, with 512 KiB and 1024x1024 bounds. */
#include <stddef.h>
#include <stdint.h>

enum {
 XZ_SHART_THUMB_SIDE = 28,
 XZ_SHART_COVER_SIDE = 96,
 XZ_SHART_KIND_THUMB = 0,
 XZ_SHART_KIND_COVER = 1,
 XZ_SHART_MAX_FILE_BYTES = 512u * 1024u,
 XZ_SHART_MAX_DIM = 1024
};

enum xz_shart_status {
 XZ_SHART_HIT = 1,
 XZ_SHART_QUEUED = 0,
 XZ_SHART_MISS_NEG = -1,
 XZ_SHART_BUSY = -2,
 XZ_SHART_INVALID = -3
};

struct xz_shart;
struct xz_shart_stats {
 uint32_t thumb_hits, thumb_misses, cover_hits, cover_misses;
 uint32_t decodes_ok, decodes_fail, busy_skips, invalid_paths;
 uint32_t thumb_entries, cover_entries, neg_entries;
 uint64_t publish_revision;
};

struct xz_shart *xz_shart_create(void (*on_ready)(void *), void *user);
void xz_shart_destroy(struct xz_shart *);
void xz_shart_invalidate_slot(struct xz_shart *, int slot);
void xz_shart_clear(struct xz_shart *);
/* Non-blocking lookup (pthread_mutex_trylock). Copies RGB565 pixels into out_rgb565 only when
 * *io_rev differs from the cached entry revision (set *io_rev = 0 initially to always copy). */
enum xz_shart_status xz_shart_query(struct xz_shart *ctx, int slot, uint64_t generation, uint32_t track_id,
                                    const char *usb_root, const char *artwork_rel, int kind,
                                    uint16_t *out_rgb565, size_t out_cap_pixels, uint32_t *io_rev, int *out_side);
/* The original cover file, for the jog displays (their MCU decodes JPEG itself). lane 0/1 keeps only the newest
 * request. The worker prefers rekordbox's 240x240 "_m.jpg" beside the listed file, as stock does, checks it
 * (xz_shart_jpeg_ok, then a full decode) and calls on_file on the worker thread; bytes is NULL when there is no
 * usable file and is only valid during the call. cookie comes back unchanged. */
enum { XZ_SHART_FILE_LANES = 2 };
typedef void (*xz_shart_file_fn)(void *user, int lane, const uint64_t cookie[2], const uint8_t *bytes, size_t len);
void xz_shart_on_file(struct xz_shart *ctx, xz_shart_file_fn on_file, void *user);
/* Non-blocking: 0 queued, -1 invalid arguments, -2 busy (ask again). */
int xz_shart_file(struct xz_shart *ctx, int lane, int slot, const char *usb_root, const char *artwork_rel,
                  const uint64_t cookie[2]);
/* Stock's own test for a picture it may show (DBSA_imgfile_size_chk, 0x1a9238): at most 800x800, not CMYK. Also
 * bounds every segment and wants the end marker, which every rekordbox cover has. */
int xz_shart_jpeg_ok(const uint8_t *bytes, size_t len);
uint64_t xz_shart_revision(const struct xz_shart *ctx);
int xz_shart_stats(struct xz_shart *ctx, struct xz_shart_stats *out);
int xz_shart_resolve_path(const char *usb_root, const char *artwork_rel, char *out, size_t cap);
#endif
