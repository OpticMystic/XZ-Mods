// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "extra_stems.h"
#include "audio/overcue.h"
#include "usb_release.h"
#include "xz_mutex.h"
#include "xz_thread.h"
#include "xz_wake.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#if defined(__linux__)
extern void xz_log(const char *) __attribute__((weak));
extern int xz_ram_track_load_busy(void) __attribute__((weak));
extern int xz_ram_track_load_window(void) __attribute__((weak));
extern int xz_usb_release_holder(const char *,unsigned (*)(void *,int,uint32_t),void *) __attribute__((weak));
extern void xz_usb_release_answer(int,int,uint32_t) __attribute__((weak));
extern enum xz_ur_part xz_usb_release_part(int,char [XZ_UR_POINT]) __attribute__((weak));
#else
static void (*xz_log)(const char *);
static int (*xz_ram_track_load_busy)(void);
static int (*xz_ram_track_load_window)(void);
static int (*xz_usb_release_holder)(const char *,unsigned (*)(void *,int,uint32_t),void *);
static void (*xz_usb_release_answer)(int,int,uint32_t);
static enum xz_ur_part (*xz_usb_release_part)(int,char [XZ_UR_POINT]);
#endif
#define DECKS XZ_EXTRA_DECKS
#define UNITY UINT32_C(0x3f800000)
#define DYING 4u

/* One offered track. Two per deck: the one on the deck and the one a load is about to commit. */
struct track {
 uint32_t token;               /* atomic; 0 free */
 struct xz_oc_stream *stream;  /* atomic; put there by the stem worker, taken off before it is closed */
 uint32_t level[XZ_XP_STEMS];  /* atomic float bits: what the deck worker mixes */
 /* under lock */
 char path[1024];
 uint32_t rate; uint64_t frames; int media;
 int tried;                    /* the worker opened it, or found there is nothing to open */
 enum xz_audio_state state;    /* while there is no stream */
 unsigned stems;               /* of the set on it: 3, or 4 */
 unsigned muted; float wanted[XZ_XP_STEMS]; int bypass;
 char error[160];
};
struct stem_deck {
 uint32_t committed;           /* atomic: the token of the track on the deck; the deck worker writes it */
 unsigned users;               /* atomic: deck worker (and a stick stop) between begin and end */
 struct track track[2];
 struct xz_oc_stream *dying[DYING]; /* under lock: off their track, waiting to be closed */
};
static struct stem_deck decks[DECKS];
static pthread_mutex_t lock = XZ_MUTEX_INITIALIZER;
static struct xz_wake changed;
static pthread_t worker;
static int running, enabled, created; /* atomics; created: lifecycle callers only */
static uint32_t tokens;

static void say(const char *text) { if (xz_log) xz_log(text); }
static void nap(unsigned ms) { struct timespec t = {0, (long)ms * 1000000L}; nanosleep(&t, NULL); }
static uint32_t load32(const uint32_t *p) { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }

