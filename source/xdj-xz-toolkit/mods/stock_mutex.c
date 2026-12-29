/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "stock_mutex.h"
#include "runtime.h"
#include <errno.h>
#include <limits.h>
#include <linux/futex.h>
#include <stddef.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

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
 * recording: the writer had lost its core with that mutex, and the audio thread waited 22 ms. With that mutex lending
 * priority it waited just as long, twice in the next ten minutes, for the lock inside glibc's condition variable, which
 * cannot lend any. Every condition variable of the player belongs to a WaitableEvent, and all its calls come from there,
 * so the player's three imports for them get the versions below: a number that each signal changes and a futex to sleep
 * on, no lock. They use words of the condition variable that pthread_cond_init sets to 0 and pthread_cond_destroy does
 * not look at, and both numbers are only read and changed by a caller that holds the event's mutex.
 * The player's import slot for pthread_mutex_init is changed, not its code; the type of each mutex stays.
 *
 * One mutex of the chain is never created, it is there when the player is loaded: dsp_mtx_errorcheck_pre, "no other task runs"
 * (dis_dsp_pre), which every task of the player takes. Seen on 2026-12-29 with rekordbox on the network: the network's
 * UDP_server had the lock that the audio thread needs to send its beats, and waited in receiveSyncStatus for this mutex, which
 * a task of the user interface held without a core; ena_dsp_pre even gives a task its low priority back before it unlocks.
 * Nine repeats of 4 to 13 ms in a 40-minute mix; none without another player on the network. A lock lends on through a
 * chain only if each mutex in it lends. */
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
#define IMPORT_BROADCAST 0x4b58c0u
#define IMPORT_WAIT 0x4b5afcu
#define IMPORT_TIMEDWAIT 0x4b57b4u
#define NO_DISPATCH 0x4c4170u /* dsp_mtx_errorcheck_pre */
static const struct { uint32_t address, word; } no_dispatch[] = {
    {0x13fcbcu, 0xebfb3b24u}, {0x13fcf4u, 0x004c4170u}, /* dis_dsp_pre locks it */
    {0x13fda4u, 0xebfb4039u}, {0x13fdd8u, 0x004c4170u}, /* ena_dsp_pre unlocks it: the only two uses */
};
/* Every use of a condition variable in the player: signal, wait without and with a time, and MessageManager's own wait. */
static const struct { uint32_t call, word; } waits[] = {
    {0x357cd4u, 0xebf2dcfbu}, {0x357c80u, 0xebf2debdu}, {0x357c40u, 0xebf2dc57u}, {0x35b17cu, 0xebf2d17eu},
};

int xz126_stock_mutex_check(xz126_mutex_read_fn read, void *context)
{
    static const struct { uint32_t address, word; } import[] = {
        {0x00e984u, 0xe28fc604u}, {0x00e988u, 0xe28ccaa6u}, {0x00e98cu, 0xe5bcfcc8u}, /* add ip; add ip; ldr pc, [ip, #...]! */
        {0x00f0c8u, 0xe28fc604u}, {0x00f0ccu, 0xe28ccaa6u}, {0x00f0d0u, 0xe5bcf7f0u},
        {0x00f77cu, 0xe28fc604u}, {0x00f780u, 0xe28ccaa6u}, {0x00f784u, 0xe5bcf378u},
        {0x00eda4u, 0xe28fc604u}, {0x00eda8u, 0xe28ccaa6u}, {0x00edacu, 0xe5bcfa08u},
    };
    uint32_t word;
    for (unsigned i = 0; i < sizeof import / sizeof import[0]; i++)
        if (read(context, import[i].address, &word, sizeof word) || word != import[i].word) return -1;
    for (unsigned i = 0; i < MAKERS; i++)
        if (read(context, makers[i].call, &word, sizeof word) || word != makers[i].word) return -1;
    for (unsigned i = 0; i < sizeof waits / sizeof waits[0]; i++)
        if (read(context, waits[i].call, &word, sizeof word) || word != waits[i].word) return -1;
    for (unsigned i = 0; i < sizeof no_dispatch / sizeof no_dispatch[0]; i++)
        if (read(context, no_dispatch[i].address, &word, sizeof word) || word != no_dispatch[i].word) return -1;
    return 0;
}
int xz_stock_mutex_lend(pthread_mutex_t *mutex)
{
    static const pthread_mutex_t untouched = PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP;
    pthread_mutexattr_t lending;
    if (memcmp(mutex, &untouched, sizeof untouched) || pthread_mutexattr_init(&lending) ||
        pthread_mutexattr_settype(&lending, PTHREAD_MUTEX_ERRORCHECK_NP) || pthread_mutexattr_setprotocol(&lending, PTHREAD_PRIO_INHERIT)) return -1;
    return pthread_mutex_init(mutex, &lending) ? -1 : 0;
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
/* Words of glibc 2.13's pthread_cond_t on ARM: __data.__futex and __data.__broadcast_seq. */
static unsigned *signals_of(pthread_cond_t *event) { return (unsigned *)(void *)event + 1; }
static unsigned *waiters_of(pthread_cond_t *event) { return (unsigned *)(void *)event + 10; }

int xz_stock_event_signal(pthread_cond_t *event)
{
    __atomic_add_fetch(signals_of(event), 1u, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(waiters_of(event), __ATOMIC_SEQ_CST))
        (void)syscall(SYS_futex, signals_of(event), FUTEX_WAKE | FUTEX_PRIVATE_FLAG, INT_MAX, NULL, NULL, 0);
    return 0;
}
int xz_stock_event_wait(pthread_cond_t *event, pthread_mutex_t *mutex, const struct timespec *until)
{
    const unsigned before = __atomic_load_n(signals_of(event), __ATOMIC_SEQ_CST); /* a later signal: no sleep */
    struct { long seconds, nanoseconds; } end = {0, 0};
    int result = 0;
    if (until) { end.seconds = (long)until->tv_sec; end.nanoseconds = (long)until->tv_nsec; }
    __atomic_add_fetch(waiters_of(event), 1u, __ATOMIC_SEQ_CST);
    pthread_mutex_unlock(mutex);
    /* until is a time of day, as for pthread_cond_timedwait. The caller looks at its flag again after any return of 0. */
    if (syscall(SYS_futex, signals_of(event), FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG | FUTEX_CLOCK_REALTIME, before,
                until ? &end : NULL, NULL, FUTEX_BITSET_MATCH_ANY) && errno == ETIMEDOUT) result = ETIMEDOUT;
    __atomic_sub_fetch(waiters_of(event), 1u, __ATOMIC_SEQ_CST);
    pthread_mutex_lock(mutex);
    return result;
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
static int import_wait(pthread_cond_t *event, pthread_mutex_t *mutex) { return xz_stock_event_wait(event, mutex, NULL); }
static void change(uint32_t import, uintptr_t to) { __atomic_store_n((uint32_t *)(uintptr_t)import, (uint32_t)to, __ATOMIC_SEQ_CST); } /* writable data */
int xz_stock_mutex_start(void)
{
    if (xz126_stock_mutex_check(runtime_read, NULL) || xz_stock_mutex_lend((pthread_mutex_t *)(uintptr_t)NO_DISPATCH)) return -1;
    change(IMPORT_INIT, (uintptr_t)import_init);
    change(IMPORT_WAIT, (uintptr_t)import_wait);
    change(IMPORT_TIMEDWAIT, (uintptr_t)xz_stock_event_wait);
    change(IMPORT_BROADCAST, (uintptr_t)xz_stock_event_signal);
    return 0;
}
#endif
