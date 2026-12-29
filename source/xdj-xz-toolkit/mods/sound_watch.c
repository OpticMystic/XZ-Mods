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
 * moved for 8 ms has stopped (until 2026-12-29 it waited 40 ms, all of them silence). All are then dropped, which sends the audio thread out of its wait, and prepared: the
 * state in which stock's own start (ALSAThread::open) leaves them. The audio thread's next snd_pcm_readi starts them. */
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
            prepared += state == XZ_SOUND_PREPARED || state == XZ_SOUND_SETUP;
            continue;
        }
        running++;
        if (!w->stream[i].seen || pointer != w->stream[i].pointer) {
            w->stream[i].seen = 1;
            w->stream[i].pointer = pointer;
            w->stream[i].moved_at = now;
        } else if (now - w->stream[i].moved_at >= XZ_SOUND_STILL_MS && now - w->stream[i].moved_at > *still_ms) {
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
        if (!ops->look(context, i, &state, &pointer) && state == XZ_SOUND_SETUP) (void)ops->prepare(context, i);
    }
    w->started_at = now;
    w->starting = 1;
    w->restarts++;
    return 1 + stopped;
}
#ifndef XZ_SOUND_WATCH_NO_RUNTIME
#include "clock_compat.h"
#include <dirent.h>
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

static struct { int file; char name[16]; } open_stream[XZ_SOUND_STREAMS];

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

/* The player's own open streams of card 0. */
static unsigned find_streams(void)
{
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
        n++;
    }
    closedir(files);
    return n;
}
static void *watch(void *unused)
{
    static const struct xz_sound_ops ops = {look, drop, prepare, nap};
    struct sched_param priority = {.sched_priority = 62}; /* below what moves the sound, above what loads the stick */
    unsigned long cores = 5ul; /* 0 and 2; see xz_thread.c */
    struct xz_sound_watch w;
    char line[200];
    int told = 0;
    memset(&w, 0, sizeof w);
    prctl(PR_SET_NAME, "xz-soundwatch", 0, 0, 0);
    (void)syscall(SYS_sched_setaffinity, 0, sizeof cores, &cores);
    (void)syscall(SYS_sched_setscheduler, 0, SCHED_FIFO, &priority);
    for (;;) {
        uint32_t still, now;
        int result;
        if (!w.streams) {
            w.streams = find_streams();
            if (w.streams && !told) {
                told = 1;
                snprintf(line, sizeof line, "SOUND WATCH on %u streams, first %s", w.streams, open_stream[0].name);
                xz_log(line);
            }
            if (!w.streams) { nap(NULL, 900); continue; }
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
