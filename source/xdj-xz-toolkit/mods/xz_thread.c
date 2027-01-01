/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "xz_thread.h"
#include <sched.h>

#define XZ_WORKER_STACK ((size_t)2u << 20)

int xz_worker_create(pthread_t *thread, void *(*entry)(void *), void *argument)
{
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        /* Cores 0 and 2. Core 1 carries the display threads and the stock interface thread at real-time
         * priority for about 97% of the time: a normal-priority worker there runs in rare gaps and can sit
         * preempted for 100-250 ms while it holds a lock the audio path needs. Core 3 is stock audio only. */
        cpu_set_t cores;
        CPU_ZERO(&cores);
        CPU_SET(0, &cores); CPU_SET(2, &cores);
        int error = pthread_attr_setaffinity_np(&attributes, sizeof(cores), &cores);
        /* 2 MiB of stack, not the default 8 MiB: the player runs out of address space before RAM, and then cannot
         * start the thread a track load needs (stock_thread.c). No MODS function keeps more than 66 KiB on the stack. */
        if (!error) error = pthread_attr_setstacksize(&attributes, XZ_WORKER_STACK);
        if (!error) error = pthread_create(thread, &attributes, entry, argument);
        pthread_attr_destroy(&attributes);
        if (!error) return 0;
    }
    return pthread_create(thread, NULL, entry, argument);
}

int xz_thread_create(pthread_t *thread, void *(*entry)(void *), void *argument)
{
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        int error = pthread_attr_setstacksize(&attributes, XZ_WORKER_STACK);
        if (!error) error = pthread_create(thread, &attributes, entry, argument);
        pthread_attr_destroy(&attributes);
        if (!error) return 0;
    }
    return pthread_create(thread, NULL, entry, argument);
}
