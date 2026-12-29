/* SPDX-License-Identifier: MIT */
/* The DJs: every control of decks 3/4 in any order, loads whose outcome is checked, decks 1/2 beside them. */
static int running;              /* atomic */
static int pausing, parked;      /* atomics: a check point asks the operators to finish what they do and wait */
static int operators;
static int go_on(void) {
 if (__atomic_load_n(&pausing, __ATOMIC_ACQUIRE)) {
  __atomic_add_fetch(&parked, 1, __ATOMIC_ACQ_REL);
  while (__atomic_load_n(&pausing, __ATOMIC_ACQUIRE)) gig_nap(5);
  __atomic_sub_fetch(&parked, 1, __ATOMIC_ACQ_REL);
 }
 return __atomic_load_n(&running, __ATOMIC_ACQUIRE);
}
static pthread_mutex_t claim[2] = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER}; /* who loads deck 3/4 now */

static int send(int d, enum xz_extra_input kind, int pressed, int shift, int value) {
 struct xz_extra_deck_event e; memset(&e, 0, sizeof e); e.deck = d; e.kind = kind; e.pressed = pressed; e.shift = shift;
 switch (kind) {
 case XZ_EXTRA_IN_JOG_TURN: e.jog.delta = value; break;
 case XZ_EXTRA_IN_TEMPO: case XZ_EXTRA_IN_VINYL_SPEED: e.tempo_position = value; break;
 case XZ_EXTRA_IN_SEEK: e.seek_ms = value; break;
 case XZ_EXTRA_IN_BEAT_JUMP: e.beats = value; break;
 default: e.hot_cue = value;
 }
 DID(presses);
 return xz_extra_deck_input(&e);
}
static void tap(int d, enum xz_extra_input kind, int shift, int value, unsigned hold) {
 send(d, kind, 1, shift, value); gig_nap(hold); send(d, kind, 0, shift, value);
}
static void hold_key(int d, enum xz_extra_input kind) { /* the press, stock's one-second hold report, the release */
 struct xz_extra_deck_event e; memset(&e, 0, sizeof e); e.deck = d; e.kind = kind; e.pressed = 1;
 xz_extra_deck_input(&e); gig_nap(20); e.held = 1; xz_extra_deck_input(&e); gig_nap(10); e.held = 0; e.pressed = 0; xz_extra_deck_input(&e); DID(presses);
}
static void jog(int d) {
 int hand = (int)gig_below(4), way = gig_random() & 1 ? 1 : -1;
 if (hand) send(d, XZ_EXTRA_IN_JOG_TOUCH, 1, 0, 0);
 for (unsigned i = 0, n = 5 + gig_below(25); i < n; i++) {
  send(d, XZ_EXTRA_IN_JOG_TURN, 1, 0, hand == 3 ? -(int)(90 + gig_below(200)) : way * (int)(1 + gig_below(30)) * (hand == 1 && i % 8 > 3 ? -1 : 1));
  gig_nap(4);
 }
 if (hand) send(d, XZ_EXTRA_IN_JOG_TOUCH, 0, 0, 0);
 if (hand == 3) for (int v = -80; v < 0; v += 8) { send(d, XZ_EXTRA_IN_JOG_TURN, 1, 0, v); gig_nap(6); } /* the backspin runs out by itself */
}
static void stems(int d) {
 struct xz_extra_stem_controls c;
 if (!xz_extra_stems_controls(d, &c) || !c.on_track) return;
 unsigned r = gig_below(3); DID(stems);
 switch (gig_below(4)) {
 case 0: xz_extra_stems_set_mute(d, c.generation, r, !((c.muted >> r) & 1u)); break;
 case 1: for (int i = 0; i <= 10; i++) { xz_extra_stems_set_level(d, c.generation, r, (float)i / 10); gig_nap(3); } break;
 case 2: xz_extra_stems_set_bypass(d, c.generation, !c.bypass); break;
 default: for (unsigned k = 0; k < 3; k++) xz_extra_stems_set_mute(d, c.generation, k, k != r);
 }
 if (xz_extra_stems_controls(d, &c)) for (unsigned k = 0; k < 3; k++) if (!(c.level[k] >= 0 && c.level[k] <= 2)) FAIL("DECK %d: stem %u at %f", d + 3, k, (double)c.level[k]);
}
/* UNLOAD: pressed blindly in whatever the deck does, or as a DJ does it, the deck brought to rest first. Then the track,
   its RAM copy and its stems are gone at once, unless the cable or another LOAD came in between. */
