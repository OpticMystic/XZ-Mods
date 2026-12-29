/* SPDX-License-Identifier: MIT */
/* UNLOAD of DECK 3/4 (XZ_EXTRA_IN_UNLOAD): the real players, the real RAM copy service, a fake transport.
   Refused, with the reason, while the deck plays, is held, slips, is on REV or loads; otherwise the deck is as it was
   after start-up, and its files, RAM copy and ledger bytes are back. Linux only.
   Usage: test-deck-unload FIXTURE_DIR REFERENCE_WAV */
#define main retained_player_acceptance
#include "test_extra_player.c"
#undef main
#include "stick_decks.h"

static struct xz_ram_extra *service;
static atomic_uint answers; /* beside the workers: how many a stop got */
static void count_answer(void *ctx, int deck, int slot, uint32_t stop, enum xz_xp_release what) {
 (void)deck; (void)slot; (void)stop; (void)what; atomic_fetch_add((atomic_uint *)ctx, 1);
}
static atomic_int gate, waiting; /* holds a load while it looks its track up */
static int gated_resolve(int source, uint32_t id, uint64_t generation, struct xz_extra_track *out) {
 if (atomic_load(&gate)) { atomic_store(&waiting, 1); while (atomic_load(&gate)) real_nap(); atomic_store(&waiting, 0); }
 return gone_resolve(source, id, generation, out);
}
static void open_decks(int with_ram) {
 clock_ms = 1000; master = 12000; says = 0;
 atomic_store(&stick_generation[0], 99); atomic_store(&stick_generation[1], 7);
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL,
                         gated_resolve, 0, 0};
 p = xz_xp_create(&env); assert(p); fake_route(12345); step();
 service = NULL;
 if (with_ram) {
  service = xz_ram_extra_create(NULL, fake_link, gone_generation); assert(service);
  struct xz_ram_player_service ops = xz_ram_extra_player_service(service);
  xz_xp_set_ram_service(p, &ops);
 }
 xz_xp_set_source_generation(p, gone_cue_generation); xz_xp_set_cue_store(p, NULL, no_cue_write);
 xz_xp_set_release_answer(p, answer, &says);
}
static void close_decks(void) {
 xz_xp_stop(p); if (service) xz_ram_extra_destroy(service);
 xz_xp_destroy(p); p = NULL; service = NULL;
 assert(!stick_fds(1) && !stick_fds(2));
}
static struct xz_extra_deck_event unload_of(int d, uint32_t revision) {
 struct xz_extra_deck_event e = event(d, XZ_EXTRA_IN_UNLOAD, 1); e.unload_revision = revision; return e;
}
static int unload(int d) { int taken = input(unload_of(d, view.deck[d].timeline.load_revision)); step(); return taken; }
/* A press that must do nothing but say why; the view already said it before. */
static void refused(int d, enum xz_extra_unload why, const char *notice) {
 step(); struct xz_xp_debug before = debug(d);
 if (view.deck[d].unload != (int)why) { fprintf(stderr, "DECK %d: unload %d, expected %d (%s)\n", d + 3, view.deck[d].unload, why, notice); assert(0); }
 assert(!strcmp(xz_extra_unload_text(d, why), notice));
 uint32_t revision = view.deck[d].timeline.load_revision; int was = view.deck[d].loaded;
 assert(unload(d) == (why != XZ_EXTRA_UNLOAD_EMPTY));
 if (why != XZ_EXTRA_UNLOAD_EMPTY) assert(!strcmp(view.notice, notice));
 assert(view.deck[d].loaded == was && view.deck[d].timeline.load_revision == revision && debug(d).state == before.state);
}
static void ready(int d) { step(); assert(view.deck[d].loaded && view.deck[d].unload == XZ_EXTRA_UNLOAD_READY); }

