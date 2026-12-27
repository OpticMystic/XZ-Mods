/* TRACK SEARCH on DECK 1/2 after a MODERN load (manual pp.40-41, STOCK-PARITY D5/D6) through the real shell runtime: a MODERN
   LOAD from a list, the keys and the jog as ui_runtime.c hands them over, the owner tick, and stock as firmware 1.26 answers:
   its key machine (PnlCom_RcvTrackSearch 0xc7908), its reload of the current track, and its load by id with the refusal
   "no LOAD during a track operation" (Total_Main_CheckLoadExec 0xbdfa0). Simulated clock; no device access. */
#ifdef NDEBUG
#error track search tests require assertions
#endif
#define _GNU_SOURCE
#include <stdint.h>
#include <sys/time.h>
static uint32_t clock_ms; /* atomic */
static int sim_gettimeofday(struct timeval *t, void *zone);
#define gettimeofday sim_gettimeofday
#define xz_shrt_queue_push ts_queue_push
#ifndef SHELL_RUNTIME
#define SHELL_RUNTIME "../shell_runtime.c"
#endif
#include SHELL_RUNTIME
#undef xz_shrt_queue_push
#undef gettimeofday
#include "../shell/shell_internal.h"
#include "../shell/browse_fixtures.h"
#include "../classic_load.h"
#include <assert.h>

