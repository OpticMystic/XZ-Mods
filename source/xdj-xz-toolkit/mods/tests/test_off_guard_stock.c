/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* off_guard.c inside the real rbp (firmware 1.26) under qemu-arm, with the unit's libraries: the frame the guard sends
 * the panel's controller from a thread of its own is the frame the player's own timer sends (PanelComController::
 * timerCallback, 0x26b840, with +0x50 set), through the same call, and nothing is sent when an object is not what it
 * must be. Not built by build.py; verify_off_guard.py --root ROOT builds and runs it (ROOT: the firmware's
 * rootfs.cramfs extracted, with rbp in it, as tests/stock_load_harness.c says):
 *   zig cc -target arm-linux-gnueabi.2.13 -mcpu=cortex_a9 -O1 -shared -fPIC -o ROOT/og.so tests/test_off_guard_stock.c \
 *       -I. -ldl -lpthread -Wl,-T,xz-relocations.ld
 *   chroot ROOT /bin/sh -c "LD_PRELOAD=/og.so /rbp" */
#define _GNU_SOURCE
#include "../off_guard.c"
#include <dlfcn.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdlib.h>
void xz_log(const char *text) { fprintf(stderr, "log: %s\n", text); }
/* As the runtime's: through a pipe, so an address that is not there is an error and not a fault. */
int xz_read_memory(uint32_t address, void *out, size_t length)
{
    static int pipes[2] = {-1, -1};
    if (pipes[0] < 0 && pipe(pipes)) return -1;
    if (length > 4096 || write(pipes[1], (const void *)(uintptr_t)address, length) != (ssize_t)length) return -1;
    return read(pipes[0], out, length) == (ssize_t)length ? 0 : -1;
}
static int sleeper_tid;
static void *sleeper(void *unused) { (void)unused; sleeper_tid = (int)syscall(SYS_gettid); for (;;) og_sleep(1000u); return NULL; }
#define CHECK(what) do { if (!(what)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #what); _exit(1); } } while (0)

