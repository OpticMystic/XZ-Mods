/* SPDX-License-Identifier: MIT */
/* Check points: the room goes quiet, both decks prove they still load and play, then every stick is stopped and taken
   out, and what the mods still hold is compared with the first time the room was that empty. */
struct held { int fds, threads; size_t heap; unsigned orders; struct xz_ram_usage ram; struct xz_stem_pool_status pool; char names[96][120]; };
static size_t heap_now(void) { return __sanitizer_get_current_allocated_bytes ? __sanitizer_get_current_allocated_bytes() : mallinfo2().uordblks; }
static int entries(const char *path, struct held *h) {
 DIR *dir = opendir(path); CHECK(dir); int n = 0;
 for (struct dirent *e; (e = readdir(dir));) {
  if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
  if (h && n < 96) {
   char link[300]; snprintf(link, sizeof link, "%s/%s", path, e->d_name);
   ssize_t got = readlink(link, h->names[n], sizeof h->names[0] - 1); h->names[n][got > 0 ? got : 0] = 0;
  }
  n++;
 }
 closedir(dir);
 return n - (h != NULL); /* the directory itself */
}
static void measure(struct held *h) {
 memset(h, 0, sizeof *h);
 h->fds = entries("/proc/self/fd", h); h->threads = entries("/proc/self/task", NULL); h->heap = heap_now(); h->orders = xz_extra_order_live();
 xz_ram_usage(&h->ram); xz_stem_pool_status(&h->pool);
}
static void show(const char *when, const struct held *h) {
 printf("  %-14s %3d files %3d threads %8zu KiB heap %u orders  RAM copies %llu+%llu MiB, assets %llu MiB, stem segments %u (%u lost)\n", when, h->fds, h->threads, h->heap >> 10,
        h->orders, (unsigned long long)(h->ram.original_held >> 20), (unsigned long long)(h->ram.original_pending >> 20), (unsigned long long)((h->ram.assets_held + h->ram.assets_pending) >> 20), h->pool.mapped, h->pool.lost);
 fflush(stdout);
}
#define UNTIL(ms, condition, ...) do { uint32_t from_ = gig_ms(); while (!(condition)) { if (gig_ms() - from_ > (ms)) FAIL(__VA_ARGS__); gig_nap(20); } } while (0)

