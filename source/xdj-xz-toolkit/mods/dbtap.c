/* SPDX-License-Identifier: MIT */
/* Test builds only (build.py --dbtap): records the bytes stock's database clients and server exchange on the local
   eXtremeDB pipes (/tmp/req_LocalDBServer, /tmp/svr_*, /tmp/cli_*) to /dev/shm/xzn-dbtap.bin, so the mods' own
   database client can speak the same framing. Interposes open/read/writev/close (the calls edb_fifo_* make, rbp 1.26)
   and passes everything else straight through. Record: "DBTP", u32 length, u8 'R'/'W'/'O'/'C', u8 pipe kind
   (1 req, 2 svr, 3 cli), u16 fd, u32 tid, u64 monotonic us, then the bytes (for 'O' the path). Capped at 8 MiB. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#define TAP_FDS 1024
static unsigned char tap_kind[TAP_FDS];
static int tap_out = -1;
static unsigned long tap_bytes;
static ssize_t (*real_read)(int, void *, size_t);
static ssize_t (*real_writev)(int, const struct iovec *, int);
static int (*real_open)(const char *, int, ...);
static int (*real_close)(int);

static void tap_init(void) {
    if (!real_read) real_read = (ssize_t (*)(int, void *, size_t))dlsym(RTLD_NEXT, "read");
    if (!real_writev) real_writev = (ssize_t (*)(int, const struct iovec *, int))dlsym(RTLD_NEXT, "writev");
    if (!real_open) real_open = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, "open");
    if (!real_close) real_close = (int (*)(int))dlsym(RTLD_NEXT, "close");
}
static void tap_record(char what, int fd, const struct iovec *iov, int count) {
    if (tap_out < 0) {
        tap_out = (int)syscall(SYS_open, "/dev/shm/xzn-dbtap.bin", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (tap_out < 0) return;
    }
    uint32_t len = 0;
    for (int i = 0; i < count; i++) len += (uint32_t)iov[i].iov_len;
    if (tap_bytes + len > (8u << 20)) return;
    struct timespec ts; syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts); /* no librt dependency (glibc 2.13) */
    unsigned char head[24];
    uint32_t tid = (uint32_t)syscall(SYS_gettid); uint64_t us = (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
    uint16_t f = (uint16_t)fd;
    memcpy(head, "DBTP", 4); memcpy(head + 4, &len, 4); head[8] = (unsigned char)what; head[9] = fd >= 0 && fd < TAP_FDS ? tap_kind[fd] : 0;
    memcpy(head + 10, &f, 2); memcpy(head + 12, &tid, 4); memcpy(head + 16, &us, 8);
    struct iovec all[9]; all[0].iov_base = head; all[0].iov_len = sizeof head;
    int n = count > 8 ? 8 : count;
    for (int i = 0; i < n; i++) all[1 + i] = iov[i];
    syscall(SYS_writev, tap_out, all, n + 1);
    tap_bytes += len + sizeof head;
}
__attribute__((visibility("default"))) int open(const char *path, int flags, ...) {
    tap_init();
    mode_t mode = 0;
    if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = (mode_t)va_arg(ap, int); va_end(ap); }
    int fd = real_open(path, flags, mode);
    if (fd >= 0 && fd < TAP_FDS && !strncmp(path, "/tmp/", 5)) {
        int kind = !strncmp(path + 5, "req_LocalDBServer", 17) ? 1 : !strncmp(path + 5, "svr_", 4) ? 2 : !strncmp(path + 5, "cli_", 4) ? 3 : 0;
        if (kind) {
            __atomic_store_n(&tap_kind[fd], (unsigned char)kind, __ATOMIC_RELEASE);
            struct iovec p = {(void *)path, strlen(path)}; tap_record('O', fd, &p, 1);
        }
    }
    return fd;
}
__attribute__((visibility("default"))) ssize_t read(int fd, void *buf, size_t count) {
    tap_init();
    ssize_t r = real_read(fd, buf, count);
    if (r > 0 && fd >= 0 && fd < TAP_FDS && __atomic_load_n(&tap_kind[fd], __ATOMIC_ACQUIRE)) {
        struct iovec v = {buf, (size_t)r}; tap_record('R', fd, &v, 1);
    }
    return r;
}
__attribute__((visibility("default"))) ssize_t writev(int fd, const struct iovec *iov, int count) {
    tap_init();
    if (fd >= 0 && fd < TAP_FDS && __atomic_load_n(&tap_kind[fd], __ATOMIC_ACQUIRE)) tap_record('W', fd, iov, count);
    return real_writev(fd, iov, count);
}
__attribute__((visibility("default"))) int close(int fd) {
    tap_init();
    if (fd >= 0 && fd < TAP_FDS && __atomic_exchange_n(&tap_kind[fd], 0, __ATOMIC_ACQ_REL)) {
        struct iovec v = {"", 0}; tap_record('C', fd, &v, 1);
    }
    return real_close(fd);
}
