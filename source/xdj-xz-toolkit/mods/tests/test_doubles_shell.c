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
static int committed = -1, transport_rc, seeks[2], plays[2];
static int32_t sought[2];
static uint32_t started_at[2];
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
 *out = source;
 for (int i = 0; i < 2; i++) out->deck[i].timeline.at_ms = 0; /* elapsed_ms below is kept at the fake clock */
 return 1;
}
int xz_runtime_bench_transport(int d, int operation, int32_t value) {
 if (transport_rc) return transport_rc;
 if (operation == 3) { seeks[d]++; sought[d] = value; }
 else { assert(operation == 1 && value == 1); plays[d]++; started_at[d] = dbl_now(); }
 return 0;
}
/* Where the stock deck stands: at the last seek, or where AUTO CUE put it back to. */
static int recued;
int dbl_clock_read(xz_arcade_memory_read read, void *ctx, unsigned d, struct xz_arcade_track_clock *out, xz_arcade_observation_clock stamp, void *stamp_ctx) {
 (void)read; (void)ctx; (void)stamp; (void)stamp_ctx; memset(out, 0, sizeof *out);
 out->position_ms = recued && seeks[d] < 2 ? 0 : (uint32_t)sought[d]; return 1;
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
static uint32_t source_from; static double source_at;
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
 committed = master; source_from = dbl_now(); source_at = 60000;
}
static void tick(void) {
 for (int i = 0; i < 2; i++) source.deck[i].elapsed_ms = (int32_t)(source_at + (source.deck[i].playing ? (double)(dbl_now() - source_from) : 0));
 doubles_step(); usleep(2000);
}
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
  double source_then = source_at + (double)(started_at[d] - source_from);
  assert(fabs(source_then - target) <= 25);
  run(50); assert(plays[d] == 1 && !seeks[1 - d] && !plays[1 - d]);
 }
 puts("PASS SYNC held 1 s on DECK 1/2 copies the DECK 3/4 master at its position");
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
 assert(double_source_ms(&(struct xz_extra_deck){.playing = 1, .elapsed_ms = 60100, .loop = {.active = 1, .in_ms = 60000, .out_ms = 60200}}, 1000000, 300) == 60000);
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
 bx_build(&library); fx_track_build(&fixture_track, 1); (void)&bx_folders;
 sync_held(); states(); stock_masters(); load_twice(); native_source();
 puts("DOUBLES SHELL GREEN"); return 0;
}