static void refusals(void) {
 open_decks(0);
 refused(0, XZ_EXTRA_UNLOAD_EMPTY, "NO TRACK ON DECK 3"); refused(1, XZ_EXTRA_UNLOAD_EMPTY, "NO TRACK ON DECK 4");
 load_from(0, 1); ready(0);
 press(0, XZ_EXTRA_IN_PLAY); advance(300);
 refused(0, XZ_EXTRA_UNLOAD_PLAYING, "UNLOAD: PAUSE DECK 3 FIRST");
 press(0, XZ_EXTRA_IN_PLAY); advance(50); ready(0);
 press(0, XZ_EXTRA_IN_CUE); advance(50); hold(0, XZ_EXTRA_IN_CUE, 1); advance(50); /* CUE held at the cue point plays */
 refused(0, XZ_EXTRA_UNLOAD_PLAYING, "UNLOAD: PAUSE DECK 3 FIRST");
 hold(0, XZ_EXTRA_IN_CUE, 0); advance(50); ready(0);
 /* The platter: held while paused, and held while playing, which goes on when the hand lets go. */
 press(0, XZ_EXTRA_IN_VINYL); assert(view.deck[0].vinyl);
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 1); jog(0, 40); advance(20);
 refused(0, XZ_EXTRA_UNLOAD_HELD, "UNLOAD: LET GO OF DECK 3'S JOG FIRST");
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 0); advance(400); ready(0);
 press(0, XZ_EXTRA_IN_PLAY); advance(900); hold(0, XZ_EXTRA_IN_JOG_TOUCH, 1); advance(20);
 assert(!view.deck[0].playing && view.deck[0].held_playing);
 refused(0, XZ_EXTRA_UNLOAD_PLAYING, "UNLOAD: PAUSE DECK 3 FIRST");
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 0); advance(900); assert(view.deck[0].playing);
 /* The brake of a VINYL pause still sounds; with SLIP the track then runs on underneath a paused deck. */
 press(0, XZ_EXTRA_IN_SLIP); press(0, XZ_EXTRA_IN_PLAY);
 refused(0, XZ_EXTRA_UNLOAD_PLAYING, "UNLOAD: PAUSE DECK 3 FIRST");
 advance(3000); assert(!view.deck[0].playing && view.deck[0].slip_active);
 refused(0, XZ_EXTRA_UNLOAD_SLIP, "UNLOAD: TURN SLIP OFF ON DECK 3 FIRST");
 press(0, XZ_EXTRA_IN_SLIP); advance(3000); if (view.deck[0].playing) { press(0, XZ_EXTRA_IN_PLAY); advance(3000); }
 ready(0);
 press(0, XZ_EXTRA_IN_REVERSE); assert(view.deck[0].reverse);
 refused(0, XZ_EXTRA_UNLOAD_REV, "UNLOAD: TURN REV OFF ON DECK 3 FIRST");
 press(0, XZ_EXTRA_IN_REVERSE); ready(0);
 /* Tapped for one track, turned up after another was loaded: that one stays. */
 uint32_t old = view.deck[0].timeline.load_revision;
 load_from(0, 2); assert(view.deck[0].timeline.load_revision != old);
 assert(input(unload_of(0, old))); step();
 assert(!strcmp(view.notice, "DECK 3 HAS ANOTHER TRACK NOW: NOT UNLOADED") && view.deck[0].loaded && view.deck[0].track_id == 2);
 /* A held button's repeat and a release are not presses. */
 struct xz_extra_deck_event e = unload_of(0, 0); e.held = 1; input(e); e.held = 0; e.pressed = 0; input(e); step();
 assert(view.deck[0].loaded);
 /* The end of the track is as good as a pause. LOAD LOCK is about loads onto a playing deck and changes nothing. */
 xz_xp_set_load_lock(p, 1);
 seek(0, 999999); assert(debug(0).state == XZ_XP_ENDED); ready(0);
 assert(unload(0) && !view.deck[0].loaded && !strcmp(view.notice, "DECK 3 UNLOADED"));
 close_decks();
 puts("PASS UNLOAD refuses a deck that plays, is held, slips, is on REV or has another track by now, and says so before and after the press");
}

