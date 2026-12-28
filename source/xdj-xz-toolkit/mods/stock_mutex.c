/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "stock_mutex.h"
#include "runtime.h"
#include <stddef.h>

/* Stock's audio thread (FIFO 99, core 3; two periods of 64 frames, 2.9 ms in all) takes ordinary mutexes that threads of
 * low priority take too. When such a thread holds one and loses its core to a real-time thread, the audio thread waits
 * until the holder gets to run again: what is heard, and recorded, is its last 128 frames over and over.
 *
 * Measured on a unit on 2026-12-28: a repeat of 11.1 ms, 27.68 s into a recording with four synced decks, while the audio
 * thread slept in pthread_mutex_lock below playengine::BeatPosMgr::update, whose mutex every reader of the beat position
 * takes.
 *
 * A mutex with priority inheritance lends the waiter's priority to the holder, so the wait is as long as the few
 * instructions under the lock. The mods' own mutexes are all of that kind (xz_mutex.h). Here the player's are created so,
 * where its audio engine creates them and in juce::CriticalSection, which later versions of JUCE create the same way.
 * All of these are locked and unlocked by the same thread.
 *
 * juce::WaitableEvent's mutex goes with a condition variable. The audio thread takes it to wake the recorder, 230 times a
 * second, and the recorder's writer (RR 46) holds it for a moment around each wait. Seen on 2026-12-28, 178 s into a
 * recording: the writer had lost its core with that mutex, and the audio thread waited 22 ms. glibc 2.13 on ARM allows
 * both kinds with a condition variable: it wakes the waiters instead of moving them to the mutex. Other mutexes that
 * belong to a condition variable are left alone.
 * The player's import slot for pthread_mutex_init is changed, not its code; the type of each mutex stays. */
static const struct { uint32_t call, word; } makers[] = {
    {0x027298u, 0xebff9db9u},  /* common::BeatPosition */
    {0x052a28u, 0xebfeefd5u},  /* playengine::LinkPlayerInfoUnit */
    {0x052e2cu, 0xebfeeed4u},  /* playengine::LinkSyncInfoUnit */
    {0x074b54u, 0xebfe678au},  /* playengine::Tempo */
    {0x080e7cu, 0xebfe36c0u}, {0x080e88u, 0xebfe36bdu}, {0x080e94u, 0xebfe36bau}, /* playengine::BeatPosMgr */
    {0x357ad0u, 0xebf2dbabu},  /* juce::CriticalSection, recursive */
    {0x357b44u, 0xebf2db8eu},  /* juce::WaitableEvent */
};
#define MAKERS (sizeof makers / sizeof makers[0])
#define IMPORT_INIT 0x4b5654u /* what the player's calls of pthread_mutex_init go through */

int xz126_stock_mutex_check(xz126_mutex_read_fn read, void *context)
{
    static const struct { uint32_t address, word; } import[] = {
        {0x00e984u, 0xe28fc604u}, {0x00e988u, 0xe28ccaa6u}, {0x00e98cu, 0xe5bcfcc8u}, /* add ip; add ip; ldr pc, [ip, #...]! */
    };
    uint32_t word;
    for (unsigned i = 0; i < sizeof import / sizeof import[0]; i++)
        if (read(context, import[i].address, &word, sizeof word) || word != import[i].word) return -1;
    for (unsigned i = 0; i < MAKERS; i++)
        if (read(context, makers[i].call, &word, sizeof word) || word != makers[i].word) return -1;
    return 0;
}
int xz_stock_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *asked, uint32_t from)
{
    pthread_mutexattr_t lending;
    unsigned i;
    for (i = 0; i < MAKERS && from != makers[i].call + 4u; i++) {}
    if (i < MAKERS && !(asked ? (lending = *asked, 0) : pthread_mutexattr_init(&lending)) &&
        !pthread_mutexattr_setprotocol(&lending, PTHREAD_PRIO_INHERIT) && !pthread_mutex_init(mutex, &lending)) return 0;
    return pthread_mutex_init(mutex, asked);
}
#ifndef XZ_STOCK_MUTEX_NO_RUNTIME
static int runtime_read(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    return xz_read_memory(address, out, n);
}
static int import_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *asked)
{
    return xz_stock_mutex_init(mutex, asked, (uint32_t)(uintptr_t)__builtin_return_address(0));
}
int xz_stock_mutex_start(void)
{
    if (xz126_stock_mutex_check(runtime_read, NULL)) return -1;
    __atomic_store_n((uint32_t *)IMPORT_INIT, (uint32_t)(uintptr_t)import_init, __ATOMIC_SEQ_CST); /* writable data */
    return 0;
}
#endif
