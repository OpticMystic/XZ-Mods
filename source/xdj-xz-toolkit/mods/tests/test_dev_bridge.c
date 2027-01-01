/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
/* The bridge's parts on their own: the token file, the constant-time comparison, the stick's name, the screen copy,
 * and the bench queue without its socket. */
#include "../dev_bridge.h"
#include "../runtime.h"
#include "../xz_spawn.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#undef NDEBUG
static char root[] = "/tmp/xzdev-unit-XXXXXX";
const char *xz_dev_test(const char *name, const char *otherwise) { return !strcmp(name, "XZDEV_TEST_ROOT") ? root : otherwise; }
void xz_log(const char *message) { (void)message; }
static const char stick[] = "/media/usb1/sda1";

static size_t with(const void *bytes, size_t length, unsigned char out[XZ_DEV_TOKEN_MAX]) {
    char path[256];
    snprintf(path, sizeof path, "%s%s/VJTOOLS/dev-bridge.token", root, stick);
    unlink(path);
    if (bytes) {
        int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
        assert(fd >= 0 && write(fd, bytes, length) == (ssize_t)length && !close(fd));
    }
    return xz_dev_token_read(stick, out);
}
static void test_token_file(void) {
    unsigned char t[XZ_DEV_TOKEN_MAX], long_token[400];
    char path[256], other[256];
    static const char *const folders[] = {"/media", "/media/usb1", "/media/usb1/sda1", "/media/usb1/sda1/VJTOOLS"};
    for (unsigned i = 0; i < 4; i++) { snprintf(path, sizeof path, "%s%s", root, folders[i]); assert(!mkdir(path, 0700)); }
    memset(long_token, 'k', sizeof long_token);
    assert(!with(NULL, 0, t));                                   /* no file */
    assert(!with("", 0, t) && !with("0123456789abcde", 15, t) && !with("0123456789abcde\n\n\n\n", 19, t));
    assert(with("0123456789abcdef", 16, t) == 16 && !memcmp(t, "0123456789abcdef", 16) && !t[16] && !t[127]);
    assert(with("0123456789abcdef \r\n", 19, t) == 16);
    assert(with(long_token, 128, t) == 128 && !with(long_token, 129, t) && !with(long_token, 400, t));
    assert(!with("0123456789 abcdef", 17, t) && !with("0123456789abcde\0fgh", 19, t) && !with("0123456789abcd\xc3\xa9zz", 18, t));
    for (unsigned i = 0; i < XZ_DEV_TOKEN_MAX; i++) assert(!t[i]);  /* a refused file leaves nothing behind */
    snprintf(path, sizeof path, "%s%s/VJTOOLS/dev-bridge.token", root, stick);
    snprintf(other, sizeof other, "%s/elsewhere", root);
    with("0123456789abcdef", 16, t); assert(!rename(path, other) && !symlink(other, path) && !xz_dev_token_read(stick, t));
    assert(!unlink(path) && !mkdir(path, 0700) && !xz_dev_token_read(stick, t) && !rmdir(path));
    assert(!mkfifo(path, 0600) && !xz_dev_token_read(stick, t) && !unlink(path));   /* and does not wait for a writer */
    puts("PASS token file: 16 to 128 printable characters in a regular file, everything else is off");
}
static void test_stick(void) {
    static const char *const good[] = {"/media/usb1/sda1", "/media/usb2/sdb", "/media/usb2"};
    static const char *const bad[] = {"", "/", "/media/usb3/sda1", "/media/usb1/", "/media/usb1/../../tmp", "/media/usb1/sda1/x", "/tmp/usb1", "/media/usb12/sda1",
                                      "/media/usb1/sd\"1"};
    unsigned char t[XZ_DEV_TOKEN_MAX];
    for (unsigned i = 0; i < 3; i++) assert(xz_dev_stick_valid(good[i]));
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) assert(!xz_dev_stick_valid(bad[i]));
    assert(!xz_dev_stick_valid(NULL) && !xz_dev_token_read(NULL, t));
    char path[256];
    snprintf(path, sizeof path, "%s/other", root); assert(!mkdir(path, 0700));
    snprintf(path, sizeof path, "%s/other/VJTOOLS", root); assert(!mkdir(path, 0700));
    snprintf(path, sizeof path, "%s/other/VJTOOLS/dev-bridge.token", root);
    FILE *f = fopen(path, "w"); assert(f && fputs("0123456789abcdef", f) >= 0 && !fclose(f));
    assert(!xz_dev_token_read("/other", t) && !xz_dev_token_read("/media/usb1/sda1/../../../other", t));
    puts("PASS stick: only the two USB ports, also with a token elsewhere");
}
static void test_equal(void) {
    unsigned char a[XZ_DEV_TOKEN_MAX], b[XZ_DEV_TOKEN_MAX];
    for (unsigned i = 0; i < sizeof a; i++) a[i] = b[i] = (unsigned char)(i * 7);
    assert(xz_dev_token_equal(a, b));
    for (unsigned i = 0; i < sizeof a; i++) for (unsigned bit = 0; bit < 8; bit++) {
        b[i] ^= (unsigned char)(1u << bit); assert(!xz_dev_token_equal(a, b)); b[i] ^= (unsigned char)(1u << bit);
    }
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
    /* Constant time: a difference in the first byte must not end the comparison. The last byte lies on a page that
     * cannot be read, so a comparison that goes on to the end is killed there, and one that stops early is not. */
    long page = sysconf(_SC_PAGESIZE);
    unsigned char *map = mmap(NULL, (size_t)page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(map != MAP_FAILED);
    unsigned char *edge = map + page - (XZ_DEV_TOKEN_MAX - 1);
    memcpy(edge, a, sizeof a); edge[0] ^= 1;
    assert(!mprotect(map + page, (size_t)page, PROT_NONE));
    pid_t child = fork();
    if (!child) { signal(SIGSEGV, SIG_DFL); _exit(xz_dev_token_equal(edge, a)); }
    int status;
    assert(child > 0 && waitpid(child, &status, 0) == child && WIFSIGNALED(status));
#endif
    puts("PASS token comparison: every single bit counts, and a difference at the start does not end it");
}
static void test_screen(void) {
    enum { LINE = 1664, ROWS = 960 };
    unsigned char *map = malloc(LINE * ROWS), *out = malloc(XZ_DEV_SCREEN_BYTES);
    for (unsigned i = 0; i < LINE * ROWS; i++) map[i] = (unsigned char)(i * 31 + i / LINE);
    assert(!xz_dev_screen_copy(out, map, LINE * ROWS, LINE, 8, 480));
    for (unsigned y = 0; y < 480; y++) assert(!memcmp(out + y * 1600, map + (y + 480) * LINE + 16, 1600));
    assert(xz_dev_screen_copy(out, map, LINE * ROWS, LINE, 8, 481) == -EPROTO);
    assert(xz_dev_screen_copy(out, map, LINE * ROWS, LINE, 33, 0) == -EPROTO);
    assert(xz_dev_screen_copy(out, map, LINE * ROWS, 1598, 0, 0) == -EPROTO);
    assert(xz_dev_screen_copy(out, map, LINE * ROWS, LINE, 0, UINT32_MAX) == -EPROTO);
    assert(xz_dev_screen_copy(out, map, LINE * ROWS, UINT32_MAX, 0, 1) == -EPROTO);
    free(map); free(out);
    puts("PASS screen: the visible page, and never a byte outside the framebuffer");
}

static unsigned running, calls;
static void slow(const struct xz_bench_request *q, struct xz_bench_result *r, void *opaque) {
    (void)opaque; __atomic_add_fetch(&calls, 1, __ATOMIC_SEQ_CST);
    if (q->args[1]) usleep((unsigned)q->args[1]);
    r->status = -7; r->args[0] = q->args[0] + 1;
}
static void *ticks(void *unused) {
    (void)unused;
    while (__atomic_load_n(&running, __ATOMIC_SEQ_CST)) { xz_bench_control_tick(slow, NULL); usleep(500); }
    return NULL;
}
static void test_queue(void) {
    struct xz_bench_request q = {XZ_BENCH_VERSION, 1, (uint32_t)getpid(), 9, 4, {41, 0, 0, 0}};
    struct xz_bench_result r;
    pthread_t thread;
    assert(xz_bench_control_submit(&q, &r, 50) == -ESHUTDOWN);
    assert(!xz_bench_control_open_local(1ull << 9) && xz_bench_control_open_local(1ull << 9) == -EBUSY);
    assert(xz_bench_control_start(1, 1ull << 9) == -1);          /* the socket never shares the queue */
    q.op = 10; assert(xz_bench_control_submit(&q, &r, 50) == -EINVAL);
    q.op = 64; assert(xz_bench_control_submit(&q, &r, 50) == -EINVAL);
    q.op = 9; q.deck = 5; assert(xz_bench_control_submit(&q, &r, 50) == -EINVAL);
    q.deck = 4; assert(xz_bench_control_submit(&q, &r, 50) == -ETIMEDOUT);
    assert(!xz_bench_control_tick(slow, NULL) && !calls);        /* what timed out never runs afterwards */
    __atomic_store_n(&running, 1, __ATOMIC_SEQ_CST);
    assert(!pthread_create(&thread, NULL, ticks, NULL));
    for (int i = 0; i < 50; i++) { q.args[0] = i; assert(!xz_bench_control_submit(&q, &r, 2000) && r.status == -7 && r.args[0] == i + 1); }
    q.args[1] = 60000; assert(!xz_bench_control_submit(&q, &r, 20) || calls == 50); /* started before the deadline: finishes */
    __atomic_store_n(&running, 0, __ATOMIC_SEQ_CST);
    pthread_join(thread, NULL);
    xz_bench_control_close_local();
    assert(xz_bench_control_submit(&q, &r, 50) == -ESHUTDOWN);
    puts("PASS queue: no socket, one owner, a request that timed out never runs");
}
/* The unit's glibc walks the signals 1 to 65, and sigemptyset clears only the first 64 of the 1024 bits: the others must
   not be what lay on the stack. */
static void test_default_signals(void) {
    sigset_t set;
    memset(&set, 0xff, sizeof set);
    xz_spawn_default_signals(&set);
    const unsigned char *bytes = (const unsigned char *)&set;
    for (size_t i = 8; i < sizeof set; i++) assert(!bytes[i]);
    assert(sigismember(&set, SIGTERM) == 1 && sigismember(&set, SIGPIPE) == 1 && sigismember(&set, SIGKILL) == 0);
}

int main(void) {
    char clean[64];
    assert(mkdtemp(root));
    test_token_file(); test_stick(); test_equal(); test_screen(); test_queue(); test_default_signals();
    snprintf(clean, sizeof clean, "rm -rf %s", root);
    return system(clean) != 0;
}
