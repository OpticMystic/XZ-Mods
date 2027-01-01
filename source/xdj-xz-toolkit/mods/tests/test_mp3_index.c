/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#error MP3 index acceptance requires active assertions
#endif
/* What opening an MP3 reads from the stick (audio/stem_media.c, dr_mp3.h drmp3_scan). The file once, and not at all while
   somebody still has it open: the seek table must be exactly the one dr_mp3 builds in its three passes, and every sample
   of a reader that shares the table the same.
   Usage: test-mp3-index refuse MONO.mp3 | FILE.mp3 ... */
#define _GNU_SOURCE
#include "audio/stem_media.h"
#include "audio/vendor/dr_libs/dr_mp3.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static _Thread_local size_t got;
size_t __real_fread(void *, size_t, size_t, FILE *);
size_t __wrap_fread(void *p, size_t size, size_t n, FILE *f) { size_t r = __real_fread(p, size, n, f); got += r * size; return r; }

#ifndef XZ_NO_SCAN /* a tree from before drmp3_scan */
static size_t rd(void *f, void *out, size_t n) { return fread(out, 1, n, f); }
static drmp3_bool32 sk(void *f, int at, drmp3_seek_origin o) {
 return !fseek(f, at, o == DRMP3_SEEK_SET ? SEEK_SET : o == DRMP3_SEEK_CUR ? SEEK_CUR : SEEK_END);
}
static drmp3_bool32 tl(void *f, drmp3_int64 *at) { *at = ftell(f); return *at >= 0; }

