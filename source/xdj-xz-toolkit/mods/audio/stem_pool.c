/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "stem_pool.h"
#include "../ram/lowzone.h"
#include "../xz_mutex.h"
#include "../clock_compat.h"
#include "../xz_wake.h"
#include "../xz_thread.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__arm__) && defined(__linux__)
#include <fcntl.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/statvfs.h>
#include <unistd.h>
#endif

#if defined(__linux__)
extern int xz_ram_assets_reserve(uint64_t) __attribute__((weak));
extern int xz_ram_assets_reserve_yielding(uint64_t) __attribute__((weak));
extern void xz_ram_assets_publish(uint64_t) __attribute__((weak));
extern void xz_ram_assets_cancel(uint64_t) __attribute__((weak));
extern void xz_ram_assets_release(uint64_t) __attribute__((weak));
extern uint32_t xz_ram_track_refusals(void) __attribute__((weak));
#else
static int (*xz_ram_assets_reserve)(uint64_t);
static int (*xz_ram_assets_reserve_yielding)(uint64_t);
static void (*xz_ram_assets_publish)(uint64_t);
static void (*xz_ram_assets_cancel)(uint64_t);
static void (*xz_ram_assets_release)(uint64_t);
static uint32_t (*xz_ram_track_refusals)(void);
#endif
#define POOL_LEDGER (xz_ram_assets_reserve && xz_ram_assets_publish && xz_ram_assets_cancel && xz_ram_assets_release)

/* Host tests may stand in for the clock and for the system's refusals. The unit has neither hook. */
#if !(defined(__arm__) && defined(__linux__)) && defined(__linux__)
extern uint32_t xz_stem_pool_host_ms(void) __attribute__((weak));
extern int xz_stem_pool_host_refuse(void) __attribute__((weak));
#else
static uint32_t (*xz_stem_pool_host_ms)(void);
static int (*xz_stem_pool_host_refuse)(void);
#endif
/* Host tests: 1 to have the helper thread there too (the unit always has it); and a system that is slow to give an extent. */
#if defined(__linux__)
extern int xz_stem_pool_host_helper(void) __attribute__((weak));
extern void xz_stem_pool_host_alloc(void) __attribute__((weak));
#else
static int (*xz_stem_pool_host_helper)(void);
static void (*xz_stem_pool_host_alloc)(void);
#endif

/* owner: holder index; -1 spare; -2 lost: its holder left without giving it back, so it is never handed on (a
 * reader may still use it) and never released. */
struct pool_extent { void *map; int fd, owner; uint32_t spare_since; /* when it last became a spare (0: no clock then) */ };

static pthread_mutex_t pool_lock = XZ_MUTEX_INITIALIZER;
static struct {
    int joined[XZ_STEM_HOLDERS];
    struct xz_stem_want want[XZ_STEM_HOLDERS];
    uint16_t grant[XZ_STEM_HOLDERS]; /* written under the lock, read with atomics */
    unsigned held[XZ_STEM_HOLDERS];
    unsigned limit, cap, mapped; /* mapped counts allocations under way */
    struct pool_extent extent[XZ_STEM_POOL_EXTENTS];
    uint32_t refusals_seen;
    int track_lowered, refusal_lowered;
    unsigned track_cap, refusal_cap;
    int refusal_why;
    uint32_t track_since, refusal_since; /* 0: not stamped yet (the lowering came through want, without a clock) */
    int helper;           /* the helper thread runs: it alone asks the system for extents and gives them back */
    unsigned filling;     /* allocations the helper has under way (counted in mapped) */
    int refusal_told;     /* atomic: the reason of the helper's last refused allocation, for xz_stem_pool_refusal to give once; 0 none */
} stem_pool = {.limit = XZ_STEM_POOL_EXTENTS, .cap = XZ_STEM_POOL_EXTENTS};
static struct xz_wake pool_wake; /* for the helper: an extent is wanted, or one became a spare */
static _Thread_local int pool_refusal;

