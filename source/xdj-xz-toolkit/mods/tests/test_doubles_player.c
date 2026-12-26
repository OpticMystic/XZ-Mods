/* Instant Doubles onto DECK 3/4 (manual p.65) through the real player: from DECK 1/2 when a stock deck is the sync master,
   from the other software deck otherwise. Fake USB sink and fake native cache; no device access. */
#define main retained_player_main
#include "test_extra_player.c"
#undef main

static struct xz_sync_native_snapshot source_clock;
static struct xz_sync_native_load source_load;
static int source_ok = 1, source_follow_clock;
static unsigned source_reads;
static pthread_mutex_t source_lock = PTHREAD_MUTEX_INITIALIZER;
static int native_source(struct xz_sync_native_snapshot *clock, struct xz_sync_native_load *load) {
 pthread_mutex_lock(&source_lock);
 *clock = source_clock; *load = source_load; source_reads++;
 int ok = source_ok;
 pthread_mutex_unlock(&source_lock);
 if (source_follow_clock) {
  uint32_t now = now_ms();
  clock->position_frames += (uint32_t)((now - clock->captured_ms) * 44.1 * clock->speed);
  clock->captured_ms = now;
 }
 return ok;
}
static struct xz_master_observation authority;
static int observe(struct xz_master_observation *out) { *out = authority; out->observed_ms = now_ms(); return 1; }
static int checked(int source, uint32_t id, uint64_t generation, struct xz_extra_track *out) {
 return generation == 77 ? resolve(source, id, out) : -1;
}
/* A stock deck is the master, playing track 2 of USB 2 at 500 ms and +5 %. */
static void begin(int observer, int native_deck) {
 wire_horizon = 0; position_interval = position_noise = position_blocked = 0; threaded_clock = 0; source_follow_clock = 0;
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL, checked, 0, 0};
 p = xz_xp_create(&env); assert(p);
 if (observer) xz_xp_set_master_observer(p, observe);
 xz_xp_set_native_source(p, native_source);
 source_ok = 1;
 source_clock = (struct xz_sync_native_snapshot){.available = 1, .native_deck = native_deck, .source_revision = 4, .bpm = 126, .nominal_bpm = 120,
  .speed = 1.05f, .playing = 1, .position_frames = 22050, .position_ms = 500, .captured_ms = clock_ms};
 source_load = (struct xz_sync_native_load){.source = 2, .track_id = 2, .media_generation = 77};
 authority = (struct xz_master_observation){.deck = native_deck, .revision = 1, .operator_epoch = 1};
 static uint32_t route = 7000; fake_route(++route); step();
}
static void end(void) { xz_xp_destroy(p); p = NULL; }
static int near_ms(double a, double b, double by) { return fabs(a - b) <= by; }
static void doubles(int d) { assert(input(event(d, XZ_EXTRA_IN_INSTANT_DOUBLES, 1))); step(); }

