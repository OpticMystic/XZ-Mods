/* SPDX-License-Identifier: MIT */
/* Stock Link file service (portmap / mount / NFS, "FNS_*" in rbp 1.26): one request at a time.
 *
 * The stock player serves linked devices with three threads: the port mapper, mountd and nfsd. Each runs
 * FNS_tkfRpcIncomingData (0x3286c0) for every datagram. That function shares ONE 20-slot reply cache between the
 * three threads: on a miss it dequeues the oldest entry when the cache is full and frees that request and its reply,
 * then queues the new request; the handler attaches its reply to the queued request later and sends it. The cache's
 * queue operations lock themselves, but the sequence does not: while mountd or the port mapper is still handling a
 * request, nfsd can queue twenty READs (two clients reading move hundreds a second) and free that request under it;
 * the handler then writes its reply link into freed pool memory and sends from it. One client never overlaps its own
 * MNT with its READs, which is why one reader never killed the player and two did (9 to 40 s, also without the mods).
 *
 * The hook holds one mutex around the whole call, so the three threads handle requests one after another and no
 * entry can be freed while its handler runs. Clients see the same replies, in arrival order per thread. Only these
 * three normal service threads take the mutex (priority-inheriting, xz_mutex.h); no audio or display thread does. */
#include "fns_guard.h"
#include "../xz_mutex.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int xz_hook_arm(uint32_t address, const unsigned char expected[8], void *replacement, void **original);
extern void xz_log(const char *message) __attribute__((weak));

#define FNS_RPC_INCOMING 0x3286c0u
static const unsigned char rpc_incoming_guard[8] = {0xf0, 0x41, 0x2d, 0xe9, 0x08, 0xd0, 0x4d, 0xe2};

static pthread_mutex_t fns_lock = XZ_MUTEX_INITIALIZER;
static void (*stock_rpc_incoming)(void *);
static struct xz_fns_guard_stats stats;

static void serialised_rpc_incoming(void *request)
{
    if (pthread_mutex_trylock(&fns_lock)) {
        __atomic_add_fetch(&stats.contended, 1, __ATOMIC_RELAXED);
        pthread_mutex_lock(&fns_lock);
    }
    stock_rpc_incoming(request);
    stats.requests++;
    pthread_mutex_unlock(&fns_lock);
}

const unsigned char *xz_fns_guard_prologue(void) { return rpc_incoming_guard; }

/* ---- A client's UMNT must not take the files away from every other reader (2026-11-27, stems over Link) ----
 *
 * Stock mountd keeps ONE mount record per export and client IP address (FNS_tkfMountProcedureMnt 0x334198: a MNT from
 * an address already in the export's list at +0x38 adds nothing). UMNT (FNS_tkfMountProcedureUmnt 0x334398) and
 * UMNTALL (0x3344ec) remove the caller address's record, and when the export's list is then empty they call
 * FNS_tkfFSUnMount (0x33334c), which frees every file entry under the export (FNS_tkfDelTreeEntry). A file handle is
 * the entry's own address: every READ looks the handle up in that tree (FNS_tkfFSReadFile 0x3335fc ->
 * FNS_tkfLookUpFileEntryByfileid 0x332a88), and also skips an export with no mount record
 * (FNS_tkfLookUpMntPtEntryByfileid 0x333008). So one UMNT from an address answers NFS status 70 (stale) to every
 * READ of every reader at that address, and of all readers when it was the export's last record.
 *
 * A stems server (OverCue Desktop) runs several jobs from one address: each job probes the exports with EXPORT, MNT,
 * LOOKUP and, when the name is not there, UMNT. One job's probe UMNT therefore throws out the handle the other job is
 * reading with; the reader walks the path again (its own MNT and LOOKUPs) and the next probe throws it out again.
 *
 * The hooks answer UMNT and UMNTALL with stock's own success reply (FNS_tkfRpcReplySuccess 0x32891c, no result, as
 * stock sends it) and keep the record, so the entry tree stays until the stick's export goes (stock
 * FNS_tkfDelExportListEntry frees it then, as before). What a client sees is the same reply; the only difference is
 * that its and other readers' handles keep working. Entries are 64 bytes plus the name, one per path a client looked
 * up: bounded by the stick's files. If the file service pool runs low (under 1 MiB free) the UMNT runs as stock and
 * frees the tree. Runs on mountd under the fns_lock above (it is called from FNS_tkfRpcIncomingData), never on an
 * audio or display thread. Off switches: XZ_MODS_FNS_KEEP_MOUNTS=0 at start (no hooks); for an A/B on one running
 * player, while the file /dev/shm/xz-fns-keep-mounts.off exists each UMNT runs as stock (one access() per UMNT, on
 * mountd: a client sends a few a minute). Counters: xz_fns_keep_counts (kept, released, switched off). */
