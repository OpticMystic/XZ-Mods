/* SPDX-License-Identifier: MIT */
/* DECK 3/4 with several sticks on one USB hub: the real players and the real RAM copy service, folders for sticks.
   USB 1 holds sticks A (sda1, source 1) and B (sdb1, source 3), USB 2 holds C (sdc1, source 2). USB STOP takes a whole
   port; a pulled or ejected stick takes its own tracks and loads only. */
#define main retained_player_acceptance
#include "../test_extra_player.c"
#undef main
#include "../ram/budget.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

static char hub_base[512];
static char track_path[3][640]; /* 0: usb1/sda1/a.wav (src 1), 1: usb1/sdb1/b.wav (src 3), 2: usb2/sdc1/c.wav (src 2) */
static atomic_uint hub_gen[XZ_EXTRA_MAX_SOURCES];

static uint64_t hub_generation(void *unused, unsigned source) {
 (void)unused;
 assert(source >= 1 && source <= XZ_EXTRA_MAX_SOURCES);
 return atomic_load(&hub_gen[source - 1]);
}
static uint64_t hub_cue_generation(unsigned source) { return hub_generation(NULL, source); }

/* Track 100 + i: one file per format, on the drive that is source 3 + i (3..6 behind USB 1's hub, 7..10 behind USB 2's). */
static char format_path[XZ_EXTRA_MAX_SOURCES][640]; static int formats;
/* A load can be held while it looks for its file: 1 armed, 2 a load waits there. */
static atomic_int resolve_gate;
static int hub_resolve(int source, uint32_t id, uint64_t generation, struct xz_extra_track *out) {
 int armed = 1;
 if (atomic_compare_exchange_strong(&resolve_gate, &armed, 2)) while (atomic_load(&resolve_gate) == 2) { struct timespec t = {0, 1000000}; nanosleep(&t, NULL); }
 if (id >= 100 && id < 100u + (unsigned)formats) {
  if (source != 3 + (int)(id - 100u) || generation != hub_generation(NULL, (unsigned)source)) return -1;
  int rc = resolve(1, 1, out);
  out->source = source; out->physical_source = source < 7 ? 1 : 2; out->track_id = id;
  snprintf(out->path, sizeof out->path, "%s", format_path[id - 100u]);
  return rc;
 }
 if (id < 1 || id > 3) return -1;
 int want_src = id == 1 ? 1 : id == 2 ? 3 : 2;
 int phys = id == 3 ? 2 : 1;
 if (source != want_src || generation != hub_generation(NULL, (unsigned)source)) return -1;
 int rc = resolve(phys, 1, out);
 out->source = source;
 out->physical_source = phys;
 out->track_id = id;
 snprintf(out->path, sizeof out->path, "%s", track_path[id - 1]);
 return rc;
}
static struct { int count, source, port; char path[1024]; } cue_saved;
static int keep_cue_write(int deck, const struct xz_extra_track *t, uint64_t gen, int32_t length,
                          const struct xz_saved_cues *s, const struct xz_cue_edit *edit) {
 (void)deck; (void)length; (void)edit;
 assert(gen == hub_generation(NULL, (unsigned)t->source) && s->hot[1].set);
 cue_saved.count++; cue_saved.source = t->source; cue_saved.port = t->physical_source; snprintf(cue_saved.path, sizeof cue_saved.path, "%s", t->path);
 return 1;
}
static int no_cue_write(int deck, const struct xz_extra_track *t, uint64_t gen, int32_t length,
                        const struct xz_saved_cues *s, const struct xz_cue_edit *edit) {
 (void)deck; (void)t; (void)gen; (void)length; (void)s; (void)edit; return 1;
}

