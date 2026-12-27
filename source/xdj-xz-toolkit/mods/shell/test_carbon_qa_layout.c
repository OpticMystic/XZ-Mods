/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#error Shell acceptance requires active assertions
#endif
/* Cross-feature 800x480 MODERN UI layout & touch hit-test regression suite:
   1. 4-deck ZOOM/GRID vs Deck 4 ON AIR & title bar when half-height stem buttons are active
   2. Decks 3 & 4 ORIGINAL <key> vs VINYL ON/OFF non-overlap in left info column
   3. Beat FX red lane indicator on CH3 and CH4 in 4-deck mode
   4. Deck alert banner & CHOOSE TRACK button not overwritten or touch-stolen by stem rows
   5. 2-deck GRID edit buttons (RESET/SNAP/SHIFT) vs ZOOM/GRID & BELOW_FULL/OUTSIDE_FULL stem rows
   6. sh_needle_locked on Deck 3/4 released platter coast (d->needle_locked)
   7. 4-deck BROWSE touched LOAD chip preserving 28x28 artwork thumbnail + INFO pane ON DECK for Decks 3/4
   8. 4-deck quarter strip negative preroll time clearing BPM box + SOURCE DJ logo clearing BROWSING badge */
#include "four_deck_fixtures.h"
#include "shell_browse.h"
#include "shell_source.h"
#include "shell_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct fx_track track;
static uint16_t pixels[XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT];
static uint16_t other[XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT];

static uint16_t rgb565(uint32_t c) {
 return (uint16_t)(((c >> 8) & 0xf800u) | ((c >> 5) & 0x07e0u) | ((c >> 3) & 0x001fu));
}
static int count_color(const uint16_t *buf, struct xz_shell_rect r, uint32_t c) {
 uint16_t want = rgb565(c);
 int n = 0;
 for (int y = r.y; y < r.y + r.h; y++)
  for (int x = r.x; x < r.x + r.w; x++)
   n += buf[y * XZ_SHELL_WIDTH + x] == want;
 return n;
}
static size_t tap(struct xz_shell *u, const struct xz_shell_model *m, int x, int y, struct xz_shell_action out[XZ_SHELL_ACTIONS]) {
 size_t n = xz_shell_input(u, m, &(struct xz_shell_event){XZ_SHELL_TOUCH_DOWN, x, y, 0, 0, -1}, out);
 n += xz_shell_input(u, m, &(struct xz_shell_event){XZ_SHELL_TOUCH_UP, x, y, 0, 0, -1}, out + n);
 return n;
}

static void test_four_deck_zoom_on_air_and_stems(void) {
 struct xz_shell u;
 struct xz_shell_model m;
 struct xz_shell_action out[XZ_SHELL_ACTIONS];
 xz_shell_init(&u);
 fx_model_four_players(&m, &track);
 m.capabilities |= XZ_SHELL_CAP_STEM_MUTE | XZ_SHELL_CAP_STEM_GAIN | XZ_SHELL_CAP_STEM_BYPASS | XZ_SHELL_CAP_GRID;
 m.stems_known = 1; m.stems_on = 1; m.stem_layout_known = 1; m.stem_layout = XZ_SHELL_STEMS_BELOW_HALF;
 for (int d = 0; d < 4; d++) {
  m.deck[d].caps_off &= ~(uint32_t)(XZ_SHELL_CAP_STEM_MUTE | XZ_SHELL_CAP_STEM_GAIN | XZ_SHELL_CAP_STEM_BYPASS | XZ_SHELL_CAP_GRID);
  m.deck[d].known |= XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE) | XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN) |
                     XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_BYPASS) | XZ_SHELL_KNOWN(XZ_SHELL_F_ON_AIR);
  m.deck[d].on_air = 1;
  for (int s = 0; s < 3; s++) m.deck[d].stem_gain[s] = 100;
 }
 /* Render Deck 4 (lowest lane in 3-1-2-4 / 1-2-3-4: lane_y = 260) with ON AIR + half-height stems. */
 assert(xz_shell_render(&u, &m, pixels, XZ_SHELL_WIDTH));
 /* ZOOM/GRID stays above BYPASS's 44 px touch target at {716, 275, 82, 15}, and Deck 4 ON AIR shifts left to {669, 283, 43, 16} with zero overlap! */
 struct xz_shell_rect zoom_box = {716, 275, 82, 15};
 struct xz_shell_rect on_air_box = {669, 283, 43, 16};
 assert(count_color(pixels, on_air_box, SH_RED) > 350);
 assert(count_color(pixels, zoom_box, SH_RED) == 0);
 /* Tapping ZOOM/GRID when ON AIR is lit must toggle grid_mode, NOT toggle BYPASS. */
 u.deck = 3;
 assert(!u.grid_mode);
 size_t n = tap(&u, &m, 757, 282, out);
 assert(n == 0 && u.grid_mode == 1);
 u.grid_mode = 0;
 /* And BYPASS keeps its full 44 px touch target at y = 292..336. */
 n = tap(&u, &m, 750, 296, out);
 assert(n == 1 && out[0].kind == XZ_SHELL_ACT_STEM_BYPASS && out[0].deck == 3);
}