static int sim_gettimeofday(struct timeval *t, void *zone) {
 (void)zone; uint32_t ms = __atomic_load_n(&clock_ms, __ATOMIC_ACQUIRE); t->tv_sec = ms / 1000; t->tv_usec = (ms % 1000) * 1000; return 0;
}
/* ---- the list ---- */
struct xz_extra_order { int source; uint64_t generation; uint32_t count; uint32_t id[]; };
static const uint32_t row_id[8] = {101, 102, 103, 0, 105, 106, 107, 108};
static struct xz_extra_order *list;
void xz_extra_order_retain(struct xz_extra_order *o) { (void)o; }
void xz_extra_order_release(struct xz_extra_order *o) { (void)o; }
uint32_t xz_extra_order_count(const struct xz_extra_order *o) { return o ? o->count : 0; }
uint32_t xz_extra_order_id(const struct xz_extra_order *o, uint32_t row) { return o && row < o->count ? o->id[row] : 0; }
uint64_t xz_extra_order_generation(const struct xz_extra_order *o) { return o ? o->generation : 0; }
int xz_extra_order_matches(const struct xz_extra_order *o, int source, uint64_t generation, uint32_t row, uint32_t id) {
 return o && o->source == source && o->generation == generation && row < o->count && o->id[row] && o->id[row] == id;
}
/* ---- stock ---- */
#define PANEL 0x2249590u
#define TASK 0x2229ac8u
static struct stock {
 uint32_t state, id; uint8_t kind; int playing; /* the deck: 7 loading, 18 loaded */
 uint32_t loading, land_at; int resume;
 uint32_t back, was, panel, sent_at, task; int repeats; /* the key, its machine, the current track's reload */
 uint32_t post, post_at; uint8_t post_kind;             /* a load by id in the mailbox */
 int restarts, refused, taken, plays, keys, jogs, touches;
} stock[2];
static uint32_t begin_ms = 5, load_ms = 200; static int load_lock, other_firmware, auto_cue, stock_refuse_all;
static struct xz_cl_ts_ticket ts_ticket[2];
int xz_read_memory(uint32_t a, void *out, size_t n) {
 for (int d = 0; d < 2; d++) {
  uint32_t at = TOTAL_WK + 0x1610u + (uint32_t)d * 0x60u;
  if (a >= at && a + n <= at + 16) {
   unsigned char r[16] = {0}; memcpy(r, &stock[d].state, 4); r[9] = stock[d].kind; memcpy(r + 12, &stock[d].id, 4); memcpy(out, r + (a - at), n); return 0;
  }
  if (n != 4) continue;
  if (a == PANEL + (uint32_t)d * 84u + 8u) { memcpy(out, &stock[d].back, 4); return 0; }
  if (a == PANEL + (uint32_t)d * 84u + 32u) { memcpy(out, &stock[d].panel, 4); return 0; }
  if (a == TASK + (uint32_t)d * 32u) { memcpy(out, &stock[d].task, 4); return 0; }
 }
 uint32_t v = a == 0xc7e44u ? PANEL : a == 0xa9518u ? TASK : 0;
 if (n == 4 && v) { if (other_firmware) v ^= 4; memcpy(out, &v, 4); return 0; }
 return -1;
}
/* The current track again (TotalTrackSearch_TrackLoad_RevCurrent_OnTrack 0xb69d0): stock's task is at work until it is in. */
static void restart(struct stock *s, uint32_t now) {
 if (s->state == 7 || !s->id) return;
 s->restarts++; s->task = 2; s->resume = s->playing && !auto_cue; s->playing = 0; s->state = 7; s->loading = s->id; s->land_at = now + load_ms;
}
static void stock_step(uint32_t now) {
 for (int d = 0; d < 2; d++) {
  struct stock *s = &stock[d];
  if (s->state == 7 && (int32_t)(now - s->land_at) >= 0) { s->id = s->loading; s->state = 18; s->playing = s->resume; s->resume = 0; }
  if (s->task && s->state != 7 && now - s->land_at >= 60) s->task = 0; /* its task hears of the end by a message, later */
  if (now % 50 == 30) { /* the Sentinel task looks at the key now and then */
   if (!s->panel && s->back && !s->was) { s->panel = 4; s->repeats = 0; s->sent_at = now; restart(s, now); }
   else if (s->panel && !s->back) s->panel = 0;
   else if (s->panel && now - s->sent_at >= (s->repeats > 3 ? 100u : 500u)) { s->repeats++; s->sent_at = now; restart(s, now); }
   s->was = s->back;
  }
  if (s->post && (int32_t)(now - s->post_at) >= 0) {
   uint32_t id = s->post; s->post = 0;
   uint32_t id_hi = ((uint32_t)s->post_kind << 8) | 0x00010000u;
   int ts_bypass = xz_classic_load_ts_take(ts_ticket, d, 2u, id_hi, id, now);
   if (stock_refuse_all || s->back || s->panel || s->task || s->state == 7 || (load_lock && s->playing && !ts_bypass)) { s->refused++; continue; }
   s->taken++; s->playing = 0; s->state = 7; s->loading = id; s->kind = s->post_kind; s->land_at = now + load_ms; s->resume = 0;
  }
 }
}
static struct { int n; uint32_t id[32]; } sent[2];
void xz_classic_load_track_search(int deck, uint8_t device_kind, uint32_t track_id, int allow, uint32_t now) {
 if (allow) xz_classic_load_ts_arm(ts_ticket, deck, device_kind, track_id, now);
 else xz_classic_load_ts_cancel(ts_ticket, deck);
}
int ts_queue_push(struct xz_shrt_queue *q, const struct xz_shrt_command *c) {
 (void)q; assert(c->kind == XZ_SHRT_CMD_LOAD && (unsigned)c->deck < 2 && sent[c->deck].n < 32); sent[c->deck].id[sent[c->deck].n++] = c->track_id;
 xz_classic_load_track_search(c->deck, c->device_kind, c->track_id, (c->value & XZ_SHRT_LOAD_TS) != 0, clock_ms);
 struct stock *s = &stock[c->deck]; s->post = c->track_id; s->post_kind = c->device_kind; s->post_at = clock_ms + begin_ms; return 1;
}
int xz_runtime_bench_transport(int d, int operation, int32_t value) { assert(operation == 1 && value == 1); stock[d].plays++; stock[d].playing = 1; return 0; }
int xz_extra_deck_input(const struct xz_extra_deck_event *e) { (void)e; return 1; }
int xz_native_four_mixer_order(void) { return 0; }
unsigned xz_native_browse_mode(void) { return 0; }
void xz_native_skin_request_repaint(void) {}
uint32_t xz_extra_decks_epoch(void) { return 1; }
void xz_log(const char *message) { (void)message; }

