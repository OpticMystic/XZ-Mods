/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
/* What the developer bridge (dev_bridge.h) touches in the player: the framebuffer (read only), the mods' touch hook,
 * the bench queue, and the start of the reload supervisor. */
#include "dev_bridge.h"
#include "recorder_state.h"
#include "runtime.h"
#include "usb_release.h"
#include "xz_spawn.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fb.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#pragma weak xz_recorder_state
extern int xz_usb_release_mounted(const char *) __attribute__((weak));
extern int xz_shell_runtime_bench_gate(int) __attribute__((weak));
extern int xz_ui_runtime_dev_touch(int down, unsigned x, unsigned y) __attribute__((weak));
extern size_t xz_mods_stem_status_json_v1(char *out, size_t capacity) __attribute__((weak));

/* The operations of runtime.c's bench socket: 1..34. */
#define OPERATIONS (((1ull << 35) - 1ull) & ~1ull)

static int queue_open;

static int capture(void *ctx, unsigned char *out) {
    struct fb_fix_screeninfo f;
    struct fb_var_screeninfo v;
    char path[256];
    int rc = -EPROTO;
    (void)ctx;
    snprintf(path, sizeof path, "%s/dev/fb0", XZ_DEV_ROOT);
    int fb = open(path, O_RDONLY | O_CLOEXEC);
    if (fb < 0) return -errno;
    if (ioctl(fb, FBIOGET_FSCREENINFO, &f) || ioctl(fb, FBIOGET_VSCREENINFO, &v)) rc = -errno;
    else if (v.xres == 800 && v.yres == 480 && v.bits_per_pixel == 16 && v.red.offset == 11 && v.red.length == 5 &&
             v.green.offset == 5 && v.green.length == 6 && v.blue.offset == 0 && v.blue.length == 5 &&
             f.smem_len <= 16u * 1024u * 1024u) {
        unsigned char *map = mmap(NULL, f.smem_len, PROT_READ, MAP_SHARED, fb, 0);
        if (map == MAP_FAILED) rc = -errno;
        else {
            rc = xz_dev_screen_copy(out, map, f.smem_len, f.line_length, v.xoffset, v.yoffset);
            munmap(map, f.smem_len);
        }
    }
    close(fb);
    return rc;
}
static int touch(void *ctx, int down, unsigned x, unsigned y) {
    (void)ctx;
    return xz_ui_runtime_dev_touch ? xz_ui_runtime_dev_touch(down, x, y) : -EOPNOTSUPP;
}
static int op(void *ctx, const struct xz_bench_request *q, struct xz_bench_result *r, unsigned timeout_ms) {
    (void)ctx;
    return queue_open ? xz_bench_control_submit(q, r, timeout_ms) : -EBUSY;
}
static size_t runtime_json(void *ctx, char *out, size_t capacity) {
    (void)ctx;
    return xz_mods_stem_status_json_v1 ? xz_mods_stem_status_json_v1(out, capacity) : 0;
}
/* A deck plays, or MASTER REC writes. The questions are the bench's own read-outs (bench_adapter.h, ops 31 and 11). */
static int busy(void *ctx) {
    struct xz_recorder_state recorder;
    int unknown = 0;
    if (xz_recorder_state && !xz_recorder_state(&recorder) && recorder.known && recorder.recording) return 1;
    for (uint32_t deck = 0; deck < 4; deck++) {
        struct xz_bench_request q = {XZ_BENCH_VERSION, 1, (uint32_t)getpid(), deck < 2 ? 31u : 11u, deck, {deck < 2 ? -5 : 0, 0, 0, 0}};
        struct xz_bench_result r = {0};
        int rc = op(ctx, &q, &r, 1000);
        /* DECK 3/4 without players (-EAGAIN) cannot play. */
        if (rc || (r.status && deck < 2)) unknown = 1;
        else if (!r.status && (deck < 2 ? r.args[3] & 8 : r.args[0] & 4)) return 1;
        if (rc) break;
    }
    return unknown ? -EAGAIN : 0;
}
static int mounted(void *ctx, const char *mount) {
    (void)ctx;
#ifdef XZ_DEV_BRIDGE_TEST
    (void)mount;
    return 1;
#else
    return !xz_usb_release_mounted || xz_usb_release_mounted(mount);
#endif
}

/* Starts the supervisor (dev_bridge_reload.sh.in) as a process of its own that outlives this player: none of the
 * player's descriptors, no preloaded library, a process group of its own, and the scheduling a player started by the
 * loader has, because the next player inherits all of it. What the shell itself has to say goes to the reload log.
 * A pid here does not mean the script runs (xz_spawn.h): dev_bridge.c waits for its first sign of life. */
