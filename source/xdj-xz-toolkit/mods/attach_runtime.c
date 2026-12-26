/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#undef getenv /* this file defines what the rest of the library calls getenv */
#include "attach_runtime.h"
#include "attach_plan.h"
#include <stdlib.h>
#include <string.h>

int xz_attach_parse(const char *text, char *table, unsigned size, enum xz_attach_level *level)
{
    unsigned used = 0;
    int found = 0;
    if (!text || !table || size < 2 || !level) return -1;
    while (*text) {
        const char *end = strchr(text, '\n'), *equals;
        size_t length = end ? (size_t)(end - text) : strlen(text);
        if (length) {
            equals = memchr(text, '=', length);
            if (!equals || equals == text || used + length + 2 > size) return -1;
            if (length == 12 && !memcmp(text, "LEVEL=staged", 12)) { *level = XZ_ATTACH_STAGED; found = 1; }
            else if (length == 10 && !memcmp(text, "LEVEL=full", 10)) { *level = XZ_ATTACH_FULL; found = 1; }
            else if (length >= 6 && !memcmp(text, "LEVEL=", 6)) return -1;
            else { memcpy(table + used, text, length); used += (unsigned)length; table[used++] = 0; }
        }
        text += length + (end ? 1 : 0);
    }
    table[used] = 0;
    return found ? 0 : -1;
}

const char *xz_attach_lookup(const char *table, const char *name)
{
    size_t length = strlen(name);
    for (; table && *table; table += strlen(table) + 1)
        if (!strncmp(table, name, length) && table[length] == '=') return table + length + 1;
    return NULL;
}

int xz_attach_allowed(unsigned group, enum xz_attach_level level, int decks_stopped)
{
    return group < XZ_ATTACH_GROUPS && (group != XZ_ATTACH_AUDIO || level == XZ_ATTACH_FULL || decks_stopped);
}

#ifndef XZ_ATTACH_NO_RUNTIME
#include "hot_hook.h"
#include "runtime.h"
#include "ui_runtime.h"
#include "xz_thread.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#pragma weak xz_ui_runtime_notice
extern unsigned xz_emutls_key(void);

#define STATE_FILE "/dev/shm/xz-attach/state"

static char table[4096];
static enum xz_attach_level level;
static int hot;                 /* set once, never cleared: a second attach is refused */

int xz_attach_hot(void) { return __atomic_load_n(&hot, __ATOMIC_ACQUIRE); }
int xz_attach_missing(unsigned group) { return xz_attach_hot() && !xz_hot_count(group, XZ_HOT_ARMED); }

char *xz_mods_getenv(const char *name)
{
    const char *value = xz_attach_hot() ? xz_attach_lookup(table, name) : NULL;
    return value ? (char *)value : getenv(name);
}

static int read_config(const char *path)
{
    char text[sizeof table];
    int fd = path ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    if (fd < 0) return -1;
    ssize_t n = read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0 || n >= (ssize_t)sizeof text - 1) return -1;
    text[n] = 0;
    if (strlen(text) != (size_t)n) return -1;
    return xz_attach_parse(text, table, sizeof table, &level);
}

/* Both decks read and neither plays: 1. Playing, or anything unreadable: 0. The fields are the ones the 1.26
 * getters at 0x494c0 and 0x494ec return (arcade/native_clock.c): play requested, play in effect. */
static int decks_stopped_now(void)
{
    uint32_t engine, range[2], player;
    unsigned char play[2];
    if (xz_read_memory(0x10e9688, &engine, 4) || engine < 0x10000 || (engine & 3) ||
        xz_read_memory(engine + 0xc, range, 8) || range[0] < 0x10000 || range[1] - range[0] != 8) return 0;
    for (unsigned deck = 0; deck < 2; deck++)
        if (xz_read_memory(range[0] + deck * 4, &player, 4) || player < 0x10000 || (player & 3) ||
            xz_read_memory(player + 0xe76, play, 2) || play[0] || play[1]) return 0;
    return 1;
}

static int decks_stopped(void)
{
    for (int look = 0; look < 5; look++) {
        if (look) usleep(100000);
        if (!decks_stopped_now()) return 0;
    }
    return 1;
}

