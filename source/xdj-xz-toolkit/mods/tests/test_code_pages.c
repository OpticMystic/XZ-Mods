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
static char logged[128];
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
    /* The service finds the program and says so, once. */
    xz_code_pages_service();
    unsigned kib = 0;
    long n = -1;
    assert(sscanf(logged, "CODE PAGES ready: %u KiB, %ld page faults", &kib, &n) == 2 && kib > 0 && n >= 0);
    logged[0] = 0;
    xz_code_pages_service();
    assert(!logged[0]);
    puts("PASS code pages: read ahead by one thread, no fault left for the audio thread");
    return 0;
}
