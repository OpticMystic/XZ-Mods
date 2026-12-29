/* SPDX-License-Identifier: GPL-2.0-only */
/* Regression tests for Bug 1 (retire() OOB d->retired[8] / retired_overflow + USB STOP/pull)
 * and Bug 6 (LOAD LOCK on Decks 3/4 across Classic UI, Instant Doubles, Track Search,
 * Pro DJ Link, and held-platter VINYL Modern UI). */
#define _GNU_SOURCE
#ifdef NDEBUG
#error Neon player regression tests require active assertions
#endif
#include "../extra_player.c"
#include "../shell_runtime.h"
#include "../classic_load.h"
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static atomic_uint slow_resolve_delay_ms;
static atomic_uint slow_resolve_entered;
static uint64_t real_mono_us(void) {
 struct timespec ts;
 clock_gettime(CLOCK_MONOTONIC, &ts);
 return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000ull;
}

static const char *media_dir;
static uint32_t fake_clock_ms = 1000;
static uint32_t test_now(void) { return fake_clock_ms; }
static uint32_t link_id(void *ctx) { (void)ctx; return 1; }
static xz_usb_result submit_pcm(void *ctx, uint32_t e, int d, uint32_t g, const float *s, uint32_t n, uint64_t a) {
 (void)ctx; (void)e; (void)d; (void)g; (void)s; (void)n; (void)a;
 return XZ_USB_OK;
}
static xz_usb_result flush_pcm(void *ctx, uint32_t e, int d, uint32_t *g) {
 (void)ctx; (void)e; (void)d; ++*g; return XZ_USB_OK;
}
static xz_usb_result position_pcm(void *ctx, uint32_t e, xz_usb_position *o) {
 (void)ctx; (void)e; memset(o, 0, sizeof *o); return XZ_USB_AGAIN;
}
static xz_usb_result transition_pcm(void *ctx, uint32_t e, int d, uint32_t g, const float *s, uint32_t n, uint64_t a, uint32_t *v) {
 (void)ctx; (void)e; (void)d; (void)s; (void)n; (void)a;
 *v = g + 1;
 return XZ_USB_OK;
}
static int resolve_track(int source, uint32_t id, struct xz_extra_track *out) {
 unsigned delay = atomic_load(&slow_resolve_delay_ms);
 if (delay && id == 777) {
  atomic_fetch_add(&slow_resolve_entered, 1);
  usleep(delay * 1000u);
 }
 memset(out, 0, sizeof *out);
 out->source = source;
 out->physical_source = source == 1 || source == 2 ? source : 1;
 out->track_id = id;
 out->track_bpm_x100 = 12400;
 snprintf(out->title, sizeof out->title, "Track %u", id);
 snprintf(out->path, sizeof out->path, "%s/44100.wav", media_dir);
 return 0;
}
static int resolve_track_checked(int source, uint32_t id, uint64_t gen, struct xz_extra_track *out) {
 (void)gen;
 return resolve_track(source, id, out);
}
struct xz_oc_open_options;
int xz_oc_bundle_with(const char *s, char *f, size_t n, const struct xz_oc_open_options *o) { (void)o; (void)s; (void)f; (void)n; return -1; }

static atomic_uint release_calls;
static enum xz_xp_release last_release[2];
static void on_release(void *ctx, int deck, int slot, uint32_t stop, enum xz_xp_release what) {
 (void)ctx; (void)slot; (void)stop;
 if (deck == 0 || deck == 1) last_release[deck] = what;
 atomic_fetch_add(&release_calls, 1);
}

static void attach_synthetic_analysis(struct deck *d, uint8_t tag) {
 assert(d->analysis);
 free(d->analysis->columns);
 free(d->analysis->grid);
 d->analysis->count = 64;
 d->analysis->span_ms = 2000;
 d->analysis->normalization = 765;
 d->analysis->columns = calloc(64, sizeof *d->analysis->columns);
 d->analysis->grid_count = 4;
 d->analysis->grid = calloc(4, sizeof *d->analysis->grid);
 assert(d->analysis->columns && d->analysis->grid);
 for (unsigned i = 0; i < 64; i++) d->analysis->columns[i] = (struct xz_extra_column){tag, (uint8_t)(tag + 1), (uint8_t)(tag + 2)};
 for (unsigned i = 0; i < 4; i++) d->analysis->grid[i] = (struct xz_extra_beat){.ms = (int32_t)(i * 500), .beat_in_bar = (uint8_t)(i + 1), .bpm_x100 = 12400};
}

