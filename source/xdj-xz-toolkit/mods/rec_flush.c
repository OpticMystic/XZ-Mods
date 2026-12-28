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
#include <sys/vfs.h>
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
 * /dev/shm/xz-rec-flush.off turns it off (looked at before every flush).
 *
 * What a flush costs the decks. fsync hands the stick everything the recorder wrote since the last one, 1.7 MiB after ten
 * seconds. The stick's driver takes one command at a time, 120 KiB at most, and the queue in front of it is a plain line
 * ("noop") where a read waits for every write that came before it. So each flush of 1.1 to 3.5 s (unit, 2026-12-28) was a
 * wall for all readers of that stick, and decks that had just jumped were without stems for as long. The kernel's own
 * timer does the same with 30 s of recording at once.
 * So the recording is written out as it grows (xz_rec_pace_file): a piece of 64 KiB, waited for before the next, so at most one
 * write stands in front of a read, and the flush finds only the end, the header and the tables. Left alone until the flush:
 * the first page, which the recorder rewrites with every write, and the piece it is still filling, because a write to a
 * page on its way to the stick waits for it.
 *
 * While a playing deck has no stems at its playhead (just after a jump) it has the stick to itself: no piece and no flush
 * begins, for three seconds at most between two flushes. The audio waits in memory, not in the recorder's ring.
 * What a power cut takes at worst: the ten seconds between two flushes, three that a flush may come late, and the flush
 * that was under way: about 15 s; on a stick that is slow at it 30 instead of ten, about 35 s. */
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
int xz_rec_pace_next(struct xz_rec_pace *p, uint64_t size, uint64_t *from, uint32_t *bytes)
{
    const uint64_t whole = size / XZ_REC_PIECE * XZ_REC_PIECE;
    if (size < p->done) p->done = 0; /* the next file has the name already */
    p->left = whole - p->done;
    if (!p->left) return 0;
    *from = p->done ? p->done : 4096u;
    *bytes = (uint32_t)(p->done + XZ_REC_PIECE - *from);
    return 1;
}
#ifndef XZ_REC_RANGE
/* sync_file_range by its number: glibc 2.13 has no version of it that a library for 2.4 may use. ARM has the flags second, so
   that both offsets lie in register pairs. Writes the pages out and waits for them; the tables stay for the flush. */
