/* SPDX-License-Identifier: MIT */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "shell_artwork.h"
#include "xz_mutex.h"
#include "xz_wake.h"
#include "clock_compat.h"
#include "xz_thread.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_FAILURE_STRINGS
#define STBI_NO_THREAD_LOCALS
#define STBI_MAX_DIMENSIONS XZ_SHART_MAX_DIM
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "vendor/stb/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_BINARY
#ifdef _O_BINARY
#define O_BINARY _O_BINARY
#else
#define O_BINARY 0
#endif
#endif

enum {
 THUMB_CAP = 64,
 COVER_CAP = 8,
 NEG_CAP = 64,
 QUEUE_CAP = 48,
 JOG_MAX_DIM = 800,
 JOG_MAX_BYTES = 4784 * 58 - 3, /* what stock's jog packets can carry (jog_display.h XZ_JD_ART_MAX_BYTES) */
 PATH_MAX_LEN = 1024,
 REL_MAX_LEN = 256
};

struct art_key {
 int slot;
 uint64_t generation;
 uint32_t track_id;
 uint64_t path_hash;
 char rel[REL_MAX_LEN];
};

struct thumb_slot {
 int valid;
 uint32_t rev, used;
 struct art_key key;
 uint16_t pixels[XZ_SHART_THUMB_SIDE * XZ_SHART_THUMB_SIDE];
};

struct cover_slot {
 int valid;
 uint32_t rev, used;
 struct art_key key;
 uint16_t pixels[XZ_SHART_COVER_SIDE * XZ_SHART_COVER_SIDE];
};

struct neg_slot {
 int valid;
 uint32_t used;
 uint64_t retry_ms; /* 0: the file is no picture; else the stick could not be read, and it is asked again from here */
 unsigned tries;
 struct art_key key;
};

struct art_req {
 struct art_key key;
 char usb_root[PATH_MAX_LEN];
 uint64_t slot_epoch;
 int kind;
 uint32_t stamp;
};

struct file_req {
 int pending, slot;
 unsigned tries;
 uint64_t due_ms;
 uint64_t cookie[2];
 char usb_root[PATH_MAX_LEN], rel[REL_MAX_LEN];
};

struct xz_shart {
 pthread_mutex_t lock;
 struct xz_wake wake;
 pthread_t thread;
 int thread_created, stopping;
 void (*on_ready)(void *);
 void *user;
 uint64_t slot_epoch[XZ_SHART_SLOTS];
 uint64_t publish_revision;
 uint32_t lru_clock, rev_clock;
 struct thumb_slot thumbs[THUMB_CAP];
 struct cover_slot covers[COVER_CAP];
 struct neg_slot negs[NEG_CAP];
 struct art_req queue[QUEUE_CAP];
 int queue_count;
 int inflight_valid;
 struct art_req inflight;
 struct file_req file[XZ_SHART_FILE_LANES];
 xz_shart_file_fn on_file;
 void *file_user;
 struct xz_shart_stats stats;
 uint8_t scratch[XZ_SHART_MAX_FILE_BYTES];
 uint16_t work_thumb[XZ_SHART_THUMB_SIDE * XZ_SHART_THUMB_SIDE];
 uint16_t work_cover[XZ_SHART_COVER_SIDE * XZ_SHART_COVER_SIDE];
};

static uint64_t mono_ms(void) {
 struct timespec t;
 if (xz_clock_gettime_compat(CLOCK_MONOTONIC, &t)) return 1;
 return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u + 1u; /* never 0 */
}
static uint64_t retry_after(unsigned tries, unsigned most_ms) {
 unsigned ms = tries < 8 ? 250u << tries : most_ms;
 return mono_ms() + (ms < most_ms ? ms : most_ms);
}
/* What an errno says about a file: that it is not there (or not ours to read), or only that the stick did not answer. */
static int gone_for_good(int e) {
 return e == ENOENT || e == ENOTDIR || e == ELOOP || e == EACCES || e == EPERM || e == ENAMETOOLONG || e == EINVAL;
}

static uint64_t hash_str(const char *s) {
 uint64_t h = 1469598103934665603ull;
 for (; *s; s++) {
  h ^= (unsigned char)*s;
  h *= 1099511628211ull;
 }
 return h ? h : 1;
}

