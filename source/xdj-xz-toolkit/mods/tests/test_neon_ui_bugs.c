/* SPDX-License-Identifier: MIT */
/* Regression tests for:
 * - Bug 7: CLASSIC play_key keeps xz_mods_visible_v1() == 0 (never triggers composite_frame blackout),
 *          preserves non-black stock play screen pixels outside overlay bounds, and marks overlay rect.
 * - Bug 8: Opening Key Setup (XZ_UI_KEY_CHECK / XZ_UI_UNAVAILABLE) from inside MODS closes MODS,
 *          paints play_key (painted_revision > 0), and never deadlocks encoder/touches (or refuses cleanly over VJ takeover).
 * - Bug 9: Holding MENU (0x20b, op == 1) in CLASSIC during built-in games (Rhythm Lab, Glyph Run,
 *          Wave Rider, Beat Arcade) exits the game and releases jogs/CUE/pads/encoder/touch. */
#define _POSIX_C_SOURCE 200809L
#ifdef NDEBUG
#error UI regression tests require active assertions
#endif
#define XZ_RHYTHM_LAB_RUNTIME_TEST 1
#define XZ_WAVE_RIDER_RUNTIME_TEST 1
#define main controls_original_main
#include "../ui/test_runtime_controls.c"
#undef main
#include "../ui/native_palette.h"

static int mock_rhythm_lab_open;
void xz_rhythm_lab_open(uint32_t now) { (void)now; mock_rhythm_lab_open = 1; }
void xz_rhythm_lab_open_glyph(uint32_t now) { (void)now; mock_rhythm_lab_open = 1; }
void xz_rhythm_lab_close(void) { mock_rhythm_lab_open = 0; }
int xz_rhythm_lab_present(void) { return mock_rhythm_lab_open; }
int xz_rhythm_lab_leave_requested(void) { return 0; }
int xz_rhythm_lab_input(int deck, const void *e, uint32_t n) { (void)deck; (void)e; (void)n; return mock_rhythm_lab_open; }
int xz_rhythm_lab_touch(int x, int y, int d, uint32_t n) { (void)x; (void)y; (void)d; (void)n; return mock_rhythm_lab_open; }
int xz_rhythm_lab_draw(uint16_t *p, size_t n, size_t s, uint32_t t, struct xz_game_targets *g) { (void)p; (void)n; (void)s; (void)t; (void)g; return mock_rhythm_lab_open; }
void xz_rhythm_lab_back(uint32_t t) { (void)t; }
int xz_rhythm_lab_pad(int d, int p, unsigned *r, int *e) { (void)d; (void)p; (void)r; (void)e; return 0; }

static int mock_wave_rider_open;
void xz_wave_rider_open(uint32_t now) { (void)now; mock_wave_rider_open = 1; }
void xz_wave_rider_close(void) { mock_wave_rider_open = 0; }
int xz_wave_rider_present(void) { return mock_wave_rider_open; }
int xz_wave_rider_leave_requested(void) { return 0; }
int xz_wave_rider_input(int deck, const void *e, uint32_t n) { (void)deck; (void)e; (void)n; return mock_wave_rider_open; }
int xz_wave_rider_touch(int x, int y, int d, uint32_t n) { (void)x; (void)y; (void)d; (void)n; return mock_wave_rider_open; }
int xz_wave_rider_draw(uint16_t *p, size_t n, size_t s, uint32_t t, struct xz_game_targets *g) { (void)p; (void)n; (void)s; (void)t; (void)g; return mock_wave_rider_open; }
void xz_wave_rider_back(uint32_t t) { (void)t; }
int xz_wave_rider_pad(int d, int p, unsigned *r, int *e) { (void)d; (void)p; (void)r; (void)e; return 0; }

void xz_layered_wave_configure(int mode, const uint32_t rgb[3]) { (void)mode; (void)rgb; }
int xz_read_memory(uint32_t address, void *out, size_t n) {
 uint32_t value = 0;
 if (n == 4) {
  if (address == 0x3c6fc7c) value = 2; /* stock play scene */
  else if (address == 0x1c8a308) value = 0x200000;
  else if (address == 0x200040) value = 0x210000;
  else if (address == 0x200048) value = 2;
  else if (address == 0x210000) value = 0x220000;
  else if (address == 0x210004) value = 0x221000;
  else if (address == 0x220138) value = 0x230000;
  else if (address == 0x221138) value = 0x231000;
  else return -1;
  memcpy(out, &value, 4);
  return 0;
 }
 if (n == 1 && (address == 0x230026 || address == 0x231026)) {
  *(unsigned char *)out = address == 0x230026 ? 1 : 2;
  return 0;
 }
 return -1;
}

