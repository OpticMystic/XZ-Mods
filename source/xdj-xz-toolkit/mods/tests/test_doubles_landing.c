/* Instant Doubles onto DECK 3/4: is the copy heard at the master's place? The real player with the unit's USB queue in
   flight and a stick that takes time to answer. Every number is (copy - master) where both are heard, in milliseconds.
   The master is a stock deck whose position runs on the test clock, or the other software deck on the same wire.
   Build with -Wl,--wrap=xz_stem_media_read,--wrap=xz_stem_media_warm. Fake USB sink; no device access. */
#define main retained_player_main
#include "test_extra_player.c"
#undef main

/* ---- a stick: a read it has to answer costs time, in which the wire and the master play on. Linux then holds the 128 KiB
   behind it too (readahead: 8 tiles of 4096 16-bit stereo frames). ---- */
#define TILES 512
static unsigned char warm[TILES];
static int cold_cost_ms;
static __thread int on_worker;
static unsigned cold_on_worker;
static int visit(int64_t at, int64_t frames) {
 int cold = 0;
 for (int64_t t = (at < 0 ? 0 : at) / 4096; t <= (at + frames - 1) / 4096 && t < TILES; t++)
  if (!__atomic_exchange_n(&warm[t], 1, __ATOMIC_ACQ_REL)) cold = 1;
 for (int64_t t = at / 4096; cold && t < at / 4096 + 8 && t < TILES; t++) if (t >= 0) __atomic_store_n(&warm[t], 1, __ATOMIC_RELEASE);
 return cold;
}
int __real_xz_stem_media_read(struct xz_stem_media *, int64_t, uint32_t, float *);
int __wrap_xz_stem_media_read(struct xz_stem_media *m, int64_t at, uint32_t n, float *out) {
 if (visit(at, n)) {
  if (on_worker) __atomic_fetch_add(&cold_on_worker, 1, __ATOMIC_ACQ_REL);
  if (cold_cost_ms && !threaded_clock) { clock_ms += (uint32_t)cold_cost_ms; consume(0, cold_cost_ms * 44.1); consume(1, cold_cost_ms * 44.1); }
 }
 return __real_xz_stem_media_read(m, at, n, out);
}
void __real_xz_stem_media_warm(struct xz_stem_media *, uint64_t, unsigned);
void __wrap_xz_stem_media_warm(struct xz_stem_media *m, uint64_t at, unsigned tiles) {
 (void)visit((int64_t)at, tiles * 4096);
 __real_xz_stem_media_warm(m, at, tiles);
}

/* ---- the stock master ---- */
static double native_speed, native_from;
static uint32_t native_zero;
static int native_playing;
static double native_frames(uint32_t at) { return native_from + (native_playing ? (double)(uint32_t)(at - native_zero) * 44.1 * native_speed : 0); }
static int native_clock(struct xz_sync_native_snapshot *out) {
 uint32_t now = now_ms(), read = native_zero + (now - native_zero) / 33u * 33u; /* the shell reads it every 33 ms */
 double at = native_frames(read), beat = (at / 44100. - .1) * 2.;
 *out = (struct xz_sync_native_snapshot){.available = 1, .phase_available = 1, .native_deck = 0, .master_id = 0, .source_revision = 4,
  .track_identity = 123, .bpm = (float)(120. * native_speed), .nominal_bpm = 120, .speed = (float)native_speed, .playing = native_playing,
  .position_frames = (uint32_t)at, .position_ms = (uint32_t)(at / 44.1), .bar_phase = (float)fmod(beat, 4.),
  .captured_ms = read, .captured_us = (uint64_t)read * 1000u};
 return 1;
}
static int native_source(struct xz_sync_native_snapshot *clock, struct xz_sync_native_load *load) {
 *load = (struct xz_sync_native_load){.source = 2, .track_id = 1, .media_generation = 77};
 return native_clock(clock);
}
static struct xz_master_observation authority;
static int observe(struct xz_master_observation *out) { *out = authority; out->observed_ms = now_ms(); return 1; }
static int checked(int source, uint32_t id, uint64_t generation, struct xz_extra_track *out) { (void)generation; return resolve(source, id, out); }

