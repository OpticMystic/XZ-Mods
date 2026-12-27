/* SPDX-License-Identifier: MIT */
/* A stick pulled under a playing DECK 3/4 (EXTRA_DECKS.md, Emergency Loop): the real players and the real RAM copy
   service, folders for sticks, every accepted sample kept. The deck goes on with its last four beats from memory, sample
   for sample and without a flush; with less history, at a USB STOP and at an eject it is unloaded as before.
   USB 1 holds stick A (sda1, source 1) and stick B (sdb1, source 3). Linux only.
   Usage: test-emergency-unplug FIXTURE_DIR REFERENCE_WAV [threads] */
#define main retained_player_acceptance
#include "../test_extra_player.c"
#undef main
#include "../ram/budget.h"
#include <dirent.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

#define KEEP (XZ_USB_RATE * 24u)
static float *kept[2]; static unsigned kept_n[2]; static unsigned jumps[2];
static void keep(int d, const float *pcm, uint32_t frames) {
 assert(kept_n[d] + frames <= KEEP);
 memcpy(kept[d] + kept_n[d] * 2u, pcm, frames * 2u * sizeof(float)); kept_n[d] += frames;
}
static xz_usb_result keep_submit(void *ctx, uint32_t epoch, int d, uint32_t gen, const float *pcm, uint32_t n, uint64_t after) {
 xz_usb_result r = fake_submit(ctx, epoch, d, gen, pcm, n, after);
 if (r == XZ_USB_OK) keep(d, pcm, n);
 return r;
}
static xz_usb_result keep_transition(void *ctx, uint32_t epoch, int d, uint32_t want, const float *pcm, uint32_t n, uint64_t after, uint32_t *gen) {
 xz_usb_result r = fake_transition(ctx, epoch, d, want, pcm, n, after, gen);
 if (r == XZ_USB_OK) { keep(d, pcm, n); jumps[d]++; }
 return r;
}
static xz_usb_result keep_flush(void *ctx, uint32_t epoch, int d, uint32_t *gen) {
 xz_usb_result r = fake_flush(ctx, epoch, d, gen);
 if (r == XZ_USB_OK) jumps[d]++;
 return r;
}