static void test_deck34_original_key_and_vinyl_no_overlap(void) {
 struct xz_shell u;
 struct xz_shell_model m;
 xz_shell_init(&u);
 fx_model_four_players(&m, &track);
 m.mods_settings_known = 1; m.key_feedback = 1;
 m.deck[2].known |= XZ_SHELL_KNOWN(XZ_SHELL_F_KEY) | XZ_SHELL_KNOWN(XZ_SHELL_F_KEY_ORIGINAL) | XZ_SHELL_KNOWN(XZ_SHELL_F_VINYL);
 m.deck[2].key = "Em";
 m.deck[2].key_original = "Am";
 m.deck[2].vinyl = 0;
 assert(xz_shell_render(&u, &m, pixels, XZ_SHELL_WIDTH));
 m.deck[2].vinyl = 1;
 assert(xz_shell_render(&u, &m, other, XZ_SHELL_WIDTH));
 struct xz_shell_model view;
 xz_shell_play_projection(&u, &m, &view);
 struct xz_shell_rect col = xz_shell_play_rect(&view, XZ_SHELL_R_INFO_COLUMN, 2);
 /* Left side [6, 52) holds "ORIG Am" / "ORIG 8A" and MUST NOT be overwritten when vinyl toggles 0 -> 1. */
 struct xz_shell_rect left_orig = {6, col.y + 63, 44, 12};
 struct xz_shell_rect right_vinyl = {56, col.y + 63, 36, 12};
 int left_diff = 0, right_diff = 0;
 for (int y = left_orig.y; y < left_orig.y + left_orig.h; y++) {
  for (int x = left_orig.x; x < left_orig.x + left_orig.w; x++)
   left_diff += pixels[y * XZ_SHELL_WIDTH + x] != other[y * XZ_SHELL_WIDTH + x];
  for (int x = right_vinyl.x; x < right_vinyl.x + right_vinyl.w; x++)
   right_diff += pixels[y * XZ_SHELL_WIDTH + x] != other[y * XZ_SHELL_WIDTH + x];
 }
 assert(left_diff == 0 && right_diff > 10);
}

