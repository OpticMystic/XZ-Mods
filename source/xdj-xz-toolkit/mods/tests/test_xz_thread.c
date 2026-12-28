/* SPDX-License-Identifier: MIT */
/* xz_thread.c: a MODS worker runs on cores 0 and 2 with a 2 MiB stack. Built by verify_xz_thread.py. */
#undef NDEBUG
#define _GNU_SOURCE
#include "../xz_thread.c"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static size_t stack_seen;
static int cores_seen, other_cores;
static void *entry(void *argument)
{
    pthread_attr_t now;
    cpu_set_t cores;
    assert(!pthread_getattr_np(pthread_self(), &now) && !pthread_attr_getstacksize(&now, &stack_seen));
    pthread_attr_destroy(&now);
    assert(!pthread_getaffinity_np(pthread_self(), sizeof cores, &cores));
    cores_seen = CPU_ISSET(0, &cores) + 2 * CPU_ISSET(2, &cores);
    other_cores = CPU_COUNT(&cores) - CPU_ISSET(0, &cores) - CPU_ISSET(2, &cores);
    char deep[1024 * 1024]; /* far more than any MODS function keeps */
    memset(deep, 7, sizeof deep);
    return (void *)(long)deep[sizeof deep - 1] + (argument == &stack_seen);
}
int main(void)
{
    pthread_t thread;
    void *back = NULL;
    cpu_set_t mine;
    assert(!sched_getaffinity(0, sizeof mine, &mine));
    if (!CPU_ISSET(0, &mine) || !CPU_ISSET(2, &mine)) { puts("SKIP this host has no cores 0 and 2"); return 0; }
    assert(!xz_worker_create(&thread, entry, &stack_seen) && !pthread_join(thread, &back) && back == (void *)8);
    assert(stack_seen == XZ_WORKER_STACK && XZ_WORKER_STACK == (size_t)2 << 20);
    assert(cores_seen == 3 && !other_cores);
    /* A plain MODS thread: the same stack, its creator's cores. */
    cpu_set_t one;
    CPU_ZERO(&one); CPU_SET(2, &one);
    assert(!pthread_setaffinity_np(pthread_self(), sizeof one, &one));
    stack_seen = 0;
    assert(!xz_thread_create(&thread, entry, &stack_seen) && !pthread_join(thread, &back) && back == (void *)8);
    assert(stack_seen == XZ_WORKER_STACK && cores_seen == 2 && !other_cores);
    puts("PASS a MODS worker has a 2 MiB stack and cores 0 and 2, a plain MODS thread a 2 MiB stack and its creator's cores");
    return 0;
}
