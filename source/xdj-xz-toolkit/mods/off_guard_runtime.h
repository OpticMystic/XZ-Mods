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
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include "recorder_state.h"
#define OG_OFF "/dev/shm/xz-off-guard.off"
#define OG_HOLD "/dev/shm/xz-off-guard.hold"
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
/* Where the main thread is: it is asked by a signal (its handler stores three registers and returns; a thread that
 * waits in the kernel takes it and goes on waiting), and its stack is then read from the watcher through the guarded
 * reads, so a bad address ends the reading and nothing else. Asked for every report of the whole (at the key, 3, 8 and 20 s
 * after it, and when the guard acts), not for the lines in between. Every word that points into code is named by the file it is in, so the way it came reads
 * "rbp 0x29d7bc" or "libxz-mods.so+0x1a2b4". */
#define OG_SIGNAL (SIGRTMAX - 5)
static struct { int tid; uint32_t want, have; uintptr_t pc, lr, sp; } og_where;
static void og_where_handler(int number, siginfo_t *info, void *context)
{
    (void)number; (void)info;
    const int error = errno;
    if ((int)syscall(SYS_gettid) == og_where.tid && __atomic_load_n(&og_where.want, __ATOMIC_ACQUIRE)) {
#if defined(__arm__)
        const ucontext_t *u = context;
        og_where.pc = u->uc_mcontext.arm_pc; og_where.lr = u->uc_mcontext.arm_lr; og_where.sp = u->uc_mcontext.arm_sp;
#else
        og_where.pc = og_where.lr = 0; og_where.sp = (uintptr_t)&context;
#endif
        __atomic_store_n(&og_where.have, 1u, __ATOMIC_RELEASE);
    }
    errno = error;
}
#if defined(__arm__)
static int og_peek(uintptr_t address, void *out, size_t n) { return xz_read_memory((uint32_t)address, out, n); }
#else
__attribute__((no_sanitize("address"))) static int og_peek(uintptr_t address, void *out, size_t n)
{
    for (size_t i = 0; i < n; i++) ((unsigned char *)out)[i] = ((const volatile unsigned char *)address)[i]; /* a host test's own stack */
    return 0;
}
#endif
struct og_code { uintptr_t start, end, offset; char name[28]; };
static int og_code_ranges(struct og_code *out, int cap)
{
    static char window[8192];
    int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC), n = 0;
    size_t have = 0;
    if (fd < 0) return 0;
    for (;;) {
        ssize_t more = read(fd, window + have, sizeof window - 1 - have);
        if (more <= 0) break;
        have += (size_t)more;
        window[have] = 0;
        char *line = window, *end;
        while ((end = strchr(line, '\n'))) {
            *end = 0;
            uintptr_t value[3] = {0, 0, 0};
            const char *c = line, *perms = NULL;
            for (int k = 0; k < 3; k++) { /* "start-end perms offset ..." */
                while ((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f')) value[k] = value[k] << 4 | (uintptr_t)(*c <= '9' ? *c - '0' : *c - 'a' + 10), c++;
                if (k == 0 && *c == '-') c++;
                else if (k == 1 && *c == ' ' && strlen(c) > 6) { perms = c + 1; c += 6; }
                else break;
            }
            const char *slash = strrchr(line, '/');
            if (perms && perms[2] == 'x' && n < cap) {
                out[n].start = value[0]; out[n].end = value[1]; out[n].offset = value[2];
                snprintf(out[n].name, sizeof out[n].name, "%s", slash ? slash + 1 : "code"); /* no name: memory that was made executable */
                n++;
            }
            line = end + 1;
        }
        have = strlen(line);
        memmove(window, line, have);
        if (have >= sizeof window - 1) have = 0;
    }
    close(fd);
    return n;
}
static size_t og_code_name(char *out, size_t cap, size_t used, const struct og_code *code, int codes, uintptr_t address, const char *before)
{
    for (int i = 0; i < codes; i++) {
        if (address < code[i].start || address >= code[i].end) continue;
        if (code[i].start < 0x1000000u) return put(out, cap, used, "%s%s 0x%lx", before, code[i].name, (unsigned long)address);
        return put(out, cap, used, "%s%s+0x%lx", before, code[i].name, (unsigned long)(address - code[i].start + code[i].offset));
    }
    return used;
}
/* One line into out: where the thread is and the code addresses on its stack, nearest first. */
static size_t og_where_ask(char *out, size_t cap, size_t used, int tid)
{
    static struct og_code code[96];
    struct sigaction now;
    if (tid <= 0 || sigaction(OG_SIGNAL, NULL, &now) || now.sa_sigaction != og_where_handler) return used;
    og_where.tid = tid;
    __atomic_store_n(&og_where.have, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&og_where.want, 1u, __ATOMIC_RELEASE);
    if (!syscall(SYS_tgkill, getpid(), tid, OG_SIGNAL))
        for (int i = 0; i < 30 && !__atomic_load_n(&og_where.have, __ATOMIC_ACQUIRE); i++) og_sleep(10u);
    __atomic_store_n(&og_where.want, 0u, __ATOMIC_RELEASE);
    if (!__atomic_load_n(&og_where.have, __ATOMIC_ACQUIRE)) return put(out, cap, used, "main thread's way: it did not answer a signal in 300 ms\n");
    const int codes = og_code_ranges(code, 96);
    used = put(out, cap, used, "main thread's way:");
    size_t mark = used;
    used = og_code_name(out, cap, used, code, codes, og_where.pc, " at ");
    used = og_code_name(out, cap, used, code, codes, og_where.lr, ", from ");
    if (used == mark) used = put(out, cap, used, " at 0x%lx", (unsigned long)og_where.pc);
    used = put(out, cap, used, "; on its stack:");
    int named = 0;
#if defined(__arm__)
    const unsigned most = 2048u;
#else
    const unsigned most = 1024u; /* a host test's thread has this much above it */
#endif
    for (unsigned i = 0; i < most && named < 32; i++) {
        uintptr_t value;
        if (og_peek(og_where.sp + i * sizeof value, &value, sizeof value)) break;
        mark = used;
        used = og_code_name(out, cap, used, code, codes, value, " ");
        if (used != mark) named++;
    }
    return put(out, cap, used, "\n");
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

/* ---- where the report goes (the helper thread's) ----
 * The report's file is laid out beforehand on the stick that carries the loader, beside autoexec.bin: OG_FILE_BYTES
 * long, and only ever written over in place through the file system, so a write needs no new room (a first write to a
 * large FAT stick can search its table for 20 s) and is over in some milliseconds. A second copy goes to another
 * stick only where such a file already lies in the diary's folder. Nothing is ever written to a stick in any other
 * way: every file this module opens for writing goes through og_open_write, which takes a file below /media/usb or in
 * /dev/shm and nothing else, never a device. Once a stick is not mounted any more, or a write to it failed or took
 * longer than OG_WRITE_MS, it is not written to again while the watch lasts, also not when it is mounted again. */
#define OG_FILE_BYTES 32768u
#define OG_HEAD_BYTES 2048u /* the first lines have this much of the file, so they can be written alone */
#define OG_WRITE_MS 200u
#define OG_WORDS "XZ OFF GUARD "
#ifndef OG_MOUNTS
#define OG_MOUNTS "/proc/mounts"
#endif
#define OG_EMPTY OG_WORDS "file: nothing to report. XZ Mods writes here what the player waited for when a switch-off did not end by itself.\n"
struct og_mount { char source[64], point[96], type[16]; int read_only; };
struct og_place { int known, closed; char point[96], source[64], path[208]; size_t written; };
static struct og_place og_places[2]; /* the loader's stick; another stick */
static int og_stick_off, og_places_open;
static uint32_t og_started_ms;
static char og_page[OG_FILE_BYTES];
#pragma weak xz_recorder_state
static int og_open_write(const char *path, int flags)
{
    if ((strncmp(path, "/media/usb", 10) && strncmp(path, "/dev/shm/", 9)) || strstr(path, "/../")) { errno = EPERM; return -1; }
    return open(path, flags | O_CLOEXEC, 0644);
}
static int og_mounts(struct og_mount *out, int cap)
{
    static char text[8192];
    int n = 0;
    if (og_file(OG_MOUNTS, text, sizeof text) <= 0) return 0;
    for (char *line = text, *next; line && *line && n < cap; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *point = strchr(line, ' '), *type = point ? strchr(point + 1, ' ') : NULL, *options = type ? strchr(type + 1, ' ') : NULL;
        if (!options) continue;
        *point++ = 0; *type++ = 0; *options++ = 0;
        if (strncmp(point, "/media/usb", 10) || strlen(point) >= sizeof out->point || strlen(line) >= sizeof out->source || strlen(type) >= sizeof out->type) continue;
        strcpy(out[n].source, line); strcpy(out[n].point, point); strcpy(out[n].type, type);
        out[n].read_only = !strncmp(options, "ro,", 3) || !strncmp(options, "ro ", 3);
        n++;
    }
    return n;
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
/* The file of one stick. create: it is made when it is not there, once: never in the player's first minute, never
 * while the player records, never on a read-only stick or one with less than 64 MiB of room. An earlier report in it is
 * said once and marked as said, in place. A file of that name that is not this one is left alone, and then nothing
 * is written to that stick. */
static void og_place_look(struct og_place *place, const struct og_mount *mount, const char *folder, int create)
{
    struct og_place now;
    struct stat st;
    struct statvfs room;
    char head[400];
    memset(&now, 0, sizeof now);
    strcpy(now.point, mount->point); strcpy(now.source, mount->source);
    snprintf(now.path, sizeof now.path, "%s%s/xz-off-guard.txt", mount->point, folder);
    if (place->known && !strcmp(place->path, now.path) && !strcmp(place->source, now.source)) { place->closed = 0; return; }
    *place = now;
    int fd = og_open_write(now.path, O_RDWR);
    if (fd < 0 && errno == ENOENT && create && !mount->read_only && (uint32_t)(og_now() - og_started_ms) >= 60000u &&
        !statvfs(mount->point, &room) && (uint64_t)room.f_bavail * room.f_frsize >= (64u << 20)) {
        struct xz_recorder_state recorder;
        if (xz_recorder_state && !xz_recorder_state(&recorder) && recorder.recording) return;
        fd = og_open_write(now.path, O_RDWR | O_CREAT | O_EXCL);
        if (fd < 0) return;
        memset(og_page, '\n', OG_FILE_BYTES);
        memcpy(og_page, OG_EMPTY, sizeof OG_EMPTY - 1);
        if (og_write_all(fd, og_page, OG_FILE_BYTES)) { close(fd); (void)unlink(now.path); return; }
        og_say("OFF GUARD its file was laid out on the loader's stick: %.200s", now.path);
    }
    if (fd < 0) return;
    ssize_t got = 0;
    if (fstat(fd, &st) || st.st_size != (off_t)OG_FILE_BYTES || (got = pread(fd, head, sizeof head - 1, 0)) < (ssize_t)sizeof OG_WORDS ||
        memcmp(head, OG_WORDS, sizeof OG_WORDS - 1)) { close(fd); return; }
    head[got] = 0;
    if (!strncmp(head, OG_WORDS "new:", sizeof OG_WORDS + 3)) { /* a report nobody has been told of: said, and marked as said, in place */
        head[strcspn(head, "\n")] = 0;
        for (size_t end = strlen(head); end && head[end - 1] == ' '; end--) head[end - 1] = 0;
        const int marked = pwrite(fd, "old", 3, sizeof OG_WORDS - 1) == 3 && !fsync(fd);
        og_say("OFF GUARD last time: %.330s (%s, %s)", head, now.path, marked ? "kept there" : "could not be marked as said");
    }
    close(fd);
    now.known = 1;
    now.written = OG_FILE_BYTES; /* what lies in it now is not known to be short */
    *place = now;
}
/* og_page into a place, in place: 1 written, -1 not (and then the place is closed). lines: its first OG_HEAD_BYTES only,
 * the rest being what this watch wrote before; otherwise `bytes` of it, and as much more as an earlier one was long.
 * Only while the stick is still mounted as it was: the table of mounts is the caller's, read for this write. */
static int og_place_write(struct og_place *place, int lines, size_t bytes, const struct og_mount *mounts, int count)
{
    struct stat st;
    if (!place->known || place->closed) return -1;
    int mounted = 0;
    for (int i = 0; i < count; i++) if (!strcmp(mounts[i].point, place->point) && !strcmp(mounts[i].source, place->source) && !mounts[i].read_only) mounted = 1;
    if (!mounted) { place->closed = 1; return -1; }
    bytes = (bytes + 511u) & ~(size_t)511u;
    if (bytes > OG_FILE_BYTES) bytes = OG_FILE_BYTES;
    const size_t now = lines && place->written < OG_FILE_BYTES ? OG_HEAD_BYTES : bytes > place->written ? bytes : place->written;
    const uint32_t began = og_now();
    int fd = og_open_write(place->path, O_WRONLY), ok = 0;
    if (fd >= 0) {
        ok = !fstat(fd, &st) && st.st_size == (off_t)OG_FILE_BYTES && pwrite(fd, og_page, now, 0) == (ssize_t)now && !fsync(fd);
        close(fd); /* nothing of ours is open on the stick between two writes */
    }
    const uint32_t took = og_now() - began;
    if (!ok || took > OG_WRITE_MS) {
        place->closed = 1;
        og_say("OFF GUARD %.200s is not written to any more: the write %s, %u ms", place->path, ok ? "took too long" : "failed", (unsigned)took);
    }
    if (ok && now > OG_HEAD_BYTES) place->written = bytes; /* the file's first write of a watch is all of it: what lay there is gone */
    return ok ? 1 : -1;
}
/* Every ten seconds while the switch is not pressed: where the sticks are, the switch file, the files. */
static void og_look_at_sticks(void)
{
    static struct og_mount mounts[16];
    char path[208];
    struct stat st;
    int n = og_mounts(mounts, 16), loader = -1, other = -1;
    for (int i = 0; i < n; i++) {
        snprintf(path, sizeof path, "%s/autoexec.bin", mounts[i].point);
        if (loader < 0 && !access(path, F_OK)) { loader = i; continue; }
        snprintf(path, sizeof path, "%s/VJ.Tools/XZ-Mods-diary", mounts[i].point);
        if (other < 0 && !stat(path, &st) && S_ISDIR(st.st_mode)) other = i;
    }
    if (loader >= 0) {
        snprintf(path, sizeof path, "%s/xz-off-guard.off", mounts[loader].point);
        __atomic_store_n(&og_stick_off, !access(path, F_OK), __ATOMIC_RELAXED);
        og_place_look(&og_places[0], &mounts[loader], "", 1);
#ifdef XZ_OFF_GUARD_TEST
        snprintf(path, sizeof path, "%s/xz-off-guard.hold", mounts[loader].point);
        char hold[32];
        if (og_file(path, hold, sizeof hold) > 0) { /* once: the file goes, what it asked for stays until the unit is off */
            (void)unlink(path);
            int fd = og_open_write(OG_HOLD, O_WRONLY | O_CREAT | O_TRUNC);
            if (fd >= 0) { (void)!write(fd, hold, strlen(hold)); close(fd); }
        }
#endif
    }
    if (other >= 0) og_place_look(&og_places[1], &mounts[other], "/VJ.Tools/XZ-Mods-diary", 0);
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
static char og_text[OG_FILE_BYTES - 2048u];
static size_t og_used;
static char og_head[OG_HEAD_BYTES]; /* the watcher's lines, fixed before the helper is asked */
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
/* A stick is let go: unmounted, or made read-only where something still holds it. Never by force, never lazily. */
static void og_let_go(const char *point)
{
    int result = syscall(SYS_umount2, point, 0) ? errno : 0, read_only = -1;
    if (result == EBUSY) read_only = mount(NULL, point, NULL, MS_REMOUNT | MS_RDONLY, NULL) ? errno : 0;
    og_used = put(og_text, sizeof og_text, og_used, "%s: unmount %s", point, result ? strerror(result) : "done");
    if (read_only >= 0) og_used = put(og_text, sizeof og_text, og_used, ", read-only %s", read_only ? strerror(read_only) : "done");
    og_used = put(og_text, sizeof og_text, og_used, "\n");
}
enum { OG_JOB_LINES = 1, OG_JOB_ALL, OG_JOB_ACT };
static uint32_t og_job, og_job_done; /* a number for each; its kind beside it */
static int og_job_kind;
static int og_watching; /* the switch was pressed: the helper leaves the sticks alone but for what it is asked */
/* og_head, and below it the threads and holders as last gathered, into og_page and from there into the places that
 * are still open. lines: the head's part of the file only. */
static void og_write_places(int lines, int result[2])
{
    static struct og_mount mounts[16];
    size_t head = strlen(og_head);
    if (head > OG_HEAD_BYTES - 1u) head = OG_HEAD_BYTES - 1u;
    memcpy(og_page, og_head, head);
    memset(og_page + head, '\n', OG_HEAD_BYTES - head);
    size_t tail = og_used > OG_FILE_BYTES - OG_HEAD_BYTES ? OG_FILE_BYTES - OG_HEAD_BYTES : og_used;
    memcpy(og_page + OG_HEAD_BYTES, og_text, tail);
    memset(og_page + OG_HEAD_BYTES + tail, '\n', OG_FILE_BYTES - OG_HEAD_BYTES - tail);
    const int count = og_mounts(mounts, 16);
    int open_places = 0;
    for (int i = 0; i < 2; i++) {
        result[i] = og_place_write(&og_places[i], lines, OG_HEAD_BYTES + tail, mounts, count);
        if (og_places[i].known && !og_places[i].closed) open_places++;
    }
    __atomic_store_n(&og_places_open, open_places, __ATOMIC_RELEASE);
}
static void og_helper_job(int kind)
{
    static struct og_mount mounts[16];
    static const char *const how[] = {"not written", "written"};
    int result[2];
    if (kind != OG_JOB_LINES) { /* the threads and who holds a stick: /proc, some tens of ms */
        og_used = 0;
        og_add_threads();
        og_add_holders();
    }
    og_write_places(kind == OG_JOB_LINES, result); /* before anything that can take long */
    if (kind == OG_JOB_LINES) return;
    og_say("OFF GUARD report %s on the loader's stick, %s on another: %.*s", how[result[0] > 0], how[result[1] > 0], (int)strcspn(og_head, "\n"), og_head);
    if (kind != OG_JOB_ACT) return;
    sync();
    int n = og_mounts(mounts, 16);
    for (int i = 0; i < n; i++) if (strcmp(mounts[i].point, og_places[0].point)) og_let_go(mounts[i].point);
    for (int i = 0; i < n; i++) if (!strcmp(mounts[i].point, og_places[0].point)) og_let_go(mounts[i].point);
    for (int i = 0; i < 2; i++) og_places[i].closed = 1; /* what the unmounts answered is kept in memory only */
    __atomic_store_n(&og_places_open, 0, __ATOMIC_RELEASE);
    int fd = og_open_write("/dev/shm/xz-off-guard.txt", O_WRONLY | O_CREAT | O_TRUNC); /* for a unit that stays on after all */
    if (fd >= 0) { (void)!write(fd, og_head, strlen(og_head)); (void)!write(fd, og_text, og_used); close(fd); }
    og_say("OFF GUARD everything synced, the sticks let go; the whole report is in /dev/shm/xz-off-guard.txt while the unit is on");
}
static void *og_helper(void *unused)
{
    (void)unused;
    uint32_t looked = og_now() - 10000u;
    for (;;) {
        const uint32_t job = __atomic_load_n(&og_job, __ATOMIC_ACQUIRE);
        if (job != __atomic_load_n(&og_job_done, __ATOMIC_RELAXED)) {
            og_helper_job(__atomic_load_n(&og_job_kind, __ATOMIC_RELAXED));
            __atomic_store_n(&og_job_done, job, __ATOMIC_RELEASE);
        } else if ((uint32_t)(og_now() - looked) >= 10000u && !__atomic_load_n(&og_watching, __ATOMIC_ACQUIRE)) {
            og_look_at_sticks();
            __atomic_store_n(&og_places_open, (og_places[0].known && !og_places[0].closed) + (og_places[1].known && !og_places[1].closed), __ATOMIC_RELEASE);
            looked = og_now();
        }
        og_sleep(__atomic_load_n(&og_watching, __ATOMIC_ACQUIRE) ? 20u : 100u);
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

/* How many sticks are mounted: the mount table, not the sticks. */
static int og_sticks_mounted(void)
{
    static char text[8192];
    int n = 0;
    if (og_file("/proc/self/mounts", text, sizeof text) <= 0) return 1; /* not known: as if one were */
    for (const char *at = text; (at = strstr(at, " /media/usb")); at += 11) n++;
    return n;
}
static void *og_watch(void *unused)
{
    (void)unused;
    static struct xz_og_guard guard;
    static struct xz_og_stock stock;
    static struct xz_og_report report;
    static char where[1536]; /* the main thread's way as last asked for */
    int was_off = 0, unreadable = 0;
    for (;;) {
        struct xz_og_seen seen;
        memset(&seen, 0, sizeof seen);
        const int key = (int)__atomic_exchange_n(&og_key_event, 0u, __ATOMIC_ACQ_REL);
        if (!guard.armed && !key) { og_sleep(100u); continue; }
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
        seen.sticks_done = !stock.usbs_waiting || !og_sticks_mounted();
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
        if (!guard.armed) memset(&report, 0, sizeof report);
        int kind = 0;
        enum xz_og_do why = XZ_OG_ON;
        if (answer == XZ_OG_NOTE) kind = OG_JOB_ALL, why = answer;
        else if (answer != XZ_OG_WAIT) kind = OG_JOB_ACT, why = answer;
        else if (guard.armed && __atomic_load_n(&og_places_open, __ATOMIC_ACQUIRE)) {
            const int due = xz_og_report_due(&report, seen.now_ms - guard.key_ms, stock.asked, guard.done);
            kind = due == XZ_OG_REPORT_ALL ? OG_JOB_ALL : due == XZ_OG_REPORT_LINES ? OG_JOB_LINES : 0;
        }
        uint32_t job = __atomic_load_n(&og_job, __ATOMIC_RELAXED);
        if (kind == OG_JOB_ACT) /* the helper may be in a write of a moment ago: it gets two seconds to come out of it */
            for (int i = 0; i < 40 && __atomic_load_n(&og_job_done, __ATOMIC_ACQUIRE) != job; i++) og_sleep(50u);
        const int idle = __atomic_load_n(&og_job_done, __ATOMIC_ACQUIRE) == job;
        if (kind && idle) { /* og_head is the helper's to read from here until it is done */
            char main_state[96] = "unknown";
            if (tid > 0) og_thread_state(tid, main_state, sizeof main_state, NULL, 0);
            size_t head = xz_og_stock_text(og_head, sizeof og_head, why, seen.now_ms - guard.key_ms, &stock, main_state);
            head = xz_og_decks_text(og_head, sizeof og_head, head, og_read, NULL);
            if (kind != OG_JOB_LINES) { where[0] = 0; (void)og_where_ask(where, sizeof where, 0, tid); }
            (void)put(og_head, sizeof og_head, head, "%s", where);
            __atomic_store_n(&og_job_kind, kind, __ATOMIC_RELAXED);
            __atomic_store_n(&og_job, ++job, __ATOMIC_RELEASE);
        }
        if (kind == OG_JOB_ACT) {
            og_say("OFF GUARD acts: %s, %u ms after the power switch", xz_og_reason(why), (unsigned)(seen.now_ms - guard.key_ms));
            const uint32_t asked_at = og_now();
            while (idle && __atomic_load_n(&og_job_done, __ATOMIC_ACQUIRE) != job && (uint32_t)(og_now() - asked_at) < OG_HELPER_MS) og_sleep(50u);
            if (__atomic_load_n(&og_job_done, __ATOMIC_ACQUIRE) != job) og_say("OFF GUARD the report and the sync did not end: a stick does not answer");
            og_cut(&stock);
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
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_sigaction = og_where_handler;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&action.sa_mask);
    (void)sigaction(OG_SIGNAL, &action, NULL); /* without it the report lacks one line */
    og_started_ms = og_now();
    if (XZ_THREAD_CREATE(&thread, og_helper, NULL)) return -1;
    pthread_detach(thread);
    if (XZ_THREAD_CREATE(&thread, og_watch, NULL)) return -1;
    pthread_detach(thread);
    started = 1;
    return 0;
}
