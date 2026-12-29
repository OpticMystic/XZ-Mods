/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "code_pages.h"
#include "ram/lowzone.h"
#include "runtime.h"
#include "xz_thread.h"
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* Linux maps a page of a program when it is first used, in a page fault, and a fault waits while another thread maps or
 * unmaps memory. Seen on a unit on 2026-12-28 as playback began: stock's audio thread (FIFO 99) had waited 5.5 ms in
 * do_page_fault at the first instruction of dsp::SimpleCrossFade::calculateStretchData, twice what its buffer holds.
 *
 * The threads of a process share the page table. So one normal-priority thread reads a byte of every code page of the
 * player and of the mods once, early: about a thousand short faults that nobody hears.
 *
 * A page that is there does not stay there. Once recordings and tracks fill the memory, the kernel takes pages back or
 * moves them, and each is a fault again for whoever needs it next. Seen on 2026-12-28 four minutes into a recording of
 * a four-deck mix: 15 such faults of the audio thread within three seconds, three of them of 38 to 61 ms, at code that
 * had run 700 times a second until then. So what the audio thread uses of files is locked in memory (LOCKED below: the
 * player, the mods, and the C and sound libraries), and the kernel is told not to move pages to make large free blocks
 * (extfrag_threshold: 1000 is "never worth it"); it then frees pages of the file cache for them, as kernels before
 * 2.6.35 did.
 *
 * It still moves some when free memory is low, also pages that belong to no file: the player's heap, variables and
 * buffers (the last two repeats of a mix came from a buffer of the wave display and one of the recorder's limiter). So
 * all of those that is in use is locked too, again every 20 s for what came since (xz_code_pages_pin). The unit has no swap,
 * such pages never leave the memory anyway, so this costs none. A page that is locked is not moved (Linux 3.0). */
#define PAGE 4096u
#define LOCK_AT_ONCE (64u * PAGE) /* a fault of another thread waits for one such piece at most */
#ifndef XZ_CODE_PAGES_MOVES
#define XZ_CODE_PAGES_MOVES "/proc/sys/vm/extfrag_threshold"
#endif
#ifndef XZ_CODE_PAGES_MAP
#define XZ_CODE_PAGES_MAP "/proc/self/pagemap"
#define XZ_CODE_PAGES_FLAGS "/proc/kpageflags"
#endif
static long faults(void)
{
    struct rusage used;
#ifndef RUSAGE_THREAD
#define RUSAGE_THREAD 1
#endif
    return getrusage(RUSAGE_THREAD, &used) ? 0 : used.ru_minflt + used.ru_majflt;
}
long xz_code_pages_ready(const void *from, size_t bytes)
{
    long before = faults();
    const volatile unsigned char *at = from;
    for (size_t i = 0; i < bytes; i += PAGE - ((uintptr_t)(at + i) & (PAGE - 1u))) (void)at[i];
    return faults() - before;
}
int xz_code_pages_lock(const void *from, size_t bytes)
{
    const uintptr_t end = ((uintptr_t)from + bytes + PAGE - 1u) & ~(uintptr_t)(PAGE - 1u);
    int failed = 0;
    if (!bytes) return 0;
    for (uintptr_t at = (uintptr_t)from & ~(uintptr_t)(PAGE - 1u); at < end; at += LOCK_AT_ONCE)
        if (mlock((const void *)at, end - at < LOCK_AT_ONCE ? end - at : LOCK_AT_ONCE)) failed = errno;
    return failed;
}
/* A mapping that was locked stays so, with all that is used in it later, and one the player made since is not. Until 2026-12-29
 * every pass locked all 240 MiB again: 4 s of every 20 in calls that hold the memory-map lock, each of which also has all four
 * cores empty their page lists, and stock's audio thread waited behind one for 38 ms. */
int xz_code_pages_locked(int pagemap, int pageflags, const void *from, size_t bytes)
{
    enum { AT_ONCE = 256 };
    uint64_t entry[AT_ONCE], flags;
    const uint64_t first = (uintptr_t)from / PAGE, pages = bytes / PAGE;
    if (pagemap < 0 || pageflags < 0) return 0;
    for (uint64_t i = 0; i < pages; i += AT_ONCE) {
        const size_t n = pages - i < AT_ONCE ? (size_t)(pages - i) : AT_ONCE;
        const ssize_t got = pread64(pagemap, entry, n * sizeof entry[0], (off64_t)((first + i) * sizeof entry[0]));
        if (got <= 0) return 0;
        for (size_t k = 0; k < (size_t)got / sizeof entry[0]; k++) {
            if (!(entry[k] >> 63)) continue;
            const uint64_t frame = entry[k] & ((UINT64_C(1) << 55) - 1u);
            if (!frame || pread64(pageflags, &flags, sizeof flags, (off64_t)(frame * sizeof flags)) != sizeof flags) return 0;
            return (flags >> 18 & 1u) != 0; /* "unevictable": what a lock makes of a page */
        }
    }
    return 0;
}
/* In short pieces at a high priority, because a fault of any thread waits meanwhile: see ram/lowzone.h. */
size_t xz_code_pages_pin(const void *from, size_t bytes)
{
    enum { LOOK = 1024, HOLE = 16 }; /* pages */
    unsigned char there[LOOK];
    uintptr_t at = (uintptr_t)from & ~(uintptr_t)(PAGE - 1u), begin = 0, last = 0;
    const uintptr_t end = ((uintptr_t)from + bytes + PAGE - 1u) & ~(uintptr_t)(PAGE - 1u);
    size_t kept = 0;
    for (; at < end; at += LOOK * PAGE) {
        size_t n = (end - at) / PAGE < LOOK ? (end - at) / PAGE : LOOK;
        if (mincore((void *)at, n * PAGE, there)) memset(there, 0, sizeof there);
        for (size_t i = 0; i <= n; i++) {
            uintptr_t page = at + i * PAGE;
            if (i < n && (there[i] & 1u)) {
                if (!begin) begin = page;
                last = page;
            }
            /* A run ends at a hole, at the end, and where this look ends. */
            if (begin && (i == n || page - last > HOLE * PAGE)) {
                if (!xz_lowzone_mlock((void *)begin, last + PAGE - begin)) kept += last + PAGE - begin;
                begin = 0;
            }
        }
    }
    return kept;
}
int xz_code_pages_library(const char *path)
{
    static const char *const used[] = {"/libxz-", "/ld-", "/libc.", "/libc-", "/libpthread", "/librt", "/libm.", "/libm-",
                                       "/libgcc_s", "/libstdc++", "/libasound"};
    if (!path || !path[0]) return 1; /* the player itself has no name here */
    for (unsigned i = 0; i < sizeof used / sizeof used[0]; i++) if (strstr(path, used[i])) return 1;
    return 0;
}
int xz_code_pages_stay(const char *path)
{
    int file = open(path, O_WRONLY | O_CLOEXEC), done;
    if (file < 0) return -1;
    done = write(file, "1000\n", 5) == 5;
    close(file);
    return done ? 0 : -1;
}
#ifndef XZ_CODE_PAGES_NO_RUNTIME
struct sum { long faults; size_t bytes, locked; int failed; };
static int object(struct dl_phdr_info *info, size_t size, void *context)
{
    struct sum *sum = context;
    (void)size;
    if (!xz_code_pages_library(info->dlpi_name)) return 0;
    for (unsigned i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *part = &info->dlpi_phdr[i];
        const void *from = (const void *)(info->dlpi_addr + part->p_vaddr);
        int failed;
        if (part->p_type != PT_LOAD || !(part->p_flags & PF_R)) continue;
        if (part->p_flags & PF_X) {
            sum->faults += xz_code_pages_ready(from, part->p_filesz);
            sum->bytes += part->p_filesz;
        }
        /* p_filesz: variables that start as zero lie in no file and are not taken back. */
        if ((failed = xz_code_pages_lock(from, part->p_filesz))) sum->failed = failed;
        else sum->locked += part->p_filesz;
    }
    return 0;
}
static void pause_a_little(void) { struct timespec nap = {0, 300000}; nanosleep(&nap, NULL); }
/* Every private mapping of no file: the variables that start as zero, the heaps, the buffers, the stacks. The kernel
 * refuses a look at a range that is not mapped from end to end, so each mapping gets its own. On the unit all of them
 * may be executed as well ("rwxp"): the player asks for an executable stack. */
static size_t pin_all(size_t *fresh)
{
    char line[256];
    size_t kept = 0;
    FILE *maps = fopen("/proc/self/maps", "re");
    if (!maps) return 0;
    const int pagemap = open(XZ_CODE_PAGES_MAP, O_RDONLY | O_CLOEXEC), pageflags = open(XZ_CODE_PAGES_FLAGS, O_RDONLY | O_CLOEXEC);
    while (fgets(line, sizeof line, maps)) {
        char *next;
        uintptr_t start = strtoul(line, &next, 16), stop = *next == '-' ? strtoul(next + 1, &next, 16) : 0;
        if (stop > start && !strncmp(next, " rw", 3) && next[4] == 'p' && !strchr(line, '/')) {
            if (xz_code_pages_locked(pagemap, pageflags, (const void *)start, stop - start)) kept += stop - start;
            else {
                size_t now = xz_code_pages_pin((const void *)start, stop - start);
                kept += now;
                *fresh += now;
            }
            pause_a_little();
        }
    }
    fclose(maps);
    if (pagemap >= 0) close(pagemap);
    if (pageflags >= 0) close(pageflags);
    return kept;
}
static void *pin(void *unused)
{
    size_t told = 0;
    int first = 1;
    prctl(PR_SET_NAME, "xz-pin", 0, 0, 0);
#if defined(__arm__) && defined(__linux__)
    struct xz_lowzone_prompt prompt;
    xz_lowzone_prompt_begin(&prompt); /* for good: it sleeps between any two calls that hold the memory-map lock */
#endif
    for (;;) {
        struct timespec from, till, rest = {20, 0}; /* a track just loaded brings new buffers */
        syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &from); /* glibc 2.13 has the function in librt only */
        size_t fresh = 0, kept = pin_all(&fresh);
        syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &till); /* glibc 2.13 has the function in librt only */
        if (first || kept > told + (16u << 20)) {
            char line[120];
            snprintf(line, sizeof line, "MEMORY kept in place for the audio thread: %u KiB, took %u ms, %u KiB of it new", (unsigned)(kept / 1024u),
                     (unsigned)((till.tv_sec - from.tv_sec) * 1000 + (till.tv_nsec - from.tv_nsec) / 1000000), (unsigned)(fresh / 1024u));
            xz_log(line);
            told = kept;
            first = 0;
        }
        nanosleep(&rest, NULL);
    }
    return unused;
}
void xz_code_pages_service(void)
{
    static int done;
    struct sum sum = {0, 0, 0, 0};
    char line[200];
    int stay;
    if (done) return;
    done = 1;
    stay = xz_code_pages_stay(XZ_CODE_PAGES_MOVES);
    dl_iterate_phdr(object, &sum);
    snprintf(line, sizeof line, "CODE PAGES ready: %u KiB, %ld page faults taken here, not by the audio thread; locked %u KiB (error %d), moving pages %s",
             (unsigned)(sum.bytes / 1024u), sum.faults, (unsigned)(sum.locked / 1024u), sum.failed, stay ? "still on" : "off");
    xz_log(line);
    pthread_t thread;
    if (!XZ_WORKER_CREATE(&thread, pin, NULL)) pthread_detach(thread);
}
#endif
