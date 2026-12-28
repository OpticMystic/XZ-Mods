/* SPDX-License-Identifier: MIT */
/* stock_mutex.c: exactly the listed mutexes lend priority, and each keeps its type. Built by verify_stock_mutex.py. */
#undef NDEBUG
#define _GNU_SOURCE
#include "../stock_mutex.c"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#define LENDS 32 /* PTHREAD_MUTEX_PRIO_INHERIT_NP in the kind, see xz_mutex.h */
static struct { uint32_t address, word; } flash[16];
static unsigned words;
static int read_flash(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    for (unsigned i = 0; i < words; i++) if (flash[i].address == address && n == 4) { memcpy(out, &flash[i].word, 4); return 0; }
    return -1;
}
static int kind(uint32_t from, const pthread_mutexattr_t *asked)
{
    pthread_mutex_t m;
    memset(&m, 0xff, sizeof m);
    assert(!xz_stock_mutex_init(&m, asked, from));
    int kind = m.__data.__kind;
    assert(!pthread_mutex_lock(&m));
    if ((kind & 3) == PTHREAD_MUTEX_RECURSIVE_NP) assert(!pthread_mutex_lock(&m) && !pthread_mutex_unlock(&m));
    else assert(pthread_mutex_trylock(&m) == EBUSY);
    assert(!pthread_mutex_unlock(&m) && !pthread_mutex_trylock(&m) && !pthread_mutex_unlock(&m) && !pthread_mutex_destroy(&m));
    return kind;
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    pthread_mutexattr_t recursive;
    pthread_mutexattr_init(&recursive);
    pthread_mutexattr_settype(&recursive, PTHREAD_MUTEX_RECURSIVE);
    for (unsigned i = 0; i < MAKERS; i++) {
        assert(kind(makers[i].call + 4, NULL) == LENDS && kind(makers[i].call + 4, &recursive) == (LENDS | PTHREAD_MUTEX_RECURSIVE_NP));
        assert(kind(makers[i].call, NULL) == 0);
    }
    assert(kind(0x357b3cu, &recursive) == PTHREAD_MUTEX_RECURSIVE_NP && kind(0, NULL) == 0); /* WaitableEvent and all others: as asked */
    int protocol = -1;
    assert(!pthread_mutexattr_getprotocol(&recursive, &protocol) && protocol == PTHREAD_PRIO_NONE); /* the caller's own is not touched */
    FILE *f = fopen(argv[1], "r");
    assert(f);
    while (words < 16 && fscanf(f, "%x %x", &flash[words].address, &flash[words].word) == 2) words++;
    fclose(f);
    assert(words == MAKERS + 3 && !xz126_stock_mutex_check(read_flash, NULL));
    for (unsigned i = 0; i < words; i++) {
        flash[i].word ^= 1;
        assert(xz126_stock_mutex_check(read_flash, NULL) == -1);
        flash[i].word ^= 1;
    }
    puts("PASS stock mutexes: the audio engine's and juce::CriticalSection lend priority and keep their type; no other one, no other firmware");
    return 0;
}
