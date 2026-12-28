/* SPDX-License-Identifier: MIT */
/* code_pages.c on real page faults: once one thread has read the pages, another runs through them without a fault. */
#undef NDEBUG
#define _GNU_SOURCE
#define XZ_CODE_PAGES_TASKS "tasks" /* a new kernel tells no stack pointer in the real one, the unit's 3.0 does */
#include "../code_pages.c"
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include <sys/stat.h>
static char logged[256]; /* written by two threads, one after the other */
void xz_log(const char *line) { snprintf(logged, sizeof logged, "%s", line); }
static const unsigned char *map;
static size_t bytes;
static void *audio(void *out)
{
    long before = faults();
    volatile unsigned sum = 0;
    for (size_t i = 0; i < bytes; i += 512) sum += map[i];
    *(long *)out = faults() - before;
    return NULL;
}
static long run(void) { pthread_t t; long taken; pthread_create(&t, NULL, audio, &taken); pthread_join(t, NULL); return taken; }
/* KiB of this mapping that the kernel holds locked (smaps). */
static long locked_kib(const void *start, size_t length)
{
    FILE *f = fopen("/proc/self/smaps", "r");
    char line[512];
    unsigned long a, z;
    long kib, sum = 0;
    int in = 0;
    assert(f);
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%lx-%lx ", &a, &z) == 2) in = a >= (uintptr_t)start && z <= (uintptr_t)start + length;
        else if (in && sscanf(line, "Locked: %ld", &kib) == 1) sum += kib;
    }
    fclose(f);
    return sum;
}
static long locked_in_all(void)
{
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    long kib = -1;
    assert(f);
    while (fgets(line, sizeof line, f)) if (sscanf(line, "VmLck: %ld", &kib) == 1) break;
    fclose(f);
    return kib;
}
static uintptr_t asleep; /* its stack pointer */
static void *waits(void *unused) /* as stock's audio thread between two blocks: named, asleep near the top of its stack */
{
    char used[40000];
    memset(used, 1, sizeof used);
    __asm__ volatile("" : : "r"(used) : "memory");
    __atomic_store_n(&asleep, (uintptr_t)__builtin_frame_address(0), __ATOMIC_RELEASE);
    for (;;) pause();
    return unused;
}
static char zeroes[8u << 20]; /* as the player's variables */
int main(void)
{
    memset(zeroes, 1, sizeof zeroes);
    for (unsigned i = 0; i < 1000; i++) memset(malloc(4000), 1, 4000);
    char name[] = "/tmp/xz-code-pages-XXXXXX", block[4096];
    int fd = mkstemp(name);
    bytes = 3000 * sizeof block;
    assert(fd >= 0 && !ftruncate(fd, (off_t)bytes));
    unlink(name);
    memset(block, 1, sizeof block);
    for (size_t i = 0; i < bytes; i += sizeof block) assert(pwrite(fd, block, sizeof block, (off_t)i) == (ssize_t)sizeof block);
    map = mmap(NULL, bytes, PROT_READ, MAP_PRIVATE, fd, 0);
    assert(map != MAP_FAILED);
    madvise((void *)map, bytes, MADV_RANDOM);
    long taken = xz_code_pages_ready(map + 100, bytes - 200); /* starts and ends inside a page */
    assert(taken > 0 && taken <= 3008);
    assert(run() <= 2);                                        /* the thread's own stack */
    assert(xz_code_pages_ready(map, bytes) == 0 && xz_code_pages_ready(map, 0) == 0);
    /* Dropped by the kernel, the pages fault again; locked, they cannot be dropped and never do. */
    assert(!madvise((void *)map, bytes, MADV_DONTNEED) && run() > 100);
    assert(!xz_code_pages_lock(map + 100, bytes - 200) && !xz_code_pages_lock(map, 0));
    assert(locked_kib(map, bytes) == (long)(bytes / 1024));
    assert(madvise((void *)map, bytes, MADV_DONTNEED) == -1 && errno == EINVAL && run() <= 2);
    assert(!munmap((void *)map, bytes) && xz_code_pages_lock(map, bytes) == ENOMEM);
    /* What is locked: the player (no name), the mods, the C and sound libraries; nothing else. */
    assert(xz_code_pages_library("") && xz_code_pages_library(NULL) && xz_code_pages_library("/dev/shm/libxz-mods.so"));
    assert(xz_code_pages_library("/lib/libc.so.6") && xz_code_pages_library("/lib/libpthread-2.13.so") && xz_code_pages_library("/lib/ld-linux.so.3"));
    assert(xz_code_pages_library("/lib/libm.so.6") && xz_code_pages_library("/usr/lib/libstdc++.so.6") && xz_code_pages_library("/usr/lib/libasound.so.2"));
    assert(!xz_code_pages_library("/usr/lib/libmpg123.so.0") && !xz_code_pages_library("/usr/lib/libdirectfb-1.4.so.0"));
    /* The switch for moving pages is written, and a kernel without it is no error of ours. */
    char switched[] = "/tmp/xz-code-moves-XXXXXX", text[16] = "";
    fd = mkstemp(switched);
    assert(fd >= 0 && write(fd, "500\n", 4) == 4 && !xz_code_pages_stay(switched));
    assert(pread(fd, text, sizeof text - 1, 0) == 5 && !strcmp(text, "1000\n") && !unlink(switched) && xz_code_pages_stay(switched) == -1);
    /* Memory of no file: what is used is kept, holes nobody used stay empty, and a second pass takes what came since. */
    enum { MANY = 5000 };
    unsigned char *own = mmap(NULL, MANY * sizeof block, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), seen[MANY];
    assert(own != MAP_FAILED);
    madvise(own, MANY * sizeof block, MADV_NOHUGEPAGE);
    for (unsigned i = 0; i < 1500; i++) own[i * sizeof block] = 1;         /* over the end of one look */
    own[1510 * sizeof block] = 1;                                           /* a small hole: filled */
    for (unsigned i = 3000; i < 3003; i++) own[i * sizeof block] = 1;
    own[3080 * sizeof block] = own[3300 * sizeof block] = 1;                /* a large one between them, in one look */
    assert(xz_code_pages_pin(own + 5, MANY * sizeof block - 10) >= 1503 * sizeof block);
    assert(!mincore(own, MANY * sizeof block, seen));
    unsigned used = 0;
    for (unsigned i = 0; i < MANY; i++) used += seen[i] & 1;
    assert(used == 1500 + 11 + 3 + 2 && locked_kib(own, MANY * sizeof block) == 4l * used);
    own[4000 * sizeof block] = 1;
    assert(xz_code_pages_pin(own, MANY * sizeof block) == (used + 1) * sizeof block && locked_kib(own, MANY * sizeof block) == 4l * (used + 1));
    assert(!munmap(own + 2000 * sizeof block, 500 * sizeof block) && xz_code_pages_pin(own, MANY * sizeof block) > 0); /* part of it is gone */
    munmap(own, MANY * sizeof block);
    /* A stack that ends right after the thread's place, with nothing mapped above it. */
    enum { STACK = 256 * 1024 };
    unsigned char *room = mmap(NULL, STACK + 1048576, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    pthread_attr_t place;
    pthread_t sleeper;
    assert(room != MAP_FAILED && !munmap(room + STACK, 1048576) && !pthread_attr_init(&place) && !pthread_attr_setstack(&place, room, STACK));
    assert(!pthread_create(&sleeper, &place, waits, NULL));
    while (!__atomic_load_n(&asleep, __ATOMIC_ACQUIRE)) usleep(1000);
    assert(!mkdir("tasks", 0700) && !mkdir("tasks/41", 0700) && !mkdir("tasks/42", 0700));
    for (int task = 41; task <= 42; task++) {
        char at[32];
        snprintf(at, sizeof at, "tasks/%d/stat", task);
        FILE *stat = fopen(at, "w");
        assert(stat);
        fprintf(stat, "%d (%s) S", task, task == 42 ? "JuceALSA" : "Other (1) x");
        for (unsigned field = 4; field < 29; field++) fprintf(stat, " %u", field);
        fprintf(stat, " %lu 0 0\n", task == 42 ? (unsigned long)asleep : (unsigned long)(uintptr_t)own);
        fclose(stat);
    }
    const long before = locked_in_all();
    /* The service finds the program, locks it and says so, once. */
    xz_code_pages_service();
    unsigned kib = 0;
    long n = -1;
    int error = -1;
    const char *part = strstr(logged, "locked ");
    assert(sscanf(logged, "CODE PAGES ready: %u KiB, %ld page faults", &kib, &n) == 2 && kib > 0 && n >= 0);
    kib = 0;
    assert(part && sscanf(part, "locked %u KiB (error %d)", &kib, &error) == 2 && kib > 1000 && !error && locked_in_all() >= (long)kib);
    logged[0] = 0;
    xz_code_pages_service();
    assert(strncmp(logged, "CODE PAGES", 10));
    for (unsigned i = 0; i < 200 && !strstr(logged, "MEMORY kept"); i++) usleep(10000);
    unsigned variables_kib = 0, heap_kib = 0, stack_kib = 0;
    assert(sscanf(logged, "MEMORY kept in place for the audio thread: variables %u KiB, heap %u KiB, its stack %u KiB", &variables_kib, &heap_kib, &stack_kib) == 3);
    assert(stack_kib >= 40 && stack_kib <= 128 && locked_kib(room, STACK) >= 40);
    assert(variables_kib >= 8192 && heap_kib >= 1024 && locked_in_all() - before >= (long)(kib + variables_kib + heap_kib) - 64); /* a page at each end may count twice */
    puts("PASS code pages: read ahead by one thread and locked, no fault left for the audio thread");
    return 0;
}