static void test_bug1_retire_overflow_and_usb_stop(void) {
 fake_clock_ms = 1000;
 struct xz_xp_env env = {
  .sink = {NULL, link_id, submit_pcm, flush_pcm, position_pcm, transition_pcm},
  .now_ms = test_now,
  .resolve = resolve_track,
  .resolve_checked = resolve_track_checked,
 };
 struct xz_xp_players *p = xz_xp_create(&env);
 assert(p);
 xz_xp_step(p, 0);
 xz_xp_step(p, 1);
 xz_xp_set_release_answer(p, on_release, NULL);

 struct xz_extra_analysis_hold holds[11];
 struct xz_extra_decks snaps[11];
 memset(holds, 0, sizeof holds);
 memset(snaps, 0, sizeof snaps);

 /* Load 11 tracks rapidly within < XZ_XP_RETIRE_MS while pinning held snapshots.
  * Loads 2..9 fill retired[0..7] (XZ_XP_RETIRE_SLOTS == 8); loads 10..11 overflow
  * into retired_overflow; then USB STOP/pull calls unload_track -> retire() while
  * retired_count == 8! Without the Bug 1 fix, retired[8] overwrites retired_count
  * and load_seq (immediate ASan buffer-overflow + pointer corruption). */
 uint32_t saved_seq = 0x5a5aa5a5u;
 p->deck[0].load_seq = saved_seq;
 for (unsigned i = 0; i < 11; i++) {
  struct xz_extra_deck_event ev = {.deck = 0, .kind = XZ_EXTRA_IN_LOAD, .pressed = 1};
  ev.load.source = 1;
  ev.load.track_id = i + 1;
  ev.load.route_epoch = 1;
  assert(load(p, &p->deck[0], &ev, fake_clock_ms, 0));
  attach_synthetic_analysis(&p->deck[0], (uint8_t)(10 + i));
  publish(p, &p->deck[0], fake_clock_ms);
  assert(xz_xp_read_held(p, &snaps[i], &holds[i]));
  assert(snaps[i].deck[0].wave.columns && snaps[i].deck[0].wave.columns[0].low == (uint8_t)(10 + i));
  fake_clock_ms += 10;
 }
 assert(p->deck[0].retired_count == XZ_XP_RETIRE_SLOTS);
 assert(p->deck[0].retired_overflow != NULL);
 assert(p->deck[0].load_seq == saved_seq);

 /* Trigger USB STOP / pull while all 8 retire slots are full + overflow list non-empty! */
 atomic_store(&release_calls, 0);
 last_release[0] = last_release[1] = XZ_XP_RELEASE_NOTHING;
 assert(xz_xp_release_source(p, 1, 99) == 2);
 xz_xp_step(p, 0);
 xz_xp_step(p, 1);
 assert(atomic_load(&release_calls) == 2 && last_release[0] == XZ_XP_RELEASE_UNLOADED && last_release[1] == XZ_XP_RELEASE_NOTHING);
 assert(p->deck[0].state == XZ_XP_EMPTY);
 assert(p->deck[0].retired_count == XZ_XP_RETIRE_SLOTS);
 assert(p->deck[0].retired_overflow != NULL);

 /* Every pinned reader snapshot still reads uncorrupted wave/grid data! */
 for (unsigned i = 0; i < 11; i++) {
  assert(snaps[i].deck[0].wave.columns[0].low == (uint8_t)(10 + i));
  assert(snaps[i].deck[0].grid[1].ms == 500);
 }

 /* Advance past XZ_XP_RETIRE_MS while readers are still held: nothing is freed prematurely. */
 fake_clock_ms += XZ_XP_RETIRE_MS + 500;
 collect(p, &p->deck[0], fake_clock_ms);
 assert(p->deck[0].retired_count == XZ_XP_RETIRE_SLOTS && p->deck[0].retired_overflow != NULL);

 /* Release first 10 holds; keep holds[10] alive across one collect, then release and destroy. */
 for (unsigned i = 0; i < 10; i++) xz_xp_release_analysis(&snaps[i], &holds[i]);
 collect(p, &p->deck[0], fake_clock_ms);
 assert(p->deck[0].retired_count == 1 && p->deck[0].retired_overflow == NULL);
 assert(snaps[10].deck[0].wave.columns[0].low == 20);
 xz_xp_release_analysis(&snaps[10], &holds[10]);
 collect(p, &p->deck[0], fake_clock_ms);
 assert(p->deck[0].retired_count == 0 && p->deck[0].retired_overflow == NULL);

 xz_xp_destroy(p);
 puts("PASS Bug 1: >8 retired analyses + USB STOP/pull overflow cleanly without OOB or leak");
}

