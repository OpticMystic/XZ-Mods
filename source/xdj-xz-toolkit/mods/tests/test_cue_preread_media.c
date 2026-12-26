/* DECK 3/4 cue pre-read (cue_preread.h), one thread, real files: a decoded slot gives exactly the samples the deck's
   own reader gives, in every format, and the second reader that fills it does not read the whole file again. For M4A
   that includes the unit before the cue, which the decoder needs first (audio/aac_reader.h): the slot already has it.
   Usage: test-cue-preread-media FILE... */
#include "cue_preread.h"
#include <assert.h>
#include <stdio.h>

void (*xz_preread_probe)(unsigned, uint64_t, uint32_t, int);
static uint64_t file_bytes; static unsigned file_reads;
size_t __real_fread(void *, size_t, size_t, FILE *);
size_t __wrap_fread(void *out, size_t size, size_t n, FILE *f) {
 size_t got = __real_fread(out, size, n, f); file_bytes += got * size; file_reads++; return got;
}
static int never(void *c) { (void)c; return 0; }
static int after(void *c) { unsigned *left = c; return !(*left)--; }
static _Atomic(struct xz_preread_track *) retired;
static struct xz_preread bank;
static float slot[8192 * 2], own[8192 * 2];

static void same(struct xz_stem_media *m, int64_t first, uint32_t count) {
 unsigned reads = file_reads;
 assert(xz_preread_copy(&bank, first, count, slot) >= 0);
 assert(file_reads == reads);                       /* the jump itself: no file, no decoder */
 assert(!xz_stem_media_read(m, first, count, own));
 for (uint32_t i = 0; i < count * 2; i++) if (slot[i] != own[i]) {
  fprintf(stderr, "sample %u of %lld+%u: %.9g, the reader gives %.9g\n", i, (long long)first, count, slot[i], own[i]); assert(0);
 }
}
static void check(const char *path) {
 struct xz_stem_media *m = xz_stem_media_open(path, XZ_STEM_MEDIA_STOCK_GRID); assert(m);
 uint64_t frames = xz_stem_media_frames(m); assert(frames > 8 * 44100u);
 bank.track = xz_preread_track_make(m, path, 1, 7, 1); assert(bank.track && xz_preread_allocate(&bank));
 file_bytes = 0;
 struct xz_stem_media *r = xz_stem_media_open_indexed(path, XZ_STEM_MEDIA_STOCK_GRID, bank.track->index); assert(r);
 assert(xz_stem_media_frames(r) == frames && xz_stem_media_rate(r) == xz_stem_media_rate(m) && xz_stem_media_lead(r) == xz_stem_media_lead(m));
 uint64_t open_bytes = file_bytes;
 const uint64_t cue[] = {0, 1000, 5 * 44100u + 77, 2 * 44100u, frames - 9000, frames - 1};
 enum { CUES = sizeof cue / sizeof *cue };
 struct xz_preread_plan plan = {.count = 0};
 for (unsigned i = 0; i < CUES; i++) xz_preread_want(&plan, cue[i], frames);
 xz_preread_want(&plan, frames, frames); xz_preread_want(&plan, cue[2], frames);
 assert(plan.count <= CUES);
 xz_preread_ask(&bank, &plan, -1);
 assert(xz_preread_copy(&bank, (int64_t)cue[2], 16, slot) < 0);   /* wanted is not ready */
 struct xz_preread_slot *s; unsigned left = 2, filled = 0;
 assert((s = xz_preread_next(&bank, bank.track)) && s->rank == 0);
 assert(!xz_preread_fill(&bank, s, r, after, &left) && xz_preread_next(&bank, NULL) == s);   /* stopped: still wanted */
 int floats = 0;
 while ((s = xz_preread_next(&bank, bank.track))) {
  assert(xz_preread_fill(&bank, s, r, never, NULL) == 1); assert(s->resume);
  floats = s->floats; xz_preread_settle(s, 1); filled++;
 }
 assert(filled == plan.count);
 if (strstr(path, "24")) assert(floats); else if (strstr(path, "16") || strstr(path, ".mp3") || strstr(path, ".m4a")) assert(!floats);
 uint32_t length = floats ? XZ_PREREAD_FLOAT_TILES * XZ_PREREAD_TILE + 1 : XZ_PREREAD_TILES * XZ_PREREAD_TILE + 1;
 for (unsigned i = 0; i < plan.count; i++) {
  for (uint32_t at = 0; at + 4096 <= length; at += 4096) same(m, (int64_t)(plan.begin[i] + at), 4096);
  same(m, (int64_t)(plan.begin[i] + length - 4097), 4097);          /* the frame interpolation reads into */
 }
 for (unsigned i = 0; i < CUES; i++) {                              /* the reads Master Tempo and plain play begin with */
  same(m, (int64_t)(cue[i] / 4096 * 4096), 4097); same(m, (int64_t)cue[i] - 512, 3073); same(m, (int64_t)cue[i] - 1115, 6689);
 }
 assert(xz_preread_copy(&bank, (int64_t)(plan.begin[0] + length - 100), 101, slot) < 0 || plan.count > 1);
 assert(xz_preread_copy(&bank, 3 * 44100 + 44100 / 2, 64, slot) < 0);
 /* Another load, even of the same file with the same plan: nothing decoded for the last one counts. */
 struct xz_preread_track *old = bank.track;
 xz_preread_retire(&bank, &retired);
 assert(xz_preread_copy(&bank, (int64_t)cue[2], 16, slot) < 0 && atomic_load(&old->hold));
 bank.track = xz_preread_track_make(m, path, 1, 7, 2); assert(bank.track);
 assert(xz_preread_copy(&bank, (int64_t)cue[2], 16, slot) < 0);
 xz_preread_ask(&bank, &plan, -1); assert(xz_preread_next(&bank, bank.track));
 struct xz_preread *decks[] = {&bank};
 xz_preread_retire(&bank, &retired); xz_preread_collect(decks, 1, &retired);
 assert(!xz_preread_next(&bank, NULL) && !atomic_load(&retired));   /* what a freed track asked for is given back */
 xz_stem_media_close(r); xz_stem_media_close(m);
 FILE *f = fopen(path, "rb"); assert(f && !fseek(f, 0, SEEK_END)); long size = ftell(f); fclose(f);
 if (strstr(path, ".mp3")) assert(open_bytes < (uint64_t)size / 4);
 printf("PASS %s: %u slots as %s, sample for sample; second open read %llu of %ld bytes\n", strrchr(path, '/') + 1, filled,
        floats ? "float" : "16 bit", (unsigned long long)open_bytes, size);
}
int main(int argc, char **argv) {
 assert(argc > 1);
 for (int i = 1; i < argc; i++) check(argv[i]);
 /* A file that changed since it was indexed is refused. */
 struct xz_stem_media *m = xz_stem_media_open(argv[1], XZ_STEM_MEDIA_STOCK_GRID);
 struct xz_media_index *x = xz_stem_media_index(m); assert(x);
 assert(argc > 2 && !xz_stem_media_open_indexed(argv[2], XZ_STEM_MEDIA_STOCK_GRID, x));
 xz_media_index_free(x); xz_stem_media_close(m); free(bank.pcm);
 return 0;
}
