/* DECK 3/4 jumps with the real threads: real players and loader, a fake transport. A jump to the CUE point, a hot cue,
   a loop IN or a memory point plays from what the loader decoded before: the deck's real-time thread neither reads the
   file nor decodes there, and every block that reaches the transport holds the right samples of the right track. A new
   track, a point set or moved, a USB STOP and a stick that is pulled each leave nothing stale and no open file.
   Usage: test-cue-preread FIXTURE_DIR (holding track-1.wav and track-2.wav: 16 bit, 44.1 kHz, sample(id, frame)). */
#define main retained_player_acceptance
#include "test_extra_player.c"
#undef main
#include "audio/stem_media.h"
#include <stdatomic.h>
#include <stdlib.h>

#define SECOND 44100
#define SLOT 40961          /* frames of a 16-bit slot */
#define BEFORE 5248         /* what a slot has at most before its point: 1152, and rounding down to 4096 */
static _Thread_local int deck_thread;   /* 1 or 2, on a deck's worker */
static atomic_int generation_now = 99, read_delay_ms, open_gate;
static atomic_int second_open, second_opens;
static void nap(int ms) { struct timespec t = {0, ms * 1000000L}; nanosleep(&t, NULL); }

/* Every read a deck's own thread makes of its reader. */
static struct { int64_t first; uint32_t count; } seen[2][65536]; static atomic_uint seen_count[2];
static atomic_uint deck_allocations;
int __real_xz_stem_media_read(struct xz_stem_media *, int64_t, size_t, float *);
int __wrap_xz_stem_media_read(struct xz_stem_media *m, int64_t first, size_t count, float *out) {
 if (deck_thread) {
  unsigned d = (unsigned)deck_thread - 1, n = atomic_load(&seen_count[d]); assert(n < 65536);
  seen[d][n].first = first; seen[d][n].count = (uint32_t)count; atomic_store(&seen_count[d], n + 1);
 } else if (atomic_load(&read_delay_ms)) nap(atomic_load(&read_delay_ms));
 return __real_xz_stem_media_read(m, first, count, out);
}
static _Thread_local struct xz_stem_media *second;
struct xz_media_index;
struct xz_stem_media *__real_xz_stem_media_open_indexed(const char *, int, struct xz_media_index *);
struct xz_stem_media *__wrap_xz_stem_media_open_indexed(const char *path, int untrimmed, struct xz_media_index *x) {
 assert(!deck_thread);
 while (atomic_load(&open_gate)) nap(1);
 atomic_fetch_add(&second_opens, 1); atomic_store(&second_open, 1);
 nap(1 + 5 * atomic_load(&read_delay_ms));                           /* a slow stick answers an open slowly too */
 second = __real_xz_stem_media_open_indexed(path, untrimmed, x);
 if (!second) atomic_store(&second_open, 0);
 return second;
}
void __real_xz_stem_media_close(struct xz_stem_media *);
void __wrap_xz_stem_media_close(struct xz_stem_media *m) {
 int mine = m && m == second;
 __real_xz_stem_media_close(m);
 if (mine) { second = NULL; atomic_store(&second_open, 0); }
}
void *__real_malloc(size_t); void *__real_calloc(size_t, size_t); void __real_free(void *);
void *__wrap_malloc(size_t n) { if (deck_thread) atomic_fetch_add(&deck_allocations, 1); return __real_malloc(n); }
void *__wrap_calloc(size_t n, size_t k) { if (deck_thread) atomic_fetch_add(&deck_allocations, 1); return __real_calloc(n, k); }
void __wrap_free(void *q) { if (deck_thread && q) atomic_fetch_add(&deck_allocations, 1); __real_free(q); }

extern void (*xz_preread_probe)(unsigned, uint64_t, uint32_t, int);
static struct { uint64_t begin; uint32_t frames; } done[2][256]; static atomic_uint done_count[2];
static void probe(unsigned d, uint64_t begin, uint32_t frames, int ready) {
 unsigned n = atomic_load(&done_count[d]); assert(ready && n < 256);
 done[d][n].begin = begin; done[d][n].frames = frames; atomic_store(&done_count[d], n + 1);
}