static int fake_mods_open;
int xz_shell_runtime_mods_open(void) { return fake_mods_open; }
static unsigned close_mods_calls;
void xz_shell_runtime_close_mods(void) { fake_mods_open = 0; close_mods_calls++; }
int xz_shell_runtime_frame(uint16_t *pixels, size_t stride, const struct xz_shell_runtime_frame_input *in) {
 if (!fake_shell_running || !fake_owns) return 0;
 (void)in;
 for (size_t i = 0; i < 480 * stride; i++) pixels[i] = 0x2124;
 return 1;
}

static unsigned char touch_solver[32];
static uint16_t screen[800 * 480];

static void setup_ui(int interface) {
 memset(touch_solver, 0, sizeof touch_solver);
 memset(&play_key, 0, sizeof play_key);
 play_key_visible = 0;
 play_key_dirty = 0;
 play_key_raw_down = 0;
 classic_keys.shown = 0;
 classic_key_visible = 0;
 fake_mods_open = 0;
 close_mods_calls = 0;
 fake_shell_running = fake_owns = (interface == XZ_UI_INTERFACE_MODERN);
 __atomic_store_n(&fb_takeover_active, 0, __ATOMIC_RELEASE);
 __atomic_store_n(&network_enabled, 0, __ATOMIC_RELEASE);
 __atomic_store_n(&network_connected, 0, __ATOMIC_RELEASE);
 rekordbox_reset(interface, XZ_REKORDBOX_MODS, XZ_REKORDBOX_STOCK);
 xz_ui_init(&ui);
 xz_ui_init(&inline_ui);
 started = key_available = 1;
 settings_readonly = 1;
 native_play = native_active = 1;
 native_four = -1;
 stock_touch = stock;
 stock_calls = 0;
 xz_native_touch_init(&touch, &ui, &model, apply, NULL);
 model.ui_interface = interface;
 interface_publish_locked();
 for (int d = 0; d < 2; d++) {
  model.deck[d].ready = XZ_UI_KEY | XZ_UI_KEYSYNC;
  fixture_key_valid[d] = 1;
  fixture_keys[d] = (struct xz_key_snapshot){.original = {d ? 9 : 0, 1}, .epoch = (uint32_t)(10 + d), .loaded = 1, .tempo_ratio = 1, .master_tempo = 1};
 }
}

static void send_menu_key(uint16_t code, unsigned char op) {
 unsigned char pkt[16];
 memset(pkt, 0, sizeof pkt);
 memcpy(pkt + 8, &code, 2);
 pkt[11] = op;
 menu_back_key_hook(NULL, pkt);
}

static void test_bug7_classic_play_key_no_blackout(void) {
 setup_ui(XZ_UI_INTERFACE_CLASSIC);
 const uint16_t stock_fill = 0x35ad;
 for (int i = 0; i < 800 * 480; i++) screen[i] = stock_fill;
 /* Prime first frame so overlay_before is initialized. */
 assert(xz_mods_render_v1(screen, 800, 480, 800, NULL) == 1);

 /* Open play_key in CLASSIC. */
 pthread_mutex_lock(&ui_mutex);
 play_key_open_locked(0);
 play_key_dirty = 1;
 __atomic_store_n(&play_key_visible, 1, __ATOMIC_RELEASE);
 pthread_mutex_unlock(&ui_mutex);

 /* CRITICAL (Bug 7): xz_mods_visible_v1() MUST stay 0 in CLASSIC so hooked_primary_flip
  * uses classic_primary_flip over stock's live backbuffer instead of composite_for_present
  * over black vj_composite_frame! */
 assert(xz_mods_visible_v1() == 0);
 assert(xz_mods_full_frame_v1() == 0);

 for (int pass = 0; pass < 2; pass++) {
  for (int i = 0; i < 800 * 480; i++) screen[i] = stock_fill;
  assert(xz_mods_render_v1(screen, 800, 480, 800, NULL) == 1);
 }
 assert(play_key.painted_revision == play_key.revision && play_key.revision > 0);

 /* Stock play screen pixels outside badge (y >= 18) and outside play_key (124..743, 84..359)
  * MUST remain stock_fill (never blacked out to 0x0000!), while inside play_key is drawn! */
 assert(screen[400 * 800 + 50] == stock_fill);
 assert(screen[420 * 800 + 750] == stock_fill);
 assert(screen[50 * 800 + 400] == stock_fill);
 int modal_ink = 0;
 for (int y = XZ_PLAY_KEY_Y + 4; y < XZ_PLAY_KEY_Y + XZ_PLAY_KEY_H - 4; y++)
  for (int x = XZ_PLAY_KEY_X + 4; x < XZ_PLAY_KEY_X + XZ_PLAY_KEY_W - 4; x++)
   if (screen[y * 800 + x] != stock_fill) modal_ink++;
 assert(modal_ink > 1000);

 /* Overlay rects MUST cover play_key bounds so classic_primary_flip blits the modal! */
 struct xz_mods_rect rects[XZ_MODS_OVERLAY_RECTS];
 int n = xz_mods_overlay_rects_v1(rects, XZ_MODS_OVERLAY_RECTS);
 assert(n > 0);
 int covered_tl = 0, covered_br = 0;
 for (int i = 0; i < n; i++) {
  if (rects[i].x1 <= XZ_PLAY_KEY_X && rects[i].y1 <= XZ_PLAY_KEY_Y &&
      rects[i].x2 >= XZ_PLAY_KEY_X && rects[i].y2 >= XZ_PLAY_KEY_Y) covered_tl = 1;
  if (rects[i].x1 <= XZ_PLAY_KEY_X + XZ_PLAY_KEY_W - 1 && rects[i].y1 <= XZ_PLAY_KEY_Y + XZ_PLAY_KEY_H - 1 &&
      rects[i].x2 >= XZ_PLAY_KEY_X + XZ_PLAY_KEY_W - 1 && rects[i].y2 >= XZ_PLAY_KEY_Y + XZ_PLAY_KEY_H - 1) covered_br = 1;
 }
 assert(covered_tl && covered_br);
 puts("PASS Bug 7: CLASSIC play_key stays on classic_primary_flip, preserves stock screen, and reports overlay rect");
}

