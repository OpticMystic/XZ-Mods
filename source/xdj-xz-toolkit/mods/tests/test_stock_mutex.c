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
/* A mutex of juce::WaitableEvent's maker with its condition variable, as the recorder and the audio thread use them. */
static pthread_mutex_t event;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static unsigned given, taken;
static void *writer(void *unused)
{
    for (unsigned mine = 0; mine < 20000; mine++) {
        assert(!pthread_mutex_lock(&event));
        while (taken == given) assert(!pthread_cond_wait(&changed, &event));
        taken++;
        assert(!pthread_mutex_unlock(&event));
    }
    return unused;
}
static void events(void)
{
    pthread_t threads[2];
    assert(!xz_stock_mutex_init(&event, NULL, 0x357b48u) && event.__data.__kind == LENDS);
    for (unsigned i = 0; i < 2; i++) assert(!pthread_create(&threads[i], NULL, writer, NULL));
    for (unsigned i = 0; i < 40000; i++) {
        assert(!pthread_mutex_lock(&event));
        given++;
        assert(!(i & 1 ? pthread_cond_signal(&changed) : pthread_cond_broadcast(&changed)) && !pthread_mutex_unlock(&event));
    }
    for (unsigned i = 0; i < 2; i++) assert(!pthread_join(threads[i], NULL));
    assert(given == 40000 && taken == given && !pthread_mutex_destroy(&event));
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
    assert(kind(0x357b3cu, &recursive) == PTHREAD_MUTEX_RECURSIVE_NP && kind(0, NULL) == 0); /* all others: as asked */
    events();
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