static struct { int deck, slot; uint32_t stop; enum xz_xp_release what; } said[16];
static int says;
static void answer(void *ctx, int deck, int slot, uint32_t stop, enum xz_xp_release what) {
 assert(ctx == &says && says < 16);
 said[says].deck = deck; said[says].slot = slot; said[says].stop = stop; said[says].what = what; says++;
}
static int answered(int deck, int slot, uint32_t stop, enum xz_xp_release what) {
 for (int i = 0; i < says; i++)
  if (said[i].deck == deck && said[i].slot == slot && said[i].stop == stop && said[i].what == what) return 1;
 return 0;
}

static int fds_under(const char *prefix) {
 DIR *dir = opendir("/proc/self/fd");
 assert(dir);
 int n = 0; size_t len = strlen(prefix);
 struct dirent *e;
 while ((e = readdir(dir))) {
  char link[300], target[1024];
  if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
  snprintf(link, sizeof link, "/proc/self/fd/%s", e->d_name);
  ssize_t got = readlink(link, target, sizeof target - 1);
  if (got <= 0) continue;
  target[got] = 0;
  if (!strncmp(target, prefix, len) && target[len] == '/') n++;
 }
 closedir(dir);
 return n;
}
static unsigned submitted(int d) { pthread_mutex_lock(&f.lock); unsigned n = f.submits[d]; pthread_mutex_unlock(&f.lock); return n; }
static uint64_t wall_ms(void) {
 struct timespec t; assert(!clock_gettime(CLOCK_MONOTONIC, &t));
 return (uint64_t)t.tv_sec * 1000u + (unsigned long)t.tv_nsec / 1000000u;
}
static void real_nap(void) { struct timespec t = {0, 2000000}; nanosleep(&t, NULL); }
static void wait_fds(const char *prefix, int want, int stepping) {
 uint64_t deadline = wall_ms() + 10000;
 while (fds_under(prefix) != want) {
  assert(wall_ms() < deadline);
  if (stepping) advance(10);
  real_nap();
 }
}
static struct xz_ram_status ram_of(struct xz_ram_extra *s, unsigned d) { struct xz_ram_status r; xz_ram_extra_status(s, d, &r); return r; }
static void copy_file(const char *from, const char *to) {
 FILE *in = fopen(from, "rb"), *out = fopen(to, "wb"); assert(in && out);
 unsigned char b[32768]; size_t n;
 while ((n = fread(b, 1, sizeof b, in))) assert(fwrite(b, 1, n, out) == n);
 assert(!ferror(in)); fclose(in); assert(!fclose(out));
}
static void load_hub(int deck, int source, uint32_t id) {
 struct xz_extra_deck_event e = event(deck, XZ_EXTRA_IN_LOAD, 1);
 e.load.source = source; e.load.track_id = id;
 e.load.media_generation = hub_generation(NULL, (unsigned)source);
 assert(input(e)); step();
 assert(view.deck[deck].loaded && view.deck[deck].source == source);
}

static void test_hub_decks34_without_ram(const char *usb1_dir, const char *usb2_dir) {
 clock_ms = 1000; master = 12000; says = 0;
 atomic_store(&hub_gen[0], 11); atomic_store(&hub_gen[1], 22); atomic_store(&hub_gen[2], 33);
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
                         now_ms, resolve, master_bpm, NULL, hub_resolve, 0, 0};
 p = xz_xp_create(&env); assert(p); fake_route(12345); step();
 xz_xp_set_source_generation(p, hub_cue_generation);
 xz_xp_set_cue_store(p, NULL, no_cue_write);
 xz_xp_set_release_answer(p, answer, &says);

 /* Deck 3 loads hub drive B (source=3, physical_source=1); Deck 4 loads USB 2 (source=2, physical_source=2). */
 load_hub(0, 3, 2);
 load_hub(1, 2, 3);
 assert(view.deck[0].physical_source == 1 && view.deck[1].physical_source == 2);
 press(0, XZ_EXTRA_IN_PLAY); press(1, XZ_EXTRA_IN_PLAY);
 advance(400);
 assert(view.deck[0].playing && view.deck[1].playing);
 assert(fds_under(usb1_dir) == 1 && fds_under(usb2_dir) == 1);

 /* USB STOP on physical port 1 unloads Deck 3 (hub drive source=3!) and closes its FD; Deck 4 on USB 2 stays playing! */
 assert(xz_xp_release_source(p, 1, 71) == 2);
 atomic_store(&hub_gen[0], 0); atomic_store(&hub_gen[2], 0);
 for (unsigned i = 0; i < 4 && says < 2; i++) step();
 assert(answered(0, 1, 71, XZ_XP_RELEASE_UNLOADED) && answered(1, 1, 71, XZ_XP_RELEASE_NOTHING));
 assert(!view.deck[0].loaded && view.deck[1].loaded && view.deck[1].playing);
 assert(fds_under(usb1_dir) == 0 && fds_under(usb2_dir) == 1);

 xz_xp_stop(p); xz_xp_destroy(p); p = NULL;
 assert(fds_under(usb1_dir) == 0 && fds_under(usb2_dir) == 0);
 puts("PASS hub Deck 3/4 playback & USB STOP (no RAM): hub source=3 on USB1 unloaded, USB2 deck untouched");
}

