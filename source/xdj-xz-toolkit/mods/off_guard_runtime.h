/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* The part of off_guard.c that runs in the player: only there. Two threads. The watcher reads memory and /proc/self and
 * talks to the panel's controller; it never touches a stick, so a stick that answers nothing cannot hold it. The
 * helper does everything that touches a stick, and the watcher waits for it only so long. Neither uses malloc, stdio
 * streams or a lock: the thread they stand in for may be stuck inside any of them. */
#include "clock_compat.h"
#include "xz_thread.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/loop.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#define OG_OFF "/dev/shm/xz-off-guard.off"
#define OG_HOLD "/dev/shm/xz-off-guard.hold"
#define OG_OWN_MOUNT "/dev/shm/xz-off-guard-stick"
#define OG_REPORT "xz-off-guard.txt"
#define OG_SEEN "xz-off-guard.seen.txt"
#define OG_HELPER_MS 25000u /* the report, the sync and the unmounts together; then the power is cut without them */

static uint32_t og_now(void)
{
    struct timespec t = {0, 0};
    (void)xz_clock_gettime_compat(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static void og_sleep(unsigned ms)
{
    struct timespec t = {(time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L};
    while (nanosleep(&t, &t) && errno == EINTR) {}
}
static int og_read(void *context, uint32_t address, void *out, size_t n) { (void)context; return xz_read_memory(address, out, n); }
static int og_file(const char *path, char *out, size_t cap)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC), n = 0;
    if (fd < 0) return -1;
    while ((size_t)n + 1 < cap) {
        ssize_t got = read(fd, out + n, cap - 1 - (size_t)n);
        if (got <= 0) break;
        n += (int)got;
    }
    close(fd);
    out[n] = 0;
    return n;
}
static void og_say(const char *format, ...)
{
    char line[400];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    xz_log(line); /* one open and one write (xz_log_file.h) */
}

/* ---- the key, from the main thread ---- */
static uint32_t og_key_event; /* 0 none, 1 off, 2 another operation; taken by the watcher */
static int og_main_tid;
#ifdef XZ_OFF_GUARD_TEST
static int og_hold; /* test builds: 1 the main thread stops at the key, 2 stock's last bit never goes */
static uint32_t og_hold_late_ms;
#endif
void xz_off_guard_key(unsigned code, unsigned operation)
{
    if (code != XZ_OG_KEY) return;
    __atomic_store_n(&og_main_tid, (int)syscall(SYS_gettid), __ATOMIC_RELAXED);
    if (operation == XZ_OG_KEY_OFF) __atomic_store_n(&og_key_event, 1u, __ATOMIC_RELEASE);
    else { uint32_t none = 0; (void)__atomic_compare_exchange_n(&og_key_event, &none, 2u, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED); }
#ifdef XZ_OFF_GUARD_TEST
    if (operation == XZ_OG_KEY_OFF && __atomic_load_n(&og_hold, __ATOMIC_ACQUIRE) == 1) for (;;) og_sleep(3600000u);
#endif
}

/* ---- the main thread: does it run, and where does it wait ---- */
static int og_main_moves(int tid, uint32_t *moves)
{
    char path[64], text[1536];
    snprintf(path, sizeof path, "/proc/self/task/%d/status", tid);
    if (og_file(path, text, sizeof text) <= 0) return -1;
    uint32_t sum = 0;
    int found = 0;
    for (const char *at = text; (at = strstr(at, "ctxt_switches:")); found++) {
        at += 14;
        while (*at == ' ' || *at == '\t') at++;
        uint32_t value = 0;
        while (*at >= '0' && *at <= '9') value = value * 10u + (uint32_t)(*at++ - '0');
        sum += value;
    }
    if (found != 2) return -1;
    *moves = sum;
    return 0;
}
/* "S in futex_wait_queue_me": the state letter of /proc/.../stat and the kernel function it sleeps in. */
static void og_thread_state(int tid, char *out, size_t cap, char *name, size_t name_cap)
{
    char path[64], text[512], where[64] = "";
    char state = '?';
    snprintf(path, sizeof path, "/proc/self/task/%d/stat", tid);
    if (name_cap) name[0] = 0;
    if (og_file(path, text, sizeof text) > 0) {
        char *open_at = strchr(text, '('), *close_at = strrchr(text, ')');
        if (open_at && close_at && close_at > open_at) {
            if (close_at[1] == ' ' && close_at[2]) state = close_at[2];
            *close_at = 0;
            if (name_cap) snprintf(name, name_cap, "%s", open_at + 1);
        }
    }
    snprintf(path, sizeof path, "/proc/self/task/%d/wchan", tid);
    if (og_file(path, where, sizeof where) > 0) where[strcspn(where, "\n")] = 0;
    snprintf(out, cap, "%c in %s", state, where[0] && strcmp(where, "0") ? where : "nothing");
}
struct og_entry { uint64_t ino; int64_t off; unsigned short length; unsigned char type; char name[]; };
/* The numbered names of a /proc folder, one call at a time: no opendir, which allocates. */
static int og_numbers(const char *folder, int *out, int cap)
{
    int fd = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC), n = 0;
    if (fd < 0) return 0;
    char block[2048];
    for (;;) {
        long got = syscall(SYS_getdents64, fd, block, sizeof block);
        if (got <= 0) break;
        for (long at = 0; at < got;) {
            const struct og_entry *entry = (const void *)(block + at);
            at += entry->length;
            if (entry->name[0] < '0' || entry->name[0] > '9' || n >= cap) continue;
            int value = 0;
            for (const char *c = entry->name; *c >= '0' && *c <= '9'; c++) value = value * 10 + (*c - '0');
            out[n++] = value;
        }
    }
    close(fd);
    return n;
}

