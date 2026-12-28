/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64 /* 32-bit player: a recording near 2 GiB, and inode numbers of any size */
#include "rec_flush.h"
#include "recorder_state.h"
#include "runtime.h"
#include "xz_thread.h"
#pragma weak xz_recorder_state
#pragma weak xz_recorder_lapped
extern void xz_shell_runtime_notice(const char *text) __attribute__((weak));
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* What a power cut takes from a recording.
 *
 * The player's recorder calls fsync only when a recording stops and at its split after three hours. In between, the
 * audio, the file's length in its folder and the allocation table reach the stick when the kernel's timer writes them:
 * data older than 30 s, looked at every 5 s (linux 3.0.101 defaults; the unit changes neither). A FAT32 stick is
 * mounted with "flush", which acts when a file is closed. So a power cut takes up to about 35 s from the end of a
 * recording. On an exFAT stick the unit's driver (mount.exfat-fuse 1.3.0) writes a file's length and chain to the
 * folder at fsync or close only.
 *
 * So while MASTER REC runs, a thread of normal priority opens the file being recorded read-only, calls fsync and closes
 * it again, every ten seconds. The audio is not touched by it: the audio thread copies into the recorder's ring
 * (22.7 s) and never into the file; the recorder's own write waits for the file's lock while a flush runs, and the ring
 * takes that up. No handle is kept between flushes, so USB STOP, the stop of a recording and the rename at the split
 * wait for one flush at most. A flush that takes more than 3 s shows a slow stick: from then on that recording is
 * flushed every 30 s. One thread does them one after the other: a flush never begins while one still runs.
 * /dev/shm/xz-rec-flush.off turns it off (looked at before every flush). */
