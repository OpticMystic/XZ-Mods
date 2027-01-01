/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "stick_first.h"
#include "runtime.h"
#include "xz_thread.h"
#include "clock_compat.h"
#include "plays.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* The first recording on a stick that comes from a computer.
 *
 * Seen on a unit on 2026-12-30 and again on 2026-12-31, a 2 TB FAT32 drive (61 million clusters of 32 KiB) at its first
 * start after a computer had written to it: MASTER REC's first write stood still for more than 22 s, twice, and the
 * recording's start was lost. Never after the player itself had written to the drive.
 *
 * FAT32 keeps a hint in its FSINFO sector: the cluster a search for a free one begins after. Stock mounts with `usefree`
 * and believes it, and Linux 3.0 looks on from there entry by entry until one is free (fat_alloc_clusters): a sector of
 * the table a read, 512 bytes, each waited for, nothing read ahead, with the stick's allocation lock held (lock_fat),
 * once for every cluster a file grows by. The map of that drive, read on the unit: from the computer's hint 1,827 table
 * sectors of used clusters, ONE free cluster, 3,966 sectors, one free cluster, 23,260 sectors, one, and then room
 * (runs of 450 to 3,800). The recorder paid for all of it: about 2 to 3.5 ms a sector on that drive.
 * The kernel writes the place it reached to FSINFO, so the player's own later starts begin in the room.
 *
 * The lock is the allocation lock only. A track load does not take it (reading a file goes through fat_get_cluster,
 * which takes none), nor does a lookup. Whatever makes a file longer or shorter on that stick waits for it: a recording
 * begun meanwhile, stock's and our own settings and history when they grow a file. One case would hold more: a new name
 * in a folder that has no free entry gets the folder a cluster, and that search runs inside vfat_create with the whole
 * stick locked (lock_super), lookups and loads included.
 *
 * What is done here, for a stick that is mounted writable as FAT32 and has the recordings folder (/PIONEER REC) or
 * our loader (/autoexec.bin), and for no other: a guest's stick is not opened at all.
 *
 *  1. The table is read through the partition, read only, from the kernel's starting entry on, 128 KiB a read (64 KiB
 *     requests) instead of 512 bytes, and the free runs are followed in the kernel's order until there is room for a
 *     recording: a place with as many free clusters as three hours of MASTER REC take (after which stock begins another
 *     file; 58,140 at 32 KiB) and no used stretch of more than 64 table sectors between them. 64 sectors are at most
 *     0.2 s for the recorder at what that drive needs for one, less than a flush of its file takes it now and then
 *     (0.5 s in the logs of good recordings). The read holds no lock and takes no turn at the stick from anybody: it
 *     is in the idle class, which the stick serves only when nobody else asks.
 *     Where the room begins within 16 table sectors of the kernel's start, nothing more is done: no write.
 *  2. Otherwise the kernel's place is moved there in the only way there is without writing to the partition itself:
 *     the free clusters before the room, and the room's first, are taken by one temporary file (XZFIRST.TMP in the
 *     recordings folder, or beside the loader), a cluster a write, and the file is deleted. Each cluster is one search
 *     of the kernel over the used stretch before it, with the allocation lock held for that stretch and let go after
 *     it; a stretch cannot be cut. They are the stretches just read, so the kernel should find them in its cache (a
 *     page of the partition that is in memory gives the file system its buffers as read: init_page_buffers; a page
 *     read through the partition has them from the start: block_read_full_page). Whether it does is measured, since
 *     the first try on a unit did not look like it (1,827 sectors read ahead in 0.5 s, and the kernel's part took
 *     6.3 s, which may as well have been its writes waiting behind stock's real-time reads at the start): the stick's
 *     count of reads is taken before, after the first cluster and at the end. More than half as many reads as the
 *     first stretch has sectors means it was read from the stick again; then the file is deleted and nothing more is
 *     taken, so no more than that first stretch was paid.
 *     Bounds: 16 MiB written at most (512 clusters of 32 KiB). Where more free clusters than that lie before any room
 *     for three hours, the place with the most room within the bound is taken, and the line says so. Never on a
 *     stick where what is taken is more than an eighth of what is free. Only when the folder has room for the name
 *     for certain (its size against the most its names can take), so that no folder grows.
 *  3. The pages of the table are given back.
 *
 * How long it lasts: syncfs at the end puts the new place into FSINFO on the stick, so it holds after a switch-off and
 * after a power cut alike, until a computer writes its own hint again. Recordings move it forward through the room.
 *
 * Why a write to a user's drive is acceptable here: it is the drive the player records to or was started from, which
 * stock writes to on its own (the recordings, its history and settings), mounted for writing, and what is written is
 * what the first recording would write first: clusters marked taken and one folder entry, then both undone; zeros go
 * into free clusters only. A stick pulled in the middle is left as a stick pulled at the start of a recording is: at
 * worst the entry XZFIRST.TMP with its clusters (deleted at the next mount here), or clusters marked taken that no
 * file has, 16 MiB at most, which a disk check gives back. No entry of another file and no other chain is written.
 *
 * Never while anything is heard or recorded. On a unit on 2026-12-31 stock's audio thread was 77 ms late twice while
 * this ran at a start (140 MB of table read, 19 clusters taken), and 45 ms once more right at its end; in starts where
 * there was nothing to do, never. At a power-on nobody hears that; with a drive plugged in during a set they would. So
 * before every read of the table, before every cluster and before it begins at all it asks whether a deck plays (any
 * of the four) or MASTER REC records (plays.h), a track loads, a RAM copy runs or a stem is urgent. Yes, or an answer
 * that cannot be had, ends it there: the file is deleted, what was read is given back, and it is begun again ten
 * seconds later and every ten seconds after that, for as long as the stick is there, once all is quiet. What was taken
 * until then has moved the kernel's place on, so nothing is done twice. A search that is not through after a minute
 * (a stick that is never idle) is ended the same way.
 * What made the audio thread wait is not known; it has no file of its own in this and takes none of these locks. The
 * one at the end fits the single call that gave 140 MB of table back: 35,000 pages and 280,000 buffer heads freed in
 * one go, and every core made to empty its page lists for it. That is no longer done: each stretch goes when its
 * cluster is taken, 4 MiB a call with a pause. For the two during the run the line now says when the read began, in
 * milliseconds since the system's start, to be held against the time of the audio thread's line; and with the file
 * /dev/shm/xz-first-write.dry everything is done but the clusters, which says whether the read or the taking it was.
 * One line a stick says what was found, what was done and what it cost; that it waits for quiet is said once. Off, for
 * sticks mounted from then on: the file /dev/shm/xz-first-write.off.
 *
 * To try it without a computer: tools/fat_test_image.py makes a small FAT32 image with that drive's three stretches
 * and an empty autoexec.bin; on a loop device mounted as stock mounts a stick, under /media/usb9, it is a stick to this
 * file, and the line says what the kernel did. The image lives in memory; no stick is written. */
#ifndef XZ_STICK_FIRST_MOUNTS
#define XZ_STICK_FIRST_MOUNTS "/proc/mounts"
#endif
#ifndef XZ_STICK_FIRST_OFF
#define XZ_STICK_FIRST_OFF "/dev/shm/xz-first-write.off"
#endif
#ifndef XZ_STICK_FIRST_MEDIA
#define XZ_STICK_FIRST_MEDIA "/media/usb"
#endif
#define RECORDINGS "/PIONEER REC"
#define LOADER "/autoexec.bin"
#define TEMP_NAME "XZFIRST.TMP" /* upper case, 8.3: one entry, no long name */
#define NEAR_SECTORS 16u
#define GAP_SECTORS 64u
#define RECORDING_BYTES UINT64_C(1905120000) /* three hours of 44.1 kHz, 16 bits, two channels */
#define TAKE_BYTES (16u << 20)
#define STICKS 16u
#ifndef XZ_STICK_FIRST_AGAIN_MS
#define XZ_STICK_FIRST_AGAIN_MS 10000u
#endif
#ifndef XZ_STICK_FIRST_FOLDER_BYTES
#define XZ_STICK_FIRST_FOLDER_BYTES(s) ((uint64_t)(s).st_size) /* a FAT folder's size is its clusters */
#endif
#ifndef XZ_STICK_FIRST_IO_CLASS
#ifdef SYS_ioprio_set
#define XZ_STICK_FIRST_IO_CLASS(value) (void)syscall(SYS_ioprio_set, 1, 0, (value)) /* this thread */
#else
#define XZ_STICK_FIRST_IO_CLASS(value) (void)(value)
#endif
#endif
#ifndef XZ_STICK_FIRST_PLAYS
extern int xz_plays_now(void) __attribute__((weak));
#define XZ_STICK_FIRST_PLAYS() (xz_plays_now ? xz_plays_now() : -1)
#endif
#ifndef XZ_STICK_FIRST_DRY
#define XZ_STICK_FIRST_DRY "/dev/shm/xz-first-write.dry"
#endif
#ifndef XZ_STICK_FIRST_DROP_BYTES
#define XZ_STICK_FIRST_DROP_BYTES (4u << 20)
#endif
#define DROP_BYTES XZ_STICK_FIRST_DROP_BYTES
#ifndef XZ_STICK_FIRST_PLAYS_MS
#define XZ_STICK_FIRST_PLAYS_MS 50u
#endif
#ifndef XZ_STICK_FIRST_MS
#define XZ_STICK_FIRST_MS 60000u /* one search: on a stick that is never idle the idle class gets nowhere */
#endif
#ifndef XZ_STICK_FIRST_READS
/* Reads the stick has completed for this partition so far (the first number of its stat file), or -1. */
static long partition_reads(const char *name)
{
    char path[96], text[64];
    snprintf(path, sizeof path, "/sys/class/block/%.31s/stat", name);
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return -1;
    const ssize_t n = read(file, text, sizeof text - 1);
    close(file);
    if (n <= 0) return -1;
    text[n] = 0;
    long value = 0;
    const char *p = text;
    while (*p == ' ') p++;
    if (*p < '0' || *p > '9') return -1;
    for (; *p >= '0' && *p <= '9'; p++) value = value * 10 + (*p - '0');
    return value;
}
#define XZ_STICK_FIRST_READS(name) partition_reads(name)
#endif
extern int xz_ram_track_load_busy(void) __attribute__((weak));
extern int xz_oc_stems_urgent(void) __attribute__((weak));

static uint32_t le16(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const unsigned char *p) { return le16(p) | le16(p + 2) << 16; }
static int read_at(int fd, uint64_t at, void *out, size_t bytes)
{
    for (size_t done = 0; done < bytes;) {
        ssize_t got;
        do got = pread(fd, (char *)out + done, bytes - done, (off_t)(at + done)); while (got < 0 && errno == EINTR);
        if (got <= 0) return -1;
        done += (size_t)got;
    }
    return 0;
}
int xz_first_fat_read(int fd, struct xz_first_fat *out)
{
    unsigned char b[512];
    memset(out, 0, sizeof *out);
    if (read_at(fd, 0, b, sizeof b) || b[510] != 0x55 || b[511] != 0xaa) return -1;
    const uint32_t sector = le16(b + 11), per_cluster = b[13], reserved = le16(b + 14), fats = b[16], fat16 = le16(b + 22);
    const uint32_t total = le16(b + 19) ? le16(b + 19) : le32(b + 32), fat_sectors = le32(b + 36), info = le16(b + 48);
    if (fat16 || !fat_sectors || !per_cluster || !fats || (sector != 512 && sector != 1024 && sector != 2048 && sector != 4096)) return -1;
    const uint64_t data = (uint64_t)reserved + (uint64_t)fats * fat_sectors;
    if (!reserved || data >= total) return -1;
    const uint32_t clusters = (uint32_t)((total - data) / per_cluster);
    /* Fewer is FAT16 to every reader; and the table must hold an entry for each, within what a 32-bit place can say. */
    if (clusters < 65525u || clusters > 0x0ffffff5u || (uint64_t)fat_sectors * sector / 4u < (uint64_t)clusters + 2u) return -1;
    if (((uint64_t)reserved + fat_sectors) * sector >= (UINT64_C(1) << 31)) return -1;
    out->sector = sector; out->reserved = reserved; out->fat_sectors = fat_sectors; out->max_cluster = clusters + 2u;
    out->cluster_bytes = sector * per_cluster;
    out->data = (uint32_t)data;
    out->free_count = out->hint = 0xffffffffu;
    if (info && info < reserved && !read_at(fd, (uint64_t)info * sector, b, sizeof b) && le32(b) == 0x41615252u && le32(b + 484) == 0x61417272u) {
        out->has_info = 1; out->free_count = le32(b + 488); out->hint = le32(b + 492);
    }
    return 0;
}
uint32_t xz_first_begins(const struct xz_first_fat *fat)
{
    uint32_t previous = fat->has_info ? fat->hint % fat->max_cluster : 2u; /* without FSINFO: FAT_START_ENT */
    if (previous < 2u) previous = 2u;
    return previous + 1u >= fat->max_cluster ? 2u : previous + 1u;
}
uint32_t xz_first_sectors(const struct xz_first_fat *fat, uint32_t walk)
{
    const uint32_t per_sector = fat->sector / 4u, begins = xz_first_begins(fat), all = fat->max_cluster - 2u;
    if (walk < fat->max_cluster - begins) return (begins + walk) / per_sector - begins / per_sector + 1u;
    const uint32_t round = begins + walk - all; /* round the end: the entry it is at */
    return (fat->max_cluster - 1u) / per_sector - begins / per_sector + 1u + round / per_sector + 1u;
}

int xz_first_bytes(const struct xz_first_fat *fat, uint32_t from, uint32_t to, uint64_t pieces[2][2])
{
    const uint32_t begins = xz_first_begins(fat), all = fat->max_cluster - 2u, straight = fat->max_cluster - begins;
    const uint64_t table = (uint64_t)fat->reserved * fat->sector;
    int n = 0;
    if (to > all) to = all;
    if (from >= to) return 0;
    if (from < straight) {
        const uint32_t end = to < straight ? to : straight;
        pieces[n][0] = table + ((uint64_t)begins + from) * 4u; pieces[n][1] = (uint64_t)(end - from) * 4u; n++;
    }
    if (to > straight) {
        const uint32_t first = from > straight ? from - straight : 0u;
        pieces[n][0] = table + (2u + (uint64_t)first) * 4u; pieces[n][1] = (uint64_t)(to - straight - first) * 4u; n++;
    }
    return n;
}
void xz_first_plan_begin(struct xz_first_plan *plan, uint32_t need, uint32_t gap, uint32_t most)
{
    memset(plan, 0, sizeof *plan);
    plan->need = need; plan->gap = gap; plan->most = most;
}
/* The place that was followed is over: the best so far, if it is. The first that is as good stays. */
static void plan_close(struct xz_first_plan *plan)
{
    if (!plan->open) return;
    plan->open = 0;
    if (plan->have && plan->seg_room <= plan->room) return;
    plan->have = 1; plan->walk = plan->seg_walk; plan->cluster = plan->seg_cluster; plan->room = plan->seg_room;
    plan->cost = plan->seg_cost; plan->places = plan->seg_places; plan->enough = plan->seg_room >= plan->need;
}
int xz_first_plan_run(struct xz_first_plan *plan, uint32_t walk, uint32_t cluster, uint32_t length)
{
    if (!length) return 0;
    if (!plan->places_seen) plan->first_walk = walk;
    for (uint32_t i = 0; i < length && plan->free_walks < sizeof plan->free_walk / sizeof plan->free_walk[0]; i++) plan->free_walk[plan->free_walks++] = walk + i;
    if (plan->open && walk - plan->last_end > plan->gap) plan_close(plan);
    if (!plan->open) {
        /* What lies before a place only grows: beyond `most`, this one and every later one are left. */
        if (plan->free_seen > plan->most) { plan->over = 1; return 1; }
        plan->open = 1; plan->seg_walk = walk; plan->seg_cluster = cluster; plan->seg_room = 0;
        plan->seg_cost = plan->free_seen; plan->seg_places = plan->places_seen;
    }
    plan->seg_room = length > plan->need - plan->seg_room ? plan->need : plan->seg_room + length; /* counted to need: no more is asked */
    plan->free_seen = length > 0xffffffffu - plan->free_seen ? 0xffffffffu : plan->free_seen + length;
    plan->places_seen++;
    plan->last_end = walk + length;
    if (plan->seg_room < plan->need) return 0;
    plan_close(plan); /* the first place with enough: nothing later is nearer */
    return 1;
}
void xz_first_plan_end(struct xz_first_plan *plan) { plan_close(plan); }

int xz_first_scan(int fd, const struct xz_first_fat *fat, struct xz_first_plan *plan, int (*stop)(void *), void *context, uint32_t *entries)
{
    static unsigned char piece[128u << 10]; /* the one thread's */
    const uint32_t all = fat->max_cluster - 2u, begins = xz_first_begins(fat);
    uint32_t at = begins, looked = 0, run_walk = 0, run_cluster = 0, run = 0;
    int decided = 0;
    while (looked < all && !decided) {
        if (at >= fat->max_cluster) at = 2u;
        uint32_t n = sizeof piece / 4u;
        if (n > fat->max_cluster - at) n = fat->max_cluster - at;
        if (n > all - looked) n = all - looked;
        if (stop && stop(context)) { *entries = looked; return XZ_FIRST_STOPPED; }
        if (read_at(fd, (uint64_t)fat->reserved * fat->sector + (uint64_t)at * 4u, piece, (size_t)n * 4u)) { *entries = looked; return XZ_FIRST_ERROR; }
        for (uint32_t i = 0; i < n && !decided; i++) {
            if (!(le32(piece + (size_t)i * 4u) & 0x0fffffffu)) {
                /* A run that goes round the table's end is one run to the search, though its halves are far apart on the stick. */
                if (!run) { run_walk = looked + i; run_cluster = at + i; }
                /* A run as long as what is asked for is told at once: its end may be gigabytes of table away. */
                if (++run >= plan->need) { decided = xz_first_plan_run(plan, run_walk, run_cluster, run); run = 0; }
            } else if (run) { decided = xz_first_plan_run(plan, run_walk, run_cluster, run); run = 0; }
        }
        looked += n; at += n;
    }
    if (!decided) { if (run) (void)xz_first_plan_run(plan, run_walk, run_cluster, run); xz_first_plan_end(plan); }
    *entries = looked;
    return XZ_FIRST_PLANNED;
}
int xz_first_room(const char *folder)
{
    struct stat s;
    DIR *d = opendir(folder);
    if (!d) return 0;
    /* Entries at most: each name a short entry and its long name's (13 letters each), the two dot entries, a label. */
    uint64_t taken = 3;
    int whole = 0;
    for (;;) {
        errno = 0;
        const struct dirent *e = readdir(d);
        if (!e) { whole = !errno; break; }
        taken += (strlen(e->d_name) + 12u) / 13u + 1u;
    }
    const int known = whole && !fstat(dirfd(d), &s) && S_ISDIR(s.st_mode);
    closedir(d);
    return known && (taken + 1u) * 32u <= XZ_STICK_FIRST_FOLDER_BYTES(s);
}
int xz_first_take(const char *folder, uint32_t clusters, uint32_t cluster_bytes, int (*each)(void *, uint32_t), void *context)
{
    static const char zeros[4096];
    char path[320];
    if ((size_t)snprintf(path, sizeof path, "%s/" TEMP_NAME, folder) >= sizeof path) { errno = ENAMETOOLONG; return -1; }
    (void)unlink(path); /* one a pull has left: it is ours by its name */
    const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    int failed = 0;
    uint32_t written = 0;
    /* A cluster a time: each is one search of the kernel, with the allocation lock held for that one and let go after it. */
    while (written < clusters && !failed) {
        for (uint32_t done = 0; done < cluster_bytes && !failed;) {
            const size_t n = cluster_bytes - done < sizeof zeros ? cluster_bytes - done : sizeof zeros;
            const ssize_t put = write(fd, zeros, n);
            if (put <= 0) failed = put < 0 && errno ? errno : EIO; else done += (uint32_t)put;
        }
        if (failed) break;
        written++;
        if (each && each(context, written)) break;
    }
    if (fsync(fd) && !failed) failed = errno;
    close(fd);
    if (unlink(path) && !failed) failed = errno;
    const int d = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC); /* the folder's entry, the table and FSINFO with the new place: on the stick now */
    if (d >= 0) {
#ifdef SYS_syncfs
        if (syscall(SYS_syncfs, d)) (void)fsync(d);
#else
        (void)fsync(d);
#endif
        close(d);
    }
    if (failed) { errno = failed; return -1; }
    return (int)written;
}

