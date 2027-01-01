/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "slab_orders.h"
#include "page_batches.h"
#include "runtime.h"
#include "xz_thread.h"
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The kernel's caches of small objects ask for one page at a time.
 *
 * For a file name, an open file or a USB packet group the kernel (SLUB, Linux 3.0) takes an object from a cache, and
 * the cache fetches its memory in blocks of up to 8 pages in one piece, to spare itself calls. Some minutes into a mix
 * the file cache has filled the memory and no such piece is free. Whoever asked then makes one: it copies pages
 * elsewhere until 8 in a row are free (__alloc_pages_direct_compact), at its own priority. code_pages.c told the
 * kernel that this is never worth it, but it still does it when pieces exist and it wants to keep them in reserve.
 *
 * Seen on a unit on 2026-12-29, four minutes into a four-deck mix, with samples of the kernel's call chain:
 *   the thread that looks after DECK 3/4's route (RR 57) opened a file, and copied pages on core 2 for 357 ms;
 *   in other mixes for 624 ms, until the kernel guard took every real-time thread of the core its priority;
 *   stock's audio thread waited 335 ms meanwhile, for a page of its own that was on its way: DECK 1/2 were silent;
 *   the USB transport of DECK 3/4 does it too (65 ms of kernel time in one call), and its queue lasts 16 ms.
 *
 * A single page is always at hand or freed at once, and nothing is ever moved for it. So every cache gets the smallest
 * block that holds one object. That costs a call more often, and a part of a page here and there.
 *
 * The kernel sets two fields one after the other for this; a block fetched between them would be taken for a wrong
 * size. That is some 20 instructions, once a cache and power-on, at the highest priority so that nothing comes between.
 * Off, for caches not yet changed: the file /dev/shm/xz-slab-orders.off. */
#ifndef XZ_SLAB_ORDERS_SYS
#define XZ_SLAB_ORDERS_SYS "/sys/kernel/slab"
#endif
#ifndef XZ_SLAB_ORDERS_OFF
#define XZ_SLAB_ORDERS_OFF "/dev/shm/xz-slab-orders.off"
#endif
#define PAGE 4096ul
#define ORDERS 4u /* the kernel's own limit is 3 */
#define LOOK_EVERY 60 /* s: a driver that comes later brings its caches */

static int get(const char *cache, const char *name, unsigned long *value)
{
    char path[320], text[24], *end;
    if (snprintf(path, sizeof path, XZ_SLAB_ORDERS_SYS "/%s/%s", cache, name) >= (int)sizeof path) return -1;
    int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return -1;
    ssize_t n = read(file, text, sizeof text - 1);
    close(file);
    if (n <= 0) return -1;
    text[n] = 0;
    *value = strtoul(text, &end, 10);
    return end == text || (*end && *end != '\n') ? -1 : 0;
}
static int put(const char *cache, unsigned order)
{
    char path[320], text[2] = {(char)('0' + order), 0};
    if (snprintf(path, sizeof path, XZ_SLAB_ORDERS_SYS "/%s/order", cache) >= (int)sizeof path) return -1;
    int file = open(path, O_WRONLY | O_CLOEXEC);
    if (file < 0) return -1;
    struct sched_param urgent = {.sched_priority = 98}, usual = {0};
    int raised = !sched_setscheduler(0, SCHED_FIFO, &urgent);
    ssize_t n = write(file, text, 1);
    if (raised) (void)sched_setscheduler(0, SCHED_OTHER, &usual);
    close(file);
    return n == 1 ? 0 : -1;
}
int xz_slab_orders_look(void)
{
    static int refused;
    int changed = 0, kept = 0;
    if (!access(XZ_SLAB_ORDERS_OFF, F_OK)) return 0;
    DIR *all = opendir(XZ_SLAB_ORDERS_SYS);
    if (!all) return 0;
    for (struct dirent *entry; (entry = readdir(all));) {
        unsigned long size, order, reserved = 0;
        char path[320];
        struct stat about;
        if (entry->d_name[0] == '.' ||
            snprintf(path, sizeof path, XZ_SLAB_ORDERS_SYS "/%s", entry->d_name) >= (int)sizeof path ||
            lstat(path, &about) || !S_ISDIR(about.st_mode)) continue; /* a link is another name of the same cache */
        if (get(entry->d_name, "slab_size", &size) || get(entry->d_name, "order", &order) || !size || order >= ORDERS) continue;
        (void)get(entry->d_name, "reserved", &reserved);
        unsigned fits = 0;
        while (fits < order && (reserved >= PAGE << fits || (PAGE << fits) - reserved < size)) fits++;
        if (fits == order) continue;
        if (put(entry->d_name, fits)) kept++;
        else changed++;
    }
    closedir(all);
    if (changed || (kept && !refused)) {
        char line[128];
        int n = snprintf(line, sizeof line, "KERNEL %d caches of small objects now take single pages", changed);
        if (kept) snprintf(line + n, sizeof line - (size_t)n, "; %d refused", kept);
        xz_log(line);
    }
    refused = kept;
    return changed;
}
#ifndef XZ_SLAB_ORDERS_NO_RUNTIME
static void *watch(void *unused)
{
    prctl(PR_SET_NAME, "xz-slaborders", 0, 0, 0);
    (void)xz_page_batches_set(); /* first: it wants a quiet moment, and nothing plays yet */
    for (;;) {
        struct timespec pause = {LOOK_EVERY, 0};
        (void)xz_slab_orders_look();
        nanosleep(&pause, NULL);
    }
    return unused;
}
void xz_slab_orders_service(void)
{
    static int done;
    pthread_t thread;
    if (done) return;
    done = 1;
    if (XZ_THREAD_CREATE(&thread, watch, NULL)) { xz_log("KERNEL caches keep their large blocks: no thread"); return; }
    pthread_detach(thread);
}
#endif
