/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "page_batches.h"
#include "runtime.h"
#include "xz_thread.h"
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* The kernel hands free pages to a core one at a time, not 31.
 *
 * Each core keeps a small stock of free pages. When it is empty the kernel (Linux 3.0, rmqueue_bulk) fetches the next
 * 31 in one go, with interrupts off and the lock of the whole memory zone held. In a long mix the free memory is in
 * crumbs, and for some kinds of pages each of the 31 can mean that a block of 1024 pages is looked through and changes
 * its owner. Another core that wants a page then waits for the lock, with its interrupts off as well.
 *
 * Seen on a unit on 2026-12-29 with a probe on every core's interrupts: MASTER REC's writer fetched the small records
 * of its blocks on core 0 for 2.0 and 5.8 ms, and core 3 stood still beside it. Core 3 takes the interrupt that gives
 * the sound of DECK 1/2 its next 2.9 ms. When that comes too late the DMA channel stops for good (sound_watch.c starts
 * it again, after some 9 ms of silence). Both stops of a mix of 40 minutes fell on such a moment.
 *
 * The kernel has a setting for it: a core's stock may be 1/32768 of the zone (some 6 pages), and a quarter of that is
 * fetched at once: one. With six at a time (1/8192) a mix of 40 minutes still had 25 such moments of 1.5 to 3.2 ms, one
 * page being good for up to 0.19 ms and two or three cores queueing for the lock, and one stop.
 *
 * One thing to mind: a core that is giving pages back at that very moment reads the size twice, and a change between
 * the two would make it count wrong and search an empty list for ever. So for the 20 us of the change a thread of the
 * highest priority holds each other core outside the kernel. When that does not work out nothing is changed. An
 * interrupt can still give a page back between the kernel's two writes, of the stock's limit and then of the size: the
 * limit may never be below the size before, so it goes there in steps (186 and 31, some 100 and 25, 25 and 6, 6 and 1).
 * It lasts until the power goes off. Off: the file /dev/shm/xz-page-batches.off. */
#ifndef XZ_PAGE_BATCHES_FILE
#define XZ_PAGE_BATCHES_FILE "/proc/sys/vm/percpu_pagelist_fraction"
#endif
#ifndef XZ_PAGE_BATCHES_ZONES
#define XZ_PAGE_BATCHES_ZONES "/proc/zoneinfo"
#endif
#ifndef XZ_PAGE_BATCHES_OFF
#define XZ_PAGE_BATCHES_OFF "/dev/shm/xz-page-batches.off"
#endif
static const char *const steps[] = {"2048\n", "8192\n", "32768\n"};
#define STEPS (int)(sizeof steps / sizeof steps[0])
#define CORES 4
#define TRIES 40
#define PATIENCE_US 1000u     /* for all cores to be held; stock's sound thread has core 3 for a part of each 1.45 ms */
#define LONGEST_HOLD 4000000u /* turns, some 8 ms and more: only when the thread that ends the hold has been lost */

static uint32_t now_us(void)
{
    struct timespec t = {0, 0};
    (void)syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000000u + (uint32_t)t.tv_nsec / 1000u);
}
#ifndef XZ_PAGE_BATCHES_OWN_CORE
static int own_core(int core)
{
    cpu_set_t one;
    struct sched_param first = {.sched_priority = 99};
    CPU_ZERO(&one);
    CPU_SET(core, &one);
    return !sched_setaffinity(0, sizeof one, &one) && !sched_setscheduler(0, SCHED_FIFO, &first);
}
#define XZ_PAGE_BATCHES_OWN_CORE own_core
#endif
#ifndef XZ_PAGE_BATCHES_WRITE
#define XZ_PAGE_BATCHES_WRITE pwrite
#endif
static int change(int file)
{
    for (int step = 0; step < STEPS; step++)
        if (XZ_PAGE_BATCHES_WRITE(file, steps[step], strlen(steps[step]), 0) != (ssize_t)strlen(steps[step])) return 0;
    return 1;
}
#ifndef XZ_PAGE_BATCHES_CHANGE
#define XZ_PAGE_BATCHES_CHANGE change
#endif

struct attempt { sem_t told, start; unsigned placed, held, left, over; int file, done; };
struct place { struct attempt *a; int core; };

