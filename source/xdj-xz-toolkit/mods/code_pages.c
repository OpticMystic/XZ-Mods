/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "code_pages.h"
#include "runtime.h"
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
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
 * 2.6.35 did. Moving also took pages that belong to no file, such as the mods' own variables. */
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
}
#endif
