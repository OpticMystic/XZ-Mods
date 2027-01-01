/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "sound_watch.h"
#include "runtime.h"
#include "xz_thread.h"
#include <stdio.h>
#include <string.h>

/* Decks 1 and 2, the mixer and MASTER REC all live on three linked ALSA streams of card 0 (master and headphones out,
 * mixer in), each with two periods of 64 frames that the i.MX6's DMA engine goes round and round. The kernel (3.0.101,
 * sdma_int_handler) gives a played period back to the engine in the interrupt that follows it, on core 3 (the unit sets
 * that itself at power-on). When that interrupt is held up for 3 ms, the engine finds no period of its own and that
 * channel stops, for good: nobody in the kernel starts it again. Stock turned ALSA's own check for this off
 * (stop_threshold = boundary). Its audio thread waits ten seconds in snd_pcm_readi, gets an error, and calls
 * snd_pcm_readi again, for ever: no sound until the unit is switched off, while the screen and decks 3 and 4 go on.
 *
 * Seen on a unit on 2026-12-28, 218 s into a recording of a four-deck mix, as a track was loaded.
 *
 * So this thread looks at each stream's hardware pointer (an ioctl that only reads). One that is RUNNING and has not
 * moved for 8 ms has stopped (until 2026-12-29 it waited 40 ms, all of them silence). All are then dropped, which sends
 * the audio thread out of its wait, set up with the parameters they had, and prepared: the state in which stock's own start
 * (ALSAThread::open) leaves them. The audio thread's next snd_pcm_readi starts them.
 *
 * Set up, not only prepared: this kernel's snd_imx_pcm_prepare does nothing, and only snd_imx_pcm_hw_params puts a DMA
 * channel back to the start of its ring (sdma_prep_dma_cyclic). Until 2026-12-29 the channels went on in the middle of
 * the block where they had been stopped while ALSA counted from the start: the outputs' blocks then ended anywhere from
 * 0 to 1.4 ms after the input's, and DECK 1/2 lost up to every second block for as long as the unit was on (unit: 214
 * holes in 14 s; block_order.c is why).
 *
 * Since block_order.c opens the streams with eight periods a pointer that stands for 10 ms can be an interrupt that is late,
 * with the engine still going round: so each stream is given the length of its own ring and 3 ms before it counts as stopped,
 * and is set up again with the periods it had. */