static void test_fx_channels_3_and_4_and_needle_coast(void) {
 struct xz_shell u;
 struct xz_shell_model m;
 struct xz_shell_action out[XZ_SHELL_ACTIONS];
 xz_shell_init(&u);
 fx_model_four_players(&m, &track);
 m.fx.known = (1u << XZ_SHELL_FX_F_ON) | (1u << XZ_SHELL_FX_F_CHANNEL) | (1u << XZ_SHELL_FX_F_NAME);
 m.fx.on = 1; m.fx.name = "ECHO";
 for (int deck = 2; deck <= 3; deck++) {
  m.fx.channel = deck == 2 ? XZ_SHELL_FX_CH_3 : XZ_SHELL_FX_CH_4;
  assert(xz_shell_render(&u, &m, pixels, XZ_SHELL_WIDTH));
  struct xz_shell_model view;
  xz_shell_play_projection(&u, &m, &view);
  struct xz_shell_rect lane = xz_shell_play_rect(&view, XZ_SHELL_R_LANE, deck);
  struct xz_shell_rect edge = {lane.x, lane.y, 2, lane.h};
  assert(count_color(pixels, edge, SH_RED) == 2 * lane.h);
 }
 /* Deck 3/4 released platter coast: playing == 0, needle_locked == 1 must lock overview seek. */
 m.settings.needle_lock_known = 1; m.settings.needle_lock = 1;
 m.deck[2].playing = 0; m.deck[2].needle_locked = 1;
 assert(sh_needle_locked(&m, &m.deck[2]));
 struct xz_shell_model view;
 xz_shell_play_projection(&u, &m, &view);
 struct xz_shell_rect ov = xz_shell_play_rect(&view, XZ_SHELL_R_OVERVIEW, 2);
 u.deck = 2; u.notice = NULL;
 size_t n = tap(&u, &m, ov.x + ov.w / 2, ov.y + ov.h / 2, out);
 assert(n == 0 && u.notice != NULL);
}

static void test_alert_not_stolen_by_stems_and_two_deck_grid(void) {
 struct xz_shell u;
 struct xz_shell_model m;
 struct xz_shell_action out[XZ_SHELL_ACTIONS];
 xz_shell_init(&u);
 fx_model_four_players(&m, &track);
 m.capabilities |= XZ_SHELL_CAP_STEM_MUTE | XZ_SHELL_CAP_STEM_GAIN | XZ_SHELL_CAP_STEM_BYPASS | XZ_SHELL_CAP_BROWSE;
 struct xz_shell_browse_model alert_bm = { .screen = XZ_SHELL_BROWSE, .known = 1u << XZ_SHELL_BF_TOTAL };
 m.browse = &alert_bm;
 m.stems_known = 1; m.stems_on = 1; m.stem_layout_known = 1; m.stem_layout = XZ_SHELL_STEMS_BELOW_FULL;
 m.deck[3].caps_off = 0;
 m.deck[3].known |= XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE) | XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN) |
                    XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_BYPASS) | XZ_SHELL_KNOWN(XZ_SHELL_F_ALERT);
 m.deck[3].alert = (struct xz_shell_alert){XZ_SHELL_ALERT_EMERGENCY_LOOP, NULL, NULL};
 assert(xz_shell_render(&u, &m, pixels, XZ_SHELL_WIDTH));
 struct xz_shell_model view;
 xz_shell_play_projection(&u, &m, &view);
 struct xz_shell_rect btn = xz_shell_play_rect(&view, XZ_SHELL_R_ALERT_BUTTON, 3);
 /* Bottom rows of white CHOOSE TRACK button must not be overwritten by stem buttons. */
 struct xz_shell_rect bottom_strip = {btn.x + 4, btn.y + btn.h - 4, btn.w - 8, 3};
 assert(count_color(pixels, bottom_strip, SH_WHITE) == bottom_strip.w * bottom_strip.h);
 /* Tapping CHOOSE TRACK center must open BROWSE, never toggle BYPASS/stem mute. */
 size_t n = tap(&u, &m, btn.x + btn.w / 2, btn.y + btn.h / 2, out);
 assert(xz_shell_screen(&u) == XZ_SHELL_BROWSE);
 for (size_t i = 0; i < n; i++)
  assert(out[i].kind != XZ_SHELL_ACT_STEM_BYPASS && out[i].kind != XZ_SHELL_ACT_STEM_MUTE);

 /* 2-deck GRID edit with BELOW_FULL stems: tapping ZOOM/GRID exits grid_mode instead of hitting GRID SHIFT. */
 xz_shell_init(&u);
 fx_model_full(&m, &track);
 m.capabilities |= XZ_SHELL_CAP_STEM_MUTE | XZ_SHELL_CAP_STEM_GAIN | XZ_SHELL_CAP_STEM_BYPASS | XZ_SHELL_CAP_GRID | XZ_SHELL_CAP_GRID_EDIT;
 m.stems_known = 1; m.stems_on = 1; m.stem_layout_known = 1; m.stem_layout = XZ_SHELL_STEMS_BELOW_FULL;
 for (int d = 0; d < 2; d++)
  m.deck[d].known |= XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE) | XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_GAIN) | XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_BYPASS);
 u.deck = 1; u.grid_mode = 1;
 struct xz_shell_rect shift = xz_shell_play_rect(&m, XZ_SHELL_R_GRID_SHIFT, 1);
 struct xz_shell_rect zoom = xz_shell_play_rect(&m, XZ_SHELL_R_ZOOM, 0);
 assert(shift.x + shift.w <= zoom.x);
 n = tap(&u, &m, zoom.x + zoom.w / 2, zoom.y - 48 + zoom.h / 2, out);
 assert(n == 0 && !u.grid_mode);
}