/* Every block sent is compared with the track: at rate 1 a block's last frame is the one before `after`. */
static int16_t sample(int id, uint64_t frame) {
 uint32_t x = (uint32_t)frame * 2654435761u ^ (uint32_t)id * 0x9e3779b9u; x ^= x >> 15; x *= 0x85ebca6bu; x ^= x >> 13;
 return (int16_t)((int)(x & 0x3fff) - 0x2000);
}
static atomic_int playing_id[2]; static atomic_uint blocks[2];
static struct { uint64_t in, out; } loop_now[2];       /* set with the deck paused; 0,0: none */
static void compare(int d, const float *pcm, uint32_t frames, uint64_t after) {
 int id = atomic_load(&playing_id[d]); if (!id) return;
 uint64_t in = loop_now[d].in, out = loop_now[d].out;
 for (uint32_t i = 0; i < frames; i++) {
  uint64_t back = frames - i, at = after - back;
  if (out && after >= in && after - in < back) at = out - (back - (after - in));
  float want = (float)sample(id, at) / 32768.f;
  if (fabsf(pcm[i * 2] - want) > 1e-5f || fabsf(pcm[i * 2 + 1] + want) > 1e-5f) {
   fprintf(stderr, "deck %d track %d frame %llu: %.6f, not %.6f\n", d + 3, id, (unsigned long long)at, pcm[i * 2], want);
   assert(!"wrong audio");
  }
 }
 atomic_fetch_add(&blocks[d], 1);
}
static xz_usb_result checked_submit(void *c, uint32_t epoch, int d, uint32_t g, const float *pcm, uint32_t n, uint64_t after) {
 xz_usb_result r = fake_submit(c, epoch, d, g, pcm, n, after); if (r == XZ_USB_OK) compare(d, pcm, n, after); return r;
}
static xz_usb_result checked_transition(void *c, uint32_t epoch, int d, uint32_t e, const float *pcm, uint32_t n, uint64_t after, uint32_t *g) {
 xz_usb_result r = fake_transition(c, epoch, d, e, pcm, n, after, g); if (r == XZ_USB_OK) compare(d, pcm, n, after); return r;
}
static void entered(int d) { worker_enter_test(d); deck_thread = d + 1; }
static uint64_t generation(unsigned s) { (void)s; return (uint64_t)atomic_load(&generation_now); }
static int cue_resolve(int source, uint32_t id, uint64_t g, struct xz_extra_track *out) {
 if (source != 1 || g != generation(1) || id < 1 || id > 2) return -1;
 memset(out, 0, sizeof *out); out->source = source; out->track_id = id; out->autoload_hot_cues = 1;
 snprintf(out->path, sizeof out->path, "%s/track-%u.wav", fixtures, id); return 0;
}
static int cue_read(const struct xz_extra_track *t, uint64_t g, int32_t length, struct xz_saved_cues *s) {
 (void)t; (void)g; (void)length; memset(s, 0, sizeof *s);
 s->hot[0] = (struct xz_extra_cue){1, 10000, 0, 0}; s->hot[1] = (struct xz_extra_cue){1, 20000, 0, 0};
 s->hot[2] = (struct xz_extra_cue){1, 30000, 0, 30400};          /* a loop */
 s->memory[0] = (struct xz_extra_cue){1, 2000, 0, 0}; s->memory[1] = (struct xz_extra_cue){1, 40000, 0, 0}; s->memory_count = 2;
 return 1;
}
static int cue_write(int d, const struct xz_extra_track *t, uint64_t g, int32_t l, const struct xz_saved_cues *s, const struct xz_cue_edit *e) {
 (void)d; (void)t; (void)g; (void)l; (void)s; (void)e; return 1;
}
#define UNTIL(condition) do { uint32_t since = real_ms(); \
 while (!(condition)) { if (real_ms() - since > 15000u) { fprintf(stderr, "timeout: %s\n", #condition); assert(0); } nap(1); } } while (0)
static struct xz_extra_deck look(int d) { struct xz_extra_decks v; xz_xp_read(p, &v); return v.deck[d]; }
static void key(int d, enum xz_extra_input kind, int pad) {
 struct xz_extra_deck_event e = event(d, kind, 1); e.hot_cue = pad; assert(input(e));
 e.pressed = 0; assert(input(e));
}
static void load_track(int d, uint32_t id) {
 uint32_t before = look(d).timeline.load_revision;
 struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_LOAD, 1);
 e.load.source = 1; e.load.track_id = id; e.load.media_generation = generation(1); assert(input(e));
 UNTIL(look(d).loaded && look(d).timeline.load_revision != before);
 atomic_store(&playing_id[d], (int)id);
}
static uint64_t begin_of(uint64_t frame) { return (frame > 1152 ? frame - 1152 : 0) / 4096 * 4096; }
static int decoded(int d, uint64_t frame) {
 for (unsigned i = 0, n = atomic_load(&done_count[d]); i < n; i++) if (done[d][i].begin == begin_of(frame)) return 1;
 return 0;
}
static void forget(int d) { atomic_store(&done_count[d], 0); }
/* No read of the deck's thread since mark touched what the slot at frame holds. */
static unsigned touched(int d, unsigned mark, uint64_t frame) {
 unsigned bad = 0; int64_t from = (int64_t)begin_of(frame), to = from + SLOT;
 for (unsigned i = mark, n = atomic_load(&seen_count[d]); i < n; i++) {
  int64_t a = seen[d][i].first, b = a + seen[d][i].count;
  if (b > from && a < to - 4096) { fprintf(stderr, "deck %d read %lld+%u, decoded for the point at %llu\n", d + 3, (long long)a, seen[d][i].count, (unsigned long long)frame); bad++; }
 }
 return bad;
}
/* The deck plays on from frame: a block of it has come out, then ms more. */
static void plays_from(int d, uint64_t frame, int ms) {
 UNTIL(look(d).playing && completed_tag(d) >= frame && completed_tag(d) < frame + SECOND / 2);
 UNTIL(completed_tag(d) > frame + (uint64_t)ms * SECOND / 1000);
}
static struct { atomic_int answered; int open, opens; enum xz_xp_release what; } answer[2];
static void answered(void *c, int d, int slot, uint32_t stop, enum xz_xp_release what) {
 (void)c; assert(slot == 1 && stop == 5); answer[d].open = atomic_load(&second_open); answer[d].opens = atomic_load(&second_opens); answer[d].what = what; atomic_store(&answer[d].answered, 1);
}
/* The RAM service's word at a STOP: DECK 3 plays on from its copy, DECK 4 has none. */
static int release(void *c, unsigned d, struct xz_stem_media *m) { (void)c; (void)m; return d == 0; }
int main(int argc, char **argv) {
 assert(argc == 2); assert(!pthread_mutex_init(&f.lock, NULL)); owner_thread = pthread_self();
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]); threaded_clock = 1;
 struct xz_xp_env env = {{NULL, fake_link, checked_submit, fake_flush, fake_position, checked_transition}, now_ms, resolve, master_bpm, entered, cue_resolve, 0, 0};
 p = xz_xp_create(&env); assert(p); fake_route(777);
 xz_xp_set_source_generation(p, generation); xz_xp_set_cue_store(p, cue_read, cue_write); xz_xp_set_release_answer(p, answered, NULL);
 struct xz_ram_player_service ram = {.release = release}; xz_xp_set_ram_service(p, &ram);
 xz_preread_probe = probe;
 assert(!xz_xp_start(p)); pthread_t wire; assert(!pthread_create(&wire, NULL, usb, NULL));

 const uint64_t CUE = 2 * SECOND, A = 10 * SECOND, B = 20 * SECOND, IN = 30 * SECOND, OUT = IN + 17640, M = 40 * SECOND;
 load_track(0, 1); load_track(1, 2);
 for (int d = 0; d < 2; d++) UNTIL(decoded(d, CUE) && decoded(d, A) && decoded(d, B) && decoded(d, IN) && decoded(d, M));
 unsigned allocations = atomic_load(&deck_allocations), mark, bad = 0;

 key(0, XZ_EXTRA_IN_PLAY, 0); plays_from(0, CUE, 50);
 /* A hot cue while playing; then on past the end of what was decoded, into the deck's own reader, without a seam. */
 mark = atomic_load(&seen_count[0]); key(0, XZ_EXTRA_IN_HOT_CUE, 0); plays_from(0, A, 1300); bad += touched(0, mark, A);
 assert(atomic_load(&seen_count[0]) > mark);
 mark = atomic_load(&seen_count[0]); key(0, XZ_EXTRA_IN_HOT_CUE, 1); plays_from(0, B, 200); bad += touched(0, mark, B);
 /* CUE stops at its point, PLAY starts there. */
 mark = atomic_load(&seen_count[0]); key(0, XZ_EXTRA_IN_CUE, 0); UNTIL(!look(0).playing);
 key(0, XZ_EXTRA_IN_PLAY, 0); plays_from(0, CUE, 200); bad += touched(0, mark, CUE);
 /* A memory point: CALL stops there. The one after the playhead is decoded, and then the one before. */
 mark = atomic_load(&seen_count[0]); key(0, XZ_EXTRA_IN_LOOP_DOUBLE, 0); UNTIL(!look(0).playing && look(0).cue_ms == 40000);
 key(0, XZ_EXTRA_IN_PLAY, 0); plays_from(0, M, 200); bad += touched(0, mark, M);
 /* A stored loop shorter than its slot: every pass comes from it. */
 key(0, XZ_EXTRA_IN_PLAY, 0); UNTIL(!look(0).playing); nap(20);
 loop_now[0].in = IN; loop_now[0].out = OUT;
 mark = atomic_load(&seen_count[0]); unsigned sent = atomic_load(&blocks[0]);
 key(0, XZ_EXTRA_IN_HOT_CUE, 2); UNTIL(look(0).playing && look(0).loop.active); UNTIL(atomic_load(&blocks[0]) > sent + 250);
 bad += touched(0, mark, IN); assert(atomic_load(&seen_count[0]) == mark);
 key(0, XZ_EXTRA_IN_PLAY, 0); UNTIL(!look(0).playing); nap(20); loop_now[0].in = loop_now[0].out = 0;
 /* A cue set now is decoded now. */
 key(0, XZ_EXTRA_IN_HOT_CUE, 0); plays_from(0, A, 3000); forget(0);
 key(0, XZ_EXTRA_IN_HOT_CUE, 5); UNTIL(look(0).hot_cue[5].set);
 uint64_t set = (uint64_t)look(0).hot_cue[5].ms * SECOND / 1000; assert(set > A + 2 * SECOND);
 UNTIL(decoded(0, set) || decoded(0, set + SECOND / 1000));   /* the view has it in whole milliseconds */
 key(0, XZ_EXTRA_IN_HOT_CUE, 1); plays_from(0, B, 100);
 mark = atomic_load(&seen_count[0]); key(0, XZ_EXTRA_IN_HOT_CUE, 5); plays_from(0, set, 200);
 bad += touched(0, mark, set);
 assert(!bad);
 assert(atomic_load(&deck_allocations) == allocations);              /* all of the above on the deck's thread */
 printf("PASS jumps: hot cue, CUE, memory point, stored loop and a cue just set, no read or decode of the point on the deck's thread, %u blocks sample for sample\n", atomic_load(&blocks[0]));

 /* Another track with cues at the same places. Its own are not decoded yet, so the file is read: never the old audio. */
 key(0, XZ_EXTRA_IN_PLAY, 0); UNTIL(!look(0).playing); nap(30); atomic_store(&playing_id[0], 0);
 atomic_store(&open_gate, 1); forget(0); load_track(0, 2); assert(!atomic_load(&done_count[0]));
 mark = atomic_load(&seen_count[0]); sent = atomic_load(&blocks[0]);
 key(0, XZ_EXTRA_IN_HOT_CUE, 0); plays_from(0, A, 200); assert(atomic_load(&seen_count[0]) > mark && atomic_load(&blocks[0]) > sent);
 atomic_store(&open_gate, 0); UNTIL(decoded(0, B)); forget(0);
 mark = atomic_load(&seen_count[0]); key(0, XZ_EXTRA_IN_HOT_CUE, 1); plays_from(0, B, 200); assert(!touched(0, mark, B));
 printf("PASS a new track voids the old one's cue points and gets its own\n");

 /* USB STOP in the middle of a pre-read: the answer comes when that file is closed, and nothing opens it again. */
 key(1, XZ_EXTRA_IN_PLAY, 0); plays_from(1, CUE, 400);   /* past the slot of the CUE point */
 atomic_store(&read_delay_ms, 30); int opened = atomic_load(&second_opens);
 key(1, XZ_EXTRA_IN_HOT_CUE, 6); UNTIL(atomic_load(&second_opens) > opened && atomic_load(&second_open));
 atomic_store(&playing_id[0], 0); atomic_store(&playing_id[1], 0);
 assert(xz_xp_release_source(p, 1, 5) == 2);
 UNTIL(atomic_load(&answer[0].answered) && atomic_load(&answer[1].answered));
 assert(!answer[1].open && answer[1].what == XZ_XP_RELEASE_UNLOADED);
 nap(300); assert(!atomic_load(&second_open) && answer[1].opens == atomic_load(&second_opens));
 atomic_store(&read_delay_ms, 0);
 /* DECK 3 was kept, and its source reads as current here: a point set now is still not worth opening the stick for. */
 assert(answer[0].what == XZ_XP_RELEASE_KEPT && look(0).playing);
 key(0, XZ_EXTRA_IN_HOT_CUE, 7); UNTIL(look(0).hot_cue[7].set); nap(300); assert(atomic_load(&second_opens) == answer[1].opens);
 printf("PASS USB STOP during a pre-read: closed before the answer; not opened again, by a deck kept in RAM either\n");

 /* A stick pulled without a STOP: its generation moves on, and a cue set after that opens nothing. */
 forget(1); load_track(1, 1); UNTIL(decoded(1, M)); key(1, XZ_EXTRA_IN_PLAY, 0); plays_from(1, CUE, 400);   /* past the slot of the CUE point */
 opened = atomic_load(&second_opens); atomic_store(&generation_now, 100);
 key(1, XZ_EXTRA_IN_HOT_CUE, 6); UNTIL(look(1).hot_cue[6].set); nap(300); assert(atomic_load(&second_opens) == opened);
 mark = atomic_load(&seen_count[1]); key(1, XZ_EXTRA_IN_HOT_CUE, 1); plays_from(1, B, 200); assert(!touched(1, mark, B));
 printf("PASS a pulled stick: no new open, and the points decoded before still play\n");

 /* Stop with work outstanding; destroy frees everything (the leak checker's part). */
 atomic_store(&playing_id[1], 0); atomic_store(&generation_now, 99); atomic_store(&read_delay_ms, 5);
 load_track(1, 2); atomic_store(&playing_id[1], 0);
 xz_xp_stop(p); __atomic_store_n(&stop_usb, 1, __ATOMIC_RELEASE); assert(!pthread_join(wire, NULL));
 assert(!atomic_load(&second_open)); xz_xp_destroy(p); p = NULL;
 printf("PASS test_cue_preread\n"); return 0;
}
