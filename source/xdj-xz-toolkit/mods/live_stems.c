/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "live_stems.h"
extern uint32_t xz_audio_live_stem_wave_delivered(int) __attribute__((weak)); /* audio/runtime.h */
#include "live_progress.h"
#include "live_priority.h"
#include "../helpers/livestems/ls_bus.h"
#include "runtime.h"
#include "clock_compat.h"
#include "xz_mutex.h"
#include "ram/lowzone.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__) && defined(__arm__)
#include <sched.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#endif

/* The stock decks' load records (firmware 1.26, as mods/shell_runtime.c reads them): state at +0, then the
   track's Link reference at +8: source player, slot, kind, 0, library track number. */
#define LIVE_TOTAL_WK 0x2247cacu
#define LIVE_DECKS LS_DECKS

struct live_reader { /* a stream's page source context */
 int deck;
 uint32_t generation;
 char bundle[17];
};

static struct live_deck {
 /* state_mutex */
 uint32_t generation;       /* the stem engine's generation of the loaded track */
 int candidate;             /* that track has no prepared set and stems are on */
 uint32_t attempt;          /* 0: not asked; else the number of the try */
 uint32_t opened;           /* generation a stream was opened for */
 struct ls_bus_wish written; /* what the shared file holds */
 /* atomics: a stream's worker reports here */
 uint32_t bound;            /* generation with an open stream, 0 when none */
 uint32_t playhead_page, chunks, built;
 uint32_t fetched, waited_ms_max, slot_busy, slot_seq;
 uint32_t covered;          /* atomic: generation whose store covered the playhead (the stream's coverage report) */
 uint32_t unit_state;       /* atomic: the stream's state report, packed: bit 0 aligned, 1 moving, 2 lining, 8+ need */
 uint32_t unit_generation;  /* atomic: the generation that report belongs to */
 /* atomics: the stems server's turn (live_priority.h). The stream's worker reports its store's lead and whether it
    builds (source_hold); the service thread decides every tick and the worker reads the answer on its next pass. */
 uint32_t lead_generation;  /* the generation the two below belong to */
 uint32_t lead_ms;          /* store built without a gap ahead of the playhead; 0 not covered; UINT32_MAX to the end */
 uint32_t building;         /* a store builds that is not whole */
 uint32_t cover_now;        /* generation whose store covers the playhead now (0: not now) */
 uint32_t hold;             /* generation whose store builds nothing now: another deck has the server first */
 uint32_t wait_deck;        /* that other deck, 1-based (0: none) */
 uint32_t rank;             /* enum xz_live_rank as last decided, for the status document */
 int32_t on_air;            /* the mixer's on-air state as last read: 1, 0, -1 unknown */
 /* state_mutex: the way toward usable stems (live_progress.h), stepped by the service thread */
 struct xz_live_tracker tracker;
 struct xz_live_progress progress;
} decks[LIVE_DECKS];

static pthread_mutex_t state_mutex = XZ_MUTEX_INITIALIZER;
static int switch_on, automatic, started; /* automatic: atomic (read by the stem engine's worker) */
static int from_environment; /* XZ_MODS_LIVE_STEMS was set: it wins over the MODS setting (benches, tests) */
static int joinable; /* a service thread exists (running, or told to stop and not joined yet) */
static pthread_mutex_t lifecycle = XZ_MUTEX_INITIALIZER; /* start, stop and the setting (UI and lifecycle threads only) */
static int running; /* atomic */
static pthread_t service;
static struct ls_bus *bus; /* atomic pointer: the service thread maps and unmaps it */
static void (*wake)(void);
static struct xz_live_test_ops ops;
static struct {
 int32_t child, dying;
 uint64_t last_start_us;
 int helper_present;  /* atomic: read by the status document */
 int logged_missing, bus_failed;
 uint32_t starts;     /* atomic: read by the status document and the bench operation */
} sup;

/* What the service thread last read from the shared file, kept under state_mutex. The status document, the bench
   operation and the preparation worker read this copy and never the file: the helper, a process at nice 10, can
   be descheduled while it writes a section, and "no consistent copy just now" must not look like "no helper" or
   "no session" to anyone. A section that could not be read keeps its last copy; the heartbeat inside tells how
   old the helper's is. */
static struct {
 struct ls_bus_helper helper; /* all zero until a helper wrote once */
 struct ls_bus_session session[LIVE_DECKS];
 int have_session[LIVE_DECKS];
} seen;

/* The stems server the helper last reported, kept for the connected sign after it is gone (state_mutex). `ever`:
   one was heard since LIVE STEMS was turned on, so "none now" reads as "gone", not "still searching". */
static struct {
 int ever;
 uint8_t ip[4];
 char name[21];
} known_server;

static void progress_tick(void);
static void prio_tick(void);
/* The stems server's turn (live_priority.h): service thread only; reset at start. */
static struct xz_live_prio prio;

static uint64_t now_us(void)
{
 if (ops.now_us) return ops.now_us();
 struct timespec t;
 if (xz_clock_gettime_compat(CLOCK_MONOTONIC, &t)) return 0;
 return (uint64_t)t.tv_sec * 1000000u + (uint64_t)(t.tv_nsec / 1000);
}

void xz_live_stems_test_install(const struct xz_live_test_ops *test)
{
 ops = test ? *test : (struct xz_live_test_ops){0};
}

static void say(const char *line)
{
 char text[200];
 snprintf(text, sizeof text, "LIVE STEMS: %s", line);
 xz_log(text);
}

int xz_live_stems_on(void) { return __atomic_load_n(&running, __ATOMIC_ACQUIRE); }

void xz_live_stems_set_wake(void (*function)(void)) { __atomic_store_n(&wake, function, __ATOMIC_RELEASE); }

/* ---- the stream worker's page source --------------------------------------------------------- */

static int session_copy(const struct ls_bus *b, int deck, struct ls_bus_session *out)
{
 return ls_seq_read(&b->session[deck], sizeof *out, out);
}

/* The helper's heartbeat against a clock value read here. Both are the same monotonic clock, and the helper
   stamps its heartbeat every few milliseconds, so it may be the later of the two: that is "just now", and the
   unsigned difference must not be taken (it would read as an age of centuries and replace a healthy helper). */
static int helper_fresh(const struct ls_bus_helper *helper, uint64_t now)
{
 if (helper->pid <= 0 || !helper->heartbeat_us) return 0;
 return helper->heartbeat_us >= now || now - helper->heartbeat_us < XZ_LIVE_STALE_HEARTBEAT_US;
}

static int source_have(void *context, unsigned role, uint32_t first, uint32_t count)
{
 const struct live_reader *r = context;
 const struct ls_bus *b = __atomic_load_n(&bus, __ATOMIC_ACQUIRE);
 if (!b || role >= LS_FILES) return 0;
 const struct ls_bus_pages *pages = &b->pages[r->deck];
 if (__atomic_load_n(&pages->generation, __ATOMIC_ACQUIRE) != r->generation) return 0;
 for (uint32_t p = first; p < first + count; p++)
  if (!ls_page_published(pages, role, p)) return 0;
 return 1;
}