static void test_browse_four_deck_load_chip_artwork_and_info_on_deck(void) {
 struct xz_shell u;
 struct xz_shell_model m;
 struct xz_shell_browse_model bm;
 struct xz_shell_browse_row rows[1];
 uint16_t thumb[28 * 28];
 for (int i = 0; i < 28 * 28; i++) thumb[i] = rgb565(0xff00ff);
 xz_shell_init(&u);
 xz_shell_browse_reset();
 fx_model_four_players(&m, &track);
 m.capabilities |= XZ_SHELL_CAP_BROWSE | XZ_SHELL_CAP_LOAD;
 m.browse_preview = 1;
 memset(&bm, 0, sizeof bm);
 memset(rows, 0, sizeof rows);
 bm.screen = XZ_SHELL_BROWSE;
 bm.known = (1u << XZ_SHELL_BF_TOTAL) | (1u << XZ_SHELL_BF_COLUMNS);
 bm.total = 1; bm.window_start = 0; bm.window_count = 1; bm.rows = rows;
 bm.column_count = 3;
 bm.columns[0] = XZ_SHELL_COL_TITLE; bm.columns[1] = XZ_SHELL_COL_BPM; bm.columns[2] = XZ_SHELL_COL_KEY;
 rows[0].kind = XZ_SHELL_ROW_TRACK;
 rows[0].id = 77;
 rows[0].known = (1u << XZ_SHELL_RF_TITLE) | (1u << XZ_SHELL_RF_ARTWORK) | (1u << XZ_SHELL_RF_ON_DECK) | (1u << XZ_SHELL_RF_BPM);
 rows[0].title = "Long Track Title In Narrow Info Split";
 rows[0].artwork = thumb; rows[0].artwork_side = 28;
 rows[0].on_deck = 1u << 2; /* Loaded on Deck 3 only! */
 rows[0].bpm_x100 = 12800;
 m.browse = &bm;
 struct xz_shell_action out[XZ_SHELL_ACTIONS];
 xz_shell_input(&u, &m, &(struct xz_shell_event){XZ_SHELL_KEY, 0, 0, 0, XZ_SHELL_KEY_BROWSE, -1}, out);
 u.panel.kind = XZ_SHELL_PANEL_INFO;
 /* Touch row 0 to pop up the 4-deck LOAD | 1 | 2 | 3 | 4 chip. */
 struct xz_shell_rect row0 = xz_shell_browse_rect(&u, &m, XZ_SHELL_BR_ROW, 0);
 tap(&u, &m, row0.x + 20, row0.y + 10, out);
 struct xz_shell_rect load0 = xz_shell_browse_rect(&u, &m, XZ_SHELL_BR_LOAD, 0);
 assert(load0.w > 0);
 assert(xz_shell_render(&u, &m, pixels, XZ_SHELL_WIDTH));
 /* All 28x28 magenta artwork pixels must remain intact (LOAD chip must stay right of thumbnail). */
 struct xz_shell_rect pane = xz_shell_browse_rect(&u, &m, XZ_SHELL_BR_INFO_PANE, 0);
 int magenta = count_color(pixels, (struct xz_shell_rect){row0.x, row0.y, load0.x - row0.x, row0.h}, 0xff00ff);
 assert(magenta == 28 * 28);
 /* Side INFO pane must draw Deck 3's blue badge on ON DECK row (not "NO"). */
 assert(count_color(pixels, pane, SH_BLUE) >= 40);
}

