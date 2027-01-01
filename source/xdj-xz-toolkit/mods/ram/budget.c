#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* syscall */
#endif
#include "../diary/diary.h"
#pragma weak xz_diary_busy_begin
#pragma weak xz_diary_busy_end
/* SPDX-License-Identifier: MIT */
#include "budget.h"
#include <pthread.h>
#include "../xz_mutex.h"
#include <fcntl.h>
#include <stdlib.h>
#include <sys/sysinfo.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <string.h>
static pthread_mutex_t lock = XZ_MUTEX_INITIALIZER;
static pthread_mutex_t copier = XZ_MUTEX_INITIALIZER;
static pthread_cond_t copy_changed = PTHREAD_COND_INITIALIZER;
static unsigned copy_active, manual_waiters;
static uint32_t copy_demand; /* original-file copies running or waiting for their turn */
static uint32_t copy_paused; /* active original-file copy is paused (not reading USB) */
static struct xz_ram_usage usage;
static uint64_t (*sample)(void);
/* Keep at least this much mapped code/library headroom out of Active(file) even when Mapped is dominated by Shmem
 * (Linux 3.0 on the XZ counts mmap'd tmpfs stem stores in Mapped while accounting Shmem on the anon LRU, not in
 * Active(file)). If Mapped exceeds Shmem, the excess is a lower bound on non-Shmem mapped files and is also kept. */
#define XZ_RAM_CODE_GUARD_KB (32u * 1024u)

static uint64_t meminfo_kb(const char *text, const char *key) {
    size_t len = strlen(key);
    for (const char *p = text; p && *p;) {
        if (!strncmp(p, key, len)) return strtoull(p + len, NULL, 10);
        const char *nl = strchr(p, '\n');
        p = nl ? nl + 1 : NULL;
    }
    return 0;
}

/* Reclaimable clean file cache in bytes parsed from /proc/meminfo text.
 * Linux 3.0 on the XZ has no MemAvailable line, and over a session clean USB block/file cache migrates from
 * Inactive(file) to Active(file) (up to ~290 MiB observed while Inactive(file) drops to 15-36 MiB). We count
 * clean Inactive(file) plus half of unmapped clean Active(file), keeping mapped code/libraries, dirty/writeback
 * pages, the other half of Active(file), and the 64 MiB XZ_RAM_RESERVE untouched. */
uint64_t xz_ram_droppable_from_meminfo(const char *text) {
    if (!text) return 0;
    uint64_t inactive_file = meminfo_kb(text, "Inactive(file):");
    uint64_t active_file   = meminfo_kb(text, "Active(file):");
    uint64_t mapped        = meminfo_kb(text, "Mapped:");
    uint64_t shmem         = meminfo_kb(text, "Shmem:");
    uint64_t dirty         = meminfo_kb(text, "Dirty:");
    uint64_t writeback     = meminfo_kb(text, "Writeback:");
    uint64_t write_hold    = dirty > UINT64_MAX - writeback ? UINT64_MAX : dirty + writeback;
    uint64_t non_shmem_map = mapped > shmem ? mapped - shmem : 0;
    uint64_t code_guard    = mapped < XZ_RAM_CODE_GUARD_KB ? mapped : XZ_RAM_CODE_GUARD_KB;
    if (non_shmem_map > code_guard) code_guard = non_shmem_map;
    uint64_t active_hold   = code_guard > UINT64_MAX - write_hold ? UINT64_MAX : code_guard + write_hold;
    uint64_t active_clean  = active_file > active_hold ? (active_file - active_hold) / 2u : 0;
    uint64_t inactive_clean = inactive_file > write_hold ? inactive_file - write_hold : 0;
    uint64_t total_kb      = inactive_clean > UINT64_MAX - active_clean ? UINT64_MAX : inactive_clean + active_clean;
    return total_kb > UINT64_MAX / 1024u ? UINT64_MAX : total_kb * 1024u;
}

/* Cold and conservative reclaimable clean file cache the kernel drops on demand, in bytes. 0 when unread. */
static uint64_t droppable_cache(void) {
    char text[4096];
    int fd = open("/proc/meminfo", O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, text, sizeof(text) - 1);
    close(fd);
    if (n <= 0) return 0;
    text[n] = 0;
    return xz_ram_droppable_from_meminfo(text);
}
/* Memory a new RAM copy may take without pushing the player towards the out-of-memory killer.
 * Free pages alone are the wrong measure on this unit: after some hours of play the page cache (the music
 * USB is read through it) holds every spare page and MemFree rests near 10 MB for good. Counting only free
 * pages then refused every later RAM track and stem set, and their audio was read from the USB during
 * play. The inactive file list is the clean, cold part of that cache; the reserve below still applies. */