static void sound_check(void) {
 struct xz_extra_decks s; struct gig_shell_view v;
 UNTIL(30000, xz_extra_decks_route().route_up, "the CH3/CH4 route did not come back");
 UNTIL(60000, (gig_shell_view(&v), v.ready >= 3 && !v.loading), "the libraries did not come back: %d ready, %d loading", v.ready, v.loading);
 for (int d = 0; d < 2; d++) {
  /* The last USB STOP of the plan may be a moment old: the shell can still list a stick that takes no load any more. */
  uint32_t id; int done = 0;
  for (uint32_t since = gig_ms(); !done && gig_ms() - since < 10000; gig_nap(done ? 0 : 100)) { int source = pick_track(&id); done = source && load_track(d, source, id); }
  if (!done) FAIL("DECK %d takes no load in a quiet room", d + 3);
  xz_extra_decks_snapshot(&s);
  if (s.deck[d].reverse) tap(d, XZ_EXTRA_IN_REVERSE, 0, 0, 10);
  if (s.deck[d].loop.active) tap(d, XZ_EXTRA_IN_RELOOP, 0, 0, 10);
  send(d, XZ_EXTRA_IN_SEEK, 1, 0, 2000); gig_nap(200);
  xz_extra_decks_snapshot(&s); if (!s.deck[d].playing) tap(d, XZ_EXTRA_IN_PLAY, 0, 0, 10);
  int32_t at = 0; uint32_t from = gig_ms();
  UNTIL(10000, (picture(&s), s.deck[d].playing), "DECK %d does not play: elapsed %d, contact %d, held %d, notice \"%s\"", d + 3, s.deck[d].elapsed_ms, s.deck[d].platter_contact, s.deck[d].held_playing, s.notice);
  at = s.deck[d].elapsed_ms;
  /* The plan may have left the deck near the bottom of WIDE: at -96 % ten seconds are 400 ms of the track, at -100 % it stands. */
  UNTIL(10000, (picture(&s), abs(s.deck[d].elapsed_ms - at) > 380 * (10000 + s.deck[d].tempo_x100) / 10000 || s.deck[d].tempo_x100 <= -10000), "DECK %d plays on the spot at %d ms: contact %d, slip %d, tempo %d", d + 3, s.deck[d].elapsed_ms, s.deck[d].platter_contact, s.deck[d].slip_active, s.deck[d].tempo_x100);
  (void)from;
  if (s.deck[d].platter_contact || s.deck[d].cue_play || s.deck[d].scan_x10) FAIL("DECK %d keeps a control nobody holds: platter %d, cue %d, search %d", d + 3, s.deck[d].platter_contact, s.deck[d].cue_play, s.deck[d].scan_x10);
 }
}
static void empty_decks(void) { /* a track that plays from RAM stays after its stick went: give the copies up first */
 for (int d = 0; d < 2; d++) for (int i = 0; i < 200; i++) {
  struct xz_ram_status r; xz_extra_decks_ram_status((unsigned)d, &r);
  if (r.can_release) xz_extra_decks_ram_command((unsigned)d, XZ_RAM_RELEASE, &r.key);
  else if (r.copied && r.copied < r.bytes) xz_extra_decks_ram_command((unsigned)d, XZ_RAM_CANCEL, &r.key);
  else if (!r.retained_assets) break;
  gig_nap(20);
 }
}
static void check_point(struct held *h, const char *when) {
 __atomic_store_n(&pausing, 1, __ATOMIC_RELEASE);
 UNTIL(60000, __atomic_load_n(&parked, __ATOMIC_ACQUIRE) == operators, "an operator never finished: %d of %d", __atomic_load_n(&parked, __ATOMIC_ACQUIRE), operators);
 gig_rec_press(0); gig_cable(1);
 UNTIL(20000, !gig_recording(), "the recorder does not stop");
 UNTIL(60000, !busy_port(0) && !busy_port(1), "USB STOP does not end");
 all_in(); sound_check(); empty_decks();
 struct gig_shell_view v; UNTIL(30000, (gig_shell_view(&v), !v.eject), "an EJECT does not end");
 for (int port = 0; port < 2; port++) { gig_stock_stop_usb(port); UNTIL(60000, !busy_port(port), "USB STOP on USB %d does not end", port + 1); }
 for (int i = 0; i < GIG_STICKS; i++) CHECK(!gig_mounted(i));
 for (int d = 0; d < 2; d++) gig_stock_unload(d);
 char name[300] = "";
 UNTIL(20000, !gig_files_left(), "files of a stick that went are still open");
 UNTIL(20000, !gig_fds_under("/media", name, sizeof name), "%s is still open though no stick is in", name);
 UNTIL(30000, (gig_shell_view(&v), !v.ready && !v.loading && !v.lists && !v.order), "with no stick in: %d ready, %d loading, %d lists, %d load orders", v.ready, v.loading, v.lists, v.order);
 gig_nap(3500); /* what decks retire waits two seconds */
 measure(h); show(when, h);
}
static void compare(const struct held *first, const struct held *now, const char *when) {
 if (now->fds != first->fds) {
  for (int i = 0; i < now->fds && i < 96; i++) fprintf(stderr, "    %s\n", now->names[i]);
  FAIL("%s: %d open files, %d at the start", when, now->fds, first->fds);
 }
 if (now->threads > first->threads) FAIL("%s: %d threads, %d at the start", when, now->threads, first->threads);
 if (now->orders > first->orders + 2) FAIL("%s: %u load orders alive, %u at the start", when, now->orders, first->orders);
 if (now->pool.lost) FAIL("%s: %u stem segments lost", when, now->pool.lost);
 if (now->ram.original_pending || now->ram.assets_pending) FAIL("%s: RAM still promised: %llu + %llu bytes", when, (unsigned long long)now->ram.original_pending, (unsigned long long)now->ram.assets_pending);
}