static void test_hub_decks34_with_ram(const char *usb1_dir) {
 clock_ms = 1000; master = 12000; says = 0;
 atomic_store(&hub_gen[0], 11); atomic_store(&hub_gen[2], 33);
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
                         now_ms, resolve, master_bpm, NULL, hub_resolve, 0, 0};
 p = xz_xp_create(&env); assert(p); fake_route(12345); step();
 struct xz_ram_extra *svc = xz_ram_extra_create(NULL, fake_link, hub_generation); assert(svc);
 struct xz_ram_player_service ops = xz_ram_extra_player_service(svc);
 xz_xp_set_ram_service(p, &ops);
 xz_xp_set_source_generation(p, hub_cue_generation);
 xz_xp_set_cue_store(p, NULL, no_cue_write);
 xz_xp_set_release_answer(p, answer, &says);

 /* Deck 3 plays hub drive B (source=3, physical=1) -> RAM cached; Deck 4 plays primary drive A (source=1) -> cancelled. */
 load_hub(0, 3, 2);
 load_hub(1, 1, 1);
 struct xz_ram_status s1 = ram_of(svc, 1);
 assert(xz_ram_extra_command(svc, 1, XZ_RAM_CANCEL, &s1.key) == XZ_RAM_ACCEPTED);
 press(0, XZ_EXTRA_IN_PLAY); press(1, XZ_EXTRA_IN_PLAY);
 uint64_t deadline = wall_ms() + 10000;
 while (ram_of(svc, 0).state != XZ_RAM_READY) {
  assert(wall_ms() < deadline && ram_of(svc, 0).state != XZ_RAM_ERROR);
  advance(10); real_nap();
 }
 wait_fds(usb1_dir, 1, 1); /* only Deck 4 still holds an FD on USB 1 */

 /* USB STOP on physical port 1: Deck 3 keeps playing from RAM, Deck 4 unloaded, 0 FDs remain on USB 1! */
 xz_ram_extra_source_gone(svc, 1);
 assert(xz_xp_release_source(p, 1, 72) == 2);
 advance(10);
 atomic_store(&hub_gen[0], 0); atomic_store(&hub_gen[2], 0);
 assert(answered(0, 1, 72, XZ_XP_RELEASE_KEPT) && answered(1, 1, 72, XZ_XP_RELEASE_UNLOADED));
 assert(view.deck[0].playing && view.deck[0].loaded && !view.deck[1].loaded);
 wait_fds(usb1_dir, 0, 1);
 advance(500);
 assert(view.deck[0].playing && fds_under(usb1_dir) == 0);

 xz_xp_stop(p);
 xz_ram_extra_destroy(svc);
 xz_xp_destroy(p); p = NULL;
 assert(fds_under(usb1_dir) == 0);
 puts("PASS hub Deck 3/4 playback & USB STOP (RAM): hub source=3 plays on from RAM with 0 stick FDs");
}