static char stick_a[700], stick_b[700], dir_a[720], dir_b[720], track[2][760], original[600];
static atomic_uint gen_of[3]; /* sources 1 (A), 2, 3 (B) */
static uint64_t generation(void *unused, unsigned source) { (void)unused; assert(source >= 1 && source <= 3); return atomic_load(&gen_of[source - 1]); }
static uint64_t cue_generation(unsigned source) { return generation(NULL, source); }
static int32_t bpm_x100 = 12000; static int gridless;
static int find(int source, uint32_t id, uint64_t gen, struct xz_extra_track *out) {
 if (id < 1 || id > 2 || source != (id == 1 ? 1 : 3) || !gen || gen != generation(NULL, (unsigned)source)) return -1;
 int rc = resolve(1, 1, out);
 out->source = source; out->physical_source = 1; out->track_id = id; out->track_bpm_x100 = bpm_x100;
 if (gridless) out->anlz_dir[0] = 0;
 snprintf(out->path, sizeof out->path, "%s", track[id - 1]);
 snprintf(out->title, sizeof out->title, "Track %u", id);
 return rc;
}
static int no_cue_write(int deck, const struct xz_extra_track *t, uint64_t gen, int32_t length, const struct xz_saved_cues *s, const struct xz_cue_edit *edit) {
 (void)deck; (void)t; (void)gen; (void)length; (void)s; (void)edit; return 1;
}
static atomic_int said[2]; static atomic_uint said_stop[2];
static void answer(void *ctx, int deck, int slot, uint32_t stop, enum xz_xp_release what) {
 (void)ctx; assert(slot == 1); atomic_store(&said[deck], (int)what); atomic_store(&said_stop[deck], stop);
}
static int fds_under(const char *prefix) {
 DIR *dir = opendir("/proc/self/fd"); assert(dir);
 int n = 0; size_t len = strlen(prefix); struct dirent *e;
 while ((e = readdir(dir))) {
  char link[300], target[1024];
  if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
  snprintf(link, sizeof link, "/proc/self/fd/%s", e->d_name);
  ssize_t got = readlink(link, target, sizeof target - 1);
  if (got > 0) { target[got] = 0; n += !strncmp(target, prefix, len) && target[len] == '/'; }
 }
 closedir(dir); return n;
}
static uint64_t wall_ms(void) { struct timespec t; assert(!clock_gettime(CLOCK_MONOTONIC, &t)); return (uint64_t)t.tv_sec * 1000u + (unsigned long)t.tv_nsec / 1000000u; }
static void nap(void) { struct timespec t = {0, 2000000}; nanosleep(&t, NULL); }
static void copy_file(const char *from, const char *to) {
 FILE *in = fopen(from, "rb"), *out = fopen(to, "wb"); assert(in && out);
 unsigned char b[32768]; size_t n;
 while ((n = fread(b, 1, sizeof b, in))) assert(fwrite(b, 1, n, out) == n);
 fclose(in); assert(!fclose(out));
}
static struct xz_ram_extra *svc;
static void begin(int with_ram) {
 clock_ms = 1000; master = 12000;
 copy_file(original, track[0]); copy_file(original, track[1]); /* a test may have broken one */
 atomic_store(&gen_of[0], 11); atomic_store(&gen_of[1], 22); atomic_store(&gen_of[2], 33);
 for (int d = 0; d < 2; d++) { kept_n[d] = jumps[d] = 0; atomic_store(&said[d], -1); atomic_store(&said_stop[d], 0); }
 struct xz_xp_env env = {{NULL, fake_link, keep_submit, keep_flush, fake_position, keep_transition}, now_ms, resolve, master_bpm, NULL, find, 0, 0};
 p = xz_xp_create(&env); assert(p); fake_route(12345); step();
 svc = NULL;
 if (with_ram) {
  svc = xz_ram_extra_create(NULL, fake_link, generation); assert(svc);
  struct xz_ram_player_service ops = xz_ram_extra_player_service(svc);
  xz_xp_set_ram_service(p, &ops);
 }
 xz_xp_set_source_generation(p, cue_generation); xz_xp_set_cue_store(p, NULL, no_cue_write); xz_xp_set_release_answer(p, answer, NULL);
}
static void finish(void) { xz_xp_stop(p); if (svc) xz_ram_extra_destroy(svc); xz_xp_destroy(p); p = NULL; svc = NULL; assert(!fds_under(dir_a) && !fds_under(dir_b)); }
static struct xz_extra_deck_event load_of(int deck, uint32_t id) {
 struct xz_extra_deck_event e = event(deck, XZ_EXTRA_IN_LOAD, 1);
 e.load.source = id == 1 ? 1 : 3; e.load.track_id = id; e.load.media_generation = generation(NULL, (unsigned)e.load.source);
 return e;
}
static void load_id(int deck, uint32_t id) { assert(input(load_of(deck, id))); step(); assert(view.deck[deck].loaded && view.deck[deck].track_id == id); }
/* As extra_decks.c asks: the copies first, then the decks. */
static void pull(const char *stick, uint32_t stop) { if (svc) xz_ram_extra_stick_gone(svc, stick); assert(xz_xp_stick_pulled(p, 1, stick, stop) == 2); }
static int emergency(int d) { return xz_extra_emergency(&view.deck[d]); }
/* From `from` on, every sample is the one `length` frames before it, and it is sound. */
static void repeats(int d, unsigned from, unsigned length, unsigned rounds) {
 assert(from >= length && kept_n[d] >= from + rounds * length);
 float peak = 0;
 for (unsigned i = from * 2u; i < kept_n[d] * 2u; i++) {
  if (kept[d][i] != kept[d][i - length * 2u]) { fprintf(stderr, "deck %d: sample %u of the loop differs\n", d + 3, i / 2u - from); assert(0); }
  peak = fmaxf(peak, fabsf(kept[d][i]));
 }
 assert(peak > .1f);
}
#define BEATS4 (2u * XZ_USB_RATE) /* four beats at 120 BPM */

/* The case itself, on each deck, on each stick of the hub, by stick and by port; the other deck's sound is what it is
   without a pull. */
