/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "message_pool.h"
#include "recorder_ring.h"
#include "runtime.h"
#include <malloc.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

/* One short dropout a minute in MASTER REC, on every deck.
 *
 * Stock's audio thread (FIFO 99, core 3; two periods of 64 frames, 2.9 ms in all) tells the recorder about every 192
 * frames with a message: operator new for the message, for a list node and for a second node, and operator delete for
 * all three a little later (WavWriter::copyBuffer, PoolMessageQueue::poolCommonMessage and emitMessage). The BPM
 * detection uses the same queue. new and delete take the lock of a heap arena, which other threads of the player share,
 * normal-priority ones among them. When one of those holds the lock and loses its core to a real-time thread, the audio
 * thread waits for both: the lock lends no priority. What is heard, and recorded, is its last 128 frames over and over.
 *
 * Measured on a unit on 2026-12-28: four recordings of a minute with four synced decks had one such place each, 7 to 34 ms
 * long. In a later one, with 8.5 ms of repeats 108.42 s into it, a watching thread found the audio thread at 108.44 s asleep
 * in a futex below operator delete below PoolMessageQueue::emitMessage below ALSAThread::run, 5.6 ms after its last
 * block. It took no page fault.
 *
 * So these messages get memory of their own here: slots on a free list that is a single atomic word. When the pool is
 * empty the heap serves as before.
 *
 * And so does everything else that thread takes, since 2026-12-29: 2217 s into a mix the last block sounded over and
 * over for 149 and then 271 ms, with the audio thread asleep in free, below juce::MemoryBlock's destructor, below
 * OperatingPacket::sendPacketData: at every beat of a playing deck it sends a packet to the other players of the link
 * itself. A list of such places would never be complete. So the audio thread is known by its identity
 * (xz_message_pool_thread, called from the hook it runs through for every block), and all it asks for comes from here
 * when it fits. What it gives back and is not from here goes on a list, which an ordinary thread hands to the heap
 * about a second later.
 *
 * All of the player's eight imports for memory lead here; its code is not changed. The ones that give back look at the
 * address alone, so any thread can give back what the audio thread took. Memory that the C++ library or another library
 * takes for itself does not come through these imports, in neither direction. */
#define PAGE 4096u
#define KINDS 3
static const struct { uint32_t size, slots, bytes_before, slots_before; } kind[KINDS] = {
    {XZ_MESSAGE_SLOT, XZ_MESSAGE_SLOTS, 0, 0},
    {256u, 512u, XZ_MESSAGE_SLOT * XZ_MESSAGE_SLOTS, XZ_MESSAGE_SLOTS},
    {XZ_MESSAGE_LARGEST, 32u, XZ_MESSAGE_SLOT * XZ_MESSAGE_SLOTS + 256u * 512u, XZ_MESSAGE_SLOTS + 512u},
};
static struct {
    unsigned char slot[XZ_MESSAGE_SLOT * XZ_MESSAGE_SLOTS + 256u * 512u + XZ_MESSAGE_LARGEST * 32u];
    uint16_t next[XZ_MESSAGE_SLOTS + 512u + 32u]; /* the slot of the same size after this one on the free list, plus one; 0 ends it */
    uint32_t head[KINDS];  /* the first free slot plus one, and a count in the upper half against reuse */
    uint32_t misses, missed_size;
    uintptr_t late;        /* memory of the heap the audio thread gave back: a list through its first word */
    uintptr_t audio;       /* stock's audio thread */
} pool __attribute__((aligned(PAGE)));
static struct xz_message_heap heap;

/* Return addresses of the calls of operator new that every thread is served from here: from inclusive, to exclusive.
 * They make a message or a node for a PoolMessageQueue, where the BPM detection puts some for the audio thread, and the
 * nodes of the queue the packets go through: each thread makes and deletes them with the queue's mutex held, which the
 * audio thread takes too. */