static void from_native(void) {
 for (int observer = 0; observer < 2; observer++) for (int native = 0; native < 2; native++) for (int d = 0; d < 2; d++) {
  /* Both software decks hold another track: before, the other software deck was copied. */
  begin(observer, native); load(0, 1); load(1, 1); seek(1 - d, 200);
  source_clock.captured_ms = clock_ms - 20; /* read 20 ms ago: 21 ms further by now */
  doubles(d);
  const struct xz_extra_deck *k = &view.deck[d];
  assert(k->loaded && k->source == 2 && k->track_id == 2 && !strcmp(k->title, "Track B"));
  assert(k->playing && near_ms(k->elapsed_ms, 521, 12));
  assert(k->tempo_x100 == 500 && k->tempo_range == 10 && !k->reverse && !k->loop.active);
  assert(view.deck[1 - d].track_id == 1 && !view.deck[1 - d].playing);
  advance(300); assert(near_ms(view.deck[d].elapsed_ms, 521 + 315, 25)); /* and keeps the master's speed */
  end();
 }
 /* The master is paused: the copy waits at the same place. A tempo outside the deck's range takes the range that holds it. */
 begin(1, 0); source_clock.playing = 0; source_clock.speed = 0.70f; doubles(1);
 assert(view.deck[1].track_id == 2 && !view.deck[1].playing && near_ms(view.deck[1].elapsed_ms, 500, 1));
 assert(view.deck[1].tempo_x100 == -3000 && view.deck[1].tempo_range == 100);
 end();
 puts("PASS DECK 3/4 copies the DECK 1/2 master: track, position, play state and tempo (with and without the master bridge)");
}
static void refusals(void) {
 begin(1, 1); load(0, 1); source_ok = 0; doubles(0); /* the master is changing its track, or plays none from a USB */
 assert(view.deck[0].track_id == 1 && !strcmp(view.notice, "DOUBLES: MASTER TRACK NOT READY")); end();
 begin(1, 1); load(0, 1); source_load.media_generation = 76; doubles(0); /* its USB is gone */
 assert(!view.deck[0].playing && view.deck[0].track_id != 2); end();
 puts("PASS a DECK 1/2 master without a readable track is refused in words, never replaced by another deck");
}
static void from_software(void) {
 /* DECK 4 is the master, or no deck is: DECK 3 copies DECK 4, loop included, as before. */
 for (int master = 0; master < 2; master++) {
  begin(1, 0); authority.deck = XZ_MASTER_NONE; source_ok = 0;
  load(1, 1); seek(1, 400); press(1, XZ_EXTRA_IN_PLAY); advance(50);
  if (master) authority = (struct xz_master_observation){.deck = 3, .revision = 2, .operator_epoch = 1, .request_epoch = 1, .lease_generation = 1,
   .route_epoch = view.deck[1].timeline.route_epoch, .load_revision = view.deck[1].timeline.load_revision,
   .transport_generation = view.deck[1].timeline.transport_generation};
  int32_t at = view.deck[1].elapsed_ms; doubles(0);
  assert(view.deck[0].track_id == 1 && view.deck[0].playing && near_ms(view.deck[0].elapsed_ms, at, 15));
  end();
 }
 begin(1, 0); authority.deck = XZ_MASTER_NONE; doubles(0);
 assert(!view.deck[0].loaded && !strcmp(view.notice, "LOAD OTHER SOFTWARE DECK FIRST")); end();
 puts("PASS DECK 3/4 copies the other software deck when no stock deck is the master");
}
static void wait_until(int d, uint32_t id) {
 for (int i = 0; i < 3000; i++) {
  xz_xp_read(p, &view);
  if (view.deck[d].track_id == id && view.deck[d].loaded) return;
  struct timespec t = {0, 1000000}; nanosleep(&t, NULL);
 }
 assert(!"the copy never loaded");
}
static void with_loader(void) {
 /* The production workers: the load runs on the loader thread, so the place is taken when it lands, not at the press. */
 begin(1, 0); threaded_clock = 1; source_follow_clock = 1;
 source_clock.position_frames = 4410; source_clock.speed = 1.f; source_clock.captured_ms = now_ms();
 __atomic_store_n(&stop_usb, 0, __ATOMIC_RELEASE); assert(!xz_xp_start(p));
 pthread_t wire; assert(!pthread_create(&wire, NULL, usb, NULL));
 assert(input(event(1, XZ_EXTRA_IN_INSTANT_DOUBLES, 1))); wait_until(1, 2);
 int playing = 0;
 for (int i = 0; i < 500 && !playing; i++) { struct timespec t = {0, 1000000}; nanosleep(&t, NULL); xz_xp_read(p, &view); playing = view.deck[1].playing; }
 assert(playing);
 /* The master moves to another track while the copy loads: the deck keeps the track, cued, and says so. */
 pthread_mutex_lock(&source_lock); source_load.track_id = 1; pthread_mutex_unlock(&source_lock);
 assert(input(event(0, XZ_EXTRA_IN_INSTANT_DOUBLES, 1))); wait_until(0, 1);
 __atomic_store_n(&stop_usb, 1, __ATOMIC_RELEASE); assert(!pthread_join(wire, NULL)); xz_xp_stop(p); threaded_clock = 0; end();
 puts("PASS the copy through the production loader and workers");
}
int main(int argc, char **argv) {
 assert(argc == 2); assert(!pthread_mutex_init(&f.lock, NULL));
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]); snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", argv[1]);
 build_analysis();
 from_native(); refusals(); from_software(); with_loader();
 printf("DOUBLES PLAYER GREEN native_reads=%u\n", source_reads);
 return 0;
}
