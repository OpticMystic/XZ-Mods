/* SPDX-License-Identifier: MIT */
/* The player's stand-in (fake_player.h). Threads: callers of every hooked function; an audio thread on core 3 that
 * calls the audio group every 2.67 ms and measures how late it runs; sleepers in each kind of wait, which check that
 * a wait still lasts as long as asked; and allocators, so malloc's lock is busy while the attacher works. */
#define _GNU_SOURCE
#include "fake_player.h"
#include "fake_hooks.h"         /* generated: fake_hooks[], FAKE_COUNT, fake_group[] */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

/* Taking their address gives these four a value in the program's symbol table, as in rbp: a lookup through
 * RTLD_DEFAULT then finds the .plt entry, not libc. */
int umount(const char *), umount2(const char *, int);
void *const volatile fake_imports[] = {(void *)umount, (void *)umount2, (void *)sendto, (void *)recvfrom};

typedef uint32_t (*call_t)(void *, void *, void *, void *);
extern uint32_t fake_calls[];                 /* counted by the generated stock bodies */
static volatile int stopping;
static uint32_t calls, wrong, hooked_calls, torn, short_waits, broken_waits, waits, late_max, late_over, periods, allocations;
static uint32_t late_max_at, late_after, armed_at, late_when[24], floats_wrong, torn_by[FAKE_COUNT];

/* What xz_attach and the runtime look for: the engine with two players, the display objects. */
static uint32_t *const engine_cell = (uint32_t *)0x10e9688, *const dfb_cell = (uint32_t *)0x1c8a1d0;
static uint32_t engine[8], players[2];
static unsigned char player_object[2][0x1000];

static uint64_t now_ns(void)
{
    struct timespec t;
    syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void add(uint32_t *n) { __atomic_add_fetch(n, 1, __ATOMIC_RELAXED); }

static uint32_t call_hook(unsigned i, void *buffer)
{
    uint32_t address = fake_hooks[i].address;
    call_t f = address == 0x479090 || address == 0x478d3c || address == 0x3ea45c || address >= 0x4b5000
        ? (call_t)(uintptr_t)*(volatile uint32_t *)(uintptr_t)address : (call_t)(uintptr_t)address;
    return f(buffer, buffer, buffer, buffer);
}

/* One look at a function: right answer, and never stock again once a function of its group was seen hooked. */
static void look(unsigned i, void *buffer, unsigned char seen[16])
{
    uint32_t got = call_hook(i, buffer), group = fake_group[i];
    add(&calls);
    if (fake_hooks[i].address == 0x13ad0c || fake_hooks[i].address == 0xd9fb8) { /* replaced, not wrapped */
        uint32_t replaced = fake_hooks[i].address == 0x13ad0c ? 3 : 1;
        if (got != FAKE_STOCK + i && got != replaced) add(&wrong);
        return;
    }
    if (fake_hooks[i].address >= 0x4b5000) {
        /* An import never leads back into the player's own .plt: the replacement would call itself for ever. */
        uint32_t target = *(volatile uint32_t *)(uintptr_t)fake_hooks[i].address;
        if (target != FAKE_IMPORT_STUB && target < 0x3eed000) add(&wrong);
        return;
    }
    if ((got & ~FAKE_HOOKED) != FAKE_STOCK + i) add(&wrong);
    if (got & FAKE_HOOKED) { add(&hooked_calls); seen[group] = 1; }
    else if (seen[group]) { add(&torn); add(&torn_by[i]); }
}

static void *caller(void *argument)
{
    unsigned i = (unsigned)(uintptr_t)argument * 17u % FAKE_COUNT;
    static __thread uint32_t buffer[4096] __attribute__((aligned(16)));
    unsigned char seen[16] = {0};
    double kept = 1.5;
    while (!stopping) {
        look(i, buffer + 1024, seen);
        kept = kept * 1.0000001 + 0.25;
        if (!(kept > 1.0)) add(&floats_wrong);
        if (kept > 1e6) kept = 1.5;
        i = (i + 1) % FAKE_COUNT;
        if (!i) sched_yield();
    }
    return NULL;
}

static void *audio(void *unused)
{
    static uint32_t buffer[4096] __attribute__((aligned(16)));
    unsigned char seen[16] = {0};
    struct sched_param rr = {.sched_priority = 99};  /* as JuceALSA: the attacher finds the audio core by it */
    cpu_set_t core;
    (void)unused;
    CPU_ZERO(&core); CPU_SET(3, &core);
    sched_setaffinity(0, sizeof core, &core);
    sched_setscheduler(0, SCHED_FIFO, &rr);
    uint64_t next = now_ns();
    while (!stopping) {
        next += 2666667u;
        struct timespec t = {(time_t)(next / 1000000000u), (long)(next % 1000000000u)};
        syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, 1 /* absolute */, &t, NULL);
        for (unsigned i = 0; i < FAKE_COUNT; i++) if (fake_group[i] == FAKE_AUDIO) look(i, buffer + 1024, seen);
        uint64_t end = now_ns();
        uint32_t late = (uint32_t)((end - next) / 1000u);
        add(&periods);
        if (late > late_max) { late_max = late; late_max_at = periods; }
        if (!armed_at && seen[FAKE_AUDIO]) armed_at = periods;
        if (late > 2666u) {
            if (late_over < 24) late_when[late_over] = (uint32_t)(end / 1000000u);
            add(&late_over);
            if (armed_at) add(&late_after);
        }
        if (end > next + 50000000u) next = end;
    }
    return NULL;
}

