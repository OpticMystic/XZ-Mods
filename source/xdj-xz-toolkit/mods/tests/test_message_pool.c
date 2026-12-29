/* SPDX-License-Identifier: MIT */
/* message_pool.c: stock's audio thread never enters the heap, whose lock another thread may hold, with what it takes and
   what it gives back; every other thread does, unchanged. Built by verify_message_pool.py. */
#undef NDEBUG
#include "../message_pool.c"
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
static pthread_mutex_t heap_lock = PTHREAD_MUTEX_INITIALIZER;
static __thread int is_audio;
static int heap_news, heap_deletes, heap_others, waited, audio_entered;
/* The heap as the player has it: one lock for every thread. */
static void enter(void)
{
    if (is_audio) __atomic_add_fetch(&audio_entered, 1, __ATOMIC_RELAXED);
    if (pthread_mutex_trylock(&heap_lock)) {
        if (is_audio) __atomic_store_n(&waited, 1, __ATOMIC_RELAXED);
        pthread_mutex_lock(&heap_lock);
    }
}
#define LEAVE pthread_mutex_unlock(&heap_lock)
static void *new_(size_t n) { enter(); heap_news++; void *p = malloc(n); LEAVE; return p; }
static void *array_(size_t n) { enter(); heap_others++; void *p = malloc(n); LEAVE; return p; }
static void *malloc_(size_t n) { enter(); heap_others++; void *p = malloc(n); LEAVE; return p; }
static void *calloc_(size_t n, size_t m) { enter(); heap_others++; void *p = m && n > (size_t)-1 / m ? NULL : calloc(n, m); LEAVE; return p; }
static void *realloc_(void *q, size_t n) { enter(); heap_others++; void *p = realloc(q, n); LEAVE; return p; }
static void delete_(void *p) { enter(); heap_deletes++; free(p); LEAVE; }
static const struct xz_message_heap player = {new_, array_, malloc_, calloc_, realloc_, delete_, malloc_usable_size};
#define MESSAGE 0x07dd3cu  /* return addresses: WavWriter::copyBuffer, poolCommonMessage, emitMessage */
#define NODE 0x0270b4u
#define SECOND 0x0271f8u
#define OTHER 0x123456u
static int pooled(const void *p) { return kind_of(p) >= 0; }

