/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "block_order.h"
#include <dlfcn.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>

/* Decks 1 and 2 go out through two ALSA streams of card 0, one each, with a ring of two blocks of 64 frames (1.45 ms). When a
 * block has played, the DMA interrupt counts it and ALSA fills its place with silence (stock asks for that with
 * silence_size = boundary), for the audio thread to write the next but one there. The audio thread does not wait for that: it is
 * woken by the input's block, and where the outputs' blocks end after the input's, a thread that has little to do writes before
 * the old block is counted. The silence then goes over the new block: a hole of 64 frames on that deck.
 *
 * How long after the input the outputs' blocks end is settled when the streams start and stays. Measured on a unit on 2026-12-29:
 * 40 to 150 us after most starts; with one deck playing the thread writes after some 200 us. In one start of the player there were
 * over 50 holes in 36 loads of the other deck, in others none. The less the thread has to do, the more of them.
 *
 * So the thread looks whether the block is counted (an ioctl that only reads, 1 us) and naps until it is. A thread that is late
 * writes at once, as before. That is for a ring of two blocks; with the long ring below there is nothing to wait for.
 *
 * The long ring.
 *
 * The DMA engine goes from one block of the ring to the next and needs each one given back by the interrupt that follows it
 * (sdma_int_handler, in the interrupt itself, on core 3). Stock asks for a ring of two (juce::ALSADevice::setParameters, 0x35da50):
 * when that interrupt is held up for one block, 1.45 ms, the engine finds the other block not given back and the channel stops
 * for good (sound_watch.c). The page allocator alone held core 3 that long about once in two hours of a four-deck mix.
 *
 * With eight blocks the engine has seven more to go to: an interrupt may be 10.2 ms late. The kernel then gives all of them
 * back in one go and counts each (mxc_sdma_handle_channel walks every block that is done; snd_imx_pcm_pointer is that count),
 * so nothing is out of step afterwards. What is heard is silence for as long as the audio thread, on the same core, was held.
 *
 * The length of the ring must not be heard. Stock starts with an empty ring and writes block n at place n while the hardware
 * is at n + 1: in a ring of two that is the place it plays next. In a ring of eight the same write would be played six blocks,
 * 8.7 ms, later. So at the first write after a start the write pointer is moved two blocks on (snd_pcm_forward: the library
 * keeps its own copy of the pointer on ARM, so it is asked, not the kernel). From then on each block lands where stock's does
 * in time, and nothing here moves the pointer again but for a block that comes after its place has been played: that one is
 * left out, or it would lie there and be heard a ring later should the thread be late again.
 *
 * ALSA writes its silence over the block that has just been played, two places away from the one written: no block is lost to
 * it, and nothing is waited for. Off: the file /dev/shm/xz-long-ring.off, looked for when the player starts.
 *
 * The library's functions are asked of the library by name (xz_block_ring_library), never taken by their address in this code.
 * The player lists each function it imports with the address of its own stub (readelf: "0000f1ac FUNC GLOBAL UND snd_pcm_writei"),
 * and for an address taken elsewhere the loader gives that stub, the first it finds. The stub jumps through the import, the
 * import is the write below: the first build of this called itself for ever from the audio thread, which has core 3 to itself at
 * the highest priority, and the player never came up (unit, 2026-12-30). */