static void write_state(const char *text)
{
    static char last[700];
    if (!strcmp(last, text)) return;
    snprintf(last, sizeof last, "%s", text);
    int fd = open(STATE_FILE ".next", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return;
    ssize_t n = write(fd, text, strlen(text));
    close(fd);
    if (n == (ssize_t)strlen(text)) rename(STATE_FILE ".next", STATE_FILE);
}

/* ---- what a cold start gets without a hook ---- */

/* The loader's own rbp has these two functions replaced in its file; the player that runs has the stock ones. */
static int waveform_colour_three_band(int device) { (void)device; return 3; }
static int deck_select_allowed(int deck) { (void)deck; return 1; }
static int (*stock_waveform_colour)(int);
static int (*stock_deck_select)(int);

/* A preloaded library comes before the C library for the player's umount, umount2, sendto and recvfrom; a library
 * opened later comes after it. So the player's four import words are pointed at this library's functions. Each
 * word holds the C library's address, or still the lazy binding stub: then it gets the address first, as the
 * dynamic linker would do at the first call. The address is asked of the library by name: RTLD_DEFAULT answers with
 * the player's own .plt entry, which jumps through this very word. */
static int import_word(uint32_t address, const char *library, const char *name, void *replacement)
{
    void *handle = dlopen(library, RTLD_LAZY | RTLD_NOLOAD);
    void *stock = handle ? dlsym(handle, name) : NULL;
    uint32_t value;
    if (!stock || (uintptr_t)stock < 0x3eed000 || stock == replacement || xz_read_memory(address, &value, 4)) return -1;
    if (value == 0xe8d4) { /* the stub: the start of the player's .plt */
        __atomic_store_n((uint32_t *)(uintptr_t)address, (uint32_t)(uintptr_t)stock, __ATOMIC_SEQ_CST);
        value = (uint32_t)(uintptr_t)stock;
    }
    return value == (uint32_t)(uintptr_t)stock ? xz_hot_word(address, value, (uint32_t)(uintptr_t)replacement) : -1;
}

static void register_extras(void)
{
    static const unsigned char colour[8] = {0x44,0x00,0x50,0xe3,0x01,0x00,0xa0,0x83};
    static const unsigned char select[8] = {0x80,0x00,0x80,0xe0,0xac,0x3c,0x07,0xe3};
    extern int xz_own_umount(const char *), xz_own_umount2(const char *, int);
    extern ssize_t xz_own_sendto(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
    extern ssize_t xz_own_recvfrom(int, void *, size_t, int, struct sockaddr *, socklen_t *);
    if (!memcmp((void *)(uintptr_t)0x13ad0c, colour, 8) &&
        xz_hot_code(0x13ad0c, colour, (void *)waveform_colour_three_band, (void **)&stock_waveform_colour))
        xz_log("LIVE_ATTACH: waveform colour stays stock");
    if (!memcmp((void *)(uintptr_t)0xd9fb8, select, 8) &&
        xz_hot_code(0xd9fb8, select, (void *)deck_select_allowed, (void **)&stock_deck_select))
        xz_log("LIVE_ATTACH: deck select stays stock");
    if (import_word(0x4b5b34, "libc.so.6", "umount2", (void *)xz_own_umount2) || import_word(0x4b5b78, "libc.so.6", "umount", (void *)xz_own_umount))
        xz_log("LIVE_ATTACH: USB STOP unmounts as stock does");
    if (import_word(0x4b5810, "libpthread.so.0", "sendto", (void *)xz_own_sendto) || import_word(0x4b5690, "libpthread.so.0", "recvfrom", (void *)xz_own_recvfrom))
        xz_log("LIVE_ATTACH: network clock not observed");
}

static int (*start_display)(void); /* xz_directfb_hook.c, the part of DirectFBCreate that still applies */

static void tell(const char *text)
{
    xz_log(text);
    if (xz_ui_runtime_notice) xz_ui_runtime_notice(text);
}

static int not_held[XZ_ATTACH_GROUPS]; /* armed, but no meeting held every core to the last word */

static unsigned seconds(void)
{
    struct timespec now = {0, 0};
    syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &now); /* glibc 2.13 has it in librt */
    return (unsigned)now.tv_sec;
}

/* The note on the USB that an attach is not finished (live-attach.sh): a USB that still has it is not attached again.
 * The loader removes its own once everything that can be armed at once has run for a while. The audio group can come
 * much later in a player at the staged level, so the note is made again just before it and removed after WATCH_S. The
 * USB may be gone by then: nothing is made in that case, and only the text that was written here is removed. */
#ifndef XZ_ATTACH_WATCH_S
#define XZ_ATTACH_WATCH_S 15u
#endif
static char note_text[40];

static void settle_folder(const char *path)
{
    char folder[300];
    snprintf(folder, sizeof folder, "%s", path);
    char *end = strrchr(folder, '/');
    if (!end) return;
    *end = 0;
    int fd = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) { fsync(fd); close(fd); }
}

