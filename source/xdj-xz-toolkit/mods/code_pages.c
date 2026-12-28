/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "code_pages.h"
#include "runtime.h"
#include <link.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>

/* Linux maps a page of a program when it is first used, in a page fault, and a fault waits while another thread maps or
 * unmaps memory. Seen on a unit on 2026-12-28 as playback began: stock's audio thread (FIFO 99) had waited 5.5 ms in
 * do_page_fault at the first instruction of dsp::SimpleCrossFade::calculateStretchData, twice what its buffer holds.
 *
 * The threads of a process share the page table. So one normal-priority thread reads a byte of every code page of the
 * player and of the mods once, early: about a thousand short faults that nobody hears. Both files lie in RAM. */
#define PAGE 4096u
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
#ifndef XZ_CODE_PAGES_NO_RUNTIME
struct sum { long faults; size_t bytes; };
static int object(struct dl_phdr_info *info, size_t size, void *context)
{
    struct sum *sum = context;
    (void)size;
    /* The player itself has no name here. Other libraries lie in the unit's flash: reading them could wait for it. */
    if (info->dlpi_name && info->dlpi_name[0] && !strstr(info->dlpi_name, "/libxz-")) return 0;
    for (unsigned i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *part = &info->dlpi_phdr[i];
        if (part->p_type != PT_LOAD || (part->p_flags & (PF_R | PF_X)) != (PF_R | PF_X)) continue;
        sum->faults += xz_code_pages_ready((const void *)(info->dlpi_addr + part->p_vaddr), part->p_filesz);
        sum->bytes += part->p_filesz;
    }
    return 0;
}
void xz_code_pages_service(void)
{
    static int done;
    struct sum sum = {0, 0};
    char line[112];
    if (done) return;
    done = 1;
    dl_iterate_phdr(object, &sum);
    snprintf(line, sizeof line, "CODE PAGES ready: %u KiB, %ld page faults taken here, not by the audio thread", (unsigned)(sum.bytes / 1024u), sum.faults);
    xz_log(line);
}
#endif
