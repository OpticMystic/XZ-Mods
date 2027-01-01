/* SPDX-License-Identifier: MIT */
/* stock_mutex.c: exactly the listed mutexes lend priority, and each keeps its type. Built by verify_stock_mutex.py. */
#undef NDEBUG
#define _GNU_SOURCE
#include "../stock_mutex.c"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#define LENDS 32 /* PTHREAD_MUTEX_PRIO_INHERIT_NP in the kind, see xz_mutex.h */
static struct { uint32_t address, word; } flash[40];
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
/* juce::WaitableEvent as the player has it (0x357b10 to 0x357e94), on the functions its imports lead to now. */
struct event { pthread_cond_t changed; pthread_mutex_t mutex; char triggered, manual; };
static void event_make(struct event *e, int manual)
{
    memset(e, 0xa5, sizeof *e); /* operator new clears nothing */
    e->manual = (char)manual; e->triggered = 0;
    assert(!pthread_cond_init(&e->changed, NULL) && !xz_stock_mutex_init(&e->mutex, NULL, 0x357b48u) && e->mutex.__data.__kind == LENDS);
}
static void event_signal(struct event *e)
{
    pthread_mutex_lock(&e->mutex);
    e->triggered = 1;
    xz_stock_event_signal(&e->changed);
    pthread_mutex_unlock(&e->mutex);
}
static int event_wait(struct event *e, int ms)
{
    struct timespec end;
    pthread_mutex_lock(&e->mutex);
    if (!e->triggered && ms >= 0) {
        clock_gettime(CLOCK_REALTIME, &end);
        end.tv_sec += ms / 1000; end.tv_nsec += ms % 1000 * 1000000L;
        if (end.tv_nsec >= 1000000000L) { end.tv_sec++; end.tv_nsec -= 1000000000L; }
        do if (xz_stock_event_wait(&e->changed, &e->mutex, &end) == ETIMEDOUT) { pthread_mutex_unlock(&e->mutex); return 0; } while (!e->triggered);
    } else while (!e->triggered) assert(!xz_stock_event_wait(&e->changed, &e->mutex, NULL));
    if (!e->manual) e->triggered = 0;
    pthread_mutex_unlock(&e->mutex);
    return 1;
}
static void event_drop(struct event *e) { assert(!pthread_cond_destroy(&e->changed) && !pthread_mutex_destroy(&e->mutex)); }

/* The mutex of dis_dsp_pre lends, keeps its type and answers as before; one that is in use, or of another kind, is left alone. */
static void lent(void)
{
    pthread_mutex_t m = PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP, used = PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP, other = PTHREAD_MUTEX_INITIALIZER;
    assert(!xz_stock_mutex_lend(&m) && m.__data.__kind == (LENDS | PTHREAD_MUTEX_ERRORCHECK_NP));
    assert(!pthread_mutex_lock(&m) && pthread_mutex_lock(&m) == EDEADLK && !pthread_mutex_unlock(&m) && pthread_mutex_unlock(&m) == EPERM); /* what dis_dsp_pre asks of it */
    assert(xz_stock_mutex_lend(&m) == -1 && xz_stock_mutex_lend(&other) == -1 && !other.__data.__kind);
    assert(!pthread_mutex_lock(&used) && xz_stock_mutex_lend(&used) == -1 && used.__data.__kind == PTHREAD_MUTEX_ERRORCHECK_NP && !pthread_mutex_unlock(&used));
}
static struct event there, back;
static unsigned turns;
static void *echo(void *unused)
{
    for (unsigned i = 0; i < 50000; i++) { assert(event_wait(&there, i & 1 ? -1 : 20000)); turns++; event_signal(&back); }
    return unused;
}
static void *sleeper(void *e) { assert(event_wait(e, -1)); return NULL; }
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }
static void events(void)
{
    pthread_t threads[8];
    /* 50000 turns each way: one lost signal would stop them. */
    event_make(&there, 0); event_make(&back, 0);
    assert(!pthread_create(&threads[0], NULL, echo, NULL));
    for (unsigned i = 0; i < 50000; i++) { event_signal(&there); assert(event_wait(&back, 20000) && turns == i + 1); }
    assert(!pthread_join(threads[0], NULL));
    /* No signal: it returns when the time is up, not before and not much later. A signal before the wait is kept. */
    long begin = now_ms();
    assert(!event_wait(&there, 60) && now_ms() - begin >= 59 && now_ms() - begin < 2000);
    event_signal(&there);
    assert(event_wait(&there, 0) && !event_wait(&there, 0));
    event_drop(&there); event_drop(&back);
    /* One signal wakes all who wait for an event that is reset by hand. */
    event_make(&there, 1);
    for (unsigned i = 0; i < 8; i++) assert(!pthread_create(&threads[i], NULL, sleeper, &there));
    while (__atomic_load_n(waiters_of(&there.changed), __ATOMIC_SEQ_CST) < 8) usleep(1000);
    event_signal(&there);
    for (unsigned i = 0; i < 8; i++) assert(!pthread_join(threads[i], NULL));
    assert(!*waiters_of(&there.changed));
    event_drop(&there);
    /* All other words of the condition variable, glibc's own lock among them, look taken for good: nobody minds. */
    event_make(&there, 0);
    for (unsigned *word = (unsigned *)(void *)&there.changed, i = 0; i < 12; i++) if (i != 1 && i != 10) word[i] = ~0u;
    event_signal(&there);
    assert(event_wait(&there, 0) && !event_wait(&there, 1));
    for (unsigned *word = (unsigned *)(void *)&there.changed, i = 0; i < 12; i++) if (i != 1 && i != 10) assert(word[i] == ~0u);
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
    lent();
    events();
    int protocol = -1;
    assert(!pthread_mutexattr_getprotocol(&recursive, &protocol) && protocol == PTHREAD_PRIO_NONE); /* the caller's own is not touched */
    FILE *f = fopen(argv[1], "r");
    assert(f);
    while (words < 40 && fscanf(f, "%x %x", &flash[words].address, &flash[words].word) == 2) words++;
    fclose(f);
    assert(words == MAKERS + 20 && !xz126_stock_mutex_check(read_flash, NULL));
    for (unsigned i = 0; i < words; i++) {
        flash[i].word ^= 1;
        assert(xz126_stock_mutex_check(read_flash, NULL) == -1);
        flash[i].word ^= 1;
    }
    puts("PASS stock events: 50000 turns each way, times kept, all waiters woken, no lock of glibc\nPASS stock mutexes: the audio engine's and juce::CriticalSection lend priority and keep their type; no other one, no other firmware");
    return 0;
}
