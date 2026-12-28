/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "rec_rescue.h"
#include "runtime.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* A recording the player erases.
 *
 * While MASTER REC runs, stock writes the audio to RECTMP.WAV in the stick's recording folder, with a complete WAV header
 * that it rewrites after every 8192 frames, and gives the file its name RECnnn.WAV only when the recording stops or a
 * new file begins (after three hours). When the power goes, the stick is pulled or the player ends during a recording,
 * RECTMP.WAV stays behind with all of the set so far. The next time REC is pressed, WavWriter::createFile (0x7e118)
 * opens RECTMP.WAV with "w+": the file is emptied at that moment.
 *
 * Shown with the player's own recorder run in an emulator on 2026-12-28: a recording ended by a kill left RECTMP.WAV
 * with 4.83 s and a header that matched; the next recording erased it.
 *
 * So createFile is entered through here. A RECTMP.WAV that holds audio is first given a header that matches its
 * length (a cut in the middle of a write leaves one that does not) and the first free name RECOVEREDnn.WAV beside it.
 * Then stock opens its new file as before. The recorder's thread is a real-time one: the file work is done by a thread
 * of normal priority that it waits for, at the start of a recording, before any audio is taken. */
static void put32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }

int xz_rec_header_repair(int fd, uint64_t bytes)
{
    unsigned char header[XZ_REC_HEADER], right[XZ_REC_HEADER];
    if (bytes < XZ_REC_HEADER || pread(fd, header, sizeof header, 0) != (ssize_t)sizeof header ||
        memcmp(header, "RIFF", 4) || memcmp(header + 8, "WAVE", 4) || memcmp(header + 108, "data", 4)) return -1;
    /* Whole frames of four bytes; a file past 4 GiB cannot be said in a WAV header and gets the largest value. */
    uint64_t data = (bytes - XZ_REC_HEADER) & ~(uint64_t)3;
    if (data > UINT32_MAX - XZ_REC_HEADER) data = (UINT32_MAX - XZ_REC_HEADER) & ~(uint64_t)3;
    memcpy(right, header, sizeof right);
    put32(right + 4, (uint32_t)(data + XZ_REC_HEADER - 8));
    put32(right + 112, (uint32_t)data);
    if (!memcmp(right, header, sizeof right)) return 0;
    return pwrite(fd, right, sizeof right, 0) == (ssize_t)sizeof right ? 1 : -1;
}