/* ---- the stick that carries the loader (the helper thread's) ---- */
static struct { char point[96], source[64], type[16]; int known, mounted; } og_loader;
static int og_stick_off, og_told;
struct og_mount { char source[64], point[96], type[16]; };
static int og_mounts(struct og_mount *out, int cap)
{
    static char text[8192];
    int n = 0;
    if (og_file("/proc/mounts", text, sizeof text) <= 0) return 0;
    for (char *line = text, *next; line && *line && n < cap; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *point = strchr(line, ' '), *type = point ? strchr(point + 1, ' ') : NULL, *end = type ? strchr(type + 1, ' ') : NULL;
        if (!end) continue;
        *point++ = 0; *type++ = 0; *end = 0;
        if (strncmp(point, "/media/usb", 10) || strlen(point) >= sizeof out->point || strlen(line) >= sizeof out->source || strlen(type) >= sizeof out->type) continue;
        strcpy(out[n].source, line); strcpy(out[n].point, point); strcpy(out[n].type, type);
        n++;
    }
    return n;
}
static void og_first_line(const char *point)
{
    char path[160], seen[160], text[600];
    snprintf(path, sizeof path, "%s/" OG_REPORT, point);
    snprintf(seen, sizeof seen, "%s/" OG_SEEN, point);
    if (og_file(path, text, sizeof text) <= 0) return;
    text[strcspn(text, "\r\n")] = 0;
    const int kept = !rename(path, seen);
    og_say("OFF GUARD last time: %.300s (%s on the stick)", text, kept ? "kept as " OG_SEEN : "still " OG_REPORT);
}
/* Every ten seconds while nothing is on: where the loader's stick is, its switch file, an earlier report. */
static void og_look_at_sticks(void)
{
    static struct og_mount mounts[16];
    char path[160];
    int n = og_mounts(mounts, 16), found = 0;
    for (int i = 0; i < n && !found; i++) {
        snprintf(path, sizeof path, "%s/autoexec.bin", mounts[i].point);
        if (access(path, F_OK)) continue;
        found = 1;
        strcpy(og_loader.point, mounts[i].point); strcpy(og_loader.source, mounts[i].source); strcpy(og_loader.type, mounts[i].type);
        og_loader.known = 1;
        snprintf(path, sizeof path, "%s/xz-off-guard.off", mounts[i].point);
        __atomic_store_n(&og_stick_off, !access(path, F_OK), __ATOMIC_RELAXED);
        if (!og_told) { og_told = 1; og_first_line(mounts[i].point); }
#ifdef XZ_OFF_GUARD_TEST
        snprintf(path, sizeof path, "%s/xz-off-guard.hold", mounts[i].point);
        char hold[32];
        if (og_file(path, hold, sizeof hold) > 0) { /* once: the file goes, what it asked for stays until the unit is off */
            (void)unlink(path);
            int fd = open(OG_HOLD, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (fd >= 0) { (void)!write(fd, hold, strlen(hold)); close(fd); }
        }
#endif
    }
    og_loader.mounted = found;
#ifdef XZ_OFF_GUARD_TEST
    char hold[32];
    int mode = 0;
    if (og_file(OG_HOLD, hold, sizeof hold) > 0) {
        mode = !strncmp(hold, "stuck", 5) ? 1 : !strncmp(hold, "mask", 4) ? 2 : 0;
        uint32_t seconds = 0;
        for (const char *c = hold + 4; mode == 2 && *c; c++) if (*c >= '0' && *c <= '9') seconds = seconds * 10u + (uint32_t)(*c - '0');
        __atomic_store_n(&og_hold_late_ms, seconds >= 25u && seconds <= 600u ? seconds * 1000u : 0u, __ATOMIC_RELAXED);
    }
    if (mode != __atomic_load_n(&og_hold, __ATOMIC_RELAXED)) og_say("OFF GUARD TEST BUILD: the next switch-off is held (%d: 1 main thread stopped at the key, 2 stock's end kept back)", mode);
    __atomic_store_n(&og_hold, mode, __ATOMIC_RELEASE);
#endif
}

/* ---- the report (the helper thread's) ---- */
static char og_text[24576];
static size_t og_used;
static char og_head[2048]; /* the watcher's lines, fixed before the helper is asked */
static void og_add_threads(void)
{
    static int tids[256];
    int n = og_numbers("/proc/self/task", tids, 256), main_tid = __atomic_load_n(&og_main_tid, __ATOMIC_RELAXED);
    og_used = put(og_text, sizeof og_text, og_used, "threads of the player (%d), the main one is %d:\n", n, main_tid);
    for (int i = 0; i < n && i < 200; i++) {
        char state[96], name[32];
        og_thread_state(tids[i], state, sizeof state, name, sizeof name);
        og_used = put(og_text, sizeof og_text, og_used, " %d %s %s\n", tids[i], name, state);
    }
}
/* Who holds a stick: descriptors, working folders and mapped files of every process, and loop devices. */
static void og_add_holders(void)
{
    static int pids[256], fds[1024];
    static char maps[65536];
    char path[64], target[256], name[32];
    int n = og_numbers("/proc", pids, 256), lines = 0;
    og_used = put(og_text, sizeof og_text, og_used, "who holds a stick:\n");
    for (int i = 0; i < n && lines < 60; i++) {
        snprintf(path, sizeof path, "/proc/%d/comm", pids[i]);
        if (og_file(path, name, sizeof name) <= 0) continue;
        name[strcspn(name, "\n")] = 0;
        snprintf(path, sizeof path, "/proc/%d/cwd", pids[i]);
        ssize_t got = readlink(path, target, sizeof target - 1);
        if (got > 0 && (target[got] = 0, !strncmp(target, "/media/usb", 10))) { og_used = put(og_text, sizeof og_text, og_used, " %d %s works in %s\n", pids[i], name, target); lines++; }
        snprintf(path, sizeof path, "/proc/%d/fd", pids[i]);
        int count = og_numbers(path, fds, 1024), shown = 0, held = 0;
        for (int k = 0; k < count; k++) {
            snprintf(path, sizeof path, "/proc/%d/fd/%d", pids[i], fds[k]);
            got = readlink(path, target, sizeof target - 1);
            if (got <= 0 || (target[got] = 0, strncmp(target, "/media/usb", 10))) continue;
            held++;
            if (shown < 10) { og_used = put(og_text, sizeof og_text, og_used, " %d %s has open %d: %s\n", pids[i], name, fds[k], target); shown++; lines++; }
        }
        if (held > shown) og_used = put(og_text, sizeof og_text, og_used, " %d %s has %d more open\n", pids[i], name, held - shown);
        snprintf(path, sizeof path, "/proc/%d/maps", pids[i]);
        int fd = open(path, O_RDONLY | O_CLOEXEC), mapped = 0;
        if (fd < 0) continue;
        size_t have = 0;
        for (;;) { /* line by line through a window: the player's map is far longer than it */
            ssize_t more = read(fd, maps + have, sizeof maps - 1 - have);
            if (more <= 0) break;
            have += (size_t)more;
            maps[have] = 0;
            char *line = maps, *end;
            while ((end = strchr(line, '\n'))) {
                *end = 0;
                const char *file = strstr(line, "/media/usb");
                if (file && mapped++ < 6) { og_used = put(og_text, sizeof og_text, og_used, " %d %s has mapped %s\n", pids[i], name, file); lines++; }
                line = end + 1;
            }
            have = strlen(line);
            memmove(maps, line, have);
            if (have >= sizeof maps - 1) have = 0;
        }
        close(fd);
        if (mapped > 6) og_used = put(og_text, sizeof og_text, og_used, " %d %s has %d more mapped\n", pids[i], name, mapped - 6);
    }
    for (int k = 0; k < 8; k++) {
        snprintf(path, sizeof path, "/sys/block/loop%d/loop/backing_file", k);
        if (og_file(path, target, sizeof target) > 0) target[strcspn(target, "\n")] = 0;
        else {
            struct loop_info64 info;
            memset(&info, 0, sizeof info);
            snprintf(path, sizeof path, "/dev/loop%d", k);
            int fd = open(path, O_RDONLY | O_CLOEXEC);
            int bad = fd < 0 || ioctl(fd, LOOP_GET_STATUS64, &info);
            if (fd >= 0) close(fd);
            if (bad) continue;
            info.lo_file_name[sizeof info.lo_file_name - 1] = 0;
            snprintf(target, sizeof target, "%s", (const char *)info.lo_file_name);
        }
        og_used = put(og_text, sizeof og_text, og_used, " loop%d reads %s\n", k, target);
    }
}
static int og_write_all(int fd, const char *text, size_t n)
{
    while (n) {
        ssize_t done = write(fd, text, n);
        if (done <= 0) return -1;
        text += done; n -= (size_t)done;
    }
    return fsync(fd);
}
/* The report's file on the loader's stick; when stock has unmounted a FAT stick already, it is mounted once more, aside. */
static int og_report_open(int *own_mount, int may_mount)
{
    char path[160];
    *own_mount = 0;
    if (!og_loader.known) return -1;
    snprintf(path, sizeof path, "%s/autoexec.bin", og_loader.point);
    if (access(path, F_OK)) {
        if (!may_mount || strcmp(og_loader.type, "vfat")) return -1;
        (void)mkdir(OG_OWN_MOUNT, 0700);
        if (mount(og_loader.source, OG_OWN_MOUNT, "vfat", MS_NOATIME, NULL)) return -1;
        *own_mount = 1;
        snprintf(path, sizeof path, OG_OWN_MOUNT "/" OG_REPORT);
    } else snprintf(path, sizeof path, "%s/" OG_REPORT, og_loader.point);
    return open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
}
/* A stick is let go: unmounted, or made read-only where something still holds it. Never by force, never lazily. */
static void og_let_go(const char *point)
{
    int result = syscall(SYS_umount2, point, 0) ? errno : 0, read_only = -1;
    if (result == EBUSY) read_only = mount(NULL, point, NULL, MS_REMOUNT | MS_RDONLY, NULL) ? errno : 0;
    og_used = put(og_text, sizeof og_text, og_used, "%s: unmount %s", point, result ? strerror(result) : "done");
    if (read_only >= 0) og_used = put(og_text, sizeof og_text, og_used, ", read-only %s", read_only ? strerror(read_only) : "done");
    og_used = put(og_text, sizeof og_text, og_used, "\n");
}
static uint32_t og_job, og_job_done; /* odd: a note; even: the real thing */
static int og_watching; /* the switch was pressed: the helper leaves the sticks alone until it is asked */
static void og_helper_job(int act)
{
    static struct og_mount mounts[16];
    int own = 0;
    og_used = put(og_text, sizeof og_text, 0, "%s", og_head);
    og_add_threads();
    og_add_holders();
    int fd = og_report_open(&own, act);
    const int written = fd >= 0 && !og_write_all(fd, og_text, og_used);
    if (!act) {
        if (fd >= 0) close(fd);
        og_say("OFF GUARD the unit is still on %u s after the power switch; what the player waits for is %s", XZ_OG_NOTE_MS / 1000u,
               written ? "in " OG_REPORT " on the stick" : "not written: the loader's stick is not mounted");
        return;
    }
    size_t first = og_used;
    sync();
    int n = og_mounts(mounts, 16);
    for (int i = 0; i < n; i++) if (strcmp(mounts[i].point, og_loader.point)) og_let_go(mounts[i].point);
    if (fd >= 0) { (void)og_write_all(fd, og_text + first, og_used - first); close(fd); }
    if (own) { (void)syscall(SYS_umount2, OG_OWN_MOUNT, 0); }
    else if (og_loader.known) for (int i = 0; i < n; i++) if (!strcmp(mounts[i].point, og_loader.point)) og_let_go(mounts[i].point);
    fd = open("/dev/shm/" OG_REPORT, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); /* for a unit that stays on after all */
    if (fd >= 0) { (void)!write(fd, og_text, og_used); close(fd); }
    og_say("OFF GUARD report %s; everything synced, the sticks let go", written ? "written to " OG_REPORT " on the loader's stick" : "NOT written to a stick");
}
static void *og_helper(void *unused)
{
    (void)unused;
    uint32_t looked = og_now() - 10000u;
    for (;;) {
        const uint32_t job = __atomic_load_n(&og_job, __ATOMIC_ACQUIRE);
        if (job != og_job_done) {
            og_helper_job(!(job & 1u));
            __atomic_store_n(&og_job_done, job, __ATOMIC_RELEASE);
        } else if ((uint32_t)(og_now() - looked) >= 10000u && !__atomic_load_n(&og_watching, __ATOMIC_ACQUIRE)) {
            og_look_at_sticks();
            looked = og_now();
        }
        og_sleep(100u);
    }
    return NULL;
}

/* ---- the cut (the watcher's) ---- */
/* What PanelComController::timerCallback sends when +0x50 is set (0x26b868 to 0x26b910), from this thread. */
static int og_send_cut(uint32_t panel)
{
    uint32_t vt, peer, peer_vt, write_fn, bytes;
    const uint32_t frame = panel + 0x94u;
    if (og_read(NULL, frame, &vt, 4) || vt != VT_EUP || og_read(NULL, panel + 0x54u, &peer, 4) || !peer || og_read(NULL, peer, &peer_vt, 4) ||
        og_read(NULL, peer_vt + 8u, &write_fn, 4) || write_fn != FN_WRITE || og_read(NULL, panel + 0xa0u, &bytes, 4) || bytes != frame + 20u) return -1;
#if defined(__arm__)
    unsigned char mute = 0;
    (void)og_read(NULL, MUTE_BYTE, &mute, 1);
    memset((void *)(uintptr_t)(frame + 20u), 0, 116u);                  /* clearDataFormat */
    *(volatile unsigned char *)(uintptr_t)(panel + 0x114u) = 'S';
    *(volatile unsigned char *)(uintptr_t)(panel + 0x116u) = mute;
    const uint32_t sum = ((uint32_t (*)(void *))(uintptr_t)FN_CRC)((void *)(uintptr_t)frame);
    *(volatile uint32_t *)(uintptr_t)(frame + 0x84u) = sum << 16;      /* getCrcAdress */
    return ((int (*)(void *, int, unsigned, unsigned, unsigned, uint32_t *, int))(uintptr_t)FN_WRITE)(
        (void *)(uintptr_t)peer, 0, 0u, 0u, 1u, (uint32_t *)(uintptr_t)bytes, 116);
#else
    return -1;
#endif
}
static void og_cut(const struct xz_og_stock *stock)
{
#if defined(__arm__)
    *(volatile unsigned char *)(uintptr_t)(stock->panel + 0x50u) = 1; /* PowerManager::goStandby */
#endif
    og_say("OFF GUARD the panel's controller is asked to cut the power, as the player does at its end");
    og_sleep(2000u); /* a main thread that runs has sent it a hundred times by now */
    og_say("OFF GUARD still on: the main thread does not send, the frame is sent from here");
    int result = 0;
    for (unsigned i = 0; i < 1500u; i++) { result = og_send_cut(stock->panel); og_sleep(20u); }
    og_say("OFF GUARD the unit is still on after 30 s of asking (last result %d); it needs its plug pulled. Asked once a second from now", result);
    for (;;) { (void)og_send_cut(stock->panel); og_sleep(1000u); }
}

static void *og_watch(void *unused)
{
    (void)unused;
    static struct xz_og_guard guard;
    static struct xz_og_stock stock;
    int was_off = 0, unreadable = 0;
    for (;;) {
        struct xz_og_seen seen;
        memset(&seen, 0, sizeof seen);
        const int key = (int)__atomic_exchange_n(&og_key_event, 0u, __ATOMIC_ACQ_REL);
        if (!guard.armed && !key) { og_sleep(250u); continue; }
        seen.now_ms = og_now();
        seen.key = key;
        seen.off = !access(OG_OFF, F_OK) || __atomic_load_n(&og_stick_off, __ATOMIC_RELAXED);
        if (seen.off && !was_off) og_say("OFF GUARD the power switch was pressed; the guard is switched off by a file and does nothing");
        was_off = seen.off;
        const int valid = !xz_og_stock_read(og_read, NULL, &stock);
        if (!valid && !seen.off) { /* not the objects of firmware 1.26: nothing is known, so nothing is done */
            if (!unreadable++) og_say("OFF GUARD the power switch was pressed, but the player's objects are not as expected: nothing is done");
            memset(&guard, 0, sizeof guard);
            og_sleep(250u);
            continue;
        }
        seen.begun = stock.begun; seen.asked = stock.asked; seen.rec_closing = stock.rec_closing;
        const int tid = __atomic_load_n(&og_main_tid, __ATOMIC_RELAXED);
        seen.main_known = tid > 0 && !og_main_moves(tid, &seen.main_moves);
#ifdef XZ_OFF_GUARD_TEST
        guard.late_ms = __atomic_load_n(&og_hold_late_ms, __ATOMIC_RELAXED);
        if (__atomic_load_n(&og_hold, __ATOMIC_ACQUIRE) == 2 && stock.begun && !stock.asked && guard.armed)
            __atomic_or_fetch((uint32_t *)(uintptr_t)(stock.power + 0x7cu), 0x80000000u, __ATOMIC_RELAXED); /* a receiver that never answers */
#endif
        const int armed_before = guard.armed;
        const enum xz_og_do answer = xz_og_step(&guard, &seen);
        __atomic_store_n(&og_watching, guard.armed, __ATOMIC_RELEASE);
        if (guard.armed && !armed_before) og_say("OFF GUARD the power switch was pressed; the unit is given %u s (%u if the player's main thread stands still)",
                                                 (guard.late_ms ? guard.late_ms : XZ_OG_LATE_MS) / 1000u, XZ_OG_STUCK_FROM_MS / 1000u);
        if (!guard.armed && armed_before && !seen.off) og_say("OFF GUARD the power switch was taken back before the player began: the watch is over");
        if (answer != XZ_OG_WAIT) {
            char main_state[96] = "unknown";
            if (tid > 0) og_thread_state(tid, main_state, sizeof main_state, NULL, 0);
            (void)xz_og_stock_text(og_head, sizeof og_head, answer, seen.now_ms - guard.key_ms, &stock, main_state);
            og_say("OFF GUARD %.*s", (int)strcspn(og_head, "\n"), og_head);
            const uint32_t job = (__atomic_load_n(&og_job, __ATOMIC_RELAXED) | 1u) + (answer == XZ_OG_NOTE ? 2u : 1u); /* odd: note */
            __atomic_store_n(&og_job, job, __ATOMIC_RELEASE);
            if (answer != XZ_OG_NOTE) {
                const uint32_t asked_at = og_now();
                while (__atomic_load_n(&og_job_done, __ATOMIC_ACQUIRE) != job && (uint32_t)(og_now() - asked_at) < OG_HELPER_MS) og_sleep(50u);
                if (__atomic_load_n(&og_job_done, __ATOMIC_ACQUIRE) != job) og_say("OFF GUARD the report and the sync did not end in %u s: a stick does not answer", OG_HELPER_MS / 1000u);
                og_cut(&stock);
            }
        }
        og_sleep(100u);
    }
    return NULL;
}
int xz_off_guard_start(void)
{
    static int started;
    pthread_t thread;
    if (started) return 0;
    if (xz126_off_guard_check(og_read, NULL)) return -1;
    if (XZ_THREAD_CREATE(&thread, og_helper, NULL)) return -1;
    pthread_detach(thread);
    if (XZ_THREAD_CREATE(&thread, og_watch, NULL)) return -1;
    pthread_detach(thread);
    started = 1;
    return 0;
}