void *xz_block_ring_library(const char *library, const char *name, uintptr_t player, uintptr_t player_end)
{
    void *loaded = dlopen(library, RTLD_NOW | RTLD_NOLOAD); /* only if the player has it: it and what it needs are searched, nothing else */
    void *address = loaded ? dlsym(loaded, name) : NULL;
    if (loaded) dlclose(loaded);
    return address && ((uintptr_t)address < player || (uintptr_t)address >= player_end) ? address : NULL;
}
unsigned xz_block_ring_periods(unsigned asked, int off) { return asked == XZ_BLOCK_STOCK_PERIODS && !off ? XZ_BLOCK_LONG_PERIODS : asked; }
uint32_t xz_block_ring_boundary(uint32_t frames)
{
    uint32_t boundary = frames;
    while (boundary && boundary * 2u <= 0x7fffffffu - frames) boundary *= 2u;
    return boundary;
}
int xz_block_ring_turn(struct xz_block_ring *r, uint32_t block, uint32_t played, uint32_t written)
{
    const uint32_t boundary = xz_block_ring_boundary(r->periods * block);
    if (!boundary || played >= boundary || written >= boundary) return XZ_BLOCK_WRITE;
    if (!written && played < boundary / 2u) { /* prepared, and nothing written since: a start */
        r->seen = 0;
        r->led = 1;
        return XZ_BLOCK_AHEAD;
    }
    if (r->seen) {
        const uint32_t counted = (played >= r->last ? played - r->last : played + (boundary - r->last)) / block;
        if (counted >= 2u && counted <= 4u * r->periods) r->late[counted < XZ_BLOCK_LATE_MOST ? counted : XZ_BLOCK_LATE_MOST]++;
    }
    r->seen = 1;
    r->last = played;
    /* Played up to or past the end of this block's place. The kernel's count may be a block behind the hardware, never ahead. */
    const uint32_t behind = played >= written ? played - written : played + (boundary - written);
    if (r->led && behind >= block && behind < boundary / 2u) { r->silent++; return XZ_BLOCK_PAST; }
    return XZ_BLOCK_WRITE;
}
unsigned xz_block_order_wait(const struct xz_block_ops *ops, void *context)
{
    unsigned naps = 0;
    uint32_t played, written;
    /* Counted: what was played is a block or more ahead of what was written, for the ring starts empty. */
    while (!ops->look(context, &played, &written) && written - played <= XZ_BLOCK_RING && naps < XZ_BLOCK_NAPS) {
        ops->nap(context, XZ_BLOCK_NAP_US);
        naps++;
    }
    return naps;
}
#define IMPORT 0x4b590cu      /* snd_pcm_writei */
#define IMPORT_PERIODS 0x4b59a4u /* snd_pcm_hw_params_set_periods_near */
#define PLAYER_END 0x4b5000u  /* below: the player itself. An import that points there is not bound yet. */
int xz126_block_order_check(xz126_block_read_fn read, void *context, uint32_t *original)
{
    static const struct { uint32_t address, word; } guards[] = {
        {0x00f1acu, 0xe28fc604u}, {0x00f1b0u, 0xe28ccaa6u}, {0x00f1b4u, 0xe5bcf758u}, /* the import */
        {0x35c934u, 0xebf2ca1cu}, {0x35ca2cu, 0xebf2c9deu},                           /* ALSAThread::run's two calls */
    };
    uint32_t word;
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++)
        if (read(context, guards[i].address, &word, sizeof word) || word != guards[i].word) return -1;
    if (read(context, IMPORT, original, sizeof *original)) return -1;
    return *original >= PLAYER_END;
}
int xz126_block_ring_check(xz126_block_read_fn read, void *context)
{
    static const struct { uint32_t address, word; } guards[] = {
        {0x00f374u, 0xe28fc604u}, {0x00f378u, 0xe28ccaa6u}, {0x00f37cu, 0xe5bcf628u}, /* the import */
        {0x35da50u, 0xe3a0c002u}, {0x35da5cu, 0xe50bc030u}, {0x35daa0u, 0xebf2c633u}, /* setParameters: two periods, and the call */
    };
    uint32_t word;
    for (unsigned i = 0; i < sizeof guards / sizeof guards[0]; i++)
        if (read(context, guards[i].address, &word, sizeof word) || word != guards[i].word) return -1;
    return 0;
}
#define STREAMS 8u /* the player has four open; one that is opened anew may come under another number first */
static struct { int file; unsigned periods; } known[STREAMS]; /* file: the number + 1, 0 a free place; atomics */
int xz_block_ring_known(int file, unsigned periods)
{
    int free_place = -1;
    if (file < 0) return -1;
    for (unsigned i = 0; i < STREAMS; i++) {
        const int there = __atomic_load_n(&known[i].file, __ATOMIC_ACQUIRE);
        if (there == file + 1) { __atomic_store_n(&known[i].periods, periods, __ATOMIC_RELEASE); return 0; }
        if (!there && free_place < 0) free_place = (int)i;
    }
    for (unsigned i = free_place < 0 ? STREAMS : (unsigned)free_place; i < STREAMS; i++) {
        int empty = 0;
        if (!__atomic_compare_exchange_n(&known[i].file, &empty, -1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) continue;
        __atomic_store_n(&known[i].periods, periods, __ATOMIC_RELEASE);
        __atomic_store_n(&known[i].file, file + 1, __ATOMIC_RELEASE);
        return 0;
    }
    return -1;
}
int xz_block_ring_place(int file)
{
    for (unsigned i = 0; i < STREAMS; i++) if (__atomic_load_n(&known[i].file, __ATOMIC_ACQUIRE) == file + 1) return (int)i;
    return -1;
}
#ifndef XZ_BLOCK_ORDER_NO_RUNTIME
#include "clock_compat.h"
#include "runtime.h"
#include "xz_thread.h"
#include <fcntl.h>
#include <pthread.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <time.h>

/* sound/asound.h of Linux 3.0 for 32-bit ARM. Without HWSYNC the call changes nothing. */
struct pointers {
    uint32_t flags;
    union { struct { int32_t state, pad; uint32_t hardware; } status; uint8_t room[64]; } s;
    union { struct { uint32_t application, least; } control; uint8_t room[64]; } c;
};
_Static_assert(sizeof(struct pointers) == 132, "snd_pcm_sync_ptr");
#define POINTERS_READ_ONLY 6u
#define PCM_POINTERS _IOWR('A', 0x23, struct pointers)
#define PCM_PREPARED 2
#define PCM_RUNNING 3

extern int snd_pcm_poll_descriptors(void *pcm, struct pollfd *files, unsigned room) __attribute__((weak)); /* libasound, which the player brings */
#define PLAYER 0x8000u
#define LIBRARY "libasound.so.2"
static int (*library_periods)(void *pcm, void *parameters, unsigned *periods, int *direction); /* snd_pcm_hw_params_set_periods_near */
static long (*library_forward)(void *pcm, unsigned long frames);                                /* snd_pcm_forward */
static int (*library_files)(void *pcm, struct pollfd *files, unsigned room);                    /* snd_pcm_poll_descriptors */
static int state, long_ring; /* state: 1 the write below is in place, -1 it cannot be; long_ring: the streams are opened with eight periods */
static struct xz_block_ring rings[STREAMS]; /* the audio thread's; late and silent are read by the service */
static uint32_t unmoved;                    /* the write pointer could not be moved; atomic */
/* The first calls of a start, for the log: what the player asked and what came of it. Written by the thread that makes the
 * call, each line once; read by trace_thread later. */
#define TRACED 20u
struct traced { uint32_t at_ms; int32_t file, state, turn, result; uint32_t played, written, frames; };
static struct { struct traced line[TRACED]; uint32_t lines; } traces[STREAMS + 1u]; /* the last: the calls for the periods */
static uint32_t trace_ms(void)
{
    struct timespec t = {0, 0};
    xz_clock_gettime_compat(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static struct traced *trace(unsigned which)
{
    const uint32_t n = __atomic_load_n(&traces[which].lines, __ATOMIC_RELAXED);
    return n < TRACED ? &traces[which].line[n] : NULL;
}
static void traced(unsigned which) { __atomic_store_n(&traces[which].lines, traces[which].lines + 1u, __ATOMIC_RELEASE); }
static long (*player_write)(void *pcm, const void *sound, unsigned long frames);
static uint32_t waited, longest; /* the audio thread's; atomics */

static int look(void *context, uint32_t *played, uint32_t *written)
{
    struct pointers p;
    memset(&p, 0, sizeof p);
    p.flags = POINTERS_READ_ONLY;
    if (ioctl(*(const int *)context, PCM_POINTERS, &p) || p.s.status.state != PCM_RUNNING) return -1;
    *played = p.s.status.hardware;
    *written = p.c.control.application;
    return 0;
}
static int look_at_all(int file, int *state, uint32_t *played, uint32_t *written)
{
    struct pointers p;
    memset(&p, 0, sizeof p);
    p.flags = POINTERS_READ_ONLY;
    *state = -1;
    if (ioctl(file, PCM_POINTERS, &p)) return -1;
    *state = p.s.status.state;
    if (p.s.status.state != PCM_RUNNING && p.s.status.state != PCM_PREPARED) return -1;
    *played = p.s.status.hardware;
    *written = p.c.control.application;
    return 0;
}
static void nap(void *context, unsigned us)
{
    struct timespec t = {0, (long)us * 1000L};
    (void)context;
    nanosleep(&t, NULL);
}
static long write_in_turn(void *pcm, const void *sound, unsigned long frames)
{
    static const struct xz_block_ops ops = {look, nap};
    struct pollfd file = {-1, 0, 0};
    int (*const files)(void *, struct pollfd *, unsigned) = library_files ? library_files : snd_pcm_poll_descriptors;
    const int found = frames && files(pcm, &file, 1) == 1 && file.fd >= 0;
    const int place = found ? xz_block_ring_place(file.fd) : -1;
    const unsigned periods = place >= 0 ? __atomic_load_n(&known[place].periods, __ATOMIC_ACQUIRE) : 0u;
    if (periods > XZ_BLOCK_STOCK_PERIODS) {
        struct xz_block_ring *r = &rings[place];
        struct traced *line = trace((unsigned)place);
        uint32_t played = 0, written = 0;
        int state, turn = -1;
        long moved = 0;
        if (r->periods != periods) { r->periods = periods; r->seen = r->led = 0; }
        if (line) line->at_ms = trace_ms();
        if (!look_at_all(file.fd, &state, &played, &written)) switch (turn = xz_block_ring_turn(r, (uint32_t)frames, played, written)) {
        case XZ_BLOCK_AHEAD:
            if ((moved = library_forward(pcm, XZ_BLOCK_LEAD * frames)) != (long)(XZ_BLOCK_LEAD * frames)) __atomic_store_n(&unmoved, unmoved + 1u, __ATOMIC_RELAXED);
            break;
        case XZ_BLOCK_PAST:
            if ((moved = library_forward(pcm, frames)) != (long)frames) { __atomic_store_n(&unmoved, unmoved + 1u, __ATOMIC_RELAXED); turn = XZ_BLOCK_WRITE; }
            break;
        default: break;
        }
        const long result = turn == XZ_BLOCK_PAST ? (long)frames : player_write(pcm, sound, frames);
        if (line) {
            line->file = file.fd; line->state = state; line->turn = turn; line->played = played; line->written = written; line->frames = (uint32_t)frames;
            line->result = (int32_t)(turn == XZ_BLOCK_AHEAD ? moved : result);
            traced((unsigned)place);
        }
        return result;
    }
    /* A ring of two, or one not known yet: stock's, unless the streams are being opened long and the watch has not told yet. */
    if (found && frames == XZ_BLOCK_FRAMES && (periods || !long_ring)) {
        const unsigned naps = xz_block_order_wait(&ops, &file.fd);
        if (naps) {
            __atomic_store_n(&waited, waited + 1u, __ATOMIC_RELAXED);
            if (naps > longest) __atomic_store_n(&longest, naps, __ATOMIC_RELAXED);
        }
    }
    return player_write(pcm, sound, frames);
}
static int runtime_read(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    return xz_read_memory(address, out, n);
}
/* The player's call for the number of periods of a stream it opens. */
static int periods_of_ring(void *pcm, void *parameters, unsigned *periods, int *direction)
{
    struct pollfd file = {-1, 0, 0};
    struct traced *line = trace(STREAMS);
    const unsigned asked = *periods;
    *periods = xz_block_ring_periods(asked, 0);
    const int result = library_periods(pcm, parameters, periods, direction);
    /* Told before the stream runs. A refused number forgets it: then it is written as stock does until the watch has looked. */
    if (library_files(pcm, &file, 1) == 1 && file.fd >= 0) (void)xz_block_ring_known(file.fd, result < 0 ? 0u : *periods);
    if (line) {
        line->at_ms = trace_ms(); line->file = file.fd; line->state = (int32_t)asked; line->played = *periods; line->result = result;
        traced(STREAMS);
    }
    return result;
}
/* 5 and 20 s after the player's start, whatever else has come up by then: the first calls and how the kernel has the streams. */
static void *trace_thread(void *unused)
{
    static const char *const stream[] = {"pcm0p", "pcm1p", "pcm0c", "pcm1c"}, *const file[] = {"hw_params", "sw_params", "status"};
    char line[700], text[520];
    prctl(PR_SET_NAME, "xz-longring", 0, 0, 0);
    for (unsigned pass = 0; pass < 2; pass++) {
        struct timespec wait = {pass ? 15 : 5, 0};
        while (nanosleep(&wait, &wait)) {}
        for (unsigned i = 0, n; i < TRACED && i < (n = __atomic_load_n(&traces[STREAMS].lines, __ATOMIC_ACQUIRE)); i++) {
            const struct traced *c = &traces[STREAMS].line[i];
            snprintf(line, sizeof line, "LONG RING TRACE %us periods call %u: t %u ms file %d asked %d set %u result %d", pass ? 20u : 5u, i, (unsigned)c->at_ms, (int)c->file, (int)c->state, (unsigned)c->played, (int)c->result);
            xz_log(line);
        }
        for (unsigned s = 0; s < STREAMS; s++) for (unsigned i = 0, n; i < TRACED && i < (n = __atomic_load_n(&traces[s].lines, __ATOMIC_ACQUIRE)); i++) {
            const struct traced *c = &traces[s].line[i];
            snprintf(line, sizeof line, "LONG RING TRACE %us write %u of file %d: t %u ms state %d played %u written %u frames %u turn %d result %d", pass ? 20u : 5u, i, (int)c->file, (unsigned)c->at_ms,
                     (int)c->state, (unsigned)c->played, (unsigned)c->written, (unsigned)c->frames, (int)c->turn, (int)c->result);
            xz_log(line);
        }
        for (unsigned s = 0; s < 4; s++) for (unsigned f = 0; f < 3; f++) {
            char path[64];
            snprintf(path, sizeof path, "/proc/asound/card0/%s/sub0/%s", stream[s], file[f]);
            const int from = open(path, O_RDONLY | O_CLOEXEC);
            const ssize_t n = from < 0 ? -1 : read(from, text, sizeof text - 1);
            if (from >= 0) close(from);
            text[n > 0 ? n : 0] = 0;
            for (char *c = text; *c; c++) if (*c == '\n') *c = ';';
            snprintf(line, sizeof line, "LONG RING TRACE %us %s %s: %s", pass ? 20u : 5u, stream[s], file[f], n > 0 ? text : "(not there)");
            xz_log(line);
        }
        snprintf(line, sizeof line, "LONG RING TRACE %us pointer not moved %u times; now t %u ms", pass ? 20u : 5u, (unsigned)__atomic_load_n(&unmoved, __ATOMIC_RELAXED), (unsigned)trace_ms());
        xz_log(line);
    }
    return unused;
}
int xz_block_ring_start(void)
{
    uint32_t original;
    if (!access(XZ_BLOCK_LONG_OFF, F_OK)) return 1;
    pthread_t thread;
    if (state || xz126_block_ring_check(runtime_read, NULL) || xz126_block_order_check(runtime_read, NULL, &original) < 0) return -1;
    /* The write first, and by the library's own address: the player has not called it yet, and the first block is the one that counts. */
    long (*const write)(void *, const void *, unsigned long) = (long (*)(void *, const void *, unsigned long))xz_block_ring_library(LIBRARY, "snd_pcm_writei", PLAYER, PLAYER_END);
    library_periods = (int (*)(void *, void *, unsigned *, int *))xz_block_ring_library(LIBRARY, "snd_pcm_hw_params_set_periods_near", PLAYER, PLAYER_END);
    library_forward = (long (*)(void *, unsigned long))xz_block_ring_library(LIBRARY, "snd_pcm_forward", PLAYER, PLAYER_END);
    library_files = (int (*)(void *, struct pollfd *, unsigned))xz_block_ring_library(LIBRARY, "snd_pcm_poll_descriptors", PLAYER, PLAYER_END);
    if (!write || !library_periods || !library_forward || !library_files) { library_files = NULL; return -1; }
    player_write = write;
    long_ring = 1;
    if (!XZ_THREAD_CREATE(&thread, trace_thread, NULL)) pthread_detach(thread);
    __atomic_store_n((uint32_t *)(uintptr_t)IMPORT, (uint32_t)(uintptr_t)write_in_turn, __ATOMIC_SEQ_CST);
    __atomic_store_n((uint32_t *)(uintptr_t)IMPORT_PERIODS, (uint32_t)(uintptr_t)periods_of_ring, __ATOMIC_SEQ_CST);
    state = 1;
    return 0;
}
/* Once a minute, and only when there is something new: how late the interrupt of DECK 1/2 came. */
static void tell_late(void)
{
    static uint32_t told_late[XZ_BLOCK_LATE_MOST + 1u], told_silent, told_unmoved, calls;
    uint32_t late[XZ_BLOCK_LATE_MOST + 1u] = {0}, silent = 0, news = 0;
    char line[240];
    if (++calls % 60u) return;
    for (unsigned i = 0; i < STREAMS; i++) {
        for (unsigned n = 2; n <= XZ_BLOCK_LATE_MOST; n++) late[n] += __atomic_load_n(&rings[i].late[n], __ATOMIC_RELAXED);
        silent += __atomic_load_n(&rings[i].silent, __ATOMIC_RELAXED);
    }
    const uint32_t stuck = __atomic_load_n(&unmoved, __ATOMIC_RELAXED);
    for (unsigned n = 3; n <= XZ_BLOCK_LATE_MOST; n++) news += late[n] - told_late[n];
    if (!news && silent == told_silent && stuck == told_unmoved) return;
    int at = snprintf(line, sizeof line, "SOUND LATE: DECK 1/2 interrupts that counted 2 blocks at once so far %u", late[2]);
    for (unsigned n = 3; n <= XZ_BLOCK_LATE_MOST && at < (int)sizeof line; n++)
        at += snprintf(line + at, sizeof line - (size_t)at, ", %u%s %u", n, n == XZ_BLOCK_LATE_MOST ? "+" : "", late[n]);
    if (at < (int)sizeof line) at += snprintf(line + at, sizeof line - (size_t)at, " (3: about a block late, where a ring of two stops; 4 and more: it would have); blocks left out %u", silent);
    if (stuck && at < (int)sizeof line) snprintf(line + at, sizeof line - (size_t)at, "; THE WRITE POINTER COULD NOT BE MOVED %u times: DECK 1/2 may play 8.7 ms late", stuck);
    xz_log(line);
    memcpy(told_late, late, sizeof told_late);
    told_silent = silent;
    told_unmoved = stuck;
}
void xz_block_order_service(void)
{
    static uint32_t told;
    static int said;
    if (long_ring && !said) { said = 1; xz_log("BLOCK ORDER in place: DECK 1/2 are opened with a ring of 8 blocks; a late interrupt does not stop them"); }
    if (long_ring) tell_late();
    if (state < 0) return;
    if (!state) {
        uint32_t original;
        state = snd_pcm_poll_descriptors ? xz126_block_order_check(runtime_read, NULL, &original) : -1;
        if (state < 0) xz_log("BLOCK ORDER not used: another firmware; a block of DECK 1/2 may be lost to silence");
        if (state <= 0) return;
        player_write = (long (*)(void *, const void *, unsigned long))(uintptr_t)original;
        __atomic_store_n((uint32_t *)(uintptr_t)IMPORT, (uint32_t)(uintptr_t)write_in_turn, __ATOMIC_SEQ_CST);
        xz_log("BLOCK ORDER in place: DECK 1/2 write a block when the one before it there has been counted");
        return;
    }
    const uint32_t most = __atomic_load_n(&longest, __ATOMIC_RELAXED);
    if (most <= told) return;
    char line[160];
    snprintf(line, sizeof line, "BLOCK ORDER: %u blocks waited for their place so far, the longest %u naps%s",
             __atomic_load_n(&waited, __ATOMIC_RELAXED), most, most >= XZ_BLOCK_NAPS ? "; not every one got it" : "");
    xz_log(line);
    told = most;
}
#endif
