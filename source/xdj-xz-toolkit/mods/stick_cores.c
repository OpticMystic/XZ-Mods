/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "stick_cores.h"
#include "runtime.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* Where the exFAT sticks' helpers may run.
 *
 * Stock mounts an exFAT stick with /sbin/mount.exfat-fuse (12-usb-memory-auto-mount.rules), which stays as a
 * process of its own, one per stick, single-threaded (it passes "-s" to FUSE). Every read and write of that stick
 * is answered by it, at normal priority, and init's affinity pins it to core 0. Core 0 is 97-100 % busy with the
 * stock player's real-time threads during four-deck play, so what is left there is all that every stick of the
 * unit shares. Stock's MASTER REC adds its writer to the same core (mixerengine::WavWriter::run pins itself to core
 * 0 at RR 46: a wake-up every 176 frames, a 32 KiB write every 186 ms), which takes from what the helpers get. A
 * DECK 3/4 track that is not in RAM is read from its stick by the deck's own thread with 46 ms queued, so a helper
 * that is held up is a dropout on that deck.
 *
 * Round 6 (2026-11-27, r155) measured the same shortage from the Link file service and let the helper run on core 2
 * as well, the I/O core, where it stays below every real-time thread. That covered the first helper found in /proc
 * and only while LIVE STEMS was on. With several sticks on a hub the others stayed on core 0. It now covers every
 * stick, whatever the settings are.
 *
 * The mount table says how many helpers there must be. /proc is walked only while fewer are known, at most every
 * five seconds, so a unit with FAT32 sticks never pays for a walk. Off for an A/B on one player: the file
 * /dev/shm/xz-stick-cores.off (back to core 0 within a second or two). */
#ifndef XZ_STICK_CORES_PROC
#define XZ_STICK_CORES_PROC "/proc"
#endif
#ifndef XZ_STICK_CORES_MOUNTS
#define XZ_STICK_CORES_MOUNTS "/proc/mounts"
#endif
#ifndef XZ_STICK_CORES_OFF
#define XZ_STICK_CORES_OFF "/dev/shm/xz-stick-cores.off"
#endif
#define HELPER "mount.exfat-fus" /* the kernel keeps 15 characters of the name */
#define HELPERS 16u              /* five sticks a port, with partitions to spare */
#define WALK_EVERY_MS 5000u

static struct { int pid; unsigned mask; } helper[HELPERS];
static unsigned held, last_mounts;
static uint32_t walked_at;
static int walked;

static uint32_t clock_ms(void)
{
    struct timespec t = {0, 0};
    /* glibc 2.13 keeps clock_gettime in librt; the runtime links only libc. */
    syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
/* The mounted sticks that a FUSE helper answers for: "<device> /media/<...> fuse<...> ...". */
static unsigned helper_mounts(void)
{
    FILE *f = fopen(XZ_STICK_CORES_MOUNTS, "re");
    char line[512];
    unsigned count = 0;
    int start = 1;
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        int first = start;
        start = strchr(line, '\n') != NULL;
        if (!first) continue; /* the rest of a long line */
        char *directory = strchr(line, ' ');
        char *type = directory ? strchr(directory + 1, ' ') : NULL;
        if (type && !strncmp(directory, " /media/", 8) && !strncmp(type, " fuse", 5)) count++;
    }
    fclose(f);
    return count;
}
static int is_helper(const char *pid)
{
    char path[64], name[32];
    int length = snprintf(path, sizeof path, "%s/%.10s/comm", XZ_STICK_CORES_PROC, pid);
    if (length < 0 || (size_t)length >= sizeof path) return 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n = read(fd, name, sizeof name - 1);
    close(fd);
    if (n <= 0) return 0;
    name[n] = 0;
    return !strcmp(name, HELPER "\n");
}
static void walk(void)
{
    DIR *all = opendir(XZ_STICK_CORES_PROC);
    struct dirent *entry;
    if (!all) return;
    while (held < HELPERS && (entry = readdir(all))) {
        if (entry->d_name[0] < '1' || entry->d_name[0] > '9' || !is_helper(entry->d_name)) continue;
        int pid = atoi(entry->d_name);
        unsigned at = 0;
        while (at < held && helper[at].pid != pid) at++;
        if (at < held) continue;
        helper[held].pid = pid; helper[held].mask = 0; held++;
    }
    closedir(all);
}
void xz_stick_cores_service(void)
{
    unsigned want = access(XZ_STICK_CORES_OFF, F_OK) ? 1u << 0 | 1u << 2 : 1u << 0;
    uint32_t now = clock_ms();
    for (unsigned i = 0; i < held;) { /* a pulled stick's helper ends; its number may come back as something else */
        char pid[12];
        snprintf(pid, sizeof pid, "%d", helper[i].pid);
        if (is_helper(pid)) i++;
        else helper[i] = helper[--held];
    }
    unsigned mounts = helper_mounts();
    if (held < mounts && (!walked || mounts > last_mounts || (uint32_t)(now - walked_at) >= WALK_EVERY_MS)) {
        walked = 1; walked_at = now;
        walk();
    }
    last_mounts = mounts;
    for (unsigned i = 0; i < held; i++) {
        if (helper[i].mask == want) continue;
        cpu_set_t set;
        CPU_ZERO(&set);
        for (unsigned cpu = 0; cpu < 3; cpu++) if (want & 1u << cpu) CPU_SET(cpu, &set);
        if (sched_setaffinity(helper[i].pid, sizeof set, &set)) continue; /* gone meanwhile: the next pass drops it */
        helper[i].mask = want;
        char line[96];
        snprintf(line, sizeof line, "STICK helper %d (%u of %u) may run on %s", helper[i].pid, i + 1, held,
                 want & 4u ? "cores 0 and 2" : "core 0 (stock)");
        xz_log(line);
    }
}