static int range_out(int fd, uint64_t from, uint32_t bytes)
{
    const unsigned flags = 1u | 2u | 4u; /* WAIT_BEFORE, WRITE, WAIT_AFTER */
#if defined(__arm__)
    return syscall(341, fd, flags, (uint32_t)from, (uint32_t)(from >> 32), bytes, 0u) ? -errno : 0;
#else
    return sync_file_range(fd, (off_t)from, (off_t)bytes, flags) ? -errno : 0;
#endif
}
#define XZ_REC_RANGE range_out
#endif
#ifndef XZ_REC_FS
static long file_system(int fd) { struct statfs s; return fstatfs(fd, &s) ? 0 : (long)s.f_type; }
#define XZ_REC_FS file_system
#endif
uint32_t xz_rec_pace_rest(const struct xz_rec_pace *p, uint32_t took_ms)
{
    if (!p->left) return XZ_REC_PIECE_LOOK_MS;
    if (p->left >= XZ_REC_PIECE_BEHIND) return 0;
    return took_ms < XZ_REC_PIECE_REST_MS ? took_ms : XZ_REC_PIECE_REST_MS; /* the readers have half of the stick */
}
int xz_rec_hold(struct xz_rec_pace *p, int wanted, uint32_t now_ms)
{
    if (p->holding) p->held_ms += now_ms - p->looked_ms;
    p->looked_ms = now_ms;
    return p->holding = wanted && p->held_ms < XZ_REC_HOLD_MS;
}
void xz_rec_held(struct xz_rec_pace *p)
{
    p->held_ms = 0;
    p->holding = 0;
}
int xz_rec_flush_now(const struct xz_rec_flush *f, const struct xz_rec_pace *p, int hold, uint32_t now_ms)
{
    if (now_ms - f->next_ms >= XZ_REC_FLUSH_LATE_MS) return 1;
    return !hold && (p->off || !p->left);
}
int xz_rec_pace_file(const char *path, struct xz_rec_pace *p)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC), result = 0;
    struct stat is;
    uint64_t from;
    uint32_t bytes;
    if (fd < 0) return -errno;
    /* An exFAT stick (FUSE): its helper has every write at once, nothing waits here to be written. */
    if (fstat(fd, &is)) result = -errno;
    else if (!S_ISREG(is.st_mode)) result = -EINVAL;
    else if (XZ_REC_FS(fd) == 0x65735546) result = -EOPNOTSUPP;
    else if (xz_rec_pace_next(p, (uint64_t)is.st_size, &from, &bytes)) {
        result = XZ_REC_RANGE(fd, from, bytes);
        if (!result) { p->done = from + bytes; p->left -= XZ_REC_PIECE; p->pieces++; result = 1; }
    }
    close(fd);
    return result;
}
#ifndef XZ_REC_FLUSH_NO_RUNTIME
#ifndef XZ_REC_FLUSH_OFF
#define XZ_REC_FLUSH_OFF "/dev/shm/xz-rec-flush.off"
#endif
extern int xz_oc_stems_out(void) __attribute__((weak)); /* audio/overcue.h */
static uint32_t clock_ms(void)
{
    struct timespec t = {0, 0};
    syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t); /* glibc 2.13 keeps clock_gettime in librt */
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static int behind; /* atomic */
int xz_rec_behind(void) { return __atomic_load_n(&behind, __ATOMIC_RELAXED); }
static void nap_ms(uint32_t ms)
{
    struct timespec nap = {ms / 1000u, (long)(ms % 1000u) * 1000000l};
    nanosleep(&nap, NULL);
}
/* One piece, and how long to rest before the next look (ms). */
static uint32_t pace(struct xz_rec_pace *p, const char *path)
{
    char line[100];
    const uint32_t began = clock_ms();
    const int result = xz_rec_pace_file(path, p);
    const uint32_t took = clock_ms() - began;
    if (result < 0 && result != -ENOENT) { /* ENOENT: between two files */
        p->off = 1; /* the flush does it all, and says what is wrong with the file */
        snprintf(line, sizeof line, "MASTER REC flush: not in pieces for this file (%d)", result);
        xz_log(line);
    }
    if (result <= 0) return XZ_REC_PIECE_LOOK_MS;
    if (took > p->longest_ms) p->longest_ms = took;
    return xz_rec_pace_rest(p, took);
}
static void *flusher(void *unused)
{
    struct xz_rec_flush state = {0};
    struct xz_rec_pace pieces = {0};
    struct xz_rec_flush_summary summary;
    char path[300], line[256];
    int was_off = 0;
    (void)unused;
    for (;;) {
        struct xz_recorder_state rec;
        int ended, known = xz_recorder_state && !xz_recorder_state(&rec) && rec.known;
        int recording = known && rec.recording && rec.file[0];
        int due = xz_rec_flush_due(&state, recording, recording ? rec.generation : 0, clock_ms(), &ended, &summary);
        if (ended && (summary.flushes || summary.failed)) {
            snprintf(line, sizeof line, "MASTER REC flush: %u times in that recording, %u failed, the longest took %u ms; %u pieces, the longest %u ms%s",
                     (unsigned)summary.flushes, (unsigned)summary.failed, (unsigned)summary.longest_ms,
                     (unsigned)pieces.pieces, (unsigned)pieces.longest_ms, summary.slow ? "; the stick was slow, so every 30 s" : "");
            xz_log(line);
        }
        const int off = recording && !access(XZ_REC_FLUSH_OFF, F_OK);
        if (recording && pieces.generation != rec.generation) pieces = (struct xz_rec_pace){.generation = rec.generation};
        /* One piece, then the recorder is asked again: at REC stop, the split or USB STOP one piece is the longest wait. */
        uint32_t rest = recording ? XZ_REC_PIECE_LOOK_MS : 500u;
        const int hold = xz_rec_hold(&pieces, recording && !off && xz_oc_stems_out && xz_oc_stems_out(), clock_ms());
        if (hold) rest = XZ_REC_HOLD_LOOK_MS;
        else if (recording && !off && !pieces.off && !xz_rec_flush_path(rec.file, path, sizeof path)) rest = pace(&pieces, path);
        if (due && xz_rec_flush_now(&state, &pieces, hold, clock_ms())) {
            if (off != was_off) xz_log(off ? "MASTER REC flush: off (" XZ_REC_FLUSH_OFF ")" : "MASTER REC flush: on again");
            was_off = off;
            uint32_t began = clock_ms();
            int result = 0;
            if (!off && !xz_rec_flush_path(rec.file, path, sizeof path)) result = xz_rec_flush_file(path);
            uint32_t now = clock_ms();
            xz_rec_held(&pieces);
            if (off) state.next_ms = now + XZ_REC_FLUSH_EVERY_MS;
            else if (xz_rec_flush_done(&state, result, now - began, now)) {
                snprintf(line, sizeof line, "MASTER REC flush: one took %u ms; this stick is slow, from now every 30 s", (unsigned)(now - began));
                xz_log(line);
            }
        }
        __atomic_store_n(&behind, recording && !off && !pieces.off && pieces.left >= XZ_REC_BEHIND, __ATOMIC_RELAXED);
        nap_ms(rest);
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