/* ---- one stick of the port goes, its sibling plays on ---- */
static char stick_a[700], stick_b[700];
static struct xz_xp_players *fresh_players(struct xz_ram_extra **svc) {
 clock_ms = 1000; master = 12000; says = 0;
 atomic_store(&hub_gen[0], 11); atomic_store(&hub_gen[1], 22); atomic_store(&hub_gen[2], 33);
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
                         now_ms, resolve, master_bpm, NULL, hub_resolve, 0, 0};
 p = xz_xp_create(&env); assert(p); fake_route(12345); step();
 if (svc) {
  *svc = xz_ram_extra_create(NULL, fake_link, hub_generation); assert(*svc);
  struct xz_ram_player_service ops = xz_ram_extra_player_service(*svc);
  xz_xp_set_ram_service(p, &ops);
 }
 xz_xp_set_source_generation(p, hub_cue_generation);
 xz_xp_set_cue_store(p, NULL, no_cue_write);
 xz_xp_set_release_answer(p, answer, &says);
 return p;
}
/* As extra_decks.c asks for one stick: the copies first, then the decks. */
static void stick_goes(struct xz_ram_extra *svc, const char *stick, uint32_t stop) {
 if (svc) xz_ram_extra_stick_gone(svc, stick);
 assert(xz_xp_release_stick(p, 1, stick, stop) == 2);
}
static void test_sibling_plays_on(const char *a_dir, const char *b_dir) {
 /* Without RAM copies: B is pulled under DECK 4; DECK 3 on A never stops, keeps its file and its place. */
 fresh_players(NULL);
 load_hub(0, 1, 1); load_hub(1, 3, 2);
 press(0, XZ_EXTRA_IN_PLAY); press(1, XZ_EXTRA_IN_PLAY); advance(300);
 int32_t at = view.deck[0].elapsed_ms;
 stick_goes(NULL, stick_b, 81); atomic_store(&hub_gen[2], 0);
 advance(300);
 assert(answered(0, 1, 81, XZ_XP_RELEASE_NOTHING) && answered(1, 1, 81, XZ_XP_RELEASE_UNLOADED) && says == 2);
 assert(view.deck[0].loaded && view.deck[0].playing && view.deck[0].source == 1 && view.deck[0].elapsed_ms > at + 200);
 assert(!view.deck[1].loaded && fds_under(a_dir) == 1 && !fds_under(b_dir));
 /* The other way round: A, the port's first source, goes; DECK 4 on B plays on although both are USB 1. */
 atomic_store(&hub_gen[2], 34); load_hub(1, 3, 2); press(1, XZ_EXTRA_IN_PLAY); advance(300); says = 0;
 stick_goes(NULL, stick_a, 82); atomic_store(&hub_gen[0], 0); advance(300);
 assert(answered(0, 1, 82, XZ_XP_RELEASE_UNLOADED) && answered(1, 1, 82, XZ_XP_RELEASE_NOTHING));
 assert(!view.deck[0].loaded && view.deck[1].playing && !fds_under(a_dir) && fds_under(b_dir) == 1);
 /* Both at once, before a deck looked: one entry, both answered, each for its own stick. */
 atomic_store(&hub_gen[0], 12); load_hub(0, 1, 1); says = 0;
 stick_goes(NULL, stick_a, 83); stick_goes(NULL, stick_b, 84); advance(20);
 assert(says == 4 && answered(0, 1, 83, XZ_XP_RELEASE_UNLOADED) && answered(0, 1, 84, XZ_XP_RELEASE_NOTHING) &&
        answered(1, 1, 83, XZ_XP_RELEASE_NOTHING) && answered(1, 1, 84, XZ_XP_RELEASE_UNLOADED));
 /* The list is bounded: the fifth waiting stick is not taken, and nobody waits for it; a repeated one takes no room. */
 char many[32]; says = 0;
 for (int i = 0; i < XZ_XP_GONE_STICKS; i++) { snprintf(many, sizeof many, "/media/usb1/sd%c", 'p' + i); assert(xz_xp_release_stick(p, 1, many, 90u + (uint32_t)i) == 2); }
 assert(!xz_xp_release_stick(p, 1, "/media/usb1/sdz", 99) && xz_xp_release_stick(p, 1, "/media/usb1/sdp", 95) == 2);
 assert(!xz_xp_release_stick(p, 1, "", 96) && !xz_xp_release_stick(p, 3, "/media/usb1/sdp", 96) && !xz_xp_release_stick(p, 1, NULL, 96));
 advance(20); assert(says == 2 * XZ_XP_GONE_STICKS && answered(0, 1, 95, XZ_XP_RELEASE_NOTHING) && !answered(0, 1, 90, XZ_XP_RELEASE_NOTHING));
 xz_xp_stop(p); xz_xp_destroy(p); p = NULL;
 assert(!fds_under(a_dir) && !fds_under(b_dir));
 puts("PASS a pulled stick unloads its own deck; the deck on its sibling plays on, whichever of the two went");
}
static void test_sibling_with_ram(const char *a_dir, const char *b_dir) {
 struct xz_ram_extra *svc;
 fresh_players(&svc);
 load_hub(0, 3, 2); load_hub(1, 1, 1);
 press(0, XZ_EXTRA_IN_PLAY); press(1, XZ_EXTRA_IN_PLAY);
 uint64_t deadline = wall_ms() + 10000;
 while (ram_of(svc, 0).state != XZ_RAM_READY || ram_of(svc, 1).state != XZ_RAM_READY) { assert(wall_ms() < deadline); advance(10); real_nap(); }
 wait_fds(a_dir, 0, 1); wait_fds(b_dir, 0, 1);
 /* B is pulled: DECK 3's copy is kept for good; DECK 4's stays a normal copy that can still go back to its stick. */
 stick_goes(svc, stick_b, 85); advance(10); atomic_store(&hub_gen[2], 0); advance(500);
 assert(answered(0, 1, 85, XZ_XP_RELEASE_KEPT) && answered(1, 1, 85, XZ_XP_RELEASE_NOTHING));
 assert(view.deck[0].playing && view.deck[1].playing);
 struct xz_ram_status s0 = ram_of(svc, 0), s1 = ram_of(svc, 1);
 assert((s0.retained_assets & XZ_RAM_AUDIO) && !s0.can_release && s1.can_release && s1.state == XZ_RAM_READY);
 assert(xz_ram_extra_command(svc, 1, XZ_RAM_RELEASE, &s1.key) == XZ_RAM_ACCEPTED);
 wait_fds(a_dir, 1, 1); advance(300);
 assert(view.deck[0].playing && view.deck[1].playing && !fds_under(b_dir));
 xz_xp_stop(p); xz_ram_extra_destroy(svc); xz_xp_destroy(p); p = NULL;
 puts("PASS with RAM copies: the pulled stick's track plays on from RAM, its sibling's copy is untouched");
}
/* Every file format from every drive slot a hub adds, with the beat grid, cues and artist of its own analysis, and a hot
   cue saved back to that drive. */
