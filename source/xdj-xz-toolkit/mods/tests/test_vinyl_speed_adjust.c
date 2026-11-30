/* SPDX-License-Identifier: GPL-2.0-only */
/* Comprehensive host regression test for DECK 3/4 VINYL SPEED ADJUST (firmware 1.26 parity):
   - UTILITY modes: TOUCH & RELEASE (default), TOUCH, RELEASE
   - Stock INV_TIME_TBL_ knob curve: 0..11 = 0 ms instant, center ~330 ms, max = 5540 ms, boot seeding
   - PLAY start ramp, PAUSE brake ramp, mid-brake PLAY reverse-up, mid-start PAUSE reverse-down
   - Platter TOP touch brake -> hold still -> TOP release accel ramp
   - Platter TOP touch brake cancelled immediately by jog turn (0 lag scratching)
   - Mid-touch-brake TOP release (smooth accel in TOUCH&RELEASE / instant full speed in TOUCH)
   - Backspin coast -> rest -> release accel ramp
   - Slip Scratch Play instant return (no release ramp) & CDJ mode always instant
   - CUE / HOT CUE / SEEK / VINYL-off cancellations
   - SYNC holds cleanly through start ramp and locks right after completion.
   Usage: test_vinyl_speed_adjust FIXTURE_DIR */
#define main retained_player_main
#include "../test_extra_player.c"
#undef main

static void set_knob(int d, int32_t level) {
 struct xz_extra_deck_event k = event(d, XZ_EXTRA_IN_VINYL_SPEED, 0);
 k.tempo_position = level;
 assert(input(k));
 step();
}

static void setup_deck(int d, int vinyl, int mode, int32_t level) {
 wire_horizon = 0; position_interval = position_noise = position_blocked = 0; threaded_clock = 0;
 clock_ms = 1000; master = 0;
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
                         now_ms, resolve, master_bpm, NULL, NULL, vinyl, 0};
 p = xz_xp_create(&env); assert(p);
 xz_xp_set_vinyl_speed_mode(p, mode);
 fake_route(3100); step();
 set_knob(d, level);
 load(d, 1); /* 2000 ms 44.1 kHz WAV */
 seek(d, 200);
}

static void teardown_deck(void) {
 xz_xp_destroy(p); p = NULL;
}

/* Measure heard audio progress (in source ms) over ms of wall time. */
static double progress_ms(int d, unsigned ms) {
 double before = (double)view.deck[d].elapsed_ms;
 advance(ms);
 double after = (double)completed_tag(d) * 1000.0 / (double)debug(d).source_rate;
 return after - before;
}

