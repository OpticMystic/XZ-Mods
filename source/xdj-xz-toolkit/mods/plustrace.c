/* SPDX-License-Identifier: MIT */
/* Test builds only (build.py --plustrace): records how stock's database layer answers a deck load, to
   /dev/shm/xzn-plustrace.txt. Hooks edb_dyn_Select / GetNextRow / GetColumnValue / CloseRowSet (rbp 1.26) and
   djeplInsertSong2History, logs every keyed select (table, index, operator, first key, caller), the columns read
   from its rows (column, flag, raw value bytes, caller) and, once per table, the table's column names and types.
   One text line per event, capped at 8 MiB. Never part of a release build. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "xz_mutex.h"

extern int xz_hook_arm(uint32_t address, const unsigned char expected[8], void *replacement, void **original);

#define SELECT_AT 0x373a7cu
#define NEXT_AT 0x374390u
#define COLUMN_AT 0x374428u
#define CLOSE_AT 0x37413cu
#define HISTORY_AT 0x11648cu

typedef uint32_t (*select_fn)(int *, const char *, const char *, void *, void *, void *, const char *, int, void **);
typedef void *(*next_fn)(uint32_t, int *);
typedef void *(*column_fn)(void *, int, unsigned char *);
typedef int (*close_fn)(uint32_t);
typedef int (*history_fn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
typedef int (*ncols_fn)(uint32_t, int *);
typedef const char *(*colname_fn)(uint32_t, int, int *);
typedef int (*coltype_fn)(uint32_t, int, int *);
typedef const char *(*typename_fn)(int, int *);

static select_fn stock_select;
static next_fn stock_next;
static column_fn stock_column;
static close_fn stock_close;
static history_fn stock_history;
static int out = -1;
static unsigned long written;
static pthread_mutex_t lock = XZ_MUTEX_INITIALIZER;
#define ARMED 64
static struct { uint32_t rowset; void *row; char table[24]; } armed[ARMED];
#define TABLES 48
static char described[TABLES][24];

static void emit(const char *line, size_t n) {
    if (out < 0 || written + n > (8u << 20)) return;
    if (syscall(SYS_write, out, line, n) > 0) written += n;
}
static unsigned tid(void) { return (unsigned)syscall(SYS_gettid); }

static void describe(const char *table, uint32_t rowset) {
    for (int i = 0; i < TABLES; i++) {
        if (!described[i][0]) { snprintf(described[i], sizeof described[i], "%s", table); break; }
        if (!strcmp(described[i], table)) return;
        if (i == TABLES - 1) return;
    }
    int err = 0, n = ((ncols_fn)(uintptr_t)0x3742d0u)(rowset, &err);
    char line[256];
    int k = snprintf(line, sizeof line, "D %s ncols=%d err=%d\n", table, n, err); emit(line, (size_t)k);
    for (int c = 0; c < n && c < 200; c++) {
        int e1 = 0, e2 = 0, type = -1;
        const char *name = ((colname_fn)(uintptr_t)0x374274u)(rowset, c, &e1);
        ((coltype_fn)(uintptr_t)0x3741bcu)(rowset, c, &type);
        const char *tn = type >= 0 ? ((typename_fn)(uintptr_t)0x37421cu)(type, &e2) : NULL;
        k = snprintf(line, sizeof line, "D %s %d %s %d %s\n", table, c, name ? name : "?", type, tn ? tn : "?");
        emit(line, (size_t)k);
    }
}

static uint32_t hook_select(int *err, const char *table, const char *index, void *a3, void *a4, void *a5,
                            const char *op, int nkeys, void **keys) {
    void *lr = __builtin_return_address(0);
    uint32_t rowset = stock_select(err, table, index, a3, a4, a5, op, nkeys, keys);
    uint32_t key = 0;
    if (nkeys >= 1 && keys && keys[0]) memcpy(&key, keys[0], 4);
    char line[200];
    int k = snprintf(line, sizeof line, "S %u lr=%p %s %s op=%s n=%d key=0x%08x a3=%p a4=%p a5=%p -> %u err=%d\n", tid(), lr,
                     table ? table : "-", index ? index : "-", op ? op : "-", nkeys, key, a3, a4, a5, rowset, err ? *err : 0);
    pthread_mutex_lock(&lock);
    emit(line, (size_t)k);
    if (rowset && table) {
        describe(table, rowset);
        if (nkeys >= 1)
            for (int i = 0; i < ARMED; i++)
                if (!armed[i].rowset) { armed[i].rowset = rowset; armed[i].row = NULL; snprintf(armed[i].table, sizeof armed[i].table, "%s", table); break; }
    }
    pthread_mutex_unlock(&lock);
    return rowset;
}
static void *hook_next(uint32_t rowset, int *err) {
    void *row = stock_next(rowset, err);
    pthread_mutex_lock(&lock);
    for (int i = 0; i < ARMED; i++)
        if (armed[i].rowset == rowset) {
            armed[i].row = row;
            char line[96]; int k = snprintf(line, sizeof line, "N %u %u -> %p\n", tid(), rowset, row); emit(line, (size_t)k);
            break;
        }
    pthread_mutex_unlock(&lock);
    return row;
}
static void *hook_column(void *row, int col, unsigned char *flag) {
    void *lr = __builtin_return_address(0);
    void *value = stock_column(row, col, flag);
    pthread_mutex_lock(&lock);
    for (int i = 0; i < ARMED; i++)
        if (armed[i].rowset && armed[i].row == row) {
            char line[400];
            int k = snprintf(line, sizeof line, "C %u %s col=%d flag=%u lr=%p v=", tid(), armed[i].table, col, flag ? *flag : 255, lr);
            const unsigned char *v = value;
            if (v && !((uintptr_t)v & 1)) {
                int n = flag && *flag ? 128 : 8;
                for (int b = 0; b < n && k < (int)sizeof line - 4; b += 2) {
                    k += snprintf(line + k, sizeof line - (size_t)k, "%02x%02x", v[b], v[b + 1]);
                    if (n == 128 && !v[b] && !v[b + 1]) break;
                }
            } else if (v) {
                k += snprintf(line + k, sizeof line - (size_t)k, "odd:%02x%02x%02x%02x", v[0], v[1], v[2], v[3]);
            }
            line[k++] = '\n';
            emit(line, (size_t)k);
            break;
        }
    pthread_mutex_unlock(&lock);
    return value;
}
static int hook_close(uint32_t rowset) {
    pthread_mutex_lock(&lock);
    for (int i = 0; i < ARMED; i++)
        if (armed[i].rowset == rowset) {
            armed[i].rowset = 0; armed[i].row = NULL;
            char line[64]; int k = snprintf(line, sizeof line, "X %u %u\n", tid(), rowset); emit(line, (size_t)k);
        }
    pthread_mutex_unlock(&lock);
    return stock_close(rowset);
}
static int hook_history(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f) {
    void *lr = __builtin_return_address(0);
    char line[160];
    int k = snprintf(line, sizeof line, "H %u lr=%p %08x %08x %08x %08x %08x %08x\n", tid(), lr, a, b, c, d, e, f);
    pthread_mutex_lock(&lock); emit(line, (size_t)k); pthread_mutex_unlock(&lock);
    return stock_history(a, b, c, d, e, f);
}

int xz_plustrace_start(void) {
    static const unsigned char g_select[8] = {0xf0,0x4f,0x2d,0xe9,0x4c,0xd0,0x4d,0xe2};
    static const unsigned char g_next[8] = {0xf0,0x41,0x2d,0xe9,0x20,0xd0,0x4d,0xe2};
    static const unsigned char g_column[8] = {0xf8,0x40,0x2d,0xe9,0x02,0x60,0xa0,0xe1};
    static const unsigned char g_close[8] = {0xf0,0x40,0x2d,0xe9,0x1c,0xd0,0x4d,0xe2};
    static const unsigned char g_history[8] = {0xf0,0x4f,0x2d,0xe9,0x03,0x00,0x52,0xe3};
    out = (int)syscall(SYS_open, "/dev/shm/xzn-plustrace.txt", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (out < 0) return -1;
    if (xz_hook_arm(NEXT_AT, g_next, (void *)hook_next, (void **)&stock_next) ||
        xz_hook_arm(COLUMN_AT, g_column, (void *)hook_column, (void **)&stock_column) ||
        xz_hook_arm(CLOSE_AT, g_close, (void *)hook_close, (void **)&stock_close) ||
        xz_hook_arm(HISTORY_AT, g_history, (void *)hook_history, (void **)&stock_history) ||
        xz_hook_arm(SELECT_AT, g_select, (void *)hook_select, (void **)&stock_select)) {
        emit("hook failed\n", 12);
        return -1;
    }
    emit("plustrace armed\n", 16);
    return 0;
}
