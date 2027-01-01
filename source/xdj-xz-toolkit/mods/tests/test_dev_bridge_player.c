/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
/* A stand-in for the player with the real bridge in it (verify_dev_bridge.py): dev_bridge.c, dev_bridge_runtime.c,
 * xz_bench_control.c and bench_keys.c's decisions, started by a constructor as runtime.c does. An interface thread
 * runs the bench tick. What would reach the player is written to files under the test's root. */
#include "../bench_keys.h"
#include "../dev_bridge.h"
#include "../runtime.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#ifndef BUILD
#define BUILD "base"
#endif
#ifndef FAULT
#define FAULT 0 /* 1 dies at start, 2 its interface never answers, 3 dies 1.3 s after it answered */
#endif
#define EXPORT __attribute__((visibility("default")))

const char *xz_dev_test(const char *name, const char *otherwise) { const char *v = getenv(name); return v ? v : otherwise; }
static void note(const char *file, const char *format, ...) {
    char path[512], line[256];
    va_list list;
    va_start(list, format); int n = vsnprintf(line, sizeof line, format, list); va_end(list);
    snprintf(path, sizeof path, "%s/%s", xz_dev_test("XZDEV_TEST_ROOT", "/nowhere"), file);
    int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (fd >= 0) { if (write(fd, line, (size_t)n) != n) abort(); close(fd); }
}
__attribute__((noinline)) static void dirty_stack(void) {
    volatile unsigned char stack[4096];
    memset((void *)stack, 0xff, sizeof stack);
}
void xz_log(const char *message) { dirty_stack(); note("dev/shm/xz-mods.log", "%s\n", message); }
static int flag(const char *name) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", xz_dev_test("XZDEV_TEST_ROOT", "/nowhere"), name);
    return !access(path, F_OK);
}

/* Every socket and thread the process makes, and the framebuffer's geometry. */
EXPORT int socket(int domain, int type, int protocol) {
    note("calls.log", "socket\n");
    return (int)syscall(SYS_socket, domain, type, protocol);
}
EXPORT int ioctl(int fd, unsigned long request, ...) {
    va_list list;
    va_start(list, request); void *argument = va_arg(list, void *); va_end(list);
    if (request == FBIOGET_FSCREENINFO) {
        struct fb_fix_screeninfo *f = argument;
        memset(f, 0, sizeof *f); f->line_length = 1664; f->smem_len = 1664 * 960;
        return 0;
    }
    if (request == FBIOGET_VSCREENINFO) {
        struct fb_var_screeninfo *v = argument;
        memset(v, 0, sizeof *v);
        v->xres = 800; v->yres = 480; v->bits_per_pixel = 16; v->yoffset = 480; v->xoffset = 8;
        v->red.offset = 11; v->red.length = 5; v->green.offset = 5; v->green.length = 6; v->blue.length = 5;
        return 0;
    }
    return (int)syscall(SYS_ioctl, fd, request, argument);
}

/* posix_spawn, sigemptyset and sigfillset as the unit's glibc 2.13 has them (__spawni at 0xb4444 of its libc-2.13.so):
 * sigemptyset clears only _NSIG_WORDS (bytes 0..7, signals 1..64), leaving byte 8 (signal 65) as whatever was on the
 * stack; the child walks signals 1 to 65 of the default set and ends with 127 when sigaction refuses one, sigfillset sets
 * number 65 too, and the caller gets 0 and a pid whatever happens in the child. A newer host clears all 128 bytes and
 * ignores 65, which hid that the supervisor never ran on the unit. "no-shell" makes every child end before exec. */
