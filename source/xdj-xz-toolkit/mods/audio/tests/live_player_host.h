/* SPDX-License-Identifier: MIT */
#ifndef XZ_LIVE_PLAYER_HOST_H
#define XZ_LIVE_PLAYER_HOST_H
/* What a host test of the player half (mods/live_stems.c) needs in place of the player: its log, the stock decks'
   load records, the helper's start with loopback addresses, and small tools to read the status. Include after
   live_common.h. */
#include "../../live_stems.h"
#include "../../../helpers/livestems/ls_bus.h"
#include <dirent.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>

static pthread_mutex_t said_mutex = PTHREAD_MUTEX_INITIALIZER;
static char said[64][200];
static unsigned said_count;
void xz_log(const char *message) {
    pthread_mutex_lock(&said_mutex);
    if (said_count < 64) snprintf(said[said_count++], sizeof(said[0]), "%s", message);
    pthread_mutex_unlock(&said_mutex);
}
static inline unsigned said_times(const char *part) {
    unsigned times = 0;
    pthread_mutex_lock(&said_mutex);
    for (unsigned i = 0; i < said_count; i++) times += strstr(said[i], part) != NULL;
    pthread_mutex_unlock(&said_mutex);
    return times;
}
/* The stock decks' load records are read through the test operation below, never from memory. */
int xz_read_memory(uint32_t address, void *out, size_t length) { (void)address; (void)out; (void)length; return -1; }

static pthread_mutex_t record_mutex = PTHREAD_MUTEX_INITIALIZER;
static uint8_t records[2][16];
static inline int loaded(int deck, uint8_t record[16]) {
    pthread_mutex_lock(&record_mutex); memcpy(record, records[deck], 16); pthread_mutex_unlock(&record_mutex);
    return 0;
}
static inline void load(int deck, uint32_t state, uint8_t source, uint8_t slot, uint8_t kind, uint32_t key) {
    pthread_mutex_lock(&record_mutex);
    memset(records[deck], 0, 16); memcpy(records[deck], &state, 4);
    records[deck][8] = source; records[deck][9] = slot; records[deck][10] = kind; memcpy(records[deck] + 12, &key, 4);
    pthread_mutex_unlock(&record_mutex);
}
/* The helper as the player starts it, with loopback addresses in place of the unit's network interface. */
static char *helper_argv[16];
static int32_t helper_pid;
static uint32_t spawns, woken;
static inline int32_t spawn_helper(void) {
    pid_t pid = vfork();
    if (pid == 0) { execv(helper_argv[0], helper_argv); _exit(127); }
    if (pid <= 0) return -1;
    __atomic_store_n(&helper_pid, (int32_t)pid, __ATOMIC_RELEASE); __atomic_fetch_add(&spawns, 1, __ATOMIC_RELEASE);
    return (int32_t)pid;
}
static inline void on_wake(void) { __atomic_fetch_add(&woken, 1, __ATOMIC_RELEASE); }

static inline unsigned entries(const char *path) {
    DIR *d = opendir(path); assert(d);
    unsigned count = 0; while (readdir(d)) count++;
    closedir(d); return count;
}
static inline const char *status(void) { static char json[4096]; assert(xz_live_stems_status_json(json, sizeof(json))); return json; }
static inline int status_has(const char *part) { return strstr(status(), part) != NULL; }
static inline int32_t state_of(int deck) { int32_t out[4]; assert(!xz_live_stems_bench(deck, 0, out)); return out[0]; }
static inline int32_t bits(void) { int32_t out[4]; assert(!xz_live_stems_bench(4, 0, out)); return out[0]; }
#define WAIT(condition, ms) do { \
        unsigned waited_ = 0; \
        while (!(condition) && waited_ < (ms)) { nap(); waited_ += 20; } \
        if (!(condition)) { fprintf(stderr, "timed out after %u ms: %s\nstatus: %s\n", (unsigned)(ms), #condition, status()); abort(); } \
    } while (0)
static inline void copy_file(const char *from, const char *to) {
    int in = open(from, O_RDONLY), out = open(to, O_CREAT | O_TRUNC | O_WRONLY, 0700); assert(in >= 0 && out >= 0);
    char block[65536]; ssize_t got;
    while ((got = read(in, block, sizeof(block))) > 0) assert(write(out, block, (size_t)got) == got);
    assert(!got && !fchmod(out, 0700)); close(in); close(out);
}
#endif