/* Everything a DJ can leave on a deck goes: the published deck is byte for byte the one from before the first load. */
static void as_after_start(void) {
 open_decks(0); advance(20);
 struct xz_extra_deck empty = view.deck[0];
 assert(!empty.loaded && empty.unload == XZ_EXTRA_UNLOAD_EMPTY);
 for (int round = 0; round < 3; round++) {
  load_from(0, 1); load_from(1, 3); assert(view.deck[0].hot_cue[0].set && stick_fds(1) == 1);
  press(0, XZ_EXTRA_IN_SYNC); assert(view.deck[0].sync.requested);
  struct xz_extra_deck_event pad = event(0, XZ_EXTRA_IN_HOT_CUE, 1); pad.hot_cue = 4; assert(input(pad)); pad.pressed = 0; assert(input(pad)); step();
  press(0, XZ_EXTRA_IN_PLAY); advance(700);
  press(0, XZ_EXTRA_IN_LOOP_IN); advance(500); press(0, XZ_EXTRA_IN_LOOP_OUT); advance(200);
  assert(view.deck[0].loop.active);
  press(0, XZ_EXTRA_IN_MEMORY); press(0, XZ_EXTRA_IN_PLAY); advance(100);
  press(1, XZ_EXTRA_IN_PLAY); advance(100);
  press(0, XZ_EXTRA_IN_MASTER); assert(view.deck[0].master && view.deck[1].playing);
  ready(0);
  uint32_t epoch = view.deck[0].jog_content_epoch; int other = view.deck[1].elapsed_ms;
  assert(unload(0));
  if (round == 1) advance(3000); /* what the load left behind is collected later: that must not show either */
  struct xz_extra_deck now = view.deck[0];
  assert(!now.master && view.deck[1].master); /* master went to the deck that plays, as when a master stops */
  now.jog_content_epoch = empty.jog_content_epoch; now.worker_load = empty.worker_load;
  if (memcmp(&now, &empty, sizeof now)) {
   const unsigned char *a = (const void *)&now, *b = (const void *)&empty; size_t i = 0; while (a[i] == b[i]) i++;
   fprintf(stderr, "round %d: the emptied deck differs from a fresh one at byte %zu of %zu\n", round, i, sizeof now); assert(0);
  }
  assert(view.deck[0].jog_content_epoch >= epoch && !stick_fds(1));
  /* Every control of the empty deck: nothing loads, sounds or stays on, and DECK 4 plays on. */
  unsigned sounded = submitted(0);
  static const enum xz_extra_input keys[] = {XZ_EXTRA_IN_PLAY, XZ_EXTRA_IN_CUE, XZ_EXTRA_IN_JOG_TOUCH, XZ_EXTRA_IN_JOG_TURN, XZ_EXTRA_IN_SYNC,
   XZ_EXTRA_IN_SEEK, XZ_EXTRA_IN_LOOP_IN, XZ_EXTRA_IN_LOOP_OUT, XZ_EXTRA_IN_RELOOP, XZ_EXTRA_IN_LOOP_HALF, XZ_EXTRA_IN_LOOP_DOUBLE,
   XZ_EXTRA_IN_TRACK_NEXT, XZ_EXTRA_IN_TRACK_PREV, XZ_EXTRA_IN_MASTER, XZ_EXTRA_IN_SEARCH, XZ_EXTRA_IN_LOOP_4_8, XZ_EXTRA_IN_MEMORY,
   XZ_EXTRA_IN_MEMORY_DELETE, XZ_EXTRA_IN_BEAT_LOOP, XZ_EXTRA_IN_BEAT_JUMP, XZ_EXTRA_IN_KEY, XZ_EXTRA_IN_UNLOAD};
  for (int shift = 0; shift < 2; shift++) for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) {
   struct xz_extra_deck_event e = event(0, keys[i], 1); e.shift = shift;
   if (keys[i] == XZ_EXTRA_IN_JOG_TURN) e.jog.delta = 500; else if (keys[i] == XZ_EXTRA_IN_BEAT_JUMP) e.beats = 4;
   input(e); advance(20); e.pressed = 0; input(e); advance(20);
  }
  for (int i = 0; i < 16; i++) { struct xz_extra_deck_event e = event(0, XZ_EXTRA_IN_HOT_CUE, 1); e.hot_cue = i & 7; e.shift = i > 7; input(e); step(); e.pressed = 0; input(e); step(); }
  now = view.deck[0]; now.jog_content_epoch = empty.jog_content_epoch; now.worker_load = empty.worker_load;
  assert(!memcmp(&now, &empty, sizeof now) && submitted(0) == sounded && debug(0).state == XZ_XP_EMPTY);
  assert(view.deck[1].playing && view.deck[1].elapsed_ms != other);
  /* Presses made before the worker came to the UNLOAD find an empty deck. */
  load_from(0, 2); assert(!view.deck[0].sync.requested && view.deck[0].unload == XZ_EXTRA_UNLOAD_READY);
  assert(input(unload_of(0, view.deck[0].timeline.load_revision)) && input(event(0, XZ_EXTRA_IN_PLAY, 1)) && input(event(0, XZ_EXTRA_IN_MASTER, 1)));
  pad.pressed = 1; assert(input(pad)); advance(100);
  now = view.deck[0]; assert(!now.loaded && !now.playing && !now.master && submitted(0) == sounded);
  assert(input(event(0, XZ_EXTRA_IN_PLAY, 0)) >= 0); pad.pressed = 0; input(pad); step();
  assert(unload_of(1, 0).deck == 1 && input(unload_of(1, 0))); step(); assert(view.deck[1].loaded); /* it plays */
  press(1, XZ_EXTRA_IN_PLAY); advance(100); assert(unload(1) && !view.deck[1].loaded); advance(2500);
 }
 close_decks();
 puts("PASS UNLOAD leaves the deck byte for byte as after start-up, MASTER with the deck that plays, no control of the empty deck does anything, LOAD works at once");
}