static void make_note(void)
{
    const char *path = xz_mods_getenv("XZ_MODS_ATTACH_NOTE");
    int fd = path ? open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : -1;
    note_text[0] = 0;
    if (fd < 0) return;
    snprintf(note_text, sizeof note_text, "audio %d %u\n", (int)getpid(), seconds());
    if (write(fd, note_text, strlen(note_text)) < 0) {}
    fsync(fd);
    close(fd);
    settle_folder(path);
}

static void remove_note(void)
{
    const char *path = xz_mods_getenv("XZ_MODS_ATTACH_NOTE");
    char found[sizeof note_text] = "";
    int fd = path && note_text[0] ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    if (fd < 0) return;
    ssize_t n = read(fd, found, sizeof found - 1);
    close(fd);
    if (n <= 0 || strcmp(found, note_text)) return;
    unlink(path);
    settle_folder(path);
}

/* The counts of every group, for the loader and a person with a shell. The last line is the sign of life: which
 * player, how long this thread has been at work and how often the audio thread has run. */
static void publish_state(void)
{
    static unsigned began, last = ~0u;
    static unsigned long periods;
    char state[700];
    unsigned used = 0, waiting = 0, blocked = 0, armed = 0;
    for (unsigned group = 0; group < XZ_ATTACH_GROUPS; group++) {
        unsigned a = xz_hot_count(group, XZ_HOT_ARMED), w = xz_hot_count(group, XZ_HOT_PENDING), b = xz_hot_count(group, XZ_HOT_BLOCKED);
        used += (unsigned)snprintf(state + used, sizeof state - used, "%s armed=%u waiting=%u blocked=%u%s\n", xz_attach_group_name(group), a, w, b,
                                   not_held[group] ? " all_cores=0" : "");
        if (used >= sizeof state) used = sizeof state - 1;
        armed += a; waiting += w; blocked += b;
    }
    snprintf(state + used, sizeof state - used, "total armed=%u waiting=%u blocked=%u level=%s\n", armed, waiting, blocked,
             level == XZ_ATTACH_FULL ? "full" : "staged");
    used += (unsigned)strlen(state + used);
    if (!began) began = seconds();
    if (last != seconds()) { last = seconds(); periods = xz_hot_audio_periods(); }
    snprintf(state + used, sizeof state - used, "alive pid=%d seconds=%u audio_periods=%lu\n", (int)getpid(), last - began, periods);
    write_state(state);
}