static uint32_t now_ms(void)
{
    struct timespec t = {0, 0};
    (void)xz_clock_gettime_compat(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
/* Anything that is heard or recorded, or that we cannot tell is not; a load, a RAM copy, an urgent stem. The first is forty
   reads of the player's memory: asked again when the last answer is 50 ms old. */
static int wanted_elsewhere(void *unused)
{
    static const uint32_t every_ms = XZ_STICK_FIRST_PLAYS_MS;
    static uint32_t asked_ms;
    static int plays = 1;
    (void)unused;
    if ((xz_ram_track_load_busy && xz_ram_track_load_busy()) || (xz_oc_stems_urgent && xz_oc_stems_urgent())) return 1;
    const uint32_t now = now_ms();
    if (plays || !asked_ms || (uint32_t)(now - asked_ms) >= every_ms) { plays = XZ_STICK_FIRST_PLAYS() != 0; asked_ms = now ? now : 1u; }
    return plays;
}
/* The table's pages for these entries leave the kernel's cache, 4 MiB a call, with a pause: one call for 140 MB frees 35,000
   pages and 280,000 buffer heads at once and has every core empty its page lists for it. */
static void drop(int fd, const struct xz_first_fat *fat, uint32_t from, uint32_t to)
{
    uint64_t pieces[2][2];
    const int n = xz_first_bytes(fat, from, to, pieces);
    for (int i = 0; i < n; i++)
        for (uint64_t done = 0; done < pieces[i][1]; done += DROP_BYTES) {
            const uint64_t bytes = pieces[i][1] - done < DROP_BYTES ? pieces[i][1] - done : DROP_BYTES;
            (void)posix_fadvise(fd, (off_t)(pieces[i][0] + done), (off_t)bytes, POSIX_FADV_DONTNEED);
            if (bytes == DROP_BYTES) { struct timespec pause = {0, 2000000}; nanosleep(&pause, NULL); }
        }
}
static int search_over(void *began) { return wanted_elsewhere(NULL) || (uint32_t)(now_ms() - *(const uint32_t *)began) >= XZ_STICK_FIRST_MS; }
/* This thread's reads: 1 only when nobody else asks at the stick, 0 as an ordinary thread's. It holds no lock in the first. */
static void read_idle(int on) { XZ_STICK_FIRST_IO_CLASS(on ? 3 << 13 : 0); }
static int is_folder(const char *path) { struct stat s; return !stat(path, &s) && S_ISDIR(s.st_mode); }
static int is_file(const char *path) { struct stat s; return !stat(path, &s) && S_ISREG(s.st_mode); }
/* What the kernel did for the clusters that were taken. */
struct taking {
    const char *name; long reads_at; uint32_t began, first_sectors, first_ms, first_reads; int from_stick, gave_way;
    int fd; const struct xz_first_fat *fat; const struct xz_first_plan *plan; uint32_t dropped; /* the table's pages so far given back */
};
static int taken(void *context, uint32_t written)
{
    struct taking *t = context;
    /* The stretch before this cluster has been walked: its pages go now, not all at the end. */
    if (written <= t->plan->free_walks) { drop(t->fd, t->fat, t->dropped, t->plan->free_walk[written - 1u]); t->dropped = t->plan->free_walk[written - 1u]; }
    if (written == 1u) {
        const long now = XZ_STICK_FIRST_READS(t->name);
        t->first_ms = now_ms() - t->began;
        t->first_reads = t->reads_at >= 0 && now >= t->reads_at ? (uint32_t)(now - t->reads_at) : 0u;
        /* The first stretch was read from the stick again, a sector a read: the rest would be too. Not this way then. */
        if (t->first_sectors > 64u && t->first_reads > t->first_sectors / 2u) { t->from_stick = 1; return 1; }
    }
    if (wanted_elsewhere(NULL)) { t->gave_way = 1; return 1; }
    return 0;
}
/* 1 done with this stick, 0 to be tried again. */
static int stick(const char *device, const char *mount, int *said)
{
    char line[1024], folder[200], path[200];
    const char *name = strrchr(device, '/');
    name = name ? name + 1 : device;
    snprintf(folder, sizeof folder, "%s" RECORDINGS, mount);
    snprintf(path, sizeof path, "%s" LOADER, mount);
    if (!is_folder(folder)) {
        if (!is_file(path)) return 1; /* neither: not a stick of ours, and it is not opened */
        snprintf(folder, sizeof folder, "%s", mount);
    }
    if (access(folder, W_OK)) return 1;
    const int fd = open(device, O_RDONLY | O_CLOEXEC);
    struct xz_first_fat fat;
    if (fd < 0 || xz_first_fat_read(fd, &fat)) {
        if (fd >= 0) close(fd);
        return 1; /* FAT16, or a partition this cannot read: left as it is */
    }
    /* What a pull while clusters were taken has left, at whatever mount comes next. */
    if ((size_t)snprintf(path, sizeof path, "%s/" TEMP_NAME, folder) < sizeof path && is_file(path)) (void)unlink(path);
    /* Three hours of MASTER REC, after which stock begins another file; a used stretch of 64 table sectors at most between
       its clusters; 16 MiB written at most to get there. */
    const uint32_t need = (uint32_t)((RECORDING_BYTES + fat.cluster_bytes - 1u) / fat.cluster_bytes), gap = GAP_SECTORS * (fat.sector / 4u);
    uint32_t most = TAKE_BYTES / fat.cluster_bytes;
    if (most < 1u) most = 1u;
    struct xz_first_plan plan;
    xz_first_plan_begin(&plan, need, gap, most - 1u); /* and the place's own first cluster */
    uint32_t began = now_ms(), entries = 0;
    read_idle(1);
    const int result = xz_first_scan(fd, &fat, &plan, search_over, &began, &entries);
    read_idle(0);
    const uint32_t read_ms = now_ms() - began, begins = xz_first_begins(&fat);
    const int dry = !access(XZ_STICK_FIRST_DRY, F_OK); /* for telling what delays whom: all but the clusters */
    uint32_t dropped = 0;
    const uint32_t to_place = plan.have ? xz_first_sectors(&fat, plan.walk) : 0u, take = plan.cost + 1u;
    const int free_known = fat.has_info && fat.free_count < fat.max_cluster;
    int done = 1, waits = 0;
    char what[400];
    if (plan.have)
        snprintf(what, sizeof what, "%s (%u clusters with no used stretch over %u table sectors) begins at %u, %u table sectors from where the search "
                 "begins (%u, FSINFO %s), past %u free clusters in %u places", plan.enough ? "room for a recording" : plan.over ?
                 "the most room that 16 MiB of writing reach" : "the most room there is", (unsigned)plan.room, (unsigned)GAP_SECTORS,
                 (unsigned)plan.cluster, (unsigned)to_place, (unsigned)begins, fat.has_info ? "has a hint" : "is not valid",
                 (unsigned)plan.cost, (unsigned)plan.places);
    if (result == XZ_FIRST_STOPPED) {
        done = 0; waits = 1;
        snprintf(line, sizeof line, "STICK %.31s first write: the look for room was ended after %u ms and %u entries (something plays, records or loads, "
                 "or it cannot be told, or the stick was never idle); again when all is quiet", name, (unsigned)read_ms, (unsigned)entries);
    } else if (result == XZ_FIRST_ERROR)
        snprintf(line, sizeof line, "STICK %.31s first write: its table could not be read; left as it is", name);
    else if (!plan.have)
        snprintf(line, sizeof line, "STICK %.31s first write: no free cluster in %u; left as it is", name, (unsigned)entries);
    else if (to_place <= NEAR_SECTORS)
        snprintf(line, sizeof line, "STICK %.31s first write: %s: nothing to do (table read in %u ms)", name, what, (unsigned)read_ms);
    else if (free_known ? fat.free_count / 8u < take : plan.room / 8u < take)
        snprintf(line, sizeof line, "STICK %.31s first write: %s; the stick is too full to take %u clusters for a moment: left as it is", name, what, (unsigned)take);
    else if (dry)
        snprintf(line, sizeof line, "STICK %.31s first write: %s; table read in %u ms, begun %u ms after the system's start; no cluster is taken while "
                 XZ_STICK_FIRST_DRY " is there", name, what, (unsigned)read_ms, (unsigned)began);
    else if (wanted_elsewhere(NULL)) {
        done = 0; waits = 1;
        snprintf(line, sizeof line, "STICK %.31s first write: %s; something began to play, record or load before the kernel was told; again when all is quiet", name, what);
    } else if (!xz_first_room(folder))
        snprintf(line, sizeof line, "STICK %.31s first write: %s; the folder may have no room for a name, so nothing is written and the first recording will search",
                 name, what);
    else {
        struct taking t = {name, XZ_STICK_FIRST_READS(name), now_ms(), xz_first_sectors(&fat, plan.first_walk), 0, 0, 0, 0, fd, &fat, &plan, 0};
        const int got = xz_first_take(folder, take, fat.cluster_bytes, taken, &t);
        const int failed = got < 0 ? errno : 0;
        const long reads_now = XZ_STICK_FIRST_READS(name);
        const unsigned all_ms = (unsigned)(now_ms() - t.began), reads = t.reads_at >= 0 && reads_now >= t.reads_at ? (unsigned)(reads_now - t.reads_at) : 0u;
        char how[360];
        dropped = t.dropped;
        snprintf(how, sizeof how, "table read in %u ms, begun %u ms after the system's start; %d of %u clusters taken and given back in %u ms with %u reads of the stick (the first, %u table "
                 "sectors on, in %u ms with %u)", (unsigned)read_ms, (unsigned)began, got < 0 ? 0 : got, (unsigned)take, all_ms, reads, (unsigned)t.first_sectors,
                 (unsigned)t.first_ms, (unsigned)t.first_reads);
        if (failed)
            snprintf(line, sizeof line, "STICK %.31s first write: %s; %s; the write failed (error %d)", name, what, how, failed);
        else if (t.from_stick)
            snprintf(line, sizeof line, "STICK %.31s first write: %s; %s; the kernel read the table from the stick again, so it was not gone on with", name, what, how);
        else if ((uint32_t)got < take) {
            done = 0; /* what was taken has moved the search on: the next look begins there. Said each time: it is progress */
            snprintf(line, sizeof line, "STICK %.31s first write: %s; %s; something began to play, record or load; again when all is quiet", name, what, how);
        } else
            snprintf(line, sizeof line, "STICK %.31s first write: %s; %s: a recording begins there", name, what, how);
    }
    /* What was read of the table is not kept (the kernel keeps what it changed), whether it is done or not: the rest of it. */
    drop(fd, &fat, dropped, entries);
    close(fd);
    /* That it waits is said once a stick, not every ten seconds of a set. */
    if (!waits || !*said) xz_log(line);
    if (waits) *said = 1;
    return done;
}
int xz_stick_first_look(void)
{
    static struct { char mount[128]; int seen, tries, done, said; uint32_t tried_ms; } known[STICKS]; /* the thread's alone */
    static const uint32_t again_ms = XZ_STICK_FIRST_AGAIN_MS;
    char line[512];
    int finished = 0;
    const int off = !access(XZ_STICK_FIRST_OFF, F_OK);
    FILE *table = fopen(XZ_STICK_FIRST_MOUNTS, "re");
    if (!table) return 0;
    for (unsigned i = 0; i < STICKS; i++) known[i].seen = 0;
    while (fgets(line, sizeof line, table)) {
        /* "device mount type options ...": cut by hand (sscanf of this C standard is newer than the unit's library). */
        char *device = line, *mount = strchr(line, ' '), *type = mount ? strchr(mount + 1, ' ') : NULL, *options = type ? strchr(type + 1, ' ') : NULL;
        char *end = options ? strchr(options + 1, ' ') : NULL;
        if (!end) continue;
        *mount++ = 0; *type++ = 0; *options++ = 0; *end = 0;
        if (strcmp(type, "vfat") || strncmp(mount, XZ_STICK_FIRST_MEDIA, strlen(XZ_STICK_FIRST_MEDIA)) || strlen(mount) >= sizeof known[0].mount) continue;
        if (strncmp(options, "rw", 2) || (options[2] && options[2] != ',')) continue; /* mounted read-only */
        unsigned at = STICKS, room = STICKS;
        for (unsigned i = 0; i < STICKS; i++) {
            if (!strcmp(known[i].mount, mount)) at = i;
            else if (!known[i].mount[0] && room == STICKS) room = i;
        }
        if (at == STICKS) {
            if (room == STICKS) continue;
            at = room;
            snprintf(known[at].mount, sizeof known[at].mount, "%s", mount);
            known[at].tries = known[at].said = 0;
            known[at].done = off; /* mounted while it was off: not looked at later either */
        }
        known[at].seen = 1;
        if (known[at].done) continue;
        const uint32_t now = now_ms();
        if (wanted_elsewhere(NULL) || (known[at].tries && (uint32_t)(now - known[at].tried_ms) < again_ms)) continue;
        known[at].tries = 1;
        known[at].done = stick(device, mount, &known[at].said);
        known[at].tried_ms = now_ms();
        finished += known[at].done;
    }
    fclose(table);
    for (unsigned i = 0; i < STICKS; i++)
        if (!known[i].seen) known[i].mount[0] = 0; /* gone: one that is mounted there later is another stick */
    return finished;
}
#ifndef XZ_STICK_FIRST_NO_RUNTIME
static void *watch(void *unused)
{
    prctl(PR_SET_NAME, "xz-stickfirst", 0, 0, 0);
    setpriority(PRIO_PROCESS, 0, 10); /* this thread only: last in line */
    for (;;) {
        struct timespec second = {1, 0};
        (void)xz_stick_first_look();
        nanosleep(&second, NULL);
    }
    return unused;
}
void xz_stick_first_service(void)
{
    static int done;
    pthread_t thread;
    if (done) return;
    done = 1;
    if (XZ_THREAD_CREATE(&thread, watch, NULL)) { xz_log("STICK first write: the thread could not start"); return; }
    pthread_detach(thread);
}
#endif