static int source_page(void *context, unsigned role, uint32_t index, struct xz_oc_page *entry, unsigned char *compressed, uint32_t capacity)
{
 const struct live_reader *r = context;
 struct live_deck *d = &decks[r->deck];
 struct ls_bus *b = __atomic_load_n(&bus, __ATOMIC_ACQUIRE);
 if (!b || !__atomic_load_n(&running, __ATOMIC_ACQUIRE)) return -1;
 struct ls_bus_session session;
 if (!session_copy(b, r->deck, &session)) return 1;
 if (session.generation != r->generation) return -1; /* another track is loaded */
 if (session.state == LS_ERROR || session.state == LS_REFUSED || memcmp(session.bundle, r->bundle, 17)) return -1;
 if (!source_have(context, role, index, 1)) return 1;
 uint32_t idle = 0;
 /* One page at a time per deck. A stream that is being closed and its successor may both be here. */
 if (!__atomic_compare_exchange_n(&d->slot_busy, &idle, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return 1;
 struct ls_bus_page *slot = &b->page[r->deck];
 uint32_t seq = ++d->slot_seq;
 slot->generation = r->generation;
 slot->file = role;
 slot->page = index;
 __atomic_store_n(&slot->want_seq, seq, __ATOMIC_RELEASE);
 int result = 1;
 uint32_t waited = 0;
 for (; waited < XZ_LIVE_PAGE_WAIT_MS; waited++) {
  if (__atomic_load_n(&slot->done_seq, __ATOMIC_ACQUIRE) == seq) {
   result = slot->status < 0 ? -1 : slot->status ? 1 : 0;
   if (!result) {
    if (!slot->compressed || slot->compressed > capacity || slot->compressed > LS_PAGE_DATA_MAX) result = -1;
    else {
     entry->offset = slot->offset;
     entry->compressed = slot->compressed;
     entry->bytes = slot->bytes;
     memcpy(entry->sha, slot->sha, 32);
     memcpy(compressed, slot->data, slot->compressed);
     __atomic_fetch_add(&d->fetched, 1, __ATOMIC_RELAXED);
    }
   }
   break;
  }
  if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE)) { result = -1; break; }
  struct timespec nap = {0, 1000000};
  nanosleep(&nap, NULL);
 }
 if (waited > __atomic_load_n(&d->waited_ms_max, __ATOMIC_RELAXED)) __atomic_store_n(&d->waited_ms_max, waited, __ATOMIC_RELAXED);
 __atomic_store_n(&d->slot_busy, 0, __ATOMIC_RELEASE);
 return result;
}

static void source_report(void *context, uint32_t playhead_page, uint32_t chunks, uint32_t built)
{
 const struct live_reader *r = context;
 struct live_deck *d = &decks[r->deck];
 if (__atomic_load_n(&d->bound, __ATOMIC_ACQUIRE) != r->generation) return;
 __atomic_store_n(&d->playhead_page, playhead_page, __ATOMIC_RELAXED);
 __atomic_store_n(&d->chunks, chunks, __ATOMIC_RELAXED);
 __atomic_store_n(&d->built, built, __ATOMIC_RELAXED);
}

static void source_coverage(void *context, int covered)
{
 const struct live_reader *r = context;
 struct live_deck *d = &decks[r->deck];
 if (__atomic_load_n(&d->bound, __ATOMIC_ACQUIRE) != r->generation) return;
 __atomic_store_n(&d->cover_now, covered ? r->generation : 0u, __ATOMIC_RELEASE);
 if (covered && __atomic_load_n(&d->covered, __ATOMIC_RELAXED) != r->generation)
  __atomic_store_n(&d->covered, r->generation, __ATOMIC_RELEASE);
}

static void source_state(void *context, int aligned, int moving, int lining, uint32_t need)
{
 const struct live_reader *r = context;
 struct live_deck *d = &decks[r->deck];
 if (__atomic_load_n(&d->bound, __ATOMIC_ACQUIRE) != r->generation) return;
 uint32_t packed = (aligned ? 1u : 0u) | (moving ? 2u : 0u) | (lining ? 4u : 0u) | (need > 0xffffffu ? 0xffffffu : need) << 8;
 __atomic_store_n(&d->unit_state, packed, __ATOMIC_RELAXED);
 __atomic_store_n(&d->unit_generation, r->generation, __ATOMIC_RELEASE);
}

/* The stream's worker, every pass: its store's lead and whether it builds, for the service thread's decision; the
   answer is that decision as last made (live_priority.h). Atomics only: the worker never waits here. */
static int source_hold(void *context, uint32_t lead_ms, int building)
{
 const struct live_reader *r = context;
 struct live_deck *d = &decks[r->deck];
 if (__atomic_load_n(&d->bound, __ATOMIC_ACQUIRE) != r->generation) return 0;
 __atomic_store_n(&d->lead_ms, lead_ms, __ATOMIC_RELAXED);
 __atomic_store_n(&d->building, building ? 1u : 0u, __ATOMIC_RELAXED);
 __atomic_store_n(&d->lead_generation, r->generation, __ATOMIC_RELEASE);
 return __atomic_load_n(&d->hold, __ATOMIC_ACQUIRE) == r->generation;
}

static void source_release(void *context)
{
 struct live_reader *r = context;
 uint32_t mine = r->generation;
 /* Only this stream's own claim is dropped: a newer stream of the deck keeps its own. */
 __atomic_compare_exchange_n(&decks[r->deck].bound, &mine, 0, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
 free(r);
}

static const struct xz_oc_page_source page_source = {source_page, source_have, source_report, source_release, source_coverage,
                                                     source_state, source_hold};

/* ---- the stem engine ------------------------------------------------------------------------- */

void xz_live_stems_track(int deck, uint32_t generation, int candidate)
{
 if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE) || deck < 0 || deck >= LIVE_DECKS) return;
 pthread_mutex_lock(&state_mutex);
 struct live_deck *d = &decks[deck];
 if (d->generation != generation) {
  d->generation = generation;
  d->attempt = 0;
  d->opened = 0;
  d->candidate = 0;
 }
 if (candidate && !d->candidate && __atomic_load_n(&automatic, __ATOMIC_RELAXED) && !d->attempt) d->attempt = 1;
 if (!candidate) d->attempt = 0;
 d->candidate = candidate != 0;
 pthread_mutex_unlock(&state_mutex);
}

static int bundle_ok(const char *b)
{
 for (unsigned i = 0; i < 16; i++)
  if (!((b[i] >= '0' && b[i] <= '9') || (b[i] >= 'a' && b[i] <= 'f'))) return 0;
 return b[16] == 0;
}

int xz_live_stems_listed(int deck, uint32_t generation, struct xz_oc_live *out)
{
 if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE) || deck < 0 || deck >= LIVE_DECKS || !out) return 0;
 struct ls_bus_session session;
 int listed = 0;
 pthread_mutex_lock(&state_mutex);
 struct live_deck *d = &decks[deck];
 int known = seen.have_session[deck];
 session = seen.session[deck];
 if (!known || session.generation != generation ||
     (session.state != LS_LISTED && session.state != LS_RECEIVING && session.state != LS_COMPLETE) ||
     !bundle_ok(session.bundle) || !session.frames || !session.page_count || session.page_count > LS_MAX_PAGES ||
     (session.codec != 1 && session.codec != 3 && session.codec != 4)) {
  pthread_mutex_unlock(&state_mutex);
  return 0;
 }
 if (d->generation == generation && d->candidate && d->attempt && d->opened != generation) {
  struct live_reader *r = calloc(1, sizeof *r);
  if (r) {
   r->deck = deck;
   r->generation = generation;
   memcpy(r->bundle, session.bundle, 17);
   out->frames = session.frames;
   out->codec = session.codec;
   out->page_count = session.page_count;
   out->source = &page_source;
   out->context = r;
   out->deck_frames = 0; /* the caller knows the deck's frames */
   d->opened = generation;
   __atomic_store_n(&d->playhead_page, LS_NO_PAGE, __ATOMIC_RELAXED);
   __atomic_store_n(&d->chunks, 0, __ATOMIC_RELAXED);
   __atomic_store_n(&d->built, 0, __ATOMIC_RELAXED);
   __atomic_store_n(&d->covered, 0, __ATOMIC_RELAXED);
   __atomic_store_n(&d->bound, generation, __ATOMIC_RELEASE);
   listed = 1;
  }
 }
 pthread_mutex_unlock(&state_mutex);
 return listed;
}