#define FNS_MOUNT_UMNT 0x334398u
#define FNS_MOUNT_UMNTALL 0x3344ecu
#define FNS_RPC_REPLY_SUCCESS 0x32891cu
#define FNS_POOL 0x1c8bbf4u            /* the service pool (FNS_tkfMallocInit): word 3 size, word 4 bytes free */
#define FNS_POOL_LOW (1u << 20)
static const unsigned char umnt_guard[8] = {0xf0, 0x45, 0x2d, 0xe9, 0x0c, 0xd0, 0x4d, 0xe2};
static const unsigned char umntall_guard[8] = {0xf8, 0x40, 0x2d, 0xe9, 0x00, 0x60, 0xa0, 0xe1};
static const unsigned char reply_success_prologue[8] = {0xf0, 0x40, 0x2d, 0xe9, 0x00, 0x70, 0x51, 0xe2};
static void (*stock_umnt)(void *);
static void (*stock_umntall)(void *);
static void (*reply_success)(void *request, void *result);
static const volatile uint32_t *service_pool = (const volatile uint32_t *)(uintptr_t)FNS_POOL;
static const char *switch_off_file = "/dev/shm/xz-fns-keep-mounts.off";
/* Read from the unit by symbol (job 5 measurements): UMNTs answered with the mount kept, run as stock because the
 * pool was low, run as stock because the switch file was there. */
struct xz_fns_keep_counts { uint32_t kept, released, switched_off; } xz_fns_keep_counts;

int xz_fns_keep_mount(uint32_t pool_size, uint32_t pool_free)
{
    /* An unreadable or impossible pool reading keeps stock behaviour too: never keep entries blind. */
    return pool_size && pool_free <= pool_size && pool_free >= FNS_POOL_LOW;
}

static void kept_unmount(void *request, void (*stock)(void *))
{
    if (!access(switch_off_file, F_OK)) {
        __atomic_add_fetch(&xz_fns_keep_counts.switched_off, 1, __ATOMIC_RELAXED);
        stock(request);
        return;
    }
    if (!xz_fns_keep_mount(service_pool[3], service_pool[4])) {
        __atomic_add_fetch(&xz_fns_keep_counts.released, 1, __ATOMIC_RELAXED);
        stock(request);
        return;
    }
    uint32_t kept = __atomic_add_fetch(&xz_fns_keep_counts.kept, 1, __ATOMIC_RELAXED);
    reply_success(request, NULL);
    if (xz_log && (kept == 1 || kept % 100 == 0)) {
        char line[96];
        snprintf(line, sizeof line, "FNS_KEEP_MOUNTS: UMNT answered, mount kept (%u so far)", kept);
        xz_log(line);
    }
}
static void kept_umnt(void *request) { kept_unmount(request, stock_umnt); }
static void kept_umntall(void *request) { kept_unmount(request, stock_umntall); }