static void test_bug6_load_lock_decks34(void) {
 fake_clock_ms = 5000;
 struct xz_xp_env env = {
  .sink = {NULL, link_id, submit_pcm, flush_pcm, position_pcm, transition_pcm},
  .now_ms = test_now,
  .resolve = resolve_track,
  .resolve_checked = resolve_track_checked,
  .start_in_vinyl = 1,
 };
 struct xz_xp_players *p = xz_xp_create(&env);
 assert(p);
 xz_xp_step(p, 0);
 xz_xp_step(p, 1);

 uint32_t ids[4] = {101, 102, 103, 104};
 uint8_t kinds[4] = {1, 1, 1, 1};
 struct xz_extra_order *order = xz_extra_order_create(1, 77, ids, kinds, 4, 1);
 assert(order);

 /* Load track 102 onto Deck 3 (index 0) and track 104 onto Deck 4 (index 1, for Instant Doubles source). */
 struct xz_extra_deck_event load3 = {.deck = 0, .kind = XZ_EXTRA_IN_LOAD, .pressed = 1};
 load3.load.source = 1; load3.load.track_id = 102; load3.load.media_generation = 77;
 load3.load.route_epoch = 1; load3.load.order = order; load3.load.order_index = 1;
 assert(xz_xp_input(p, &load3));
 xz_xp_step(p, 0);

 struct xz_extra_deck_event load4 = {.deck = 1, .kind = XZ_EXTRA_IN_LOAD, .pressed = 1};
 load4.load.source = 1; load4.load.track_id = 104; load4.load.media_generation = 77;
 load4.load.route_epoch = 1;
 assert(xz_xp_input(p, &load4));
 xz_xp_step(p, 1);

 /* Start playback on Deck 3 and enable LOAD LOCK. */
 struct xz_extra_deck_event play3 = {.deck = 0, .kind = XZ_EXTRA_IN_PLAY, .pressed = 1};
 assert(xz_xp_input(p, &play3));
 xz_xp_step(p, 0);
 assert(!xz_xp_deck_load_locked(p, 0));
 xz_xp_set_load_lock(p, 1);
 assert(xz_xp_deck_load_locked(p, 0));
 assert(!xz_xp_deck_load_locked(p, 1)); /* Deck 4 is CUED (paused), not locked */

 /* 1. Direct / Classic / Pro DJ Link LOAD refused synchronously with notice. */
 struct xz_extra_deck_event new_load = {.deck = 0, .kind = XZ_EXTRA_IN_LOAD, .pressed = 1};
 new_load.load.source = 1; new_load.load.track_id = 103; new_load.load.route_epoch = 1;
 assert(!xz_xp_input(p, &new_load));
 struct xz_extra_decks snap = {0};
 xz_xp_read(p, &snap);
 assert(!strcmp(snap.notice, "LOAD LOCK: DECK 3 IS PLAYING"));
 assert(snap.deck[0].track_id == 102 && snap.deck[0].playing);

 /* 2. Instant Doubles onto playing Deck 3 refused synchronously. */
 struct xz_extra_deck_event dbl = {.deck = 0, .kind = XZ_EXTRA_IN_INSTANT_DOUBLES, .pressed = 1};
 assert(!xz_xp_input(p, &dbl));
 xz_xp_read(p, &snap);
 assert(!strcmp(snap.notice, "LOAD LOCK: DECK 3 IS PLAYING") && snap.deck[0].track_id == 102);

 /* 3. Stock parity (firmware 1.26 0x4b1 vs 0x711/0x40e): TRACK SEARCH NEXT, double-press PREV, and Super Fast
  *    Track Search (including top-platter touch in VINYL mode) ignore LOAD LOCK on a playing deck, while LOAD and
  *    Instant Doubles stay locked. Turn AUTO CUE off so playback continues across track search steps. */
 struct xz_extra_deck_event ac_off = {.deck = 0, .kind = XZ_EXTRA_IN_AUTO_CUE, .pressed = 1, .shift = 1};
 assert(xz_xp_input(p, &ac_off));
 ac_off.pressed = 0;
 assert(xz_xp_input(p, &ac_off));
 xz_xp_step(p, 0);
 struct xz_extra_deck_event next_ev = {.deck = 0, .kind = XZ_EXTRA_IN_TRACK_NEXT, .pressed = 1};
 assert(xz_xp_input(p, &next_ev));
 next_ev.pressed = 0;
 assert(xz_xp_input(p, &next_ev));
 xz_xp_step(p, 0);
 xz_xp_read(p, &snap);
 assert(snap.deck[0].track_id == 103 && snap.deck[0].playing);

 /* 4. TRACK SEARCH PREV held + top-platter touch + jog turn steps back to track 102 while playing under LOAD LOCK. */
 struct xz_extra_deck_event prev_down = {.deck = 0, .kind = XZ_EXTRA_IN_TRACK_PREV, .pressed = 1};
 assert(xz_xp_input(p, &prev_down));
 struct xz_extra_deck_event sfs_touch = {.deck = 0, .kind = XZ_EXTRA_IN_JOG_TOUCH, .pressed = 1};
 assert(xz_xp_input(p, &sfs_touch));
 struct xz_extra_deck_event jog = {.deck = 0, .kind = XZ_EXTRA_IN_JOG_TURN};
 jog.jog.delta = -(int32_t)XZ_XP_TRACK_SEARCH_STEP_TICKS;
 assert(xz_xp_input(p, &jog));
 xz_xp_step(p, 0);
 struct xz_extra_deck_event prev_up = {.deck = 0, .kind = XZ_EXTRA_IN_TRACK_PREV, .pressed = 0};
 assert(xz_xp_input(p, &prev_up));
 sfs_touch.pressed = 0;
 assert(xz_xp_input(p, &sfs_touch));
 xz_xp_step(p, 0);
 xz_xp_read(p, &snap);
 assert(snap.deck[0].track_id == 102 && snap.deck[0].playing);

 /* 5. Held platter in VINYL mode during playback: playing == 0 (for NEEDLE LOCK), held_playing == 1!
  *    Both player admission AND Modern shell model/action routing must still enforce LOAD LOCK,
  *    and a worker command refusal must NOT release the held vinyl scratch! */
 struct xz_extra_deck_event touch_down = {.deck = 0, .kind = XZ_EXTRA_IN_JOG_TOUCH, .pressed = 1};
 assert(xz_xp_input(p, &touch_down));
 xz_xp_step(p, 0);
 xz_xp_read(p, &snap);
 assert(!snap.deck[0].playing && snap.deck[0].held_playing && snap.deck[0].platter_contact);
 assert(xz_xp_deck_load_locked(p, 0));
 assert(!xz_xp_input(p, &new_load));

 /* Also verify worker-side LOAD refusal under held platter does not call scratch_release(). */
 command(p, &p->deck[0], &new_load, fake_clock_ms, fake_clock_ms, 0, 0);
 assert(p->deck[0].state == XZ_XP_SCRATCHING && p->deck[0].scratch.contact == 1 && p->deck[0].track.track_id == 102);

 /* Map into Modern shell model (shell_runtime_core.c) and verify held_playing blocks LOAD while allowing NEEDLE LOCK seek! */
 struct xz_shell_model model;
 memset(&model, 0, sizeof model);
 model.settings.load_lock = 1;
 model.settings.needle_lock_known = 1;
 model.settings.needle_lock = 1;
 struct xz_shrt_extra_parts parts[2] = {{0}, {0}};
 snap.route_up = 1;
 xz_shrt_extra_map(&model, &snap, parts, fake_clock_ms, fake_clock_ms);
 xz_shrt_extra_caps(&model, XZ_SHELL_CAP_LOAD | XZ_SHELL_CAP_SEEK, 1, 1, 1, 1);
 assert(!model.deck[2].playing && model.deck[2].held_playing);
 assert(xz_shell_deck_load_locked(&model, 2));
 struct xz_shell_action act_load = {.kind = XZ_SHELL_ACT_LOAD, .deck = 2, .id = 103};
 struct xz_extra_deck_event routed;
 assert(xz_shrt_extra_action(&model, &act_load, 0, &routed) == XZ_SHRT_EXTRA_REFUSE);
 struct xz_shell_action act_seek = {.kind = XZ_SHELL_ACT_SEEK, .deck = 2, .value = 250};
 assert(xz_shrt_extra_action(&model, &act_seek, 0, &routed) == XZ_SHRT_EXTRA_INPUT);

 /* Release platter and pause Deck 3: LOAD is now accepted! */
 struct xz_extra_deck_event touch_up = {.deck = 0, .kind = XZ_EXTRA_IN_JOG_TOUCH, .pressed = 0};
 assert(xz_xp_input(p, &touch_up));
 xz_xp_step(p, 0);
 assert(xz_xp_input(p, &play3)); /* pause */
 xz_xp_step(p, 0);
 fake_clock_ms += 1000;
 xz_xp_step(p, 0); /* finish any vinyl brake ramp */
 assert(p->deck[0].state == XZ_XP_CUED);
 assert(!xz_xp_deck_load_locked(p, 0));
 assert(xz_xp_input(p, &new_load));
 xz_xp_step(p, 0);
 xz_xp_read(p, &snap);
 assert(snap.deck[0].track_id == 103);

 xz_extra_order_release(order);
 xz_xp_destroy(p);
 puts("PASS Bug 6: LOAD LOCK enforced on Decks 3/4 across LOAD, Doubles, Track Search, and held-platter Modern UI");
}