/* ---- deck worker: real-time ---- */
static void commit(void *context, int deck, uint32_t token) {
 (void)context;
 __atomic_store_n(&decks[deck].committed, token, __ATOMIC_SEQ_CST);
 xz_wake_set(&changed);
}
static void begin(void *context, int deck, struct xz_xp_stem_block *b) {
 (void)context;
 struct stem_deck *d = &decks[deck];
 b->stream = NULL; b->active = 0;
 for (unsigned r = 0; r < XZ_XP_STEMS; r++) b->level[r] = 1;
 /* Count in first, then look: the worker takes a stream off its track before it waits for this count. */
 __atomic_fetch_add(&d->users, 1, __ATOMIC_SEQ_CST);
 uint32_t token = load32(&d->committed);
 for (unsigned i = 0; token && i < 2; i++) {
  struct track *t = &d->track[i];
  if (load32(&t->token) != token) continue;
  struct xz_oc_stream *s = __atomic_load_n(&t->stream, __ATOMIC_SEQ_CST);
  if (!s) break;
  int unity = 1;
  for (unsigned r = 0; r < XZ_XP_STEMS; r++) {
   uint32_t bits = __atomic_load_n(&t->level[r], __ATOMIC_RELAXED);
   unity &= bits == UNITY; memcpy(&b->level[r], &bits, 4);
  }
  b->stream = s; b->active = !unity || !xz_oc_stream_neutral(s);
  return;
 }
 __atomic_fetch_sub(&d->users, 1, __ATOMIC_SEQ_CST);
}
static void end(void *context, int deck, struct xz_xp_stem_block *b) {
 (void)context;
 if (b->stream) __atomic_fetch_sub(&decks[deck].users, 1, __ATOMIC_SEQ_CST);
 b->stream = NULL; b->active = 0;
}
static void mix(void *context, struct xz_xp_stem_block *b, float *pcm, size_t frames, int64_t first, const float level[XZ_XP_STEMS]) {
 (void)context;
 if (b->stream) (void)xz_oc_stream_mix4_trace(b->stream, pcm, frames, first, level, NULL);
}
static void hint(void *context, struct xz_xp_stem_block *b, int64_t frame, int playing, int64_t loop_in,
                 const int32_t *anchor, unsigned anchors) {
 (void)context;
 if (!b->stream) return;
 if (frame >= 0 && frame <= INT32_MAX) xz_oc_stream_position(b->stream, (int32_t)frame);
 xz_oc_stream_paused(b->stream, !playing);
 if (!b->active && frame >= 0 && frame <= INT32_MAX) xz_oc_stream_unmixed(b->stream, (int32_t)frame);
 xz_oc_stream_loop_start(b->stream, loop_in >= 0 && loop_in <= INT32_MAX ? (int32_t)loop_in : -1);
 if (anchor) xz_oc_stream_anchors(b->stream, anchor, anchors);
}

/* ---- stem worker and loader ---- */
static struct track *on_deck(struct stem_deck *d) { /* under lock: the committed track, or NULL */
 uint32_t token = load32(&d->committed);
 for (unsigned i = 0; token && i < 2; i++) if (load32(&d->track[i].token) == token) return &d->track[i];
 return NULL;
}
/* Under lock: the stem pool holds a deck whose stems are in use first (overcue.h), as audio/runtime.c publish_engaged
   tells it for decks 1 and 2. Without this decks 3 and 4 only ever asked for a store as an idle preload does, and a
   deck 1 or 2 that began to use its stems took theirs in the middle of a mix. */
static void engage(struct track *t) {
 struct xz_oc_stream *s = __atomic_load_n(&t->stream, __ATOMIC_SEQ_CST); /* not closed while it is on a track and this lock is held */
 int on = 0;
 for (unsigned r = 0; r < XZ_XP_STEMS; r++) on |= __atomic_load_n(&t->level[r], __ATOMIC_RELAXED) != UNITY;
 if (s) xz_oc_stream_engaged(s, on);
}
static void neutral(struct track *t) { /* under lock */
 t->muted = 0; t->bypass = 0;
 for (unsigned r = 0; r < XZ_XP_STEMS; r++) { t->wanted[r] = 1; __atomic_store_n(&t->level[r], UNITY, __ATOMIC_RELAXED); }
 engage(t);
}
/* Under lock: takes a track's stream off it. 0 when there is no room to park it. */
static int take_off(struct stem_deck *d, struct track *t) {
 if (!__atomic_load_n(&t->stream, __ATOMIC_SEQ_CST)) return 1;
 for (unsigned i = 0; i < DYING; i++) if (!d->dying[i]) {
  d->dying[i] = __atomic_exchange_n(&t->stream, NULL, __ATOMIC_SEQ_CST);
  return 1;
 }
 return 0;
}
static uint32_t prepare(void *context, int deck, const char *path, uint32_t rate, uint64_t frames, int media) {
 (void)context;
 struct stem_deck *d = &decks[deck];
 for (;;) {
  pthread_mutex_lock(&lock);
  struct track *t = on_deck(d) == &d->track[0] ? &d->track[1] : &d->track[0];
  if (take_off(d, t)) {
   if (!++tokens) ++tokens;
   uint32_t token = tokens;
   __atomic_store_n(&t->token, 0, __ATOMIC_SEQ_CST);
   snprintf(t->path, sizeof t->path, "%s", path);
   t->rate = rate; t->frames = frames; t->media = media; t->tried = 0; t->error[0] = 0; t->stems = 3;
   t->state = XZ_AUDIO_LOADING_TRACK; neutral(t);
   __atomic_store_n(&t->token, token, __ATOMIC_SEQ_CST);
   pthread_mutex_unlock(&lock);
   return token;
  }
  pthread_mutex_unlock(&lock);
  if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE)) return 0;
  xz_wake_set(&changed); nap(5); /* the worker closes one */
 }
}
static int outdated(const struct stem_deck *d, uint32_t token) {
 return !__atomic_load_n(&running, __ATOMIC_ACQUIRE) || !__atomic_load_n(&enabled, __ATOMIC_ACQUIRE) || load32(&d->committed) != token;
}