/* ---- controls -------------------------------------------------------------------------------- */

int xz_live_stems_ask(int deck)
{
 if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE)) return -EOPNOTSUPP;
 if (deck < 0 || deck >= LIVE_DECKS) return -EINVAL;
 int result = -ENOENT;
 pthread_mutex_lock(&state_mutex);
 struct live_deck *d = &decks[deck];
 if (d->generation && d->candidate) {
  /* While a stream is open the ask stands; otherwise this is a new try. */
  if (__atomic_load_n(&d->bound, __ATOMIC_ACQUIRE) != d->generation) {
   d->attempt = d->attempt + 1 ? d->attempt + 1 : 1;
   d->opened = 0;
  }
  result = 0;
 }
 pthread_mutex_unlock(&state_mutex);
 return result;
}

int xz_live_stems_cancel(int deck)
{
 if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE)) return -EOPNOTSUPP;
 if (deck < 0 || deck >= LIVE_DECKS) return -EINVAL;
 pthread_mutex_lock(&state_mutex);
 decks[deck].attempt = 0;
 pthread_mutex_unlock(&state_mutex);
 return 0;
}

/* ---- the helper process ------------------------------------------------------------------------ */

/* pid must still be our helper: a pid read from the shared file may have been reused since. */
static int is_helper(int32_t pid)
{
 char path[32], line[sizeof XZ_LIVE_HELPER + 1];
 snprintf(path, sizeof path, "/proc/%d/cmdline", (int)pid);
 int fd = open(path, O_RDONLY | O_CLOEXEC);
 if (fd < 0) return 0;
 ssize_t n = read(fd, line, sizeof line);
 close(fd);
 return n == (ssize_t)sizeof line && !memcmp(line, XZ_LIVE_HELPER, sizeof XZ_LIVE_HELPER);
}

static int terminate(int32_t pid)
{
 if (pid <= 0) return 0;
 if (ops.terminate) return ops.terminate(pid);
 return is_helper(pid) && !kill(pid, SIGTERM);
}

static int reap(int32_t pid)
{
 if (pid <= 0) return 1;
 if (ops.reap) return ops.reap(pid);
 int status;
 pid_t r = waitpid(pid, &status, WNOHANG);
 return r == pid || (r < 0 && errno == ECHILD);
}

/* vfork, never fork: the child shares the player's memory until execve, so nothing is copied or write-protected
   and only this thread waits. The child leaves the player's session and descriptors. */
static int32_t spawn(void)
{
 if (ops.spawn) return ops.spawn();
 static char *const argv[] = {(char *)XZ_LIVE_HELPER, (char *)"--iface", (char *)"eth0", (char *)"--bus", (char *)XZ_LIVE_BUS,
                              (char *)"--log", (char *)XZ_LIVE_LOG, NULL};
 static char *const envp[] = {(char *)"PATH=/sbin:/usr/sbin:/bin:/usr/bin", NULL};
 long open_max = sysconf(_SC_OPEN_MAX);
 int last = open_max > 3 && open_max < 65536 ? (int)open_max : 1024;
 pid_t pid = vfork();
 if (pid == 0) {
  setsid();
  for (int fd = 3; fd < last; fd++) close(fd);
  execve(argv[0], argv, envp);
  _exit(127);
 }
 return pid > 0 ? (int32_t)pid : -1;
}

static int helper_file_ok(void)
{
 if (ops.spawn) return 1;
 struct stat st;
 return !stat(XZ_LIVE_HELPER, &st) && S_ISREG(st.st_mode) && !access(XZ_LIVE_HELPER, X_OK);
}

/* ---- the shared file ----------------------------------------------------------------------------- */

/* Sized and zeroed, then the header last: a helper that sees the magic sees a complete layout. A file left by an
   earlier player instance is emptied first, so a helper still attached to it sees the magic go and leaves. */
