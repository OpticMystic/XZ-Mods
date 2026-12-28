/* SPDX-License-Identifier: MIT */
/* code_pages.c on real page faults: once one thread has read the pages, another runs through them without a fault. */
#undef NDEBUG
#define _GNU_SOURCE
#include "../code_pages.c"
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include <sys/stat.h>
static char logged[256];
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
int main(void)
{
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
    assert(!logged[0]);
    puts("PASS code pages: read ahead by one thread and locked, no fault left for the audio thread");
    return 0;
}