uint32_t xz_sound_watch_still_ms(unsigned periods, unsigned block, unsigned rate)
{
    const uint32_t ring = rate ? (uint32_t)(((uint64_t)periods * block * 1000u + rate - 1u) / rate) : 0u;
    return ring + 3u > XZ_SOUND_STILL_MS ? ring + 3u : XZ_SOUND_STILL_MS;
}
unsigned xz_sound_watch_find(struct xz_sound_watch *w, const struct xz_sound_ops *ops, void *context)
{
    /* The player opens its streams one after the other, sets each up, and starts them together at the end. Whoever looks
     * in between sees some of them, or one that has no parameters yet, and what is found is kept for as long as the player
     * runs: a stream that is missing could stop for good, one without parameters would crackle after a restart. So they
     * count once all of them run, and are then looked up again, for the start may have come after the first look. */
    for (unsigned pass = 0; pass < 2; pass++) {
        w->streams = ops->find(context);
        for (unsigned i = 0; i < w->streams; i++) {
            int state;
            uint32_t pointer;
            if (ops->look(context, i, &state, &pointer) || state != XZ_SOUND_RUNNING) return w->streams = 0;
        }
    }
    return w->streams;
}
int xz_sound_watch_look(struct xz_sound_watch *w, const struct xz_sound_ops *ops, void *context, uint32_t now, uint32_t *still_ms)
{
    int stopped = -1, prepared = 0, running = 0;
    *still_ms = 0;
    for (unsigned i = 0; i < w->streams; i++) {
        int state;
        uint32_t pointer;
        if (ops->look(context, i, &state, &pointer)) return -1;
        if (state != XZ_SOUND_RUNNING) {
            w->stream[i].seen = 0;
            prepared += state == XZ_SOUND_PREPARED || state == XZ_SOUND_SETUP || state == XZ_SOUND_OPEN;
            continue;
        }
        running++;
        if (!w->stream[i].seen || pointer != w->stream[i].pointer) {
            w->stream[i].seen = 1;
            w->stream[i].pointer = pointer;
            w->stream[i].moved_at = now;
        } else if (now - w->stream[i].moved_at >= (w->stream[i].still_ms ? w->stream[i].still_ms : XZ_SOUND_STILL_MS) && now - w->stream[i].moved_at > *still_ms) {
            *still_ms = now - w->stream[i].moved_at;
            stopped = (int)i;
        }
    }
    if (running && stopped < 0 && !prepared) w->starting = 0;
    /* Prepared by this watch, and the audio thread did not start them: it did not see the drop. Once more. */
    if (stopped < 0 && w->starting && prepared && now - w->started_at >= XZ_SOUND_START_MS) {
        *still_ms = now - w->started_at;
        stopped = 0;
    }
    if (stopped < 0) return 0;
    /* The streams are linked: what is done to one is done to all, and each is asked for its state first. That matters for
     * the second step: the audio thread starts them at once, and a prepare that is under way then would leave streams
     * that run marked as prepared, with the audio thread asleep. */
    for (unsigned i = 0; i < w->streams; i++) {
        int state;
        uint32_t pointer;
        if (!ops->look(context, i, &state, &pointer) && state != XZ_SOUND_SETUP) (void)ops->drop(context, i);
        w->stream[i].seen = 0;
    }
    ops->nap(context, 1); /* the audio thread (FIFO 99, on its own core) leaves its wait; prepared sooner, it would wait on */
    for (unsigned i = 0; i < w->streams; i++) {
        int state;
        uint32_t pointer;
        /* OPEN: the kernel refused its parameters the last time. No linked stream can be prepared before it has them. */
        if (!ops->look(context, i, &state, &pointer) && (state == XZ_SOUND_SETUP || state == XZ_SOUND_OPEN)) (void)ops->renew(context, i);
    }
    for (unsigned i = 0; i < w->streams; i++) {
        int state;
        uint32_t pointer;
        if (!ops->look(context, i, &state, &pointer) && state == XZ_SOUND_SETUP) (void)ops->prepare(context, i);
    }
    w->started_at = now;
    w->starting = 1;
    w->restarts++;
    return 1 + stopped;
}
#ifndef XZ_SOUND_WATCH_NO_RUNTIME
#include "block_order.h"
#include "clock_compat.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* sound/asound.h of Linux 3.0 for 32-bit ARM. Without HWSYNC the call changes nothing. */
struct pointers {
    uint32_t flags;
    union { struct { int32_t state, pad; uint32_t hardware; int32_t stamp[2], suspended; } status; uint8_t room[64]; } s;
    union { struct { uint32_t application, least; } control; uint8_t room[64]; } c;
};
_Static_assert(sizeof(struct pointers) == 132, "snd_pcm_sync_ptr");
#define POINTERS_READ_ONLY 6u /* SNDRV_PCM_SYNC_PTR_APPL | SNDRV_PCM_SYNC_PTR_AVAIL_MIN: tell both, set neither */
#define PCM_PREPARE _IO('A', 0x40)
#define PCM_DROP _IO('A', 0x43)
#define PCM_POINTERS _IOWR('A', 0x23, struct pointers)
struct hardware { /* snd_pcm_hw_params */
    uint32_t flags, mask[3][8], more_masks[5][8];
    struct { uint32_t least, most, kind; } range[12], more_ranges[9];
    uint32_t asked, changed, info, bits, rate_over, rate_under, fifo;
    uint8_t room[64];
};
struct software { /* snd_pcm_sw_params */
    int32_t stamps;
    uint32_t step, sleep, avail_min, align, start, stop, silence_from, silence, boundary;
    uint8_t room[64];
};
_Static_assert(sizeof(struct hardware) == 604 && sizeof(struct software) == 104, "snd_pcm_hw_params and snd_pcm_sw_params");
#define PCM_HARDWARE _IOWR('A', 0x11, struct hardware)
#define PCM_HARDWARE_FREE _IO('A', 0x12)
#define PCM_SOFTWARE _IOWR('A', 0x13, struct software)
enum { ACCESS, FORMAT, SUBFORMAT }; /* masks */
enum { CHANNELS = 2, RATE = 3, PERIOD = 5, PERIODS = 7, RANGES = 12 }; /* ranges, from SNDRV_PCM_HW_PARAM_SAMPLE_BITS on */

static struct { int file; unsigned known; char name[16]; struct software software; } open_stream[XZ_SOUND_STREAMS]; /* known: the periods it was set up with, 0 not as expected */

