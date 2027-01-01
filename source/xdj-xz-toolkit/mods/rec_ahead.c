/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "rec_ahead.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

/* A recording that runs into used clusters.
 *
 * FAT gives a growing file its next cluster by looking on from the last one it gave, entry by entry, until one is free
 * (fat_alloc_clusters), with the stick's allocation lock held; a sector of the table that is not in memory is read from
 * the stick, 512 bytes a read, each waited for: 2 to 3.5 ms on the drive this was found on. A stretch of used clusters
 * in the recording's way is that for every sector of it. stick_first.c puts the first cluster of a session into room,
 * at rest; it cannot make the room last.
 *
 * Seen on a unit on 2027-01-01, a 2 TB drive from a computer on which recordings had been deleted: the room that
 * stick_first.c could reach was 623 clusters, two minutes; the second recording used it up, met the next used stretch
 * 54 s into its file, and a write stood still for more than 22 s nine times: the recorder's ring holds 22.7 s, the
 * rest was lost. With the same table in the kernel's cache the search costs nothing: on a unit, a file system in memory
 * with that drive's stretches, 29,054 sectors were walked in 0.4 s without one read of the device.
 *
 * So while MASTER REC records, the table ahead of the recording is in memory before the recorder gets there.
 *
 *  - Where the recording is: the cluster of its last block, asked of the kernel (FIBMAP on the recorder's temporary
 *    file, read only). A file with nothing in it yet begins where FSINFO says, as the kernel does.
 *  - How far ahead: from there on the table is read through the partition, read only, until ten minutes of recording
 *    (the free clusters they take) lie before the first entry that has not been read. Used stretches on the way are
 *    read like the rest: they are what this is for.
 *  - How it is read: 128 KiB a read with a pause, 1 MiB each half second at most, in the idle class, which the stick
 *    serves only when nobody else asks. Only when less than 45 s of free clusters lie before unread table (REC pressed
 *    right after a mount, or in the middle of a long stretch, with stick_first.c not done) it is read at once and as a
 *    real-time reader at its last level: the recorder is then standing in that very search, or about to, and its
 *    own reads are real-time ones, a sector each. A stretch of 284,000 sectors, the longest seen, is 142 MB of table:
 *    13 s at what that drive gave at rest (11 MB/s), inside the 22.7 s of the ring; with decks reading the same
 *    stick it can take longer, and then audio is lost as before, for less long.
 *  - That it stays: a page read once is on the kernel's inactive list, where a track load takes it. So what is held
 *    is read again, round and round, with what is left of each half second's megabyte: a second reading moves a page
 *    to the active list, and one that has gone is brought back by it. How often that happened is counted (reads the
 *    stick did during a second reading).
 *  - What it holds: the table for the stretches and ten minutes, 192 MiB at most. Behind the recording nothing is
 *    given back by a call: those pages are read no more and the kernel takes them when it wants memory.
 *
 * This runs while decks play. What it does to others is bounded by what it does not do: no file is written, no
 * lock of the file system is taken (the partition is read beside it), nothing is mapped or unmapped, nothing is given
 * back in a large call and no core is made to empty its page lists (all of which the first version of stick_first.c
 * did when stock's audio thread was 77 ms late), and never more than 128 KiB is asked of the kernel at once. Memory
 * comes in at 2 MB a second at most outside the urgent case, with 16 buffer heads for every 8 KiB.
 *
 * Stock's other writes on that stick wait for the same allocation lock. They wait less: the search they wait for
 * no longer reads.
 *
 * Two lines a recording: when the first ten minutes are ahead, and at its end what was crossed and how close it came.
 * Off, for recordings begun from then on: the file /dev/shm/xz-rec-ahead.off. */