/* An Emergency Loop is a track too: once it is paused the deck can be emptied. */
static void emergency(void) {
 open_decks(0); load_from(0, 1); press(0, XZ_EXTRA_IN_PLAY); advance(6000);
 atomic_store(&stick_generation[0], 0);
 assert(xz_xp_stick_pulled(p, 1, NULL, 61) == 2); advance(50);
 assert(answered(0, 1, 61, XZ_XP_RELEASE_LOOPED) && xz_extra_emergency(&view.deck[0]) && view.deck[0].playing);
 refused(0, XZ_EXTRA_UNLOAD_PLAYING, "UNLOAD: PAUSE DECK 3 FIRST");
 press(0, XZ_EXTRA_IN_PLAY); advance(50); ready(0);
 assert(unload(0) && !view.deck[0].loaded); atomic_store(&stick_generation[0], 99);
 load_from(0, 1); assert(!xz_extra_emergency(&view.deck[0])); press(0, XZ_EXTRA_IN_PLAY); advance(200); assert(view.deck[0].playing);
 close_decks();
 puts("PASS UNLOAD empties a paused Emergency Loop, and the next track is an ordinary one");
}

static uint64_t held(void) { struct xz_ram_usage u; xz_ram_usage(&u); return u.original_held + u.original_pending; }
static void wait_ram(uint64_t want) {
 uint64_t deadline = wall_ms() + 10000;
 while (held() != want) { if (wall_ms() >= deadline) { fprintf(stderr, "RAM copies hold %llu bytes, expected %llu\n", (unsigned long long)held(), (unsigned long long)want); assert(0); } real_nap(); }
}
/* The copy and every file go without the deck being touched again: during the copy, with it done, in any order. */
static void ram_and_files(void) {
 uint64_t start = held();
 open_decks(1);
 for (int i = 0; i < 40; i++) {
  load_from(0, 1 + (uint32_t)(i & 1)); load_from(1, 3);
  if (i % 4 == 3) { uint64_t deadline = wall_ms() + 10000; while (ram_of(service, 0).state != XZ_RAM_READY) { assert(wall_ms() < deadline); advance(10); real_nap(); } }
  else for (int k = i % 4; k > 0; k--) { advance(10); real_nap(); }
  assert(unload(0) && !view.deck[0].loaded);
  if (i & 1) { assert(unload(1)); wait_ram(start); wait_stick_fds(2, 0, 0); }
  wait_stick_fds(1, 0, 0);
  struct xz_ram_status s = ram_of(service, 0); assert(s.state == XZ_RAM_EMPTY && !s.retained_assets && !s.key.track_id);
  advance(300);
 }
 if (view.deck[1].loaded) assert(unload(1));
 wait_ram(start);
 close_decks(); assert(held() == start);
 puts("PASS UNLOAD during and after the RAM copy, forty times: the copy, the ledger and the files are back each time without another touch");
}