/* The panel's device: every ioctl of the player's write lands here. */
static struct { int calls, fd; unsigned long request; unsigned char head[4]; uint32_t length; unsigned char bytes[116]; } sent;
static jmp_buf back;
static int leave;
int ioctl(int fd, unsigned long request, ...)
{
    va_list arguments;
    va_start(arguments, request);
    const unsigned char *transfer = va_arg(arguments, const unsigned char *);
    va_end(arguments);
    sent.calls++; sent.fd = fd; sent.request = request;
    memcpy(sent.head, transfer, 4);
    memcpy(&sent.length, transfer + 4, 4);
    uint32_t bytes;
    memcpy(&bytes, transfer + 8, 4);
    memcpy(sent.bytes, (const void *)(uintptr_t)bytes, sizeof sent.bytes);
    if (leave) longjmp(back, 1); /* the player's timer would start itself again next: not on an object of this test */
    return 0;
}
/* A PanelComController as far as the timer and the guard read it, and a PanelComPeerLinux with one device. */
static uint32_t panel[0x200 / 4], peer[0x100 / 4], devices[1], device[8];
static void objects(void)
{
    memset(panel, 0, sizeof panel); memset(peer, 0, sizeof peer); memset(&sent, 0, sizeof sent);
    unsigned char *p = (unsigned char *)panel;
    uint32_t eup = (uint32_t)(uintptr_t)(p + 0x94), sub = (uint32_t)(uintptr_t)(p + 0x120), word;
    word = VT_EUP; memcpy(p + 0x94, &word, 4);
    word = eup + 20u; memcpy(p + 0x98, &word, 4); memcpy(p + 0xa0, &word, 4);       /* PanelCommData: its bytes */
    word = 0x477620u; memcpy(p + 0x120, &word, 4);                                   /* SubMiconTx */
    word = sub + 20u; memcpy(p + 0x124, &word, 4); memcpy(p + 0x12c, &word, 4);
    memset(p + 0x94 + 20, 0xee, 116);                                               /* the lights of the frame before */
    word = (uint32_t)(uintptr_t)peer; memcpy(p + 0x54, &word, 4);
    peer[0] = 0x47c400u;                                                             /* PanelComPeerLinux: slot 2 is write */
    peer[0x94 / 4] = 1; peer[0x8c / 4] = (uint32_t)(uintptr_t)devices; devices[0] = (uint32_t)(uintptr_t)device; device[3] = 77;
    *(unsigned char *)(uintptr_t)MUTE_BYTE = 0x5a;
}
static int test_main(int argc, char **argv, char **environment)
{
    (void)argc; (void)argv; (void)environment;
    CHECK(!xz126_off_guard_check(og_read, NULL));
    /* The player's own timer with +0x50 set. */
    objects();
    ((unsigned char *)panel)[0x50] = 1;
    static unsigned char stock[116];
    leave = 1;
    if (!setjmp(back)) ((void (*)(void *))(uintptr_t)0x26b840u)(panel);
    leave = 0;
    CHECK(sent.calls == 1 && sent.fd == 77 && sent.request == 0x40107000ul && sent.length == 116 && sent.head[0] == 0 && sent.head[2] == 0 && sent.head[3] == 1);
    CHECK(sent.bytes[0x6c] == 'S' && sent.bytes[0x6e] == 0x5a && (sent.bytes[0x72] || sent.bytes[0x73]));
    memcpy(stock, sent.bytes, sizeof stock);
    /* The guard's, on objects in the same state. */
    objects();
    CHECK(og_send_cut((uint32_t)(uintptr_t)panel) == 0);
    CHECK(sent.calls == 1 && sent.fd == 77 && sent.request == 0x40107000ul && sent.length == 116 && sent.head[0] == 0 && sent.head[2] == 0 && sent.head[3] == 1);
    CHECK(!memcmp(stock, sent.bytes, sizeof stock));
    CHECK(og_send_cut((uint32_t)(uintptr_t)panel) == 0 && sent.calls == 2 && !memcmp(stock, sent.bytes, sizeof stock)); /* again and again */
    /* Anything that is not what it must be: nothing is sent, nothing is written. */
    static const struct { unsigned at; uint32_t value; int in_peer; } wrong[] = {
        {0x94, 0x477620u, 0}, {0x54, 0, 0}, {0xa0, 0, 0}, {0, 0x479b90u - 4u, 1},
    };
    for (unsigned i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        objects();
        memcpy((unsigned char *)(wrong[i].in_peer ? peer : panel) + wrong[i].at, &wrong[i].value, 4);
        CHECK(og_send_cut((uint32_t)(uintptr_t)panel) == -1 && !sent.calls && ((unsigned char *)panel)[0x94 + 20 + 0x6c] == 0xee);
    }
    objects(); peer[0] = 0x479b90u; /* the other table with the same write */
    CHECK(og_send_cut((uint32_t)(uintptr_t)panel) == 0 && sent.calls == 1 && !memcmp(stock, sent.bytes, sizeof stock));
    /* The key, and that the guard starts here: this is firmware 1.26. */
    xz_off_guard_key(XZ_OG_KEY, XZ_OG_KEY_OFF);
    CHECK(og_key_event == 1 && og_main_tid > 0);
    og_key_event = 0;
    CHECK(xz_off_guard_start() == 0);
    /* Where a thread is: its registers by the signal, its stack through the guarded reads up to where the stack ends,
       each code address by its file. A thread of this test that sleeps: in the C library, called from this library. */
    pthread_t thread;
    static char line[4096];
    uint32_t nothing;
    CHECK(xz_read_memory(8u, &nothing, 4) == -1);
    CHECK(!pthread_create(&thread, NULL, sleeper, NULL));
    og_sleep(300u);
    size_t used = og_where_ask(line, sizeof line, 0, sleeper_tid);
    fprintf(stderr, "%s", line);
    CHECK(used == strlen(line) && !strncmp(line, "main thread's way: at ", 22) && strstr(line, "+0x") && strstr(line, "; on its stack: ") && strstr(strstr(line, "; on its stack: "), "+0x"));
    CHECK(og_where.sp && og_where.pc && line[used - 1] == '\n');
    struct og_code ranges[96];
    const int codes = og_code_ranges(ranges, 96);
    CHECK(og_code_name(line, sizeof line, 0, ranges, codes, 0x26b840u, " ") > 0 && strstr(line, " 0x26b840") && !strchr(line, '+')); /* the player's own code by its address (qemu gives no file names) */
    CHECK(og_code_name(line, sizeof line, 0, ranges, codes, 0x4b6000u, " ") == 0); /* its data is no code */
    puts("PASS off guard in the player: its frame is the player's own, byte for byte, through the player's write; nothing is sent to objects that are not the player's; a sleeping thread says where it is");
    fflush(stdout);
    _exit(0);
}
int __libc_start_main(int (*main)(int, char **, char **), int argc, char **argv, void (*init)(void), void (*fini)(void), void (*rtld_fini)(void), void *stack_end)
{
    (void)main;
    int (*real)(int (*)(int, char **, char **), int, char **, void (*)(void), void (*)(void), void (*)(void), void *) = dlsym(RTLD_NEXT, "__libc_start_main");
    return real(test_main, argc, argv, init, fini, rtld_fini, stack_end);
}
