/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* off_guard.c, the part that runs in the player, on a Linux host: what it reads of a thread, and the report it writes
   about who holds a stick. Built and run by verify_off_guard.py, as root, where nothing is mounted below /media/usb.
   Usage: test-off-guard-host STICK ACT (STICK: a folder below /media/usb..., with autoexec.bin; ACT: 0 note, 1 all). */
#undef NDEBUG
#include "../off_guard.c"
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
static char logged[8192];
void xz_log(const char *text) { strncat(logged, text, sizeof logged - strlen(logged) - 2); strcat(logged, "\n"); }
int xz_read_memory(uint32_t address, void *out, size_t length) { (void)address; (void)out; (void)length; return -1; }
static void *sleeper(void *unused) { (void)unused; for (;;) og_sleep(1000u); return NULL; }
int main(int argc, char **argv)
{
    assert(argc == 3 && !strncmp(argv[1], "/media/usb", 10));
    const int act = atoi(argv[2]);
    char path[256], text[32768];
    /* A thread that sleeps: its state and name, and that it does not move while this one does. */
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, sleeper, NULL));
    og_sleep(200u);
    static int tids[64];
    int n = og_numbers("/proc/self/task", tids, 64), self = (int)syscall(SYS_gettid), other = 0;
    assert(n == 2);
    for (int i = 0; i < n; i++) if (tids[i] != self) other = tids[i];
    uint32_t before, after, mine, mine_after;
    assert(other && !og_main_moves(other, &before) && !og_main_moves(self, &mine));
    for (int i = 0; i < 20; i++) og_sleep(10u);
    assert(!og_main_moves(other, &after) && !og_main_moves(self, &mine_after) && after == before && mine_after >= mine + 20u);
    assert(og_main_moves(999999999, &after) == -1);
    char state[96], name[32];
    og_thread_state(other, state, sizeof state, name, sizeof name);
    assert(state[0] == 'S' && !strncmp(state + 1, " in ", 4) && name[0]);
    /* This process holds the stick three ways. */
    snprintf(path, sizeof path, "%s/held.bin", argv[1]);
    int held = open(path, O_RDWR | O_CREAT, 0644);
    assert(held >= 0 && !ftruncate(held, 8192));
    void *map = mmap(NULL, 8192, PROT_READ, MAP_SHARED, held, 0);
    assert(map != MAP_FAILED && !chdir(argv[1]));
    xz_off_guard_key(XZ_OG_KEY, XZ_OG_KEY_OFF);
    assert(og_main_tid == self && og_key_event == 1);
    xz_off_guard_key(XZ_OG_KEY, 0); xz_off_guard_key(0x4212u, 1);
    assert(og_key_event == 1);
    og_key_event = 0; xz_off_guard_key(XZ_OG_KEY, 3);
    assert(og_key_event == 2);
    /* The stick with autoexec.bin is the loader's; a report left on it is said once and kept. */
    snprintf(og_loader.point, sizeof og_loader.point, "%s", argv[1]); strcpy(og_loader.type, "vfat"); og_loader.known = 1;
    snprintf(path, sizeof path, "%s/" OG_REPORT, argv[1]);
    FILE *f = fopen(path, "w");
    assert(f && fputs("XZ OFF GUARD 1: an earlier one\nmore\n", f) >= 0 && !fclose(f));
    og_first_line(argv[1]);
    assert(strstr(logged, "OFF GUARD last time: XZ OFF GUARD 1: an earlier one (kept as " OG_SEEN " on the stick)\n") && access(path, F_OK));
    snprintf(path, sizeof path, "%s/" OG_SEEN, argv[1]);
    assert(og_file(path, text, sizeof text) > 0 && !strcmp(text, "XZ OFF GUARD 1: an earlier one\nmore\n"));
    /* The report. */
    snprintf(og_head, sizeof og_head, "XZ OFF GUARD 1: the head\nUSB 1: a line\n");
    logged[0] = 0;
    og_helper_job(act);
    snprintf(path, sizeof path, "%s/" OG_REPORT, argv[1]);
    assert(og_file(path, text, sizeof text) > 0);
    char want[512];
    assert(!strncmp(text, "XZ OFF GUARD 1: the head\nUSB 1: a line\nthreads of the player (2), the main one is ", 80));
    snprintf(want, sizeof want, " %d %s %s\n", other, name, state);
    assert(strstr(text, want) && strstr(text, "who holds a stick:\n"));
    snprintf(want, sizeof want, " %d %s works in %s\n", (int)getpid(), name, argv[1]);
    assert(strstr(text, want));
    snprintf(want, sizeof want, " %d %s has open %d: %s/held.bin\n", (int)getpid(), name, held, argv[1]);
    assert(strstr(text, want));
    snprintf(want, sizeof want, "/held.bin\n");
    snprintf(path, sizeof path, " %d %s has mapped %s/held.bin\n", (int)getpid(), name, argv[1]);
    assert(strstr(text, path));
    if (act) {
        assert(strstr(logged, "OFF GUARD report written to " OG_REPORT " on the loader's stick; everything synced, the sticks let go\n"));
        char copy[32768];
        assert(og_file("/dev/shm/" OG_REPORT, copy, sizeof copy) > 0 && !strcmp(copy, text));
    } else assert(strstr(logged, "what the player waits for is in " OG_REPORT " on the stick\n"));
    /* No stick of the loader: nothing is written, and it says so. */
    og_loader.known = 0; logged[0] = 0; (void)unlink(path);
    og_helper_job(0);
    assert(strstr(logged, "not written: the loader's stick is not mounted\n"));
    /* Not firmware 1.26 (nothing can be read here): no thread is started. */
    assert(xz_off_guard_start() == -1 && og_numbers("/proc/self/task", tids, 64) == 2);
    puts("PASS off guard on a host: a sleeping thread is seen standing still, the report names who holds the stick, an earlier report is said and kept");
    return 0;
}