static void test_bug8_key_setup_from_mods_no_deadlock(void) {
 for (int interface = 0; interface < 2; interface++) {
  for (int via_unavail = 0; via_unavail < 2; via_unavail++) {
   setup_ui(interface);
   /* Open MODS panel (touch.visible == 1, visible == 1). */
   pthread_mutex_lock(&ui_mutex);
   mods_panel_open_locked();
   if (interface == XZ_UI_INTERFACE_MODERN) fake_mods_open = 1;
   assert(touch.visible == 1 && __atomic_load_n(&visible, __ATOMIC_ACQUIRE) == 1);

   struct xz_ui_action act = {
    .kind = via_unavail ? XZ_UI_UNAVAILABLE : XZ_UI_KEY_CHECK,
    .deck = 0,
    .index = via_unavail ? XZ_UI_KEY : 0,
   };
   apply(NULL, &act, 1);
   pthread_mutex_unlock(&ui_mutex);

   /* MODS must have closed so play_key is actually visible and paintable! */
   assert(touch.visible == 0 && __atomic_load_n(&visible, __ATOMIC_ACQUIRE) == 0);
   if (interface == XZ_UI_INTERFACE_MODERN) assert(!fake_mods_open && close_mods_calls == 1);
   assert(play_key.open == 1 && play_key.setup == 1);

   assert(xz_mods_render_v1(screen, 800, 480, 800, NULL) == 1);
   assert(play_key.painted_revision == play_key.revision && play_key.painted_revision > 0);

   /* BACK x2 (exit setup, then close modal) must cleanly dismiss play_key and restore touch/encoder! */
   send_menu_key(0x4208, 0); send_menu_key(0x4208, 2);
   send_menu_key(0x4208, 0); send_menu_key(0x4208, 2);
   assert(!play_key.open && !__atomic_load_n(&play_key_visible, __ATOMIC_ACQUIRE));
   if (interface == XZ_UI_INTERFACE_CLASSIC) {
    stock_calls = 0;
    contact(touch_solver, 400, 240, 1);
    contact(touch_solver, 400, 240, 0);
    assert(stock_calls == 2); /* center touches pass back to stock cleanly */
   }
  }
 }

 /* Over VJ.TOOLS takeover, tapping SET UP KEYS inside MODS must refuse cleanly instead of spawning invisible play_key. */
 setup_ui(XZ_UI_INTERFACE_CLASSIC);
 __atomic_store_n(&fb_takeover_active, 1, __ATOMIC_RELEASE);
 __atomic_store_n(&network_enabled, 1, __ATOMIC_RELEASE);
 __atomic_store_n(&network_connected, 1, __ATOMIC_RELEASE);
 pthread_mutex_lock(&ui_mutex);
 mods_panel_open_locked();
 struct xz_ui_action check_act = {.kind = XZ_UI_KEY_CHECK, .deck = 0};
 apply(NULL, &check_act, 1);
 assert(!play_key.open && !__atomic_load_n(&play_key_visible, __ATOMIC_ACQUIRE));
 assert(touch.visible == 1 && strstr(ui.notice, "VJ.TOOLS") != NULL);
 pthread_mutex_unlock(&ui_mutex);

 puts("PASS Bug 8: Key Setup from inside MODS closes MODS, paints play_key, never deadlocks input, and guards VJ takeover");
}