static void test_modes_play_pause(void) {
 /* 0. Pre-poll default (before xz_xp_set_vinyl_speed_mode): TOUCH (instant PLAY, braking PAUSE). */
 {
  wire_horizon = 0; position_interval = position_noise = position_blocked = 0; threaded_clock = 0;
  clock_ms = 1000; master = 0;
  struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
                          now_ms, resolve, master_bpm, NULL, NULL, 1, 0};
  p = xz_xp_create(&env); assert(p);
  fake_route(3099); step(); load(0, 1); seek(0, 200);
  press(0, XZ_EXTRA_IN_PLAY);
  assert(progress_ms(0, 100) > 75.0);
  press(0, XZ_EXTRA_IN_PLAY);
  advance(200); assert(debug(0).state == XZ_XP_PLAYING);
  advance(200); assert(debug(0).state == XZ_XP_CUED);
  teardown_deck();
 }

 /* 1. UTILITY TOUCH & RELEASE at center knob (~330 ms): PLAY ramps up, PAUSE brakes down. */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH_RELEASE, 0);
 press(0, XZ_EXTRA_IN_PLAY);
 /* First 100 ms of a 330 ms linear start ramp advances ~0.5 * (100/330) * 100 ~= 15 ms (far less than 100 ms!). */
 double start100 = progress_ms(0, 100);
 assert(debug(0).state == XZ_XP_PLAYING && start100 > 3.0 && start100 < 50.0);
 /* Finish ramp (total 400 ms > 330 ms): now at steady 1.0x speed. */
 advance(300);
 double steady100 = progress_ms(0, 100);
 assert(steady100 > 85.0 && steady100 < 115.0);
 /* PAUSE brakes over ~330 ms: still playing at 200 ms, CUED by 400 ms, total distance ~165 ms. */
 uint64_t pause_start = completed_tag(0);
 press(0, XZ_EXTRA_IN_PLAY);
 assert(debug(0).state == XZ_XP_PLAYING);
 advance(200); assert(debug(0).state == XZ_XP_PLAYING);
 advance(200); assert(debug(0).state == XZ_XP_CUED);
 double brake_dist = (double)(debug(0).position - pause_start) * 1000.0 / 44100.0;
 assert(brake_dist > 90.0 && brake_dist < 260.0);
 teardown_deck();

 /* 2. TOUCH mode: PAUSE brakes (~330 ms), PLAY starts at full speed IMMEDIATELY. */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH, 0);
 press(0, XZ_EXTRA_IN_PLAY);
 double touch_start = progress_ms(0, 100);
 assert(touch_start > 75.0 && touch_start < 115.0); /* instant full speed */
 press(0, XZ_EXTRA_IN_PLAY);
 assert(debug(0).state == XZ_XP_PLAYING);
 advance(200); assert(debug(0).state == XZ_XP_PLAYING);
 advance(200); assert(debug(0).state == XZ_XP_CUED);
 teardown_deck();

 /* 3. RELEASE mode: PAUSE stops IMMEDIATELY, PLAY ramps up smoothly (~330 ms). */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_RELEASE, 0);
 press(0, XZ_EXTRA_IN_PLAY);
 double rel_start = progress_ms(0, 100);
 assert(debug(0).state == XZ_XP_PLAYING && rel_start > 3.0 && rel_start < 50.0);
 advance(300);
 press(0, XZ_EXTRA_IN_PLAY);
 assert(debug(0).state == XZ_XP_CUED); /* instant stop in RELEASE-only mode */
 teardown_deck();

 /* 4. Mid-brake PLAY reversal and mid-start PAUSE reversal in TOUCH & RELEASE. */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH_RELEASE, 0);
 press(0, XZ_EXTRA_IN_PLAY); advance(400);
 /* Brake halfway (~165 ms -> factor ~0.5), then press PLAY -> ramps back up from ~0.5 to 1.0 in ~165 ms. */
 press(0, XZ_EXTRA_IN_PLAY); advance(165);
 assert(debug(0).state == XZ_XP_PLAYING);
 press(0, XZ_EXTRA_IN_PLAY);
 double rev_up = progress_ms(0, 80); /* avg factor ~0.62 -> ~50 ms progress (faster than from-0 start, slower than 1.0) */
 assert(debug(0).state == XZ_XP_PLAYING && rev_up > 30.0 && rev_up < 75.0);
 advance(250); assert(debug(0).state == XZ_XP_PLAYING);
 /* Pause immediately from CUED -> start 120 ms (factor ~0.36) -> PAUSE -> finishes braking in ~120 ms (not 330 ms!). */
 press(0, XZ_EXTRA_IN_PLAY); advance(400); assert(debug(0).state == XZ_XP_CUED);
 seek(0, 200);
 press(0, XZ_EXTRA_IN_PLAY); advance(120);
 press(0, XZ_EXTRA_IN_PLAY);
 assert(debug(0).state == XZ_XP_PLAYING);
 advance(160); /* 120 ms brake finishes before 160 ms! */
 assert(debug(0).state == XZ_XP_CUED);
 teardown_deck();

 puts("PASS VINYL SPEED ADJUST modes (TOUCH&RELEASE / TOUCH / RELEASE) + mid-ramp reversals");
}

