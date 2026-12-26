/* Instant Doubles onto DECK 1/2 (manual p.65) through the real shell runtime: the keys as runtime.c / ui_runtime.c hand them
   over, the owner tick, and out the calls stock gets (the LOAD request queue, seek and play). DECK 3/4 as sync master is
   copied here; every other master stays stock's own duplicate. Fake player memory; no device access. */
#ifdef NDEBUG
#error doubles tests require assertions
#endif
#define xz_shrt_queue_push dbl_queue_push
#define xz_native_position_clock_read_timed dbl_clock_read
#include "../shell_runtime.c"
#undef xz_shrt_queue_push
#undef xz_native_position_clock_read_timed
#include "../shell/shell_internal.h"
#include "../shell/browse_fixtures.h"
#include <assert.h>

static struct { uint32_t state, id; uint8_t kind; } deck[2];
static struct xz_extra_decks source;
static int committed = -1, transport_rc, seeks[2], plays[2]; /* seeks: those made while the deck is paused */
static int32_t sought[2];
static uint32_t source_from; static double source_at, source_speed = 1;
/* A stock deck as firmware 1.26 moves it. A seek on a paused deck starts its pause sounding; one made while that sounds shows
   at a multiple of 294 samples and does not move the place PLAY starts from (AudiblePause::setPosition 0x7faec, [+0x2c]). On a
   playing deck it is exact. PLAY as the key gives it (value 1) spins up over the VINYL SPEED ADJUST time; value 2 does not.
   SYNC on takes the master's tempo; off keeps it. */
static struct { int playing, pausing, sync, syncs; double resume, shown, from, speed, ramp_ms, ramp; uint64_t at; } stock[2];
static double stock_ms(int d, uint64_t us) {
 if (!stock[d].playing) return stock[d].shown;
 double t = (double)(us - stock[d].at) / 1000., r = stock[d].ramp;
 return stock[d].from + stock[d].speed * (t < r ? t * t / (2 * r) : t - r / 2);
}
static double source_ms(uint64_t us) { return source_at + (source.deck[committed < 0 ? 0 : committed].playing ? ((double)us / 1000. - source_from) * source_speed : 0); }
static struct { int n; struct xz_shrt_command c[16]; } sent;
/* What the shell asks stock for is recorded, and never reaches run_command's calls into the player. */
int dbl_queue_push(struct xz_shrt_queue *q, const struct xz_shrt_command *c) { (void)q; assert(sent.n < 16); sent.c[sent.n++] = *c; return 1; }
int xz_read_memory(uint32_t address, void *out, size_t n) {
 for (int d = 0; d < 2; d++) {
  uint32_t at = TOTAL_WK + 0x1610u + (uint32_t)d * 0x60u;
  if (address < at || address + n > at + 16) continue;
  unsigned char r[16] = {0};
  memcpy(r, &deck[d].state, 4); r[9] = deck[d].kind; memcpy(r + 12, &deck[d].id, 4);
  memcpy(out, r + (address - at), n); return 0;
 }
 return -1;
}
int xz_sync_link_runtime_master_committed(int i) { return i == committed; }
int xz_extra_decks_snapshot(struct xz_extra_decks *out) {
 /* Published a little ago, like the real player: stamped, with its rate. */
 uint32_t at = dbl_now() - 7;
 for (int i = 0; i < 2; i++) {
  struct xz_extra_deck *x = &source.deck[i]; double ms = source_at + (x->playing ? (double)(int32_t)(at - source_from) * source_speed : 0);
  x->elapsed_ms = (int32_t)ms; x->tempo_x100 = (int32_t)lround((source_speed - 1) * 1e4);
  x->timeline.flags = XZ_EXTRA_TIMELINE_ANCHOR | XZ_EXTRA_TIMELINE_RATE | XZ_EXTRA_TIMELINE_MOTION; x->timeline.moving = x->playing;
  x->timeline.source_rate = 44100; x->timeline.source_frame = (uint64_t)llround(ms * 44.1); x->timeline.at_ms = at; x->timeline.rate_ppm = (int32_t)lround(source_speed * 1e6);
 }
 *out = source; return 1;
}
int xz_runtime_bench_transport(int d, int operation, int32_t value) {
 if (transport_rc) return transport_rc;
 uint64_t us = mono_us();
 if (operation == 3) {
  if (stock[d].playing) { stock[d].from = value; stock[d].at = us; stock[d].ramp = 0; }
  else if (stock[d].pausing) { seeks[d]++; sought[d] = value; stock[d].shown = floor(value * 44.1 / 294) * 294 / 44.1; }
  else { seeks[d]++; sought[d] = value; stock[d].pausing = 1; stock[d].shown = stock[d].resume = value; }
 } else {
  assert(operation == 1 && (value == 1 || value == 2)); plays[d]++;
  stock[d].playing = 1; stock[d].from = stock[d].resume; stock[d].at = us; stock[d].ramp = value == 1 ? stock[d].ramp_ms : 0;
 }
 return 0;
}
int xz_runtime_deck_sync(int d, int on) {
 int was = stock[d].sync;
 if (on < 0 || on == was) return was;
 double now = stock_ms(d, mono_us()); stock[d].syncs++; stock[d].sync = on;
 if (on) { stock[d].speed = source_speed; stock[d].from = now; stock[d].at = mono_us(); stock[d].ramp = 0; }
 return was;
}
/* Where the stock deck stands: at the last seek, or where AUTO CUE put it back to. */
static int recued;
int dbl_clock_read(xz_arcade_memory_read read, void *ctx, unsigned d, struct xz_arcade_track_clock *out, xz_arcade_observation_clock stamp, void *stamp_ctx) {
 (void)read; (void)ctx; (void)stamp; (void)stamp_ctx; memset(out, 0, sizeof *out);
 out->position_ms = recued && seeks[d] < 2 ? 0 : (uint32_t)stock_ms((int)d, mono_us()); out->speed = (float)stock[d].speed; return 1;
}
int xz_extra_deck_input(const struct xz_extra_deck_event *e) { (void)e; return 1; }
int xz_extra_order_matches(const struct xz_extra_order *o, int s, uint64_t g, uint32_t r, uint32_t id) { (void)o; (void)s; (void)g; (void)r; (void)id; return 0; }
int xz_native_four_mixer_order(void) { return 0; }
unsigned xz_native_browse_mode(void) { return 0; }
void xz_native_skin_request_repaint(void) {}
uint32_t xz_extra_decks_epoch(void) { return 1; }
void xz_extra_order_release(struct xz_extra_order *order) { (void)order; }
void xz_log(const char *message) { (void)message; }