static void *hold(void *argument)
{
    struct place *p = argument;
    struct attempt *a = p->a;
    prctl(PR_SET_NAME, "xz-pagebatch", 0, 0, 0);
    if (XZ_PAGE_BATCHES_OWN_CORE(p->core)) __atomic_add_fetch(&a->placed, 1, __ATOMIC_ACQ_REL);
    sem_post(&a->told);
    while (sem_wait(&a->start)) {}
    if (__atomic_load_n(&a->over, __ATOMIC_ACQUIRE)) return NULL;
    if (p->core) {
        __atomic_add_fetch(&a->held, 1, __ATOMIC_ACQ_REL);
        for (unsigned turn = 0; turn < LONGEST_HOLD && !__atomic_load_n(&a->over, __ATOMIC_ACQUIRE); turn++) {}
        __atomic_add_fetch(&a->left, 1, __ATOMIC_ACQ_REL);
        return NULL;
    }
    uint32_t since = now_us();
    unsigned held;
    while ((held = __atomic_load_n(&a->held, __ATOMIC_ACQUIRE)) < CORES - 1 && now_us() - since < PATIENCE_US) {}
    if (held == CORES - 1 && !__atomic_load_n(&a->left, __ATOMIC_ACQUIRE)) a->done = XZ_PAGE_BATCHES_CHANGE(a->file) ? 1 : -1;
    __atomic_store_n(&a->over, 1, __ATOMIC_RELEASE);
    return NULL;
}
/* 1: changed, 0: the cores could not be held this time, -1: it cannot be done here */
static int try_once(int file)
{
    struct attempt a = {.file = file};
    struct place place[CORES];
    pthread_t thread[CORES];
    int threads = 0;
    if (sem_init(&a.told, 0, 0) || sem_init(&a.start, 0, 0)) return -1;
    for (; threads < CORES; threads++) {
        place[threads] = (struct place){&a, threads};
        if (XZ_THREAD_CREATE(&thread[threads], hold, &place[threads])) break;
    }
    for (int i = 0; i < threads; i++) while (sem_wait(&a.told)) {}
    int ready = __atomic_load_n(&a.placed, __ATOMIC_ACQUIRE) == CORES;
    if (!ready) __atomic_store_n(&a.over, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < threads; i++) sem_post(&a.start);
    for (int i = 0; i < threads; i++) pthread_join(thread[i], NULL);
    sem_destroy(&a.told);
    sem_destroy(&a.start);
    return ready ? a.done : -1;
}
/* The largest number of pages any core fetches at once; 0 when the kernel does not say. */
static int batch(void)
{
    char line[160];
    int most = 0;
    FILE *file = fopen(XZ_PAGE_BATCHES_ZONES, "re");
    if (!file) return 0;
    while (fgets(line, sizeof line, file)) {
        const char *at = strstr(line, " batch:");
        int value = at ? atoi(at + 7) : 0; /* not sscanf: the unit's libc has no C99 one */
        if (value > most) most = value;
    }
    fclose(file);
    return most;
}
int xz_page_batches_set(void)
{
    char text[24] = "", line[128];
    if (!access(XZ_PAGE_BATCHES_OFF, F_OK)) return 0;
    int file = open(XZ_PAGE_BATCHES_FILE, O_RDWR | O_CLOEXEC);
    if (file < 0) return -1;
    /* From the kernel's own value or a step of an earlier build's player; any other value is done or somebody's choice. */
    int known = read(file, text, sizeof text - 1) > 0 && !strcmp(text, "0\n");
    for (int step = 0; step < STEPS - 1; step++) known |= !strcmp(text, steps[step]);
    if (!known || lseek(file, 0, SEEK_SET)) { close(file); return 0; }
    int before = batch(), done = 0, tries = 0;
    while (!done && tries < TRIES) {
        struct timespec pause = {0, 50000000};
        if (tries++) nanosleep(&pause, NULL);
        done = try_once(file);
    }
    close(file);
    if (done > 0) snprintf(line, sizeof line, "KERNEL free pages go to a core %d at a time, not %d (try %d)", batch(), before, tries);
    else snprintf(line, sizeof line, "KERNEL free pages still go to a core %d at a time: %s", before, done ? "refused" : "the cores were busy");
    xz_log(line);
    return done > 0 ? 1 : -1;
}
