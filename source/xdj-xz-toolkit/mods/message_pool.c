/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "message_pool.h"
#include "recorder_ring.h"
#include "runtime.h"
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
 * So these messages get memory of their own here: slots on a free list that is a single atomic word. Only the calls of
 * operator new listed below take from it; operator delete looks at the address alone. Both are reached by changing the
 * player's two import slots, not its code. When the pool is empty the heap serves as before. */
#define PAGE 4096u
static struct {
    unsigned char slot[XZ_MESSAGE_SLOTS][XZ_MESSAGE_SLOT];
    uint16_t next[XZ_MESSAGE_SLOTS];  /* the slot after this one on the free list, plus one; 0 ends it */
    uint32_t head;                    /* the first free slot plus one, and a count in the upper half against reuse */
    uint32_t misses;
} pool __attribute__((aligned(PAGE)));
static xz_message_new_fn heap_new;
static xz_message_delete_fn heap_delete;

/* Return addresses of the calls that make a message or a node for a PoolMessageQueue: from inclusive, to exclusive. */
static const struct { uint32_t from, to; } makers[] = {
    {0x0270a0u, 0x0270ccu},  /* PoolMessageQueue::poolCommonMessage */
    {0x027144u, 0x02725cu},  /* PoolMessageQueue::emitMessage */
    {0x0478f8u, 0x047ff0u},  /* BpmWaveDetectManager::copyData to setRoute */
    {0x07cfb8u, 0x07cfc0u},  /* TimeStretchFGPR::operate, its message */
    {0x07dce0u, 0x07de2cu},  /* WavWriter::copyBuffer */
};

void xz_message_pool_begin(xz_message_new_fn original_new, xz_message_delete_fn original_delete)
{
    heap_new = original_new;
    heap_delete = original_delete;
    memset(&pool, 0, sizeof pool);
    for (unsigned i = 0; i + 1 < XZ_MESSAGE_SLOTS; i++) pool.next[i] = (uint16_t)(i + 2u);
    __atomic_store_n(&pool.head, 1u, __ATOMIC_RELEASE);
}
void *xz_message_pool_new(size_t size, uint32_t from)
{
    unsigned i;
    if (size > XZ_MESSAGE_SLOT) return heap_new(size);
    for (i = 0; i < sizeof makers / sizeof makers[0]; i++) if (from >= makers[i].from && from < makers[i].to) break;
    if (i == sizeof makers / sizeof makers[0]) return heap_new(size);
    uint32_t head = __atomic_load_n(&pool.head, __ATOMIC_ACQUIRE), after;
    do {
        i = head & 0xffffu;
        if (!i) { __atomic_add_fetch(&pool.misses, 1u, __ATOMIC_RELAXED); return heap_new(size); }
        /* Another thread may take this slot now; then the count has moved on and the exchange fails. */
        after = (head & 0xffff0000u) + 0x10000u + __atomic_load_n(&pool.next[i - 1u], __ATOMIC_RELAXED);
    } while (!__atomic_compare_exchange_n(&pool.head, &head, after, 1, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return pool.slot[i - 1u];
}
void xz_message_pool_delete(void *memory)
{
    uintptr_t at = (uintptr_t)memory - (uintptr_t)pool.slot;
    if (at >= sizeof pool.slot) { heap_delete(memory); return; }
    uint32_t i = (uint32_t)(at / XZ_MESSAGE_SLOT), head = __atomic_load_n(&pool.head, __ATOMIC_RELAXED);
    do __atomic_store_n(&pool.next[i], (uint16_t)(head & 0xffffu), __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&pool.head, &head, (head & 0xffff0000u) + 0x10000u + i + 1u, 1, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
}
unsigned xz_message_pool_misses(void) { return __atomic_load_n(&pool.misses, __ATOMIC_RELAXED); }

#define IMPORT_NEW 0x4b563cu     /* what the player's calls of operator new(unsigned) go through */
#define IMPORT_DELETE 0x4b598cu  /* operator delete(void *) */
#define PLAYER_END 0x4b5000u     /* below: the player itself. An import that points there is not bound yet. */
int xz126_message_pool_check(xz126_message_read_fn read, void *context, uint32_t original[2])
{
    static const struct { uint32_t address, word; } guards[] = {
        /* The two imports: add ip, pc, #...; add ip, ip, #...; ldr pc, [ip, #...]! */
        {0x00e93cu, 0xe28fc604u}, {0x00e940u, 0xe28ccaa6u}, {0x00e944u, 0xe5bcfcf8u},
        {0x00f32cu, 0xe28fc604u}, {0x00f330u, 0xe28ccaa6u}, {0x00f334u, 0xe5bcf658u},
        {0x0270b0u, 0xebff9e21u}, {0x0271c4u, 0xebffa058u}, {0x0271f4u, 0xebff9dd0u}, {0x027230u, 0xebffa03du}, /* the queue's nodes */
        {0x024d50u, 0xebffa975u},                                                         /* CommonMessage's deleting destructor */
        {0x0479ecu, 0xebff1bd2u}, {0x07cfb8u, 0xebfe465fu}, {0x07dd38u, 0xebfe42ffu},      /* its makers */
        {0x07dd94u, 0xebfe42e8u}, {0x07dde0u, 0xebfe42d5u},
    };
    static const uint32_t import[2] = {IMPORT_NEW, IMPORT_DELETE};
    uint32_t word;
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++)
        if (read(context, guards[i].address, &word, sizeof word) || word != guards[i].word) return -1;
    for (unsigned i = 0; i < 2; i++) {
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
        uint32_t original[2];
        state = xz126_message_pool_check(runtime_read, NULL, original);
        if (!state) return;
        if (state < 0) { xz_log("MESSAGE POOL not used: another firmware; the audio thread's messages stay on the heap"); return; }
        xz_message_pool_begin((xz_message_new_fn)(uintptr_t)original[0], (xz_message_delete_fn)(uintptr_t)original[1]);
        (void)xz_recorder_ring_ready(&pool, sizeof pool);
        /* delete first: from the first pooled message on it has to know the pool. The slots lie in writable data. */
        __atomic_store_n((uint32_t *)IMPORT_DELETE, (uint32_t)(uintptr_t)xz_message_pool_delete, __ATOMIC_SEQ_CST);
        __atomic_store_n((uint32_t *)IMPORT_NEW, (uint32_t)(uintptr_t)import_new, __ATOMIC_SEQ_CST);
        xz_log("MESSAGE POOL in place: the audio thread's messages no longer use the heap");
        return;
    }
    (void)xz_recorder_ring_ready(&pool, sizeof pool); /* writable without a page fault, also after a fork */
    unsigned misses = xz_message_pool_misses();
    if (misses != told) {
        char line[96];
        snprintf(line, sizeof line, "MESSAGE POOL was empty: %u messages so far took the heap", misses);
        xz_log(line);
        told = misses;
    }
}
#endif
