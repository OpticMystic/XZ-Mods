/* SPDX-License-Identifier: MIT */
/* stockdb.c against a stand-in of stock's local database server speaking the framing captured on the unit. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "stockdb.h"
#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char dir[128];
static uint32_t tags[16]; static int ntags;
static int sfd = -1, cfd = -1;

static void rd(int fd, void *b, size_t n) { size_t at = 0; while (at < n) { ssize_t k = read(fd, (char *)b + at, n - at); assert(k > 0); at += (size_t)k; } }
static void wr(int fd, const void *b, size_t n) { assert(write(fd, b, n) == (ssize_t)n); }
static uint32_t be(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t f32(void) { unsigned char t, b[4]; rd(sfd, &t, 1); if (t == 0x0f) { rd(sfd, b, 1); return b[0]; } if (t == 0x10) { rd(sfd, b, 2); return (uint32_t)b[0] << 8 | b[1]; } assert(t == 0x11 || t == 0x14); rd(sfd, b, 4); if (t == 0x14) { unsigned char s[64]; uint32_t n = be(b); assert(n < 64); rd(sfd, s, n); return 0; } return be(b); }
static void put(unsigned char **p, uint32_t v) { (*p)[0] = 0x11; (*p)[1] = (unsigned char)(v >> 24); (*p)[2] = (unsigned char)(v >> 16); (*p)[3] = (unsigned char)(v >> 8); (*p)[4] = (unsigned char)v; *p += 5; }
static void reply(uint32_t txid, uint16_t type, const uint32_t *a, int n) {
    unsigned char m[128], *p = m; put(&p, 0x872349ae); put(&p, txid); *p++ = 0x10; *p++ = (unsigned char)(type >> 8); *p++ = (unsigned char)type;
    *p++ = 0x0f; *p++ = (unsigned char)n; *p++ = 0x14; *p++ = 0; *p++ = 0; *p++ = 0; *p++ = 12; for (int i = 0; i < 12; i++) *p++ = i < n ? 6 : 0;
    for (int i = 0; i < n; i++) put(&p, a[i]);
    wr(cfd, m, (size_t)(p - m));
}
static void *server(void *u) {
    (void)u;
    char path[192]; snprintf(path, sizeof path, "%s/req_LocalDBServer", dir);
    int req = open(path, O_RDONLY); assert(req >= 0);
    unsigned char h[10]; rd(req, h, 10); assert(h[0] == 1 && be(h + 1) == 1 && h[5] == 3);
    uint32_t n = be(h + 6); char name[32] = {0}; assert(n < 32); rd(req, name, n);
    snprintf(path, sizeof path, "%s/cli_%s", dir, name);
    char spath[192]; snprintf(spath, sizeof spath, "%s/svr_%s", dir, name); assert(!mkfifo(spath, 0666));
    cfd = open(path, O_WRONLY); assert(cfd >= 0);
    unsigned char one[5] = {1, 0, 0, 0, 1}; wr(cfd, one, 5);
    snprintf(path, sizeof path, "%s/svr_%s", dir, name); sfd = open(path, O_RDONLY); assert(sfd >= 0);
    unsigned char init[5]; rd(sfd, init, 5); assert(init[0] == 0x11 && be(init + 1) == 1);
    unsigned char back[5] = {0x11, 0, 0, 0, 1}; wr(cfd, back, 5);
    for (;;) {
        unsigned char t; if (read(sfd, &t, 1) != 1) break;
        unsigned char b[4]; rd(sfd, b, 4); assert(t == 0x11 && be(b) == 0x872349ae);
        uint32_t txid = f32(), type = f32(), argc = f32(); f32();
        uint32_t a[8]; for (uint32_t i = 0; i < argc; i++) a[i] = f32();
        if (type == 0) { uint32_t r[2] = {0, 1}; assert(a[0] == 0xff); reply(txid, 0x4000, r, 2); }
        else if (type == 0x3002) {
            assert(a[0] == xz_stockdb_dmst(8, 3));
            if (a[2]) tags[ntags++] = a[1]; else for (int i = 0; i < ntags; i++) if (tags[i] == a[1]) tags[i] = tags[--ntags];
            uint32_t r[2] = {0x3002, 0}; reply(txid, 0x4000, r, 2);
        } else if (type == 0x100f) { uint32_t r[2] = {0x100f, (uint32_t)ntags}; reply(txid, 0x4000, r, 2); }
        else if (type == 0x3000) {
            uint32_t r[2] = {0, 1}; reply(txid, 0x4001, r, 2);
            for (int i = 0; i < ntags; i++) { uint32_t item[12] = {0, tags[i]}; reply(txid, 0x4101, item, 12); }
            reply(txid, 0x4201, r, 0);
        } else assert(!"unexpected request");
    }
    return NULL;
}
int main(void) {
    snprintf(dir, sizeof dir, "/tmp/stockdb-test-%d", (int)getpid());
    mkdir(dir, 0700);
    char path[192]; snprintf(path, sizeof path, "%s/req_LocalDBServer", dir); assert(!mkfifo(path, 0666));
    pthread_t t; pthread_create(&t, NULL, server, NULL);
    assert(xz_stockdb_tagged(dir, 3, 43) == 0);
    assert(xz_stockdb_tag(dir, 3, 43, 1) == 0);
    assert(xz_stockdb_tagged(dir, 3, 43) == 1);
    uint32_t ids[4]; assert(xz_stockdb_taglist(dir, 3, ids, 4) == 1 && ids[0] == 43);
    assert(xz_stockdb_tag(dir, 3, 43, 0) == 0);
    assert(xz_stockdb_tagged(dir, 3, 43) == 0);
    assert(xz_stockdb_tag(dir, -1, 43, 1) < 0 && xz_stockdb_tag(dir, 3, 0, 1) < 0);
    xz_stockdb_close();
    puts("PASS stockdb: captured local framing, setup as 0xff, tag / list / untag by track id");
    return 0;
}