static int bus_create(void)
{
 struct stat st;
 if (mkdir(XZ_LIVE_DIR, 0755) && errno != EEXIST) return 0;
 if (lstat(XZ_LIVE_DIR, &st) || !S_ISDIR(st.st_mode)) return 0;
 int fd = open(XZ_LIVE_BUS, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
 if (fd < 0) return 0;
 struct ls_bus *map = MAP_FAILED;
 if (!ftruncate(fd, 0) && !ftruncate(fd, (off_t)sizeof(struct ls_bus)))
  map = xz_lowzone_mmap(sizeof(struct ls_bus), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
 close(fd);
 if (map == MAP_FAILED) return 0;
 pthread_mutex_lock(&state_mutex);
 memset(&seen, 0, sizeof seen);
 for (unsigned d = 0; d < LIVE_DECKS; d++) {
  map->wish[d].want_page = LS_NO_PAGE;
  memset(&decks[d].written, 0, sizeof decks[d].written);
  decks[d].written.want_page = LS_NO_PAGE;
 }
 pthread_mutex_unlock(&state_mutex);
 map->header.version = LS_BUS_VERSION;
 map->header.size = sizeof(struct ls_bus);
 __atomic_store_n(&map->header.magic, LS_BUS_MAGIC, __ATOMIC_RELEASE);
 __atomic_store_n(&bus, map, __ATOMIC_RELEASE);
 return 1;
}

static void bus_destroy(void)
{
 struct ls_bus *map = __atomic_exchange_n(&bus, NULL, __ATOMIC_ACQ_REL);
 if (!map) return;
 __atomic_store_n(&map->header.magic, 0, __ATOMIC_RELEASE);
 /* A stream worker inside source_page loaded the pointer before the exchange: let it finish its nap. */
 for (unsigned waited = 0; waited < 50; waited++) {
  int busy = 0;
  for (unsigned d = 0; d < LIVE_DECKS; d++) busy |= (int)__atomic_load_n(&decks[d].slot_busy, __ATOMIC_ACQUIRE);
  if (!busy) break;
  struct timespec nap = {0, 2000000};
  nanosleep(&nap, NULL);
 }
 munmap(map, sizeof(struct ls_bus));
 unlink(XZ_LIVE_BUS);
 pthread_mutex_lock(&state_mutex);
 memset(&seen, 0, sizeof seen);
 pthread_mutex_unlock(&state_mutex);
}

/* ---- the service thread ---------------------------------------------------------------------------- */

static int load_record(int deck, uint8_t record[16])
{
 if (ops.loaded) return ops.loaded(deck, record);
 uint8_t again[16];
 uint32_t at = LIVE_TOTAL_WK + 0x1610u + (uint32_t)deck * 0x60u;
 if (xz_read_memory(at, record, 16) || xz_read_memory(at, again, 16) || memcmp(record, again, 16)) return -1;
 return 0;
}

/* A consistent copy for a thread that may sleep: up to 10 ms of 250 us naps while the writer is inside. */
static int seq_read_patient(const void *section, size_t size, void *out)
{
 for (unsigned round = 0; round < 40; round++) {
  if (ls_seq_read(section, size, out)) return 1;
  struct timespec nap = {0, 250000};
  nanosleep(&nap, NULL);
 }
 return 0;
}

/* ram/budget.c; absent in host tests of this file that do not link the RAM tracks. */
extern void xz_ram_remote_fetch_seen(void) __attribute__((weak));

/* Round 6: while the helper says a stems server reads a deck's track from this unit, the RAM copies of loaded tracks
   (the mods' own bulk reader of the stick) wait as in a track load (ram/budget.c). Off for an A/B on one player:
   the file /dev/shm/xz-live-fetch-hold.off, looked at once a second. Service thread only. */
static void fetch_hold(const struct ls_bus_helper *helper, uint64_t now)
{
 static uint64_t checked_us;
 static int off;
 if (!helper->fetch_decks || !xz_ram_remote_fetch_seen) return;
 if (!checked_us || now - checked_us >= 1000000u) {
  checked_us = now ? now : 1u;
  off = access("/dev/shm/xz-live-fetch-hold.off", F_OK) == 0;
 }
 if (!off) xz_ram_remote_fetch_seen();
}

/* Service thread, every tick: the helper's sections into `seen`. A section that cannot be read keeps its copy. */
static void refresh(const struct ls_bus *b)
{
 struct ls_bus_helper helper;
 struct ls_bus_session session[LIVE_DECKS];
 int have_helper = seq_read_patient(&b->helper, sizeof helper, &helper), have[LIVE_DECKS];
 for (int d = 0; d < LIVE_DECKS; d++) have[d] = seq_read_patient(&b->session[d], sizeof session[d], &session[d]);
 if (have_helper && helper_fresh(&helper, now_us())) fetch_hold(&helper, now_us());
 pthread_mutex_lock(&state_mutex);
 if (have_helper) seen.helper = helper;
 for (int d = 0; d < LIVE_DECKS; d++)
  if (have[d]) { seen.session[d] = session[d]; seen.have_session[d] = 1; }
 pthread_mutex_unlock(&state_mutex);
}

static void supervise(uint64_t now)
{
 /* seen.helper is written by this thread only: it may read it without the lock. A helper counts as gone when
    its heartbeat is old, never because one read found it writing. */
 int alive = helper_fresh(&seen.helper, now);
 if (sup.dying > 0 && reap(sup.dying)) sup.dying = 0;
 if (sup.child > 0 && reap(sup.child)) sup.child = 0;
 int present = helper_file_ok();
 __atomic_store_n(&sup.helper_present, present, __ATOMIC_RELAXED);
 if (alive) return;
 if (!present) {
  if (!sup.logged_missing) { say("helper missing: " XZ_LIVE_HELPER); sup.logged_missing = 1; }
  return;
 }
 sup.logged_missing = 0;
 if (sup.last_start_us && now - sup.last_start_us < XZ_LIVE_RESTART_US) return;
 if (sup.child > 0) { /* started but silent for 30 s: replace it */
  terminate(sup.child);
  sup.dying = sup.child;
  sup.child = 0;
 }
 sup.child = spawn();
 sup.last_start_us = now ? now : 1;
 __atomic_store_n(&sup.starts, sup.starts + 1, __ATOMIC_RELAXED);
 say(sup.child > 0 ? "helper started" : "helper could not be started");
}

/* Round 6 (2026-11-27, r155 with the owner's OverCue Desktop): every READ of the unit's Link file service opens, reads
   and closes the file through the stick's exFAT FUSE daemon, one thread that the stock system pins to core 0 (init's
   affinity), and core 0 stays 97-100 % busy with the stock real-time UI threads. Under four-deck play a READ then waits
   past OverCue's resend timer (about 100 ms): it sent 22,875 READ calls for 6,317 answered READs (3.6 a READ, idle
   1.46), the duplicates multiplied the service's work and OverCue gave up when a READ took 1.5-3.3 s ("track fetch" /
   "export.pdb fetch" failed, deck refused). The daemon may also run on core 2 (the I/O core: NFS threads RR 39, the USB
   host interrupt); it stays below every real-time thread there. Checked every 5 s on the service thread (a stick
   remount starts a new daemon); one process name read per check while the daemon lives. Off for an A/B on one player:
   the file /dev/shm/xz-stick-cores.off (back to core 0 within 5 s). Linux only. */
static void stick_daemon_cores(uint64_t now)
{
#if defined(__linux__) && defined(__arm__)
 static uint64_t at_us;
 static int pid, applied_mask;
 if (now < at_us) return;
 at_us = now + 5000000u;
 int off = access("/dev/shm/xz-stick-cores.off", F_OK) == 0, want = off ? 1 : 5;
 char path[64], name[32];
 if (pid) {
  snprintf(path, sizeof path, "/proc/%d/comm", pid);
  FILE *f = fopen(path, "re");
  int alive = f && fgets(name, sizeof name, f) && !strncmp(name, "mount.exfat-fus", 15);
  if (f) fclose(f);
  if (!alive) pid = applied_mask = 0;
 }
 if (!pid) {
  DIR *dir = opendir("/proc");
  struct dirent *e;
  while (dir && (e = readdir(dir)) && !pid) {
   if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
   snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
   FILE *f = fopen(path, "re");
   if (f && fgets(name, sizeof name, f) && !strncmp(name, "mount.exfat-fus", 15)) pid = atoi(e->d_name);
   if (f) fclose(f);
  }
  if (dir) closedir(dir);
 }
 if (!pid || applied_mask == want) return;
 cpu_set_t set;
 CPU_ZERO(&set);
 CPU_SET(0, &set);
 if (want & 4) CPU_SET(2, &set);
 if (!sched_setaffinity(pid, sizeof set, &set)) {
  applied_mask = want;
  char line[96];
  snprintf(line, sizeof line, "stick daemon %d may run on %s", pid, want & 4 ? "cores 0 and 2" : "core 0 (stock)");
  say(line);
 }
#else
 (void)now;
#endif
}

/* ram/budget.c: a track loads on some deck (stock decks 1/2 and DECK 3/4 mark it). Round 6 (2026-11-27, r154 with the
   owner's OverCue Desktop): deck 2's ask was fetched while DECK 4 loaded and OverCue's job failed ("track fetch") at
   that moment. The helper holds a deck's first ask while this stands, so the provider reads the stick after the load. */
extern int xz_ram_track_load_window(void) __attribute__((weak));

static void wishes(struct ls_bus *b)
{
 uint32_t stick_busy = xz_ram_track_load_window && xz_ram_track_load_window() ? 1u : 0u;
 for (int deck = 0; deck < LIVE_DECKS; deck++) {
  struct live_deck *d = &decks[deck];
  struct ls_bus_wish w;
  memset(&w, 0, sizeof w);
  w.want_page = LS_NO_PAGE;
  uint8_t record[16];
  int known = !load_record(deck, record);
  pthread_mutex_lock(&state_mutex);
  w.generation = d->generation;
  if (known && d->generation) {
   uint32_t state, key;
   memcpy(&state, record, 4);
   memcpy(&key, record + 12, 4);
   if (state != 7 && state != 9 && key && key != UINT32_MAX && record[9]) {
    w.loaded = 1;
    w.source = record[8] >= 1 && record[8] <= 6 ? record[8] : (uint8_t)(deck + 1);
    w.slot = record[9];
    w.kind = record[10];
    w.key = key;
   }
  }
  w.ask = d->candidate && w.loaded ? d->attempt : 0;
  w.stick_busy = stick_busy;
  uint32_t bound = __atomic_load_n(&d->bound, __ATOMIC_ACQUIRE);
  const struct ls_bus_session *session = seen.have_session[deck] ? &seen.session[deck] : NULL;
  if (bound && bound == d->generation) {
   uint32_t chunks = __atomic_load_n(&d->chunks, __ATOMIC_RELAXED), built = __atomic_load_n(&d->built, __ATOMIC_RELAXED);
   w.bound = 1;
   w.want_page = __atomic_load_n(&d->playhead_page, __ATOMIC_RELAXED);
   if (session && session->generation == d->generation && session->page_count) {
    w.required = session->page_count;
    w.resident = chunks ? (uint32_t)((uint64_t)built * session->page_count / chunks) : 0;
   }
   /* WAVEFORMS_READY only once a screen took this track's whole live stem waveform (audio/stem_wave.h). */
   if (xz_audio_live_stem_wave_delivered && xz_audio_live_stem_wave_delivered(deck) == d->generation) w.waves = d->generation;
  }
  if (memcmp(&w, &d->written, sizeof w)) { /* seq is 0 in both: the file's own counter is never copied */
   struct ls_bus_wish *out = &b->wish[deck];
   ls_seq_write_begin(&out->seq);
   memcpy((char *)out + sizeof out->seq, (const char *)&w + sizeof w.seq, sizeof w - sizeof w.seq);
   ls_seq_write_end(&out->seq);
   d->written = w;
  }
  /* A track that turned listed: the stem preparation worker opens the stream. */
  int listed = d->candidate && d->attempt && d->opened != d->generation && session && session->generation == d->generation &&
               (session->state == LS_LISTED || session->state == LS_RECEIVING || session->state == LS_COMPLETE);
  pthread_mutex_unlock(&state_mutex);
  void (*call)(void) = __atomic_load_n(&wake, __ATOMIC_ACQUIRE);
  if (listed && call) call();
 }
}

static void *service_main(void *unused)
{
 (void)unused;
#if defined(__linux__) && defined(__arm__)
 struct sched_param priority = {0};
 pthread_setschedparam(pthread_self(), SCHED_OTHER, &priority);
 if (sysconf(_SC_NPROCESSORS_ONLN) >= 4) {
  cpu_set_t mask;
  CPU_ZERO(&mask);
  CPU_SET(0, &mask);
  CPU_SET(2, &mask);
  pthread_setaffinity_np(pthread_self(), sizeof mask, &mask);
 }
 setpriority(PRIO_PROCESS, 0, 10);
 prctl(PR_SET_NAME, "XZLiveStems", 0, 0, 0);
#endif
 uint64_t bus_retry_us = 0;
 while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
  uint64_t now = now_us();
  struct ls_bus *b = __atomic_load_n(&bus, __ATOMIC_ACQUIRE);
  if (!b && now >= bus_retry_us) {
   if (!bus_create()) {
    if (!sup.bus_failed) say("the shared file could not be created");
    sup.bus_failed = 1;
    bus_retry_us = now + 5000000u;
   } else sup.bus_failed = 0;
   b = __atomic_load_n(&bus, __ATOMIC_ACQUIRE);
  }
  if (b) {
   refresh(b);
   supervise(now);
   wishes(b);
   prio_tick();
   progress_tick();
  }
  stick_daemon_cores(now);
  struct timespec nap = {0, 100000000};
  nanosleep(&nap, NULL);
 }
 if (sup.child > 0) {
  terminate(sup.child);
  for (unsigned waited = 0; waited < 100 && !reap(sup.child); waited++) {
   struct timespec nap = {0, 10000000};
   nanosleep(&nap, NULL);
  }
  sup.child = 0;
 }
 bus_destroy();
 return NULL;
}

static int start_locked(int automatic_mode)
{
 if (started) return 0;
 if (joinable) { pthread_join(service, NULL); joinable = 0; } /* the one the setting stopped */
 __atomic_store_n(&automatic, automatic_mode, __ATOMIC_RELAXED);
 switch_on = 1;
 memset(decks, 0, sizeof decks);
 memset(&sup, 0, sizeof sup);
 xz_live_prio_reset(&prio);
 pthread_mutex_lock(&state_mutex);
 memset(&known_server, 0, sizeof known_server);
 pthread_mutex_unlock(&state_mutex);
 __atomic_store_n(&running, 1, __ATOMIC_RELEASE);
 if (pthread_create(&service, NULL, service_main, NULL)) {
  __atomic_store_n(&running, 0, __ATOMIC_RELEASE);
  switch_on = 0;
  say("the service thread could not be created; live stems stay off");
  return -1;
 }
 started = joinable = 1;
 say(automatic_mode ? "on (every track without prepared stems asks)" : "on (a deck asks when told to)");
 return 0;
}

/* wait 0: the thread is told to stop and leaves by itself (it stops the helper and removes the shared file on
   its way out); the join happens at the next start or at the final stop, so the UI thread never waits on it. */
static void stop_locked(int wait)
{
 if (started) {
  __atomic_store_n(&running, 0, __ATOMIC_RELEASE);
  started = 0;
  switch_on = 0;
 }
 if (wait && joinable) { pthread_join(service, NULL); joinable = 0; }
}

int xz_live_stems_start(void)
{
 const char *value = getenv("XZ_MODS_LIVE_STEMS");
 int automatic_mode = value && !strcmp(value, "auto");
 int on = automatic_mode || (value && value[0] == '1' && !value[1]);
 pthread_mutex_lock(&lifecycle);
 from_environment = value && value[0];
 int rc = on ? start_locked(automatic_mode) : 0; /* off: nothing is created */
 pthread_mutex_unlock(&lifecycle);
 return rc;
}

/* The MODS setting LIVE STEMS: on starts the service with every track without prepared stems asking by
   itself (there is no per-deck ask control on any screen); off stops it, and a deck playing live stems goes
   back to its own audio. XZ_MODS_LIVE_STEMS, when set, wins (said once). */
int xz_live_stems_set_enabled(int on)
{
 pthread_mutex_lock(&lifecycle);
 int rc = 0;
 if (from_environment) {
  static int said;
  if (!said) { said = 1; say("XZ_MODS_LIVE_STEMS is set: the MODS setting is not applied"); }
 } else if (on) rc = start_locked(1);
 else stop_locked(0);
 pthread_mutex_unlock(&lifecycle);
 return rc;
}

void xz_live_stems_stop(void)
{
 pthread_mutex_lock(&lifecycle);
 stop_locked(1);
 pthread_mutex_unlock(&lifecycle);
}

/* ---- status ------------------------------------------------------------------------------------------ */

static const char *const state_names[] = {"OFF", "NO PROVIDER", "IDLE", "UNSUPPORTED", "ASKED", "LISTED", "RECEIVING",
                                          "COMPLETE", "REFUSED", "PROVIDER LOST", "ERROR"};

struct deck_view {
 uint32_t state, key, generation, published, pages, sample_rate, fetched, waited_ms_max, detail, attempt;
 uint8_t source, slot, kind;
 char bundle[17], error[64];
};

static void view(int deck, struct deck_view *v, struct ls_bus_helper *helper)
{
 memset(v, 0, sizeof *v);
 struct ls_bus_session session;
 struct ls_bus_wish wish;
 int have_wish = 1;
 pthread_mutex_lock(&state_mutex);
 const struct live_deck *d = &decks[deck];
 wish = d->written;
 v->generation = d->generation;
 v->attempt = d->attempt;
 int candidate = d->candidate;
 *helper = seen.helper;
 session = seen.session[deck];
 int have_session = seen.have_session[deck];
 pthread_mutex_unlock(&state_mutex);
 v->fetched = __atomic_load_n(&decks[deck].fetched, __ATOMIC_RELAXED);
 v->waited_ms_max = __atomic_load_n(&decks[deck].waited_ms_max, __ATOMIC_RELAXED);
 if (have_wish) { v->key = wish.key; v->source = wish.source; v->slot = wish.slot; v->kind = wish.kind; }
 uint64_t now = now_us();
 int helper_alive = helper_fresh(helper, now);
 int provider = helper_alive && helper->provider_present;
 if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE)) { v->state = LS_OFF; return; }
 v->state = provider ? LS_IDLE : LS_NO_PROVIDER;
 if (!v->generation) return;
 if (!candidate || !wish.loaded) { v->state = LS_UNSUPPORTED; return; }
 if (!have_session || !helper_alive || session.generation != v->generation) return;
 v->state = session.state == LS_LOST && !session.bundle[0] && !provider ? LS_NO_PROVIDER : session.state;
 if (v->state > LS_ERROR) v->state = LS_ERROR;
 memcpy(v->bundle, session.bundle, 16);
 v->pages = session.page_count;
 v->sample_rate = session.sample_rate;
 v->detail = session.detail;
 v->published = session.published[0];
 for (unsigned f = 1; f < 3; f++) if (session.published[f] < v->published) v->published = session.published[f];
 for (unsigned i = 0; i + 1 < sizeof v->error && session.error[i]; i++) {
  char c = session.error[i];
  v->error[i] = c >= 32 && c < 127 && c != '"' && c != '\\' ? c : '?';
 }
}

