/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#error stem worker acceptance requires active assertions
#endif
/* The stem worker of a DECK 3/4 stream (extra_stems.c, audio/overcue_stream.c) over a real prepared set of an MP3.
   Usage: test-stem-worker align|wakeups|evict ROOT (a stick with Contents/a/full.mp3 and its set, five store segments) */
#define _GNU_SOURCE
#include "audio/overcue.h"
#include "audio/stem_media.h"
#include "extra_player.h"
#include "extra_stems.h"
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static char track[700]; static struct stat file; static size_t track_bytes;
size_t __real_fread(void *, size_t, size_t, FILE *);
size_t __wrap_fread(void *p, size_t size, size_t n, FILE *f) {
 size_t r = __real_fread(p, size, n, f); struct stat s;
 if (!fstat(fileno(f), &s) && s.st_ino == file.st_ino && s.st_dev == file.st_dev) __atomic_add_fetch(&track_bytes, r * size, __ATOMIC_RELAXED);
 return r;
}
static void nap(int ms) { struct timespec t = {ms / 1000, ms % 1000 * 1000000L}; nanosleep(&t, NULL); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static const struct xz_xp_stem_service *stems;
static uint32_t put_on(int deck, uint64_t frames) {
 uint32_t token = stems->prepare(NULL, deck, track, 44100, frames, XZ_STEM_MEDIA_STOCK_GRID); assert(token);
 stems->commit(NULL, deck, token); return token;
}
static struct xz_audio_status look(int deck) { struct xz_audio_status s; assert(!xz_extra_stems_get_status(deck, &s)); assert(s.state != XZ_AUDIO_PREPARED_ERROR); return s; }
#define UNTIL(condition) do { double since = now(); \
 while (!(condition)) { if (now() - since > 20) { fprintf(stderr, "timeout: %s\n", #condition); assert(0); } nap(5); } } while (0)
/* Times any thread but this one went to sleep: /proc's voluntary_ctxt_switches. */
static unsigned long sleeps(void) {
 unsigned long all = 0; DIR *d = opendir("/proc/self/task"); assert(d);
 for (struct dirent *e; (e = readdir(d));) {
  if (e->d_name[0] == '.' || atoi(e->d_name) == (int)getpid()) continue;
  char path[300], line[200]; snprintf(path, sizeof path, "/proc/self/task/%s/status", e->d_name);
  FILE *f = fopen(path, "r"); if (!f) continue;
  unsigned long n; while (fgets(line, sizeof line, f)) if (sscanf(line, "voluntary_ctxt_switches: %lu", &n) == 1) all += n;
  fclose(f);
 }
 closedir(d); return all;
}
/* The deck plays from frame on for so long, as its worker would. */
static int64_t play(int deck, struct xz_stem_media *m, int64_t frame, double seconds) {
 double from = now(); int64_t first = frame; float pcm[512], level[XZ_XP_STEMS] = {1, 1, 0};
 for (;;) {
  int64_t due = first + (int64_t)((now() - from) * 44100);
  for (; frame + 256 <= due; frame += 256) {
   struct xz_xp_stem_block b;
   assert(!xz_stem_media_read(m, frame, 256, pcm));
   stems->begin(NULL, deck, &b); assert(b.stream);
   stems->hint(NULL, &b, frame, 1, -1, NULL, 0); stems->mix(NULL, &b, pcm, 256, frame, level);
   stems->end(NULL, deck, &b);
  }
  if (now() - from >= seconds) return frame;
  nap(5);
 }
}
int main(int argc, char **argv) {
 assert(argc == 3); snprintf(track, sizeof track, "%s/Contents/a/full.mp3", argv[2]); assert(!stat(track, &file));
 stems = xz_extra_stems_service();
 setenv("XZ_MODS_STEM_POOL_EXTENTS", !strcmp(argv[1], "wakeups") ? "3" : "8", 1);
 struct xz_stem_media *deck = xz_stem_media_open(track, XZ_STEM_MEDIA_STOCK_GRID); assert(deck);
 uint64_t frames = xz_stem_media_frames(deck);
 xz_extra_stems_set_enabled(1); assert(!xz_extra_stems_start());
 track_bytes = 0;
 uint32_t token = put_on(0, frames);
 UNTIL(look(0).aligned_from);
 if (!strcmp(argv[1], "align")) {
  size_t read = __atomic_load_n(&track_bytes, __ATOMIC_RELAXED);
  assert(look(0).aligned_from == XZ_OC_ALIGNED_FILE);
  fprintf(stderr, "lining up read %zu of the MP3's %zu bytes\n", read, (size_t)file.st_size);
  assert(read < (size_t)file.st_size / 2);
  puts("PASS the stems of an MP3 on DECK 3/4 line up without reading the file through again");
 } else if (!strcmp(argv[1], "wakeups")) {
  UNTIL(look(0).store_lead_ms >= 15000);
  int64_t at = play(0, deck, 0, 1);                       /* what the first seconds bring with them */
  unsigned long before = sleeps(); at = play(0, deck, at, 3); unsigned long playing = (sleeps() - before) / 3;
  struct xz_audio_status s = look(0); assert(s.store_held == 3 && s.flat_built < s.flat_chunks && !s.stream_miss_blocks);
  before = sleeps(); nap(3000); unsigned long still = (sleeps() - before) / 3;
  fprintf(stderr, "%lu wake-ups a second while the deck plays, %lu while it stands\n", playing, still);
  assert(playing <= 120 && still <= 120);
  /* Resting, it is still there at once: a jump out of the store, and its stems are back as soon as they are read. */
  double from = now(); struct xz_xp_stem_block b;
  stems->begin(NULL, 0, &b); assert(b.stream); stems->hint(NULL, &b, 44 * 44100, 0, -1, NULL, 0); stems->end(NULL, 0, &b);
  UNTIL(look(0).store_lead_ms >= 300 && look(0).store_lead_ms < 12000);
  fprintf(stderr, "a jump out of the store was built again after %.0f ms\n", (now() - from) * 1000);
  puts("PASS a stem worker with nothing to do rests");
 } else {
  UNTIL(look(0).flat_chunks && look(0).flat_built == look(0).flat_chunks);
  struct xz_audio_status s = look(0); assert(s.store_need == 5 && s.store_held == 5);
  assert(xz_extra_stems_set_mute(0, token, 2, 1));
  int64_t at = play(0, deck, 0, 1);
  /* Deck 1 loads the same length of track and uses its stems: there is room for one whole track and a floor. */
  char error[160]; struct xz_oc_stream *one = xz_oc_stream_open_owned(track, 44100, frames, XZ_STEM_MEDIA_STOCK_GRID, error, sizeof error, NULL, NULL);
  assert(one); xz_oc_stream_engaged(one, 1);
  struct xz_oc_status o; int whole = 1; double since = now();
  do { at = play(0, deck, at, .1); s = look(0); whole &= s.store_held == 5 && s.store_grant == 5; xz_oc_stream_status(one, &o); }
  while (whole && now() - since < 30 && (o.store_held < 3 || now() - since < 2));
  fprintf(stderr, "deck 3, vocals muted: class %u, %u of 5 segments, granted %u; deck 1: class %u, %u segments\n",
          s.store_class, s.store_held, s.store_grant, o.store_class, o.store_held);
  assert(whole && s.store_class == 3 && !s.stream_miss_blocks && o.store_held == 3);
  xz_oc_stream_close(one);
  /* Back at unity the use ends (the pool's class two minutes later), by BYPASS and by unmuting alike. */
  assert(xz_extra_stems_set_bypass(0, token, 1) && !(look(0).stem_diag[9] & 256));
  assert(xz_extra_stems_set_bypass(0, token, 0) && look(0).stem_diag[9] & 256);
  assert(xz_extra_stems_set_mute(0, token, 2, 0) && !(look(0).stem_diag[9] & 256));
  assert(xz_extra_stems_set_level(0, token, 0, .5f) && look(0).stem_diag[9] & 256);
  /* A level set while the set still opens counts when it is open. */
  token = put_on(1, frames); assert(xz_extra_stems_set_level(1, token, 1, 0));
  UNTIL(look(1).prepared); assert(look(1).stem_diag[9] & 256);
  puts("PASS deck 1 or 2 cannot take the stems DECK 3/4 is using");
 }
 xz_extra_stems_stop(); xz_stem_media_close(deck);
 return 0;
}