/* ---- single stories the soak brought up or that need an exact order; each ends in PASS or FAIL ---- */
static int source_of(int stick) { /* the source number of a mounted stick once its library is in */
 struct gig_shell_view v; gig_shell_view(&v);
 for (int i = 0; i < 10; i++) if (v.tracks[i] == (int)gig_stick[stick].tracks && xz_extra_source_generation(i + 1)) return i + 1;
 return 0;
}
static void play_from_stick(int d, int stick, uint32_t id) { /* without a RAM copy: the deck reads the stick */
 int source = 0; UNTIL(20000, (source = source_of(stick)) != 0, "no library of stick %c", gig_stick[stick].name);
 CHECK(load_track(d, source, id));
 struct xz_ram_status r; xz_extra_decks_ram_status((unsigned)d, &r); xz_extra_decks_ram_command((unsigned)d, XZ_RAM_CANCEL, &r.key);
 tap(d, XZ_EXTRA_IN_PLAY, 0, 0, 5);
}
/* A loose stick drops, comes back, a deck loads from it, and it drops again, all within five seconds. */
static void story_loose_stick(void) {
 enum { STICK = 4 };
 gig_plug(STICK); play_from_stick(0, STICK, 21);
 gig_pull(STICK); uint32_t first = gig_ms();
 UNTIL(8000, !gig_files_left(), "the first pull left files open");
 gig_plug(STICK); play_from_stick(0, STICK, 21);
 uint32_t apart = gig_ms() - first;
 gig_pull(STICK);
 printf("  second pull %u ms after the first\n", apart);
 if (apart >= 5000) { puts("SKIPPED: this machine is too slow for the story"); fflush(stdout); _exit(77); }
 struct xz_extra_decks s; uint32_t from = gig_ms();
 UNTIL(4000, (xz_extra_decks_snapshot(&s), !gig_files_left()), "DECK 3 still holds a file of the pulled stick after %u ms (loaded %d)", gig_ms() - from, s.deck[0].loaded);
}
/* The first LOAD on DECK 3 from a large stick in CLASSIC, where no list of the shell's was opened: the export names the
   track's analysis, so nothing of the other 12,999 tracks is read for it. */
static void story_first_load(void) {
 enum { STICK = 0 }; struct gig_kernel_counts a, b; int source = 0;
 __atomic_store_n(&hold_interface, 1, __ATOMIC_RELEASE); __atomic_store_n(&wanted_modern, 0, __ATOMIC_RELEASE); gig_nap(300);
 gig_plug(STICK); UNTIL(60000, (source = source_of(STICK)) != 0, "no library of stick %c", gig_stick[STICK].name);
 gig_nap(500); gig_kernel_counts(&a); uint32_t from = gig_ms();
 CHECK(load_track(0, source, 21)); uint32_t took = gig_ms() - from;
 gig_kernel_counts(&b); struct xz_extra_decks s; xz_extra_decks_snapshot(&s);
 printf("  %u file reads, %u ms for the first load of %u tracks; grid of %u beats\n", b.freads - a.freads, took, gig_stick[STICK].tracks, s.deck[0].grid_count);
 if (!s.deck[0].grid_count) FAIL("the track came without its analysis");
 if (b.freads - a.freads > gig_stick[STICK].tracks / 4) FAIL("a first load reads %u files' worth of the stick", b.freads - a.freads);
}
static const struct { const char *name; void (*tell)(void); } stories[] = {{"loose-stick", story_loose_stick}, {"first-load", story_first_load}};