/* ---- the unit ---- */
static void owner(void) {
 uint32_t now = now_ms(); ts_play_step(now);
 lock_as("tick"); for (int d = 0; d < 2; d++) { model.deck[d].known |= K(PLAYING); model.deck[d].playing = stock[d].state != 7 && stock[d].playing; }
 ts_tick_locked(now); pthread_mutex_unlock(&mutex);
}
static void run(unsigned ms) { while (ms--) { __atomic_add_fetch(&clock_ms, 1, __ATOMIC_ACQ_REL); stock_step(clock_ms); if (clock_ms % 20 == 0) owner(); } }
#define NEXT 0x4212
#define BACK 0x4213
/* The key hook of ui_runtime.c (ui/test_global_jog_entry.c holds the real one to this). */
static void stock_key(int d, uint16_t code, unsigned op) { stock[d].keys++; if (code == BACK && op != 1) stock[d].back = op == 0; }
static void key(int d, uint16_t code, unsigned op) {
 int taken = xz_shell_runtime_track_search(code, (unsigned)d + 1, op, 0); assert(taken == 0 || taken == 1);
 if (!taken) stock_key(d, code, op);
}
static void jog(int d, int ticks) {
 int taken = xz_shell_runtime_track_search(0x4305, (unsigned)d + 1, 4, ticks);
 if (taken == XZ_SHELL_TS_TAKEN_RELEASE) stock_key(d, BACK, 2);
 if (!taken) stock[d].jogs++;
}
static void touch(int d, unsigned op) {
 int taken = xz_shell_runtime_track_search(0x4306, (unsigned)d + 1, op, 0); assert(taken == 0 || taken == 1);
 if (!taken) stock[d].touches++;
}
static void steps(int d, int n) { for (int i = 0; i < abs(n) * 9; i++) { jog(d, n > 0 ? 90 : -90); run(5); } } /* one row an eighth of a turn */
static void modern_load(int d, int row) {
 struct xz_shell_action a = {XZ_SHELL_ACT_LOAD, d, row + 1, (int32_t)row_id[row]};
 lock_as("test"); execute_locked(&a, 1, now_ms()); pthread_mutex_unlock(&mutex);
}
static uint64_t plain_library[4096]; /* any library that is not listed by folder: only that is read of it */
static struct bx_library library; static struct fx_track fixture_track; static struct xz_shell_browse_model browse_fixture;
static void begin(int d, int row, int playing) {
 memset(stock, 0, sizeof stock); memset(sent, 0, sizeof sent); memset(ts_ticket, 0, sizeof ts_ticket); memset(&model, 0, sizeof model); memset(ts_list, 0, sizeof ts_list); memset(ts_deck, 0, sizeof ts_deck);
 memset(ts_post, 0, sizeof ts_post); memset(ts_play, 0, sizeof ts_play); ts_held_mask = 0; ts_touch_mask = 0; notice_text[0] = 0;
 begin_ms = 5; load_ms = 200; load_lock = other_firmware = auto_cue = stock_refuse_all = 0;
 __atomic_store_n(&enabled, 1, __ATOMIC_RELEASE); load_enabled = 1; guards = 1u << G_LOAD;
 fx_model_full(&model, &fixture_track); bx_tracks(&browse_fixture, &library, XZ_SHELL_BROWSE); model.browse = &browse_fixture; model.capabilities |= XZ_SHELL_CAP_LOAD;
 for (int i = 0; i < 2; i++) { model.deck[i].caps_off = 0; stock[i].state = 18; stock[i].id = 7; stock[i].kind = 2; }
 xz_shell_init(&shell); usb[0].generation = media_published[0] = 5; usb[0].status = USB_READY; usb[0].lib = (struct xz_shlib *)plain_library; browse_source = 0;
 free(list); list = malloc(sizeof *list + sizeof row_id); assert(list); list->source = 1; list->generation = 5; list->count = 8; memcpy(list->id, row_id, sizeof row_id);
 lists[L_BROWSE].order = list; lists[L_BROWSE].source = 0; lists[L_BROWSE].built = lists[L_BROWSE].wanted = 1; lists[L_BROWSE].keep_shown = 0;
 modern_load(d, row); run(600); assert(stock[d].id == row_id[row] && stock[d].state == 18 && stock[d].taken == 1);
 stock[d].playing = playing; run(40); memset(sent, 0, sizeof sent); stock[d].taken = 0;
}
static void on_deck(int d, int row) { assert(stock[d].state == 18 && stock[d].id == row_id[row] && !stock[d].refused && !stock[d].panel); }