/* The one pass against dr_mp3's own functions, for several table sizes. */
static void table(const char *path) {
 static const uint32_t sizes[] = {1, 2, 3, 7, 100, 2048, 8192};
 FILE *a = fopen(path, "rb"), *b = fopen(path, "rb"); assert(a && b);
 static drmp3 want, have; drmp3_scan_result scan;
 assert(drmp3_init(&want, rd, sk, tl, NULL, a, NULL) && drmp3_init(&have, rd, sk, tl, NULL, b, NULL));
 assert(drmp3_scan(&have, &scan));
 drmp3_uint64 mp3 = 0, pcm = 0; assert(drmp3_get_mp3_and_pcm_frame_count(&want, &mp3, &pcm));
 assert(scan.frameCount == mp3 && scan.pcmFrameCount == pcm);
 for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; i++) {
  uint32_t n = sizes[i], m = sizes[i];
  drmp3_seek_point *x = calloc(n, sizeof *x), *y = calloc(n, sizeof *y);
  assert(drmp3_calculate_seek_points(&want, &n, x) && drmp3_scan_seek_points(&scan, have.streamStartOffset, &m, y) && n == m);
  for (uint32_t k = 0; k < n; k++)
   if (x[k].seekPosInBytes != y[k].seekPosInBytes || x[k].pcmFrameIndex != y[k].pcmFrameIndex ||
       x[k].mp3FramesToDiscard != y[k].mp3FramesToDiscard || x[k].pcmFramesToDiscard != y[k].pcmFramesToDiscard) {
    fprintf(stderr, "%s: seek point %u of %u differs: byte %llu frame %llu skip %u+%u, not byte %llu frame %llu skip %u+%u\n", path, k, n,
     (unsigned long long)y[k].seekPosInBytes, (unsigned long long)y[k].pcmFrameIndex, y[k].mp3FramesToDiscard, y[k].pcmFramesToDiscard,
     (unsigned long long)x[k].seekPosInBytes, (unsigned long long)x[k].pcmFrameIndex, x[k].mp3FramesToDiscard, x[k].pcmFramesToDiscard);
    assert(!"seek table");
   }
  free(x); free(y);
 }
 drmp3_scan_free(&scan); drmp3_uninit(&want); drmp3_uninit(&have); fclose(a); fclose(b);
}
#endif
static uint32_t rng = 7;
static uint32_t any(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static void same_audio(struct xz_stem_media *a, struct xz_stem_media *b) {
 static float x[8192 * 2], y[8192 * 2];
 uint64_t frames = xz_stem_media_frames(a);
 assert(frames == xz_stem_media_frames(b) && xz_stem_media_rate(a) == xz_stem_media_rate(b) && xz_stem_media_lead(a) == xz_stem_media_lead(b));
 for (unsigned i = 0; i < 24; i++) {
  int64_t at = i == 0 ? 0 : i == 1 ? -100 : i == 2 ? (int64_t)frames - 4000 : (int64_t)(any() % frames);
  size_t n = 1 + any() % 8192;
  int p = xz_stem_media_read(a, at, n, x), q = xz_stem_media_read(b, at, n, y);
  assert(p == q && (p || !memcmp(x, y, n * 2 * sizeof *x)));
 }
}
static void *opener(void *path) {
 float pcm[512];
 for (int i = 0; i < 12; i++) {
  struct xz_stem_media *m = xz_stem_media_open(path, i % 3); assert(m);
  struct xz_media_index *x = xz_stem_media_index(m); assert(x);
  assert(!xz_stem_media_read(m, 1000 * i, 256, pcm));
  if (i & 1) xz_stem_media_close(m);
  struct xz_stem_media *second = xz_stem_media_open_indexed(path, i % 3, x); assert(second);
  xz_media_index_free(x);
  assert(!xz_stem_media_read(second, 3000, 256, pcm));
  xz_stem_media_close(second);
  if (!(i & 1)) xz_stem_media_close(m);
 }
 return NULL;
}
int main(int argc, char **argv) {
 assert(argc > 1);
 if (!strcmp(argv[1], "refuse")) {
  got = 0; assert(!xz_stem_media_open(argv[2], 2));
  struct stat s; assert(!stat(argv[2], &s));
  assert(got < (size_t)s.st_size / 2); /* not scanned before it is refused */
  puts("PASS a mono MP3 is refused unscanned"); return 0;
 }
 for (int i = 1; i < argc; i++) {
  const char *path = argv[i]; struct stat s; assert(!stat(path, &s));
  size_t size = (size_t)s.st_size, slack = 200u << 10; /* the first chunk again after the scan, and the tags at the end */
#ifndef XZ_NO_SCAN
  table(path);
#endif
  for (int mode = 0; mode < 4; mode += 2) { /* trimmed, and the stock decks' timeline (extra_player.c) */
   got = 0;
   struct xz_stem_media *first = xz_stem_media_open(path, mode); assert(first);
   size_t open = got; got = 0;
   struct xz_stem_media *second = xz_stem_media_open(path, mode); assert(second);
   size_t again = got;
   if (!mode) printf("  %-28s %8zu bytes: the first open read %zu, a second %zu\n", strrchr(path, '/') + 1, size, open, again);
   if (open > size + slack) { fprintf(stderr, "%s: opening read the file %.1f times\n", path, (double)open / (double)size); assert(!"one pass"); }
   if (again > slack) { fprintf(stderr, "%s: a second open read %zu of %zu bytes\n", path, again, size); assert(!"no pass"); }
   /* On another timeline the table is not this one's. */
   struct xz_stem_media *other = xz_stem_media_open(path, (mode + 1) % 4); assert(other);
   struct xz_media_index *held = xz_stem_media_index(second); assert(held);
   xz_stem_media_close(first);                              /* the one that scanned goes first */
   struct xz_stem_media *third = xz_stem_media_open(path, mode); assert(third);
   same_audio(second, third);
   xz_stem_media_close(second); xz_stem_media_close(third);
   /* Held by nobody but the pre-read's kind of owner: still no scan. */
   got = 0; third = xz_stem_media_open(path, mode); assert(third && got <= slack);
   xz_media_index_free(held);
   /* The sharing reader against one that scans for itself. */
   struct xz_stem_media *shared = third;
   char copy[1100]; snprintf(copy, sizeof copy, "%s.copy", path);
   char command[2400]; snprintf(command, sizeof command, "cp '%s' '%s'", path, copy); assert(!system(command));
   struct xz_stem_media *alone = xz_stem_media_open(copy, mode); assert(alone);
   same_audio(shared, alone);
   xz_stem_media_close(alone); xz_stem_media_close(shared); xz_stem_media_close(other);
   /* Another file at the same path is never given the old one's table. */
   shared = xz_stem_media_open(copy, mode); assert(shared);
   FILE *f = fopen(copy, "ab"); assert(f); assert(fputc(0, f) == 0); assert(!fclose(f));
   got = 0; alone = xz_stem_media_open(copy, mode); assert(alone && got + slack / 2 > open);
   xz_stem_media_close(alone); xz_stem_media_close(shared); assert(!unlink(copy));
  }
 }
 pthread_t t[4];
 for (int i = 0; i < 4; i++) assert(!pthread_create(&t[i], NULL, opener, argv[1]));
 for (int i = 0; i < 4; i++) assert(!pthread_join(t[i], NULL));
 puts("PASS an MP3 is read once to open it and not again while it is open; the same seek table, the same samples");
 return 0;
}