static uint32_t clock_ms(void)
{
    struct timespec t = {0, 0};
    xz_clock_gettime_compat(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static void nap(void *context, unsigned ms)
{
    struct timespec t = {0, (long)ms * 1000000L};
    (void)context;
    nanosleep(&t, NULL);
}
static int look(void *context, unsigned i, int *state, uint32_t *pointer)
{
    struct pointers p;
    (void)context;
    memset(&p, 0, sizeof p);
    p.flags = POINTERS_READ_ONLY;
    if (ioctl(open_stream[i].file, PCM_POINTERS, &p)) return -1;
    *state = p.s.status.state;
    *pointer = p.s.status.hardware;
    return 0;
}
static int drop(void *context, unsigned i) { (void)context; return ioctl(open_stream[i].file, PCM_DROP); }
static int prepare(void *context, unsigned i) { (void)context; return ioctl(open_stream[i].file, PCM_PREPARE); }
/* As ALSADevice::setParameters does: the same parameters again. */
static int renew(void *context, unsigned i)
{
    const int file = open_stream[i].file;
    if (!open_stream[i].known) return -1; /* prepared as it is */
    if (ioctl(file, PCM_HARDWARE_FREE) && errno != EBADFD) return -1; /* EBADFD: it has none, a renewal before this one failed */
    for (unsigned attempt = 0; attempt < 20; attempt++) { /* without them there is no sound at all */
        const struct { unsigned range, value; } set[] = {{CHANNELS, 2}, {RATE, 44100}, {PERIOD, 64}, {PERIODS, open_stream[i].known}};
        struct hardware h;
        struct software s = open_stream[i].software;
        memset(&h, 0, sizeof h);
        memset(h.mask, 0xff, sizeof h.mask);
        memset(h.mask[ACCESS], 0, sizeof h.mask[ACCESS]);
        memset(h.mask[FORMAT], 0, sizeof h.mask[FORMAT]);
        h.mask[ACCESS][0] = 1u << 3; /* RW_INTERLEAVED */
        h.mask[FORMAT][0] = 1u << 6; /* S24_LE */
        for (unsigned k = 0; k < RANGES; k++) h.range[k].most = UINT32_MAX;
        for (unsigned k = 0; k < sizeof set / sizeof set[0]; k++) {
            h.range[set[k].range].least = h.range[set[k].range].most = set[k].value;
            h.range[set[k].range].kind = 4u; /* a whole number */
        }
        h.asked = UINT32_MAX;
        if (!ioctl(file, PCM_HARDWARE, &h) && !ioctl(file, PCM_SOFTWARE, &s)) return 0;
        if (attempt == 19) xz_log("SOUND WATCH could not set a stream up again");
        nap(context, 5);
    }
    return -1;
}
static int text_of(const char *stream, const char *file, char *text, size_t size)
{
    char path[64];
    /* pcmC0D1p -> card0/pcm1p */
    snprintf(path, sizeof path, "/proc/asound/card%c/pcm%c%c/sub0/%s", stream[4], stream[6], stream[7], file);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, text, size - 1);
    close(fd);
    text[n > 0 ? n : 0] = 0;
    return n > 0 ? 0 : -1;
}
static int number_of(const char *text, const char *key, uint32_t *value)
{
    const char *at = strstr(text, key);
    if (!at) return -1;
    *value = (uint32_t)strtoul(at + strlen(key), NULL, 10);
    return 0;
}
/* The periods of a stream that is set up as stock does it, in a ring of 2 to 255 of them, and its software parameters are kept; else 0. */
static unsigned set_up_of(const char *stream, struct software *s)
{
    char text[512];
    uint32_t ring = 0;
    if (strlen(stream) != 8 || text_of(stream, "hw_params", text, sizeof text) || !strstr(text, "access: RW_INTERLEAVED\n") ||
        !strstr(text, "format: S24_LE\n") || !strstr(text, "channels: 2\n") || !strstr(text, "rate: 44100 ") ||
        !strstr(text, "period_size: 64\n") || number_of(text, "buffer_size: ", &ring) || ring % 64u || ring < 128u || ring > 255u * 64u) return 0;
    memset(s, 0, sizeof *s);
    if (text_of(stream, "sw_params", text, sizeof text) || number_of(text, "period_step: ", &s->step) ||
        number_of(text, "avail_min: ", &s->avail_min) || number_of(text, "start_threshold: ", &s->start) ||
        number_of(text, "stop_threshold: ", &s->stop) || number_of(text, "silence_threshold: ", &s->silence_from) ||
        number_of(text, "silence_size: ", &s->silence) || number_of(text, "boundary: ", &s->boundary)) return 0;
    s->stamps = !strstr(text, "tstamp_mode: NONE");
    s->align = 1;
    return s->step && s->avail_min && s->boundary ? ring / 64u : 0u;
}

/* The player's own open streams of card 0. */
static unsigned find_streams(void *context)
{
    (void)context;
    unsigned n = 0;
    DIR *files = opendir("/proc/self/fd");
    if (!files) return 0;
    for (struct dirent *e; n < XZ_SOUND_STREAMS && (e = readdir(files));) {
        char path[48], to[64];
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        snprintf(path, sizeof path, "/proc/self/fd/%.10s", e->d_name);
        ssize_t length = readlink(path, to, sizeof to - 1);
        if (length <= 0) continue;
        to[length] = 0;
        if (strncmp(to, "/dev/snd/pcmC0D", 15)) continue;
        open_stream[n].file = atoi(e->d_name);
        snprintf(open_stream[n].name, sizeof open_stream[n].name, "%.15s", to + 9);
        open_stream[n].known = set_up_of(open_stream[n].name, &open_stream[n].software);
        n++;
    }
    closedir(files);
    return n;
}
static void *watch(void *unused)
{
    static const struct xz_sound_ops ops = {find_streams, look, drop, renew, prepare, nap};
    struct sched_param priority = {.sched_priority = 62}; /* below what moves the sound, above what loads the stick */
    unsigned long cores = 5ul; /* 0 and 2; see xz_thread.c */
    struct xz_sound_watch w;
    char line[200];
    int told = 0;
    unsigned most = 0;
    memset(&w, 0, sizeof w);
    prctl(PR_SET_NAME, "xz-soundwatch", 0, 0, 0);
    (void)syscall(SYS_sched_setaffinity, 0, sizeof cores, &cores);
    (void)syscall(SYS_sched_setscheduler, 0, SCHED_FIFO, &priority);
    for (;;) {
        uint32_t still, now;
        int result;
        if (!w.streams) {
            if (xz_sound_watch_find(&w, &ops, NULL) && !told) {
                told = 1;
                unsigned known = 0;
                for (unsigned i = 0; i < w.streams; i++) known += open_stream[i].known != 0;
                if (w.streams) most = 0;
                for (unsigned i = 0; i < w.streams; i++) if (open_stream[i].known > most) most = open_stream[i].known;
                snprintf(line, sizeof line, "SOUND WATCH on %u streams, first %s; %u set up as expected, in rings of up to %u periods", w.streams, open_stream[0].name, known, most);
                xz_log(line);
            }
            if (!w.streams) { nap(NULL, 900); continue; }
            for (unsigned i = 0; i < w.streams; i++) { /* found anew: also after the player opened them again */
                w.stream[i].still_ms = open_stream[i].known ? xz_sound_watch_still_ms(open_stream[i].known, 64u, 44100u) : 0u;
                if (open_stream[i].known) (void)xz_block_ring_known(open_stream[i].file, open_stream[i].known);
            }
        }
        now = clock_ms();
        result = xz_sound_watch_look(&w, &ops, NULL, now, &still);
        if (result < 0) { memset(w.stream, 0, sizeof w.stream); w.streams = 0; w.starting = 0; nap(NULL, 900); continue; }
        if (result > 0) {
            snprintf(line, sizeof line, "SOUND RESTARTED: %s had stood still for %u ms (its DMA channel had stopped); decks 1 and 2 were silent that long, restart %u",
                     open_stream[result - 1].name, (unsigned)still, w.restarts);
            if (w.restarts <= 20u || !(w.restarts % 100u)) xz_log(line);
            if (w.restarts > 20u) nap(NULL, 900); /* it does not help: no more than once a second */
        }
        nap(NULL, XZ_SOUND_LOOK_MS);
    }
    return unused;
}
void xz_sound_watch_service(void)
{
    static int done;
    pthread_t thread;
    if (done) return;
    done = 1;
    if (XZ_THREAD_CREATE(&thread, watch, NULL)) { xz_log("SOUND WATCH could not start its thread"); return; }
    pthread_detach(thread);
}
#endif