int xz_live_stems_bench(int deck, int action, int32_t out[4])
{
 memset(out, 0, 4 * sizeof *out);
 struct ls_bus_helper helper;
 struct deck_view v;
 if (deck == 4) {
  if (action) return -EINVAL;
  view(0, &v, &helper);
  int alive = helper_fresh(&helper, now_us());
  out[0] = (xz_live_stems_on() ? 1 : 0) | (alive ? 2 : 0) | (alive && helper.provider_present ? 4 : 0) | (__atomic_load_n(&automatic, __ATOMIC_RELAXED) && xz_live_stems_on() ? 8 : 0);
  out[1] = (int32_t)((uint32_t)helper.provider_ip[0] << 24 | (uint32_t)helper.provider_ip[1] << 16 | (uint32_t)helper.provider_ip[2] << 8 | helper.provider_ip[3]);
  out[2] = (int32_t)helper.rpc_timeouts;
  out[3] = (int32_t)__atomic_load_n(&sup.starts, __ATOMIC_RELAXED);
  return 0;
 }
 if (deck < 0 || deck >= LIVE_DECKS || action < 0 || action > 2) return -EINVAL;
 int result = action == 1 ? xz_live_stems_ask(deck) : action == 2 ? xz_live_stems_cancel(deck) : 0;
 view(deck, &v, &helper);
 out[0] = (int32_t)v.state;
 out[1] = (int32_t)v.published;
 out[2] = (int32_t)v.pages;
 out[3] = (int32_t)v.fetched;
 return result;
}

