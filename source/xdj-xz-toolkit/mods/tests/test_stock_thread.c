/* SPDX-License-Identifier: MIT */
/* stock_thread.c: a thread the player is refused gets a smaller stack and nothing else changes. Built by verify_stock_thread.py. */
#undef NDEBUG
#define _GNU_SOURCE
#include "../stock_thread.c"
#include <assert.h>
#include <string.h>
static struct { uint32_t address, word; } flash[16];
static unsigned words;
static int read_flash(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    for (unsigned i = 0; i < words; i++) if (flash[i].address == address && n == 4) { memcpy(out, &flash[i].word, 4); return 0; }
    return -1;
}
/* An address space with no free piece above `room`: a larger stack is refused as glibc refuses it. */
static size_t room, tried[8];
static unsigned tries;
static int refuse_with = EAGAIN, refuse_later, detached_seen;
static size_t least = MIB / 4;
static int make(pthread_t *thread, const pthread_attr_t *asked, void *(*entry)(void *), void *argument)
{
    size_t stack = DEFAULT_STACK;
    int detached = PTHREAD_CREATE_JOINABLE;
    if (asked) assert(!pthread_attr_getstacksize(asked, &stack) && !pthread_attr_getdetachstate(asked, &detached));
    assert(tries < 8);
    tried[tries++] = stack;
    detached_seen = detached;
    if (stack > room) return tries > 1 && refuse_later ? refuse_later : refuse_with;
    return pthread_create(thread, asked, entry, argument);
}
static void *entry(void *argument)
{
    char deep[96 * 1024]; /* more than the player's largest frame: fits the smallest stack */
    memset(deep, 1, sizeof deep);
    __atomic_add_fetch((int *)argument, deep[sizeof deep - 1], __ATOMIC_SEQ_CST);
    return argument;
}
static int ran;
static struct xz_stock_thread_result create(size_t space, const pthread_attr_t *asked, int *error, int join)
{
    struct xz_stock_thread_result r;
    pthread_t thread;
    void *back = NULL;
    room = space; tries = 0;
    int before = __atomic_load_n(&ran, __ATOMIC_SEQ_CST);
    *error = xz_stock_thread_create(make, &thread, asked, entry, &ran, least, &r);
    if (!*error && join) {
        assert(!pthread_join(thread, &back) && back == &ran && __atomic_load_n(&ran, __ATOMIC_SEQ_CST) == before + 1);
    }
    return r;
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    int error;
    struct xz_stock_thread_result r = create(64 * MIB, NULL, &error, 1); /* room: the player's own call, once */
    assert(!error && !r.first_error && !r.stack && tries == 1 && tried[0] == DEFAULT_STACK);
    r = create(3 * MIB, NULL, &error, 1); /* no 8 MiB piece: the largest that fits */
    assert(!error && r.first_error == EAGAIN && r.stack == 2 * MIB && tries == 2 && tried[1] == 2 * MIB);
    r = create(300 * 1024, NULL, &error, 1);
    assert(!error && r.stack == MIB / 4 && tries == 5 && tried[1] == 2 * MIB && tried[2] == MIB && tried[3] == MIB / 2 && tried[4] == MIB / 4);
    r = create(100 * 1024, NULL, &error, 0); /* nothing fits: the player gets its own error */
    assert(error == EAGAIN && r.first_error == EAGAIN && r.last_error == EAGAIN && !r.stack && tries == 5);
    /* Only a thread of juce may get less than 1 MiB: others of the player were seen to use 804 KiB. */
    assert(xz126_stock_thread_least(0x35acdcu) == MIB / 4 && xz126_stock_thread_least(0x35ace0u) == MIB && xz126_stock_thread_least(0) == MIB);
    least = MIB;
    r = create(600 * 1024, NULL, &error, 0);
    assert(error == EAGAIN && !r.stack && tries == 3 && tried[2] == MIB);
    r = create(MIB, NULL, &error, 1);
    assert(!error && r.stack == MIB);
    least = MIB / 4;
    refuse_later = EINVAL; /* a smaller stack refused for another reason: no further attempt */
    r = create(100 * 1024, NULL, &error, 0);
    assert(error == EAGAIN && r.last_error == EINVAL && !r.stack && tries == 2);
    refuse_later = 0;
    refuse_with = ENOMEM;
    r = create(MIB, NULL, &error, 1);
    assert(!error && r.first_error == ENOMEM && r.stack == MIB);
    refuse_with = EPERM; /* any other refusal is not a matter of room */
    r = create(MIB, NULL, &error, 0);
    assert(error == EPERM && tries == 1 && !r.stack);
    refuse_with = EAGAIN;
    pthread_attr_t asked; /* the caller's attributes: kept, but for the stack; never a larger one */
    size_t size = 0;
    assert(!pthread_attr_init(&asked) && !pthread_attr_setstacksize(&asked, MIB) && !pthread_attr_setdetachstate(&asked, PTHREAD_CREATE_DETACHED));
    int before = __atomic_load_n(&ran, __ATOMIC_SEQ_CST);
    r = create(600 * 1024, &asked, &error, 0);
    assert(!error && r.stack == MIB / 2 && tries == 2 && tried[0] == MIB && detached_seen == PTHREAD_CREATE_DETACHED);
    while (__atomic_load_n(&ran, __ATOMIC_SEQ_CST) == before) sched_yield();
    assert(!pthread_attr_getstacksize(&asked, &size) && size == MIB); /* the caller's own is not touched */
    assert(!pthread_attr_setstacksize(&asked, MIB / 4));
    r = create(100 * 1024, &asked, &error, 0);
    assert(error == EAGAIN && tries == 1);
    pthread_attr_destroy(&asked);
    FILE *f = fopen(argv[1], "r");
    assert(f);
    while (words < 16 && fscanf(f, "%x %x", &flash[words].address, &flash[words].word) == 2) words++;
    fclose(f);
    assert(words == 15 && !xz126_stock_thread_check(read_flash, NULL) && !xz126_stock_reader_check(read_flash, NULL));
    unsigned creation = 0, reader = 0; /* each word belongs to one of the two checks */
    for (unsigned i = 0; i < words; i++) {
        flash[i].word ^= 1;
        int a = xz126_stock_thread_check(read_flash, NULL), b = xz126_stock_reader_check(read_flash, NULL);
        assert(a + b == -1);
        creation += a == -1; reader += b == -1;
        flash[i].word ^= 1;
    }
    assert(creation == 8 && reader == 7);
    /* The file reader goes below DECK 3/4 (59) and their transport (60); juce's other levels stay: 5, 6, 8, 9. */
    assert(xz126_stock_thread_rank(81) == 58);
    for (int rank = 0; rank < 100; rank++) assert(rank == 81 || xz126_stock_thread_rank(rank) == rank);
    puts("PASS stock threads: a refused one is created with the largest smaller stack that fits, with the caller's attributes; no other firmware");
    return 0;
}