static void unload(int d) {
 struct xz_extra_decks s; struct xz_extra_deck_event e; memset(&e, 0, sizeof e); e.deck = d; e.kind = XZ_EXTRA_IN_UNLOAD; e.pressed = 1;
 if (!gig_below(3)) { xz_extra_deck_input(&e); DID(unloads_blind); return; }
 pthread_mutex_lock(&claim[d]);
 int still = 0;
 for (int i = 0; i < 60 && !still; i++) {
  picture(&s);
  if (!s.deck[d].loaded) break;
  switch (s.deck[d].unload) {
  case XZ_EXTRA_UNLOAD_READY: still = 1; continue;
  case XZ_EXTRA_UNLOAD_PLAYING: if (i % 8 == 0) tap(d, XZ_EXTRA_IN_PLAY, 0, 0, 10); break; /* a VINYL brake takes its time */
  case XZ_EXTRA_UNLOAD_SLIP: tap(d, XZ_EXTRA_IN_SLIP, 0, 0, 10); break;
  case XZ_EXTRA_UNLOAD_REV: tap(d, XZ_EXTRA_IN_REVERSE, 0, 0, 10); break;
  default: break;
  }
  gig_nap(60);
 }
 if (still) {
  uint32_t epoch = xz_extra_decks_epoch(), revision = e.unload_revision = s.deck[d].timeline.load_revision, from = gig_ms();
  if (xz_extra_deck_input(&e)) for (;; gig_nap(5)) {
   picture(&s);
   if (xz_extra_decks_epoch() != epoch || (s.deck[d].loaded && s.deck[d].timeline.load_revision != revision)) break;
   struct xz_extra_stem_controls c; struct xz_ram_status r; xz_extra_decks_ram_status((unsigned)d, &r);
   if (!s.deck[d].loaded && xz_extra_stems_controls(d, &c) && !c.on_track && !r.key.track_id && !r.retained_assets) { DID(unloads); break; }
   if (s.deck[d].unload == XZ_EXTRA_UNLOAD_LOADING) break; /* a touch on the list */
   if (gig_ms() - from > 5000) FAIL("DECK %d: UNLOAD %u ms ago, loaded %d (load %u of %u, unload %d), stems %d, RAM copy of track %u; notice \"%s\"", d + 3, gig_ms() - from, s.deck[d].loaded,
        s.deck[d].timeline.load_revision, revision, s.deck[d].unload, c.on_track, r.key.track_id, s.notice);
  }
 }
 pthread_mutex_unlock(&claim[d]);
}
static void press_something(int d) {
 static const int8_t beats[] = {1, 2, 4, 8, 16, -1, -2, -4, -8, -16};
 unsigned hold = 5 + gig_below(60);
 switch (gig_below(36)) {
 case 0: case 1: case 2: tap(d, XZ_EXTRA_IN_PLAY, 0, 0, hold); break;
 case 3: tap(d, XZ_EXTRA_IN_CUE, 0, 0, hold * 3); break;
 case 4: case 5: case 6: tap(d, XZ_EXTRA_IN_HOT_CUE, 0, (int)gig_below(8), hold); break;
 case 7: tap(d, XZ_EXTRA_IN_HOT_CUE, 1, (int)gig_below(8), hold); break;
 case 8: tap(d, XZ_EXTRA_IN_PAD_MODE, (int)gig_below(4) == 0, (int)gig_below(4), hold); break;
 case 9: tap(d, XZ_EXTRA_IN_LOOP_IN, 0, 0, hold); gig_nap(80 + gig_below(300)); tap(d, XZ_EXTRA_IN_LOOP_OUT, 0, 0, hold); break;
 case 10: tap(d, XZ_EXTRA_IN_LOOP_IN, 0, 0, hold * 4); break;
 case 11: tap(d, XZ_EXTRA_IN_LOOP_OUT, 0, 0, hold); break;
 case 12: tap(d, XZ_EXTRA_IN_RELOOP, 0, 0, hold); break;
 case 13: tap(d, XZ_EXTRA_IN_LOOP_4_8, (int)gig_below(2), 0, hold); break;
 case 14: for (unsigned i = 1 + gig_below(6); i--;) tap(d, gig_random() & 1 ? XZ_EXTRA_IN_LOOP_HALF : XZ_EXTRA_IN_LOOP_DOUBLE, 0, 0, 8); break;
 case 15: send(d, XZ_EXTRA_IN_BEAT_LOOP, 1, 0, (int)gig_below(8)); break;
 case 16: case 17: send(d, XZ_EXTRA_IN_BEAT_JUMP, 1, 0, beats[gig_below(sizeof beats)]); break;
 case 18: tap(d, XZ_EXTRA_IN_SLIP, 0, 0, hold); break;
 case 19: tap(d, XZ_EXTRA_IN_REVERSE, 0, 0, hold); break;
 case 20: tap(d, XZ_EXTRA_IN_VINYL, 0, 0, hold); send(d, XZ_EXTRA_IN_VINYL_SPEED, 1, 0, (int)gig_below(20001) - 10000); break;
 case 21: case 22: case 23: jog(d); break;
 case 24: send(d, XZ_EXTRA_IN_SEEK, 1, 0, (int)gig_below(24000)); break;
 case 25: { int from = (int)gig_below(20001) - 10000, to = (int)gig_below(20001) - 10000;
  for (int i = 0; i <= 20; i++) { send(d, XZ_EXTRA_IN_TEMPO, 1, 0, from + (to - from) * i / 20); gig_nap(4); } } break;
 case 26: tap(d, gig_random() & 1 ? XZ_EXTRA_IN_TEMPO_RANGE : XZ_EXTRA_IN_TEMPO_RESET, 0, 0, hold); break;
 case 27: tap(d, XZ_EXTRA_IN_MASTER_TEMPO, 0, 0, hold); break;
 case 28: tap(d, XZ_EXTRA_IN_SYNC, 0, 0, hold); break;
 case 29: tap(d, XZ_EXTRA_IN_MASTER, 0, 0, hold); break;
 case 30: tap(d, gig_random() & 1 ? XZ_EXTRA_IN_QUANTIZE : XZ_EXTRA_IN_TIME_MODE, (int)gig_below(2), 0, hold); break;
 case 31: if (gig_random() & 1) hold_key(d, XZ_EXTRA_IN_AUTO_CUE); else tap(d, XZ_EXTRA_IN_SEARCH, 0, (int)gig_below(2), hold * 5); break;
 case 32: tap(d, gig_random() & 3 ? XZ_EXTRA_IN_MEMORY : XZ_EXTRA_IN_MEMORY_DELETE, 0, 0, hold); break;
 case 33: case 34: unload(d); break;
 default: stems(d); stems(d);
 }
}
/* One load, and what became of it. While its stick stays and the cable is in, it must end on the deck, unless another
   LOAD (a touch on the list) came after it; a refusal then is a fault of the mods, and so is a load that just vanishes. */