static uint32_t track_load_at, native_load_at, track_loading_at;
static uint32_t track_loads; /* DECK 3/4 loads that have the stick now */
/* The stock decks' loads: counted, so that "no deck is loading any more" ends the window of a load that was seen
 * loading, and never that of one which has only just begun. */
static uint32_t native_loads, native_seen, native_done;
/* Whole seconds since boot are fine for a six-second window, and need no clock call this file lacks. */
static uint32_t quiet_clock_ms(void) {
    struct sysinfo s;
    return sysinfo(&s) ? 0 : (uint32_t)s.uptime * 1000u;
}
void xz_ram_track_load_begin(void) {
    uint32_t now = quiet_clock_ms();
    __atomic_store_n(&track_load_at, now ? now : 1u, __ATOMIC_RELEASE);
    __atomic_add_fetch(&track_loads, 1, __ATOMIC_RELEASE);
}
void xz_ram_track_load_end(void) {
    uint32_t loads = __atomic_load_n(&track_loads, __ATOMIC_ACQUIRE);
    while (loads && !__atomic_compare_exchange_n(&track_loads, &loads, loads - 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {}
}
void xz_ram_native_load_begin(void) {
    uint32_t now = quiet_clock_ms();
    __atomic_store_n(&native_load_at, now ? now : 1u, __ATOMIC_RELEASE);
    __atomic_add_fetch(&native_loads, 1, __ATOMIC_RELEASE);
}
void xz_ram_native_load_opened(void) {
    uint32_t now = quiet_clock_ms();
    __atomic_store_n(&native_load_at, now ? now : 1u, __ATOMIC_RELEASE);
}
void xz_ram_native_loads_settled(void) {
    uint32_t load = __atomic_load_n(&native_loads, __ATOMIC_ACQUIRE);
    if (load && __atomic_load_n(&native_seen, __ATOMIC_ACQUIRE) == load) __atomic_store_n(&native_done, load, __ATOMIC_RELEASE);
}
void xz_ram_track_loading_seen(void) {
    uint32_t now = quiet_clock_ms();
    __atomic_store_n(&native_done, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&native_seen, __atomic_load_n(&native_loads, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
    __atomic_store_n(&track_loading_at, now ? now : 1u, __ATOMIC_RELEASE);
}
/* Round 6 (2026-11-27): a stems server reading a deck's track from this unit's Link file service holds the USB like a
 * track load does. Unit, r153 with a stand-in for OverCue Desktop: its fetch of export.pdb and a track took 52-55 s
 * with decks playing and nothing else reading the stick, but 112 s with 167 retried READs (one unanswered for 3.9 s)
 * while DECK 3/4 loaded and the RAM copies of the loaded tracks were made; OverCue Desktop gives up sooner and the ask
 * is refused (5 of 5 two-deck runs on r153). RAM copies are the mods' own bulk reader of the stick and have no time
 * pressure, so while a fetch is under way they copy only what a playing consumer is about to read, as in a load window
 * (ram/cache.c). Only the copies: prepared stems and the other stick readers keep the load window alone.
 * live_stems.c says "seen" about every refresh while its helper reports a fetch; the hold ends 2 s after the last one,
 * and one fetch holds the copies for at most XZ_RAM_REMOTE_FETCH_LIMIT_MS (an ask that hangs cannot starve them). */
#define XZ_RAM_REMOTE_FETCH_HOLD_MS 2000u
#define XZ_RAM_REMOTE_FETCH_LIMIT_MS 90000u
static uint32_t remote_fetch_since, remote_fetch_seen;
/* quiet_clock_ms (whole seconds since boot): the hold lasts 2 to 3 s after the last report, which is fine here. */
static uint32_t remote_clock_ms(void) {
    uint32_t ms = quiet_clock_ms();
    return ms ? ms : 1u;
}
void xz_ram_remote_fetch_seen(void) {
    uint32_t now = remote_clock_ms(), seen = __atomic_load_n(&remote_fetch_seen, __ATOMIC_ACQUIRE);
    if (!seen || (uint32_t)(now - seen) >= XZ_RAM_REMOTE_FETCH_HOLD_MS) __atomic_store_n(&remote_fetch_since, now, __ATOMIC_RELEASE);
    __atomic_store_n(&remote_fetch_seen, now, __ATOMIC_RELEASE);
}
static int remote_fetch_window(void) {
    uint32_t seen = __atomic_load_n(&remote_fetch_seen, __ATOMIC_ACQUIRE);
    if (!seen) return 0;
    uint32_t now = remote_clock_ms(), since = __atomic_load_n(&remote_fetch_since, __ATOMIC_ACQUIRE);
    return (uint32_t)(now - seen) < XZ_RAM_REMOTE_FETCH_HOLD_MS && (uint32_t)(now - since) < XZ_RAM_REMOTE_FETCH_LIMIT_MS;
}
int xz_ram_remote_fetch_hold(void) { return remote_fetch_window(); }
static int load_window(uint32_t at) {
    if (!at) return 0;
    uint32_t now = quiet_clock_ms(), age = now - at;
    if (age < XZ_RAM_TRACK_LOAD_QUIET_MS) return 1;
    uint32_t seen = __atomic_load_n(&track_loading_at, __ATOMIC_ACQUIRE);
    return age < XZ_RAM_TRACK_LOADING_LIMIT_MS && seen && (uint32_t)(now - seen) < XZ_RAM_TRACK_LOADING_HOLD_MS;
}
int xz_ram_track_load_window(void) {
    uint32_t load = __atomic_load_n(&native_loads, __ATOMIC_ACQUIRE);
    if (load && __atomic_load_n(&native_done, __ATOMIC_ACQUIRE) != load &&
        load_window(__atomic_load_n(&native_load_at, __ATOMIC_ACQUIRE))) return 1;
    /* A DECK 3/4 load: the stock decks' state says nothing about it, and nothing is guessed. It says itself when it
     * is over; the limit is for a load whose read never comes back. */
    if (!__atomic_load_n(&track_loads, __ATOMIC_ACQUIRE)) return 0;
    return (uint32_t)(quiet_clock_ms() - __atomic_load_n(&track_load_at, __ATOMIC_ACQUIRE)) < XZ_RAM_TRACK_LOADING_LIMIT_MS;
}
int xz_ram_track_load_busy(void) {
    return xz_ram_track_load_window() ||
           (__atomic_load_n(&copy_demand, __ATOMIC_ACQUIRE) != 0 &&
            !__atomic_load_n(&copy_paused, __ATOMIC_ACQUIRE));
}
static uint64_t available(void) {
    struct sysinfo s;
    if (sample) return sample();
    if (sysinfo(&s)) return 0;
    return (uint64_t)s.freeram * s.mem_unit + droppable_cache();
}
uint64_t xz_ram_available_now(void) { return available(); }
uint64_t xz_ram_round(uint64_t n) {
    long p = sysconf(_SC_PAGESIZE);
    uint64_t page = p > 0 ? (uint64_t)p : 4096;
    if (!n || n > UINT64_MAX - (page - 1)) return 0;
    return (n + page - 1) / page * page;
}
static uint32_t track_refusals;
uint32_t xz_ram_track_refusals(void) { return __atomic_load_n(&track_refusals, __ATOMIC_ACQUIRE); }
void xz_ram_track_refused(void) { __atomic_add_fetch(&track_refusals, 1, __ATOMIC_RELEASE); }
static uint32_t again_clock_ms(void) {
    struct timespec t = {0, 0};
    (void)syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t); /* glibc 2.13 has the function in librt only */
    return (uint32_t)t.tv_sec * 1000u + (uint32_t)(t.tv_nsec / 1000000);
}
void xz_ram_again_refused(struct xz_ram_again *a, int limit, uint64_t bytes) {
    a->wait = !a->wait || limit ? XZ_RAM_AGAIN_MS : a->wait < (XZ_RAM_AGAIN_MS << 8) ? a->wait * 2u : a->wait;
    a->at = again_clock_ms(); a->limit = limit; a->bytes = bytes;
}
int xz_ram_again_due(struct xz_ram_again *a) {
    if (!a->wait) return 0;
    uint32_t now = again_clock_ms();
    if (now - a->at < a->wait) return 0;
    if (!a->limit) return 1;
    a->at = now;
    pthread_mutex_lock(&lock);
    uint64_t originals = usage.original_pending + usage.original_held;
    int room = originals <= XZ_RAM_TOTAL_LIMIT && xz_ram_round(a->bytes) <= XZ_RAM_TOTAL_LIMIT - originals;
    pthread_mutex_unlock(&lock);
    return room;
}
static enum xz_ram_admission reserve_locked(unsigned assets, uint64_t n, int yielding) {
    if (assets && (n > UINT64_MAX - usage.assets_held ||
        usage.assets_pending > UINT64_MAX - usage.assets_held - n)) return XZ_RAM_BAD_SIZE;
    uint64_t originals = usage.original_pending + usage.original_held;
    if (!assets && n > XZ_RAM_TOTAL_LIMIT - originals) return XZ_RAM_FULL;
    uint64_t free = available(), headroom = XZ_RAM_RESERVE;
    if (assets && !yielding) headroom += XZ_RAM_TOTAL_LIMIT - originals;
    /* Subtract in order: no addition of untrusted byte counts can wrap. */
    const uint64_t charges[] = {headroom, usage.original_pending, usage.assets_pending, n};
    for (unsigned i = 0; i < 4; ++i) {
        if (charges[i] > free) {
            if (!assets) xz_ram_track_refused();
            return XZ_RAM_LOW_MEMORY;
        }
        free -= charges[i];
    }
    if (assets) usage.assets_pending += n; else usage.original_pending += n;
    return XZ_RAM_ADMITTED;
}
enum xz_ram_admission xz_ram_reserve(struct xz_ram_ticket *t, enum xz_ram_allocation kind, uint64_t n) {
    if (!t || t->bytes || (kind != XZ_RAM_ORIGINAL && kind != XZ_RAM_ASSETS) ||
        (kind == XZ_RAM_ORIGINAL && n > XZ_RAM_TRACK_LIMIT)) return XZ_RAM_BAD_SIZE;
    n = xz_ram_round(n);
    if (!n) return XZ_RAM_BAD_SIZE;
    pthread_mutex_lock(&lock);
    enum xz_ram_admission r = reserve_locked(kind == XZ_RAM_ASSETS, n, 0);
    if (r == XZ_RAM_ADMITTED) *t = (struct xz_ram_ticket){n, kind == XZ_RAM_ASSETS, 0};
    pthread_mutex_unlock(&lock);
    return r;
}
void xz_ram_publish(struct xz_ram_ticket *t) {
    pthread_mutex_lock(&lock);
    if (t->bytes && !t->held) {
        uint64_t *pending = t->assets ? &usage.assets_pending : &usage.original_pending;
        uint64_t *held = t->assets ? &usage.assets_held : &usage.original_held;
        *pending -= t->bytes; *held += t->bytes; t->held = 1;
    }
    pthread_mutex_unlock(&lock);
}
void xz_ram_return(struct xz_ram_ticket *t) {
    pthread_mutex_lock(&lock);
    uint64_t *n = t->assets ? (t->held ? &usage.assets_held : &usage.assets_pending) :
                             (t->held ? &usage.original_held : &usage.original_pending);
    *n -= t->bytes; memset(t, 0, sizeof(*t));
    pthread_mutex_unlock(&lock);
}
void xz_ram_usage(struct xz_ram_usage *out) { pthread_mutex_lock(&lock); *out = usage; pthread_mutex_unlock(&lock); }
void xz_ram_free_sampler(uint64_t (*fn)(void)) { pthread_mutex_lock(&lock); sample = fn; pthread_mutex_unlock(&lock); }
void xz_ram_copy_lock(int manual) {
    __atomic_add_fetch(&copy_demand, 1, __ATOMIC_RELEASE);
    pthread_mutex_lock(&copier);
    if (manual) ++manual_waiters;
    while (copy_active || (!manual && manual_waiters)) pthread_cond_wait(&copy_changed, &copier);
    if (manual) --manual_waiters;
    copy_active = 1;
    if(xz_diary_busy_begin)xz_diary_busy_begin(3);
    pthread_mutex_unlock(&copier);
}
void xz_ram_copy_pause(int paused) {
    __atomic_store_n(&copy_paused, paused ? 1u : 0u, __ATOMIC_RELEASE);
}
void xz_ram_copy_unlock(void) {
    __atomic_store_n(&copy_paused, 0u, __ATOMIC_RELEASE);
    pthread_mutex_lock(&copier); copy_active = 0;
    if(xz_diary_busy_end)xz_diary_busy_end(3);
    pthread_cond_broadcast(&copy_changed); pthread_mutex_unlock(&copier);
    __atomic_sub_fetch(&copy_demand, 1, __ATOMIC_RELEASE);
}
int xz_ram_assets_reserve(uint64_t n) {
    if (!n || n != xz_ram_round(n)) return 0;
    pthread_mutex_lock(&lock); int ok = reserve_locked(1, n, 0) == XZ_RAM_ADMITTED;
    pthread_mutex_unlock(&lock); return ok;
}
int xz_ram_assets_reserve_yielding(uint64_t n) {
    if (!n || n != xz_ram_round(n)) return 0;
    pthread_mutex_lock(&lock); int ok = reserve_locked(1, n, 1) == XZ_RAM_ADMITTED;
    pthread_mutex_unlock(&lock); return ok;
}
void xz_ram_assets_publish(uint64_t n) { struct xz_ram_ticket t = {n, 1, 0}; xz_ram_publish(&t); }
void xz_ram_assets_cancel(uint64_t n) { struct xz_ram_ticket t = {n, 1, 0}; xz_ram_return(&t); }
void xz_ram_assets_release(uint64_t n) { struct xz_ram_ticket t = {n, 1, 1}; xz_ram_return(&t); }