static struct bx_library library; static struct fx_track fixture_track; static struct xz_shell_browse_model browse_fixture;
/* DECK 3 plays track 42 of USB 2. */
static void begin(int master) {
 memset(&model, 0, sizeof model); memset(&queue, 0, sizeof queue); memset(&sent, 0, sizeof sent); memset(&dbl, 0, sizeof dbl);
 memset(&handoff, 0, sizeof handoff); memset(&contacts, 0, sizeof contacts); memset(&load_taps, 0, sizeof load_taps); memset(&dup_wait, 0, sizeof dup_wait);
 memset(seeks, 0, sizeof seeks); memset(plays, 0, sizeof plays); memset(sought, 0, sizeof sought); notice_text[0] = 0; transport_rc = 0;
 __atomic_store_n(&enabled, 1, __ATOMIC_RELEASE); __atomic_store_n(&interface_modern, 1, __ATOMIC_RELEASE);
 refreshed = 1; load_enabled = 1; guards = 1u << G_LOAD; recued = 0;
 fx_model_full(&model, &fixture_track); bx_tracks(&browse_fixture, &library, XZ_SHELL_BROWSE); model.browse = &browse_fixture;
 model.deck_count = 4; model.clock_ms = 1000; model.capabilities |= XZ_SHELL_CAP_BROWSE | XZ_SHELL_CAP_LOAD;
 for (int d = 0; d < 4; d++) { model.deck[d].caps_off = 0; model.deck[d].playing = 0; }
 for (int s = 0; s < 2; s++) { usb[s].generation = 5 + (uint32_t)s; media_published[s] = 5 + (uint32_t)s; }
 xz_shell_init(&shell); xz_shell_browse_reset();
 for (int d = 0; d < 2; d++) { deck[d].state = 18; deck[d].id = 7 + (uint32_t)d; deck[d].kind = 2; }
 memset(&source, 0, sizeof source); source.route_up = 1;
 for (int i = 0; i < 2; i++) {
  struct xz_extra_deck *x = &source.deck[i];
  x->loaded = x->playing = 1; x->source = 2; x->track_id = 42 + (uint32_t)i; x->total_ms = 300000; x->tempo_x100 = 0;
  x->timeline.load_revision = 3; x->timeline.media_generation = 6;
 }
 committed = master; source_from = dbl_now(); source_at = 60000; source_speed = 1;
 memset(stock, 0, sizeof stock); memset(dbl_sync, 0, sizeof dbl_sync); for (int d = 0; d < 2; d++) stock[d].speed = 1;
}
static void tick(void) { doubles_step(); usleep(2000); }
static int loads_of(int d, uint32_t id) { int n = 0; for (int i = 0; i < sent.n; i++) n += sent.c[i].kind == XZ_SHRT_CMD_LOAD && sent.c[i].deck == d && sent.c[i].track_id == id; return n; }
static int duplicates(void) { int n = 0; for (int i = 0; i < sent.n; i++) n += sent.c[i].kind == XZ_SHRT_CMD_DUPLICATE; return n; }
/* Stock takes the LOAD: loading, then the track is on the deck. */
static void land(int d) {
 assert(sent.n); struct xz_shrt_command c = sent.c[sent.n - 1];
 deck[d].state = 7; for (int i = 0; i < 5; i++) tick();
 assert(!seeks[d] && !plays[d]);
 deck[d].id = c.track_id; deck[d].kind = c.device_kind; deck[d].state = 18; tick();
}
static void run(unsigned ms) { uint32_t at = dbl_now(); while (dbl_now() - at < ms) tick(); }