static int load_track(int d, int source, uint32_t id) {
 uint64_t generation = xz_extra_source_generation(source);
 if (!generation) return 0;
 struct xz_extra_decks s; struct xz_extra_deck_event e; memset(&e, 0, sizeof e);
 e.deck = d; e.kind = XZ_EXTRA_IN_LOAD; e.pressed = 1; e.load.source = source; e.load.track_id = id; e.load.media_generation = generation;
 xz_extra_decks_snapshot(&s); uint32_t before = s.deck[d].timeline.load_revision, epoch = xz_extra_decks_epoch(), said = s.notice_seq, old = s.deck[d].track_id;
 char refused[64] = "";
 if (!xz_extra_deck_input(&e)) { DID(loads_refused); return 0; }
 for (uint32_t from = gig_ms();; gig_nap(10)) {
  picture(&s);
  if (s.deck[d].loaded && s.deck[d].source == source && s.deck[d].track_id == id && s.deck[d].timeline.load_revision != before) { DID(loads); return 1; }
  if (xz_extra_source_generation(source) != generation || xz_extra_decks_epoch() != epoch) { DID(loads_gone); return 0; }
  if (s.notice_seq != said) { said = s.notice_seq; if (strstr(s.notice, "REFUSED") || strstr(s.notice, "CANNOT") || strstr(s.notice, "NOT FOUND")) snprintf(refused, sizeof refused, "%s", s.notice); }
  if (s.deck[d].loaded && s.deck[d].timeline.load_revision != before && gig_ms() - from > 500) { DID(loads_replaced); return 0; }
  if (gig_ms() - from > (refused[0] ? 3000u : 40000u))
   FAIL("DECK %d: track %u of source %d asked for %u ms ago did not come: refused \"%s\", the deck holds %u (before: %u) of source %d, load %u (before: %u)", d + 3, id, source, gig_ms() - from,
        refused, s.deck[d].track_id, old, s.deck[d].source, s.deck[d].timeline.load_revision, before);
 }
}
static int pick_track(uint32_t *id) { /* a source with an export, a track of it; four in ten have stems */
 struct gig_shell_view v; gig_shell_view(&v);
 int source = 0, n = 0;
 for (int i = 0; i < 10; i++) if (v.tracks[i] >= 400 && !gig_below((uint32_t)++n)) source = i + 1;
 if (!source) return 0;
 uint32_t t = 1 + gig_below((uint32_t)v.tracks[source - 1] - 200), stem = gig_below(10) < 4;
 while (stem && t * 37 % 100 >= 10) t++;
 *id = t;
 return source;
}
static void *deck_main(void *arg) {
 int d = (int)(intptr_t)arg; uint32_t next = 0; gig_thread_seed(1u + (uint32_t)d);
 while (go_on()) {
  if ((int32_t)(gig_ms() - next) >= 0) {
   uint32_t id; int source = pick_track(&id);
   pthread_mutex_lock(&claim[d]);
   if (source && load_track(d, source, id) && gig_below(4)) tap(d, XZ_EXTRA_IN_PLAY, 0, 0, 10);
   pthread_mutex_unlock(&claim[d]);
   next = gig_ms() + 1500 + gig_below(4500);
  } else if (!gig_below(60)) { /* these change the track by themselves */
   pthread_mutex_lock(&claim[d]);
   tap(d, gig_below(3) ? XZ_EXTRA_IN_INSTANT_DOUBLES : gig_random() & 1 ? XZ_EXTRA_IN_TRACK_NEXT : XZ_EXTRA_IN_TRACK_PREV, 0, 0, 10);
   DID(doubles); gig_nap(150);
   pthread_mutex_unlock(&claim[d]);
  } else press_something(d);
  struct xz_extra_decks s; picture(&s);
  gig_nap(10 + gig_below(90));
 }
 return NULL;
}
static void *native_main(void *unused) { /* decks 1/2 on stock's own controls, with the mods' stems and doubles */
 (void)unused; gig_thread_seed(3);
 while (go_on()) {
  int d = (int)gig_below(2); struct xz_audio_status s;
  switch (gig_below(8)) {
  case 0: gig_stock_press(d); break;
  case 1: { int32_t ms = (int32_t)gig_below(23000); gig_stock_seek(d, ms); xz_audio_hint_position(d, ms * 441 / 10); } break;
  case 2: gig_stock_master(d); xz_extra_decks_native_master_selected((unsigned)d); break;
  case 3: case 4: case 5:
   if (!xz_audio_get_status(d, &s) && s.generation) {
    float level[4] = {(float)gig_below(3) / 2, (float)gig_below(3) / 2, (float)gig_below(3) / 2, 1};
    xz_audio_set_levels4_for_generation(d, s.generation, level); DID(stems);
   }
   break;
  case 6: xz_shell_runtime_double(d); DID(doubles); break;
  default: gig_stock_cue(d, gig_below(9), gig_below(4) ? (int32_t)gig_below(20000) * 441 / 10 : -1);
  }
  gig_nap(60 + gig_below(200));
 }
 return NULL;
}