/* The stock mixer's on-air state for a stock deck's channel (channel fader and crossfader), as the ON AIR lamp
   shows it (manual p.70): UiGetMixerOnAir's object +0x50 is the MixerCpuCom, its word +0x194 holds a byte per
   channel (deck 1 bits 24-31, deck 2 bits 16-23, 1 = on air). Firmware 1.26; the two functions' first instructions
   are checked once (the same guard as shell_runtime.c's G_ON_AIR), so another firmware reads as unknown (-1).
   Service thread only: three 4-byte reads of the player's memory a tick, as load_record does.
   For unit measurements only (nobody can move a fader from here): the file /dev/shm/xz-live-on-air.test, looked at once
   a second, overrides it while it exists: its first two characters are decks 1 and 2, '1' on air, '0' not. */
#define LIVE_ON_AIR_ROOT 0x1c8981cu
#define LIVE_ON_AIR_TEST "/dev/shm/xz-live-on-air.test"
static int on_air_test(int deck)
{
 static uint64_t checked_us;
 static char text[2];
 static int present;
 uint64_t now = now_us();
 if (!checked_us || now - checked_us >= 1000000u) {
  checked_us = now ? now : 1u;
  present = 0;
  int fd = open(LIVE_ON_AIR_TEST, O_RDONLY | O_CLOEXEC);
  if (fd >= 0) {
   present = read(fd, text, 2) == 2 && (text[0] == '0' || text[0] == '1') && (text[1] == '0' || text[1] == '1');
   close(fd);
  }
 }
 return present ? text[deck ? 1 : 0] == '1' : -2;
}
static int mixer_on_air(int deck)
{
 if (ops.on_air) return ops.on_air(deck);
 if (deck >= 0 && deck <= 1) {
  int test = on_air_test(deck);
  if (test != -2) return test;
 }
 static int guard = -1; /* service thread only */
 if (guard < 0) {
  static const unsigned char mixer_on_air_code[16] = {0x88, 0x30, 0x9f, 0xe5, 0x10, 0x40, 0x2d, 0xe9, 0x00, 0x40, 0xa0, 0xe1, 0x00, 0x00, 0x93, 0xe5};
  static const unsigned char onair_state_code[16] = {0x94, 0x31, 0x90, 0xe5, 0x00, 0x00, 0xa0, 0xe3, 0x08, 0xd0, 0x4d, 0xe2, 0x53, 0x14, 0xe7, 0xe7};
  unsigned char a[16], b[16];
  uint32_t literal = 0;
  guard = !xz_read_memory(0xc8728u, a, 16) && !memcmp(a, mixer_on_air_code, 16) && !xz_read_memory(0x25c8e0u, b, 16) &&
          !memcmp(b, onair_state_code, 16) && !xz_read_memory(0xc87b8u, &literal, 4) && literal == LIVE_ON_AIR_ROOT;
 }
 if (!guard || deck < 0 || deck > 1) return -1;
 uint32_t root = 0, mixer = 0, state = 0;
 if (xz_read_memory(LIVE_ON_AIR_ROOT, &root, 4) || root < 0x10000u || (root & 3u) || root > UINT32_MAX - 0x54u) return -1;
 if (xz_read_memory(root + 0x50u, &mixer, 4) || mixer < 0x10000u || (mixer & 3u) || mixer > UINT32_MAX - 0x198u) return -1;
 if (xz_read_memory(mixer + 0x194u, &state, 4)) return -1;
 return ((state >> (deck ? 16 : 24)) & 0xffu) == 1u;
}

/* Service thread, every tick: which deck's store the stems server feeds (live_priority.h), published as one atomic
   per deck that the stream's worker reads before each build pass. Its state (prio) lives on this thread only. */