/* USB STOP or a pulled stick (usb_release.h), as audio/runtime.c does it for decks 1 and 2. */
static const char *const stick_prefix[2] = {"/media/usb1/", "/media/usb2/"};
static uint32_t stick_stops[2];
#define STOPS_KEPT 8u
static char stick_ring[2][STOPS_KEPT][XZ_UR_POINT];
static const char *stick_asked[2][STOPS_KEPT];
static int holder = -1;
static int stick_of(const char *path) {
 for (int i = 0; i < 2; i++) if (!strncmp(path, stick_prefix[i], strlen(stick_prefix[i]))) return i + 1;
 return 0;
}
static const char *stick_text(int slot, uint32_t begun) {
 char stick[XZ_UR_POINT];
 if (!xz_usb_release_part || xz_usb_release_part(slot, stick) == XZ_UR_PART_PORT) return stick_prefix[slot - 1];
 char *dst = stick_ring[slot - 1][begun % STOPS_KEPT];
 snprintf(dst, XZ_UR_POINT, "%s", stick);
 return dst;
}
static void let_go_answer(uint32_t token, int outcome, const char *why) {
 int slot = (int)((token >> 1) & 1u) + 1; uint32_t stop = token >> 2;
 char line[256];
 snprintf(line, sizeof line, "USB_RELEASE: stems of deck %u, USB %d: %s (%s)", (token & 1u) + 3u, slot,
          outcome == XZ_OC_GONE_KEPT ? "kept, the whole track is in RAM" : outcome == XZ_OC_GONE_ENDED ? "ended for this track" :
          outcome == XZ_OC_GONE_CLOSED ? "closed with the track" : "nothing to let go", why ? why : "");
 say(line);
 if (stop && xz_usb_release_answer) xz_usb_release_answer(holder, slot, stop);
}
static unsigned let_go(void *unused, int slot, uint32_t stop) {
 (void)unused;
 unsigned asked = 0;
 if (slot < 1 || slot > 2) return 0;
 uint32_t begun = __atomic_load_n(&stick_stops[slot - 1], __ATOMIC_RELAXED);
 const char *stick = stick_text(slot, begun);
 __atomic_store_n(&stick_asked[slot - 1][begun % STOPS_KEPT], stick, __ATOMIC_RELAXED);
 __atomic_store_n(&stick_stops[slot - 1], begun + 1u, __ATOMIC_RELEASE);
 xz_oc_index_cache_invalidate(stick);
 pthread_mutex_lock(&lock); /* no stream is closed while it is on a track or in dying[] and this is held */
 for (unsigned i = 0; i < DECKS; i++) {
  for (unsigned k = 0; k < 2; k++) {
   struct xz_oc_stream *s = __atomic_load_n(&decks[i].track[k].stream, __ATOMIC_SEQ_CST);
   if (!s) continue;
   xz_oc_stream_source_gone(s, stick, let_go_answer, stop << 2 | (uint32_t)(slot - 1) << 1 | i);
   asked++;
  }
  for (unsigned j = 0; j < DYING; j++) {
   struct xz_oc_stream *s = decks[i].dying[j];
   if (!s) continue;
   xz_oc_stream_source_gone(s, stick, let_go_answer, stop << 2 | (uint32_t)(slot - 1) << 1 | i);
   asked++;
  }
 }
 pthread_mutex_unlock(&lock);
 xz_wake_set(&changed);
 return asked;
}