static void test_pulled(void) {
 for (int d = 0; d < 2; d++) for (int port = 0; port < 2; port++) {
  float *plain = NULL; unsigned plain_n = 0;
  for (int pulled = 0; pulled < 2; pulled++) {
   begin(0);
   load_id(d, 1); load_id(!d, 2);
   if (port) { load_id(!d, 1); } /* the whole port: both decks are on it, the other one is paused */
   press(d, XZ_EXTRA_IN_PLAY); if (!port) press(!d, XZ_EXTRA_IN_PLAY);
   advance(3000);
   unsigned at = kept_n[d], jumped = jumps[d];
   if (pulled) {
    if (port) assert(xz_xp_stick_pulled(p, 1, NULL, 7) == 2); else pull(stick_a, 7);
    atomic_store(&gen_of[0], 0); assert(!unlink(track[0]));
   }
   advance(6200);
   if (!pulled) {
    if (!port) { plain_n = kept_n[!d]; plain = malloc(plain_n * 2u * sizeof *plain); assert(plain); memcpy(plain, kept[!d], plain_n * 2u * sizeof *plain); }
    finish(); continue;
   }
   assert(atomic_load(&said[d]) == XZ_XP_RELEASE_LOOPED && atomic_load(&said_stop[d]) == 7);
   assert(atomic_load(&said[!d]) == (port ? XZ_XP_RELEASE_UNLOADED : XZ_XP_RELEASE_NOTHING));
   assert(debug(d).state == XZ_XP_PLAYING && view.deck[d].playing && view.deck[d].loaded && view.deck[d].track_id == 1);
   repeats(d, at, BEATS4, 3);
   assert(jumps[d] == jumped); /* nothing queued was thrown away: the loop follows on the beat */
   assert(emergency(d) && !emergency(!d) && strstr(view.notice, "EMERGENCY LOOP") && view.deck[d].loop.active);
   assert(view.deck[d].elapsed_ms >= view.deck[d].loop.in_ms && view.deck[d].elapsed_ms <= view.deck[d].loop.out_ms);
   assert(!fds_under(dir_a));
   if (!port) { assert(kept_n[!d] == plain_n && !memcmp(kept[!d], plain, plain_n * 2u * sizeof *plain)); free(plain); }
   finish();
  }
 }
 puts("PASS a stick pulled under DECK 3 or DECK 4: the last four beats loop, sample for sample, no flush, its files closed; the other deck is untouched");
}
/* Fewer than four beats played (or not playing): unloaded, as before. */
static void test_short_history(void) {
 begin(0); load_id(0, 1); load_id(1, 1);
 press(0, XZ_EXTRA_IN_PLAY); advance(1500);
 pull(stick_a, 8); atomic_store(&gen_of[0], 0); advance(200);
 assert(atomic_load(&said[0]) == XZ_XP_RELEASE_UNLOADED && atomic_load(&said[1]) == XZ_XP_RELEASE_UNLOADED);
 assert(debug(0).state == XZ_XP_EMPTY && !view.deck[0].loaded && !view.deck[1].loaded && !emergency(0) && !strstr(view.notice, "EMERGENCY"));
 finish();
 /* The same through a failed read: paused with the reason, as before. */
 begin(0); load_id(0, 1); press(0, XZ_EXTRA_IN_PLAY); advance(1000);
 assert(!truncate(track[0], 0)); advance(700);
 assert(debug(0).state == XZ_XP_CUED && view.deck[0].loaded && !view.deck[0].playing && !emergency(0) && !strcmp(view.notice, "TRACK CANNOT BE READ"));
 finish();
 puts("PASS less than four beats of history: a pull unloads the deck, a failed read pauses it, as before");
}
/* USB STOP and EJECT are the DJ's own: no loop. */
static void test_deliberate(void) {
 for (int eject = 0; eject < 2; eject++) {
  begin(0); load_id(0, 1); press(0, XZ_EXTRA_IN_PLAY); advance(3000);
  assert((eject ? xz_xp_release_stick(p, 1, stick_a, 9) : xz_xp_release_source(p, 1, 9)) == 2); advance(50);
  assert(atomic_load(&said[0]) == XZ_XP_RELEASE_UNLOADED && !view.deck[0].loaded && !emergency(0) && !fds_under(dir_a));
  finish();
 }
 puts("PASS USB STOP and EJECT unload the playing deck as before");
}
/* The read fails before anybody reports the pull; then the pull, and stock's unmount of the whole port, find the loop. */
static void test_read_fails_first(int with_ram) {
 begin(with_ram); load_id(0, 1);
 if (svc) { struct xz_ram_status s; xz_ram_extra_status(svc, 0, &s); assert(xz_ram_extra_command(svc, 0, XZ_RAM_CANCEL, &s.key) == XZ_RAM_ACCEPTED); }
 press(0, XZ_EXTRA_IN_PLAY); advance(3000);
 unsigned jumped = jumps[0];
 assert(!truncate(track[0], 0));
 for (int i = 0; i < 100 && !emergency(0); i++) advance(10);
 assert(emergency(0) && debug(0).state == XZ_XP_PLAYING);
 unsigned at = kept_n[0];
 advance(500); pull(stick_a, 10); atomic_store(&gen_of[0], 0); advance(500);
 assert(atomic_load(&said[0]) == XZ_XP_RELEASE_LOOPED && emergency(0) && view.deck[0].playing);
 if (svc) { xz_ram_extra_source_gone(svc, 1); for (int i = 0; i < 200 && fds_under(dir_a); i++) nap(); }
 assert(!fds_under(dir_a));
 assert(xz_xp_release_source(p, 1, 11) == 2); advance(5000);
 assert(atomic_load(&said[0]) == XZ_XP_RELEASE_NOTHING && atomic_load(&said_stop[0]) == 11);
 assert(emergency(0) && view.deck[0].playing && jumps[0] == jumped);
 repeats(0, at, BEATS4, 2);
 finish();
 begin(with_ram); load_id(0, 1); /* a USB STOP while a bad stick loops: its file is let go of, the sound stays */
 if (svc) { struct xz_ram_status s; xz_ram_extra_status(svc, 0, &s); assert(xz_ram_extra_command(svc, 0, XZ_RAM_CANCEL, &s.key) == XZ_RAM_ACCEPTED); }
 press(0, XZ_EXTRA_IN_PLAY); advance(3000); assert(!truncate(track[0], 0));
 for (int i = 0; i < 100 && !emergency(0); i++) advance(10);
 if (svc) xz_ram_extra_source_gone(svc, 1);
 assert(xz_xp_release_source(p, 1, 12) == 2); step();
 assert(atomic_load(&said[0]) == XZ_XP_RELEASE_LOOPED && emergency(0) && view.deck[0].playing);
 for (int i = 0; i < 200 && fds_under(dir_a); i++) nap();
 assert(!fds_under(dir_a));
 finish();
 printf("PASS a read that fails before the pull is reported: one loop, on the beat, through the pull and the port's unmount%s\n", with_ram ? " (RAM service, copy cancelled)" : "");
}
/* PLAY and CUE stop it, PLAY goes on with it, LOAD ends it. */
static void test_loop_controls(void) {
 begin(0); load_id(0, 1); press(0, XZ_EXTRA_IN_PLAY); advance(3000);
 pull(stick_a, 13); atomic_store(&gen_of[0], 0); assert(!unlink(track[0])); advance(1000);
 for (int i = 0; i < 2; i++) {
  press(0, i ? XZ_EXTRA_IN_CUE : XZ_EXTRA_IN_PLAY); advance(100);
  assert(debug(0).state == XZ_XP_CUED && view.deck[0].loaded && !view.deck[0].playing && emergency(0));
  int32_t stopped = view.deck[0].elapsed_ms; unsigned at = kept_n[0]; advance(300); assert(kept_n[0] == at);
  press(0, XZ_EXTRA_IN_PLAY); advance(20);
  assert(view.deck[0].playing && emergency(0));
  /* It goes on from where it stopped: the sound at that place of the track (one second per second, a loop of four beats). */
  unsigned place = (unsigned)((uint64_t)(stopped - 500) * XZ_USB_RATE / 1000u); /* the track began at its cue, 500 ms */
  double worst = 1; unsigned slack = XZ_USB_RATE / 500u;
  for (unsigned s = place > slack ? place - slack : 0; s <= place + slack; s++) {
   double off = 0;
   for (unsigned n = 0; n < 128; n++) off = fmax(off, fabs(kept[0][(at + n) * 2u] - kept[0][(s + n) * 2u]));
   worst = fmin(worst, off);
  }
  assert(worst < .002);
  advance(300);
 }
 /* The other keys do nothing to it. */
 press(0, XZ_EXTRA_IN_RELOOP); press(0, XZ_EXTRA_IN_LOOP_HALF); seek(0, 200); press(0, XZ_EXTRA_IN_TRACK_NEXT); advance(100);
 assert(emergency(0) && view.deck[0].playing && view.deck[0].loop.active);
 load_id(0, 2); advance(300);
 assert(!emergency(0) && view.deck[0].track_id == 2 && !view.deck[0].loop.active && debug(0).state != XZ_XP_ERROR);
 if (!view.deck[0].playing) press(0, XZ_EXTRA_IN_PLAY);
 unsigned at = kept_n[0]; advance(3000);
 assert(view.deck[0].playing && kept_n[0] > at + XZ_USB_RATE * 2u && view.deck[0].elapsed_ms > 2500 && !emergency(0));
 finish();
 puts("PASS PLAY and CUE pause the loop, PLAY goes on where it stopped, other keys leave it, LOAD replaces it");
}
/* A complete RAM copy plays the track itself on; a cancelled copy leaves the loop. */
static void test_ram(void) {
 begin(1); load_id(0, 1); load_id(1, 1);
 struct xz_ram_status s; xz_ram_extra_status(svc, 1, &s);
 assert(xz_ram_extra_command(svc, 1, XZ_RAM_CANCEL, &s.key) == XZ_RAM_ACCEPTED);
 press(0, XZ_EXTRA_IN_PLAY); press(1, XZ_EXTRA_IN_PLAY);
 uint64_t deadline = wall_ms() + 10000;
 do { assert(wall_ms() < deadline); advance(10); nap(); xz_ram_extra_status(svc, 0, &s); } while (s.state != XZ_RAM_READY);
 while (view.deck[1].elapsed_ms < 3500) advance(50);
 int32_t before = view.deck[0].elapsed_ms;
 pull(stick_a, 14); atomic_store(&gen_of[0], 0); assert(!unlink(track[0])); advance(3000);
 assert(atomic_load(&said[0]) == XZ_XP_RELEASE_KEPT && atomic_load(&said[1]) == XZ_XP_RELEASE_LOOPED);
 assert(view.deck[0].playing && !emergency(0) && view.deck[0].elapsed_ms > before + 2500);
 assert(view.deck[1].playing && emergency(1));
 for (int i = 0; i < 200 && fds_under(dir_a); i++) nap();
 assert(!fds_under(dir_a));
 finish();
 puts("PASS a track whole in RAM plays on as itself; only the deck without a copy loops");
}
/* Tempo, Master Tempo, a side nudge at the moment of the pull, and a loop the DJ set at the track start. */
static void test_length(void) {
 struct { int32_t tempo_position; int mt, nudge; } c[] = {{XZ_EXTRA_TEMPO_SPAN / 2, 0, 0}, {-XZ_EXTRA_TEMPO_SPAN / 2, 1, 0}, {0, 0, 1}};
 for (unsigned i = 0; i < sizeof c / sizeof c[0]; i++) {
  begin(0); load_id(0, 1);
  if (view.deck[0].master_tempo != c[i].mt) press(0, XZ_EXTRA_IN_MASTER_TEMPO);
  struct xz_extra_deck_event e = event(0, XZ_EXTRA_IN_TEMPO, 1); e.tempo_position = c[i].tempo_position; assert(input(e)); step();
  double rate = 1 + view.deck[0].tempo_x100 / 10000.; assert((rate != 1) == (c[i].tempo_position != 0));
  press(0, XZ_EXTRA_IN_PLAY); advance(4000);
  if (c[i].nudge) { if (view.deck[0].vinyl) press(0, XZ_EXTRA_IN_VINYL); jog(0, 60); step(); }
  pull(stick_a, 15); step(); unsigned at = kept_n[0]; advance(5000);
  assert(emergency(0)); repeats(0, at, (unsigned)llround(BEATS4 / rate), 2);
  finish();
 }
 begin(0); gridless = 1; load_id(0, 1); seek(0, 0); press(0, XZ_EXTRA_IN_PLAY);
 struct xz_extra_deck_event e = event(0, XZ_EXTRA_IN_BEAT_LOOP, 1); e.hot_cue = 2; assert(input(e)); /* one beat, from the first */
 advance(4000);
 assert(view.deck[0].loop.active && view.deck[0].elapsed_ms < 1000 && view.deck[0].loop.out_ms - view.deck[0].loop.in_ms == 500);
 pull(stick_a, 16); step(); unsigned at = kept_n[0]; advance(5000);
 assert(emergency(0) && view.deck[0].playing); repeats(0, at, BEATS4, 2);
 gridless = 0; finish();
 puts("PASS the loop is four beats at the deck's tempo, with Master Tempo, under a nudge, and out of a loop at the track start");
}
/* The real workers and loader: a LOAD from another stick, under way when the stick goes, still ends the loop. */
static void test_real_workers(void) {
 for (int round = 0; round < 4; round++) {
  begin(0); load_id(0, 1); press(0, XZ_EXTRA_IN_PLAY); advance(3000);
  threaded_clock = 1; assert(!xz_xp_start(p));
  struct xz_extra_deck_event e = load_of(0, 2), dead = load_of(1, 1);
  if (round & 1) assert(xz_xp_input(p, &e));
  assert(xz_xp_input(p, &dead)); /* a LOAD from the stick itself ends with it */
  pull(stick_a, 17); atomic_store(&gen_of[0], 0);
  struct xz_extra_decks now; uint64_t deadline = wall_ms() + 10000;
  while (atomic_load(&said[0]) < 0 || atomic_load(&said[1]) < 0) { assert(wall_ms() < deadline); nap(); }
  if (!(round & 1)) {
   assert(atomic_load(&said[0]) == XZ_XP_RELEASE_LOOPED);
   for (int i = 0; i < 100; i++) nap();
   xz_xp_read(p, &now); assert(xz_extra_emergency(&now.deck[0]) && now.deck[0].playing);
   assert(xz_xp_input(p, &e));
  }
  do { assert(wall_ms() < deadline); nap(); xz_xp_read(p, &now); } while (now.deck[0].track_id != 2 || !now.deck[0].loaded || xz_extra_emergency(&now.deck[0]));
  assert(!now.deck[1].loaded || now.deck[1].track_id != 1 || !now.deck[1].playing);
  xz_xp_stop(p); threaded_clock = 0; xz_xp_destroy(p); p = NULL;
  assert(!fds_under(dir_a) && !fds_under(dir_b));
 }
 puts("PASS with the real workers: the loop runs until a LOAD from another stick, also one that was under way, takes over");
}