static uint32_t pool_now_ms(void) {
    if (xz_stem_pool_host_ms) return xz_stem_pool_host_ms();
    struct timespec t;
    if (xz_clock_gettime_compat(CLOCK_MONOTONIC, &t)) return 1;
    uint32_t ms = (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
    return ms ? ms : 1u;
}

unsigned xz_stem_pool_disk_free_mib(void) {
#if defined(__arm__) && defined(__linux__)
    struct statvfs disk;
    return statvfs("/dev/shm", &disk) ? 0u : (unsigned)(((uint64_t)disk.f_bavail * disk.f_frsize) >> 20);
#else
    return 0u;
#endif
}

/* Room for one more extent on the RAM disk, and 32 MiB to spare (see pool_extent_alloc). One system call. */
static int pool_disk_room(void) {
    if (xz_stem_pool_host_refuse) return xz_stem_pool_host_refuse() != 2;
#if defined(__arm__) && defined(__linux__)
    struct statvfs disk;
    return !statvfs("/dev/shm", &disk) && (uint64_t)disk.f_bavail * disk.f_frsize >= (uint64_t)XZ_STEM_EXTENT_BYTES + (32u << 20);
#else
    return 1;
#endif
}

/* One extent from the system: refusal codes as the store used them. On the unit a RAM-disk file whose pages are
 * written first and mapped afterwards. A plain anonymous mapping would find its pages in page faults, and with free
 * memory at its floor each fault reclaims page cache while it holds the memory-map lock; every thread that then
 * maps or grows memory waits behind it (the DECK 3/4 threads lost 40 ms of audio at a time). Written through the
 * file, the same work happens inside this thread's own write calls. */
static void *pool_extent_alloc(int *fd, int *why) {
    *fd = -1; *why = 0;
    if (xz_stem_pool_host_refuse && (*why = xz_stem_pool_host_refuse())) return NULL;
    if (xz_stem_pool_host_alloc) xz_stem_pool_host_alloc();
    if (POOL_LEDGER && !(xz_ram_assets_reserve_yielding ? xz_ram_assets_reserve_yielding(XZ_STEM_EXTENT_BYTES)
                                                   : xz_ram_assets_reserve(XZ_STEM_EXTENT_BYTES))) { *why = 1; return NULL; }
#if defined(__arm__) && defined(__linux__)
    /* Never run the RAM disk out of blocks: on Linux 3.0 a failing posix_fallocate keeps every page it wrote until
       the file is emptied, and meanwhile any shared mapping of a RAM-disk file whose pages are not yet allocated
       dies with SIGBUS on first touch, and other writers (the log, RAM tracks) fail. Keep 32 MiB spare. */
    void *map = MAP_FAILED;
    int file = -1;
    if (!pool_disk_room()) *why = 2;
    else {
        char name[] = "/dev/shm/xz-ram-flat-XXXXXX";
        file = mkstemp(name);
        *why = 3;
        if (file >= 0) {
            unlink(name);
            if (!fcntl(file, F_SETFD, FD_CLOEXEC) && !posix_fallocate(file, 0, (off_t)XZ_STEM_EXTENT_BYTES)) {
                *why = 4;
                map = xz_lowzone_mmap_low(XZ_STEM_EXTENT_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
            }
            /* Only in the low zone: outside it the store would take the address space the player's own threads and
               heap live in (ram/lowzone.h; the player exits with std::bad_alloc when that runs out). */
            if (map != MAP_FAILED && !xz_lowzone_contains(map)) { munmap(map, XZ_STEM_EXTENT_BYTES); map = MAP_FAILED; }
            if (map == MAP_FAILED) { if (ftruncate(file, 0)) {} close(file); }
            /* The audio threads read this memory, and a page that is not locked does not stay: the kernel moves it to make
             * large free blocks, or marks it unused to see whether anybody still needs it, and each is a page fault for the
             * reader. Seen on 2026-12-29 in a four-deck mix: stock's audio thread waited in one, in the loop that adds the
             * stems, and 88 ms were heard twice. In short pieces, and nothing reads the extent yet. If it is refused the
             * extent still works, as before. */
            else (void)xz_lowzone_mlock(map, XZ_STEM_EXTENT_BYTES);
        }
    }
    if (map == MAP_FAILED) { if (POOL_LEDGER) xz_ram_assets_cancel(XZ_STEM_EXTENT_BYTES); return NULL; }
    *fd = file;
#else
    void *map = xz_lowzone_alloc(XZ_STEM_EXTENT_BYTES);
    if (!map) { *why = 4; if (POOL_LEDGER) xz_ram_assets_cancel(XZ_STEM_EXTENT_BYTES); return NULL; }
#endif
    /* posix_fallocate has written every page: the memory is in use from here on and the kernel no longer reports
     * it as available. A charge left pending would be subtracted from that figure a second time (ram/budget.c
     * reserve_locked), so track loads would be refused that fit. */
    if (POOL_LEDGER) xz_ram_assets_publish(XZ_STEM_EXTENT_BYTES);
    *why = 0;
    return map;
}

/* Unmapping holds the memory-map lock: in short pieces at the lowest real-time priority (ram/lowzone.h). */
static void pool_extent_free(struct pool_extent e) {
#if defined(__arm__) && defined(__linux__)
    xz_lowzone_release(e.map, XZ_STEM_EXTENT_BYTES);
    /* Emptied before the last close, so the pages return whatever still names the file. */
    if (e.fd >= 0) { if (ftruncate(e.fd, 0)) {} close(e.fd); }
#else
    xz_lowzone_free(e.map, XZ_STEM_EXTENT_BYTES);
#endif
    if (POOL_LEDGER) xz_ram_assets_release(XZ_STEM_EXTENT_BYTES);
}

static void pool_arbitrate_locked(void) {
    struct xz_stem_want want[XZ_STEM_HOLDERS];
    uint16_t grant[XZ_STEM_HOLDERS];
    for (unsigned i = 0; i < XZ_STEM_HOLDERS; i++) want[i] = stem_pool.joined[i] ? stem_pool.want[i] : (struct xz_stem_want){0};
    xz_stem_arbitrate(want, stem_pool.cap, grant);
    for (unsigned i = 0; i < XZ_STEM_HOLDERS; i++) __atomic_store_n(&stem_pool.grant[i], grant[i], __ATOMIC_RELEASE);
}

/* `now` 0: no clock read (want). Lowers the cap when a track load was refused, ends timed limits, re-arbitrates. */
static void pool_refresh_locked(uint32_t now) {
    uint32_t refusals = xz_ram_track_refusals ? xz_ram_track_refusals() : 0;
    if (refusals != stem_pool.refusals_seen) {
        stem_pool.refusals_seen = refusals;
        stem_pool.track_cap = stem_pool.mapped > XZ_STEM_POOL_TRACK_STEP ? stem_pool.mapped - XZ_STEM_POOL_TRACK_STEP : 0;
        stem_pool.track_lowered = 1; stem_pool.track_since = now;
    }
    if (now) {
        if (stem_pool.track_lowered && !stem_pool.track_since) stem_pool.track_since = now;
        if (stem_pool.refusal_lowered && !stem_pool.refusal_since) stem_pool.refusal_since = now;
        if (stem_pool.track_lowered && now - stem_pool.track_since >= XZ_STEM_POOL_TRACK_HOLD_MS) stem_pool.track_lowered = 0;
        /* A full RAM disk is still full: trying anyway raised the limit by one or two for a moment, twelve times a minute, and
           each time the grants of all decks moved by up to twelve segments that had to be decoded again. */
        if (stem_pool.refusal_lowered && now - stem_pool.refusal_since >= XZ_STEM_POOL_REFUSAL_HOLD_MS) {
            if (stem_pool.refusal_why == 2 && !pool_disk_room()) stem_pool.refusal_since = now;
            else stem_pool.refusal_lowered = 0;
        }
    }
    unsigned cap = stem_pool.limit;
    if (stem_pool.track_lowered && stem_pool.track_cap < cap) cap = stem_pool.track_cap;
    if (stem_pool.refusal_lowered && stem_pool.refusal_cap < cap) cap = stem_pool.refusal_cap;
    stem_pool.cap = cap;
    pool_arbitrate_locked();
}

static unsigned pool_deficit_locked(void) {
    unsigned short_of = 0;
    for (unsigned i = 0; i < XZ_STEM_HOLDERS; i++)
        if (stem_pool.joined[i] && stem_pool.held[i] < stem_pool.grant[i]) short_of += stem_pool.grant[i] - stem_pool.held[i];
    return short_of;
}

static unsigned pool_spare_locked(void) {
    unsigned n = 0;
    for (unsigned i = 0; i < XZ_STEM_POOL_EXTENTS; i++) n += stem_pool.extent[i].map && stem_pool.extent[i].owner == -1;
    return n;
}

/* Spare extents beyond what holders below their grant can use, or beyond the cap, leave the table here and go
 * back to the system after the lock is released. */
/* Is there so much room that spares may wait a few seconds for the stream that follows? Memory by the RAM ledger (its
 * reserve, a track's copy and as much again) and the RAM disk (a track's copy and the 32 MiB that are never used). Where
 * either is short, a spare goes back at once, as it always did: the track that is being loaded needs exactly that room. */
#if defined(__linux__)
extern uint64_t xz_ram_available_now(void) __attribute__((weak));
#else
static uint64_t (*xz_ram_available_now)(void);
#endif
static int pool_roomy(void) {
    if (xz_stem_pool_host_refuse) return !xz_stem_pool_host_refuse();
#if defined(__arm__) && defined(__linux__)
    struct statvfs disk;
    if (statvfs("/dev/shm", &disk) || (uint64_t)disk.f_bavail * disk.f_frsize < ((uint64_t)96 << 20)) return 0;
    return xz_ram_available_now && xz_ram_available_now() >= ((uint64_t)192 << 20);
#else
    return 1;
#endif
}
/* With the helper, and room: a spare that nobody is short of stays this long. At a track change the leaving stream's extents
 * went back to the system and the stream that followed asked for as many again seconds later (unit, 2026-12-30). */
#define POOL_SPARE_HOLD_MS 8000u
/* `now` 0: no clock, nothing is held. */
static unsigned pool_surplus_locked_at(struct pool_extent *out, uint32_t now) {
    unsigned keep = pool_deficit_locked(), spare = pool_spare_locked(), n = 0;
    const int hold = stem_pool.helper && now && spare > keep && stem_pool.mapped <= stem_pool.cap && pool_roomy();
    for (unsigned i = XZ_STEM_POOL_EXTENTS; i-- > 0 && spare;) {
        struct pool_extent *e = &stem_pool.extent[i];
        if (!e->map || e->owner != -1) continue;
        if (spare <= keep && stem_pool.mapped <= stem_pool.cap) break;
        if (hold && e->spare_since && now - e->spare_since < POOL_SPARE_HOLD_MS) continue;
        out[n++] = *e; *e = (struct pool_extent){NULL, -1, -1, 0};
        spare--; stem_pool.mapped--;
    }
    return n;
}
static unsigned pool_surplus_locked(struct pool_extent *out) { return pool_surplus_locked_at(out, 0); }

static void pool_release_all(const struct pool_extent *list, unsigned n) {
    for (unsigned i = 0; i < n; i++) pool_extent_free(list[i]);
}

/* ---- the helper ----
 * An extent from the system is a RAM-disk file of 6 MiB written, mapped and locked, with free memory at its floor: the kernel
 * makes the room inside the caller, 0.4 to 2.5 s of which a tenth is work (unit, 2026-12-30: 17 of the 20 jumps a deck's
 * worker saw late found it there, taking an extent for a new track after another deck's load). Giving one back unmaps and
 * empties a file. So no stream's worker does either any more: this one thread does, and a worker that finds no spare is
 * told "not yet", goes on with what it has (a deck with nothing at its playhead takes the place of its own worst segment,
 * xz_oc_flat_slide_limit) and looks again. */
static void pool_alloc_failed_locked(int why) {
    stem_pool.mapped--;
    stem_pool.refusal_why = why ? why : 4;
    stem_pool.refusal_cap = stem_pool.mapped; stem_pool.refusal_lowered = 1; stem_pool.refusal_since = pool_now_ms();
    pool_refresh_locked(0);
}
static void *pool_helper(void *unused) {
    (void)unused;
#if defined(__arm__) && defined(__linux__)
    prctl(PR_SET_NAME, "XZStemPool", 0, 0, 0);
    cpu_set_t mask; CPU_ZERO(&mask); CPU_SET(0, &mask); CPU_SET(2, &mask); /* as the stem workers: not the display's core, not the audio thread's */
    struct sched_param plain = {0};
    (void)pthread_setschedparam(pthread_self(), SCHED_OTHER, &plain);
    (void)pthread_setaffinity_np(pthread_self(), sizeof mask, &mask);
    (void)setpriority(PRIO_PROCESS, 0, 5);
#endif
    for (;;) {
        const uint32_t ticket = xz_wake_ticket(&pool_wake);
        struct pool_extent out[XZ_STEM_POOL_EXTENTS];
        const uint32_t now = pool_now_ms();
        pthread_mutex_lock(&pool_lock);
        pool_refresh_locked(now);
        const unsigned n = pool_surplus_locked_at(out, now), short_of = pool_deficit_locked(), there = pool_spare_locked() + stem_pool.filling;
        const int fill = short_of > there && stem_pool.mapped < stem_pool.cap;
        if (fill) { stem_pool.mapped++; stem_pool.filling++; }
        pthread_mutex_unlock(&pool_lock);
        pool_release_all(out, n);
        if (fill) {
            int fd, why;
            void *map = pool_extent_alloc(&fd, &why);
            pthread_mutex_lock(&pool_lock);
            stem_pool.filling--;
            if (!map) { pool_alloc_failed_locked(why); __atomic_store_n(&stem_pool.refusal_told, stem_pool.refusal_why, __ATOMIC_RELEASE); }
            else for (unsigned i = 0; i < XZ_STEM_POOL_EXTENTS; i++)
                if (!stem_pool.extent[i].map) { stem_pool.extent[i] = (struct pool_extent){map, fd, -1, pool_now_ms()}; break; }
            pthread_mutex_unlock(&pool_lock);
            continue; /* and the next one, if one is wanted */
        }
        if (!n) xz_wake_wait(&pool_wake, ticket, 250);
    }
    return NULL;
}
/* Under the lock, when the first holder joins: the helper is started once and runs for the life of the player. Where it
 * cannot be had, the workers allocate themselves as before. */
static void pool_helper_start_locked(void) {
    if (stem_pool.helper) return;
#if defined(__arm__) && defined(__linux__)
    const int wanted = 1;
#else
    const int wanted = xz_stem_pool_host_helper && xz_stem_pool_host_helper();
#endif
    pthread_t thread;
    if (wanted && !XZ_THREAD_CREATE(&thread, pool_helper, NULL)) { pthread_detach(thread); stem_pool.helper = 1; }
}

int xz_stem_pool_join(void) {
    pthread_mutex_lock(&pool_lock);
    int any = 0, holder = -1;
    for (unsigned i = 0; i < XZ_STEM_HOLDERS; i++) any |= stem_pool.joined[i];
    if (!any) {
        /* Read while nobody holds anything, so a test or a field trial can lower it between tracks: from the
           environment, or from a one-line file on the RAM disk, which can be written while the player runs. */
        const char *text = getenv("XZ_MODS_STEM_POOL_EXTENTS");
        char *end = NULL;
#if defined(__arm__) && defined(__linux__)
        char line[16];
        int file = open("/dev/shm/xz-stem-pool-extents", O_RDONLY | O_CLOEXEC);
        if (file >= 0) {
            ssize_t n = read(file, line, sizeof line - 1);
            close(file);
            while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) n--;
            if (n > 0) { line[n] = 0; text = line; }
        }
#endif
        long value = text && *text ? strtol(text, &end, 10) : -1;
        stem_pool.limit = value >= 0 && end && !*end && value < (long)XZ_STEM_POOL_EXTENTS ? (unsigned)value : XZ_STEM_POOL_EXTENTS;
        if (!stem_pool.mapped) stem_pool.refusals_seen = xz_ram_track_refusals ? xz_ram_track_refusals() : 0;
    }
    for (unsigned i = 0; i < XZ_STEM_HOLDERS && holder < 0; i++)
        if (!stem_pool.joined[i]) {
            holder = (int)i;
            stem_pool.joined[i] = 1; stem_pool.held[i] = 0; stem_pool.want[i] = (struct xz_stem_want){0};
        }
    if (holder >= 0) { pool_helper_start_locked(); pool_refresh_locked(0); }
    pthread_mutex_unlock(&pool_lock);
    return holder;
}

void xz_stem_pool_leave(int holder) {
    if (holder < 0 || holder >= (int)XZ_STEM_HOLDERS) return;
    struct pool_extent out[XZ_STEM_POOL_EXTENTS];
    pthread_mutex_lock(&pool_lock);
    for (unsigned i = 0; i < XZ_STEM_POOL_EXTENTS; i++) if (stem_pool.extent[i].map && stem_pool.extent[i].owner == holder) stem_pool.extent[i].owner = -2;
    stem_pool.joined[holder] = 0; stem_pool.held[holder] = 0; stem_pool.want[holder] = (struct xz_stem_want){0};
    pool_refresh_locked(0);
    const int helper = stem_pool.helper;
    unsigned n = helper ? 0 : pool_surplus_locked(out);
    pthread_mutex_unlock(&pool_lock);
    if (helper) xz_wake_set(&pool_wake); else pool_release_all(out, n);
}

void xz_stem_pool_want(int holder, const struct xz_stem_want *want) {
    if (holder < 0 || holder >= (int)XZ_STEM_HOLDERS || !want) return;
    pthread_mutex_lock(&pool_lock);
    if (stem_pool.joined[holder]) { stem_pool.want[holder] = *want; pool_refresh_locked(0); }
    pthread_mutex_unlock(&pool_lock);
}

unsigned xz_stem_pool_grant(int holder) {
    return holder < 0 || holder >= (int)XZ_STEM_HOLDERS ? 0u : __atomic_load_n(&stem_pool.grant[holder], __ATOMIC_ACQUIRE);
}

/* With the helper, a refusal is the helper's: a grant that fell to what is mapped lets nobody take, so the reason is given to
 * whichever stream asks first after it, once, as the take that failed used to give it. */
int xz_stem_pool_refusal(void) {
    if (pool_refusal) return pool_refusal;
    return __atomic_load_n(&stem_pool.refusal_told, __ATOMIC_ACQUIRE) ? __atomic_exchange_n(&stem_pool.refusal_told, 0, __ATOMIC_ACQ_REL) : 0;
}

void *xz_stem_pool_take(int holder) {
    pool_refusal = 0;
    if (holder < 0 || holder >= (int)XZ_STEM_HOLDERS) return NULL;
    uint32_t now = pool_now_ms();
    pthread_mutex_lock(&pool_lock);
    pool_refresh_locked(now);
    if (!stem_pool.joined[holder] || stem_pool.held[holder] >= stem_pool.grant[holder]) { pthread_mutex_unlock(&pool_lock); return NULL; }
    for (unsigned i = 0; i < XZ_STEM_POOL_EXTENTS; i++) {
        struct pool_extent *e = &stem_pool.extent[i];
        if (e->map && e->owner == -1) { e->owner = holder; stem_pool.held[holder]++; pthread_mutex_unlock(&pool_lock); return e->map; }
    }
    if (stem_pool.helper) {
        /* Not yet: the helper is told. */
        pthread_mutex_unlock(&pool_lock);
        xz_wake_set(&pool_wake);
        return NULL;
    }
    if (stem_pool.mapped >= stem_pool.cap) { pthread_mutex_unlock(&pool_lock); return NULL; }
    stem_pool.mapped++;
    pthread_mutex_unlock(&pool_lock);
    int fd, why;
    void *map = pool_extent_alloc(&fd, &why);
    pthread_mutex_lock(&pool_lock);
    if (!map) {
        pool_alloc_failed_locked(why);
        pool_refusal = stem_pool.refusal_why;
        pthread_mutex_unlock(&pool_lock);
        return NULL;
    }
    for (unsigned i = 0; i < XZ_STEM_POOL_EXTENTS; i++)
        if (!stem_pool.extent[i].map) { stem_pool.extent[i] = (struct pool_extent){map, fd, holder, 0}; break; }
    stem_pool.held[holder]++;
    pthread_mutex_unlock(&pool_lock);
    return map;
}

void xz_stem_pool_give(int holder, void *map) {
    if (holder < 0 || holder >= (int)XZ_STEM_HOLDERS || !map) return;
    struct pool_extent out[XZ_STEM_POOL_EXTENTS];
    uint32_t now = pool_now_ms();
    pthread_mutex_lock(&pool_lock);
    for (unsigned i = 0; i < XZ_STEM_POOL_EXTENTS; i++)
        if (stem_pool.extent[i].map == map && stem_pool.extent[i].owner == holder) { stem_pool.extent[i].owner = -1; stem_pool.extent[i].spare_since = now; stem_pool.held[holder]--; break; }
    pool_refresh_locked(now);
    const int helper = stem_pool.helper;
    unsigned n = helper ? 0 : pool_surplus_locked(out);
    pthread_mutex_unlock(&pool_lock);
    if (helper) xz_wake_set(&pool_wake); else pool_release_all(out, n);
}

void xz_stem_pool_service(void) {
    struct pool_extent out[XZ_STEM_POOL_EXTENTS];
    uint32_t now = pool_now_ms();
    pthread_mutex_lock(&pool_lock);
    pool_refresh_locked(now);
    const int helper = stem_pool.helper;
    unsigned n = helper ? 0 : pool_surplus_locked(out);
    pthread_mutex_unlock(&pool_lock);
    if (helper) xz_wake_set(&pool_wake); else pool_release_all(out, n); /* a cap that fell: the helper gives back what is beyond it */
}

void xz_stem_pool_status(struct xz_stem_pool_status *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&pool_lock);
    out->limit = stem_pool.limit; out->cap = stem_pool.cap; out->mapped = stem_pool.mapped; out->spare = pool_spare_locked();
    for (unsigned i = 0; i < XZ_STEM_POOL_EXTENTS; i++) out->lost += stem_pool.extent[i].map && stem_pool.extent[i].owner == -2;
    for (unsigned i = 0; i < XZ_STEM_HOLDERS; i++) {
        out->holder[i].joined = (unsigned)stem_pool.joined[i];
        out->holder[i].held = stem_pool.held[i]; out->holder[i].grant = stem_pool.grant[i];
        out->holder[i].need = stem_pool.want[i].need; out->holder[i].klass = stem_pool.want[i].klass; out->holder[i].order = stem_pool.want[i].order;
    }
    pthread_mutex_unlock(&pool_lock);
}