/* Fable #2: USB STOP/pull while a slow async load is in flight must NOT stall a playing Deck 3/4's
 * audio step waiting on loader_worker, AND release_answer must defer until loader_worker finishes. */
static void test_fable2_usb_stop_nonblocking_on_playing_deck(void) {
 fake_clock_ms = 9000;
 struct xz_xp_env env = {
  .sink = {NULL, link_id, submit_pcm, flush_pcm, position_pcm, transition_pcm},
  .now_ms = test_now,
  .resolve = resolve_track,
  .resolve_checked = resolve_track_checked,
 };
 struct xz_xp_players *p = xz_xp_create(&env);
 assert(p);
 xz_xp_step(p, 0);
 xz_xp_step(p, 1);
 xz_xp_set_release_answer(p, on_release, NULL);

 /* Load track on Deck 3 from USB 2 (so USB 1 stop keeps Deck 3 playing) and start background loader_worker. */
 struct xz_extra_deck_event load_usb2 = {.deck = 0, .kind = XZ_EXTRA_IN_LOAD, .pressed = 1};
 load_usb2.load.source = 2; load_usb2.load.track_id = 10; load_usb2.load.route_epoch = 1;
 assert(xz_xp_input(p, &load_usb2));
 xz_xp_step(p, 0);
 struct xz_extra_deck_event play3 = {.deck = 0, .kind = XZ_EXTRA_IN_PLAY, .pressed = 1};
 assert(xz_xp_input(p, &play3));
 xz_xp_step(p, 0);
 assert(p->deck[0].state == XZ_XP_PLAYING);

 p->loader_running = 1;
 assert(XZ_WORKER_CREATE(&p->loader_thread, loader_worker, p) == 0);

 /* Queue a 260 ms slow async load from USB 1 onto playing Deck 3 (LOAD LOCK is OFF). */
 atomic_store(&slow_resolve_delay_ms, 260);
 atomic_store(&slow_resolve_entered, 0);
 atomic_store(&release_calls, 0);
 struct xz_extra_deck_event slow_load = {.deck = 0, .kind = XZ_EXTRA_IN_LOAD, .pressed = 1};
 slow_load.load.source = 1; slow_load.load.track_id = 777; slow_load.load.route_epoch = 1;
 assert(xz_xp_input(p, &slow_load));
 xz_xp_step(p, 0); /* dispatches slow_load to loader_worker */
 while (!atomic_load(&slow_resolve_entered)) usleep(2000);

 /* Now fire USB STOP on USB 1 while loader_worker still has ~250 ms left in resolve_track!
  * Before fix: xz_xp_step(p, 0) blocked inside cancel_and_drain_loader for ~250 ms, starving RT audio! */
 assert(xz_xp_release_source(p, 1, 88) == 2);
 uint64_t t0 = real_mono_us();
 xz_xp_step(p, 0);
 xz_xp_step(p, 1);
 uint64_t step_us = real_mono_us() - t0;
 assert(step_us < 60000ull); /* must complete immediately (< 60 ms even under ASan), never wait 250 ms! */
 assert(p->deck[0].state == XZ_XP_PLAYING && p->deck[0].track.track_id == 10);
 /* Deck 4 answered immediately (no loader busy for Deck 4), while Deck 3's answer waits for loader_worker! */
 assert(atomic_load(&release_calls) == 1);

 uint64_t deadline = real_mono_us() + 3000000ull;
 while (atomic_load(&release_calls) < 2 && real_mono_us() < deadline) usleep(5000);
 assert(atomic_load(&release_calls) == 2);

 atomic_store(&slow_resolve_delay_ms, 0);
 atomic_store(&p->quit, 1);
 xz_wake_set(&p->loader_wake);
 pthread_join(p->loader_thread, NULL);
 p->loader_running = 0;
 xz_xp_destroy(p);
 puts("PASS Fable #2: playing Deck 3/4 audio step never blocks on loader_worker during USB STOP/pull");
}

int main(int argc, char **argv) {
 assert(argc == 2);
 media_dir = argv[1];
 test_bug1_retire_overflow_and_usb_stop();
 test_bug6_load_lock_decks34();
 test_fable2_usb_stop_nonblocking_on_playing_deck();
 return 0;
}