static void test_formats(void) {
 for (int i = 0; i < formats; i++) {
  int source = 3 + i, deck = i & 1;
  fresh_players(NULL); atomic_store(&hub_gen[source - 1], 70u + (unsigned)i);
  xz_xp_set_cue_store(p, NULL, keep_cue_write); memset(&cue_saved, 0, sizeof cue_saved);
  load_hub(deck, source, 100u + (uint32_t)i);
  assert(view.deck[deck].physical_source == (source < 7 ? 1 : 2) && !strcmp(view.deck[deck].artist, "Artist A"));
  assert(view.deck[deck].hot_cue[0].set && view.deck[deck].hot_cue[0].ms == 300 && view.deck[deck].hot_cue[7].set);
  assert(view.deck[deck].grid_count == 4 && view.deck[deck].wave.count == 300);
  unsigned before = submitted(deck);
  press(deck, XZ_EXTRA_IN_PLAY); advance(600);
  assert(view.deck[deck].playing && view.deck[deck].elapsed_ms > 400 && submitted(deck) > before + 30);
  struct xz_extra_deck_event e = event(deck, XZ_EXTRA_IN_HOT_CUE, 1); e.hot_cue = 1; assert(input(e)); e.pressed = 0; assert(input(e)); step();
  assert(view.deck[deck].hot_cue[1].set && cue_saved.count == 1 && cue_saved.source == source &&
         cue_saved.port == (source < 7 ? 1 : 2) && !strcmp(cue_saved.path, format_path[i]));
  xz_xp_stop(p); xz_xp_destroy(p); p = NULL;
  printf("PASS source %d (USB %d): %s with grid, cues, waveform; hot cue saved to its own stick\n", source, source < 7 ? 1 : 2, strrchr(format_path[i], '.') + 1);
 }
}
/* A LOAD from B that is still being read when A goes is finished; one from the stick that goes is not. */
static void test_running_load(void) {
 fresh_players(NULL);
 xz_xp_set_release_answer(p, NULL, NULL);
 assert(!xz_xp_start(p)); /* the real workers and the background loader */
 for (int round = 0; round < 6; round++) {
  int from_b = round & 1;
  struct xz_extra_deck_event e = event(0, XZ_EXTRA_IN_LOAD, 1);
  atomic_store(&hub_gen[0], 40u + (unsigned)round); atomic_store(&hub_gen[2], 60u + (unsigned)round);
  e.load.source = from_b ? 3 : 1; e.load.track_id = from_b ? 2 : 1; e.load.media_generation = hub_generation(NULL, from_b ? 3 : 1);
  assert(xz_xp_input(p, &e));
  stick_goes(NULL, stick_a, 100u + (uint32_t)round);
  if (!from_b) atomic_store(&hub_gen[0], 0);
  struct xz_extra_decks now; uint64_t deadline = wall_ms() + 10000;
  if (from_b) { do { assert(wall_ms() < deadline); real_nap(); xz_xp_read(p, &now); } while (!now.deck[0].loaded || now.deck[0].source != 3); }
  else { for (int i = 0; i < 100; i++) real_nap(); xz_xp_read(p, &now); assert(!now.deck[0].loaded || now.deck[0].source != 1); }
 }
 xz_xp_stop(p); xz_xp_destroy(p); p = NULL;
 puts("PASS a load from a sibling finishes while another stick is pulled; a load from the pulled stick ends with it");
}