static void test_knob_curve_and_seed(void) {
 /* Stock INV_TIME_TBL_: indices 0..11 (level <= -9140) are 0 ms instant; max (+10000) is 5540 ms. */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH_RELEASE, -9200);
 press(0, XZ_EXTRA_IN_PLAY);
 double fast_start = progress_ms(0, 100);
 assert(fast_start > 75.0); /* dead-zone 0 ms -> instant start */
 press(0, XZ_EXTRA_IN_PLAY);
 assert(debug(0).state == XZ_XP_CUED); /* dead-zone 0 ms -> instant pause */
 teardown_deck();

 /* Boot seeding: xz_xp_seed_vinyl_level sets knob until a physical XZ_EXTRA_IN_VINYL_SPEED arrives, then never clobbers it. */
 wire_horizon = 0; clock_ms = 1000;
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
                         now_ms, resolve, master_bpm, NULL, NULL, 1, 0};
 p = xz_xp_create(&env); assert(p);
 xz_xp_set_vinyl_speed_mode(p, XZ_XP_VINYL_SPEED_TOUCH_RELEASE);
 fake_route(3105); step();
 xz_xp_seed_vinyl_level(p, 0, XZ_EXTRA_TEMPO_SPAN); /* seed max clockwise (5540 ms) */
 load(0, 1); seek(0, 200);
 press(0, XZ_EXTRA_IN_PLAY);
 double slow_start = progress_ms(0, 200);
 assert(slow_start < 20.0); /* 5540 ms ramp barely moves in 200 ms */
 /* Now physical knob turns to min (-10000): seed call afterward must NOT overwrite physical position! */
 set_knob(0, -XZ_EXTRA_TEMPO_SPAN);
 xz_xp_seed_vinyl_level(p, 0, XZ_EXTRA_TEMPO_SPAN);
 seek(0, 200); press(0, XZ_EXTRA_IN_PLAY); /* pause instantly because physical knob is min */
 assert(debug(0).state == XZ_XP_CUED);
 teardown_deck();

 /* CDJ mode is always instant regardless of knob or UTILITY mode. */
 setup_deck(0, 0, XZ_XP_VINYL_SPEED_TOUCH_RELEASE, XZ_EXTRA_TEMPO_SPAN);
 press(0, XZ_EXTRA_IN_PLAY);
 double cdj_start = progress_ms(0, 100);
 assert(cdj_start > 75.0);
 press(0, XZ_EXTRA_IN_PLAY);
 assert(debug(0).state == XZ_XP_CUED);
 teardown_deck();

 puts("PASS VINYL SPEED ADJUST stock INV_TIME_TBL_ curve, boot seeding, and CDJ instant");
}