static const struct { uint32_t from, to; } makers[] = {
    {0x0270a0u, 0x0270ccu},  /* PoolMessageQueue::poolCommonMessage */
    {0x027144u, 0x02725cu},  /* PoolMessageQueue::emitMessage */
    {0x03ca2cu, 0x03ca30u},  /* CommonMessageQueue::postCommonMessage */
    {0x0478f8u, 0x047ff0u},  /* BpmWaveDetectManager::copyData to setRoute */
    {0x07cfb8u, 0x07cfc0u},  /* TimeStretchFGPR::operate, its message */
    {0x07dce0u, 0x07de2cu},  /* WavWriter::copyBuffer */
};

void xz_message_pool_begin(const struct xz_message_heap *original)
{
    heap = *original;
    memset(&pool, 0, sizeof pool);
    for (unsigned k = 0; k < KINDS; k++) {
        for (unsigned i = 0; i + 1 < kind[k].slots; i++) pool.next[kind[k].slots_before + i] = (uint16_t)(i + 2u);
        __atomic_store_n(&pool.head[k], 1u, __ATOMIC_RELEASE);
    }
}
void xz_message_pool_thread(void)
{
    uintptr_t self = (uintptr_t)pthread_self();
    if (__atomic_load_n(&pool.audio, __ATOMIC_RELAXED) != self) __atomic_store_n(&pool.audio, self, __ATOMIC_RELAXED);
}
static int on_audio_thread(void) { return __atomic_load_n(&pool.audio, __ATOMIC_RELAXED) == (uintptr_t)pthread_self(); }
/* A free slot that holds size bytes, or NULL. */
static void *take(size_t size)
{
    for (unsigned k = 0; k < KINDS; k++) {
        uint32_t head = __atomic_load_n(&pool.head[k], __ATOMIC_ACQUIRE), after, i;
        if (size > kind[k].size) continue;
        do {
            i = head & 0xffffu;
            if (!i) break;
            /* Another thread may take this slot now; then the count has moved on and the exchange fails. */
            after = (head & 0xffff0000u) + 0x10000u + __atomic_load_n(&pool.next[kind[k].slots_before + i - 1u], __ATOMIC_RELAXED);
        } while (!__atomic_compare_exchange_n(&pool.head[k], &head, after, 1, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
        if (i) return pool.slot + kind[k].bytes_before + (i - 1u) * kind[k].size;
    }
    __atomic_store_n(&pool.missed_size, (uint32_t)size, __ATOMIC_RELAXED);
    __atomic_add_fetch(&pool.misses, 1u, __ATOMIC_RELAXED);
    return NULL;
}
/* The kind of the slot that memory is, or -1 for memory of the heap. */
static int kind_of(const void *memory)
{
    uintptr_t at = (uintptr_t)memory - (uintptr_t)pool.slot;
    if (at >= sizeof pool.slot) return -1;
    int k = KINDS - 1;
    while (at < kind[k].bytes_before) k--;
    return k;
}
void *xz_message_pool_new(size_t size, uint32_t from)
{
    unsigned i = 0;
    if (!on_audio_thread()) {
        if (size > XZ_MESSAGE_SLOT) return heap.make(size);
        while (i < sizeof makers / sizeof makers[0] && (from < makers[i].from || from >= makers[i].to)) i++;
        if (i == sizeof makers / sizeof makers[0]) return heap.make(size);
    }
    void *memory = take(size);
    return memory ? memory : heap.make(size);
}
void *xz_message_pool_new_array(size_t size)
{
    void *memory = on_audio_thread() ? take(size) : NULL;
    return memory ? memory : heap.make_array(size);
}
void *xz_message_pool_malloc(size_t size)
{
    void *memory = on_audio_thread() ? take(size) : NULL;
    return memory ? memory : heap.malloc(size);
}
void *xz_message_pool_calloc(size_t count, size_t size)
{
    void *memory = on_audio_thread() && (!size || count <= XZ_MESSAGE_LARGEST / size) ? take(count * size) : NULL;
    return memory ? memset(memory, 0, count * size) : heap.calloc(count, size);
}
void xz_message_pool_free(void *memory)
{
    int k = kind_of(memory);
    if (k >= 0) {
        uint32_t i = (uint32_t)(((uintptr_t)memory - (uintptr_t)pool.slot - kind[k].bytes_before) / kind[k].size);
        uint32_t head = __atomic_load_n(&pool.head[k], __ATOMIC_RELAXED);
        do __atomic_store_n(&pool.next[kind[k].slots_before + i], (uint16_t)(head & 0xffffu), __ATOMIC_RELAXED);
        while (!__atomic_compare_exchange_n(&pool.head[k], &head, (head & 0xffff0000u) + 0x10000u + i + 1u, 1, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    } else if (!memory) {
        return;
    } else if (on_audio_thread()) {
        /* The smallest piece of the heap holds more than a word. */
        uintptr_t first = __atomic_load_n(&pool.late, __ATOMIC_RELAXED);
        do *(uintptr_t *)memory = first;
        while (!__atomic_compare_exchange_n(&pool.late, &first, (uintptr_t)memory, 1, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
    } else heap.free(memory);
}
void *xz_message_pool_realloc(void *memory, size_t size)
{
    int k = kind_of(memory);
    if (k < 0 && !on_audio_thread()) return heap.realloc(memory, size);
    if (!memory) return xz_message_pool_malloc(size);
    if (!size) { xz_message_pool_free(memory); return NULL; }
    size_t has = k < 0 ? heap.usable(memory) : kind[k].size;
    if (size <= has) return memory;
    void *larger = xz_message_pool_malloc(size);
    if (!larger) return NULL;
    memcpy(larger, memory, has);
    xz_message_pool_free(memory);
    return larger;
}
unsigned xz_message_pool_late(void)
{
    uintptr_t at = __atomic_exchange_n(&pool.late, 0, __ATOMIC_ACQUIRE);
    unsigned pieces = 0;
    while (at) {
        void *memory = (void *)at;
        at = *(uintptr_t *)memory;
        heap.free(memory);
        pieces++;
    }
    return pieces;
}
unsigned xz_message_pool_misses(void) { return __atomic_load_n(&pool.misses, __ATOMIC_RELAXED); }

/* What the player's calls go through, in the order of struct xz_message_heap. */
static const uint32_t import[XZ_MESSAGE_IMPORTS] = {
    0x4b563cu, /* operator new(unsigned) */
    0x4b58c8u, /* operator new[](unsigned) */
    0x4b5bacu, /* malloc */
    0x4b5b38u, /* calloc */
    0x4b5964u, /* realloc */
    0x4b56e0u, /* free */
    0x4b598cu, /* operator delete(void *) */
    0x4b5ac0u, /* operator delete[](void *) */
};
#define PLAYER_END 0x4b5000u     /* below: the player itself. An import that points there is not bound yet. */
int xz126_message_pool_check(xz126_message_read_fn read, void *context, uint32_t original[XZ_MESSAGE_IMPORTS])
{
    static const struct { uint32_t address, word; } guards[] = {
        /* The imports: add ip, pc, #...; add ip, ip, #...; ldr pc, [ip, #...]! */
        {0x00e93cu, 0xe28fc604u}, {0x00e940u, 0xe28ccaa6u}, {0x00e944u, 0xe5bcfcf8u},
        {0x00f32cu, 0xe28fc604u}, {0x00f330u, 0xe28ccaa6u}, {0x00f334u, 0xe5bcf658u},
        {0x00eb28u, 0xe28fc604u}, {0x00eb2cu, 0xe28ccaa6u}, {0x00eb30u, 0xe5bcfbb0u},
        {0x00f0e0u, 0xe28fc604u}, {0x00f0e4u, 0xe28ccaa6u}, {0x00f0e8u, 0xe5bcf7e0u},
        {0x00f2b4u, 0xe28fc604u}, {0x00f2b8u, 0xe28ccaa6u}, {0x00f2bcu, 0xe5bcf6a8u},
        {0x00f6c8u, 0xe28fc604u}, {0x00f6ccu, 0xe28ccaa6u}, {0x00f6d0u, 0xe5bcf3f0u},
        {0x00f830u, 0xe28fc604u}, {0x00f834u, 0xe28ccaa6u}, {0x00f838u, 0xe5bcf300u},
        {0x00f98cu, 0xe28fc604u}, {0x00f990u, 0xe28ccaa6u}, {0x00f994u, 0xe5bcf218u},
        {0x0270b0u, 0xebff9e21u}, {0x0271c4u, 0xebffa058u}, {0x0271f4u, 0xebff9dd0u}, {0x027230u, 0xebffa03du}, {0x03ca28u, 0xebff47c3u}, /* the queues' nodes */
        {0x024d50u, 0xebffa975u},                                                         /* CommonMessage's deleting destructor */
        {0x0479ecu, 0xebff1bd2u}, {0x07cfb8u, 0xebfe465fu}, {0x07dd38u, 0xebfe42ffu},      /* its makers */
        {0x07dd94u, 0xebfe42e8u}, {0x07dde0u, 0xebfe42d5u},
    };
    uint32_t word;
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++)
        if (read(context, guards[i].address, &word, sizeof word) || word != guards[i].word) return -1;
    for (unsigned i = 0; i < XZ_MESSAGE_IMPORTS; i++) {
        if (read(context, import[i], &original[i], sizeof original[i])) return -1;
        if (original[i] < PLAYER_END) return 0;
    }
    return 1;
}
#ifndef XZ_MESSAGE_POOL_NO_RUNTIME
#define CHECK_EVERY 10u
static int runtime_read(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    return xz_read_memory(address, out, n);
}
static void *import_new(size_t size) { return xz_message_pool_new(size, (uint32_t)(uintptr_t)__builtin_return_address(0)); }
void xz_message_pool_service(void)
{
    static int state;
    static unsigned skip, told;
    if (state < 0 || (state && ++skip < CHECK_EVERY)) return;
    skip = 0;
    if (!state) {
        uint32_t original[XZ_MESSAGE_IMPORTS];
        state = xz126_message_pool_check(runtime_read, NULL, original);
        if (!state) return;
        if (state < 0) { xz_log("MESSAGE POOL not used: another firmware; the audio thread uses the heap"); return; }
        struct xz_message_heap player = {
            .make = (void *(*)(size_t))(uintptr_t)original[0], .make_array = (void *(*)(size_t))(uintptr_t)original[1],
            .malloc = (void *(*)(size_t))(uintptr_t)original[2], .calloc = (void *(*)(size_t, size_t))(uintptr_t)original[3],
            .realloc = (void *(*)(void *, size_t))(uintptr_t)original[4], .free = (void (*)(void *))(uintptr_t)original[5],
            .usable = malloc_usable_size,
        };
        xz_message_pool_begin(&player);
        (void)xz_recorder_ring_ready(&pool, sizeof pool);
        /* The ones that give back first: from the first slot taken on they have to know the pool. operator delete is free
         * in the C++ library, and what the audio thread gives back goes to the heap through free either way. The slots
         * of the imports lie in writable data. */
        static void *const ours[XZ_MESSAGE_IMPORTS] = {
            (void *)import_new, (void *)xz_message_pool_new_array, (void *)xz_message_pool_malloc, (void *)xz_message_pool_calloc,
            (void *)xz_message_pool_realloc, (void *)xz_message_pool_free, (void *)xz_message_pool_free, (void *)xz_message_pool_free};
        for (unsigned i = XZ_MESSAGE_IMPORTS; i--;)
            __atomic_store_n((uint32_t *)(uintptr_t)import[i], (uint32_t)(uintptr_t)ours[i], __ATOMIC_SEQ_CST);
        xz_log("MESSAGE POOL in place: the audio thread no longer uses the heap");
        return;
    }
    (void)xz_recorder_ring_ready(&pool, sizeof pool); /* writable without a page fault, also after a fork */
    (void)xz_message_pool_late();
    unsigned misses = xz_message_pool_misses();
    if (misses != told) {
        char line[128];
        snprintf(line, sizeof line, "MESSAGE POOL had no slot %u times so far, the last time for %u bytes: taken from the heap", misses,
                 __atomic_load_n(&pool.missed_size, __ATOMIC_RELAXED));
        xz_log(line);
        told = misses;
    }
}
#endif