static int reload(void *ctx, const char *script, const char *kind, const char *stick, const char *id) {
    extern char **environ;
    static char arguments[4096];
    char self[16], log[256], preload[600] = "XZ_DEV_PRELOAD=";
    char *argv[72] = {(char *)"/bin/sh", (char *)(uintptr_t)script, (char *)(uintptr_t)kind, self,
                      (char *)(uintptr_t)stick, (char *)(uintptr_t)id};
    size_t count = 0, kept = 0, used = 0;
    int argc = 6;
    (void)ctx;
    snprintf(self, sizeof self, "%ld", (long)getpid());
    int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -errno;
    ssize_t n;
    while (used < sizeof arguments - 1 && (n = read(fd, arguments + used, sizeof arguments - 1 - used)) > 0) used += (size_t)n;
    close(fd);
    arguments[used] = 0;
    for (size_t at = strlen(arguments) + 1; at < used && argc < 71; at += strlen(arguments + at) + 1) argv[argc++] = arguments + at;
    while (environ[count]) count++;
    char **environment = calloc(count + 2, sizeof *environment);
    if (!environment) return -ENOMEM;
    for (size_t i = 0; i < count; i++) {
        if (strncmp(environ[i], "LD_PRELOAD=", 11)) environment[kept++] = environ[i];
        else if (snprintf(preload, sizeof preload, "XZ_DEV_PRELOAD=%s", environ[i] + 11) >= (int)sizeof preload) {
            free(environment);
            return -ENAMETOOLONG;
        }
    }
    environment[kept] = preload;

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    int rc = posix_spawn_file_actions_init(&actions);
    if (rc) { free(environment); return -rc; }
    if ((rc = posix_spawnattr_init(&attributes))) { posix_spawn_file_actions_destroy(&actions); free(environment); return -rc; }
    snprintf(log, sizeof log, "%s" XZ_DEV_FOLDER "/reload.log", XZ_DEV_ROOT);
    rc = posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    for (int i = 1; i < 3 && !rc; i++) rc = posix_spawn_file_actions_addopen(&actions, i, log, O_WRONLY | O_CREAT | O_APPEND, 0600);
    DIR *open_files = opendir("/proc/self/fd");
    struct dirent *entry;
    if (!open_files && !rc) rc = errno;
    while (!rc && (entry = readdir(open_files))) {
        char *end;
        long number = strtol(entry->d_name, &end, 10);
        if (end != entry->d_name && !*end && number > 2 && number <= INT_MAX && number != dirfd(open_files))
            rc = posix_spawn_file_actions_addclose(&actions, (int)number);
    }
    if (open_files) closedir(open_files);
    sigset_t none, all;
    memset(&none, 0, sizeof none);
    sigemptyset(&none); xz_spawn_default_signals(&all);
    if (!rc) rc = posix_spawnattr_setsigmask(&attributes, &none);
    if (!rc) rc = posix_spawnattr_setsigdefault(&attributes, &all);
    if (!rc) rc = posix_spawnattr_setpgroup(&attributes, 0);
    if (!rc) rc = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP);
    if (!rc && xz_spawn_without_copy(&attributes)) rc = EINVAL;
    cpu_set_t own, every;
    CPU_ZERO(&every);
    for (int i = 0; i < CPU_SETSIZE; i++) CPU_SET(i, &every);
    int bound = !sched_getaffinity(0, sizeof own, &own);
    id_t thread = (id_t)syscall(SYS_gettid);
    int nice_before = getpriority(PRIO_PROCESS, thread);
    pid_t pid = -1;
    if (!rc) {
        (void)sched_setaffinity(0, sizeof every, &every);
        (void)setpriority(PRIO_PROCESS, thread, 0);
        rc = posix_spawn(&pid, "/bin/sh", &actions, &attributes, argv, environment);
        (void)setpriority(PRIO_PROCESS, thread, nice_before);
        if (bound) (void)sched_setaffinity(0, sizeof own, &own);
    }
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    free(environment);
    return rc ? -rc : (int)pid;
}

/* Off again: the interface thread's tick stops looking at the queue. */
static void closed(void *ctx) {
    (void)ctx;
    if (!queue_open) return;
    queue_open = 0;
    if (!xz_shell_runtime_bench_gate || xz_shell_runtime_bench_gate(0)) xz_bench_control_close_local();
}

int xz_dev_bridge_start(void) {
    static const struct xz_dev_env env = {.capture = capture, .touch = touch, .op = op, .runtime_json = runtime_json,
                                          .busy = busy, .mounted = mounted, .reload = reload, .closed = closed};
    const char *stick = getenv("XZ_MODS_USB");
    unsigned char token[XZ_DEV_TOKEN_MAX];
    if (!xz_dev_token_read(stick, token)) return 0;
    memset(token, 0, sizeof token);
    queue_open = !xz_bench_control_open_local(OPERATIONS);
    if (queue_open && xz_shell_runtime_bench_gate) xz_shell_runtime_bench_gate(1);
    int rc = xz_dev_bridge_launch(&env, stick);
    if (rc < 1) closed(NULL);
    return rc;
}