/* The runtime's shape: both workers and the loader. */
static void look(void) { xz_xp_read(p, &view); }
#define SOON(condition) do { uint64_t end_ = wall_ms() + 10000; while (look(), !(condition)) { if (wall_ms() > end_) { fprintf(stderr, "%s:%d: %s (notice \"%s\")\n", __FILE__, __LINE__, #condition, view.notice); assert(0); } consume(0, 88); consume(1, 88); real_nap(); } } while (0)
static void threaded(void) {
 threaded_clock = 1; uint64_t start = held(); open_decks(1);
 xz_xp_set_release_answer(p, count_answer, &answers);
 assert(!xz_xp_start(p));
 for (int i = 0; i < 60; i++) {
  int d = i & 1; uint32_t id = d ? 3 : 1 + (uint32_t)(i / 2 % 2);
  struct xz_extra_deck_event l = event(d, XZ_EXTRA_IN_LOAD, 1);
  l.load.source = id == 3 ? 2 : 1; l.load.track_id = id; l.load.media_generation = gone_generation(NULL, (unsigned)l.load.source);
  assert(input(l));
  /* Pressed right behind the LOAD: it is under way, so the press is refused and the track arrives. (An empty deck
     refuses the press itself until the load is on it.) */
  input(unload_of(d, 0));
  SOON(view.deck[d].loaded && view.deck[d].track_id == id && view.deck[d].unload == XZ_EXTRA_UNLOAD_READY);
  /* A second track over the first one: the deck still shows the old track while it is read, and is dim. */
  if (i % 3 == 0) {
   uint32_t before = view.deck[d].timeline.load_revision, said = view.notice_seq;
   assert(input(l) && input(unload_of(d, before)));
   SOON(view.notice_seq != said && !strcmp(view.notice, xz_extra_unload_text(d, XZ_EXTRA_UNLOAD_LOADING)));
   SOON(view.deck[d].timeline.load_revision != before && view.deck[d].unload == XZ_EXTRA_UNLOAD_READY && view.deck[d].loaded);
  }
  if (i % 5 == 4) { /* the stick is being stopped: whoever comes first empties the deck, and the stop is answered once */
   int slot = d ? 2 : 1; atomic_store(&answers, 0); uint32_t stop = 100u + (uint32_t)i;
   if (i & 2) assert(input(unload_of(d, 0)));
   xz_ram_extra_source_gone(service, (unsigned)slot); assert(xz_xp_release_source(p, slot, stop) == 2);
   if (!(i & 2)) input(unload_of(d, 0));
   SOON(!view.deck[d].loaded && atomic_load(&answers) == 2);
  } else { assert(input(unload_of(d, view.deck[d].timeline.load_revision))); SOON(!view.deck[d].loaded); }
  wait_stick_fds(d ? 2 : 1, 0, 0);
 }
 wait_ram(start);
 /* A load that ends without a track does not leave the deck "loading". */
 struct xz_extra_deck_event l = event(0, XZ_EXTRA_IN_LOAD, 1); l.load.source = 1; l.load.track_id = 1; l.load.media_generation = 99;
 assert(input(l)); SOON(view.deck[0].loaded);
 l.load.track_id = 9; uint32_t said = view.notice_seq; assert(input(l)); SOON(view.notice_seq != said);
 SOON(view.deck[0].unload == XZ_EXTRA_UNLOAD_READY && view.deck[0].track_id == 1);
 assert(input(unload_of(0, 0))); SOON(!view.deck[0].loaded);
 /* Nor does one whose stick is ejected while the track is still looked up; the old track is on the other stick. */
 l.load.source = 2; l.load.track_id = 3; l.load.media_generation = 7; assert(input(l)); SOON(view.deck[0].loaded);
 atomic_store(&gate, 1); l.load.source = 1; l.load.track_id = 1; l.load.media_generation = 99; assert(input(l));
 SOON(atomic_load(&waiting) && view.deck[0].unload == XZ_EXTRA_UNLOAD_LOADING);
 atomic_store(&answers, 0); assert(xz_xp_release_stick(p, 1, stick[0], 900) == 2);
 /* The answers may wait for the loader. A press behind the eject in DECK 3's queue shows that its worker has seen the
    eject before the load goes on. */
 said = view.notice_seq; assert(input(unload_of(0, 0)));
 SOON(view.notice_seq != said && !strcmp(view.notice, xz_extra_unload_text(0, XZ_EXTRA_UNLOAD_LOADING)));
 atomic_store(&gate, 0); SOON(atomic_load(&answers) == 2 && view.deck[0].unload == XZ_EXTRA_UNLOAD_READY && view.deck[0].track_id == 3);
 assert(input(unload_of(0, 0))); SOON(!view.deck[0].loaded);
 close_decks(); assert(held() == start); threaded_clock = 0;
 puts("PASS UNLOAD beside the loader: a load under way wins, a stick that is stopped at the same moment is answered once, nothing is left");
}

int main(int argc, char **argv) {
 assert(argc >= 3); assert(!pthread_mutex_init(&f.lock, NULL)); owner_thread = pthread_self();
 make_sticks(argv[1], argv[2]);
 if (argc == 3) { refusals(); as_after_start(); emergency(); ram_and_files(); }
 threaded();
 pthread_mutex_destroy(&f.lock);
 return 0;
}