static void test_bug9_classic_menu_hold_exits_games(void) {
 const enum xz_ui_action_kind games[4] = {
  XZ_UI_RHYTHM_LAB_OPEN,
  XZ_UI_GLYPH_RUN_OPEN,
  XZ_UI_WAVE_RIDER_OPEN,
  XZ_UI_ARCADE_OPEN,
 };
 for (int i = 0; i < 4; i++) {
  setup_ui(XZ_UI_INTERFACE_CLASSIC);
  pthread_mutex_lock(&ui_mutex);
  mods_panel_open_locked();
  struct xz_ui_action open_game = {.kind = games[i]};
  apply(NULL, &open_game, 1);
  assert(game_locked() != GAME_NONE);
  assert(touch.visible == 1 && __atomic_load_n(&visible, __ATOMIC_ACQUIRE) == 1);
  assert(xz_ui_runtime_arcade_input_pending() == 1);
  pthread_mutex_unlock(&ui_mutex);

  /* Hold MENU (0x20b, operation 1) in CLASSIC to enter stock UTILITY. */
  send_menu_key(0x20b, 0);
  send_menu_key(0x20b, 1);
  send_menu_key(0x20b, 2);

  pthread_mutex_lock(&ui_mutex);
  assert(game_locked() == GAME_NONE);
  assert(!touch.visible && !__atomic_load_n(&visible, __ATOMIC_ACQUIRE));
  assert(!arcade_present && !xz_rhythm_lab_present() && !xz_wave_rider_present());
  assert(!arcade_opening_touch && !arcade.touch_down);
  pthread_mutex_unlock(&ui_mutex);
  assert(xz_ui_runtime_arcade_input_pending() == 0);

  /* Verify touches and physical keys are no longer hijacked by the closed game! */
  stock_calls = 0;
  contact(touch_solver, 400, 240, 1);
  contact(touch_solver, 400, 240, 0);
  assert(stock_calls == 2);
  unsigned char cue_pkt[16] = {0};
  uint16_t cue_code = 0x4103;
  memcpy(cue_pkt + 8, &cue_code, 2);
  cue_pkt[10] = 1;
  unsigned char self[64] = {0};
  self[0x26] = 1;
  assert(xz_ui_runtime_arcade_key(self, cue_pkt) == 0);
 }
 puts("PASS Bug 9: Holding MENU in CLASSIC during all 4 built-in games exits game and releases all DJ controls");
}

static void test_m3_classic_play_key_autoclose_repaint(void) {
 setup_ui(XZ_UI_INTERFACE_CLASSIC);
 const uint16_t stock_fill = 0x35ad;
 for (int i = 0; i < 800 * 480; i++) screen[i] = stock_fill;
 assert(xz_mods_render_v1(screen, 800, 480, 800, NULL) == 1);

 pthread_mutex_lock(&ui_mutex);
 play_key_open_locked(0);
 play_key.classic_side = 0;
 play_key.selected_deck = 0;
 play_key_dirty = 1;
 __atomic_store_n(&play_key_visible, 1, __ATOMIC_RELEASE);
 pthread_mutex_unlock(&ui_mutex);
 assert(xz_mods_render_v1(screen, 800, 480, 800, NULL) == 1);
 assert(play_key.open == 1 && __atomic_load_n(&play_key_visible, __ATOMIC_ACQUIRE) == 1);

 /* Invalidate CLASSIC side-0 binding (native_four = 0 without extra snapshot -> !play_key_source_valid_locked()):
  * auto-close MUST request stock repaint so no 620x276 modal residue remains! */
 fixture_repaints = 0;
 native_four = 0;
 for (int i = 0; i < 800 * 480; i++) screen[i] = stock_fill;
 assert(xz_mods_render_v1(screen, 800, 480, 800, NULL) == 1);
 assert(!play_key.open && !__atomic_load_n(&play_key_visible, __ATOMIC_ACQUIRE));
 assert(fixture_repaints >= 1);

 /* Subsequent CLASSIC frames with play_key already closed and invalid source must NOT spam stock repaints. */
 unsigned after_close = fixture_repaints;
 for (int frame = 0; frame < 4; frame++) {
  assert(xz_mods_render_v1(screen, 800, 480, 800, NULL) == 1);
 }
 assert(fixture_repaints == after_close);
 puts("PASS [M3]: CLASSIC play_key auto-close on invalid source requests stock repaint once without idle repaint spam");
}

int main(void) {
 setenv("XZ_MODS_GAMES", "1", 1);
 xz_games_decide();
 test_bug7_classic_play_key_no_blackout();
 test_bug8_key_setup_from_mods_no_deadlock();
 test_bug9_classic_menu_hold_exits_games();
 test_m3_classic_play_key_autoclose_repaint();
 return 0;
}
