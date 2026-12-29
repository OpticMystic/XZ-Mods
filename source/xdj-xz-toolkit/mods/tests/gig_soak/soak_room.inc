/* SPDX-License-Identifier: MIT */
/* Around the DJs: the screen in both interfaces, browsing and loading from it, the sticks, the recorder, the cable. */

/* ui_runtime.c's lock: everything the player asks of the shell from its UI and key threads runs under it. */
static pthread_mutex_t ui_lock = PTHREAD_MUTEX_INITIALIZER;
static int modern = 1, wanted_modern = 1; /* modern under ui_lock, wanted atomic */
static int theme(void) { return modern ? XZ_THEME_FLAGSHIP : 0; }
static int hold_interface; /* a story chose the interface; atomic */
static volatile uint32_t drawn; /* what CLASSIC's lanes read, so that the reads stay */

static void take_requests(void) { /* what ui_runtime.c does with the shell's requests */
 int kind, d, index, value; float amount;
 while (xz_shell_runtime_take_stem_mute(&d, &index, &value)) {
  struct xz_extra_stem_controls c;
  if (d >= 2 && xz_extra_stems_controls(d - 2, &c)) xz_extra_stems_set_mute(d - 2, c.generation, (unsigned)index, value);
 }
 while (xz_shell_runtime_take_ui_action(&kind, &d, &index, &amount)) {}
 (void)xz_shell_runtime_take_dj_pick(); (void)xz_shell_runtime_take_deck_view(); (void)xz_shell_runtime_take_ui_requests();
 if (xz_shell_runtime_mods_open()) { (void)xz_shell_runtime_take_mods_page(); xz_shell_runtime_close_mods(); }
 int key = xz_shell_runtime_take_stock_key(); if (key >= 0) xz_shell_runtime_stock_key_ran(key, 1);
}
static void draw_classic(void) { /* the lanes read the borrowed grid and columns while they hold them */
 struct xz_extra_decks s; struct xz_extra_analysis_hold hold = {0}; uint32_t sum = 0;
 xz_extra_decks_snapshot_held(&s, &hold);
 for (int i = 0; i < XZ_EXTRA_DECKS; i++) {
  for (uint32_t k = 0; s.deck[i].grid && k < s.deck[i].grid_count; k++) sum += (uint32_t)s.deck[i].grid[k].ms;
  for (uint32_t k = 0; s.deck[i].wave.columns && k < s.deck[i].wave.count; k += 5) sum += ((const unsigned char *)&s.deck[i].wave.columns[k])[0];
 }
 xz_extra_decks_release_analysis(&s, &hold); drawn = sum; DID(classic);
}
static void *screen_main(void *unused) {
 (void)unused; static uint16_t pixels[XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT]; struct xz_extra_decks s; uint32_t flip = 0; gig_thread_seed(4);
 while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
  picture(&s);
  __atomic_store_n(&soft_master, s.deck[0].master ? 0 : s.deck[1].master ? 1 : -1, __ATOMIC_RELEASE);
  int pause = __atomic_load_n(&pausing, __ATOMIC_ACQUIRE);
  if (__atomic_load_n(&hold_interface, __ATOMIC_ACQUIRE)) {}
  else if (pause) __atomic_store_n(&wanted_modern, 1, __ATOMIC_RELEASE);
  else if ((int32_t)(gig_ms() - flip) >= 0) { if (flip) { __atomic_store_n(&wanted_modern, !modern, __ATOMIC_RELEASE); DID(flips); } flip = gig_ms() + 2000 + gig_below(modern ? 12000 : 3000); }
  struct xz_shell_runtime_frame_input in; memset(&in, 0, sizeof in);
  pthread_mutex_lock(&ui_lock);
  int want = __atomic_load_n(&wanted_modern, __ATOMIC_ACQUIRE);
  if (want != modern) { modern = want; CHECK(!xz_shell_runtime_follow_interface(modern)); }
  in.eligible = 1; in.theme = theme(); in.browse_preview = 1; in.stems_known = 1; in.look_known = 1; in.ui_interface = modern;
  for (int d = 0; d < 2; d++) {
   struct xz_extra_stem_controls c;
   if (xz_extra_stems_controls(d, &c) && c.on_track) { in.stem_muted_known[d + 2] = 1; in.stem_muted[d + 2] = c.muted; in.stem_bypass[d + 2] = c.bypass; }
  }
  (void)xz_shell_runtime_frame(pixels, XZ_SHELL_WIDTH, &in); take_requests();
  pthread_mutex_unlock(&ui_lock);
  if (!modern) draw_classic();
  DID(frames); gig_nap(33);
 }
 return NULL;
}
static void *owner_main(void *unused) { /* stock's interface thread */
 (void)unused; gig_thread_seed(5);
 while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) { xz_shell_runtime_owner_tick(); gig_nap(8); }
 return NULL;
}
/* ---- the browser ---- */
static void key(enum gig_key code, unsigned channel, unsigned hold) {
 pthread_mutex_lock(&ui_lock); xz_shell_runtime_key(1, theme(), (uint16_t)code, channel, 0); pthread_mutex_unlock(&ui_lock);
 gig_nap(15);
 if (hold) { pthread_mutex_lock(&ui_lock); xz_shell_runtime_key(1, theme(), (uint16_t)code, channel, 1); pthread_mutex_unlock(&ui_lock); gig_nap(10); }
 pthread_mutex_lock(&ui_lock); xz_shell_runtime_key(1, theme(), (uint16_t)code, channel, 2); pthread_mutex_unlock(&ui_lock);
 DID(keys);
}
static void turn(int delta) { pthread_mutex_lock(&ui_lock); xz_shell_runtime_encoder_turn(1, theme(), delta); pthread_mutex_unlock(&ui_lock); DID(keys); }
static void push(void) {
 pthread_mutex_lock(&ui_lock); xz_shell_runtime_selector_push(1, theme(), 1); pthread_mutex_unlock(&ui_lock); gig_nap(20);
 pthread_mutex_lock(&ui_lock); xz_shell_runtime_selector_push(1, theme(), 3); pthread_mutex_unlock(&ui_lock); DID(keys);
}
static void touch(void) {
 int x = (int)gig_below(800), y = (int)gig_below(480), dy = gig_random() & 1 ? (int)gig_below(200) - 100 : 0;
 for (int i = 0; i <= 5; i++) {
  int at = y + dy * i / 5; at = at < 0 ? 0 : at > 479 ? 479 : at;
  pthread_mutex_lock(&ui_lock); xz_shell_runtime_touch(1, theme(), x, at, i < 5, 0); pthread_mutex_unlock(&ui_lock); gig_nap(6);
 }
 DID(touches);
}
static void touch_at(struct xz_shell_rect r) {
 for (int down = 1; down >= 0; down--) { pthread_mutex_lock(&ui_lock); xz_shell_runtime_touch(1, theme(), r.x + r.w / 2, r.y + r.h / 2, down, 0); pthread_mutex_unlock(&ui_lock); gig_nap(20); }
 DID(touches);
}
static void unload_on_screen(void) { /* INFO, the tab of deck 3 or 4, UNLOAD, UNLOAD NOW? */
 int d = (int)gig_below(2); struct xz_extra_decks s;
 for (int i = 0; i < 8 && gig_shell_screen() != XZ_SHELL_PLAY; i++) key(GIG_BACK, 0, 0);
 key(GIG_INFO, 0, 0);
 if (gig_shell_screen() != XZ_SHELL_INFO || pthread_mutex_trylock(&claim[d])) return;
 touch_at(xz_shell_info_rect(XZ_SHELL_INFO_R_TAB, 2 + d)); gig_nap(80);
 xz_extra_decks_snapshot(&s); int had = s.deck[d].loaded;
 touch_at(xz_shell_info_rect(XZ_SHELL_INFO_R_UNLOAD, 0)); gig_nap(40); touch_at(xz_shell_info_rect(XZ_SHELL_INFO_R_UNLOAD, 0)); gig_nap(150);
 xz_extra_decks_snapshot(&s); if (had && !s.deck[d].loaded) DID(unload_taps);
 pthread_mutex_unlock(&claim[d]);
}
static void *browse_main(void *unused) {
 (void)unused; gig_thread_seed(6);
 static const char *const words[] = {"n", "ne", "neo", "neon", "track", "deep river", "artist", "00", "zzzz", "gold mirror", "e", ""};
 static const enum gig_key plain[] = {GIG_BROWSE, GIG_TAG_LIST, GIG_INFO, GIG_MENU, GIG_SHORTCUT, GIG_USB1, GIG_USB2, GIG_BACK, GIG_BACK, GIG_TAG, GIG_FILTER};
 while (go_on()) {
  switch (gig_below(18)) {
  case 16: case 17: unload_on_screen(); break;
  case 0: case 1: { int step = gig_random() & 1 ? 1 : -1; for (unsigned i = 10 + gig_below(60); i--;) { turn(step * (int)(1 + gig_below(12))); gig_nap(3); } } break;
  case 2: case 3: push(); break;
  case 4: case 5: key(plain[gig_below(sizeof plain / sizeof *plain)], 0, gig_below(5) == 0); break;
  case 6: touch(); touch(); break;
  case 7: { struct gig_shell_view v; gig_shell_view(&v); gig_shell_list((int)gig_below(10), (int)gig_below(XZ_SHELL_CAT_COUNT), 0); DID(lists); } break;
  case 8: case 9: case 10: for (unsigned i = 5; i--;) { gig_shell_list(-1, -1, gig_random()); gig_nap(30); } DID(lists); break;
  case 11: case 12: key(GIG_BROWSE, 0, 1); for (unsigned i = 1 + gig_below(4); i--;) { gig_shell_search(words[gig_below(12)]); gig_nap(20 + gig_below(100)); DID(searches); } break;
  case 13: case 14: key(GIG_BROWSE, 0, 0); push(); push(); key(GIG_LOAD, 1 + gig_below(2), 0); break;
  default: { /* LOAD from the list to a software deck, as the switched side sends it */
   int d = (int)gig_below(2);
   if (pthread_mutex_trylock(&claim[d])) break;
   pthread_mutex_lock(&ui_lock); xz_shell_runtime_extra_load_key(1, theme(), d); pthread_mutex_unlock(&ui_lock);
   gig_nap(200); pthread_mutex_unlock(&claim[d]); }
  }
  gig_nap(20 + gig_below(120));
 }
 return NULL;
}
/* ---- sticks, recorder, cable ---- */
static void all_in(void) {
 gig_hub(1);
 for (int i = 0; i < GIG_STICKS; i++) if (i != 4 && !gig_mounted(i) && !(gig_stick[i].port == 1 && gig_mounted(4))) { gig_plug(i); DID(plugs); gig_nap(50); }
}
static int busy_port(int port) { return gig_stock_stopping(port); }
static void *usb_main(void *unused) {
 (void)unused; gig_thread_seed(7); uint32_t next = gig_ms() + 6000;
 while (go_on()) {
  gig_nap(40);
  if ((int32_t)(gig_ms() - next) < 0) continue;
  next = gig_ms() + 1500 + gig_below(5000);
  int i = (int)gig_below(GIG_STICKS), port = gig_stick[i].port;
  if (busy_port(port)) continue;
  if (!gig_mounted(i)) {
   if (port == 1 && gig_mounted(i == 4 ? 3 : 4)) continue; /* USB 2 has no hub: one stick */
   gig_plug(i); DID(plugs); continue;
  }
  switch (gig_below(6)) {
  case 0: case 1: case 2: { /* pulled; now and then back before anyone noticed, or two at once */
   int other = (i + 1) % 3, both = port == 0 && gig_below(4) == 0 && gig_mounted(other);
   gig_pull(i); DID(pulls); if (both) { gig_pull(other); DID(pulls); }
   if (gig_random() & 1) { gig_nap(gig_below(400)); gig_plug(i); DID(plugs); } } break;
  case 3: case 4: if (port == 0) { gig_shell_eject((int)gig_below(6)); DID(ejects); } break;
  default: gig_stock_stop_usb(port); DID(stops); for (int k = 0; k < 600 && busy_port(port); k++) gig_nap(20);
  }
 }
 return NULL;
}
static void *night_main(void *unused) { /* the recorder's button and the loopback cable */
 (void)unused; gig_thread_seed(8); uint32_t rec = gig_ms() + 3000, wire = gig_ms() + 15000;
 while (go_on()) {
  if ((int32_t)(gig_ms() - rec) >= 0) {
   if (!gig_recording()) { gig_rec_press(1); rec = gig_ms() + 4000 + gig_below(20000); }
   else if (gig_below(3) == 0) { gig_rec_track_mark(); rec = gig_ms() + 2000 + gig_below(6000); }
   else { gig_rec_press(0); rec = gig_ms() + 2000 + gig_below(6000); }
  }
  if ((int32_t)(gig_ms() - wire) >= 0) { gig_cable(0); DID(cables); gig_nap(100 + gig_below(600)); gig_cable(1); wire = gig_ms() + 15000 + gig_below(30000); }
  gig_nap(50);
 }
 return NULL;
}
static void *service_main(void *unused) { /* what the network service and the status port ask, twice a second */
 (void)unused; char text[8192]; struct xz_worker_load load[2]; gig_thread_seed(9);
 while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
  xz_recorder_ring_service();
  struct xz_rec_reading r = xz_recorder_reading(gig_ms()); (void)r;
  if (!xz_extra_stems_status_json(text, sizeof text) || !xz_tracklist_status_json(text, sizeof text) || !xz_recorder_status_json(text, sizeof text)) FAIL("a status document does not fit");
  for (unsigned d = 0; d < 2; d++) { struct xz_ram_status s; xz_extra_decks_ram_status(d, &s); }
  (void)xz_extra_decks_worker_load(load); (void)xz_extra_decks_route_status(); (void)xz_shell_runtime_screen();
  gig_nap(500);
 }
 return NULL;
}
