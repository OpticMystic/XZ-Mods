/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_LOG_FILE_H
#define XZ_LOG_FILE_H
/* The mods' log is a file in RAM (/dev/shm) that every line is appended to. It had no limit: an hour of tests on a unit
 * wrote 16,000 lines (about 1.7 MiB), a deck short of stem data alone can write three lines a second, and a line in a
 * loop that goes wrong writes as fast as the RAM disk takes it. That RAM is the same the tracks and stems are kept in
 * during a set of several hours.
 *
 * So the file is limited: once it has reached XZ_LOG_LIMIT bytes it becomes the one older file (which replaces the
 * older one before it) and a new one is begun. Both together never hold more than twice the limit, plus what is
 * written between two looks at the size (XZ_LOG_LOOK_EVERY bytes from this process). */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>
#define XZ_LOG_LIMIT (4u << 20)
#define XZ_LOG_LOOK_EVERY (64u << 10)
/* One append write per line, no stdio. fopen allocates the FILE, glibc 2.13 maps its buffer with mmap and fclose
 * unmaps it (the process's memory-map lock, twice), and both take the global FILE list lock: a real-time caller
 * (the DECK 3/4 connector's trails) waited behind normal-priority threads for any of them. The file is opened
 * without O_CREAT first, because an O_CREAT open takes the RAM disk's directory lock even when the file exists.
 *
 * written: bytes this process has appended since it last looked at the size. may_move: 0 keeps the file as it is
 * whatever its size (a real-time caller: the move takes the directory lock); the next caller that may, moves it. */
static inline void xz_log_append(const char *path, const char *older, uint32_t limit, uint32_t look_every,
                                 uint32_t *written, int (*may_move)(void), const char *message)
{
    int saved = errno;
    if (!message) message = "(null)";
    int fd = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
    if (fd < 0 && errno == ENOENT) fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0666);
    if (fd >= 0) {
        size_t length = strlen(message);
        struct iovec line[2] = {{(void *)message, length}, {(void *)"\n", 1}};
        while (writev(fd, line, 2) < 0 && errno == EINTR) {}
        uint32_t add = length >= look_every ? look_every : (uint32_t)length + 1u;
        if (__atomic_add_fetch(written, add, __ATOMIC_RELAXED) >= look_every) {
            struct stat now;
            if (!fstat(fd, &now) && now.st_size >= 0 && (uint64_t)now.st_size < limit) __atomic_store_n(written, 0u, __ATOMIC_RELAXED);
            else if (!may_move || may_move()) {
                /* Another thread may have moved it already: then this moves the short new file over the long one. The
                   size of the path, not of this descriptor, decides. */
                struct stat named;
                if (!stat(path, &named) && named.st_size >= 0 && (uint64_t)named.st_size >= limit && !rename(path, older)) {
                    /* Begin the new file here, so that a real-time caller finds it and need not create it. A line
                       another thread is writing just now goes to the file it has open, which is the older one now. */
                    int begun = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0666);
                    if (begun >= 0) close(begun);
                }
                __atomic_store_n(written, 0u, __ATOMIC_RELAXED);
            }
        }
        close(fd);
    }
    errno = saved;
}
#endif
