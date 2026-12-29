/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* page_batches.c on ordinary files: the setting may only change while every other core is held. */
#undef NDEBUG
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <sys/types.h>
static int place(int core);
static int set(int file);
static ssize_t put(int file, const void *text, size_t size, off_t at);
#define XZ_PAGE_BATCHES_FILE "fraction"
#define XZ_PAGE_BATCHES_ZONES "zones"
#define XZ_PAGE_BATCHES_OFF "off"
#define XZ_PAGE_BATCHES_OWN_CORE place
#define XZ_PAGE_BATCHES_CHANGE set
#define XZ_PAGE_BATCHES_WRITE put
#include "../page_batches.c"
static unsigned lines, sets, places, refuse_core = 99, late_core = 99, late_times, refuse_set;
static struct attempt *seen;
static char last[256];
void xz_log(const char *text) { lines++; snprintf(last, sizeof last, "%s", text); }
static void file(const char *name, const char *text) { FILE *f = fopen(name, "w"); assert(f && fputs(text, f) >= 0 && !fclose(f)); }
static int place(int core) { __atomic_add_fetch(&places, 1, __ATOMIC_ACQ_REL); return (unsigned)core != refuse_core; }
/* The kernel's own arithmetic for a zone of 200000 pages, with an interrupt between its two writes. */
static unsigned limit, size, fail_write = 99;
static ssize_t put(int file, const void *text, size_t bytes, off_t at)
{
    unsigned fraction = (unsigned)strtoul(text, NULL, 10);
    assert(!at && fraction >= 8);
    if (!fail_write--) return -1;
    limit = 200000 / fraction;
    assert(limit >= size);
    size = limit / 4 > 96 ? 96 : limit / 4 ? limit / 4 : 1;
    assert(!ftruncate(file, 0));
    return pwrite(file, text, bytes, at);
}
static int set(int fd)
{
    sets++;
    assert(seen && __atomic_load_n(&seen->held, __ATOMIC_ACQUIRE) == 3 && !__atomic_load_n(&seen->left, __ATOMIC_ACQUIRE) &&
           !__atomic_load_n(&seen->over, __ATOMIC_ACQUIRE));
    if (refuse_set) return 0;
    file("zones", "Node 0, zone Normal\n              batch: 1\n              batch: 1\n");
    return change(fd);
}
/* The threads are made here, so that a core can be late, as when stock's sound thread has it. */
int xz_thread_create(pthread_t *thread, void *(*entry)(void *), void *argument);
struct call { void *(*entry)(void *); void *argument; };
static void *run(void *argument)
{
    struct call c = *(struct call *)argument;
    free(argument);
    return c.entry(c.argument);
}
static unsigned thread_limit = 1000;
int xz_thread_create(pthread_t *thread, void *(*entry)(void *), void *argument)
{
    struct place *p = argument;
    seen = p->a;
    if (!thread_limit) return 11;
    thread_limit--;
    if ((unsigned)p->core == late_core && late_times) { late_times--; __atomic_sub_fetch(&p->a->held, 1, __ATOMIC_ACQ_REL); }
    struct call *c = malloc(sizeof *c);
    *c = (struct call){entry, argument};
    return pthread_create(thread, NULL, run, c);
}
static void fresh(void)
{
    file("fraction", "0\n");
    file("zones", "Node 0, zone DMA\n              batch: 3\nNode 0, zone Normal\n  pagesets\n    cpu: 0\n              count: 9\n              high:  186\n              batch: 31\n");
    lines = sets = places = 0; last[0] = 0; limit = 186; size = 31;
}
static int value(void) { FILE *f = fopen("fraction", "r"); int v = -1; assert(f && fscanf(f, "%d", &v) == 1); fclose(f); return v; }
int main(void)
{
    assert(xz_page_batches_set() == -1 && !lines && !places);             /* a kernel without the setting */
    fresh(); file("off", "");
    assert(!xz_page_batches_set() && !places && value() == 0); assert(!unlink("off"));
    /* On a machine that is busy itself a holder can be late: more tries are part of the design. */
    assert(xz_page_batches_set() == 1 && sets == 1 && value() == 32768 && lines == 1 && strstr(last, "1 at a time, not 31"));
    assert(!xz_page_batches_set() && sets == 1 && lines == 1);            /* the next player finds it done */
    fresh(); file("fraction", "20\n");
    assert(!xz_page_batches_set() && !places && value() == 20 && !lines); /* somebody else's choice */
    fresh(); file("fraction", "8192\n"); limit = 200000 / 8192; size = 6; /* a player of an earlier build, not a new power-on */
    assert(xz_page_batches_set() == 1 && sets == 1 && value() == 32768 && size == 1);
    fresh(); file("fraction", "2048\n"); limit = 97; size = 24;           /* one that was refused on the way */
    assert(xz_page_batches_set() == 1 && sets == 1 && value() == 32768 && size == 1);
    fresh(); refuse_core = 2;                                             /* no real-time priority: never without the hold */
    assert(xz_page_batches_set() == -1 && !sets && value() == 0 && places == CORES && strstr(last, "31 at a time: refused"));
    refuse_core = 99;
    fresh(); thread_limit = 3;
    assert(xz_page_batches_set() == -1 && !sets && value() == 0 && places == 3); thread_limit = 1000;
    fresh(); late_core = 3; late_times = 3;                               /* a core that cannot be had three times */
    assert(xz_page_batches_set() == 1 && sets == 1 && value() == 32768 && !late_times && places >= 4 * CORES);
    fresh(); late_times = 1000;
    assert(xz_page_batches_set() == -1 && !sets && value() == 0 && lines == 1 && places == TRIES * CORES && strstr(last, "busy"));
    late_times = 0;
    fresh(); refuse_set = 1;
    assert(xz_page_batches_set() == -1 && sets == 1 && value() == 0 && strstr(last, "refused"));
    refuse_set = 0;
    for (unsigned at = 0; at < 3; at++) { fresh(); fail_write = at; assert(xz_page_batches_set() == -1 && strstr(last, "refused")); fail_write = 99; }
    puts("PASS the kernel's setting changes once, and only while every other core is held");
    return 0;
}