static void test_quarter_negative_preroll_and_source_logo(void) {
 struct xz_shell u;
 struct xz_shell_model m;
 struct xz_shell_action out[XZ_SHELL_ACTIONS];
 xz_shell_init(&u);
 fx_model_four_players(&m, &track);
 m.settings.known |= 1u << XZ_SHELL_SET_TIME_MODE;
 m.settings.time_mode = XZ_SHELL_TIME_ELAPSED;
 for (int d = 0; d < 4; d++) {
  m.deck[d].known |= XZ_SHELL_KNOWN(XZ_SHELL_F_TIME_MODE);
  m.deck[d].time_mode = XZ_SHELL_TIME_ELAPSED;
  m.deck[d].elapsed_ms = -2000;
  m.deck[d].elapsed_at_ms = 0;
 }
 memset(pixels, 0, sizeof pixels);
 struct xz_canvas c = {pixels, XZ_SHELL_WIDTH, XZ_SHELL_WIDTH, XZ_SHELL_HEIGHT, XZ_THEME_FLAGSHIP};
 assert(sh_deck_quarters(&u, &m, c, (struct xz_shell_rect){0, 0, XZ_SHELL_WIDTH, 60}));
 /* In each 200px quarter cell, BPM box left border is at col*200 + 143 (y = 4..56), with a clean gap at px-2..px-1! */
 for (int col = 0; col < 4; col++) {
  int px = col * 200 + 199 - 4 - 52;
  struct xz_shell_rect left_edge = {px, 4, 1, 53};
  int lit = count_color(pixels, left_edge, SH_WHITE) + count_color(pixels, left_edge, SH_RED);
  assert(lit == 53);
  assert(count_color(pixels, (struct xz_shell_rect){px - 2, 16, 2, 14}, SH_WHITE) == 0);
 }
 /* SOURCE screen: DJ logo must not paint over the BROWSING chip at (r.x+8, r.y+8, 63, 16). */
 struct xz_shell_source_model sm;
 memset(&sm, 0, sizeof sm);
 uint16_t logo[160 * 160];
 for (int i = 0; i < 160 * 160; i++) logo[i] = rgb565(0xff00ff);
 sm.current_known = 1; sm.current = XZ_SHELL_SRC_USB1;
 sm.device[0].known = (1u << XZ_SHELL_D_STATUS) | (1u << XZ_SHELL_D_COLOR);
 sm.device[0].status = XZ_SHELL_DEVICE_READY;
 sm.device[0].color = 0x102030;
 sm.device[0].logo = logo;
 m.source = &sm;
 xz_shell_init(&u);
 xz_shell_input(&u, &m, &(struct xz_shell_event){XZ_SHELL_KEY, 0, 0, 0, XZ_SHELL_KEY_SOURCE, -1}, out);
 assert(xz_shell_render(&u, &m, pixels, XZ_SHELL_WIDTH));
 struct xz_shell_rect r0 = xz_shell_source_rect(0);
 assert(count_color(pixels, (struct xz_shell_rect){r0.x + 8, r0.y + 8, 63, 16}, 0xff00ff) == 0);
}

int main(void) {
 fx_track_build(&track, 7);
 test_four_deck_zoom_on_air_and_stems();
 test_deck34_original_key_and_vinyl_no_overlap();
 test_fx_channels_3_and_4_and_needle_coast();
 test_alert_not_stolen_by_stems_and_two_deck_grid();
 test_browse_four_deck_load_chip_artwork_and_info_on_deck();
 test_quarter_negative_preroll_and_source_logo();
 puts("PASS Carbon QA MODERN 800x480 layout & touch regression tests");
 return 0;
}