static void sync_held(void) {
 for (int soft = 0; soft < 2; soft++) for (int d = 0; d < 2; d++) {
  begin(soft); assert(xz_shell_runtime_double(d) == 1); /* stock must not see the hold */
  tick(); assert(sent.n == 1 && loads_of(d, 42 + (uint32_t)soft) == 1);
  assert(sent.c[0].device_kind == 3 && sent.c[0].media_generation == 6);
  land(d);
  /* Set up ahead of the source, then started when the source is there. */
  assert(seeks[d] == 1 && !plays[d]); int32_t target = sought[d]; run(DBL_LEAD_MS + 60);
  assert(plays[d] == 1 && seeks[d] == 1 && dbl[d].stage == DBL_OFF);
  assert(abs(target - 60000) < 1500);
  run(50); assert(plays[d] == 1 && !seeks[1 - d] && !plays[1 - d]);
 }
 puts("PASS SYNC held 1 s on DECK 1/2 copies the DECK 3/4 master at its position");
}
/* How far the copy is from the master once it plays, and half a second later, with the owner tick as far apart as the
   stock interface leaves it. */
static void landing(void) {
 static const double speeds[] = {.94, 1, 1.05};
 static const unsigned gaps_us[] = {33000, 21000, 40000, 9000};
 double worst[2] = {0, 0}; int failed = 0;
 for (int v = 0; v < 3; v++) for (int sync = 0; sync < 2; sync++) for (int spin = 0; spin < 2; spin++) for (int d = 0; d < 2; d++) {
  begin(d); source_speed = speeds[v]; source.deck[d].master_tempo = d; stock[d].sync = sync; stock[d].speed = sync ? speeds[v] : 1; stock[d].ramp_ms = spin ? 800 : 0;
  assert(xz_shell_runtime_double(d) == 1); tick(); land(d);
  unsigned g = 0; for (uint32_t at = dbl_now(); !plays[d] && dbl_now() - at < 1500;) { doubles_step(); if (!plays[d]) usleep(gaps_us[g++ % 4]); }
  assert(plays[d] == 1);
  double off[2];
  for (int i = 0; i < 2; i++) {
   for (uint32_t at = dbl_now(); dbl_now() - at < (i ? 500u : 20u);) { usleep(5000); doubles_step(); }
   uint64_t us = mono_us(); off[i] = stock_ms(d, us) - source_ms(us);
   if (fabs(off[i]) > fabs(worst[i])) worst[i] = off[i];
  }
  if (fabs(off[0]) > 2 || fabs(off[1]) > 2) {
   failed = 1; printf("  OFF  DECK %d -> DECK %d speed %.2f SYNC %s VINYL SPEED %s: starts %+.2f ms, %+.2f ms half a second later\n",
    d + 3, d + 1, speeds[v], sync ? "on" : "off", spin ? "0.8 s" : "0", off[0], off[1]);
  }
  /* SYNC is as the DJ left it, and was only touched where the copy needed the tempo. */
  if (stock[d].sync != sync || stock[d].syncs != (!sync && speeds[v] != 1 ? 2 : 0)) { failed = 1; printf("  SYNC left %d after %d changes\n", stock[d].sync, stock[d].syncs); }
 }
 printf("  DECK 3/4 -> DECK 1/2: worst start %+.2f ms from the master, %+.2f ms half a second later\n", worst[0], worst[1]);
 assert(!failed);
 puts("PASS every Instant Double onto DECK 1/2 starts within 2 ms of its master and keeps its tempo, SYNC on or off");
}
static void sync_lent(void) {
 /* The copy that never starts (the DJ loads another track): SYNC still goes back. */
 begin(0); source_speed = 1.05; assert(xz_shell_runtime_double(0)); tick(); land(0); assert(stock[0].sync == 1 && dbl_sync[0].held);
 dbl[0].stage = DBL_OFF; stock[0].speed = 1; run(500); assert(stock[0].sync == 1); run(600); assert(stock[0].sync == 0 && !dbl_sync[0].held);
 /* PLAY is taken, the seek behind it is refused once: it is made again to the place of then, and PLAY is not. */
 begin(0); assert(xz_shell_runtime_double(0)); tick(); land(0); dbl[0].started = 1; plays[0]++; stock[0].playing = 1; stock[0].from = stock[0].resume; stock[0].at = mono_us();
 run(DBL_LEAD_MS + 40); uint64_t us = mono_us(); assert(plays[0] == 1 && !dbl[0].stage && fabs(stock_ms(0, us) - source_ms(us)) <= 2);
 /* A master with no fresh position is not guessed at. */
 struct xz_extra_deck x = source.deck[0]; double at; x.timeline.at_ms = dbl_now() - 400; assert(!double_source_ms(&x, dbl_now(), 0, &at));
 puts("PASS SYNC goes back when the copy is dropped, a refused seek is made again, a stale master is not guessed at");
}
static void states(void) {
 begin(0); source.deck[0].playing = 0; assert(xz_shell_runtime_double(0)); tick(); land(0); run(DBL_LEAD_MS + 60);
 assert(seeks[0] == 1 && sought[0] == 60000 && !plays[0] && !dbl[0].stage); /* a paused master: waits at the same place */
 begin(0); deck[0].id = 42; deck[0].kind = 3; assert(xz_shell_runtime_double(0)); tick(); run(30);
 assert(loads_of(0, 42) == 1 && !seeks[0]); land(0); run(DBL_LEAD_MS + 60); assert(plays[0] == 1); /* the same track again */
 begin(0); assert(xz_shell_runtime_double(0)); tick(); land(0); source_at += 20000; run(DBL_LEAD_MS + 60); /* the master jumped */
 assert(seeks[0] == 2 && !plays[0]); run(DBL_LEAD_MS + 60); assert(plays[0] == 1);
 begin(0); recued = 1; assert(xz_shell_runtime_double(0)); tick(); land(0); run(DBL_LEAD_MS + 60); /* AUTO CUE after our seek */
 assert(seeks[0] == 2 && !plays[0]); run(DBL_LEAD_MS + 60); assert(plays[0] == 1);
 begin(0); assert(xz_shell_runtime_double(0)); tick(); land(0); transport_rc = -4; run(DBL_LEAD_MS + 60); assert(!plays[0]);
 transport_rc = 0; run(DBL_LEAD_MS * 2 + 60); assert(plays[0] == 1); /* a key held on the deck delays it */
 begin(0); assert(xz_shell_runtime_double(0)); tick(); source.deck[0].timeline.load_revision++; land(0);
 assert(!dbl[0].stage && !seeks[0] && !strcmp(notice_text, "DOUBLES SOURCE CHANGED"));
 begin(0); source.deck[0].loaded = 0; assert(xz_shell_runtime_double(0)); tick();
 assert(!sent.n && !dbl[0].stage && !strcmp(notice_text, "DOUBLES: MASTER TRACK NOT READY"));
 begin(0); usb[1].generation = 9; assert(xz_shell_runtime_double(0)); tick(); assert(!sent.n && !dbl[0].stage); /* its USB was replaced */
 begin(0); source.deck[0].loop.active = 1; source.deck[0].loop.in_ms = 60000; source.deck[0].loop.out_ms = 60200; source.deck[0].playing = 1;
 double folded; assert(double_source_ms(&(struct xz_extra_deck){.playing = 1, .elapsed_ms = 60100, .loop = {.active = 1, .in_ms = 60000, .out_ms = 60200},
  .timeline = {.flags = XZ_EXTRA_TIMELINE_ANCHOR | XZ_EXTRA_TIMELINE_RATE | XZ_EXTRA_TIMELINE_MOTION, .moving = 1, .source_rate = 44100, .source_frame = 60100 * 441 / 10,
   .rate_ppm = 1000000, .at_ms = 1000000}}, 1000000, 300, &folded) && fabs(folded - 60000) < .1);
 puts("PASS paused master, same track again, master jump, AUTO CUE after the seek, held key, changed or missing source, replaced USB, looping master");
}
static void stock_masters(void) {
 begin(-1); assert(!xz_shell_runtime_double(0) && !xz_shell_runtime_double(1)); tick(); assert(!sent.n && !dbl[0].stage && !dbl[1].stage);
 begin(0); assert(!xz_shell_runtime_double(2) && !xz_shell_runtime_double(-1));
 puts("PASS a DECK 1/2 master, a LINK master or none stays stock's own Instant Doubles");
}
/* The owner tick's part, 600 ms after the second press. */
static void owner_until_taken(int d) {
 uint32_t at = now_ms();
 dup_wait_locked(at); assert(dup_wait[d].armed); /* the first press's own load may still be starting */
 deck[d].state = 7; dup_wait_locked(at + 700); assert(dup_wait[d].armed && !sent.n); /* and stock refuses a loading deck */
 deck[d].state = 18; dup_wait_locked(at + 800); assert(!dup_wait[d].armed);
}
static void load_twice(void) {
 /* The second press as operation 1 (stock's key input) and as a second operation 0. */
 for (int soft = -1; soft < 1; soft++) for (int d = 0; d < 2; d++) for (unsigned op = 0; op < 2; op++) {
  begin(soft); const unsigned channel = (unsigned)d + 1;
  assert(owns_now(1, XZ_THEME_FLAGSHIP));
  xz_shell_runtime_key(1, XZ_THEME_FLAGSHIP, 0x430f, channel, 0); xz_shell_runtime_key(1, XZ_THEME_FLAGSHIP, 0x430f, channel, 2);
  assert(xz_shell_runtime_key(1, XZ_THEME_FLAGSHIP, 0x430f, channel, op) == 1);
  assert(xz_shell_runtime_key(1, XZ_THEME_FLAGSHIP, 0x430f, channel, 2) == 1);
  assert(dup_wait[d].armed && !dup_wait[1 - d].armed); memset(&sent, 0, sizeof sent); owner_until_taken(d);
  if (soft < 0) { assert(duplicates() == 1 && !dbl[d].stage); continue; }
  assert(!duplicates() && dbl[d].stage); tick(); assert(loads_of(d, 42) == 1);
  land(d); run(DBL_LEAD_MS + 60); assert(plays[d] == 1);
 }
 puts("PASS LOAD twice in MODERN on DECK 1/2: the DECK 3/4 master is copied, a stock master stays stock's duplicate");
}
/* What DECK 3/4 copies from: the qualified native master clock with its track, only while the two belong together. */
static void native_source(void) {
 struct xz_sync_native_snapshot clock; struct xz_sync_native_load load;
 begin(-1);
 native_sync_cache = (struct xz_sync_native_snapshot){.available = 1, .native_deck = 1, .source_revision = 9, .playing = 1, .position_frames = 44100};
 memset(&native_sync_fast, 0, sizeof native_sync_fast); native_sync_fast.valid = 1; native_sync_fast.native_deck = 1; native_sync_fast.source_revision = 9;
 native_sync_fast.load = (struct loaded){1, 18, 42, 3}; native_sync_fast.media_generation = 6;
 assert(xz_extra_native_sync_source(&clock, &load) && clock.position_frames == 44100 && load.source == 2 && load.track_id == 42 && load.media_generation == 6);
 native_sync_fast.source_revision = 8; assert(!xz_extra_native_sync_source(&clock, &load)); native_sync_fast.source_revision = 9; /* a new load */
 native_sync_fast.load.device_kind = 4; assert(!xz_extra_native_sync_source(&clock, &load)); native_sync_fast.load.device_kind = 3; /* not a USB stick */
 native_sync_load_locked(1); assert(!xz_extra_native_sync_source(&clock, &load)); /* a LOAD on its way */
 puts("PASS the DECK 1/2 master's track for DECK 3/4: one qualified load from USB 1/2 only");
}
int main(void) {
 setvbuf(stdout, NULL, _IOLBF, 0); bx_build(&library); fx_track_build(&fixture_track, 1); (void)&bx_folders;
 sync_held(); landing(); sync_lent(); states(); stock_masters(); load_twice(); native_source();
 puts("DOUBLES SHELL GREEN"); return 0;
}
