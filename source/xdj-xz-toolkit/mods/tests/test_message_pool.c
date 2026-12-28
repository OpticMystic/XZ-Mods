/* SPDX-License-Identifier: MIT */
/* message_pool.c: the calls that make messages for stock's audio thread never reach the heap, whose lock another thread
   may hold; every other call does, unchanged. Built by verify_message_pool.py. */
#undef NDEBUG
#include "../message_pool.c"
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
static pthread_mutex_t heap_lock = PTHREAD_MUTEX_INITIALIZER;
static __thread int on_audio_thread;
static int heap_news, heap_deletes, waited;
/* The heap as the player has it: one lock for every thread. */
static void enter(void)
{
    if (pthread_mutex_trylock(&heap_lock)) {
        if (on_audio_thread) __atomic_store_n(&waited, 1, __ATOMIC_RELAXED);
        pthread_mutex_lock(&heap_lock);
    }
}
static void *new_(size_t n) { enter(); heap_news++; void *p = malloc(n); pthread_mutex_unlock(&heap_lock); return p; }
static void delete_(void *p) { enter(); heap_deletes++; free(p); pthread_mutex_unlock(&heap_lock); }
#define MESSAGE 0x07dd3cu  /* return addresses: WavWriter::copyBuffer, poolCommonMessage, emitMessage */
#define NODE 0x0270b4u
#define SECOND 0x0271f8u
#define OTHER 0x123456u
static int pooled(const void *p) { return (uintptr_t)p - (uintptr_t)pool.slot < sizeof pool.slot; }

static void who(void)
{
    static const uint32_t in[] = {MESSAGE, NODE, SECOND, 0x07dd98u, 0x07dde4u, 0x0479f0u, 0x047f7cu, 0x07cfbcu},
                          out[] = {OTHER, 0x02709cu, 0x0270ccu, 0x02725cu, 0x0478f4u, 0x047ff0u, 0x07cfa4u, 0x07cfc0u, 0x07de2cu, 0};
    xz_message_pool_begin(new_, delete_);
    heap_news = heap_deletes = 0;
    for (unsigned i = 0; i < sizeof in / sizeof *in; i++) {
        void *p = xz_message_pool_new(40, in[i]);
        assert(pooled(p) && !((uintptr_t)p & 7u));
        memset(p, 0xa5, XZ_MESSAGE_SLOT);
        xz_message_pool_delete(p);
    }
    assert(!heap_news && !heap_deletes);
    for (unsigned i = 0; i < sizeof out / sizeof *out; i++) {
        void *p = xz_message_pool_new(40, out[i]);
        assert(!pooled(p));
        xz_message_pool_delete(p);
    }
    void *large = xz_message_pool_new(XZ_MESSAGE_SLOT + 1u, NODE);
    assert(!pooled(large));
    xz_message_pool_delete(large);
    xz_message_pool_delete(NULL);
    assert(heap_news == 11 && heap_deletes == 12);
    puts("PASS only the queue's messages and nodes use the pool; every other size and caller the heap");
}
static void empty(void)
{
    static void *p[XZ_MESSAGE_SLOTS + 3];
    xz_message_pool_begin(new_, delete_);
    heap_news = heap_deletes = 0;
    for (unsigned i = 0; i < XZ_MESSAGE_SLOTS + 3; i++) { p[i] = xz_message_pool_new(12, NODE); memset(p[i], (int)i, 12); }
    assert(heap_news == 3 && xz_message_pool_misses() == 3);
    for (unsigned i = 0; i < XZ_MESSAGE_SLOTS + 3; i++) {
        assert(pooled(p[i]) == (i < XZ_MESSAGE_SLOTS));
        for (unsigned k = 0; k < 12; k++) assert(((unsigned char *)p[i])[k] == (unsigned char)i); /* no slot given twice */
        xz_message_pool_delete(p[i]);
    }
    assert(heap_deletes == 3);
    for (unsigned i = 0; i < XZ_MESSAGE_SLOTS; i++) assert(pooled(p[i] = xz_message_pool_new(12, NODE)));
    assert(!pooled(p[0] = xz_message_pool_new(12, NODE)));
    puts("PASS an empty pool falls back to the heap, and every slot comes back");
}
/* The queue of the audio thread, while other threads work the heap and one more pair of threads uses the pool too. */
static int stop;
static void *others(void *unused)
{
    (void)unused;
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
        void *p = xz_message_pool_new(200, OTHER);
        xz_message_pool_delete(p);
    }
    return NULL;
}
static void *audio(void *which)
{
    uint32_t *held[24] = {0};
    unsigned seed = (unsigned)(uintptr_t)which;
    on_audio_thread = 1;
    for (unsigned i = 0; i < 200000; i++) {
        unsigned k = (seed = seed * 1103515245u + 12345u) >> 16 & 15u;
        if (held[k]) {
            assert(held[k][0] == (uint32_t)(uintptr_t)which && held[k][1] == k && held[k][9] == ~k);
            xz_message_pool_delete(held[k]);
            held[k] = NULL;
        } else {
            held[k] = xz_message_pool_new(40, i & 1 ? MESSAGE : SECOND);
            held[k][0] = (uint32_t)(uintptr_t)which; held[k][1] = k; held[k][9] = ~k;
        }
    }
    for (unsigned k = 0; k < 24; k++) if (held[k]) xz_message_pool_delete(held[k]);
    return NULL;
}
static void threads(void)
{
    pthread_t a[3], o[3];
    xz_message_pool_begin(new_, delete_);
    for (unsigned i = 0; i < 3; i++) pthread_create(&o[i], NULL, others, NULL);
    for (uintptr_t i = 0; i < 3; i++) pthread_create(&a[i], NULL, audio, (void *)(i + 1));
    for (unsigned i = 0; i < 3; i++) pthread_join(a[i], NULL);
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 3; i++) pthread_join(o[i], NULL);
    unsigned free_slots = 0;
    for (unsigned i = pool.head & 0xffffu; i; i = pool.next[i - 1u]) free_slots++;
    assert(free_slots == XZ_MESSAGE_SLOTS && !xz_message_pool_misses());
    assert(!waited);
    puts("PASS the audio thread never waits for the heap's lock; three threads share the pool, no slot lost or given twice");
}
/* The firmware as a list of words; import slots after the guards. */
static struct { uint32_t address, word; } flash[32];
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
    while (words < 32 && fscanf(f, "%x %x", &flash[words].address, &flash[words].word) == 2) words++;
    fclose(f);
    uint32_t original[2] = {0};
    assert(words == 18 && xz126_message_pool_check(read_flash, NULL, original) == 1 && original[0] == 0x2b111110u && original[1] == 0x2b222220u);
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
    who(); empty(); threads(); firmware(argv[1]);
    return 0;
}