/* Still the file that was looked at first: a new recording of the player has another inode, or another length. */
static int same(const char *path, const struct stat *first)
{
    struct stat now;
    return !lstat(path, &now) && S_ISREG(now.st_mode) && now.st_dev == first->st_dev && now.st_ino == first->st_ino && now.st_size == first->st_size;
}
int xz_rec_rescue(const char *leftover, char name[32], int (*claim)(void *), void *context)
{
    struct stat is;
    name[0] = 0;
    const char *slash = leftover ? strrchr(leftover, '/') : NULL;
    if (!slash || lstat(leftover, &is) || !S_ISREG(is.st_mode) || is.st_size <= (off_t)XZ_REC_HEADER) return 0;
    if (claim && !claim(context)) return 0;
    if (!same(leftover, &is)) return 0;
    int fd = open(leftover, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    if (fd >= 0) {
        /* Not a recording of the player's: leave it to the player, as before. */
        int repaired = xz_rec_header_repair(fd, (uint64_t)is.st_size);
        if (repaired > 0) (void)fsync(fd);
        close(fd);
        if (repaired < 0) return 0;
    } else return 0;
    size_t folder = (size_t)(slash - leftover) + 1;
    char to[768];
    if (folder + 24 > sizeof to) { errno = ENAMETOOLONG; return -1; }
    int error = ENOSPC;
    for (unsigned n = 1; n <= XZ_REC_RESCUE_NAMES; n++) {
        struct stat taken;
        snprintf(to, sizeof to, "%.*sRECOVERED%02u.WAV", (int)folder, leftover, n);
        if (!lstat(to, &taken)) continue;       /* never over a file that is there */
        if (errno != ENOENT) { error = errno; continue; }
        if (!same(leftover, &is)) return 0;
        if (!rename(leftover, to)) { snprintf(name, 32, "RECOVERED%02u.WAV", n); return 1; }
        error = errno;                          /* this name would not do: the next one */
        if (error == ENOENT || error == EROFS || error == EIO) break; /* the file or the stick is gone */
    }
    errno = error;
    return -1;
}

static uint32_t saved_count, failed_count;
void xz_rec_rescue_read(uint32_t *saved, uint32_t *failed)
{
    if (saved) *saved = __atomic_load_n(&saved_count, __ATOMIC_RELAXED);
    if (failed) *failed = __atomic_load_n(&failed_count, __ATOMIC_RELAXED);
}
#ifndef XZ_REC_RESCUE_NO_RUNTIME
extern void xz_shell_runtime_notice(const char *text) __attribute__((weak));
#define CREATE_FILE 0x7e118u        /* mixerengine::WavWriter::createFile, the part that opens */
#define WRITER_TEMP_NAME 0x90u      /* juce::String: the path of RECTMP.WAV */
#define STRING_TO_UTF8 0x34c2ecu    /* juce::String::toUTF8() const */
#define WAIT_MS 20000u              /* a stick that does not answer: then the player goes on as it always did */
static int (*stock_create_file)(void *writer);

/* state: 0 looking, 3 the helper has the file (from before its first change to the end), 1 done, 2 given up by the
   recorder's thread, which then goes on and makes a new RECTMP.WAV. Exactly one of 3 and 2 follows 0. */
struct job { char path[768]; uint32_t state; };
static int claim_job(void *context)
{
    struct job *job = context;
    uint32_t looking = 0;
    return job ? __atomic_compare_exchange_n(&job->state, &looking, 3u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) : 1;
}
static void work(struct job *job, int claimed)
{
    char name[32], line[1024];
    int result = xz_rec_rescue(job->path, name, claimed ? NULL : claim_job, job), error = errno;
    if (result > 0) {
        __atomic_add_fetch(&saved_count, 1u, __ATOMIC_RELAXED);
        snprintf(line, sizeof line, "MASTER REC: an unfinished recording was left in %s; saved as %s before the new recording begins", job->path, name);
        xz_log(line);
        if (xz_shell_runtime_notice) { snprintf(line, sizeof line, "%s SAVED", name); xz_shell_runtime_notice(line); }
    } else if (result < 0) {
        __atomic_add_fetch(&failed_count, 1u, __ATOMIC_RELAXED);
        snprintf(line, sizeof line, "MASTER REC: the unfinished recording in %s could not be saved under another name (error %d); the player now writes over it", job->path, error);
        xz_log(line);
    }
}
static void *helper(void *argument)
{
    struct job *job = argument;
    work(job, 0);
    /* Given up meanwhile: nobody waits, and nothing was touched. Otherwise the one who waits frees it. */
    if (__atomic_exchange_n(&job->state, 1u, __ATOMIC_ACQ_REL) == 2u) free(job);
    return NULL;
}
static int create_file_hook(void *writer)
{
    const char *path = ((const char *(*)(const void *))(uintptr_t)STRING_TO_UTF8)((const char *)writer + WRITER_TEMP_NAME);
    struct stat is;
    struct job *job;
    /* Nearly always: nothing is left. One look at the folder, as the open that follows takes anyway. */
    if (path && strlen(path) < sizeof job->path && !lstat(path, &is) && S_ISREG(is.st_mode) && is.st_size > (off_t)XZ_REC_HEADER &&
        (job = calloc(1, sizeof *job))) {
        pthread_attr_t normal;
        pthread_t thread;
        struct sched_param none = {0};
        snprintf(job->path, sizeof job->path, "%s", path);
        int made = !pthread_attr_init(&normal);
        if (made) {
            /* Not this thread's first-in-first-out priority, and little address space (stock_thread.c). */
            made = !pthread_attr_setinheritsched(&normal, PTHREAD_EXPLICIT_SCHED) && !pthread_attr_setschedpolicy(&normal, SCHED_OTHER) &&
                !pthread_attr_setschedparam(&normal, &none) && !pthread_attr_setstacksize(&normal, (size_t)256u << 10) &&
                !pthread_attr_setdetachstate(&normal, PTHREAD_CREATE_DETACHED) && !pthread_create(&thread, &normal, helper, job);
            pthread_attr_destroy(&normal);
        }
        if (!made) { work(job, 1); free(job); } /* no thread to be had: here, rather than lose the recording */
        else {
            struct timespec nap = {0, 5000000};
            unsigned waited = 0;
            uint32_t looking = 0;
            while (__atomic_load_n(&job->state, __ATOMIC_ACQUIRE) != 1u && waited < WAIT_MS) { nanosleep(&nap, NULL); waited += 5; }
            /* Give up only while the helper has not touched the file; once it has it, wait for it to finish. */
            if (__atomic_compare_exchange_n(&job->state, &looking, 2u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                xz_log("MASTER REC: the stick does not answer; the unfinished recording is not saved and the player goes on");
            else {
                while (__atomic_load_n(&job->state, __ATOMIC_ACQUIRE) != 1u) nanosleep(&nap, NULL);
                free(job);
            }
        }
    }
    return stock_create_file(writer);
}
int xz_rec_rescue_start(void)
{
    static const unsigned char guard[8] = {0xf8,0x40,0x2d,0xe9,0x90,0x50,0x80,0xe2}; /* push {r3-r7,lr}; add r5,r0,#0x90 */
    static const unsigned char utf8[8] = {0xf0,0x47,0x2d,0xe9,0x00,0x40,0xa0,0xe1};
    unsigned char code[8], mode[4];
    /* The open the hook stands before is the one that empties the file: "w+" at 0x3d3028. */
    if (xz_read_memory(STRING_TO_UTF8, code, sizeof code) || memcmp(code, utf8, sizeof code) ||
        xz_read_memory(0x3d3028u, mode, sizeof mode) || memcmp(mode, "w+\0", 4)) return -1;
    return stock_create_file ? 0 : xz_hook_arm(CREATE_FILE, guard, (void *)create_file_hook, (void **)&stock_create_file);
}
#endif