/* DECK 3 plays from one stick and loads from another when the first one goes: the load is not that stick's. It was
   dropped without a word, by the wait for the cue pre-read of the track that goes (case 0), and by a USB STOP of the
   other port while it still looked for its file (case 1). A load from the port that stops does end (case 2). */
static void threaded_load(int source, uint32_t id) {
 struct xz_extra_deck_event e = event(0, XZ_EXTRA_IN_LOAD, 1);
 e.load.source = source; e.load.track_id = id; e.load.media_generation = hub_generation(NULL, (unsigned)source);
 assert(xz_xp_input(p, &e));
}
static int comes(int source, unsigned ms) {
 struct xz_extra_decks now; uint64_t deadline = wall_ms() + ms;
 do { real_nap(); xz_xp_read(p, &now); if (now.deck[0].loaded && now.deck[0].source == source) return 1; } while (wall_ms() < deadline);
 return 0;
}
static void test_load_from_another_stick(void) {
 for (int stop = 0; stop < 3; stop++) {
  fresh_players(NULL); xz_xp_set_release_answer(p, NULL, NULL); assert(!xz_xp_start(p));
  /* 0: plays A, loads B, A is pulled. 1: plays C (USB 2), loads A, USB 2 stops. 2: plays C, loads B, USB 1 stops. */
  int from = stop ? 2 : 1, to = stop == 1 ? 1 : 3;
  threaded_load(from, stop ? 3 : 1); assert(comes(from, 10000));
  atomic_store(&resolve_gate, 1); threaded_load(to, to == 1 ? 1 : 2);
  for (uint64_t deadline = wall_ms() + 10000; atomic_load(&resolve_gate) != 2; real_nap()) assert(wall_ms() < deadline);
  if (!stop) { stick_goes(NULL, stick_a, 120); atomic_store(&hub_gen[0], 0); }
  else assert(xz_xp_release_source(p, stop == 1 ? 2 : 1, 120u + (uint32_t)stop) == 2);
  for (int i = 0; i < 50; i++) real_nap(); /* the deck's worker has the request; it may wait for the loader */
  atomic_store(&resolve_gate, 0);
  if (stop < 2) { if (!comes(to, 5000)) { fprintf(stderr, "case %d: the load from source %d was dropped when the stick of source %d went\n", stop, to, from); assert(0); } }
  else assert(!comes(to, 600));
  xz_xp_stop(p); xz_xp_destroy(p); p = NULL;
 }
 puts("PASS a load goes on when the stick of the deck's present track, or the other port, goes; one from the port that stops ends");
}