static int keep_mounts_install(void)
{
    const char *off = getenv("XZ_MODS_FNS_KEEP_MOUNTS"); /* "0": stock UMNT (before/after measurement) */
    if (off && !strcmp(off, "0")) {
        if (xz_log) xz_log("FNS_KEEP_MOUNTS off (XZ_MODS_FNS_KEEP_MOUNTS=0): UMNT frees the export's entries as stock");
        return 1;
    }
    /* Only with the request guard: the hooks rely on mountd handling one request at a time under fns_lock. */
    if (!stock_rpc_incoming || memcmp((const void *)(uintptr_t)FNS_RPC_REPLY_SUCCESS, reply_success_prologue, 8)) {
        if (xz_log) xz_log("FNS_KEEP_MOUNTS unavailable: UMNT left as stock");
        return -1;
    }
    reply_success = (void (*)(void *, void *))(uintptr_t)FNS_RPC_REPLY_SUCCESS;
    int r = xz_hook_arm(FNS_MOUNT_UMNT, umnt_guard, (void *)kept_umnt, (void **)&stock_umnt);
    if (!r && xz_hook_arm(FNS_MOUNT_UMNTALL, umntall_guard, (void *)kept_umntall, (void **)&stock_umntall)) r = -1;
    /* If only UMNT was armed it still answers correctly; UMNTALL then stays stock. Say which. */
    if (xz_log) xz_log(r ? (stock_umnt ? "FNS_KEEP_MOUNTS partial: UMNT keeps mounts, UMNTALL left as stock"
                                       : "FNS_KEEP_MOUNTS unavailable: UMNT left as stock")
                         : "FNS_KEEP_MOUNTS installed: a client's UMNT keeps the export's file handles valid");
    return r;
}

int xz_fns_guard_install(void)
{
    if (stock_rpc_incoming) return 0;
    const char *off = getenv("XZ_MODS_FNS_GUARD"); /* "0": leave the service stock (before/after measurement) */
    if (off && !strcmp(off, "0")) {
        if (xz_log) xz_log("FNS_GUARD off (XZ_MODS_FNS_GUARD=0): Link file service left as stock");
        return 1;
    }
    int r = xz_hook_arm(FNS_RPC_INCOMING, rpc_incoming_guard, (void *)serialised_rpc_incoming,
                        (void **)&stock_rpc_incoming);
    if (xz_log) xz_log(r ? "FNS_GUARD unavailable: Link file service left as stock"
                         : "FNS_GUARD installed: Link file service handles one request at a time");
    if (!r) (void)keep_mounts_install();
    return r;
}

void xz_fns_guard_read(struct xz_fns_guard_stats *out)
{
    if (!out) return;
    out->installed = stock_rpc_incoming != NULL;
    out->requests = __atomic_load_n(&stats.requests, __ATOMIC_RELAXED);
    out->contended = __atomic_load_n(&stats.contended, __ATOMIC_RELAXED);
    out->keep_mounts = stock_umnt != NULL;
    out->mounts_kept = __atomic_load_n(&xz_fns_keep_counts.kept, __ATOMIC_RELAXED);
    out->mounts_released = __atomic_load_n(&xz_fns_keep_counts.released, __ATOMIC_RELAXED) +
                           __atomic_load_n(&xz_fns_keep_counts.switched_off, __ATOMIC_RELAXED);
}

#ifdef XZ_FNS_GUARD_TEST
/* Host test only: the same serialiser around a model of the stock function (tests/test_fns_guard.c). */
void (*xz_fns_guard_wrap_for_test(void (*stock)(void *)))(void *)
{
    stock_rpc_incoming = stock;
    return serialised_rpc_incoming;
}
/* The UMNT hook around a model of stock mountd; pool words come from the test (tests/test_fns_keep_mounts.c). */
void (*xz_fns_keep_mounts_wrap_for_test(void (*stock)(void *), void (*reply)(void *, void *),
                                         const volatile uint32_t *pool))(void *)
{
    stock_umnt = stock;
    reply_success = reply;
    service_pool = pool;
    return kept_umnt;
}
void xz_fns_keep_mounts_switch_file_for_test(const char *path) { switch_off_file = path; }
#endif