/* Asked while an open reads the whole track to find its set by content. */
struct open_watch { struct stem_deck *deck; uint32_t token; };
static int open_outdated(void *context) { const struct open_watch *w = context; return outdated(w->deck, w->token); }
static void open_track(unsigned deck) {
 struct stem_deck *d = &decks[deck];
 char path[1024], error[160] = "", declared[4096];
 uint32_t token, rate; uint64_t frames; int media;
 pthread_mutex_lock(&lock);
 struct track *t = on_deck(d);
 if (!t || t->tried || !__atomic_load_n(&enabled, __ATOMIC_ACQUIRE)) { pthread_mutex_unlock(&lock); return; }
 token = t->token; rate = t->rate; frames = t->frames; media = t->media;
 memcpy(path, t->path, sizeof path);
 t->state = XZ_AUDIO_LOADING_TRACK;
 pthread_mutex_unlock(&lock);
 /* A loading track has the stick first. A set the catalog names by this path then opens at once, and the RAM copies
    of the tracks' own files leave the stick to it; a track that may have to be hashed whole waits for them
    (audio/runtime.c). */
 while (xz_ram_track_load_window && xz_ram_track_load_window()) { if (outdated(d, token)) return; nap(50); }
 xz_oc_stems_opening(1);
 int listed = xz_oc_listed(path);
 if (!listed) {
  xz_oc_stems_opening(0);
  nap(60); /* a copy that stood back for the look goes on within 20 ms, and counts as busy again */
  while (xz_ram_track_load_busy && xz_ram_track_load_busy()) { if (outdated(d, token)) return; nap(50); }
 }
 int slot = stick_of(path);
 uint32_t stops = slot ? __atomic_load_n(&stick_stops[slot - 1], __ATOMIC_ACQUIRE) : 0;
 struct open_watch watch = {d, token};
 const struct xz_oc_open_options lookup = {open_outdated, &watch, 0, 0};
 struct xz_oc_stream *s = xz_oc_stream_open_owned(path, rate, frames, media, error, sizeof error, open_outdated, &watch);
 if (listed) xz_oc_stems_opening(0);
 /* No set for this track is the ordinary case; a set that is there and cannot be used is an error worth showing. */
 int broken = !s && !xz_oc_bundle_with(path, declared, sizeof declared, &lookup);
 pthread_mutex_lock(&lock);
 if (load32(&t->token) == token && !outdated(d, token)) {
  t->tried = 1;
  t->state = s ? XZ_AUDIO_PREPARED_ALIGNING : broken ? XZ_AUDIO_PREPARED_ERROR : XZ_AUDIO_CACHE_MISSING;
  snprintf(t->error, sizeof t->error, "%s", broken ? error : "");
  if (s) {
   const int32_t start = 0;
   xz_oc_stream_anchors(s, &start, 1);
   t->stems = xz_oc_stream_stem_count(s);
   __atomic_store_n(&t->stream, s, __ATOMIC_SEQ_CST);
   engage(t); /* levels may have moved while it opened */
   if (slot) {
    uint32_t now_stops = __atomic_load_n(&stick_stops[slot - 1], __ATOMIC_ACQUIRE);
    if (now_stops != stops) {
     if (now_stops - stops > STOPS_KEPT)
      xz_oc_stream_source_gone(s, stick_prefix[slot - 1], let_go_answer, (uint32_t)(slot - 1) << 1 | deck);
     else for (uint32_t st = stops; st != now_stops; ++st) {
      const char *stick = __atomic_load_n(&stick_asked[slot - 1][st % STOPS_KEPT], __ATOMIC_RELAXED);
      xz_oc_stream_source_gone(s, stick ? stick : stick_prefix[slot - 1], let_go_answer, (uint32_t)(slot - 1) << 1 | deck);
     }
    }
   }
   s = NULL;
  }
 }
 pthread_mutex_unlock(&lock);
 xz_oc_stream_close(s); /* the deck moved on while it opened */
}
/* Takes off what no longer plays, then closes it once the deck worker is outside. */
static void retire(unsigned deck, int all) {
 struct stem_deck *d = &decks[deck];
 struct xz_oc_stream *closing[DYING + 2]; unsigned n = 0;
 pthread_mutex_lock(&lock);
 for (unsigned i = 0; i < DYING; i++) if (d->dying[i]) { closing[n++] = d->dying[i]; d->dying[i] = NULL; }
 const struct track *now = on_deck(d);
 for (unsigned i = 0; i < 2; i++) {
  struct track *t = &d->track[i];
  if (!all && t == now) continue;
  struct xz_oc_stream *s = __atomic_exchange_n(&t->stream, NULL, __ATOMIC_SEQ_CST);
  if (s) closing[n++] = s;
  /* Off by the switch: the track stays offered, and opens again when stems come back. */
  if (all) { t->tried = 0; t->state = XZ_AUDIO_DISABLED; }
 }
 pthread_mutex_unlock(&lock);
 if (!n) return;
 while (load32(&d->users)) nap(1); /* a block of a deck worker: well under a pass */
 while (n) xz_oc_stream_close(closing[--n]);
}
static void *worker_main(void *unused) {
 (void)unused;
 if (xz_oc_worker_schedule()) say("stems: deck 3/4: background CPU assignment unavailable");
 int was = 0;
 for (;;) {
  uint32_t ticket = xz_wake_ticket(&changed);
  if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE)) break;
  int on = __atomic_load_n(&enabled, __ATOMIC_ACQUIRE);
  if (was && !on) nap(20); /* a playing deck fades back to its track before the stems go */
  was = on;
  for (unsigned i = 0; i < DECKS; i++) { retire(i, !on); if (on) open_track(i); }
  xz_wake_wait(&changed, ticket, 250);
 }
 for (unsigned i = 0; i < DECKS; i++) retire(i, 1);
 return NULL;
}
static const struct xz_xp_stem_service service = {NULL, prepare, commit, begin, mix, hint, end};
const struct xz_xp_stem_service *xz_extra_stems_service(void) { return &service; }