int xz_rec_flush_due(struct xz_rec_flush *f, int recording, uint32_t generation, uint32_t now_ms, int *ended,
                     struct xz_rec_flush_summary *summary)
{
    if (ended) *ended = 0;
    if (f->recording && (!recording || generation != f->generation)) {
        if (ended) *ended = 1;
        if (summary) *summary = (struct xz_rec_flush_summary){f->flushes, f->failed, f->longest_ms, f->slow};
        f->recording = 0;
    }
    if (!recording) return 0;
    if (!f->recording) {
        *f = (struct xz_rec_flush){.recording = 1, .generation = generation, .next_ms = now_ms + XZ_REC_FLUSH_EVERY_MS};
        return 0;
    }
    return (int32_t)(now_ms - f->next_ms) >= 0;
}
int xz_rec_flush_done(struct xz_rec_flush *f, int result, uint32_t took_ms, uint32_t now_ms)
{
    int first_slow = 0;
    if (result) f->failed++; else f->flushes++;
    if (took_ms > f->longest_ms) f->longest_ms = took_ms;
    if (took_ms > XZ_REC_FLUSH_SLOW_MS && !f->slow++) first_slow = 1;
    /* From the end of this flush, not from when it was due: a slow stick is not asked again at once. */
    f->next_ms = now_ms + (f->slow ? XZ_REC_FLUSH_SLOW_EVERY_MS : XZ_REC_FLUSH_EVERY_MS);
    return first_slow;
}
int xz_rec_lap_tell(struct xz_rec_lap_told *told, uint32_t generation, uint32_t times)
{
    if (told->generation != generation) { told->generation = generation; told->times = 0; }
    if (times <= told->times) return 0;
    told->times = times;
    return 1;
}
int xz_rec_flush_path(const char *final_name, char *out, unsigned long size)
{
    const char *slash = final_name ? strrchr(final_name, '/') : NULL;
    if (!slash || slash == final_name) return -1;
    int n = snprintf(out, size, "%.*s/RECTMP.WAV", (int)(slash - final_name), final_name);
    return n > 0 && (unsigned long)n < size ? 0 : -1;
}
int xz_rec_flush_file(const char *path)
{
    /* Read-only is enough for fsync, and nothing of the file can be changed through it. Not a link, not a device. */
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC), result = 0;
    struct stat is;
    if (fd < 0) return -errno;
    if (fstat(fd, &is)) result = -errno;
    else if (!S_ISREG(is.st_mode)) result = -EINVAL;
    else if (fsync(fd)) result = -errno;
    close(fd);
    return result;
}
#ifndef XZ_REC_FLUSH_NO_RUNTIME
#ifndef XZ_REC_FLUSH_OFF
#define XZ_REC_FLUSH_OFF "/dev/shm/xz-rec-flush.off"
#endif
static uint32_t clock_ms(void)
{
    struct timespec t = {0, 0};
    syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t); /* glibc 2.13 keeps clock_gettime in librt */
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static void *flusher(void *unused)
{
    struct xz_rec_flush state = {0};
    struct xz_rec_flush_summary summary;
    char path[300], line[200];
    int was_off = 0;
    (void)unused;
    for (;;) {
        struct timespec nap = {0, 500000000};
        struct xz_recorder_state rec;
        int ended, known = xz_recorder_state && !xz_recorder_state(&rec) && rec.known;
        int recording = known && rec.recording && rec.file[0];
        int due = xz_rec_flush_due(&state, recording, recording ? rec.generation : 0, clock_ms(), &ended, &summary);
        if (ended && (summary.flushes || summary.failed)) {
            snprintf(line, sizeof line, "MASTER REC flush: %u times in that recording, %u failed, the longest took %u ms%s",
                     (unsigned)summary.flushes, (unsigned)summary.failed, (unsigned)summary.longest_ms,
                     summary.slow ? "; the stick was slow, so every 30 s" : "");
            xz_log(line);
        }
        if (due) {
            int off = !access(XZ_REC_FLUSH_OFF, F_OK);
            if (off != was_off) xz_log(off ? "MASTER REC flush: off (" XZ_REC_FLUSH_OFF ")" : "MASTER REC flush: on again");
            was_off = off;
            uint32_t began = clock_ms();
            int result = 0;
            if (!off && !xz_rec_flush_path(rec.file, path, sizeof path)) result = xz_rec_flush_file(path);
            uint32_t now = clock_ms();
            if (off) state.next_ms = now + XZ_REC_FLUSH_EVERY_MS;
            else if (xz_rec_flush_done(&state, result, now - began, now)) {
                snprintf(line, sizeof line, "MASTER REC flush: one took %u ms; this stick is slow, from now every 30 s", (unsigned)(now - began));
                xz_log(line);
            }
        }
        nanosleep(&nap, NULL);
    }
    return NULL;
}
/* A write to the stick that stood still for longer than the recorder's ring holds: the player goes on as if nothing had
   happened, and the file has a stretch of audio missing and out of order from there. It cannot be put right; the DJ
   must know. Looked at here, on the service's tick, by a thread that never touches a stick: in just that case the
   flusher's own fsync stands still with the recorder's write, for as long as it lasts. */
static void watch_ring(void)
{
    static struct xz_rec_lap_told told;
    struct xz_recorder_state rec;
    char line[200];
    if (!xz_recorder_state || !xz_recorder_lapped || xz_recorder_state(&rec) || !rec.known || !rec.recording) return;
    uint32_t at = 0, times = xz_recorder_lapped(rec.generation, &at);
    if (!xz_rec_lap_tell(&told, rec.generation, times)) return;
    snprintf(line, sizeof line, "MASTER REC: the stick was too slow for the recording: a write stood still for more than 22 s and audio "
             "is lost (time %u, about %02u:%02u:%02u into the file)", (unsigned)times, (unsigned)(at / 3600000u), (unsigned)(at / 60000u % 60u), (unsigned)(at / 1000u % 60u));
    xz_log(line);
    if (xz_shell_runtime_notice) xz_shell_runtime_notice("RECORDING: USB STICK TOO SLOW");
}
void xz_rec_flush_service(void)
{
    static int started;
    pthread_t thread;
    watch_ring();
    if (started) return;
    started = 1; /* once: when no thread can be had now, recordings are as safe as the player alone makes them */
    if (XZ_WORKER_CREATE(&thread, flusher, NULL)) xz_log("MASTER REC flush: no thread; recordings are not flushed");
    else { pthread_detach(thread); xz_log("MASTER REC flush: every 10 s while it records"); }
}
#endif