static void waited(uint64_t begin, uint32_t ms, int rc, int expected)
{
    add(&waits);
    if (rc != expected) add(&broken_waits);
    else if (now_ns() - begin + 1000000u < (uint64_t)ms * 1000000u) add(&short_waits);
}

static void *sleeper(void *kind)
{
    while (!stopping) {
        uint64_t begin = now_ns();
        struct timespec t = {0, 300 * 1000000};
        struct timeval v = {0, 300 * 1000};
        struct pollfd none = {-1, 0, 0};
        switch ((int)(uintptr_t)kind) {
        case 0: waited(begin, 300, nanosleep(&t, NULL), 0); break;
        case 1: waited(begin, 300, poll(&none, 1, 300), 0); break;
        case 2: waited(begin, 300, select(0, NULL, NULL, NULL, &v), 0); break;
        default: waited(begin, 300, usleep(300000), 0); break;
        }
    }
    return NULL;
}

static void *allocator(void *unused)
{
    unsigned seed = 1;
    (void)unused;
    while (!stopping) {
        void *p[16];
        for (int i = 0; i < 16; i++) p[i] = malloc((seed = seed * 1103515245u + 12345u) % 6000u + 16u);
        for (int i = 0; i < 16; i++) free(p[i]);
        add(&allocations);
        usleep(200);
    }
    return NULL;
}

/* Holds the lock of the memory map for a good part of the time, as a player that loads a track does. */
static void *mapper(void *unused)
{
    const size_t size = 1u << 20;
    (void)unused;
    while (!stopping) {
        unsigned char *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p != MAP_FAILED) {
            for (size_t i = 0; i < size; i += 4096) p[i] = 1;
            munmap(p, size);
        }
        usleep(3000);
    }
    return NULL;
}

static void write_stats(void)
{
    char text[700];
    FILE *file = fopen(FAKE_STATS ".next", "w");
    if (!file) return;
    snprintf(text, sizeof text, "calls=%u wrong=%u hooked=%u torn=%u waits=%u short_waits=%u broken_waits=%u periods=%u late_max_us=%u "
             "late_max_at=%u late_over=%u late_after=%u armed_at=%u allocations=%u floats_wrong=%u\n", calls, wrong, hooked_calls, torn, waits, short_waits, broken_waits,
             periods, late_max, late_max_at, late_over, late_after, armed_at, allocations, floats_wrong);
    fputs(text, file);
    for (unsigned i = 0; i < FAKE_COUNT; i++) if (torn_by[i]) fprintf(file, "half armed: %08x %u times\n", (unsigned)fake_hooks[i].address, torn_by[i]);
    if (late_over) {
        fputs("late at t=", file);
        for (unsigned i = 0; i < 24 && i < late_over; i++) fprintf(file, "%u ", late_when[i]);
        fputs("\n", file);
    }
    fclose(file);
    rename(FAKE_STATS ".next", FAKE_STATS);
    if (!access("/tmp/fake-player.reset", F_OK)) { unlink("/tmp/fake-player.reset"); late_max = late_over = late_after = armed_at = periods = 0; }
}

static void fell(int number, siginfo_t *info, void *context)
{
    const unsigned long *r = (const unsigned long *)&((ucontext_t *)context)->uc_mcontext;
    char text[200];
    int n = snprintf(text, sizeof text, "PLAYER FELL signal=%d address=%08lx pc=%08lx lr=%08lx sp=%08lx r0=%08lx r1=%08lx\n", number,
                     (unsigned long)(uintptr_t)info->si_addr, r[18], r[17], r[16], r[3], r[4]);
    if (write(1, text, (size_t)n) < 0) {}
    int maps = open("/proc/self/maps", O_RDONLY);
    char block[512];
    ssize_t got;
    while ((got = read(maps, block, sizeof block)) > 0) if (write(1, block, (size_t)got) < 0) break;
    _exit(100);
}

int main(void)
{
    pthread_t thread;
    struct sigaction on_fall = {.sa_sigaction = fell, .sa_flags = SA_SIGINFO};
    sigaction(SIGSEGV, &on_fall, NULL); sigaction(SIGILL, &on_fall, NULL); sigaction(SIGBUS, &on_fall, NULL); sigaction(SIGABRT, &on_fall, NULL);
    static uint32_t surface[64], dfb[64];
    if (!dlopen(NULL, RTLD_NOW)) return 1;   /* rbp is linked with libdl too */
    engine[3] = (uint32_t)(uintptr_t)players; engine[4] = (uint32_t)(uintptr_t)(players + 2);
    for (int i = 0; i < 2; i++) players[i] = (uint32_t)(uintptr_t)player_object[i];
    *engine_cell = (uint32_t)(uintptr_t)engine;
    dfb_cell[0] = (uint32_t)(uintptr_t)dfb; dfb_cell[1] = (uint32_t)(uintptr_t)surface;
    pthread_create(&thread, NULL, audio, NULL);
    for (uintptr_t i = 0; i < 4; i++) pthread_create(&thread, NULL, caller, (void *)i);
    for (uintptr_t i = 0; i < 4; i++) pthread_create(&thread, NULL, sleeper, (void *)i);
    pthread_create(&thread, NULL, allocator, NULL);
    pthread_create(&thread, NULL, allocator, NULL);
    pthread_create(&thread, NULL, mapper, NULL);
    while (access(FAKE_STOP, F_OK)) {
        unsigned char play = !access(FAKE_PLAY, F_OK);
        player_object[0][0xe76] = player_object[0][0xe77] = play;
        write_stats();
        usleep(50000);
    }
    stopping = 1;
    usleep(500000);
    write_stats();
    return 0;
}