int main(int argc, char **argv) {
 CHECK(argc >= 2 && strlen(argv[1]) < 200); double hours = 4; const char *story = NULL;
 for (int i = 2; i + 1 < argc; i += 2) {
  if (!strcmp(argv[i], "--seconds")) seconds = (unsigned)atoi(argv[i + 1]);
  else if (!strcmp(argv[i], "--seed")) seed = (uint32_t)strtoul(argv[i + 1], NULL, 0);
  else if (!strcmp(argv[i], "--hours")) hours = atof(argv[i + 1]);
  else if (!strcmp(argv[i], "--story")) story = argv[i + 1];
  else FAIL("unknown option %s", argv[i]);
 }
 loud = getenv("GIG_LOG") != NULL; gig_speed = hours * 3600 / seconds; began = gig_ms();
 setenv("XZ_MODS_EXTRA_USB_NODE", "/dev/null", 1); setenv("XZ_MODS_TRACKLIST", "1", 1); setenv("XZ_MODS_SHELL_DEBUG", loud ? "1" : "0", 1);
 int fds = entries("/proc/self/fd", NULL);
 gig_kernel_start(argv[1]); gig_stock_start(); gig_shell_setup();
 CHECK(!xz_audio_start()); xz_audio_set_enabled(1);
 CHECK(!xz_extra_decks_start()); xz_extra_stems_set_enabled(1); xz_extra_decks_publish_sides(1, 1);
 CHECK(!xz_tracklist_start()); CHECK(!xz_shell_runtime_follow_interface(1));
 gig_stock_run();
 pthread_t room[3], staff[6]; static struct held first, now, base;
 __atomic_store_n(&running, 1, __ATOMIC_RELEASE);
 static void *(*const always[3])(void *) = {screen_main, owner_main, service_main};
 for (int i = 0; i < 3; i++) CHECK(!pthread_create(&room[i], NULL, always[i], NULL));
 if (story) {
  unsigned n = 0; while (n < sizeof stories / sizeof *stories && strcmp(stories[n].name, story)) n++;
  if (n == sizeof stories / sizeof *stories) FAIL("no story %s", story);
  UNTIL(10000, xz_extra_decks_route().route_up, "no route");
  stories[n].tell(); printf("PASS story %s\n", story); fflush(stdout); _exit(0); /* threads run on: nothing to weigh here */
 }
 all_in();
 static void *(*const crew[6])(void *) = {deck_main, deck_main, native_main, browse_main, usb_main, night_main};
 for (int i = 0; i < 6; i++) CHECK(!pthread_create(&staff[i], NULL, crew[i], (void *)(intptr_t)i));
 operators = 6;
 /* The first stretch warms every cache and lazily made thread; the growth is measured from its end. */
 enum { STRETCHES = 6 };
 for (int n = 0; n < STRETCHES; n++) {
  gig_nap(seconds * 1000u / STRETCHES);
  char when[40]; double at = (n + 1.) * hours / STRETCHES; snprintf(when, sizeof when, "%d:%02d h", (int)at, (int)(at * 60) % 60);
  check_point(&now, when);
  if (!n) { first = now; } else compare(&first, &now, when);
  if (n == 1) base = now;
  if (n + 1 < STRETCHES) { all_in(); __atomic_store_n(&pausing, 0, __ATOMIC_RELEASE); UNTIL(5000, !__atomic_load_n(&parked, __ATOMIC_ACQUIRE), "the crew does not go back to work"); }
 }
 long growth = (long)now.heap - (long)base.heap;
 printf("  heap growth over the last %d stretches: %ld KiB\n", STRETCHES - 2, growth / 1024);
 __atomic_store_n(&running, 0, __ATOMIC_RELEASE); __atomic_store_n(&pausing, 0, __ATOMIC_RELEASE);
 for (int i = 0; i < 6; i++) pthread_join(staff[i], NULL);
 for (int i = 0; i < 3; i++) pthread_join(room[i], NULL);
 struct gig_stock_counts s; gig_stock_counts(&s); struct gig_kernel_counts k; gig_kernel_counts(&k); struct xz_usb_release_counts r; xz_usb_release_counts(&r);
 gig_stock_stop();
 xz_shell_runtime_stop(); xz_extra_decks_stop(); xz_tracklist_stop(); xz_audio_stop(); gig_shell_after_stop();
 CHECK(!gig_transports()); gig_kernel_stop(); gig_stock_free();
 int left = entries("/proc/self/fd", &now); if (left + 1 != fds) { for (int i = 0; i <= left && i < 96; i++) fprintf(stderr, "    %s\n", now.names[i]); FAIL("%d files open after everything stopped, %d before", left + 1, fds); }
 printf("  decks 3/4: %u loads (%u ended by a pull or the cable, %u by a later load, %u not taken), %u control events, %u doubles/track search, %u stem moves, %u pictures checked\n",
        did.loads, did.loads_gone, did.loads_replaced, did.loads_refused, did.presses, did.doubles, did.stems, did.checks);
 printf("  UNLOAD: %u of a deck at rest, %u on the screen, %u pressed blindly\n", did.unloads, did.unload_taps, did.unloads_blind);
 printf("  decks 1/2: %u loads, %llu audio blocks; USB audio of decks 3/4: %llu s; route opened %u times\n", s.loads, (unsigned long long)s.audio_blocks, (unsigned long long)(s.usb_frames / 44100), s.transports);
 printf("  screen: %u frames, %u interface flips, %u CLASSIC pictures; %u keys and turns, %u touches, %u list runs, %u searches\n", did.frames, did.flips, did.classic, did.keys, did.touches, did.lists, did.searches);
 printf("  sticks: %u in, %u pulled, %u ejects asked, %u USB STOPs; %u clean unmounts, %u busy answers, %u by force; %u takeovers; %u reads and writes of a dead stick\n",
        k.plugs, k.pulls, did.ejects, s.stops, k.clean, k.busy, k.forced, s.takeovers, k.eio);
 printf("  MASTER REC: %u recordings, %u further files, %u lost with their stick\n", s.recordings, s.splits, s.rec_lost);
 if (growth > 512 * 1024) FAIL("the heap grew by %ld KiB between %s and the end", growth / 1024, "the second check point");
 if (k.forced) FAIL("%u sticks were still held when USB STOP gave up waiting", k.forced);
 unsigned least = seconds / 6;
 if (did.loads < least || !did.stems || !s.recordings || !did.pulls || !did.searches || !did.flips || !did.cables != (seconds < 60)) printf("  (a short run: not everything of the plan came up)\n");
 puts("PASS gig soak");
 return 0;
}