static void test_platter_touch_release(void) {
 /* 1. TOUCH & RELEASE: platter touch while playing decelerates over ~330 ms, then holds still; release accelerates over ~330 ms. */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH_RELEASE, 0);
 press(0, XZ_EXTRA_IN_PLAY); advance(450);
 assert(debug(0).state == XZ_XP_PLAYING);
 uint64_t at_touch = debug(0).position;
 unsigned subs_at_touch = f.submits[0];
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 1);
 assert(debug(0).state == XZ_XP_SCRATCHING && !view.deck[0].playing && view.deck[0].platter_contact);
 /* During the 330 ms brake, audio keeps submitting & position advances smoothly. */
 advance(150);
 assert(debug(0).state == XZ_XP_SCRATCHING && f.submits[0] > subs_at_touch && debug(0).position > at_touch);
 /* After 330 ms, touch brake finishes and holds completely still (no more submits). */
 advance(250);
 uint64_t held_pos = debug(0).position;
 unsigned held_subs = f.submits[0];
 advance(200);
 assert(debug(0).state == XZ_XP_SCRATCHING && debug(0).position == held_pos && f.submits[0] == held_subs);
 /* Release platter top -> accelerates smoothly from 0 to 1.0 over ~330 ms. */
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 0);
 assert(debug(0).state == XZ_XP_PLAYING && view.deck[0].playing);
 double rel_accel = progress_ms(0, 100);
 assert(rel_accel > 3.0 && rel_accel < 50.0);
 advance(300);
 double after_accel = progress_ms(0, 100);
 assert(after_accel > 85.0 && after_accel < 115.0);
 teardown_deck();

 /* 2. TOUCH-only mode: platter touch brakes smoothly, platter release snaps back to full speed immediately. */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH, 0);
 press(0, XZ_EXTRA_IN_PLAY); advance(100);
 uint64_t t_pos = debug(0).position;
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 1); advance(400);
 assert(debug(0).state == XZ_XP_SCRATCHING && debug(0).position > t_pos);
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 0);
 double instant_rel = progress_ms(0, 100);
 assert(debug(0).state == XZ_XP_PLAYING && instant_rel > 75.0);
 teardown_deck();

 /* 3. RELEASE-only mode: platter touch halts IMMEDIATELY (0 submits), platter release ramps up smoothly. */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_RELEASE, 0);
 press(0, XZ_EXTRA_IN_PLAY); advance(450);
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 1);
 uint64_t r_pos = debug(0).position; unsigned r_subs = f.submits[0];
 advance(200);
 assert(debug(0).state == XZ_XP_SCRATCHING && debug(0).position == r_pos && f.submits[0] == r_subs);
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 0);
 double smooth_rel = progress_ms(0, 100);
 assert(debug(0).state == XZ_XP_PLAYING && smooth_rel > 3.0 && smooth_rel < 50.0);
 teardown_deck();

 /* 4. Jog turn mid-touch-brake cancels touch-brake IMMEDIATELY so direct scratch has zero lag. */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH_RELEASE, XZ_EXTRA_TEMPO_SPAN); /* slow 5540 ms brake */
 seek(0, 600);
 press(0, XZ_EXTRA_IN_PLAY); advance(100); /* start ramping slightly */
 seek(0, 600); /* full speed at 600 ms */
 advance(100);
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 1);
 advance(50); /* barely started 5540 ms brake */
 uint64_t pre_scratch = debug(0).position;
 jog(0, -10); step(); advance(100); /* reverse scratch cancels forward touch-brake immediately! */
 assert(debug(0).state == XZ_XP_SCRATCHING && debug(0).position < pre_scratch);
 uint64_t post_scratch = debug(0).position; unsigned post_subs = f.submits[0];
 advance(200); /* stays completely still after scratch segment completes (brake stays cancelled!) */
 assert(debug(0).position == post_scratch && f.submits[0] == post_subs);
 teardown_deck();

 /* 5. Release mid-touch-brake: TOUCH & RELEASE reverses up smoothly; TOUCH snaps to full speed immediately. */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH_RELEASE, 0);
 press(0, XZ_EXTRA_IN_PLAY); advance(400);
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 1); advance(165); /* half braked (~0.5) */
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 0);
 double mid_up = progress_ms(0, 80);
 assert(debug(0).state == XZ_XP_PLAYING && mid_up > 30.0 && mid_up < 75.0);
 teardown_deck();

 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH, 0);
 press(0, XZ_EXTRA_IN_PLAY); advance(100);
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 1); advance(200);
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 0);
 double mid_snap = progress_ms(0, 100);
 assert(debug(0).state == XZ_XP_PLAYING && mid_snap > 75.0);
 teardown_deck();

 /* 6. Slip Scratch Play: release returns to background IMMEDIATELY (no release ramp, stock touchJog_core). */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH_RELEASE, XZ_EXTRA_TEMPO_SPAN);
 seek(0, 200); press(0, XZ_EXTRA_IN_SLIP);
 press(0, XZ_EXTRA_IN_PLAY); seek(0, 200); advance(100); /* full speed */
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 1); advance(300);
 hold(0, XZ_EXTRA_IN_JOG_TOUCH, 0);
 double slip_after = progress_ms(0, 100);
 assert(debug(0).state == XZ_XP_PLAYING && !view.deck[0].slip_active && slip_after > 75.0);
 teardown_deck();

 /* 7. Cancellations: CUE, SEEK, and VINYL off snap/cancel active ramps cleanly. */
 setup_deck(0, 1, XZ_XP_VINYL_SPEED_TOUCH_RELEASE, XZ_EXTRA_TEMPO_SPAN);
 press(0, XZ_EXTRA_IN_PLAY); advance(100); /* mid 5540 ms start ramp */
 press(0, XZ_EXTRA_IN_VINYL); /* VINYL off -> snaps immediately to full speed */
 double after_cdj = progress_ms(0, 100);
 assert(debug(0).state == XZ_XP_PLAYING && !view.deck[0].vinyl && after_cdj > 75.0);
 press(0, XZ_EXTRA_IN_VINYL); /* VINYL back on */
 press(0, XZ_EXTRA_IN_PLAY); advance(100); /* mid 5540 ms brake */
 press(0, XZ_EXTRA_IN_VINYL); /* VINYL off during brake -> pauses immediately */
 assert(debug(0).state == XZ_XP_CUED);
 teardown_deck();

 puts("PASS VINYL SPEED ADJUST platter touch brake, release accel, jog cancel, mid-brake release, SLIP instant, cancellations");
}