static uint32_t prio_ms(void) { return (uint32_t)(now_us() / 1000u); }
static void prio_tick(void)
{
 struct xz_live_prio_in in[LIVE_DECKS];
 struct ls_bus_session sess[LIVE_DECKS];
 int have_sess[LIVE_DECKS];
 memset(in, 0, sizeof in);
 pthread_mutex_lock(&state_mutex);
 for (int deck = 0; deck < LIVE_DECKS; deck++) {
  have_sess[deck] = seen.have_session[deck];
  sess[deck] = seen.session[deck];
 }
 pthread_mutex_unlock(&state_mutex);
 for (int deck = 0; deck < LIVE_DECKS; deck++) {
  struct live_deck *d = &decks[deck];
  uint32_t bound = __atomic_load_n(&d->bound, __ATOMIC_ACQUIRE);
  int32_t on_air = mixer_on_air(deck);
  __atomic_store_n(&d->on_air, on_air, __ATOMIC_RELAXED);
  if (!bound) continue;
  in[deck].generation = bound;
  in[deck].on_air = on_air;
  int has_pages = 1;
  if (have_sess[deck] && sess[deck].generation == bound) {
   in[deck].sample_rate = sess[deck].sample_rate;
   uint32_t min_pub = sess[deck].published[0];
   for (unsigned f = 1; f < 3; f++) if (sess[deck].published[f] < min_pub) min_pub = sess[deck].published[f];
   /* A deck still separating on the provider (LS_ASKED or LS_LISTED with 0 single pages published) is not
      fetching pages over NFS yet and must not hold a cached deck from downloading at full speed. */
   has_pages = (sess[deck].state == LS_RECEIVING || sess[deck].state == LS_COMPLETE) && min_pub > 0;
  }
  if (__atomic_load_n(&d->unit_generation, __ATOMIC_ACQUIRE) == bound) {
   uint32_t u = __atomic_load_n(&d->unit_state, __ATOMIC_RELAXED);
   in[deck].playing = (int)((u >> 1) & 1u);
   in[deck].need = u >> 8;
  }
  if (__atomic_load_n(&d->lead_generation, __ATOMIC_ACQUIRE) == bound) {
   in[deck].building = has_pages && (int)__atomic_load_n(&d->building, __ATOMIC_RELAXED);
   in[deck].lead_ms = __atomic_load_n(&d->lead_ms, __ATOMIC_RELAXED);
  }
 }
 struct xz_live_prio_out out;
 xz_live_prio_step(&prio, in, prio_ms(), &out);
 for (int deck = 0; deck < LIVE_DECKS; deck++) {
  struct live_deck *d = &decks[deck];
  __atomic_store_n(&d->rank, out.rank[deck], __ATOMIC_RELAXED);
  __atomic_store_n(&d->wait_deck, out.hold[deck] && out.owner >= 0 && out.owner != deck ? (uint32_t)out.owner + 1u : 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&d->hold, out.hold[deck] ? in[deck].generation : 0u, __ATOMIC_RELEASE);
 }
 if (out.changed && out.owner >= 0) {
  static const char *const ranks[] = {"paused", "playing", "playing on air"};
  char line[120];
  snprintf(line, sizeof line, "deck %d has the stems server first (%s); deck %d waits", out.owner + 1,
           ranks[out.rank[out.owner] < 3 ? out.rank[out.owner] : 0], out.owner ? 1 : 2);
  say(line);
 }
}

/* Service thread, every tick: each deck's way toward usable stems (live_progress.h) and the stems server it
   talks to. Copies and arithmetic only. */
static void progress_tick(void)
{
 uint64_t now = now_us();
 struct ls_bus_helper helper;
 for (int deck = 0; deck < LIVE_DECKS; deck++) {
  struct deck_view v;
  view(deck, &v, &helper);
  struct live_deck *d = &decks[deck];
  struct xz_live_progress_in in = {
   .now_us = now, .generation = v.generation, .attempt = v.attempt, .state = v.state, .detail = v.detail,
   .published = v.published, .pages = v.pages,
   .usable = v.generation && __atomic_load_n(&d->covered, __ATOMIC_ACQUIRE) == v.generation &&
             __atomic_load_n(&d->bound, __ATOMIC_ACQUIRE) == v.generation,
   .chunks = __atomic_load_n(&d->chunks, __ATOMIC_RELAXED), .built = __atomic_load_n(&d->built, __ATOMIC_RELAXED)};
  if (!in.usable) in.chunks = in.built = 0;
  in.covers = v.generation && __atomic_load_n(&d->cover_now, __ATOMIC_ACQUIRE) == v.generation;
  in.wait_deck = __atomic_load_n(&d->hold, __ATOMIC_ACQUIRE) == v.generation && v.generation ? (uint8_t)__atomic_load_n(&d->wait_deck, __ATOMIC_RELAXED) : 0;
  /* Until the stream's first state report for this track (it opens once the track is listed): being lined up, so
     the words for a paused deck never show before the stream said the deck stands still (unit, r151: one sample of
     them on a playing deck in that gap). */
  in.lining = 1;
  if (v.generation && __atomic_load_n(&d->unit_generation, __ATOMIC_ACQUIRE) == v.generation) {
   uint32_t u = __atomic_load_n(&d->unit_state, __ATOMIC_RELAXED);
   in.aligned = (int)(u & 1u);
   in.moving = (int)((u >> 1) & 1u);
   in.lining = (int)((u >> 2) & 1u);
   in.need = u >> 8;
  }
  pthread_mutex_lock(&state_mutex);
  xz_live_progress_step(&d->tracker, &in, &d->progress);
  pthread_mutex_unlock(&state_mutex);
 }
 if (helper_fresh(&helper, now) && helper.provider_present &&
     (!(helper.provider_flags & LS_HELPER_VALID) || (helper.provider_flags & LS_HELPER_ANSWERED))) {
  pthread_mutex_lock(&state_mutex);
  known_server.ever = 1; /* LOST afterwards means a server that answered went away */
  memcpy(known_server.ip, helper.provider_ip, 4);
  for (unsigned i = 0; i < 20; i++) {
   char c = helper.provider_name[i];
   known_server.name[i] = c >= 32 && c < 127 ? c : c ? '?' : 0;
  }
  known_server.name[20] = 0;
  pthread_mutex_unlock(&state_mutex);
 }
}

/* A stems server was heard since LIVE STEMS went on: one answers or is heard now, or one answered before. */
static int server_heard(void)
{
 pthread_mutex_lock(&state_mutex);
 struct ls_bus_helper helper = seen.helper;
 int ever = known_server.ever;
 pthread_mutex_unlock(&state_mutex);
 return ever || (helper_fresh(&helper, now_us()) && helper.provider_present);
}

static int progress_copy(int deck, struct xz_live_progress *out)
{
 if (!out) return 0;
 memset(out, 0, sizeof *out);
 out->eta_s = -1;
 if (deck < 0 || deck >= LIVE_DECKS || !__atomic_load_n(&running, __ATOMIC_ACQUIRE)) return 0;
 pthread_mutex_lock(&state_mutex);
 *out = decks[deck].progress;
 pthread_mutex_unlock(&state_mutex);
 /* A deck that asks while the server is heard but not answering says so, in place of waiting in silence. */
 if (out->stage >= XZ_LIVE_STAGE_NO_SERVER && out->stage <= XZ_LIVE_STAGE_SEPARATING &&
     xz_live_stems_server(NULL) == XZ_LIVE_SERVER_NOT_ANSWERING) {
  out->stage = XZ_LIVE_STAGE_NOT_ANSWERING;
  out->fill = 0;
  out->indeterminate = 0;
  out->eta_s = -1;
 }
 return out->stage != XZ_LIVE_STAGE_NONE;
}

/* LIVE STEMS is on by default (settings.h XZ_LIVE_STEMS_*): until a stems server was heard, a deck that found none
   shows nothing, as with LIVE STEMS off. The status port keeps the deck's own stage (progress_copy). */
int xz_live_stems_progress(int deck, struct xz_live_progress *out)
{
 int shown = progress_copy(deck, out);
 if (shown && out->stage == XZ_LIVE_STAGE_NO_SERVER && !server_heard()) {
  memset(out, 0, sizeof *out);
  out->eta_s = -1;
  return 0;
 }
 return shown;
}