static void who(void)
{
    static const uint32_t in[] = {MESSAGE, NODE, SECOND, 0x07dd98u, 0x07dde4u, 0x0479f0u, 0x047f7cu, 0x07cfbcu, 0x03ca2cu},
                          out[] = {OTHER, 0x02709cu, 0x0270ccu, 0x02725cu, 0x0478f4u, 0x047ff0u, 0x07cfa4u, 0x07cfc0u, 0x07de2cu, 0x03ca28u, 0x03ca30u};
    xz_message_pool_begin(&player);
    heap_news = heap_deletes = 0;
    for (unsigned i = 0; i < sizeof in / sizeof *in; i++) {
        void *p = xz_message_pool_new(40, in[i]);
        assert(pooled(p) && !((uintptr_t)p & 7u));
        memset(p, 0xa5, XZ_MESSAGE_SLOT);
        xz_message_pool_free(p);
    }
    assert(!heap_news && !heap_deletes);
    for (unsigned i = 0; i < sizeof out / sizeof *out; i++) {
        void *p = xz_message_pool_new(40, out[i]);
        assert(!pooled(p));
        xz_message_pool_free(p);
    }
    void *large = xz_message_pool_new(XZ_MESSAGE_SLOT + 1u, NODE);
    assert(!pooled(large));
    xz_message_pool_free(large);
    xz_message_pool_free(NULL);
    assert(heap_news == 12 && heap_deletes == 12);
    assert(!xz_message_pool_late());
    puts("PASS only the queue's messages and nodes use the pool on other threads; every other size and caller the heap");
}
#define ALL (XZ_MESSAGE_SLOTS + 512u + 32u)
static void empty(void)
{
    static void *p[ALL + 3];
    xz_message_pool_begin(&player);
    heap_news = heap_deletes = 0;
    for (unsigned i = 0; i < ALL + 3; i++) { p[i] = xz_message_pool_new(12, NODE); memset(p[i], (int)i, 12); }
    assert(heap_news == 3 && xz_message_pool_misses() == 3 && pool.missed_size == 12);
    for (unsigned i = 0; i < ALL + 3; i++) {
        assert(pooled(p[i]) == (i < ALL));
        for (unsigned k = 0; k < 12; k++) assert(((unsigned char *)p[i])[k] == (unsigned char)i); /* no slot given twice */
        xz_message_pool_free(p[i]);
    }
    assert(heap_deletes == 3);
    for (unsigned i = 0; i < ALL; i++) assert(pooled(p[i] = xz_message_pool_new(12, NODE)));
    assert(!pooled(p[ALL] = xz_message_pool_new(12, NODE)));
    for (unsigned i = 0; i <= ALL; i++) xz_message_pool_free(p[i]);
    puts("PASS an empty pool falls back to the heap, and every slot comes back");
}
/* All the player can ask for, on the audio thread. */
static void *everything(void *from_the_heap)
{
    void **theirs = from_the_heap;
    static const size_t sizes[] = {0, 1, 48, 49, 256, 257, 2048};
    is_audio = 1;
    xz_message_pool_thread();
    for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        size_t n = sizes[i];
        void *p[4] = {xz_message_pool_new(n, OTHER), xz_message_pool_new_array(n), xz_message_pool_malloc(n), xz_message_pool_calloc(1, n)};
        for (unsigned k = 0; k < 4; k++) assert(pooled(p[k]) && kind[kind_of(p[k])].size >= n && !((uintptr_t)p[k] & 7u));
        for (size_t k = 0; k < n; k++) assert(!((char *)p[3])[k]);
        for (unsigned k = 0; k < 4; k++) memset(p[k], 0x5a, n);
        for (unsigned k = 0; k < 4; k++) xz_message_pool_free(p[k]);
        assert(!n || (p[0] = xz_message_pool_calloc(n, 1), pooled(p[0]) && !((char *)p[0])[n - 1]));
        if (n) xz_message_pool_free(p[0]);
    }
    /* realloc: from nothing, in place, to a larger slot with what was in it, to nothing; and a piece of the heap */
    char *p = xz_message_pool_realloc(NULL, 40);
    assert(pooled(p));
    memcpy(p, "0123456789012345678901234567890123456789", 40);
    assert(xz_message_pool_realloc(p, 48) == p && xz_message_pool_realloc(p, 3) == p);
    char *q = xz_message_pool_realloc(p, 700);
    assert(q != p && pooled(q) && !memcmp(q, "0123456789012345678901234567890123456789", 40));
    assert(!xz_message_pool_realloc(q, 0));
    memset(theirs[0], 7, 100);
    q = xz_message_pool_realloc(theirs[0], 600);
    assert(pooled(q) && q[0] == 7 && q[99] == 7);
    theirs[0] = q;                                   /* another thread gives it back */
    xz_message_pool_free(theirs[1]);
    xz_message_pool_free(NULL);
    assert(!audio_entered && !xz_message_pool_misses());
    /* Too large for any slot: the heap, and it is counted. */
    theirs[1] = xz_message_pool_malloc(XZ_MESSAGE_LARGEST + 1u);
    theirs[2] = xz_message_pool_realloc(xz_message_pool_malloc(2000), 5000);
    theirs[3] = xz_message_pool_calloc(3000, 1);
    void *(*volatile more)(size_t, size_t) = xz_message_pool_calloc;
    void *none = more((size_t)-1 / 2 + 1u, 2); /* the product wraps to 0: never a slot */
    assert(!none && theirs[1] && theirs[2] && !pooled(theirs[1]) && !pooled(theirs[2]) && !pooled(theirs[3]));
    assert(xz_message_pool_misses() == 2 && pool.missed_size == 5000);
    is_audio = 0;
    return NULL;
}
static void audio_thread(void)
{
    pthread_t t;
    void *theirs[4] = {malloc(100), malloc(100)};
    xz_message_pool_begin(&player);
    audio_entered = 0;
    pthread_create(&t, NULL, everything, theirs);
    pthread_join(t, NULL);
    pool.audio = 0;                                  /* this thread may have the identity the ended one had */
    int before = heap_deletes;
    assert(xz_message_pool_late() == 2 && heap_deletes == before + 2 && !xz_message_pool_late());
    /* On another thread a piece of the pool grows into the heap, all else is the player's own. */
    void *p = xz_message_pool_realloc(theirs[0], 3000);
    assert(!pooled(p) && ((char *)p)[99] == 7);
    before = heap_others;
    void *a = xz_message_pool_new_array(8), *b = xz_message_pool_malloc(8), *c = xz_message_pool_realloc(xz_message_pool_calloc(1, 8), 9);
    assert(heap_others == before + 4 && !pooled(a) && !pooled(b) && !pooled(c));
    xz_message_pool_free(a); xz_message_pool_free(b); xz_message_pool_free(c); xz_message_pool_free(p);
    for (unsigned i = 1; i < 4; i++) xz_message_pool_free(theirs[i]);
    unsigned free_slots = 0;
    for (unsigned k = 0; k < KINDS; k++) for (unsigned i = pool.head[k] & 0xffffu; i; i = pool.next[kind[k].slots_before + i - 1u]) free_slots++;
    assert(free_slots == ALL);
    puts("PASS all the audio thread takes and gives back stays out of the heap; what it gave back of the heap follows later");
}
/* The queue of the audio thread, while other threads work the heap and one more pair of threads uses the pool too. */
static int stop;
static uint32_t *swap[16]; /* pieces that go from thread to thread */
static void *others(void *unused)
{
    unsigned seed = 77;
    (void)unused;
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
        uint32_t *p = xz_message_pool_malloc(200);
        p[0] = 5; p[49] = 6;
        p = __atomic_exchange_n(&swap[(seed = seed * 1103515245u + 12345u) >> 16 & 15u], p, __ATOMIC_ACQ_REL);
        if (p) { assert(p[0] == 5 && p[49] == 6); xz_message_pool_free(p); }
        (void)xz_message_pool_late();
    }
    return NULL;
}
/* Threads that use the queue; the first of them is the audio thread and does all the player can do. */
static void *audio(void *which)
{
    uint32_t *held[16] = {0};
    unsigned seed = (unsigned)(uintptr_t)which, first = (uintptr_t)which == 1;
    if (first) { is_audio = 1; xz_message_pool_thread(); }
    for (unsigned i = 0; i < 200000; i++) {
        unsigned k = (seed = seed * 1103515245u + 12345u) >> 16 & 15u;
        if (held[k]) {
            assert(held[k][0] == (uint32_t)(uintptr_t)which && held[k][1] == k && held[k][9] == ~k);
            xz_message_pool_free(held[k]);
            held[k] = NULL;
        } else {
            held[k] = first && i & 4 ? xz_message_pool_malloc(40u + (i & 1023u)) : xz_message_pool_new(40, i & 1 ? MESSAGE : SECOND);
            held[k][0] = (uint32_t)(uintptr_t)which; held[k][1] = k; held[k][9] = ~k;
        }
        if (first) {
            uint32_t *p = NULL;
            if (i & 1) { p = xz_message_pool_realloc(xz_message_pool_new_array(60), 200); p[0] = 5; p[49] = 6; }
            p = __atomic_exchange_n(&swap[seed >> 20 & 15u], p, __ATOMIC_ACQ_REL);
            if (p) { assert(p[0] == 5 && p[49] == 6); xz_message_pool_free(p); }
        }
    }
    for (unsigned k = 0; k < 16; k++) if (held[k]) xz_message_pool_free(held[k]);
    return NULL;
}
static void threads(void)
{
    pthread_t a[3], o[3];
    xz_message_pool_begin(&player);
    audio_entered = 0;
    for (unsigned i = 0; i < 3; i++) pthread_create(&o[i], NULL, others, NULL);
    for (uintptr_t i = 0; i < 3; i++) pthread_create(&a[i], NULL, audio, (void *)(i + 1));
    for (unsigned i = 0; i < 3; i++) pthread_join(a[i], NULL);
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 3; i++) pthread_join(o[i], NULL);
    for (unsigned i = 0; i < 16; i++) xz_message_pool_free(swap[i]);
    pool.audio = 0;
    (void)xz_message_pool_late();
    unsigned free_slots = 0;
    for (unsigned k = 0; k < KINDS; k++) for (unsigned i = pool.head[k] & 0xffffu; i; i = pool.next[kind[k].slots_before + i - 1u]) free_slots++;
    assert(free_slots == ALL && !xz_message_pool_misses());
    assert(!waited && !audio_entered);
    puts("PASS the audio thread never enters the heap; three threads share the pool, no slot lost or given twice");
}
/* The firmware as a list of words; import slots after the guards. */
static struct { uint32_t address, word; } flash[64];
static unsigned words;
static int read_flash(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    for (unsigned i = 0; i < words; i++) if (flash[i].address == address && n == 4) { memcpy(out, &flash[i].word, 4); return 0; }
    return -1;
}
static void firmware(const char *path)
{
    FILE *f = fopen(path, "r");
    assert(f);
    while (words < 64 && fscanf(f, "%x %x", &flash[words].address, &flash[words].word) == 2) words++;
    fclose(f);
    uint32_t original[XZ_MESSAGE_IMPORTS] = {0};
    assert(words == 43 && xz126_message_pool_check(read_flash, NULL, original) == 1);
    for (unsigned i = 0; i < XZ_MESSAGE_IMPORTS; i++) assert(original[i] == 0x2b000000u + 16u * (i + 1u));
    for (unsigned i = 0; i < words; i++) {
        uint32_t was = flash[i].word;
        flash[i].word = 0xe8d4u;                  /* another instruction; for an import, the player's own binding stub */
        int import = flash[i].address >= PLAYER_END;
        assert(xz126_message_pool_check(read_flash, NULL, original) == (import ? 0 : -1));
        flash[i].word = was;
    }
    puts("PASS every changed instruction refuses the firmware; an import that is not bound yet waits");
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    who(); empty(); audio_thread(); threads(); firmware(argv[1]);
    return 0;
}