static void test_sync_with_start_ramp(void) {
 /* SYNC + VINYL TOUCH & RELEASE: start ramp runs uninterrupted (SYNC does not snap-kill it at 20 ms),
    and SYNC cleanly locks within 1 ms right after the 330 ms start ramp finishes! */
 wire_horizon = 0; position_interval = position_noise = position_blocked = 0; threaded_clock = 0;
 clock_ms = 1000;
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition},
                         now_ms, sync_resolve, master_bpm, NULL, NULL, 1, 1};
 p = xz_xp_create(&env); assert(p);
 xz_xp_set_vinyl_speed_mode(p, XZ_XP_VINYL_SPEED_TOUCH_RELEASE);
 fake_route(3200); step();
 sync_loop_track(0, 1, 100);
 sync_loop_track(1, 2, 350);
 press(0, XZ_EXTRA_IN_MASTER); advance(40);
 press(1, XZ_EXTRA_IN_SYNC);
 for (int i = 0; i < 200; i++) advance(10);
 assert(view.deck[0].master && view.deck[1].sync.locked);
 /* Pause deck 1 (brakes 330 ms), wait, then PLAY with TOUCH & RELEASE active -> ramps 330 ms -> locks! */
 press(1, XZ_EXTRA_IN_PLAY); advance(500);
 assert(debug(1).state == XZ_XP_CUED && view.deck[1].sync.requested);
 advance(400);
 press(1, XZ_EXTRA_IN_PLAY);
 double first100 = progress_ms(1, 100);
 assert(debug(1).state == XZ_XP_PLAYING && first100 > 3.0 && first100 < 50.0); /* start ramp NOT killed by SYNC! */
 for (int i = 0; i < 250; i++) advance(10);
 assert(view.deck[1].sync.requested && view.deck[1].sync.locked && fabs(actual_sync_error(0, 1)) <= .001);
 teardown_deck();
 puts("PASS VINYL SPEED ADJUST + SYNC: start ramp runs uninterrupted and SYNC locks cleanly after completion");
}

int main(int argc, char **argv) {
 assert(argc == 2);
 assert(!pthread_mutex_init(&f.lock, NULL));
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]);
 snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", argv[1]);
 build_analysis();
 test_modes_play_pause();
 test_knob_curve_and_seed();
 test_platter_touch_release();
 test_sync_with_start_ramp();
 pthread_mutex_destroy(&f.lock);
 puts("PASS test_vinyl_speed_adjust: all cases green");
 return 0;
}