/* The arming order is the group order: what only answers questions first, the audio path last. */
static void *arm_groups(void *unused)
{
    char line[200];
    int told_wait = 0, told_done = 0, noted = 0, failures[XZ_ATTACH_GROUPS] = {0};
    unsigned audio_armed = 0; /* when, while the note is on the USB */
    unsigned map_waits[XZ_ATTACH_GROUPS] = {0};
    uint32_t worst[XZ_ATTACH_GROUPS][2] = {{0}};
    (void)unused;
    for (;;) {
        unsigned waiting = 0, blocked = 0;
        int again = 0, stopped = level == XZ_ATTACH_STAGED && xz_hot_count(XZ_ATTACH_AUDIO, XZ_HOT_PENDING) && decks_stopped();
        if (noted && (audio_armed ? seconds() - audio_armed >= XZ_ATTACH_WATCH_S : !stopped)) { remove_note(); noted = 0; audio_armed = 0; }
        for (unsigned group = 0; group < XZ_ATTACH_GROUPS; group++) {
            struct xz_hot_result r;
            unsigned pending = xz_hot_count(group, XZ_HOT_PENDING);
            if (pending && xz_attach_allowed(group, level, stopped)) {
                if (group == XZ_ATTACH_AUDIO && level == XZ_ATTACH_STAGED && !noted) {
                    make_note(); /* a USB can take its time: then the decks are looked at again */
                    noted = again = 1;
                    break;
                }
                int rc = xz_hot_arm(group, &r);
                if (r.pause_us > worst[group][0]) worst[group][0] = r.pause_us;
                if (r.audio_us > worst[group][1]) worst[group][1] = r.audio_us;
                map_waits[group] += r.map_waits;
                if (rc != 1) {
                    if (group == XZ_ATTACH_SCREEN && !rc && start_display()) xz_log("LIVE_ATTACH: display refused");
                    snprintf(line, sizeof line, "LIVE_ATTACH: group=%s %s words=%u held_us=%u audio_core_us=%u all_cores=%d meetings=%u map_waits=%u slept=%d",
                             xz_attach_group_name(group), rc ? "REFUSED, player code put back" : "armed", r.written,
                             (unsigned)worst[group][0], (unsigned)worst[group][1], r.exclusive, (unsigned)failures[group] + r.attempts,
                             map_waits[group], r.slept);
                    if (!rc && !r.exclusive) not_held[group] = 1;
                    if (group == XZ_ATTACH_AUDIO) audio_armed = seconds();
                    xz_log(line);
                } else if (++failures[group] == 50) {
                    snprintf(line, sizeof line, "LIVE_ATTACH: group=%s waits: the cores did not meet 50 times",
                             xz_attach_group_name(group));
                    xz_log(line);
                }
                publish_state();
                usleep(100000); /* one short pause of the player at a time */
                if (rc == 1) { again = 1; break; } /* the next group only after this one */
            }
            waiting += xz_hot_count(group, XZ_HOT_PENDING);
            blocked += xz_hot_count(group, XZ_HOT_BLOCKED);
        }
        if (again) continue;
        publish_state();
        if (!waiting && !told_done) {
            told_done = 1;
            tell(blocked ? "XZ MODS LOADED IN PART: RESTART THE XZ FOR THE REST"
                         : "XZ MODS LOADED. DECK 3/4 AND THE LOADING PICTURE NEED A RESTART");
        } else if (waiting && !told_wait && waiting == xz_hot_count(XZ_ATTACH_AUDIO, XZ_HOT_PENDING)) {
            told_wait = 1;
            tell("XZ MODS LOADED. FOR STEMS AND KEY STOP BOTH DECKS, THEN LOAD");
        }
        /* A module may register a hook later (a setting turned on): the look stays, at one a second. */
        usleep(waiting ? 250000 : 1000000);
    }
    return NULL;
}

int xz_mods_attach_v1(const char *config_path)
{
    pthread_t thread;
    if (xz_runtime_started() || xz_attach_hot()) return XZ_ATTACH_ALREADY;
    if (read_config(config_path)) return XZ_ATTACH_BAD_CONFIG;
    if (!xz_runtime_player_known()) return XZ_ATTACH_UNKNOWN_PLAYER;
    /* Keys are given out lowest first. The display receiver was opened before this library, so its key is not later. */
    char line[100];
    snprintf(line, sizeof line, "LIVE_ATTACH: thread storage key %u, glibc needs no memory for keys below 32", xz_emutls_key());
    xz_log(line);
    if (xz_emutls_key() >= 32) return XZ_ATTACH_LATE_KEY;
    start_display = (int (*)(void))dlsym(RTLD_DEFAULT, "xz_receiver_attach_v1");
    if (!start_display) return XZ_ATTACH_NO_DISPLAY;
    if (xz_hot_prepare(xz_attach_place_of)) return XZ_ATTACH_NO_ROOM;
    __atomic_store_n(&hot, 1, __ATOMIC_RELEASE);
    int answer = xz_runtime_attach_start();
    if (answer) return answer;
    register_extras();
    if (XZ_WORKER_CREATE(&thread, arm_groups, NULL)) return XZ_ATTACH_START_REFUSED;
    pthread_detach(thread);
    return XZ_ATTACH_OK;
}
#endif