static int make_key(int slot, uint64_t generation, uint32_t track_id, const char *rel, struct art_key *out) {
 if (!rel || !rel[0]) return -1;
 size_t len = strlen(rel);
 if (len >= sizeof(out->rel)) return -1;
 memset(out, 0, sizeof(*out));
 out->slot = slot;
 out->generation = generation;
 out->track_id = track_id;
 out->path_hash = hash_str(rel);
 memcpy(out->rel, rel, len + 1);
 return 0;
}

static int same_key(const struct art_key *a, const struct art_key *b) {
 return a->slot == b->slot && a->generation == b->generation &&
        a->track_id == b->track_id && a->path_hash == b->path_hash &&
        !strcmp(a->rel, b->rel);
}

int xz_shart_resolve_path(const char *usb_root, const char *artwork_rel, char *out, size_t cap) {
 if (!usb_root || !usb_root[0] || !artwork_rel || !artwork_rel[0] || !out || cap < 4) return -1;
 const char *rel = artwork_rel;
 while (*rel == '/') rel++;
 if (!*rel) return -1;
 size_t rel_len = 0, seg_len = 0;
 for (const char *p = rel; *p; p++) {
  unsigned char ch = (unsigned char)*p;
  if (ch < 0x20 || ch == '\\') return -1;
  if (ch == '/') {
   if (seg_len == 0) return -1;
   if ((seg_len == 1 && p[-1] == '.') || (seg_len == 2 && p[-2] == '.' && p[-1] == '.')) return -1;
   seg_len = 0;
  } else {
   seg_len++;
  }
  rel_len++;
 }
 if (seg_len == 0) return -1;
 if ((seg_len == 1 && rel[rel_len - 1] == '.') || (seg_len == 2 && rel[rel_len - 2] == '.' && rel[rel_len - 1] == '.')) return -1;

 char joined[PATH_MAX_LEN * 2];
 size_t rlen = strlen(usb_root);
 while (rlen > 1 && usb_root[rlen - 1] == '/') rlen--;
 if (rlen + 1 + rel_len >= sizeof(joined)) return -1;
 memcpy(joined, usb_root, rlen);
 joined[rlen] = '/';
 memcpy(joined + rlen + 1, rel, rel_len + 1);

#ifdef _WIN32
 char canon_root[PATH_MAX_LEN * 2], canon_file[PATH_MAX_LEN * 2];
 if (!_fullpath(canon_root, usb_root, sizeof(canon_root)) || !_fullpath(canon_file, joined, sizeof(canon_file))) return -1;
 for (char *q = canon_root; *q; q++) if (*q == '\\') *q = '/';
 for (char *q = canon_file; *q; q++) if (*q == '\\') *q = '/';
 size_t crlen = strlen(canon_root);
 while (crlen > 1 && canon_root[crlen - 1] == '/') canon_root[--crlen] = 0;
 if (strlen(canon_file) <= crlen || strncmp(canon_file, canon_root, crlen) != 0 || canon_file[crlen] != '/') return -1;
 size_t cflen = strlen(canon_file);
 if (cflen >= cap) return -1;
 memcpy(out, canon_file, cflen + 1);
 return 0;
#else
 char *canon_root = realpath(usb_root, NULL);
 if (!canon_root) return gone_for_good(errno) ? -1 : -2;
 char *canon_file = realpath(joined, NULL);
 if (!canon_file) { int rc = gone_for_good(errno) ? -1 : -2; free(canon_root); return rc; }
 size_t crlen = strlen(canon_root), cflen = strlen(canon_file);
 int inside = 0;
 if (crlen == 1 && canon_root[0] == '/') {
  inside = cflen > 1 && canon_file[0] == '/';
 } else if (cflen > crlen && !strncmp(canon_file, canon_root, crlen) && canon_file[crlen] == '/') {
  inside = 1;
 }
 if (!inside || cflen >= cap) { free(canon_file); free(canon_root); return -1; }
 memcpy(out, canon_file, cflen + 1);
 free(canon_file);
 free(canon_root);
 return 0;
#endif
}