EXPORT int sigemptyset(sigset_t *set) {
    memset(set, 0, 8);
    return 0;
}
EXPORT int sigfillset(sigset_t *set) {
    memset(set, 0xff, sizeof *set);
    sigdelset(set, 32); sigdelset(set, 33);
    return 0;
}
EXPORT int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions, const posix_spawnattr_t *attributes,
                       char *const argv[], char *const environment[]) {
    static int (*real)(pid_t *, const char *, const posix_spawn_file_actions_t *, const posix_spawnattr_t *, char *const[], char *const[]);
    sigset_t set;
    short flags = 0;
    int refused = flag("no-shell");
    if (!real) *(void **)&real = dlsym(RTLD_NEXT, "posix_spawn");
    if (attributes) { posix_spawnattr_getflags(attributes, &flags); posix_spawnattr_getsigdefault(attributes, &set); }
    if (flags & POSIX_SPAWN_SETSIGDEF)
        for (unsigned number = 1; number <= 65; number++) {
            unsigned char byte = ((unsigned char *)&set)[(number - 1) / 8];
            if (byte >> ((number - 1) % 8) & 1 && (number == SIGKILL || number == SIGSTOP || number == 32 || number == 33 || number == 65)) refused = 1;
        }
    if (!refused && !real(pid, path, actions, attributes, argv, environment)) return 0;
    pid_t child = fork();
    if (!child) _exit(127);
    *pid = child;
    return 0;
}

int xz_ui_runtime_dev_touch(int down, unsigned x, unsigned y) {
    if (down && flag("finger")) return -EBUSY;
    note("input.log", "touch %d %u %u\n", down, x, y);
    return 0;
}
size_t xz_mods_stem_status_json_v1(char *out, size_t capacity) {
    return (size_t)snprintf(out, capacity, "{\"build\":\"%s\"}", BUILD);
}

static struct xz_bk keys;
static uint32_t clock_ms(void *ctx) {
    struct timespec t;
    (void)ctx; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
static unsigned available(void *ctx) { (void)ctx; return 0x1ff; }
static int key_full(void *ctx, unsigned code, unsigned op, unsigned channel, int32_t value, uint32_t bits) {
    (void)ctx; note("input.log", "key %04x %u %u %d %08x\n", code, op, channel, value, bits); return 0;
}
static int key_value(void *ctx, unsigned code, unsigned op, unsigned channel, int32_t value) { return key_full(ctx, code, op, channel, value, 0); }
static int key(void *ctx, unsigned code, unsigned op, unsigned channel) { return key_full(ctx, code, op, channel, 0, 0); }

static void apply(const struct xz_bench_request *q, struct xz_bench_result *r, void *opaque) {
    (void)opaque;
    r->status = 0;
    if (q->op == 9 && q->deck == 4) return;
    if (q->op == 31 && q->deck < 2 && q->args[0] == -5) { r->args[3] = q->deck == 1 && flag("playing") ? 8 : 0; return; }
    if (q->op == 11) { r->status = -EAGAIN; return; }
    xz_bk_apply(&keys, q, r, NULL);
}
static unsigned gate;
int xz_shell_runtime_bench_gate(int on) { __atomic_store_n(&gate, on != 0, __ATOMIC_SEQ_CST); note("calls.log", "gate %d\n", on); usleep(20000); return 1; }
__attribute__((unused)) static void *interface(void *unused) {
    (void)unused;
    for (;;) {
        usleep(5000);
        if (__atomic_load_n(&gate, __ATOMIC_SEQ_CST) && !flag("frozen")) { xz_bench_control_tick(apply, NULL); xz_bk_tick(&keys); }
#if FAULT == 3
        /* The supervisor sees the answer within a second and then waits two: this lies in between. */
        if (flag("dev/shm/xz-dev-bridge/healthy")) { usleep(1300000); _exit(3); }
#endif
    }
    return NULL;
}
__attribute__((constructor)) static void start(void) {
    char name[64] = {0};
    int fd = open("/proc/self/comm", O_RDONLY | O_CLOEXEC);
    if (fd < 0 || read(fd, name, sizeof name - 1) < 0) return;
    close(fd);
    if (strcmp(name, "rbp\n")) return;           /* LD_PRELOAD reaches the shell too in a test that forgets to clear it */
#if FAULT == 1
    abort();
#endif
    static const struct xz_bk_env env = {.now_ms = clock_ms, .available = available, .send_key = key, .send_key_value = key_value,
                                         .send_key_full = key_full};
    xz_bk_init(&keys, &env);
    int on = xz_dev_bridge_start();
    note("calls.log", "start %d\n", on);
#if FAULT != 2
    pthread_t thread;
    if (pthread_create(&thread, NULL, interface, NULL)) abort();
#endif
}
__attribute__((destructor)) static void stop(void) { xz_dev_bridge_stop(); }