#define PIECE (128u << 10)
static uint32_t le32_at(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t clusters_all(const struct xz_rec_ahead *a) { return a->fat.max_cluster - 2u; }
static uint32_t cluster_at(const struct xz_rec_ahead *a, uint64_t place) { return 2u + (uint32_t)(((uint64_t)(a->origin - 2u) + place) % clusters_all(a)); }
#ifndef XZ_REC_AHEAD_READS
static long device_reads(void *context); /* reads the stick has completed for the partition so far */
#define XZ_REC_AHEAD_READS(context) device_reads(context)
#endif
void xz_rec_ahead_begin(struct xz_rec_ahead *a, const struct xz_first_fat *fat, uint32_t front)
{
    memset(a, 0, sizeof *a);
    a->fat = *fat;
    a->origin = front < 2u || front >= fat->max_cluster ? 2u : front;
    a->least_lead = 0xffffffffu;
}
void xz_rec_ahead_front(struct xz_rec_ahead *a, uint32_t front, uint32_t clusters)
{
    const uint32_t all = clusters_all(a);
    if (front < 2u || front >= a->fat.max_cluster) front = 2u;
    uint64_t place = a->front - a->front % all + ((uint64_t)front + all - a->origin) % all;
    if (place < a->front) place += all; /* round the table's end */
    if (place > a->read_to) {
        /* The recorder is where nothing was read: it has searched that itself. From there on. */
        if (a->read_to > a->front || a->front) a->late++;
        a->read_to = a->again_at = place; a->free_ahead = a->again_free = 0; a->used_run = 0; a->all_read = 0;
    } else {
        a->free_ahead -= clusters < a->free_ahead ? clusters : a->free_ahead;
        if (a->again_at > a->front) a->again_free -= clusters < a->again_free ? clusters : a->again_free;
    }
    a->front = place;
    if (a->again_at < place) { a->again_at = place; a->again_free = 0; }
}
int xz_rec_ahead_urgent(const struct xz_rec_ahead *a, uint32_t soon) { return !a->all_read && !a->capped && a->free_ahead < soon; }
/* Entries [place, place + n) of the table into piece; n is cut at the table's end. 0 when it cannot be read. */
static uint32_t entries(const struct xz_rec_ahead *a, int fd, uint64_t place, uint32_t n, unsigned char *piece)
{
    const uint32_t cluster = cluster_at(a, place);
    if (n > a->fat.max_cluster - cluster) n = a->fat.max_cluster - cluster;
    const uint64_t at = (uint64_t)a->fat.reserved * a->fat.sector + (uint64_t)cluster * 4u;
    for (size_t done = 0; done < (size_t)n * 4u;) {
        ssize_t got;
        do got = pread(fd, piece + done, (size_t)n * 4u - done, (off_t)(at + done)); while (got < 0 && errno == EINTR);
        if (got <= 0) return 0;
        done += (size_t)got;
    }
    return n;
}
int xz_rec_ahead_step(struct xz_rec_ahead *a, int fd, uint64_t budget, uint32_t want, uint64_t most, void (*pause)(void *), void *context)
{
    static unsigned char piece[PIECE]; /* the one thread's */
    const uint32_t all = clusters_all(a), long_run = 16u * (a->fat.sector / 4u);
    /* Further ahead. */
    while (budget && !a->all_read && a->free_ahead < want) {
        if (a->read_to - a->front >= all) { a->all_read = 1; break; }
        if ((a->read_to - a->front) * 4u >= most) { a->capped = 1; break; }
        uint32_t n = PIECE / 4u;
        if (n > all - (uint32_t)(a->read_to - a->front)) n = all - (uint32_t)(a->read_to - a->front);
        n = entries(a, fd, a->read_to, n, piece);
        if (!n) return -1;
        for (uint32_t i = 0; i < n; i++) {
            if (le32_at(piece + (size_t)i * 4u) & 0x0fffffffu) { a->used_run++; continue; }
            if (a->used_run >= long_run) {
                /* A stretch the recorder would have stood in is read to its end: with so many free clusters still before it. */
                const uint32_t sectors = a->used_run / (a->fat.sector / 4u);
                a->stretches++;
                if (sectors > a->longest) a->longest = sectors;
                if (a->free_ahead < a->least_lead) a->least_lead = a->free_ahead;
            }
            a->used_run = 0;
            a->free_ahead++;
        }
        a->read_to += n; a->bytes_new += (uint64_t)n * 4u;
        budget -= budget < (uint64_t)n * 4u ? budget : (uint64_t)n * 4u;
        if (pause && budget) pause(context);
    }
    /* What is held, again: it stays in memory by being read, and what has gone comes back. A megabyte a call at most:
       a call in a hurry has all the budget there is, and that is for what is ahead. */
    if (budget > (1u << 20)) budget = 1u << 20;
    while (budget && a->read_to > a->front) {
        if (a->again_at >= a->read_to) { a->free_ahead = a->again_free; a->again_at = a->front; a->again_free = 0; break; } /* once through: the count is exact again */
        uint32_t n = PIECE / 4u;
        if (n > a->read_to - a->again_at) n = (uint32_t)(a->read_to - a->again_at);
        const long before = XZ_REC_AHEAD_READS(context);
        n = entries(a, fd, a->again_at, n, piece);
        if (!n) return -1;
        if (XZ_REC_AHEAD_READS(context) > before) a->again_from_stick++;
        for (uint32_t i = 0; i < n; i++) a->again_free += !(le32_at(piece + (size_t)i * 4u) & 0x0fffffffu);
        a->again_at += n; a->bytes_again += (uint64_t)n * 4u;
        budget -= budget < (uint64_t)n * 4u ? budget : (uint64_t)n * 4u;
        if (pause && budget) pause(context);
    }
    return a->free_ahead >= want || a->all_read;
}

#ifdef XZ_REC_AHEAD_NO_RUNTIME
#ifndef XZ_REC_AHEAD_TEST_READS
static long device_reads(void *context) { (void)context; return 0; }
#endif
#else
#include "runtime.h"
#include "xz_thread.h"
#include "clock_compat.h"
#include "recorder_state.h"
#include <linux/fs.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#pragma weak xz_recorder_state
#define OFF "/dev/shm/xz-rec-ahead.off"
#define TRY "/dev/shm/xz-rec-ahead.try" /* test only: the path of a growing file to follow as if it were the recording */
#define WAV_BYTES_A_SECOND 176400u      /* 44.1 kHz, 16 bits, two channels */
#define AHEAD_S 600u
#define URGENT_S 45u
#define TICK_MS 500u
#define TICK_BYTES (1u << 20)
#define MOST_BYTES (192u << 20)

static struct {
    int fd;                       /* the partition, read only; -1 none */
    char name[32], file[320];     /* its name for the lines; the file that is followed */
    struct xz_rec_ahead ahead;
    uint64_t file_clusters;       /* clusters the file had when last looked at */
    uint32_t began_ms, ready_ms, urgent_ticks;
    int said_ready;
} session = {.fd = -1};
static uint32_t now_ms(void)
{
    struct timespec t = {0, 0};
    (void)xz_clock_gettime_compat(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static long device_reads(void *context)
{
    char path[96], text[64];
    (void)context;
    snprintf(path, sizeof path, "/sys/class/block/%.31s/stat", session.name);
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return 0;
    const ssize_t n = read(file, text, sizeof text - 1);
    close(file);
    long value = 0;
    if (n <= 0) return 0;
    text[n] = 0;
    const char *p = text;
    while (*p == ' ') p++;
    for (; *p >= '0' && *p <= '9'; p++) value = value * 10 + (*p - '0');
    return value;
}
static void io_class(int value)
{
#ifdef SYS_ioprio_set
    (void)syscall(SYS_ioprio_set, 1, 0, value); /* this thread */
#else
    (void)value;
#endif
}
static void pause_a_moment(void *urgent)
{
    if (*(const int *)urgent) return;
    struct timespec moment = {0, 20000000};
    nanosleep(&moment, NULL);
}
/* The partition a path is on, when it is a FAT32 stick: its device into out. The longest mount that begins the path. */
static int device_of(const char *path, char *out, size_t size)
{
    char line[512];
    size_t best = 0;
    FILE *table = fopen("/proc/mounts", "re");
    if (!table) return -1;
    out[0] = 0;
    while (fgets(line, sizeof line, table)) {
        char *mount = strchr(line, ' '), *type = mount ? strchr(mount + 1, ' ') : NULL, *end = type ? strchr(type + 1, ' ') : NULL;
        if (!end) continue;
        *mount++ = 0; *type++ = 0; *end = 0;
        const size_t n = strlen(mount);
        if (n <= best || strncmp(path, mount, n) || path[n] != '/') continue;
        best = n;
        snprintf(out, size, "%.100s", strcmp(type, "vfat") ? "" : line);
    }
    fclose(table);
    return out[0] ? 0 : -1;
}
/* Where the kernel will look for the file's next cluster, and how many clusters the file has. -1 when it cannot be asked. */
static int front_of(const char *path, const struct xz_first_fat *fat, int device, uint32_t *front, uint64_t *clusters)
{
    struct stat s;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    int result = -1;
    if (!fstat(fd, &s) && S_ISREG(s.st_mode)) {
        *clusters = ((uint64_t)s.st_size + fat->cluster_bytes - 1u) / fat->cluster_bytes;
        if (!s.st_size) {
            /* Nothing written yet: the kernel begins where FSINFO says, which it keeps up to date in its cache. */
            struct xz_first_fat now;
            if (!xz_first_fat_read(device, &now)) { *front = xz_first_begins(&now); result = 0; }
        } else {
            int block = (int)(((uint64_t)s.st_size - 1u) / fat->sector); /* in blocks of the file system: its sectors */
            /* The answer is the sector on the partition in an int: beyond 1 TiB its sign bit is part of the number. */
            if (!ioctl(fd, FIBMAP, &block) && block && (uint32_t)block >= fat->data) {
                const uint32_t last = 2u + ((uint32_t)block - fat->data) / (fat->cluster_bytes / fat->sector);
                *front = last + 1u >= fat->max_cluster ? 2u : last + 1u;
                result = 0;
            }
        }
    }
    close(fd);
    return result;
}
static uint32_t seconds_of(uint32_t clusters) { return (uint32_t)((uint64_t)clusters * session.ahead.fat.cluster_bytes / WAV_BYTES_A_SECOND); }
static void end(void)
{
    char line[720];
    if (session.fd < 0) return;
    const struct xz_rec_ahead *a = &session.ahead;
    snprintf(line, sizeof line, "MASTER REC ahead: %.31s: %u used stretches of 16 table sectors or more were read before the recording came to them, the longest "
             "%u sectors; the closest it came to one that was not read to its end: %u s%s; %u KiB of table read, %u KiB again to keep it, %u of those "
             "pieces from the stick; %u times in a hurry%s%s", session.name, (unsigned)a->stretches, (unsigned)a->longest,
             a->least_lead == 0xffffffffu ? 0u : (unsigned)seconds_of(a->least_lead), a->least_lead == 0xffffffffu ? " (none met)" : "",
             (unsigned)(a->bytes_new >> 10), (unsigned)(a->bytes_again >> 10), (unsigned)a->again_from_stick, (unsigned)session.urgent_ticks,
             a->late ? "; THE RECORDER SEARCHED TABLE THAT WAS NOT READ" : "", a->capped ? "; more table lay ahead than is held (192 MiB)" : "");
    xz_log(line);
    close(session.fd);
    session.fd = -1;
}
static void begin(const char *file)
{
    char device[128], line[320];
    struct xz_first_fat fat;
    uint32_t front;
    if (!access(OFF, F_OK) || device_of(file, device, sizeof device)) return;
    const int fd = open(device, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    if (xz_first_fat_read(fd, &fat) || front_of(file, &fat, fd, &front, &session.file_clusters)) { close(fd); return; }
    const char *name = strrchr(device, '/');
    session.fd = fd;
    snprintf(session.name, sizeof session.name, "%.31s", name ? name + 1 : device);
    snprintf(session.file, sizeof session.file, "%.319s", file);
    xz_rec_ahead_begin(&session.ahead, &fat, front);
    session.began_ms = now_ms(); session.said_ready = 0; session.urgent_ticks = 0;
    snprintf(line, sizeof line, "MASTER REC ahead: %.31s: the recording's next cluster is looked for from %u on", session.name, (unsigned)front);
    xz_log(line);
}
static void tick(void)
{
    struct xz_recorder_state recorder;
    char file[320] = "";
    if (xz_recorder_state && !xz_recorder_state(&recorder) && recorder.known && recorder.recording && recorder.file[0]) {
        const char *slash = strrchr(recorder.file, '/');
        if (slash) snprintf(file, sizeof file, "%.*s/RECTMP.WAV", (int)(slash - recorder.file), recorder.file); /* what stock writes until the file closes */
    } else {
        const int try = open(TRY, O_RDONLY | O_CLOEXEC);
        if (try >= 0) {
            const ssize_t n = read(try, file, sizeof file - 1);
            close(try);
            file[n > 0 ? n : 0] = 0;
            file[strcspn(file, "\r\n")] = 0;
        }
    }
    if (session.fd >= 0 && strcmp(file, session.file)) end(); /* stopped, or another file */
    if (!file[0]) return;
    if (session.fd < 0) begin(file);
    if (session.fd < 0) return;
    struct xz_rec_ahead *a = &session.ahead;
    uint32_t front;
    uint64_t clusters;
    if (!front_of(session.file, &a->fat, session.fd, &front, &clusters)) {
        xz_rec_ahead_front(a, front, clusters > session.file_clusters ? (uint32_t)(clusters - session.file_clusters) : 0u);
        session.file_clusters = clusters;
    }
    const uint32_t a_second = WAV_BYTES_A_SECOND / a->fat.cluster_bytes + 1u, want = AHEAD_S * a_second;
    /* In a hurry: less than 45 s of free clusters before table that has not been read. Then those 45 s are read at once,
       whatever lies before them, as a real-time reader at its last level; all else at a megabyte a turn in the idle class. */
    int urgent = xz_rec_ahead_urgent(a, URGENT_S * a_second);
    io_class(urgent ? 1 << 13 | 7 : 3 << 13);
    session.urgent_ticks += (uint32_t)urgent;
    const int ready = urgent ? xz_rec_ahead_step(a, session.fd, MOST_BYTES, URGENT_S * a_second, MOST_BYTES, pause_a_moment, &urgent) > 0 && a->free_ahead >= want
                             : xz_rec_ahead_step(a, session.fd, TICK_BYTES, want, MOST_BYTES, pause_a_moment, &urgent);
    io_class(0);
    if (ready > 0 && !session.said_ready) {
        char line[320];
        session.said_ready = 1;
        snprintf(line, sizeof line, "MASTER REC ahead: %.31s: the table for the next %u s of recording is in memory %u ms after it began: %u KiB of it, "
                 "%u used stretches of 16 sectors or more, the longest %u%s", session.name, (unsigned)seconds_of(a->free_ahead),
                 (unsigned)(now_ms() - session.began_ms), (unsigned)(a->bytes_new >> 10), (unsigned)a->stretches, (unsigned)a->longest,
                 session.urgent_ticks ? "; read in a hurry" : "");
        xz_log(line);
    }
}
static void *watch(void *unused)
{
    prctl(PR_SET_NAME, "xz-recahead", 0, 0, 0);
    setpriority(PRIO_PROCESS, 0, 10); /* this thread only: last in line */
    for (;;) {
        struct timespec half = {0, TICK_MS * 1000000L};
        tick();
        nanosleep(&half, NULL);
    }
    return unused;
}
void xz_rec_ahead_service(void)
{
    static int done;
    pthread_t thread;
    if (done) return;
    done = 1;
    if (XZ_THREAD_CREATE(&thread, watch, NULL)) { xz_log("MASTER REC ahead: the thread could not start"); return; }
    pthread_detach(thread);
}
#endif
