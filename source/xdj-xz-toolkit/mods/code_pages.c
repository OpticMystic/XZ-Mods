/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "code_pages.h"
#include "runtime.h"
#include "xz_thread.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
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
 * It still moves some when free memory is low, also pages that belong to no file: the player's heap and variables. So
 * what is in use of those is locked too, again each minute for what came since (xz_code_pages_pin). The unit has no swap,
 * such pages never leave the memory anyway, so this costs none. A page that is locked is not moved (Linux 3.0). */
#define PAGE 4096u
#define LOCK_AT_ONCE (64u * PAGE) /* a fault of another thread waits for one such piece at most */
#ifndef XZ_CODE_PAGES_MOVES
#define XZ_CODE_PAGES_MOVES "/proc/sys/vm/extfrag_threshold"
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
                if (!mlock((const void *)begin, last + PAGE - begin)) kept += last + PAGE - begin;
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
/* The variables that start as zero, of the player and of the mods; what lies in their files is locked above. */
static int variables(struct dl_phdr_info *info, size_t size, void *context)
{
    size_t *kept = context;
    (void)size;
    if (info->dlpi_name && info->dlpi_name[0] && !strstr(info->dlpi_name, "/libxz-")) return 0;
    for (unsigned i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *part = &info->dlpi_phdr[i];
        if (part->p_type != PT_LOAD || part->p_memsz <= part->p_filesz) continue;
        *kept += xz_code_pages_pin((const void *)(info->dlpi_addr + part->p_vaddr + part->p_filesz), part->p_memsz - part->p_filesz);
    }
    return 0;
}
/* Pins what lies in [from, end) of every mapping, or only of the one with this name. The kernel refuses a look at a range
 * that is not mapped from end to end, so each mapping gets its own. */
static size_t pin_mapped(uintptr_t from, uintptr_t end, const char *name)
{
    char line[256];
    size_t kept = 0;
    FILE *maps = fopen("/proc/self/maps", "re");
    if (!maps) return 0;
    while (fgets(line, sizeof line, maps)) {
        char *next;
        uintptr_t start = strtoul(line, &next, 16), stop = *next == '-' ? strtoul(next + 1, NULL, 16) : 0;
        if (start < from) start = from;
        if (stop > end) stop = end;
        if (stop > start && (!name || strstr(line, name))) kept += xz_code_pages_pin((const void *)start, stop - start);
    }
    fclose(maps);
    return kept;
}
#ifndef XZ_CODE_PAGES_TASKS
#define XZ_CODE_PAGES_TASKS "/proc/self/task"
#endif
/* The stack of stock's audio thread, where it is while the thread waits for the next 64 frames, and around it. */
static size_t pin_audio_stack(void)
{
    size_t kept = 0;
    DIR *tasks = opendir(XZ_CODE_PAGES_TASKS);
    if (!tasks) return 0;
    for (struct dirent *e; (e = readdir(tasks));) {
        char path[64], text[512], *at;
        FILE *f;
        snprintf(path, sizeof path, XZ_CODE_PAGES_TASKS "/%.10s/stat", e->d_name);
        if (e->d_name[0] == '.' || !(f = fopen(path, "re"))) continue;
        size_t n = fread(text, 1, sizeof text - 1, f);
        fclose(f);
        text[n] = 0;
        if (!strstr(text, "(JuceALSA)") || !(at = strrchr(text, ')'))) continue;
        for (unsigned field = 2; at && field < 29; field++) at = strchr(at + 1, ' '); /* 29: the stack pointer */
        unsigned long sp = at ? strtoul(at, NULL, 10) : 0;
        /* The thread waits close to the top of its stack: 64 KiB above it is often past the end. */
        if (sp > 65536u) kept += pin_mapped(sp - 65536u, sp + 65536u, NULL);
    }
    closedir(tasks);
    return kept;
}
static void *pin(void *unused)
{
    size_t told = 0;
    prctl(PR_SET_NAME, "xz-pin", 0, 0, 0);
    for (;;) {
        size_t kept = 0;
        dl_iterate_phdr(variables, &kept);
        size_t own = kept, heap = pin_mapped(0, UINTPTR_MAX, "[heap]"), stack = pin_audio_stack();
        kept += heap + stack;
        if (kept > told + (4u << 20)) {
            char line[160];
            snprintf(line, sizeof line, "MEMORY kept in place for the audio thread: variables %u KiB, heap %u KiB, its stack %u KiB",
                     (unsigned)(own / 1024u), (unsigned)(heap / 1024u), (unsigned)(stack / 1024u));
            xz_log(line);
            told = kept;
        }
        struct timespec minute = {told ? 60 : 5, 0};
        nanosleep(&minute, NULL);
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