static void back_held(void) {
 for (int d = 0; d < 2; d++) for (int playing = 0; playing < 2; playing++) {
  begin(d, 1, playing);
  key(d, BACK, 0); run(120); assert(stock[d].back && stock[d].restarts == 1); /* the press itself is stock's: the start of the track */
  steps(d, 3); assert(!sent[d].n && !strcmp(notice_text, "TRACK 6 OF 8")); /* row 3 is not a track; none of the rows passed loads */
  run(900); on_deck(d, 5); assert(sent[d].n == 1 && stock[d].taken == 1 && stock[d].restarts == 1 && !stock[d].back); /* the key is still down */
  assert(stock[d].playing == playing && stock[d].plays == playing);
  /* Still held: the jog goes on from there, the release loads at once and is not a second one for stock. */
  int keys = stock[d].keys; steps(d, -2); key(d, BACK, 2); run(350); on_deck(d, 2); assert(sent[d].n == 2 && stock[d].keys == keys && !stock[d].jogs);
  jog(d, 90); assert(stock[d].jogs == 1); run(1000); on_deck(d, 2); /* released: an ordinary jog */
  assert(!stock[1 - d].keys && !sent[1 - d].n);
 }
 puts("PASS TRACK SEARCH back held + jog on DECK 1/2 after a MODERN load: the deck loads the track the jog stops on, the key still held");
}
static void quick(void) {
 /* Turned at once and let go while stock still reloads the current track: the load waits for that, and is not refused. */
 for (int d = 0; d < 2; d++) for (int cue = 0; cue < 2; cue++) {
  begin(d, 4, 1); auto_cue = cue; load_ms = 700;
  key(d, BACK, 0); run(60); assert(stock[d].task == 2); steps(d, 1); key(d, BACK, 2); assert(!sent[d].n);
  run(2200); on_deck(d, 5); assert(sent[d].n == 1 && stock[d].playing);
 }
 puts("PASS let go while stock still starts the current track again: the load waits for it, a playing deck plays on");
}
static void next_held(void) {
 /* The press loads the next track; the jog then passes it, however late stock starts that load. A playing deck plays on. */
 static const uint32_t begins[] = {5, 450, 900};
 for (int d = 0; d < 2; d++) for (int b = 0; b < 3; b++) for (int playing = 0; playing < 2; playing++) {
  begin(d, 0, playing); begin_ms = begins[b]; load_ms = 1200;
  key(d, NEXT, 0); run(60); assert(sent[d].n == 1 && sent[d].id[0] == row_id[1]);
  steps(d, 2); run(450); steps(d, 1); key(d, NEXT, 2); run(9000); on_deck(d, 5);
  assert(sent[d].id[sent[d].n - 1] == row_id[5] && stock[d].playing == playing && !stock[d].keys && !stock[d].jogs);
 }
 puts("PASS TRACK SEARCH forward held + jog: one hold through a slow load, the deck ends on the jog's track and keeps its play state");
}
static void refused(void) {
 for (int d = 0; d < 2; d++) {
  begin(d, 1, 1); stock_refuse_all = 1; /* stock refuses the 0x40e load (e.g. CheckLoadExec / hook unavailable) */
  key(d, NEXT, 0); key(d, NEXT, 2); run(5000); assert(stock[d].refused == 1 && stock[d].id == row_id[1]);
  stock[d].refused = 0; stock_refuse_all = 0; stock[d].playing = 0; run(40); key(d, BACK, 0); run(100); steps(d, 1); key(d, BACK, 2); run(900); on_deck(d, 2);
 }
 puts("PASS a load stock refuses leaves the list where the deck is");
}
static void playing_load_lock(void) {
 for (int d = 0; d < 2; d++) {
  /* Stock 1.26 checks LOAD LOCK on ordinary LOAD (0x711 / plain 0x40e), never on TRACK SEARCH (0x4b1). */
  begin(d, 1, 1); load_lock = 1;
  modern_load(d, 2); run(600);
  assert(stock[d].refused == 1 && stock[d].id == row_id[1] && stock[d].playing);
  stock[d].refused = 0; memset(sent, 0, sizeof sent);
  /* Reload row 1 paused, then play under LOAD LOCK and test both TRACK SEARCH << + jog and >> + jog. */
  stock[d].playing = 0; modern_load(d, 1); run(600); stock[d].playing = 1; run(40); memset(sent, 0, sizeof sent); stock[d].taken = 0;
  key(d, BACK, 0); run(120); touch(d, 0); steps(d, 3); touch(d, 2); run(900);
  on_deck(d, 5); assert(stock[d].playing && !stock[d].touches);
  key(d, BACK, 2); run(100);
  key(d, NEXT, 0); run(60); touch(d, 0); steps(d, 1); key(d, NEXT, 2); touch(d, 2); run(1200);
  on_deck(d, 7); assert(stock[d].playing && !stock[d].touches);
  /* Ordinary LOAD right after TRACK SEARCH still obeys LOAD LOCK. */
  modern_load(d, 0); run(600);
  assert(stock[d].refused == 1 && stock[d].id == row_id[7] && stock[d].playing);
 }
 puts("PASS playing DECK 1/2 under LOAD LOCK: TRACK SEARCH << and >> + jog load and play on while ordinary LOAD stays locked");
}
static void platter_touch(void) {
 for (int d = 0; d < 2; d++) {
  begin(d, 1, 1);
  /* Platter touched before TRACK SEARCH: its release still reaches stock so isJogTouching clears. */
  touch(d, 0); assert(stock[d].touches == 1);
  key(d, BACK, 0); run(80); steps(d, 1); touch(d, 2); assert(stock[d].touches == 2);
  /* Platter touched while TRACK SEARCH is held: press, hold and release (even after key release) are swallowed. */
  touch(d, 0); touch(d, 1); key(d, BACK, 2); touch(d, 2); assert(stock[d].touches == 2);
  run(900); on_deck(d, 2);
  touch(d, 0); touch(d, 2); assert(stock[d].touches == 4);
 }
 puts("PASS platter-top touch (0x4306) during TRACK SEARCH hold is swallowed cleanly without leaking contact state");
}
static void keep_shown_and_cue(void) {
 for (int d = 0; d < 2; d++) {
  begin(d, 0, 0);
  /* Background rebuild (TAG TRACK / folder update) with keep_shown = 1 still remembers the displayed order. */
  lists[L_BROWSE].wanted = lists[L_BROWSE].built + 1; lists[L_BROWSE].keep_shown = 1;
  modern_load(d, 1); run(600); on_deck(d, 1);
  key(d, BACK, 0); run(80); steps(d, 1); key(d, BACK, 2); run(900); on_deck(d, 2);
 }
 puts("PASS background list rebuild with keep_shown retains the displayed order for Super Fast Track Search");
}
static void late(void) {
 for (int d = 0; d < 2; d++) {
  /* Stock comes to a load only after the 3 s it is expected in. The track before came from this list: the list stays. */
  begin(d, 0, 0); begin_ms = 3600; key(d, NEXT, 0); key(d, NEXT, 2); run(3300); assert(stock[d].id == row_id[0]);
  key(d, NEXT, 1); run(900); on_deck(d, 1); begin_ms = 5; key(d, NEXT, 0); key(d, NEXT, 2); run(900); on_deck(d, 2);
  /* It did not: there is no list for a while in the middle of the hold. The turn then is stock's, the hold goes on after it. */
  begin(d, 0, 0); stock[d].id = 7; begin_ms = 3600; modern_load(d, 1); key(d, NEXT, 0); run(3300); jog(d, 90); assert(stock[d].jogs == 1);
  run(900); on_deck(d, 2); begin_ms = 5; steps(d, 2); key(d, NEXT, 2); run(900); on_deck(d, 5); assert(stock[d].jogs == 1);
  /* The jog goes on while the deck still shows the track passed on the way: that turn is the list's too. */
  begin(d, 0, 0); begin_ms = 900; key(d, NEXT, 0); run(60); steps(d, 2); run(1400); assert(stock[d].id == row_id[1] && sent[d].n == 2 && stock[d].state == 18);
  steps(d, 1); key(d, NEXT, 2); run(4000); on_deck(d, 5); assert(!stock[d].jogs);
 }
 puts("PASS a load stock starts late neither loses the list nor ends the hold");
}
static void stock_own(void) {
 for (int d = 0; d < 2; d++) {
  begin(d, 1, 0); key(d, BACK, 0); run(1300); assert(stock[d].restarts > 1 && !sent[d].n); key(d, BACK, 2); run(300); /* no jog: stock's own hold */
  on_deck(d, 1); assert(stock[d].keys == 2);
  stock[d].id = 55; stock[d].keys = 0; run(3100); /* loaded in CLASSIC since: stock has its own list for it */
  key(d, BACK, 0); jog(d, 900); key(d, BACK, 2); key(d, NEXT, 0); jog(d, 900); key(d, NEXT, 2); assert(stock[d].keys == 4 && stock[d].jogs == 2 && !sent[d].n);
  begin(d, 1, 0); other_firmware = 1; key(d, NEXT, 0); key(d, NEXT, 2); run(300); on_deck(d, 2); /* unknown code: nothing is read from it */
 }
 puts("PASS held without the jog, and a track not from MODERN's list, stay stock's own");
}
/* The key thread against the owner tick (TSan). */
static int racing;
static void *owner_thread(void *unused) { while (__atomic_load_n(&racing, __ATOMIC_ACQUIRE)) { ts_play_step(now_ms()); lock_as("tick"); ts_tick_locked(now_ms()); pthread_mutex_unlock(&mutex); __atomic_add_fetch(&clock_ms, 7, __ATOMIC_ACQ_REL); } return unused; }
static void race(void) {
 begin(0, 1, 0); other_firmware = 1; pthread_t t; __atomic_store_n(&racing, 1, __ATOMIC_RELEASE); assert(!pthread_create(&t, NULL, owner_thread, NULL));
 for (int i = 0; i < 2000; i++) {
  uint16_t code = i % 2 ? NEXT : BACK;
  (void)xz_shell_runtime_track_search(code, 1, 0, 0); for (int k = 0; k < 6; k++) (void)xz_shell_runtime_track_search(0x4305, 1, 4, i % 3 ? 400 : -400);
  (void)xz_shell_runtime_track_search(code, 1, 2, 0);
  lock_as("test"); if (sent[0].n > 16) sent[0].n = 0; pthread_mutex_unlock(&mutex);
 }
 __atomic_store_n(&racing, 0, __ATOMIC_RELEASE); pthread_join(t, NULL);
 puts("PASS keys and jog against the owner tick");
}
int main(void) {
 setvbuf(stdout, NULL, _IOLBF, 0); clock_ms = 100000; bx_build(&library); fx_track_build(&fixture_track, 1); (void)&bx_folders;
 back_held(); quick(); next_held(); refused(); playing_load_lock(); platter_touch(); keep_shown_and_cue(); late(); stock_own(); race();
 free(list); puts("TRACK SEARCH SHELL GREEN"); return 0;
}