int xz_extra_stems_start(void) {
 if (created) return 0;
 __atomic_store_n(&running, 1, __ATOMIC_RELEASE);
 if (XZ_WORKER_CREATE(&worker, worker_main, NULL)) { __atomic_store_n(&running, 0, __ATOMIC_RELEASE); return -1; }
 created = 1;
 if (holder < 0 && xz_usb_release_holder) holder = xz_usb_release_holder("stems of decks 3/4", let_go, NULL);
 return 0;
}
void xz_extra_stems_stop(void) {
 if (!created) return;
 __atomic_store_n(&running, 0, __ATOMIC_RELEASE); xz_wake_set(&changed);
 pthread_join(worker, NULL); created = 0;
}
void xz_extra_stems_set_enabled(int on) {
 int want = !!on;
 pthread_mutex_lock(&lock);
 int before = __atomic_load_n(&enabled, __ATOMIC_ACQUIRE);
 if (before && !want) for (unsigned i = 0; i < DECKS; i++) for (unsigned k = 0; k < 2; k++) neutral(&decks[i].track[k]);
 if (before != want) __atomic_store_n(&enabled, want, __ATOMIC_RELEASE);
 pthread_mutex_unlock(&lock);
 if (before != want) xz_wake_set(&changed);
}

/* ---- interfaces ---- */
static enum xz_audio_state state_of(const struct track *t) { /* under lock */
 struct xz_oc_stream *s = __atomic_load_n(&t->stream, __ATOMIC_SEQ_CST);
 if (!__atomic_load_n(&enabled, __ATOMIC_ACQUIRE)) return XZ_AUDIO_DISABLED;
 if (!s) return t->state;
 struct xz_oc_status now;
 xz_oc_stream_status(s, &now);
 return now.state == XZ_OC_READY ? XZ_AUDIO_EXPERIMENTAL_READY : now.state == XZ_OC_ALIGNING ? XZ_AUDIO_PREPARED_ALIGNING :
        now.state == XZ_OC_BUFFERING ? XZ_AUDIO_PREPARED_BUFFERING : XZ_AUDIO_PREPARED_ERROR;
}
static int usable(enum xz_audio_state s) { /* ui_runtime.c stems_on_track */
 return s == XZ_AUDIO_LOADING_TRACK || s == XZ_AUDIO_EXPERIMENTAL_READY || s == XZ_AUDIO_PREPARED_ALIGNING ||
        s == XZ_AUDIO_PREPARED_BUFFERING;
}
static void read_controls(int deck, struct xz_extra_stem_controls *out) {
 memset(out, 0, sizeof *out); out->stems = 3;
 for (unsigned r = 0; r < XZ_XP_STEMS; r++) out->level[r] = 1;
 out->state = __atomic_load_n(&enabled, __ATOMIC_ACQUIRE) ? XZ_AUDIO_WAITING_TRACK : XZ_AUDIO_DISABLED;
 const struct track *t = on_deck(&decks[deck]);
 if (!t) return;
 out->generation = t->token; out->state = state_of(t);
 out->on_track = usable(out->state); out->loading = out->on_track && out->state != XZ_AUDIO_EXPERIMENTAL_READY;
 out->stems = t->stems; out->muted = t->muted; out->bypass = t->bypass;
 memcpy(out->level, t->wanted, sizeof out->level);
}
int xz_extra_stems_controls(int deck, struct xz_extra_stem_controls *out) {
 if ((unsigned)deck >= DECKS || !out) return 0;
 pthread_mutex_lock(&lock); read_controls(deck, out); pthread_mutex_unlock(&lock);
 return 1;
}
int xz_extra_stems_controls_try(int deck, struct xz_extra_stem_controls *out) {
 if ((unsigned)deck >= DECKS || !out || pthread_mutex_trylock(&lock)) return 0;
 read_controls(deck, out); pthread_mutex_unlock(&lock);
 return 1;
}
/* Under lock: the committed track of this generation while its stems can be used. */
static struct track *control(int deck, uint32_t generation) {
 struct track *t = (unsigned)deck < DECKS && generation ? on_deck(&decks[deck]) : NULL;
 return t && t->token == generation && usable(state_of(t)) ? t : NULL;
}
static void apply(struct track *t) { /* under lock */
 for (unsigned r = 0; r < XZ_XP_STEMS; r++) {
  float value = t->bypass ? 1.0f : t->muted & (1u << r) ? 0.0f : t->wanted[r];
  uint32_t bits; memcpy(&bits, &value, 4);
  __atomic_store_n(&t->level[r], bits, __ATOMIC_RELAXED);
 }
 engage(t);
}
int xz_extra_stems_set_mute(int deck, uint32_t generation, unsigned stem, int muted) {
 pthread_mutex_lock(&lock);
 struct track *t = control(deck, generation);
 if (t && stem >= t->stems) t = NULL;
 if (t) { t->muted = muted ? t->muted | 1u << stem : t->muted & ~(1u << stem); apply(t); }
 pthread_mutex_unlock(&lock);
 return t != NULL;
}
int xz_extra_stems_set_level(int deck, uint32_t generation, unsigned stem, float level) {
 if (!isfinite(level) || level < 0 || level > 2) return 0;
 pthread_mutex_lock(&lock);
 struct track *t = control(deck, generation);
 if (t && stem >= t->stems) t = NULL;
 if (t) { if (level > 0) t->muted &= ~(1u << stem); t->wanted[stem] = level; apply(t); }
 pthread_mutex_unlock(&lock);
 return t != NULL;
}
int xz_extra_stems_set_bypass(int deck, uint32_t generation, int on) {
 pthread_mutex_lock(&lock);
 struct track *t = control(deck, generation);
 if (t) { t->bypass = !!on; apply(t); }
 pthread_mutex_unlock(&lock);
 return t != NULL;
}
int xz_extra_stems_get_status(int deck, struct xz_audio_status *out) {
 if ((unsigned)deck >= DECKS || !out) return -1;
 memset(out, 0, sizeof *out);
 pthread_mutex_lock(&lock);
 const struct track *t = on_deck(&decks[deck]);
 out->state = __atomic_load_n(&enabled, __ATOMIC_ACQUIRE) ? XZ_AUDIO_WAITING_TRACK : XZ_AUDIO_DISABLED;
 if (t) {
  out->generation = t->token; out->state = state_of(t); out->stem_count = t->stems;
  out->reader_rate = t->rate; out->reader_frames = (uint32_t)t->frames;
  snprintf(out->path, sizeof out->path, "%s", t->path); snprintf(out->error, sizeof out->error, "%s", t->error);
  struct xz_oc_stream *s = __atomic_load_n(&t->stream, __ATOMIC_SEQ_CST);
  if (s) {
   struct xz_oc_status now; xz_oc_stream_status(s, &now);
   out->prepared = 1; out->retained_stems_bytes = xz_oc_stream_ram_bytes(s);
   snprintf(out->format_name, sizeof out->format_name, "%s", xz_oc_stream_format(s));
   out->mixed_blocks = now.blocks; out->stream_miss_blocks = out->skipped_blocks = now.misses;
   out->starvation = now.starvation; out->starve_fallback = now.starve_fallback; out->starve_runs = now.starve_runs;
   out->starve_last_ms = now.starve_last_ms; out->starve_max_ms = now.starve_max_ms;
   out->flat_chunks = now.flat_chunks; out->flat_built = now.flat_built; out->flat_ms = now.flat_ms;
   out->store_held = now.store_held; out->store_grant = now.store_grant; out->store_need = now.store_need;
   out->store_class = now.store_class; out->store_lead_ms = now.store_lead_ms; out->store_behind_ms = now.store_behind_ms;
   out->stems_whole = now.stems_whole; out->alignment_frames = now.lag; out->alignment_correlation = now.correlation;
   out->aligned_from = now.aligned_from; out->aligned_milli = (int32_t)lroundf(now.aligned_offset * 1000.0f);
   memcpy(out->stem_diag, now.diag, sizeof out->stem_diag);
  }
 }
 pthread_mutex_unlock(&lock);
 return 0;
}
size_t xz_extra_stems_status_json(char *out, size_t capacity) {
 size_t used = 0;
 for (int i = 0; i < DECKS; i++) {
  struct xz_audio_status s;
  xz_extra_stems_get_status(i, &s);
  struct xz_extra_stem_controls c; xz_extra_stems_controls(i, &c);
  int n = snprintf(out + used, capacity - used,
   "%s{\"deck\":%d,\"state\":%d,\"prepared\":%s,\"generation\":%u,\"reader_rate\":%u,\"mixed_blocks\":%u,\"stream_miss_blocks\":%u,"
   "\"aligned_from\":%d,\"aligned_milli\":%d,\"flat\":[%u,%u,%u],\"store\":[%u,%u,%u,%u,%u],\"stems\":%u,\"muted\":%u,\"bypass\":%s}%s",
   i ? "," : "[", i + 3, (int)s.state, s.prepared ? "true" : "false", s.generation, s.reader_rate, s.mixed_blocks, s.stream_miss_blocks,
   s.aligned_from, (int)s.aligned_milli, s.flat_built, s.flat_chunks, s.flat_ms, s.store_held, s.store_grant, s.store_need,
   s.store_lead_ms, s.store_behind_ms, c.stems, c.muted, c.bypass ? "true" : "false", i + 1 == DECKS ? "]" : "");
  if (n < 0 || (size_t)n >= capacity - used) return 0;
  used += (size_t)n;
 }
 return used;
}