static void downsample_rgb565(const unsigned char *src, int w, int h, int comp, int side, uint16_t *out) {
 memset(out, 0, (size_t)side * (size_t)side * sizeof(*out));
 int dw, dh;
 if (w >= h) {
  dw = side;
  dh = (int)(((int64_t)h * side + w / 2) / w);
  if (dh < 1) dh = 1;
  if (dh > side) dh = side;
 } else {
  dh = side;
  dw = (int)(((int64_t)w * side + h / 2) / h);
  if (dw < 1) dw = 1;
  if (dw > side) dw = side;
 }
 int ox = (side - dw) / 2, oy = (side - dh) / 2;
 for (int dy = 0; dy < dh; dy++) {
  int y0 = (int)((int64_t)dy * h / dh), y1 = (int)((int64_t)(dy + 1) * h / dh);
  if (y1 <= y0) y1 = y0 + 1;
  if (y1 > h) y1 = h;
  for (int dx = 0; dx < dw; dx++) {
   int x0 = (int)((int64_t)dx * w / dw), x1 = (int)((int64_t)(dx + 1) * w / dw);
   if (x1 <= x0) x1 = x0 + 1;
   if (x1 > w) x1 = w;
   uint64_t sr = 0, sg = 0, sb = 0, count = 0;
   for (int sy = y0; sy < y1; sy++) {
    const unsigned char *row = src + ((size_t)sy * (size_t)w + (size_t)x0) * (size_t)comp;
    for (int sx = x0; sx < x1; sx++) {
     unsigned r, g, b, a = 255u;
     if (comp == 1) { r = g = b = row[0]; }
     else if (comp == 2) { r = g = b = row[0]; a = row[1]; }
     else { r = row[0]; g = row[1]; b = row[2]; if (comp == 4) a = row[3]; }
     if (a < 255u) { r = (r * a + 127u) / 255u; g = (g * a + 127u) / 255u; b = (b * a + 127u) / 255u; }
     sr += r; sg += g; sb += b; count++;
     row += comp;
    }
   }
   unsigned r = count ? (unsigned)((sr + count / 2) / count) : 0u;
   unsigned g = count ? (unsigned)((sg + count / 2) / count) : 0u;
   unsigned b = count ? (unsigned)((sb + count / 2) / count) : 0u;
   if (r > 255u) r = 255u;
   if (g > 255u) g = 255u;
   if (b > 255u) b = 255u;
   out[(size_t)(oy + dy) * (size_t)side + (size_t)(ox + dx)] =
    (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
  }
 }
}

/* Reads one file inside usb_root into scratch (worker only). Its length, -1 for no such picture file, or READ_AGAIN when
 * the stick could not be read: that says nothing about the file. */
enum { READ_AGAIN = -2 };
static int read_file(struct xz_shart *ctx, const char *usb_root, const char *rel) {
 char resolved[PATH_MAX_LEN];
 int rc = xz_shart_resolve_path(usb_root, rel, resolved, sizeof(resolved));
 if (rc) {
  if (rc == -2) return READ_AGAIN;
  __atomic_add_fetch(&ctx->stats.invalid_paths, 1, __ATOMIC_RELAXED);
  return -1;
 }
 int fd = open(resolved, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_BINARY);
 if (fd < 0) return gone_for_good(errno) ? -1 : READ_AGAIN;
 struct stat st;
 if (fstat(fd, &st) != 0) { close(fd); return READ_AGAIN; }
 if (!S_ISREG(st.st_mode) || st.st_size <= 0 ||
     (uint64_t)st.st_size > XZ_SHART_MAX_FILE_BYTES) {
  close(fd);
  return -1;
 }
 size_t need = (size_t)st.st_size, got = 0;
 while (got < need) {
  ssize_t r = read(fd, ctx->scratch + got, need - got);
  if (r < 0) { if (errno == EINTR) continue; close(fd); return READ_AGAIN; }
  if (r == 0) break;
  got += (size_t)r;
 }
 close(fd);
 return got == need ? (int)got : READ_AGAIN;
}

int xz_shart_jpeg_ok(const uint8_t *b, size_t len) {
 if (!b || len < 4 || len > JOG_MAX_BYTES || b[0] != 0xff || b[1] != 0xd8 || b[len - 2] != 0xff || b[len - 1] != 0xd9) return 0;
 for (size_t at = 2; at + 4 <= len;) {
  if (b[at] != 0xff) return 0;
  unsigned marker = b[at + 1];
  size_t size = ((size_t)b[at + 2] << 8) | b[at + 3];
  if (size < 2 || size > len - at - 2) return 0;
  if (marker >= 0xc0 && marker <= 0xc3) {
   if (size < 8) return 0;
   unsigned h = ((unsigned)b[at + 5] << 8) | b[at + 6], w = ((unsigned)b[at + 7] << 8) | b[at + 8], parts = b[at + 9];
   return w && h && w <= JOG_MAX_DIM && h <= JOG_MAX_DIM && (parts == 1 || parts == 3);
  }
  if (marker < 0xc4 || marker == 0xda) return 0; /* picture data before any frame header */
  at += 2 + size;
 }
 return 0;
}

/* The cover for one jog display, left in scratch. Its length, 0 for none, or READ_AGAIN. */
static int jog_file(struct xz_shart *ctx, const char *usb_root, const char *rel) {
 int none = 0;
 char big[REL_MAX_LEN + 2];
 size_t n = strlen(rel);
 for (int pass = 0; pass < 2; pass++) {
  const char *name = rel;
  if (!pass) {
   /* Stock turns "a12.jpg" into "a12_m.jpg" (DBSMain_GetDBImgPath, 0x111364). */
   if (n < 5 || rel[n - 4] != '.') continue;
   snprintf(big, sizeof(big), "%.*s_m%s", (int)(n - 4), rel, rel + n - 4);
   name = big;
  }
  int got = read_file(ctx, usb_root, name);
  if (got == READ_AGAIN) none = READ_AGAIN;
  if (got <= 0 || !xz_shart_jpeg_ok(ctx->scratch, (size_t)got)) continue;
  int w = 0, h = 0, comp = 0;
  unsigned char *px = stbi_load_from_memory(ctx->scratch, got, &w, &h, &comp, 0);
  if (!px) continue;
  stbi_image_free(px);
  return got;
 }
 return none;
}

static int decode_file(struct xz_shart *ctx, const char *usb_root, const char *rel, int want_cover,
                       int *out_thumb, int *out_cover) {
 *out_thumb = 0; *out_cover = 0;
 int got = read_file(ctx, usb_root, rel);
 if (got <= 0) return got == READ_AGAIN ? READ_AGAIN : -1;

 int w = 0, h = 0, comp = 0;
 if (!stbi_info_from_memory(ctx->scratch, (int)got, &w, &h, &comp) ||
     w <= 0 || h <= 0 || w > XZ_SHART_MAX_DIM || h > XZ_SHART_MAX_DIM || comp < 1 || comp > 4) {
  return -1;
 }
 unsigned char *px = stbi_load_from_memory(ctx->scratch, (int)got, &w, &h, &comp, 0);
 if (!px || w <= 0 || h <= 0 || w > XZ_SHART_MAX_DIM || h > XZ_SHART_MAX_DIM || comp < 1 || comp > 4) {
  if (px) stbi_image_free(px);
  return -1;
 }
 downsample_rgb565(px, w, h, comp, XZ_SHART_THUMB_SIDE, ctx->work_thumb);
 *out_thumb = 1;
 if (want_cover) {
  downsample_rgb565(px, w, h, comp, XZ_SHART_COVER_SIDE, ctx->work_cover);
  *out_cover = 1;
 }
 stbi_image_free(px);
 return 0;
}

static struct thumb_slot *find_thumb(struct xz_shart *ctx, const struct art_key *k) {
 for (int i = 0; i < THUMB_CAP; i++)
  if (ctx->thumbs[i].valid && same_key(&ctx->thumbs[i].key, k)) return &ctx->thumbs[i];
 return NULL;
}

static struct cover_slot *find_cover(struct xz_shart *ctx, const struct art_key *k) {
 for (int i = 0; i < COVER_CAP; i++)
  if (ctx->covers[i].valid && same_key(&ctx->covers[i].key, k)) return &ctx->covers[i];
 return NULL;
}

static struct neg_slot *find_neg(struct xz_shart *ctx, const struct art_key *k) {
 for (int i = 0; i < NEG_CAP; i++)
  if (ctx->negs[i].valid && same_key(&ctx->negs[i].key, k)) return &ctx->negs[i];
 return NULL;
}

static void insert_thumb(struct xz_shart *ctx, const struct art_key *k, const uint16_t *px) {
 struct thumb_slot *dst = find_thumb(ctx, k);
 if (!dst) {
  dst = &ctx->thumbs[0];
  for (int i = 0; i < THUMB_CAP; i++) {
   if (!ctx->thumbs[i].valid) { dst = &ctx->thumbs[i]; break; }
   if (ctx->thumbs[i].used < dst->used) dst = &ctx->thumbs[i];
  }
  if (!dst->valid) ctx->stats.thumb_entries++;
 }
 dst->valid = 1;
 dst->key = *k;
 dst->used = ++ctx->lru_clock;
 dst->rev = ++ctx->rev_clock ? ctx->rev_clock : ++ctx->rev_clock;
 memcpy(dst->pixels, px, sizeof(dst->pixels));
}

static void insert_cover(struct xz_shart *ctx, const struct art_key *k, const uint16_t *px) {
 struct cover_slot *dst = find_cover(ctx, k);
 if (!dst) {
  dst = &ctx->covers[0];
  for (int i = 0; i < COVER_CAP; i++) {
   if (!ctx->covers[i].valid) { dst = &ctx->covers[i]; break; }
   if (ctx->covers[i].used < dst->used) dst = &ctx->covers[i];
  }
  if (!dst->valid) ctx->stats.cover_entries++;
 }
 dst->valid = 1;
 dst->key = *k;
 dst->used = ++ctx->lru_clock;
 dst->rev = ++ctx->rev_clock ? ctx->rev_clock : ++ctx->rev_clock;
 memcpy(dst->pixels, px, sizeof(dst->pixels));
}

static void insert_neg(struct xz_shart *ctx, const struct art_key *k, int again) {
 struct neg_slot *dst = find_neg(ctx, k);
 if (!dst) {
  dst = &ctx->negs[0];
  for (int i = 0; i < NEG_CAP; i++) {
   if (!ctx->negs[i].valid) { dst = &ctx->negs[i]; break; }
   if (ctx->negs[i].used < dst->used) dst = &ctx->negs[i];
  }
  if (!dst->valid) ctx->stats.neg_entries++;
  dst->tries = 0;
 }
 dst->valid = 1;
 dst->retry_ms = again ? retry_after(dst->tries++, 30000u) : 0;
 dst->key = *k;
 dst->used = ++ctx->lru_clock;
}

static int pick_request(struct xz_shart *ctx, struct art_req *out) {
 if (ctx->queue_count <= 0) return 0;
 int best = -1;
 /* Priority: covers first (most recent), then most recent thumb (LIFO for scrolling). */
 for (int i = 0; i < ctx->queue_count; i++) {
  if (ctx->queue[i].kind == XZ_SHART_KIND_COVER) {
   if (best < 0 || ctx->queue[best].kind != XZ_SHART_KIND_COVER || ctx->queue[i].stamp > ctx->queue[best].stamp)
    best = i;
  } else if (best < 0 || (ctx->queue[best].kind != XZ_SHART_KIND_COVER && ctx->queue[i].stamp > ctx->queue[best].stamp)) {
   best = i;
  }
 }
 if (best < 0) return 0;
 *out = ctx->queue[best];
 if (best < ctx->queue_count - 1)
  memmove(&ctx->queue[best], &ctx->queue[best + 1], (size_t)(ctx->queue_count - best - 1) * sizeof(ctx->queue[0]));
 ctx->queue_count--;
 return 1;
}

/* One jog cover. Called and returns with the lock held; reads the stick and answers without it. */
static void file_job(struct xz_shart *ctx, int lane) {
 struct file_req job = ctx->file[lane];
 ctx->file[lane].pending = 0;
 uint64_t epoch = ctx->slot_epoch[job.slot];
 xz_shart_file_fn on_file = ctx->on_file;
 void *file_user = ctx->file_user;
 pthread_mutex_unlock(&ctx->lock);
 int len = jog_file(ctx, job.usb_root, job.rel);
 pthread_mutex_lock(&ctx->lock);
 /* The stick went while it was read: these bytes may already be another stick's file of the same name. */
 if (epoch != ctx->slot_epoch[job.slot]) return;
 int last = ++job.tries >= XZ_SHART_FILE_TRIES, again = len == READ_AGAIN && !last;
 if (!again && on_file) {
  pthread_mutex_unlock(&ctx->lock);
  again = on_file(file_user, lane, job.cookie, len > 0 ? ctx->scratch : NULL, len > 0 ? (size_t)len : 0) && !last;
  pthread_mutex_lock(&ctx->lock);
 }
 if (!again || ctx->file[lane].pending || epoch != ctx->slot_epoch[job.slot]) return;
 job.due_ms = retry_after(job.tries - 1u, 8000u);
 ctx->file[lane] = job;
}

static void *worker_main(void *arg) {
 struct xz_shart *ctx = arg;
 pthread_mutex_lock(&ctx->lock);
 for (;;) {
  if (ctx->stopping) break;
  /* A deck's jog cover goes before list thumbnails: it was asked for by a LOAD. */
  int lane = 0;
  while (lane < XZ_SHART_FILE_LANES && !(ctx->file[lane].pending && (!ctx->file[lane].due_ms || mono_ms() >= ctx->file[lane].due_ms))) lane++;
  if (lane < XZ_SHART_FILE_LANES) { file_job(ctx, lane); continue; }
  struct art_req req;
  if (!pick_request(ctx, &req)) {
   xz_wake_wait_locked(&ctx->wake, &ctx->lock, 250);
   continue;
  }
  int slot = req.key.slot;
  if ((unsigned)slot < XZ_SHART_SLOTS && req.slot_epoch != ctx->slot_epoch[slot]) continue;
  ctx->inflight_valid = 1;
  ctx->inflight = req;
  pthread_mutex_unlock(&ctx->lock);

  int got_thumb = 0, got_cover = 0;
  int rc = decode_file(ctx, req.usb_root, req.key.rel, req.kind == XZ_SHART_KIND_COVER, &got_thumb, &got_cover);

  pthread_mutex_lock(&ctx->lock);
  ctx->inflight_valid = 0;
  if (ctx->stopping) break;
  int still_valid = (unsigned)slot >= XZ_SHART_SLOTS || req.slot_epoch == ctx->slot_epoch[slot];
  int published = 0;
  if (still_valid) {
   if (rc == 0 && got_thumb) {
    insert_thumb(ctx, &req.key, ctx->work_thumb);
    if (got_cover) insert_cover(ctx, &req.key, ctx->work_cover);
    struct neg_slot *was = find_neg(ctx, &req.key);
    if (was) { was->valid = 0; if (ctx->stats.neg_entries) ctx->stats.neg_entries--; }
    ctx->stats.decodes_ok++;
    published = 1;
   } else {
    insert_neg(ctx, &req.key, rc == READ_AGAIN);
    ctx->stats.decodes_fail++;
   }
   ctx->publish_revision++;
   __atomic_store_n(&ctx->stats.publish_revision, ctx->publish_revision, __ATOMIC_RELEASE);
  }
  void (*cb)(void *) = published ? ctx->on_ready : NULL;
  void *user = ctx->user;
  pthread_mutex_unlock(&ctx->lock);
  if (cb) cb(user);
  pthread_mutex_lock(&ctx->lock);
 }
 pthread_mutex_unlock(&ctx->lock);
 return NULL;
}

struct xz_shart *xz_shart_create(void (*on_ready)(void *), void *user) {
 struct xz_shart *ctx = calloc(1, sizeof(*ctx));
 if (!ctx) return NULL;
 if (xz_mutex_init(&ctx->lock)) { free(ctx); return NULL; }
 ctx->on_ready = on_ready;
 ctx->user = user;
 if (XZ_WORKER_CREATE(&ctx->thread, worker_main, ctx)) {
  pthread_mutex_destroy(&ctx->lock);
  free(ctx);
  return NULL;
 }
 ctx->thread_created = 1;
 return ctx;
}

void xz_shart_destroy(struct xz_shart *ctx) {
 if (!ctx) return;
 if (ctx->thread_created) {
  pthread_mutex_lock(&ctx->lock);
  ctx->stopping = 1;
  xz_wake_set(&ctx->wake);
  pthread_mutex_unlock(&ctx->lock);
  pthread_join(ctx->thread, NULL);
 }
 pthread_mutex_destroy(&ctx->lock);
 free(ctx);
}

static void purge_slot_locked(struct xz_shart *ctx, int slot) {
 if ((unsigned)slot < XZ_SHART_SLOTS) ctx->slot_epoch[slot]++;
 for (int i = 0; i < THUMB_CAP; i++) if (ctx->thumbs[i].valid && ctx->thumbs[i].key.slot == slot) {
  ctx->thumbs[i].valid = 0; if (ctx->stats.thumb_entries) ctx->stats.thumb_entries--;
 }
 for (int i = 0; i < COVER_CAP; i++) if (ctx->covers[i].valid && ctx->covers[i].key.slot == slot) {
  ctx->covers[i].valid = 0; if (ctx->stats.cover_entries) ctx->stats.cover_entries--;
 }
 for (int i = 0; i < NEG_CAP; i++) if (ctx->negs[i].valid && ctx->negs[i].key.slot == slot) {
  ctx->negs[i].valid = 0; if (ctx->stats.neg_entries) ctx->stats.neg_entries--;
 }
 int kept = 0;
 for (int i = 0; i < ctx->queue_count; i++) {
  if (ctx->queue[i].key.slot != slot) ctx->queue[kept++] = ctx->queue[i];
 }
 ctx->queue_count = kept;
 for (int i = 0; i < XZ_SHART_FILE_LANES; i++) if (ctx->file[i].slot == slot) ctx->file[i].pending = 0;
}

void xz_shart_invalidate_slot(struct xz_shart *ctx, int slot) {
 if (!ctx || slot < 0 || (unsigned)slot >= XZ_SHART_SLOTS) return;
 pthread_mutex_lock(&ctx->lock);
 purge_slot_locked(ctx, slot);
 ctx->publish_revision++;
 __atomic_store_n(&ctx->stats.publish_revision, ctx->publish_revision, __ATOMIC_RELEASE);
 pthread_mutex_unlock(&ctx->lock);
}

void xz_shart_clear(struct xz_shart *ctx) {
 if (!ctx) return;
 pthread_mutex_lock(&ctx->lock);
 for (int s = 0; s < (int)XZ_SHART_SLOTS; s++) purge_slot_locked(ctx, s);
 ctx->publish_revision++;
 __atomic_store_n(&ctx->stats.publish_revision, ctx->publish_revision, __ATOMIC_RELEASE);
 pthread_mutex_unlock(&ctx->lock);
}

static void enqueue_locked(struct xz_shart *ctx, const struct art_key *k, const char *usb_root, int kind) {
 size_t rlen = strlen(usb_root);
 if (rlen >= PATH_MAX_LEN) return;
 if (ctx->inflight_valid && same_key(&ctx->inflight.key, k) &&
     ((unsigned)k->slot >= XZ_SHART_SLOTS || ctx->inflight.slot_epoch == ctx->slot_epoch[k->slot]) &&
     (ctx->inflight.kind == XZ_SHART_KIND_COVER || kind != XZ_SHART_KIND_COVER)) {
  return;
 }
 for (int i = 0; i < ctx->queue_count; i++) {
  if (same_key(&ctx->queue[i].key, k)) {
   if (kind == XZ_SHART_KIND_COVER) ctx->queue[i].kind = XZ_SHART_KIND_COVER;
   ctx->queue[i].stamp = ++ctx->lru_clock;
   return;
  }
 }
 if (ctx->queue_count >= QUEUE_CAP) {
  /* Evict oldest thumb first so cover requests are preserved. */
  int drop = -1;
  for (int i = 0; i < ctx->queue_count; i++) {
   if (ctx->queue[i].kind != XZ_SHART_KIND_COVER && (drop < 0 || ctx->queue[i].stamp < ctx->queue[drop].stamp))
    drop = i;
  }
  if (drop < 0) {
   drop = 0;
   for (int i = 1; i < ctx->queue_count; i++) if (ctx->queue[i].stamp < ctx->queue[drop].stamp) drop = i;
  }
  if (drop < ctx->queue_count - 1)
   memmove(&ctx->queue[drop], &ctx->queue[drop + 1], (size_t)(ctx->queue_count - drop - 1) * sizeof(ctx->queue[0]));
  ctx->queue_count--;
 }
 struct art_req *q = &ctx->queue[ctx->queue_count++];
 q->key = *k;
 memcpy(q->usb_root, usb_root, rlen + 1);
 q->slot_epoch = (unsigned)k->slot < XZ_SHART_SLOTS ? ctx->slot_epoch[k->slot] : 0;
 q->kind = kind;
 q->stamp = ++ctx->lru_clock;
 xz_wake_set(&ctx->wake);
}

enum xz_shart_status xz_shart_query(struct xz_shart *ctx, int slot, uint64_t generation, uint32_t track_id,
                                    const char *usb_root, const char *artwork_rel, int kind,
                                    uint16_t *out_rgb565, size_t out_cap_pixels, uint32_t *io_rev, int *out_side) {
 if (out_side) *out_side = 0;
 if (!ctx || slot < 0 || (unsigned)slot >= XZ_SHART_SLOTS || !usb_root || !usb_root[0]) return XZ_SHART_INVALID;
 int side = kind == XZ_SHART_KIND_COVER ? XZ_SHART_COVER_SIDE : XZ_SHART_THUMB_SIDE;
 if (!out_rgb565 || out_cap_pixels < (size_t)side * (size_t)side) return XZ_SHART_INVALID;
 struct art_key k;
 if (make_key(slot, generation, track_id, artwork_rel, &k)) return XZ_SHART_INVALID;

 if (pthread_mutex_trylock(&ctx->lock) != 0) {
  __atomic_add_fetch(&ctx->stats.busy_skips, 1, __ATOMIC_RELAXED);
  return XZ_SHART_BUSY;
 }
 enum xz_shart_status status = XZ_SHART_QUEUED;
 if (kind == XZ_SHART_KIND_COVER) {
  struct cover_slot *c = find_cover(ctx, &k);
  if (c) {
   c->used = ++ctx->lru_clock;
   if (!io_rev || *io_rev != c->rev) {
    memcpy(out_rgb565, c->pixels, sizeof(c->pixels));
    if (io_rev) *io_rev = c->rev;
   }
   if (out_side) *out_side = XZ_SHART_COVER_SIDE;
   ctx->stats.cover_hits++;
   status = XZ_SHART_HIT;
   goto done;
  }
 } else {
  struct thumb_slot *t = find_thumb(ctx, &k);
  if (t) {
   t->used = ++ctx->lru_clock;
   if (!io_rev || *io_rev != t->rev) {
    memcpy(out_rgb565, t->pixels, sizeof(t->pixels));
    if (io_rev) *io_rev = t->rev;
   }
   if (out_side) *out_side = XZ_SHART_THUMB_SIDE;
   ctx->stats.thumb_hits++;
   status = XZ_SHART_HIT;
   goto done;
  }
 }
 struct neg_slot *neg = find_neg(ctx, &k);
 if (neg && (!neg->retry_ms || mono_ms() < neg->retry_ms)) {
  status = XZ_SHART_MISS_NEG;
  goto done;
 }
 if (kind == XZ_SHART_KIND_COVER) ctx->stats.cover_misses++;
 else ctx->stats.thumb_misses++;
 enqueue_locked(ctx, &k, usb_root, kind);
done:
 pthread_mutex_unlock(&ctx->lock);
 return status;
}

void xz_shart_on_file(struct xz_shart *ctx, xz_shart_file_fn on_file, void *user) {
 if (!ctx) return;
 pthread_mutex_lock(&ctx->lock);
 ctx->on_file = on_file;
 ctx->file_user = user;
 pthread_mutex_unlock(&ctx->lock);
}

int xz_shart_file(struct xz_shart *ctx, int lane, int slot, const char *usb_root, const char *artwork_rel,
                  const uint64_t cookie[2]) {
 if (!ctx || lane < 0 || lane >= XZ_SHART_FILE_LANES || slot < 0 || slot >= XZ_SHART_SLOTS || !cookie ||
     !usb_root || !usb_root[0] || !artwork_rel || !artwork_rel[0]) return -1;
 size_t root = strlen(usb_root), rel = strlen(artwork_rel);
 if (root >= PATH_MAX_LEN || rel >= REL_MAX_LEN) return -1;
 if (pthread_mutex_trylock(&ctx->lock) != 0) return -2;
 struct file_req *f = &ctx->file[lane];
 memcpy(f->usb_root, usb_root, root + 1);
 memcpy(f->rel, artwork_rel, rel + 1);
 f->cookie[0] = cookie[0];
 f->cookie[1] = cookie[1];
 f->slot = slot;
 f->tries = 0;
 f->due_ms = 0;
 f->pending = 1;
 xz_wake_set(&ctx->wake);
 pthread_mutex_unlock(&ctx->lock);
 return 0;
}

uint64_t xz_shart_revision(const struct xz_shart *ctx) {
 return ctx ? __atomic_load_n(&ctx->stats.publish_revision, __ATOMIC_ACQUIRE) : 0;
}

int xz_shart_stats(struct xz_shart *ctx, struct xz_shart_stats *out) {
 if (!ctx || !out) return -1;
 pthread_mutex_lock(&ctx->lock);
 *out = ctx->stats;
 pthread_mutex_unlock(&ctx->lock);
 return 0;
}
