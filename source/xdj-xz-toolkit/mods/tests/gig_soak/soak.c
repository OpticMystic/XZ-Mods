/* SPDX-License-Identifier: MIT */
/* The gig itself: DJs, screen, sticks, recorder and the checks. See gig.h and tests/verify_gig_soak.py.
   Usage: gig-soak BASE --seconds N [--seed S] [--hours H]   (BASE: made by make_sticks.py) */
#define _GNU_SOURCE
#include "gig.h"
#include "../../audio/overcue.h"
#include "../../audio/runtime.h"
#include "../../audio/stem_pool.h"
#include "../../extra_decks.h"
#include "../../extra_player.h"
#include "../../extra_stems.h"
#include "../../ram/budget.h"
#include "../../ram/status.h"
#include "../../recorder_poll.h"
#include "../../recorder_ring.h"
#include "../../recorder_state.h"
#include "../../runtime.h"
#include "../../shell/shell.h"
#include "../../shell/shell_browse.h"
#include "../../shell/shell_info.h"
#include "../../shell_runtime.h"
#include "../../tracklist_runtime.h"
#include "../../ui/themes.h"
#include "../../usb_release.h"
#include "../../arcade/native_clock.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern size_t __sanitizer_get_current_allocated_bytes(void) __attribute__((weak));
double gig_speed = 30;
static uint32_t seed = 1; static unsigned seconds = 360;

