/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "stock_thread.h"
#include "runtime.h"
#include <errno.h>
#include <sched.h>
#include <stdio.h>

/* A deck of the player (DECK 1 or 2) stayed in "loading" for good after a LOAD, until the player was restarted.
 *
 * Caught on a unit on 2026-12-28, firmware 1.26: DECK 1's Player thread was inside PcmReader::load, in the file reader's
 * open, in PageBufferedInputStream::read (0x32b5c). That read asks the stream's own thread for pages once and then
 * sleeps 10 ms at a time until they are there, without a limit. The stream had no thread. Its constructor starts one
 * with juce::Thread::startThread; juce_createThread (0x35a8e0) calls pthread_create with no attributes, which asks for a
 * stack of 8 MiB of address space, returns 0 when that fails, and nobody looks at the result. The Player thread even
 * had the stream thread's priority, 81 instead of 35: juce_setThreadPriority takes the missing handle for "this thread".
 * The same loss stops a load in PcmReader::waitForLoading (0x35c58) when the thread that is refused is the decoder's.
 *
 * The player has 2 GiB of address space, and with four loaded decks and stems there is not always a free piece of
 * 8 MiB, while RAM is left. The player's threads use little stack: its largest fixed frame outside the debug console
 * is 8 KiB (0x297ed8), and most are below 1 KiB. Measured on a unit after playing every format on four decks: the
 * threads juce starts for a load (Player, PcmReader, PageBufferedInputStream) had touched less than 20 KiB of stack,
 * some of the player's other threads up to 804 KiB.
 *
 * So the player's import of pthread_create is changed, not its code: the first attempt is the player's own. Only when it
 * is refused with EAGAIN or ENOMEM, the same thread is created with a smaller stack, and everything else as asked:
 * 2 MiB or 1 MiB for any thread, less only for a thread of juce. */
#define MIB ((size_t)1u << 20)
static const size_t smaller[] = {2 * MIB, MIB, MIB / 2, MIB / 4}; /* glibc 2.13 takes the static TLS from the same piece */
#define SIZES (sizeof smaller / sizeof smaller[0])
#define DEFAULT_STACK (8 * MIB) /* the unit's RLIMIT_STACK */
#define JUCE_ENTRY 0x35acdcu      /* what juce_createThread starts every juce::Thread with */

size_t xz126_stock_thread_least(uint32_t entry) { return entry == JUCE_ENTRY ? MIB / 4 : MIB; }

int xz_stock_thread_create(xz_thread_make_fn make, pthread_t *thread, const pthread_attr_t *asked, void *(*entry)(void *),
                           void *argument, size_t least, struct xz_stock_thread_result *result)
{
    struct xz_stock_thread_result none;
    if (!result) result = &none;
    result->stack = 0;
    result->last_error = result->first_error = make(thread, asked, entry, argument);
    if (result->first_error != EAGAIN && result->first_error != ENOMEM) return result->first_error;
    pthread_attr_t attributes;
    size_t had = DEFAULT_STACK;
    if (asked) { attributes = *asked; if (pthread_attr_getstacksize(asked, &had)) return result->first_error; }
    else if (pthread_attr_init(&attributes)) return result->first_error;
    for (unsigned i = 0; i < SIZES; i++) {
        if (smaller[i] >= had || smaller[i] < least || pthread_attr_setstacksize(&attributes, smaller[i])) continue;
        result->last_error = make(thread, &attributes, entry, argument);
        if (!result->last_error) { result->stack = smaller[i]; break; }
        if (result->last_error != EAGAIN && result->last_error != ENOMEM) break;
    }
    if (!asked) pthread_attr_destroy(&attributes);
    return result->stack ? 0 : result->first_error;
}

/* The thread that reads a track's file for DECK 1 or 2, PageBufferedInputStream::run (0x339d8), is started by its constructor
 * (0x3315c) with juce's priority 7, which juce_setThreadPriority (0x35aa28) turns into 81, and puts itself on core 2. It
 * reads page after page without a pause until its window is full. What waits for it, PcmReader, has juce's 5: 58.
 *
 * Core 2 is where DECK 3/4 and their USB transport run, at 59 and 60. Seen on a unit on 2026-12-29: a FLAC loaded on
 * DECK 1 while its file was in memory kept this thread copying for 25 ms at a time, and nothing of DECK 3/4 ran meanwhile.
 * The USB transport has 16 ms queued: the rest was silence. Stock has no rival of it on that core, so it gives nothing up
 * with PcmReader's own priority, above everything it was above but PcmReader, which waits for it anyway. No other thread
 * of the player has 81: this is the only start with 7. */