static void begin(unsigned horizon, double speed, int quantize) {
 clock_ms = 1000; threaded_clock = 0; cold_cost_ms = 0; memset(warm, 0, sizeof warm);
 wire_horizon = horizon; pump_turn_frames = 66; position_interval = position_noise = position_blocked = 0;
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL, checked, 0, quantize};
 p = xz_xp_create(&env); assert(p);
 xz_xp_set_master_observer(p, observe); xz_xp_set_native_source(p, native_source); xz_xp_set_native_sync_clock(p, native_clock);
 authority = (struct xz_master_observation){.deck = 0, .revision = 1, .operator_epoch = 1};
 native_speed = speed; native_from = 5. * 44100; native_playing = 1; native_zero = clock_ms;
 static uint32_t route = 7000; fake_route(++route); step(); advance(50);
}
static void end(void) { xz_xp_destroy(p); p = NULL; }
static double heard(int d, double rate) {
 const xz_usb_deck_position *s = &f.position.deck[d];
 assert(s->source_valid & 2);
 return (double)s->source_after_completed + (f.wire[d] - (double)s->source_completed_wire_frame) * rate;
}
static int failed;
static double worst;
static void result(const char *what, int d, unsigned horizon, double speed, double start, double later, double by) {
 int bad = fabs(start) > by || fabs(later) > by;
 if (fabs(start) > fabs(worst)) worst = start;
 if (bad) { failed = 1; printf("  OFF  %s DECK %d wire %.1f ms speed %.2f: starts %+.2f ms, %+.2f ms half a second later\n", what, d + 3, (horizon + 66) / 44.1, speed, start, later); }
}
static void double_press(int d) { assert(input(event(d, XZ_EXTRA_IN_INSTANT_DOUBLES, 1))); step(); }