int main(int argc, char **argv) {
 assert(argc >= 3 && argc <= 3 + XZ_EXTRA_MAX_SOURCES - 2); assert(!pthread_mutex_init(&f.lock, NULL));
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]);
 snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", argv[1]);
 build_analysis();
 snprintf(hub_base, sizeof hub_base, "%s", argv[1]);

 char usb1_dir[560], usb2_dir[560], d[600];
 snprintf(usb1_dir, sizeof usb1_dir, "%s/usb1", argv[1]);
 snprintf(usb2_dir, sizeof usb2_dir, "%s/usb2", argv[1]);
 mkdir(usb1_dir, 0755); mkdir(usb2_dir, 0755);
 snprintf(d, sizeof d, "%s/sda1", usb1_dir); mkdir(d, 0755);
 snprintf(d, sizeof d, "%s/sdb1", usb1_dir); mkdir(d, 0755);
 snprintf(d, sizeof d, "%s/sdc1", usb2_dir); mkdir(d, 0755);

 snprintf(track_path[0], sizeof track_path[0], "%s/sda1/a.wav", usb1_dir);
 snprintf(track_path[1], sizeof track_path[1], "%s/sdb1/b.wav", usb1_dir);
 snprintf(track_path[2], sizeof track_path[2], "%s/sdc1/c.wav", usb2_dir);
 for (int i = 0; i < 3; i++) copy_file(argv[2], track_path[i]);

 char a_dir[620], b_dir[620];
 snprintf(a_dir, sizeof a_dir, "%s/sda1", usb1_dir); snprintf(b_dir, sizeof b_dir, "%s/sdb1", usb1_dir);
 snprintf(stick_a, sizeof stick_a, "%s/sda", usb1_dir); snprintf(stick_b, sizeof stick_b, "%s/sdb", usb1_dir);
 assert(strlen(stick_a) < 190); /* what a deck keeps of a stick's name */
 test_hub_decks34_without_ram(usb1_dir, usb2_dir);
 test_sibling_plays_on(a_dir, b_dir);
 test_sibling_with_ram(a_dir, b_dir);
 test_running_load();
 test_load_from_another_stick();
 for (int i = 3; i < argc; i++, formats++) {
  snprintf(d, sizeof d, "%s/sd%c1", i - 3 < 4 ? usb1_dir : usb2_dir, 'k' + i - 3); mkdir(d, 0755);
  snprintf(format_path[formats], sizeof format_path[0], "%s/track%s", d, strrchr(argv[i], '.')); copy_file(argv[i], format_path[formats]);
 }
 test_formats();
 test_hub_decks34_with_ram(usb1_dir);
 pthread_mutex_destroy(&f.lock);
 return 0;
}