enum { READER_ASKED = 81, READER_GIVEN = 58 };
#define IMPORT_PRIORITY 0x4b579cu /* what the player's calls of pthread_setschedparam go through */
int xz126_stock_thread_rank(int asked) { return asked == READER_ASKED ? READER_GIVEN : asked; }
int xz126_stock_reader_check(xz126_thread_read_fn read, void *context)
{
    static const struct { uint32_t address, word; } guards[] = {
        {0x00ed5cu, 0xe28fc604u}, {0x00ed60u, 0xe28ccaa6u}, {0x00ed64u, 0xe5bcfa38u}, /* pthread_setschedparam's stub */
        {0x03315cu, 0xe3a01007u}, {0x033160u, 0xeb0c6a95u}, /* the reader: startThread(7) */
        {0x35aa64u, 0xe0655305u}, {0x35aab4u, 0xebf2d0a8u}, /* juce_setThreadPriority: the scale; the call */
    };
    uint32_t word;
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++)
        if (read(context, guards[i].address, &word, sizeof word) || word != guards[i].word) return -1;
    return 0;
}

#define IMPORT_CREATE 0x4b5c58u /* what the player's calls of pthread_create go through */
int xz126_stock_thread_check(xz126_thread_read_fn read, void *context)
{
    static const struct { uint32_t address, word; } guards[] = {
        {0x00fb90u, 0xe28fc604u}, {0x00fb94u, 0xe28ccaa6u}, {0x00fb98u, 0xe5bcf0c0u}, /* add ip; add ip; ldr pc, [ip, #...]! */
        {0x35a8f4u, 0xe1a01004u}, {0x35a904u, 0xebf2d4a1u}, /* juce_createThread: no attributes; the call */
        {0x35a908u, 0xe1500004u}, {0x35a90cu, 0x11a00004u}, /* a failure becomes handle 0 */
        {0x35a928u, 0x0035acdcu},                           /* the entry of its threads */
    };
    uint32_t word;
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++)
        if (read(context, guards[i].address, &word, sizeof word) || word != guards[i].word) return -1;
    return 0;
}

static uint32_t made_smaller, refused;
void xz_stock_thread_read(uint32_t *smaller_out, uint32_t *refused_out)
{
    if (smaller_out) *smaller_out = __atomic_load_n(&made_smaller, __ATOMIC_RELAXED);
    if (refused_out) *refused_out = __atomic_load_n(&refused, __ATOMIC_RELAXED);
}
#ifndef XZ_STOCK_THREAD_NO_RUNTIME
static uint32_t untold_smaller, untold_refused;
static int runtime_read(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    return xz_read_memory(address, out, n);
}
static int import_create(pthread_t *thread, const pthread_attr_t *asked, void *(*entry)(void *), void *argument)
{
    struct xz_stock_thread_result result;
    int error = xz_stock_thread_create(pthread_create, thread, asked, entry, argument, xz126_stock_thread_least((uint32_t)(uintptr_t)entry), &result);
    if (!result.first_error) return 0;
    uint32_t from = (uint32_t)(uintptr_t)__builtin_return_address(0);
    __atomic_add_fetch(result.stack ? &made_smaller : &refused, 1u, __ATOMIC_RELAXED);
    /* The log opens a file: never from a first-in-first-out thread (stock's audio thread). The count is told later. */
    if (sched_getscheduler(0) == SCHED_FIFO) {
        __atomic_add_fetch(result.stack ? &untold_smaller : &untold_refused, 1u, __ATOMIC_RELAXED);
        return error;
    }
    char line[224];
    uint32_t a = __atomic_exchange_n(&untold_smaller, 0u, __ATOMIC_RELAXED), b = __atomic_exchange_n(&untold_refused, 0u, __ATOMIC_RELAXED);
    if (a || b) {
        snprintf(line, sizeof line, "STOCK THREAD earlier, not logged then: %u with a smaller stack, %u not created", (unsigned)a, (unsigned)b);
        xz_log(line);
    }
    if (result.stack)
        snprintf(line, sizeof line, "STOCK THREAD the player could not create a thread (error %d, call before %x, entry %x): created with a "
                 "stack of %u KiB instead", result.first_error, (unsigned)from, (unsigned)(uintptr_t)entry, (unsigned)(result.stack >> 10));
    else
        snprintf(line, sizeof line, "STOCK THREAD the player could not create a thread (error %d, call before %x, entry %x), and not with a "
                 "smaller stack either (error %d): what waits for that thread waits for good", result.first_error, (unsigned)from,
                 (unsigned)(uintptr_t)entry, result.last_error);
    xz_log(line);
    return error;
}
static int import_priority(pthread_t thread, int policy, const struct sched_param *asked)
{
    if (!asked) return pthread_setschedparam(thread, policy, asked);
    struct sched_param given = *asked;
    given.sched_priority = xz126_stock_thread_rank(asked->sched_priority);
    return pthread_setschedparam(thread, policy, &given);
}
int xz_stock_reader_start(void)
{
    if (xz126_stock_reader_check(runtime_read, NULL)) return -1;
    __atomic_store_n((uint32_t *)IMPORT_PRIORITY, (uint32_t)(uintptr_t)import_priority, __ATOMIC_SEQ_CST); /* writable data */
    return 0;
}
int xz_stock_thread_start(void)
{
    if (xz126_stock_thread_check(runtime_read, NULL)) return -1;
    __atomic_store_n((uint32_t *)IMPORT_CREATE, (uint32_t)(uintptr_t)import_create, __ATOMIC_SEQ_CST); /* writable data */
    return 0;
}
#endif