/* ---- time, chance, words ---- */
uint64_t gig_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u; }
uint32_t gig_ms(void) { return (uint32_t)(gig_us() / 1000u); }
void gig_nap(unsigned ms) { struct timespec t = {(time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L}; while (nanosleep(&t, &t) && errno == EINTR) {} }
static _Thread_local uint32_t chance;
void gig_thread_seed(uint32_t salt) { chance = (seed * 2654435761u) ^ (salt * 40503u) ^ 0x9e3779b9u; if (!chance) chance = 1; }
uint32_t gig_random(void) { if (!chance) gig_thread_seed(99); chance ^= chance << 13; chance ^= chance >> 17; chance ^= chance << 5; return chance; }

static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static char lines[96][420]; static unsigned line_count; static int loud; static uint32_t began;
void xz_log(const char *text) {
 pthread_mutex_lock(&log_lock);
 snprintf(lines[line_count++ % 96], sizeof lines[0], "%7.2f %.400s", (gig_ms() - began) / 1000., text);
 if (loud) fprintf(stderr, "  %s\n", lines[(line_count - 1) % 96]);
 pthread_mutex_unlock(&log_lock);
}
void gig_fail(const char *file, int line, const char *format, ...) {
 va_list a; va_start(a, format);
 pthread_mutex_trylock(&log_lock);
 for (unsigned i = line_count > 40 ? line_count - 40 : 0; i < line_count; i++) fprintf(stderr, "  log %s\n", lines[i % 96]);
 fprintf(stderr, "FAIL %s:%d (seed %u, at %.1f s): ", strrchr(file, '/') ? strrchr(file, '/') + 1 : file, line, seed, (gig_ms() - began) / 1000.);
 vfprintf(stderr, format, a); fputc('\n', stderr); va_end(a); fflush(NULL);
 abort();
}

/* ---- what the player around these sources answers ---- */
int xz_arcade_native_clock_valid(xz_arcade_memory_read r, void *c) { (void)r; (void)c; return 0; }
int xz_music_native_clock_read(xz_arcade_memory_read r, void *c, unsigned d, struct xz_arcade_track_clock *o) { (void)r; (void)c; (void)d; (void)o; return 0; }
int xz_native_position_clock_read_timed(xz_arcade_memory_read r, void *c, unsigned d, struct xz_arcade_track_clock *o, xz_arcade_observation_clock n, void *m) {
 (void)r; (void)c; (void)d; (void)o; (void)n; (void)m; return 0; }
unsigned xz_native_browse_mode(void); unsigned xz_native_browse_mode(void) { return 0; }
int xz_native_four_mixer_order(void); int xz_native_four_mixer_order(void) { return 0; }
int xz_native_skin_on_owner_thread(void); int xz_native_skin_on_owner_thread(void) { return 1; }
void xz_native_skin_request_repaint(void); void xz_native_skin_request_repaint(void) {}
/* Decks 1/2's transport for Instant Doubles and TRACK SEARCH: 1 play, 2 pause, 3 seek (runtime.c). */
int xz_runtime_bench_transport(int d, int op, int32_t v);
int xz_runtime_bench_transport(int d, int op, int32_t v) { if (op == 3) gig_stock_seek(d, v); else gig_stock_press(d); return 0; }
int xz_runtime_deck_sync(int d, int on); int xz_runtime_deck_sync(int d, int on) { (void)d; (void)on; return 0; }
int xz_stock_needle_search(int d, float at); int xz_stock_needle_search(int d, float at) { gig_stock_seek(d, (int32_t)(at * 23000)); return 0; }
static int soft_master = -1; /* atomic: the software deck that is master, as the last picture had it */
int xz_sync_link_runtime_master_committed(int i); int xz_sync_link_runtime_master_committed(int i) { return __atomic_load_n(&soft_master, __ATOMIC_ACQUIRE) == i; }
int __wrap_pthread_attr_setaffinity_np(pthread_attr_t *a, size_t n, const cpu_set_t *c);
/* The XZ's core plan would squeeze every worker onto two cores of the host. */
int __wrap_pthread_attr_setaffinity_np(pthread_attr_t *a, size_t n, const cpu_set_t *c) { (void)a; (void)n; (void)c; return 0; }

/* ---- counters ---- */
static struct { unsigned presses, loads, loads_gone, loads_refused, loads_replaced, checks, frames, flips, keys, touches, lists, searches, plugs, pulls, ejects, stops, cables, doubles, stems, classic, unloads, unloads_blind, unload_taps; } did;
#define DID(f) __atomic_add_fetch(&did.f, 1u, __ATOMIC_RELAXED)

/* ---- what must hold in every picture of decks 3/4 ---- */
static void deck_holds(const struct xz_extra_decks *s) {
 int masters = 0;
 for (int i = 0; i < XZ_EXTRA_DECKS; i++) {
  const struct xz_extra_deck *d = &s->deck[i]; int n = i + 3;
  masters += d->master != 0;
  if (!d->loaded) { if (d->playing) FAIL("DECK %d plays without a track", n); continue; }
  if (d->source < 1 || d->source > 10 || !d->track_id) FAIL("DECK %d holds track %u of source %d", n, d->track_id, d->source);
  if (d->total_ms < 0 || d->elapsed_ms < -60000 || (d->total_ms > 0 && d->elapsed_ms > d->total_ms + 2000)) FAIL("DECK %d is at %d of %d ms", n, d->elapsed_ms, d->total_ms);
  /* LOOP HALF goes down to one sample: the same millisecond is a loop. */
  if (d->loop.active && d->loop.out_ms < d->loop.in_ms) FAIL("DECK %d loops from %d to %d ms", n, d->loop.in_ms, d->loop.out_ms);
  if (d->loop.edit < 0 || d->loop.edit > 2 || (d->loop.edit && !d->loop.stored && !d->loop.active)) FAIL("DECK %d adjusts (%d) a loop it does not have", n, d->loop.edit);
  if ((unsigned)d->pad_mode > XZ_EXTRA_PAD_CALL || d->active_pad < -1 || d->active_pad > 7) FAIL("DECK %d: pad mode %d, pad %d", n, d->pad_mode, d->active_pad);
  if (d->tempo_x100 < -10000 || d->tempo_x100 > 10000) FAIL("DECK %d: tempo %d", n, d->tempo_x100);
  if (d->memory_count > XZ_EXTRA_MEMORY_CUES) FAIL("DECK %d: %u memory cues", n, d->memory_count);
  if (d->sync.locked && !d->sync.requested) FAIL("DECK %d is locked with SYNC off", n);
  if ((unsigned)d->sync.reason > XZ_EXTRA_SYNC_TEMPO_FOLLOW) FAIL("DECK %d: sync reason %d", n, d->sync.reason);
  for (int k = 0; k < XZ_EXTRA_HOT_CUES; k++) if (d->hot_cue[k].set && (d->hot_cue[k].ms < 0 || (d->hot_cue[k].end_ms && d->hot_cue[k].end_ms <= d->hot_cue[k].ms)))
   FAIL("DECK %d: hot cue %c from %d to %d", n, 'A' + k, d->hot_cue[k].ms, d->hot_cue[k].end_ms);
 }
 if (masters > 1) FAIL("both software decks are master");
 DID(checks);
}
static void picture(struct xz_extra_decks *s) { xz_extra_decks_snapshot(s); deck_holds(s); }
#include "soak_decks.inc"
#include "soak_room.inc"
#include "soak_main.inc"