int xz_live_stems_sign(void)
{
 int state = xz_live_stems_server(NULL);
 return state == XZ_LIVE_SERVER_SEARCHING && !server_heard() ? XZ_LIVE_SERVER_OFF : state;
}

int xz_live_stems_server(struct xz_live_server *out)
{
 struct xz_live_server none;
 if (!out) out = &none;
 memset(out, 0, sizeof *out);
 if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE)) return out->state = XZ_LIVE_SERVER_OFF;
 pthread_mutex_lock(&state_mutex);
 struct ls_bus_helper helper = seen.helper;
 int ever = known_server.ever;
 memcpy(out->ip, known_server.ip, 4);
 memcpy(out->name, known_server.name, sizeof out->name);
 pthread_mutex_unlock(&state_mutex);
 uint64_t now = now_us();
 int present = helper_fresh(&helper, now) && helper.provider_present;
 uint8_t flags = present ? helper.provider_flags : 0;
 int answered = !(flags & LS_HELPER_VALID) || (flags & LS_HELPER_ANSWERED);
 if (present) {
  memcpy(out->ip, helper.provider_ip, 4);
  out->age_ms = now > helper.provider_heard_us ? (uint32_t)((now - helper.provider_heard_us) / 1000u) : 0;
  if (!answered) {
   memset(out->name, 0, sizeof out->name);
   for (unsigned i = 0; i < 20; i++) {
    char c = helper.provider_name[i];
    out->name[i] = c >= 32 && c < 127 ? c : c ? '?' : 0;
   }
  }
  out->broadcast = (flags & LS_HELPER_BROADCAST) != 0;
  out->several = (flags & LS_HELPER_SEVERAL) != 0;
 }
 out->state = present && answered ? XZ_LIVE_SERVER_CONNECTED
              : present && (flags & LS_HELPER_NOT_ANSWERING) ? XZ_LIVE_SERVER_NOT_ANSWERING
              : present ? XZ_LIVE_SERVER_SEARCHING
              : ever ? XZ_LIVE_SERVER_LOST : XZ_LIVE_SERVER_SEARCHING;
 return out->state;
}

int xz_live_stems_note(int deck, char *out, size_t capacity, char *brief, size_t brief_capacity)
{
 if (!out || capacity < 2 || deck < 0 || deck >= LIVE_DECKS) return 0;
 out[0] = 0;
 if (brief && brief_capacity) brief[0] = 0;
 struct xz_live_progress p;
 if (!xz_live_stems_progress(deck, &p)) return 0;
 const char *full, *short_words;
 int level = xz_live_stage_words(p.stage, p.turn_deck, p.all_in, &full, &short_words);
 if (!level) return 0; /* usable or complete: the stem buttons say it */
 char words[48];
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
 snprintf(words, sizeof words, full, (unsigned)p.turn_deck);
 snprintf(out, capacity, "LIVE STEMS \xc2\xb7 %s", words);
 if (brief && brief_capacity) snprintf(brief, brief_capacity, short_words, (unsigned)p.turn_deck);
#pragma GCC diagnostic pop
 return level;
}

size_t xz_live_stems_status_json(char *out, size_t capacity)
{
 struct ls_bus_helper helper;
 struct deck_view v[LIVE_DECKS];
 struct xz_live_progress p[LIVE_DECKS];
 for (int d = 0; d < LIVE_DECKS; d++) { view(d, &v[d], &helper); progress_copy(d, &p[d]); }
 static const char *const server_names[XZ_LIVE_SERVER_STATES] = {"off", "searching", "connected", "lost", "not-answering"};
 int server = xz_live_stems_server(NULL);
 int on = xz_live_stems_on();
 uint64_t now = now_us();
 int alive = on && helper_fresh(&helper, now);
 char name[21] = "";
 for (unsigned i = 0; i < 20 && helper.provider_name[i]; i++) {
  char c = helper.provider_name[i];
  name[i] = c >= 32 && c < 127 && c != '"' && c != '\\' ? c : '?';
 }
 int n = snprintf(out, capacity,
                  "{\"on\":%s,\"auto\":%s,\"server\":\"%s\",\"helper\":\"%s\",\"helper_starts\":%u,\"provider\":{\"present\":%s,\"ip\":\"%u.%u.%u.%u\","
                  "\"name\":\"%s\",\"device\":%u,\"age_ms\":%u},\"rpc_calls\":%u,\"rpc_retries\":%u,\"rpc_timeouts\":%u,\"bytes\":%llu,\"decks\":[",
                  on ? "true" : "false", on && __atomic_load_n(&automatic, __ATOMIC_RELAXED) ? "true" : "false", server_names[(unsigned)server < XZ_LIVE_SERVER_STATES ? server : 0],
                  !on ? "off" : alive ? "running" : __atomic_load_n(&sup.helper_present, __ATOMIC_RELAXED) ? "starting" : "missing",
                  __atomic_load_n(&sup.starts, __ATOMIC_RELAXED),
                  alive && helper.provider_present ? "true" : "false", helper.provider_ip[0], helper.provider_ip[1], helper.provider_ip[2],
                  helper.provider_ip[3], name, helper.provider_device,
                  alive && helper.provider_present && now > helper.provider_heard_us ? (unsigned)((now - helper.provider_heard_us) / 1000u) : 0u,
                  helper.rpc_calls, helper.rpc_retries, helper.rpc_timeouts, (unsigned long long)helper.rpc_bytes);
 if (n < 0 || (size_t)n >= capacity) return 0;
 size_t used = (size_t)n;
 for (int d = 0; d < LIVE_DECKS; d++) {
  n = snprintf(out + used, capacity - used,
               "%s{\"deck\":%d,\"state\":%u,\"status\":\"%s\",\"generation\":%u,\"key\":%u,\"source\":%u,\"slot\":%u,\"kind\":%u,"
               "\"bundle\":\"%s\",\"sample_rate\":%u,\"pages\":%u,\"published\":%u,\"fetched\":%u,\"wait_ms_max\":%u,\"error\":\"%s\","
               "\"stage\":%u,\"fill\":%u,\"moving\":%u,\"eta_s\":%d,\"whole\":%u,\"all_in\":%u,\"behind\":%u,"
               "\"rank\":%u,\"on_air\":%d,\"hold\":%u,\"wait_deck\":%u,\"lead_ms\":%u}",
               d ? "," : "", d + 1, v[d].state, state_names[v[d].state], v[d].generation, v[d].key, v[d].source, v[d].slot, v[d].kind,
               v[d].bundle, v[d].sample_rate, v[d].pages, v[d].published, v[d].fetched, v[d].waited_ms_max, v[d].error,
               p[d].stage, p[d].fill, p[d].indeterminate, (int)p[d].eta_s, p[d].whole, p[d].all_in, p[d].behind,
               __atomic_load_n(&decks[d].rank, __ATOMIC_RELAXED), (int)__atomic_load_n(&decks[d].on_air, __ATOMIC_RELAXED),
               __atomic_load_n(&decks[d].hold, __ATOMIC_RELAXED) != 0, __atomic_load_n(&decks[d].wait_deck, __ATOMIC_RELAXED),
               __atomic_load_n(&decks[d].lead_ms, __ATOMIC_RELAXED));
  if (n < 0 || (size_t)n >= capacity - used) return 0;
  used += (size_t)n;
 }
 if (used + 3 > capacity) return 0;
 out[used++] = ']';
 out[used++] = '}';
 out[used] = 0;
 return used;
}
