/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* off_guard.c, the part that runs in the player, on a Linux host: what it reads of a thread, where a thread is, the
   report's file (laid out, written over in place while the stick is mounted and never after, an earlier report said once) and the report about who holds a stick. Built and run by verify_off_guard.py, as root, where nothing is
   mounted below /media/usb.
   Usage: test-off-guard-host STICK ACT (STICK: a folder below /media/usb..., with autoexec.bin; ACT: 0 note, 1 all). */
#undef NDEBUG
static char og_test_mounts[256];
#define OG_MOUNTS og_test_mounts
#include "../off_guard.c"
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
static char logged[16384];
void xz_log(const char *text) { strncat(logged, text, sizeof logged - strlen(logged) - 2); strcat(logged, "\n"); }
int xz_read_memory(uint32_t address, void *out, size_t length) { (void)address; (void)out; (void)length; return -1; }
int xz_recorder_state(struct xz_recorder_state *out) { memset(out, 0, sizeof *out); out->known = 1; out->recording = getenv("REC") != NULL; return 0; }
static int sleeper_tid;
static void *sleeper(void *unused)
{
    volatile char deep[32768]; /* what is read above the place it sleeps at is its own */
    (void)unused;
    deep[0] = deep[sizeof deep - 1] = 1;
    sleeper_tid = (int)syscall(SYS_gettid);
    for (;;) og_sleep(1000u + (unsigned)deep[0] - 1u);
    return NULL;
}
static char text[OG_FILE_BYTES + 1];
static const char *whole(const char *path)
{
    int fd = open(path, O_RDONLY);
    assert(fd >= 0);
    ssize_t n = read(fd, text, sizeof text);
    close(fd);
    assert(n >= 0);
    text[n] = 0;
    return text;
}
int main(int argc, char **argv)
{
    assert(argc == 3 && !strncmp(argv[1], "/media/usb", 10));
    snprintf(og_test_mounts, sizeof og_test_mounts, "/dev/shm/xz-off-guard-test-mounts.%d", (int)getpid());
    const int act = atoi(argv[2]);
    char path[256], other[256];
    /* A thread that sleeps: its state and name, and that it does not move while this one does. */
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, sleeper, NULL));
    og_sleep(200u);
    static int tids[64];
    int n = og_numbers("/proc/self/task", tids, 64), self = (int)syscall(SYS_gettid), sleeping = sleeper_tid;
    assert(n == 2 && sleeping);
    uint32_t before, after, mine, mine_after;
    assert(!og_main_moves(sleeping, &before) && !og_main_moves(self, &mine));
    for (int i = 0; i < 20; i++) og_sleep(10u);
    assert(!og_main_moves(sleeping, &after) && !og_main_moves(self, &mine_after) && after == before && mine_after >= mine + 20u);
    assert(og_main_moves(999999999, &after) == -1);
    char state[96], name[32];
    og_thread_state(sleeping, state, sizeof state, name, sizeof name);
    assert(state[0] == 'S' && !strncmp(state + 1, " in ", 4) && name[0]);
    /* Where it is: nothing without the handler; with it, a line that names this program's code on its stack, and it sleeps on. */
    char line[4096];
    assert(og_where_ask(line, sizeof line, 0, sleeping) == 0);
    assert(xz_off_guard_start() == -1); /* not firmware 1.26: no thread, no handler */
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_sigaction = og_where_handler; action.sa_flags = SA_SIGINFO | SA_RESTART;
    assert(!sigaction(OG_SIGNAL, &action, NULL));
    size_t used = og_where_ask(line, sizeof line, 0, sleeping);
    assert(used == strlen(line) && !strncmp(line, "main thread's way: at 0x0; on its stack:", 40) && line[used - 1] == '\n');
    assert(strstr(line, " test-off-guard-host") && !og_main_moves(sleeping, &after) && after <= before + 3u);
    og_thread_state(sleeping, state, sizeof state, name, sizeof name);
    assert(state[0] == 'S');
    assert(og_where_ask(line, sizeof line, 0, 999999999) == strlen("main thread's way: it did not answer a signal in 300 ms\n"));
    /* The key. */
    xz_off_guard_key(XZ_OG_KEY, XZ_OG_KEY_OFF);
    assert(og_main_tid == self && og_key_event == 1);
    xz_off_guard_key(XZ_OG_KEY, 0); xz_off_guard_key(0x4212u, 1);
    assert(og_key_event == 1);
    og_key_event = 0; xz_off_guard_key(XZ_OG_KEY, 3);
    assert(og_key_event == 2);
    /* Nothing is opened for writing but a file below /media/usb or in /dev/shm: never a device. */
    static const char *const refused[] = {"/dev/sda1", "/dev/sdb", "/dev/loop0", "/dev/mem", "/dev/shm/../sda1", "/media/usb1/../../dev/sda1",
                                          "/root/settings/x", "/etc/passwd", "relative.txt", "/dev/shmx", "/mediax/usb1/f"};
    for (unsigned i = 0; i < sizeof refused / sizeof refused[0]; i++) { errno = 0; assert(og_open_write(refused[i], O_WRONLY | O_CREAT) == -1 && errno == EPERM); }
    assert(access("relative.txt", F_OK) && access("/dev/shmx", F_OK) && access("/root/settings/x", F_OK));
    /* The file of a stick. In the player's first minute, while it records, on a read-only stick, where it is not to be made: not laid out. */
    struct og_mount mount;
    struct og_place place;
    memset(&mount, 0, sizeof mount); memset(&place, 0, sizeof place);
    snprintf(mount.point, sizeof mount.point, "%s", argv[1]); strcpy(mount.source, "/dev/sdq1"); strcpy(mount.type, "vfat");
    snprintf(path, sizeof path, "%s/xz-off-guard.txt", argv[1]);
    og_started_ms = og_now();
    og_place_look(&place, &mount, "", 1);
    assert(!place.known && access(path, F_OK));
    og_started_ms = og_now() - 61000u;
    mount.read_only = 1; og_place_look(&place, &mount, "", 1);
    assert(!place.known && access(path, F_OK));
    mount.read_only = 0; setenv("REC", "1", 1); og_place_look(&place, &mount, "", 1);
    assert(!place.known && access(path, F_OK));
    unsetenv("REC"); og_place_look(&place, &mount, "", 0);
    assert(!place.known && access(path, F_OK));
    og_place_look(&place, &mount, "", 1);
    struct stat st;
    assert(place.known && !place.closed && !stat(path, &st) && st.st_size == OG_FILE_BYTES && !strcmp(place.path, path) && strstr(logged, "OFF GUARD its file was laid out on the loader's stick: "));
    assert(!strncmp(whole(path), OG_EMPTY, sizeof OG_EMPTY - 1) && strlen(text) == OG_FILE_BYTES && text[OG_FILE_BYTES - 1] == '\n');
    /* Looked at again: nothing is done (the same stick, known). A file of that name that is not ours: left alone, nothing written there. */
    logged[0] = 0; og_place_look(&place, &mount, "", 1);
    assert(place.known && !logged[0]);
    snprintf(other, sizeof other, "%s/sub", argv[1]);
    assert(!mkdir(other, 0755));
    snprintf(other, sizeof other, "%s/sub/xz-off-guard.txt", argv[1]);
    FILE *f = fopen(other, "w");
    assert(f && fputs("my own notes\n", f) >= 0 && !fclose(f));
    struct og_place foreign;
    memset(&foreign, 0, sizeof foreign);
    og_place_look(&foreign, &mount, "/sub", 1);
    memset(og_page, 'x', sizeof og_page);
    assert(!foreign.known && og_place_write(&foreign, 0, 4096, &mount, 1) == -1 && !strcmp(whole(other), "my own notes\n"));
    assert(!truncate(other, OG_FILE_BYTES)); /* the right length, other words */
    memset(&foreign, 0, sizeof foreign); og_place_look(&foreign, &mount, "/sub", 1);
    assert(!foreign.known && !strncmp(whole(other), "my own notes\n", 13));
    /* Written in place: the first time of a watch all of the file (what lay there is gone), then as much as the longest so
       far, the lines alone as their part; the file keeps its length and no descriptor stays open. */
    int fds_before = og_numbers("/proc/self/fd", tids, 64);
    memset(og_page, 'a', sizeof og_page);
    assert(og_place_write(&place, 0, 3000, &mount, 1) == 1 && place.written == 3072 && !place.closed);
    for (unsigned i = 0; i < OG_FILE_BYTES; i++) assert(whole(path)[i] == 'a');
    memset(og_page, 'b', sizeof og_page);
    assert(og_place_write(&place, 0, 5000, &mount, 1) == 1 && place.written == 5120);
    whole(path);
    for (unsigned i = 0; i < OG_FILE_BYTES; i++) assert(text[i] == (i < 5120 ? 'b' : 'a'));
    memset(og_page, 'c', sizeof og_page);
    assert(og_place_write(&place, 1, 5000, &mount, 1) == 1 && place.written == 5120); /* the lines */
    whole(path);
    for (unsigned i = 0; i < OG_FILE_BYTES; i++) assert(text[i] == (i < OG_HEAD_BYTES ? 'c' : i < 5120 ? 'b' : 'a'));
    memset(og_page, 'd', sizeof og_page);
    assert(og_place_write(&place, 0, 2500, &mount, 1) == 1 && place.written == 2560); /* a shorter one covers the longer before it */
    whole(path);
    for (unsigned i = 0; i < OG_FILE_BYTES; i++) assert(text[i] == (i < 5120 ? 'd' : 'a'));
    assert(!stat(path, &st) && st.st_size == OG_FILE_BYTES && og_numbers("/proc/self/fd", tids, 64) == fds_before);
    /* The stick is not mounted any more, or is another one, or read-only now: not written, and never again in this watch,
       also when it is mounted again. */
    struct og_mount elsewhere = mount;
    for (int kind = 0; kind < 4; kind++) {
        struct og_place gone = place;
        elsewhere = mount;
        if (kind == 0) strcpy(elsewhere.point, "/media/usb7/sdz1");
        if (kind == 1) strcpy(elsewhere.source, "/dev/sdr1");
        if (kind == 2) elsewhere.read_only = 1;
        memset(og_page, 'e', sizeof og_page);
        assert(og_place_write(&gone, 0, 2500, &elsewhere, kind == 3 ? 0 : 1) == -1 && gone.closed);
        assert(og_place_write(&gone, 0, 2500, &mount, 1) == -1 && whole(path)[0] == 'd');
    }
    /* The file was replaced by one of another length meanwhile: not written, closed. */
    struct og_place changed = place;
    snprintf(changed.path, sizeof changed.path, "%s/sub/xz-off-guard.txt", argv[1]);
    assert(!truncate(changed.path, 100) && og_place_write(&changed, 0, 2500, &mount, 1) == -1 && changed.closed && !stat(changed.path, &st) && st.st_size == 100);
    /* A report in it that nobody was told of: said once, marked in place, the file as long as before. */
    memset(og_page, '\n', sizeof og_page);
    memcpy(og_page, "XZ OFF GUARD new: an earlier one, 41.0 s    \nmore\n", 50);
    assert(og_place_write(&place, 0, 50, &mount, 1) == 1);
    memset(&place, 0, sizeof place); logged[0] = 0;
    og_place_look(&place, &mount, "", 1);
    assert(place.known && strstr(logged, "OFF GUARD last time: XZ OFF GUARD new: an earlier one, 41.0 s (") && strstr(logged, ", kept there)\n"));
    assert(!strncmp(whole(path), "XZ OFF GUARD old: an earlier one, 41.0 s    \nmore\n\n", 51) && strlen(text) == OG_FILE_BYTES);
    memset(&place, 0, sizeof place); logged[0] = 0;
    og_place_look(&place, &mount, "", 1);
    assert(place.known && !logged[0] && place.written == OG_FILE_BYTES);
    /* This process holds the stick three ways. */
    snprintf(other, sizeof other, "%s/held.bin", argv[1]);
    int held = open(other, O_RDWR | O_CREAT, 0644);
    assert(held >= 0 && !ftruncate(held, 8192));
    void *map = mmap(NULL, 8192, PROT_READ, MAP_SHARED, held, 0);
    assert(map != MAP_FAILED && !chdir(argv[1]));
    /* The helper's jobs, with a table of mounts of the test's own that has the stick in it. A second stick where the file
       lies in the diary's folder already gets the same; one where it does not gets nothing. */
    snprintf(other, sizeof other, "%s/VJ.Tools", argv[1]); assert(!mkdir(other, 0755));
    snprintf(other, sizeof other, "%s/VJ.Tools/XZ-Mods-diary", argv[1]); assert(!mkdir(other, 0755));
    struct og_place second;
    memset(&second, 0, sizeof second);
    og_place_look(&second, &mount, "/VJ.Tools/XZ-Mods-diary", 0);
    snprintf(other, sizeof other, "%s/VJ.Tools/XZ-Mods-diary/xz-off-guard.txt", argv[1]);
    assert(!second.known && access(other, F_OK));
    f = fopen(other, "w");
    memset(text, '\n', OG_FILE_BYTES); memcpy(text, OG_EMPTY, sizeof OG_EMPTY - 1);
    assert(f && fwrite(text, 1, OG_FILE_BYTES, f) == OG_FILE_BYTES && !fclose(f));
    og_place_look(&second, &mount, "/VJ.Tools/XZ-Mods-diary", 0);
    assert(second.known);
    og_places[0] = place; og_places[1] = second;
    f = fopen(og_test_mounts, "w");
    assert(f && fprintf(f, "rootfs / rootfs rw 0 0\n/dev/sdq1 %s vfat rw,noatime,flush 0 0\n", argv[1]) > 0 && !fclose(f));
    snprintf(og_head, sizeof og_head, "XZ OFF GUARD new: the head\nUSB 1: a line\n");
    logged[0] = 0;
    og_helper_job(OG_JOB_ALL);
    whole(path);
    assert(strlen(text) == OG_FILE_BYTES && !stat(path, &st) && st.st_size == OG_FILE_BYTES && og_places_open == 2);
    char want_line[512];
    assert(!strncmp(text, "XZ OFF GUARD new: the head\nUSB 1: a line\n\n", 42) && !strncmp(text + OG_HEAD_BYTES, "threads of the player (2), the main one is ", 43));
    snprintf(want_line, sizeof want_line, " %d %s %s\n", sleeping, name, state);
    assert(strstr(text, want_line) && strstr(text, "who holds a stick:\n"));
    snprintf(want_line, sizeof want_line, " %d %s works in %s\n", (int)getpid(), name, argv[1]);
    assert(strstr(text, want_line));
    snprintf(want_line, sizeof want_line, " %d %s has open %d: %s/held.bin\n", (int)getpid(), name, held, argv[1]);
    assert(strstr(text, want_line));
    snprintf(want_line, sizeof want_line, " %d %s has mapped %s/held.bin\n", (int)getpid(), name, argv[1]);
    assert(strstr(text, want_line));
    static char first[OG_FILE_BYTES + 1];
    memcpy(first, text, sizeof first);
    assert(!strcmp(whole(other), first)); /* the second copy */
    assert(strstr(logged, "OFF GUARD report written on the loader's stick, written on another: XZ OFF GUARD new: the head\n"));
    /* The lines alone: the head changes, what is below it stays. */
    snprintf(og_head, sizeof og_head, "XZ OFF GUARD new: the head a second later\n");
    logged[0] = 0;
    og_helper_job(OG_JOB_LINES);
    whole(path);
    assert(!strncmp(text, "XZ OFF GUARD new: the head a second later\n\n", 43) && !memcmp(text + OG_HEAD_BYTES, first + OG_HEAD_BYTES, OG_FILE_BYTES - OG_HEAD_BYTES) && !logged[0]);
    if (act) {
        /* The real thing: written first, then the sync and the unmounts; what they answered is in memory only, and after it
           no stick is written to, mounted or not. */
        snprintf(og_head, sizeof og_head, "XZ OFF GUARD new: the end\n");
        og_helper_job(OG_JOB_ACT);
        whole(path);
        assert(!strncmp(text, "XZ OFF GUARD new: the end\n\n", 27) && !strstr(text, ": unmount ") && og_places_open == 0 && og_places[0].closed && og_places[1].closed);
        memcpy(first, text, sizeof first);
        snprintf(want_line, sizeof want_line, "%s: unmount ", argv[1]);
        assert(strstr(whole("/dev/shm/xz-off-guard.txt"), want_line) && !strncmp(text, "XZ OFF GUARD new: the end\nthreads of the player", 47));
        assert(strstr(logged, "OFF GUARD everything synced, the sticks let go; the whole report is in /dev/shm/xz-off-guard.txt while the unit is on\n"));
        snprintf(og_head, sizeof og_head, "XZ OFF GUARD new: later\n");
        og_helper_job(OG_JOB_ALL);
        assert(!strcmp(whole(path), first) && strstr(logged, "OFF GUARD report not written on the loader's stick, not written on another: XZ OFF GUARD new: later\n"));
    }
    /* The stick leaves the table of mounts: nothing more is written there, and it says so. */
    og_places[0].closed = og_places[1].closed = 0;
    f = fopen(og_test_mounts, "w");
    assert(f && fputs("rootfs / rootfs rw 0 0\n", f) >= 0 && !fclose(f));
    memcpy(first, whole(path), sizeof first); logged[0] = 0;
    snprintf(og_head, sizeof og_head, "XZ OFF GUARD new: after the unmount\n");
    og_helper_job(OG_JOB_ALL);
    assert(!strcmp(whole(path), first) && og_places_open == 0 && strstr(logged, "report not written on the loader's stick, not written on another: "));
    assert(og_numbers("/proc/self/task", tids, 64) == 2 && !unlink(og_test_mounts));
    puts("PASS off guard on a host: a sleeping thread is seen standing still and says where it is; nothing but a file on a stick or in RAM is opened for writing; the report's file is laid out once, written in place while the stick is mounted and never after; an earlier report is said once; the report names who holds the stick");
    return 0;
}
