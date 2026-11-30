/* SPDX-License-Identifier: MIT */
/* Stock database service client (stockdb.h). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "stockdb.h"
#include "xz_mutex.h"
#include "clock_compat.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define STEP_MS 2000
static pthread_mutex_t lock = XZ_MUTEX_INITIALIZER; /* never taken on a real-time thread */
static int svr = -1, cli = -1;
static uint32_t tx = 1;
static char opened_dir[64];
int xz_stockdb_stage; /* last connect step reached, for diagnostics */
int xz_stockdb_first_stage, xz_stockdb_first_errno, xz_stockdb_last_byte = -1;
uint32_t xz_stockdb_setup_reply[4]; int xz_stockdb_setup_count;
uint32_t xz_stockdb_tx_low; /* low 10 bits of every transaction id (stock: the requesting task's slot) */

static uint64_t now_ms(void) { struct timespec t; xz_clock_gettime_compat(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; }
static void be32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }
/* A write to a pipe whose reader went away must fail with EPIPE, never raise SIGPIPE in the player: the signal is
   blocked for this thread around the write and a pending one is taken back. */
static int write_raw(int fd, const unsigned char *b, size_t n);
static int write_all(int fd, const unsigned char *b, size_t n) {
    sigset_t pipe_only, old; sigemptyset(&pipe_only); sigaddset(&pipe_only, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_only, &old);
    int rc = write_raw(fd, b, n);
    struct timespec zero = {0, 0};
    while (sigtimedwait(&pipe_only, NULL, &zero) == SIGPIPE) {}
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    return rc;
}
static int write_raw(int fd, const unsigned char *b, size_t n) {
    uint64_t end = now_ms() + STEP_MS;
    while (n) {
        ssize_t k = write(fd, b, n);
        if (k > 0) { b += k; n -= (size_t)k; continue; }
        if (k < 0 && errno != EAGAIN && errno != EINTR) return -1;
        if (now_ms() > end) return -1;
        struct pollfd p = {fd, POLLOUT, 0}; poll(&p, 1, 50);
    }
    return 0;
}
static int read_all(int fd, unsigned char *b, size_t n) {
    uint64_t end = now_ms() + STEP_MS;
    while (n) {
        ssize_t k = read(fd, b, n);
        if (k > 0) { b += k; n -= (size_t)k; continue; }
        if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR)) { if (k == 0 && now_ms() <= end) { usleep(5000); continue; } return -1; }
        if (now_ms() > end) return -1;
        struct pollfd p = {fd, POLLIN, 0}; poll(&p, 1, 50);
    }
    return 0;
}
static int field(uint32_t *out) {
    unsigned char t, b[4];
    if (read_all(cli, &t, 1)) return -1;
    xz_stockdb_last_byte = t;
    if (t == 0x0f) { if (read_all(cli, b, 1)) return -1; *out = b[0]; return 0; }
    if (t == 0x10) { if (read_all(cli, b, 2)) return -1; *out = (uint32_t)b[0] << 8 | b[1]; return 0; }
    if (t == 0x11) { if (read_all(cli, b, 4)) return -1; *out = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; return 0; }
    if (t == 0x14 || t == 0x26) {
        if (read_all(cli, b, 4)) return -1;
        uint32_t n = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
        if (t == 0x26) n *= 2;
        if (n > 1u << 20) return -1;
        unsigned char skip[256];
        while (n) { uint32_t k = n > sizeof skip ? sizeof skip : n; if (read_all(cli, skip, k)) return -1; n -= k; }
        *out = 0; return 0;
    }
    return -1;
}
/* One message: type and up to 8 u32 arguments. */
static int send_msg(uint16_t type, const uint32_t *args, int n) {
    unsigned char m[128]; size_t at = 0;
    m[at++] = 0x11; be32(m + at, 0x872349aeu); at += 4;
    m[at++] = 0x11; be32(m + at, tx); at += 4; tx = tx == 0xfffffffeu ? tx : tx + (1u << 10);
    m[at++] = 0x10; m[at++] = (unsigned char)(type >> 8); m[at++] = (unsigned char)type;
    m[at++] = 0x0f; m[at++] = (unsigned char)n;
    m[at++] = 0x14; be32(m + at, 12); at += 4;
    for (int i = 0; i < 12; i++) m[at++] = i < n ? 6 : 0;
    for (int i = 0; i < n; i++) { m[at++] = 0x11; be32(m + at, args[i]); at += 4; }
    return write_all(svr, m, at);
}
/* Reads one reply: its type and up to 16 arguments (more are read and dropped). */
static int read_reply(uint32_t *type, uint32_t *args, int cap, int *count) {
    uint32_t magic, t, kind, argc, tags;
    if (field(&magic) || magic != 0x872349aeu || field(&t) || field(&kind) || field(&argc) || field(&tags)) return -1;
    for (uint32_t i = 0; i < argc; i++) { uint32_t v; if (field(&v)) return -1; if ((int)i < cap) args[i] = v; }
    *type = kind; *count = (int)argc; return 0;
}
static void drop(void) {
    if (svr >= 0) close(svr);
    if (cli >= 0) close(cli);
    svr = cli = -1;
}
static int open_connection(const char *dir) {
    if (svr >= 0 && !strcmp(dir, opened_dir)) return 0;
    drop();
    char name[32], svr_path[128], cli_path[128], req_path[128];
    snprintf(name, sizeof name, "%d_%d", (int)getpid(), 901);   /* stock numbers its own connections from 1 */
    snprintf(svr_path, sizeof svr_path, "%s/svr_%s", dir, name);
    snprintf(cli_path, sizeof cli_path, "%s/cli_%s", dir, name);
    snprintf(req_path, sizeof req_path, "%s/req_LocalDBServer", dir);
    /* The client makes its cli_ pipe, the server makes svr_ when it reads the request (measured on the unit; a stale
       pair from an earlier run of this process is removed first). */
    unlink(svr_path); unlink(cli_path);
    mode_t old = umask(0);
    int made = mkfifo(cli_path, 0666);
    umask(old);
    if (made) return -1;
    int req;
    uint64_t until = now_ms() + STEP_MS;
    while ((req = open(req_path, O_WRONLY | O_NONBLOCK | O_CLOEXEC)) < 0 && errno == ENXIO && now_ms() < until) usleep(10000);
    xz_stockdb_stage = 1;
    if (req < 0) return -1;
    unsigned char hello[64]; size_t n = strlen(name), at = 0;
    hello[at++] = 0x01; be32(hello + at, 1); at += 4;
    hello[at++] = 0x03; be32(hello + at, (uint32_t)n); at += 4;
    memcpy(hello + at, name, n); at += n;
    int rc = write_all(req, hello, at);
    close(req);
    xz_stockdb_stage = 2;
    if (rc) return -1;
    uint64_t wait_end = now_ms() + STEP_MS;
    while ((cli = open(cli_path, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0 && errno == ENOENT && now_ms() < wait_end) usleep(10000);
    unsigned char answer[5];
    xz_stockdb_stage = cli < 0 ? 3 : 4;
    if (cli < 0 || read_all(cli, answer, 5) || answer[0] != 0x01) { drop(); return -1; }
    xz_stockdb_stage = 5;
    uint64_t end = now_ms() + STEP_MS;
    while ((svr = open(svr_path, O_WRONLY | O_NONBLOCK | O_CLOEXEC)) < 0 && (errno == ENXIO || errno == ENOENT) && now_ms() < end) usleep(10000);
    if (svr < 0) { drop(); return -1; }
    xz_stockdb_stage = 6;
    static const unsigned char init[5] = {0x11, 0, 0, 0, 1};
    if (write_all(svr, init, 5) || read_all(cli, answer, 5) || answer[0] != 0x11) { drop(); return -1; }
    xz_stockdb_stage = 7;
    uint32_t setup[1] = {0xff}, type, args[4]; int count;
    tx = 0xfffffffeu;
    if (send_msg(0x0000, setup, 1) || read_reply(&type, args, 4, &count) || type != 0x4000) { drop(); return -1; }
    memcpy(xz_stockdb_setup_reply, args, sizeof args); xz_stockdb_setup_count = count;
    tx = 1u << 10 | (xz_stockdb_tx_low & 0x3ffu);
    xz_stockdb_stage = 8;
    snprintf(opened_dir, sizeof opened_dir, "%s", dir);
    return 0;
}
static int request(const char *dir, uint16_t kind, const uint32_t *args, int n, uint32_t *reply_type, uint32_t *reply, int cap, int *count) {
    for (int attempt = 0; attempt < 2; attempt++) {
        if (open_connection(dir)) continue;
        xz_stockdb_stage = 9;
        if (send_msg(kind, args, n)) { drop(); continue; }
        xz_stockdb_stage = 10;
        if (!read_reply(reply_type, reply, cap, count)) return 0;
        if (!xz_stockdb_first_stage) { xz_stockdb_first_stage = xz_stockdb_stage; xz_stockdb_first_errno = errno; }
        drop();
    }
    return -1;
}
int xz_stockdb_tag(const char *dir, int slot, uint32_t track_id, int add) {
    if (slot < 0 || !track_id) return -1;
    uint32_t a[3] = {xz_stockdb_dmst(8, (unsigned)slot), track_id, add ? 1u : 0u}, type, r[4]; int count;
    pthread_mutex_lock(&lock);
    int rc = request(dir, 0x3002, a, 3, &type, r, 4, &count);
    pthread_mutex_unlock(&lock);
    return rc ? -1 : type == 0x4000 ? 0 : -2;
}
int xz_stockdb_taglist(const char *dir, int slot, uint32_t *ids, int cap) {
    if (slot < 0) return -1;
    /* As stock's own TAG LIST key asks (captured): menu 6, two arguments; rendered with the same menu. */
    uint32_t a[2] = {xz_stockdb_dmst(6, (unsigned)slot), 0}, type, r[16]; int count, found = 0;
    pthread_mutex_lock(&lock);
    int rc = request(dir, 0x100f, a, 2, &type, r, 16, &count);
    if (!rc && type == 0x4000 && count >= 2 && r[1] && r[1] != 0xffffffffu) {
        uint32_t n = r[1], render[6] = {xz_stockdb_dmst(6, (unsigned)slot), 0, n, 0, n, 0}; /* same menu as the list */
        if (send_msg(0x3000, render, 6)) rc = -1;
        while (!rc) {
            if (read_reply(&type, r, 16, &count)) { rc = -1; break; }
            if (type == 0x4101 && count >= 2) { if (found < cap) ids[found] = r[1]; found++; }
            if (type != 0x4001 && type != 0x4101) break;   /* 0x4201 ends the render; anything else is an error reply */
        }
        if (rc) drop();
    } else if (!rc && type != 0x4000) rc = -2;
    pthread_mutex_unlock(&lock);
    return rc ? rc : found;
}
int xz_stockdb_tagged(const char *dir, int slot, uint32_t track_id) {
    uint32_t ids[512]; int n = xz_stockdb_taglist(dir, slot, ids, 512);
    if (n < 0) return n;
    for (int i = 0; i < n && i < 512; i++) if (ids[i] == track_id) return 1;
    return n > 512 ? -3 : 0;
}
void xz_stockdb_close(void) { pthread_mutex_lock(&lock); drop(); pthread_mutex_unlock(&lock); }