static const unsigned horizons[] = {0, 882, 1411}; /* 1411: the unit's 16 URBs of 8 packets */
/* DECK 1/2 -> DECK 3/4. sync: 0 off, 1 on without QUANTIZE (tempo only), 2 on with QUANTIZE (beat). */
static void from_stock(int cost) {
 static const double speeds[] = {.94, 1, 1.05};
 worst = 0;
 for (int d = 0; d < 2; d++) for (unsigned h = 0; h < 3; h++) for (unsigned v = 0; v < 3; v++) for (int mt = 0; mt < 2; mt++) for (int sync = 0; sync < 3; sync++) {
  begin(horizons[h], speeds[v], sync == 2);
  load(d, 4); /* another track on the deck, for the SYNC key */
  if (mt) press(d, XZ_EXTRA_IN_MASTER_TEMPO);
  if (sync) press(d, XZ_EXTRA_IN_SYNC);
  advance(70 + 10 * v); cold_cost_ms = cost;
  double_press(d); cold_cost_ms = 0;
  const struct xz_extra_deck *k = &view.deck[d];
  assert(k->playing && k->track_id == 1 && !!k->master_tempo == mt && k->sync.requested == !!sync);
  advance(60); double start = (heard(d, speeds[v]) - native_frames(clock_ms)) / 44.1;
  advance(500); double later = (heard(d, speeds[v]) - native_frames(clock_ms)) / 44.1;
  char what[80]; snprintf(what, sizeof what, "DECK 1 ->, MASTER TEMPO %s, SYNC %s,", mt ? "on" : "off", sync == 2 ? "on" : sync ? "on, QUANTIZE off" : "off");
  result(what, d, horizons[h], speeds[v], start, later, 1.);
  end();
 }
 printf("  DECK 1/2 -> DECK 3/4, stick read %d ms: worst start %+.2f ms from the master\n", cost, worst);
}
/* DECK 3 <-> DECK 4, the source also in a loop or in reverse. */
static void from_software(void) {
 worst = 0;
 for (int d = 0; d < 2; d++) for (unsigned h = 0; h < 3; h++) for (int fast = 0; fast < 2; fast++) for (int mt = 0; mt < 2; mt++) for (int kind = 0; kind < 3; kind++) {
  begin(horizons[h], 1, 0); authority.deck = XZ_MASTER_NONE; int s = 1 - d;
  load(s, 1); seek(s, 6000);
  if (fast) { struct xz_extra_deck_event e = event(s, XZ_EXTRA_IN_TEMPO, 0); e.tempo_position = XZ_EXTRA_TEMPO_SPAN / 2; assert(input(e)); step(); }
  double rate = 1. + view.deck[s].tempo_x100 / 1e4; assert(fast == (view.deck[s].tempo_x100 != 0));
  if (mt) press(d, XZ_EXTRA_IN_MASTER_TEMPO);
  press(s, XZ_EXTRA_IN_PLAY); advance(300);
  double length = 0;
  if (kind == 1) { struct xz_extra_deck_event e = event(s, XZ_EXTRA_IN_BEAT_LOOP, 1); e.hot_cue = 0; assert(input(e)); step(); assert(debug(s).loop_active); length = (double)(debug(s).loop_out - debug(s).loop_in); }
  if (kind == 2) { hold(s, XZ_EXTRA_IN_REVERSE, 1); rate = -rate; }
  advance(130 + 40 * h); double_press(d);
  assert(view.deck[d].playing && debug(d).loop_active == (kind == 1));
  double off[2];
  for (int i = 0; i < 2; i++) {
   advance(i ? 500 : 60); double by = heard(d, rate) - heard(s, rate);
   if (length > 0) by = remainder(by, length);
   off[i] = by / 44.1;
  }
  result(kind == 1 ? "other software deck in a loop," : kind == 2 ? "other software deck in reverse," : "other software deck,", d, horizons[h], rate, off[0], off[1], 1.);
  end();
 }
 printf("  DECK 3 <-> DECK 4: worst start %+.2f ms from the source\n", worst);
}
static void paused(void) {
 for (int d = 0; d < 2; d++) { begin(1411, 1.05, 0); native_playing = 0; double_press(d); advance(60);
  assert(!view.deck[d].playing && view.deck[d].track_id == 1 && debug(d).position == 5 * 44100); end(); }
 puts("PASS a paused master: the copy waits at its exact place, no lead added");
}
/* The production threads: the loader reads the copy's place, so the real-time worker never waits for the stick. */
static void entered(int deck) { (void)deck; on_worker = 1; }
static void prepared_ahead(void) {
 clock_ms = 1000; begin(1411, 1, 0); xz_xp_destroy(p);
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL, checked, 0, 0};
 env.worker_enter = entered; p = xz_xp_create(&env); assert(p);
 xz_xp_set_master_observer(p, observe); xz_xp_set_native_source(p, native_source); xz_xp_set_native_sync_clock(p, native_clock);
 threaded_clock = 1; native_zero = now_ms(); native_from = 5. * 44100; memset(warm, 0, sizeof warm); cold_on_worker = 0;
 __atomic_store_n(&stop_usb, 0, __ATOMIC_RELEASE); assert(!xz_xp_start(p));
 pthread_t wire; assert(!pthread_create(&wire, NULL, usb, NULL));
 assert(input(event(1, XZ_EXTRA_IN_INSTANT_DOUBLES, 1)));
 int playing = 0;
 for (int i = 0; i < 5000 && !playing; i++) { struct timespec t = {0, 1000000}; nanosleep(&t, NULL); xz_xp_read(p, &view); playing = view.deck[1].playing; }
 assert(playing);
 unsigned cold = __atomic_load_n(&cold_on_worker, __ATOMIC_ACQUIRE);
 __atomic_store_n(&stop_usb, 1, __ATOMIC_RELEASE); assert(!pthread_join(wire, NULL)); xz_xp_stop(p); threaded_clock = 0; end();
 printf("  production threads: %u stick reads left to the real-time worker at the start of the copy\n", cold);
 if (cold) failed = 1;
}
int main(int argc, char **argv) {
 setvbuf(stdout, NULL, _IOLBF, 0); assert(argc == 2); assert(!pthread_mutex_init(&f.lock, NULL)); owner_thread = pthread_self();
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]); snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", argv[1]);
 build_analysis();
 from_stock(0); from_stock(40); from_software(); paused(); prepared_ahead();
 puts(failed ? "FAIL an Instant Double starts out of time with its master" : "PASS every Instant Double onto DECK 3/4 is heard within 1 ms of its master");
 return failed;
}
