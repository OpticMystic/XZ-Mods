/* SPDX-License-Identifier: MIT */
/* Fail-on-revert regression suite for [H7] and [M4]:
 *  - [H7]: Calling xz_oc_open_with / xz_oc_file_hash on a >= 256 KiB uncached/invalidated file while holding
 *          xz_oc_stems_opening(1) (1 thread AND 2 concurrent threads) never self-deadlocks or mutually
 *          deadlocks in usb_stand_back, while non-opening threads still stand back cleanly; and
 *          xz_oc_open_with(..., defer_source_hash=1) defers cleanly without TOCTOU synchronous fallback.
 *  - [M4]: Sampling xz_wake_ticket BEFORE checking running in overcue_stream (both normal stream_worker
 *          and error-state gone_serve loop) and extra_stems worker_main eliminates the 250ms lost-wakeup
 *          shutdown race under concurrent wake traffic.
 */
#define _GNU_SOURCE
#ifdef NDEBUG
#error H7/M4 regression test requires active assertions
#endif
#include "audio/overcue.h"
#include "extra_stems.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern uint32_t xz_oc_usb_waiting;
void xz_log(const char *msg) { (void)msg; }

static uint64_t wall_ms(void) {
 struct timespec t;
 assert(!clock_gettime(CLOCK_MONOTONIC, &t));
 return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
static void sleep_ms(unsigned ms) {
 struct timespec t = {ms / 1000u, (long)(ms % 1000u) * 1000000L};
 nanosleep(&t, NULL);
}

struct h7_worker_arg {
 const char *track_path;
 atomic_int *barrier_ready;
 atomic_int *barrier_go;
};

static void *h7_two_thread_opener(void *arg) {
 struct h7_worker_arg *a = arg;
 xz_oc_stems_opening(1);
 assert(xz_oc_stems_opening_held() == 1);
 assert(xz_oc_stems_urgent() == 1);
 atomic_fetch_add(a->barrier_ready, 1);
 while (!atomic_load(a->barrier_go)) sleep_ms(1);

 /* 1. defer_source_hash=1 on >= 256 KiB uncached file must defer in 0 hash I/O (source_hash_pending == 1). */
 struct xz_oc_assets assets;
 char err[160] = "";
 const struct xz_oc_open_options defer_opts = {NULL, NULL, 1, 0};
 assert(xz_oc_open_with(a->track_path, &assets, err, sizeof err, &defer_opts) == 0);
 assert(assets.source_hash_pending == 1 && assets.source_hash_verified == 0);
 xz_oc_close(&assets);

 /* 2. Synchronous full-file hash (>= 256 KiB, hits total >= XZ_OC_HASH_CACHE_MIN_BYTES -> usb_stand_back)
  *    while BOTH threads hold xz_oc_stems_opening(1) MUST NOT deadlock! */
 xz_oc_index_cache_invalidate(NULL);
 unsigned char sum[32];
 assert(xz_oc_file_hash(a->track_path, sum, NULL) == 1);

 /* 3. defer_source_hash=0 full open while holding xz_oc_stems_opening(1) after cache eviction MUST NOT deadlock! */
 xz_oc_index_cache_invalidate(NULL);
 const struct xz_oc_open_options sync_opts = {NULL, NULL, 0, 0};
 assert(xz_oc_open_with(a->track_path, &assets, err, sizeof err, &sync_opts) == 0);
 assert(assets.source_hash_verified == 1 && assets.source_hash_pending == 0);
 xz_oc_close(&assets);

 xz_oc_stems_opening(0);
 assert(xz_oc_stems_opening_held() == 0);
 return NULL;
}

struct h7_standback_arg {
 const char *track_path;
 atomic_int done;
};
static void *h7_non_opening_hasher(void *arg) {
 struct h7_standback_arg *s = arg;
 assert(xz_oc_stems_opening_held() == 0);
 unsigned char sum[32];
 assert(xz_oc_file_hash(s->track_path, sum, NULL) == 1);
 atomic_store(&s->done, 1);
 return NULL;
}

static void test_h7_no_self_or_mutual_deadlock(const char *track_a, const char *track_b) {
 xz_oc_index_cache_invalidate(NULL);
 assert(xz_oc_stems_urgent() == 0);

 /* Single-thread self-deadlock test + non-opening thread stand-back verification. */
 uint64_t t0 = wall_ms();
 xz_oc_stems_opening(1);
 assert(xz_oc_stems_opening_held() == 1 && xz_oc_stems_urgent() == 1);

 /* Spawn a non-opening background hasher: it MUST stand back in usb_stand_back (xz_oc_usb_waiting == 1)
  * while this thread holds xz_oc_stems_opening(1), whereas THIS thread hashes immediately without waiting! */
 struct h7_standback_arg bg = {.track_path = track_b, .done = 0};
 pthread_t bg_thread;
 assert(!pthread_create(&bg_thread, NULL, h7_non_opening_hasher, &bg));
 uint64_t wait_dl = wall_ms() + 3000;
 while (__atomic_load_n(&xz_oc_usb_waiting, __ATOMIC_RELAXED) == 0) {
  assert(wall_ms() < wait_dl);
  sleep_ms(1);
 }
 assert(atomic_load(&bg.done) == 0);

 /* Meanwhile, the thread holding xz_oc_stems_opening(1) hashes track_a with ZERO self-deadlock! */
 unsigned char sum[32];
 assert(xz_oc_file_hash(track_a, sum, NULL) == 1);
 assert(wall_ms() - t0 < 2000);

 xz_oc_stems_opening(0);
 assert(!pthread_join(bg_thread, NULL));
 assert(atomic_load(&bg.done) == 1);
 assert(__atomic_load_n(&xz_oc_usb_waiting, __ATOMIC_RELAXED) == 0);
 assert(xz_oc_stems_urgent() == 0);

 /* Two concurrent threads BOTH holding xz_oc_stems_opening(1) -> zero mutual deadlock! */
 xz_oc_index_cache_invalidate(NULL);
 atomic_int ready = 0, go = 0;
 struct h7_worker_arg w0 = {track_a, &ready, &go};
 struct h7_worker_arg w1 = {track_b, &ready, &go};
 pthread_t th[2];
 t0 = wall_ms();
 assert(!pthread_create(&th[0], NULL, h7_two_thread_opener, &w0));
 assert(!pthread_create(&th[1], NULL, h7_two_thread_opener, &w1));
 while (atomic_load(&ready) < 2) sleep_ms(1);
 atomic_store(&go, 1);
 assert(!pthread_join(th[0], NULL));
 assert(!pthread_join(th[1], NULL));
 assert(wall_ms() - t0 < 3000);
 assert(xz_oc_stems_urgent() == 0 && __atomic_load_n(&xz_oc_usb_waiting, __ATOMIC_RELAXED) == 0);
 puts("PASS [H7]: 0 self-deadlock and 0 2-thread mutual deadlock under xz_oc_stems_opening(1), while non-opening hashers still stand back");
}

/* ---- [M4]: Concurrent wake/shutdown stress on overcue_stream (normal + error loop) and extra_stems ---- */
static int noop_have(void *ctx, unsigned role, uint32_t first, uint32_t count) {
 (void)ctx; (void)role; (void)first; (void)count;
 return 0;
}
static int ok_page(void *ctx, unsigned role, uint32_t idx, struct xz_oc_page *entry, unsigned char *buf, uint32_t cap) {
 (void)ctx; (void)role; (void)idx; (void)entry; (void)buf; (void)cap;
 return 1; /* not ready yet -> normal stream_worker wait loop */
}
static int err_page(void *ctx, unsigned role, uint32_t idx, struct xz_oc_page *entry, unsigned char *buf, uint32_t cap) {
 (void)ctx; (void)role; (void)idx; (void)entry; (void)buf; (void)cap;
 return -1;
}
static int err_have(void *ctx, unsigned role, uint32_t first, uint32_t count) {
 (void)ctx; (void)role; (void)first; (void)count;
 return 1; /* claims page exists so align/flat_service hits err_page (-1) -> enters error gone_serve loop! */
}

struct poker_ctx {
 struct xz_oc_stream *stream;
 atomic_int stop;
};
static void *stream_poker(void *arg) {
 struct poker_ctx *c = arg;
 int32_t pos = 0;
 while (!atomic_load(&c->stop)) {
  pos += 20000;
  xz_oc_stream_position(c->stream, pos);
  xz_oc_stream_engaged(c->stream, (pos / 20000) & 1);
 }
 return NULL;
}

static void *extra_stems_poker(void *arg) {
 atomic_int *stop = arg;
 int on = 0;
 while (!atomic_load(stop)) {
  on ^= 1;
  xz_extra_stems_set_enabled(on);
 }
 return NULL;
}

static void test_m4_shutdown_wakeup_races(const char *track_a) {
 static const struct xz_oc_page_source normal_src = {.have = noop_have, .page = ok_page};
 static const struct xz_oc_page_source error_src = {.have = err_have, .page = err_page};

 uint64_t total_close_ms = 0, max_close_ms = 0;
 for (int iter = 0; iter < 40; iter++) {
  int error_loop = iter & 1;
  struct xz_oc_live desc = {
   .source = error_loop ? &error_src : &normal_src,
   .codec = 1, .frames = 32768u * 16u, .page_count = 16, .deck_frames = 0
  };
  char err[160] = "";
  struct xz_oc_stream *s = xz_oc_stream_open_live(&desc, 44100, error_loop ? track_a : "", err, sizeof err);
  assert(s != NULL);
  if (error_loop) {
   uint64_t dl = wall_ms() + 2000;
   struct xz_oc_status st;
   do {
    xz_oc_stream_status(s, &st);
    if (st.state == XZ_OC_ERROR) break;
    sleep_ms(1);
   } while (wall_ms() < dl);
   assert(st.state == XZ_OC_ERROR);
  }
  struct poker_ctx pctx = {.stream = s, .stop = 0};
  pthread_t poker;
  assert(!pthread_create(&poker, NULL, stream_poker, &pctx));
  struct timespec tiny = {0, 300000L}; /* 0.3 ms */
  nanosleep(&tiny, NULL);
  atomic_store(&pctx.stop, 1);
  assert(!pthread_join(poker, NULL));

  uint64_t c0 = wall_ms();
  xz_oc_stream_close(s);
  uint64_t dt = wall_ms() - c0;
  total_close_ms += dt;
  if (dt > max_close_ms) max_close_ms = dt;
 }
 /* A lost wakeup stalls pthread_join for ~250 ms; average across 40 closes must be well under 25 ms! */
 assert(total_close_ms / 40u < 25u && max_close_ms < 180u);

 uint64_t total_es_ms = 0;
 for (int iter = 0; iter < 30; iter++) {
  assert(xz_extra_stems_start() == 0);
  atomic_int stop = 0;
  pthread_t poker;
  assert(!pthread_create(&poker, NULL, extra_stems_poker, &stop));
  struct timespec tiny = {0, 300000L};
  nanosleep(&tiny, NULL);
  atomic_store(&stop, 1);
  assert(!pthread_join(poker, NULL));
  xz_extra_stems_set_enabled(1); /* ensure was && !on 20ms fade nap is not triggered during stop */

  uint64_t c0 = wall_ms();
  xz_extra_stems_stop();
  uint64_t dt = wall_ms() - c0;
  total_es_ms += dt;
 }
 assert(total_es_ms / 30u < 25u);
 printf("PASS [M4]: 0 lost shutdown wakeups across 40 overcue_stream closes (avg %llums, max %llums) and 30 extra_stems stops (avg %llums)\n",
        (unsigned long long)(total_close_ms / 40u), (unsigned long long)max_close_ms,
        (unsigned long long)(total_es_ms / 30u));
}

int main(int argc, char **argv) {
 assert(argc == 3);
 test_h7_no_self_or_mutual_deadlock(argv[1], argv[2]);
 test_m4_shutdown_wakeup_races(argv[1]);
 return 0;
}