int main(int argc, char **argv) {
 assert(argc >= 3); assert(!pthread_mutex_init(&f.lock, NULL)); owner_thread = pthread_self();
 for (int d = 0; d < 2; d++) { kept[d] = malloc(KEEP * 2u * sizeof(float)); assert(kept[d]); }
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]); snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", argv[1]);
 snprintf(original, sizeof original, "%s", argv[2]);
 build_analysis();
 snprintf(stick_a, sizeof stick_a, "%s/sda", argv[1]); snprintf(stick_b, sizeof stick_b, "%s/sdb", argv[1]);
 assert(strlen(stick_a) < 190); /* what a deck keeps of a stick's name */
 snprintf(dir_a, sizeof dir_a, "%s1", stick_a); snprintf(dir_b, sizeof dir_b, "%s1", stick_b);
 mkdir(dir_a, 0755); mkdir(dir_b, 0755);
 snprintf(track[0], sizeof track[0], "%s/a.wav", dir_a); snprintf(track[1], sizeof track[1], "%s/b.wav", dir_b);
 if (argc < 4) {
  test_pulled(); test_short_history(); test_deliberate(); test_read_fails_first(0); test_read_fails_first(1);
  test_loop_controls(); test_ram(); test_length();
 }
 test_real_workers();
 for (int d = 0; d < 2; d++) free(kept[d]);
 pthread_mutex_destroy(&f.lock);
 return 0;
}
