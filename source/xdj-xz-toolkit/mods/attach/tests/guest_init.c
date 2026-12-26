/* SPDX-License-Identifier: MIT */
/* First process of the test machine (verify_attach.py): starts the player's stand-in, attaches to it in every way,
 * and checks the player after each. One line per check, "PASS name" or "FAIL name", then "XZ-ATTACH-END failures". */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/personality.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define STATS "/tmp/fake-player.stats"
#define PLAY "/tmp/fake-player.play"
#define STATE "/dev/shm/xz-attach/state"
#define NOTE "/tmp/usb/live-attach-unfinished"
#define CONFIG "/tmp/attach.conf"
static int failures, real_limits;
static pid_t player;

static void check(int ok, const char *format, ...)
{
    va_list list;
    printf("%s ", ok ? "PASS" : "FAIL");
    va_start(list, format); vprintf(format, list); va_end(list);
    printf("\n"); fflush(stdout);
    failures += !ok;
}
static void ms(unsigned n) { struct timespec t = {n / 1000, (long)(n % 1000) * 1000000}; while (nanosleep(&t, &t) && errno == EINTR) {} }
static void put(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { if (write(fd, text, strlen(text)) < 0) {} close(fd); }
}
static char *get(const char *path)
{
    static char text[65536];
    int fd = open(path, O_RDONLY);
    ssize_t n = fd >= 0 ? read(fd, text, sizeof text - 1) : 0;
    if (fd >= 0) close(fd);
    text[n > 0 ? n : 0] = 0;
    return text;
}
static unsigned stat_of(const char *name)
{
    char key[40], *at;
    snprintf(key, sizeof key, "%s=", name);
    at = strstr(get(STATS), key);
    return at ? (unsigned)strtoul(at + strlen(key), NULL, 10) : ~0u;
}
static int file_there(const char *path) { return access(path, F_OK) == 0; }
static unsigned state_of(const char *group, const char *name)
{
    char *line = strstr(get(STATE), group), *at = line ? strstr(line, name) : NULL;
    return at ? (unsigned)strtoul(at + strlen(name) + 1, NULL, 10) : ~0u;
}
static int alive(void) { int s; return player > 0 && waitpid(player, &s, WNOHANG) == 0 && kill(player, 0) == 0; }

static void start_player(int playing)
{
    unlink(STATS); unlink(STATE); unlink("/tmp/attach.log"); unlink("/tmp/fake-player.stop");
    if (playing) put(PLAY, "1"); else unlink(PLAY);
    player = fork();
    if (!player) {
        char *argv[] = {"/player", NULL}, *env[] = {"LD_LIBRARY_PATH=/lib", NULL};
        /* What the player's own kernel (3.0) does for a program that asks for an executable stack, as rbp does: every
           readable page is executable too. A newer kernel does that only when asked. */
        personality(READ_IMPLIES_EXEC);
        execve("/player", argv, env);
        _exit(127);
    }
    ms(1500);
}
static void end_player(void) { if (player > 0) { kill(player, SIGKILL); waitpid(player, NULL, 0); } player = 0; }

/* mods NULL: --dry-run, which stops a thread and changes nothing. */
static int attach(const char *program, const char *mods, const char *fault)
{
    char pid[16];
    int status;
    snprintf(pid, sizeof pid, "%d", (int)player);
    pid_t child = fork();
    if (!child) {
        char name[60], *env[] = {name, NULL};
        snprintf(name, sizeof name, "XZ_ATTACH_FAULT=%s", fault ? fault : "");
        char *argv[] = {(char *)program, "--pid", pid, "--receiver", "/lib/libxz-receiver.so", "--mods",
                        (char *)(mods ? mods : "/lib/libxz-mods.so"), "--config", CONFIG, mods ? NULL : "--dry-run", NULL};
        execve(program, argv, env);
        _exit(127);
    }
    waitpid(child, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

/* The code pages of the player and of libpthread: a refused attach must leave them as they were. */
static uint32_t code_sum(void)
{
    static unsigned char page[4096];
    char path[40], line[300];
    uint32_t sum = 2166136261u;
    snprintf(path, sizeof path, "/proc/%d/mem", (int)player);
    int mem = open(path, O_RDONLY);
    snprintf(path, sizeof path, "/proc/%d/maps", (int)player);
    FILE *maps = fopen(path, "r");
    while (maps && fgets(line, sizeof line, maps)) {
        unsigned long a, b; char perms[5];
        if (sscanf(line, "%lx-%lx %4s", &a, &b, perms) != 3 || perms[1] == 'w' || perms[2] != 'x' || a >= 0xc0000000ul ||
            (!strstr(line, "/player") && !strstr(line, "libpthread"))) continue;
        for (; a < b; a += 4096)
            if (pread(mem, page, 4096, (off_t)a) == 4096) for (int i = 0; i < 4096; i++) sum = (sum ^ page[i]) * 16777619u;
    }
    if (maps) fclose(maps);
    close(mem);
    return sum;
}

static void healthy(const char *when)
{
    unsigned before = stat_of("calls"), slept = stat_of("waits");
    ms(1200);
    unsigned after = stat_of("calls");
    check(alive() && after != ~0u && after > before && stat_of("waits") > slept, "%s: the player runs on (%u calls)", when, after - before);
    check(!stat_of("wrong") && !stat_of("floats_wrong"), "%s: every call answered right", when);
    /* With the real limits an emulated core can leave early. The order in the group keeps that safe; here it only shows. */
    if (real_limits) printf("INFO %s: %u calls saw a group half armed\n", when, stat_of("torn"));
    else check(!stat_of("torn"), "%s: no group half armed", when);
    check(!stat_of("short_waits") && !stat_of("broken_waits"), "%s: every wait of the player lasted as asked", when);
}

static void show_log(const char *when)
{
    int slept = strstr(get("/tmp/attach.log"), " slept=1") != NULL;
    if (real_limits) printf("INFO %s, real limits: a core left early and the writer then had to wait: %s\n", when, slept ? "yes" : "no");
    else check(!slept && strstr(get("/tmp/attach.log"), " slept=0"), "%s: the writer never slept between two words", when);
    printf("%s%s", get("/tmp/attach.log"), ""); printf("%s", get(STATE)); printf("%s", get(STATS)); fflush(stdout);
}

int main(int argc, char **argv)
{
    static const char *const faults[] = {"write", "die-attached", "no-stop", "die-stopped", "bad-stack", "die-framed"};
    unsigned rounds = 10;
    (void)argc; (void)argv;
    mkdir("/proc", 0755); mkdir("/tmp", 0777); mkdir("/dev", 0755); mkdir("/sys", 0755);
    mount("proc", "/proc", "proc", 0, NULL);
    mount("tmpfs", "/tmp", "tmpfs", 0, NULL);
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    mkdir("/dev/shm", 0777); mount("tmpfs", "/dev/shm", "tmpfs", 0, NULL);
    mkdir("/dev/shm/xz-attach", 0755);
    put("/proc/sys/kernel/sched_rt_runtime_us", "-1");       /* as the player's own start script */
    put("/proc/sys/kernel/printk", "3");
    char *asked = strstr(get("/proc/cmdline"), "rounds=");
    if (asked) rounds = (unsigned)atoi(asked + 7);

    printf("== baseline\n");
    start_player(1);
    if (!alive()) { check(0, "the stand-in starts"); goto end; }
    healthy("untouched");
    check(!stat_of("hooked"), "untouched: no hook runs");
    ms(9000); /* as long as an attach takes, for comparison */
    printf("INFO untouched: audio late_max_us=%u over_period=%u of %u\n", stat_of("late_max_us"), stat_of("late_over"), stat_of("periods"));

    printf("== refusals leave the player as it was\n");
    uint32_t sum = code_sum();
    put(CONFIG, "LEVEL=full\nXZ_MODS_ENABLE=1\n");
    check(attach("/xz-attach-faults", NULL, NULL) == 0 && code_sum() == sum, "a dry run finds a thread and changes nothing");
    check(attach("/xz-attach-faults", NULL, "guard-gone") == 0, "the guard gone before its time: the attacher goes on");
    check(attach("/xz-attach-faults", NULL, "busy") == 0 && code_sum() == sum, "no thread at the first looks: it looks again");
    check(attach("/xz-attach-faults", NULL, "signal-first") == 0 && code_sum() == sum, "a signal of the player's own comes first each time: the thread gets it and is borrowed all the same");
    healthy("signal-first");
    for (unsigned i = 0; i < sizeof faults / sizeof faults[0]; i++) {
        int rc = attach("/xz-attach-faults", "/lib/libxz-mods.so", faults[i]);
        check(rc == 2, "fault %s: refused (exit %d)", faults[i], rc);
        ms(300);
        check(code_sum() == sum, "fault %s: code pages unchanged", faults[i]);
        healthy(faults[i]);
    }
    check(!stat_of("hooked"), "after the faults: no hook runs");
    end_player();

    /* The attacher and its helper killed together: nobody is left to take the thread's stop back but the guard. */
    static const char *const kills[] = {"kill-attached", "kill-stopped", "kill-framed"};
    for (unsigned i = 0; i < sizeof kills / sizeof kills[0]; i++) {
        start_player(1);
        int rc = attach("/xz-attach-faults", "/lib/libxz-mods.so", kills[i]);
        check(rc == 128 + SIGKILL, "fault %s: both processes are gone (exit %d)", kills[i], rc);
        ms(300);
        healthy(kills[i]);
        rc = attach("/xz-attach", "/lib/libxz-mods.so", NULL);
        check(rc == 2, "fault %s: the next attach refuses (exit %d)", kills[i], rc);
        check(!stat_of("hooked"), "fault %s: no hook runs", kills[i]);
        end_player();
    }

    start_player(1);
    put("/tmp/broken.so", "not a library");
    int rc = attach("/xz-attach", "/tmp/broken.so", NULL);
    check(rc == 3, "a broken library: refused (exit %d)", rc);
    healthy("a broken library");
    end_player();
    start_player(1);
    put(CONFIG, "LEVEL=sideways\n");
    rc = attach("/xz-attach", "/lib/libxz-mods.so", NULL);
    check(rc == 3, "a bad settings file: refused (exit %d)", rc);
    healthy("a bad settings file");
    check(!stat_of("hooked"), "a bad settings file: no hook runs");
    end_player();
    start_player(1);
    put(CONFIG, "LEVEL=full\nTEST=refuse\n");
    rc = attach("/xz-attach", "/lib/libxz-mods.so", NULL);
    check(rc == 3, "a module that refuses to start: refused (exit %d)", rc);
    healthy("a module that refuses to start");
    check(!stat_of("hooked"), "a module that refuses to start: no hook runs");
    end_player();

    printf("== staged, decks playing\n");
    start_player(1);
    mkdir("/tmp/usb", 0755);
    put(CONFIG, "LEVEL=staged\nXZ_MODS_ENABLE=1\nXZ_MODS_ATTACH_NOTE=" NOTE "\n");
    rc = attach("/xz-attach", "/lib/libxz-mods.so", NULL);
    check(rc == 0, "staged: attached (exit %d)", rc);
    ms(4000);
    healthy("staged, playing");
    check(state_of("total", "waiting") == 10 && state_of("audio", "waiting") == 10, "staged, playing: only the audio group waits");
    check(state_of("total", "armed") == FAKE_TOTAL - 10, "staged, playing: %u of %u words armed", state_of("total", "armed"), (unsigned)FAKE_TOTAL);
    rc = attach("/xz-attach", "/lib/libxz-mods.so", NULL);
    check(rc == 2, "attached twice: refused (exit %d)", rc);
    unsigned alive_before = state_of("alive", "seconds"), periods_before = state_of("alive", "audio_periods");
    ms(2500);
    check(state_of("alive", "pid") == (unsigned)player && state_of("alive", "seconds") > alive_before && state_of("alive", "audio_periods") > periods_before,
          "staged, playing: the state shows life (%u s, %u periods more)", state_of("alive", "seconds") - alive_before, state_of("alive", "audio_periods") - periods_before);
    check(!file_there(NOTE), "staged, playing: no note on the USB");
    unlink(PLAY);
    int noted = 0, armed_first = 0;
    for (int look = 0; look < 6000 && state_of("audio", "armed") != 10; look++) {
        if (file_there(NOTE)) noted = 1;
        else if (!noted && state_of("audio", "armed") == 10) armed_first = 1;
        usleep(500);
    }
    check(noted && !armed_first && file_there(NOTE), "staged, stopped: the note is on the USB before the audio group is armed, and stays a while");
    ms(8000);
    check(!file_there(NOTE), "staged, stopped: then the note is gone");
    healthy("staged, stopped");
    check(state_of("total", "armed") == FAKE_TOTAL && !state_of("total", "waiting"), "staged, stopped: all %u words armed", state_of("total", "armed"));
    show_log("staged");
    end_player();

    printf("== staged, the USB gone or another note on it\n");
    start_player(0);
    put(CONFIG, "LEVEL=staged\nXZ_MODS_ATTACH_NOTE=/tmp/no-usb/live-attach-unfinished\n");
    check(attach("/xz-attach", "/lib/libxz-mods.so", NULL) == 0, "no USB: attached");
    for (int wait = 0; wait < 200 && state_of("total", "armed") != FAKE_TOTAL; wait++) ms(100);
    check(state_of("total", "armed") == FAKE_TOTAL && !file_there("/tmp/no-usb"), "no USB: the audio group is armed all the same and nothing is made");
    end_player();
    start_player(0);
    put(CONFIG, "LEVEL=staged\nXZ_MODS_ATTACH_NOTE=" NOTE "\n");
    check(attach("/xz-attach", "/lib/libxz-mods.so", NULL) == 0, "another note: attached");
    for (int wait = 0; wait < 200 && state_of("total", "armed") != FAKE_TOTAL; wait++) ms(100);
    put(NOTE, "of another player\n");
    ms(8000);
    check(file_there(NOTE), "another note: only the runtime's own one is removed");
    unlink(NOTE);
    end_player();

    printf("== full, decks playing\n");
    for (unsigned i = 0; i < rounds; i++) {
        start_player(1);
        put("/tmp/fake-player.reset", "1");
        put(CONFIG, "LEVEL=full\nXZ_MODS_ENABLE=1\n");
        rc = attach(i & 1 ? "/xz-attach-faults" : "/xz-attach", i % 4 < 2 ? "/lib/libxz-mods.so" : "/lib/libxz-mods-real.so", i & 1 ? "die-sent" : NULL);
        check(rc == 0, "full %u: attached (exit %d)%s", i, rc, i & 1 ? ", the attacher killed after the hand-over" : "");
        for (int wait = 0; wait < 300 && state_of("total", "armed") != FAKE_TOTAL; wait++) ms(100);
        real_limits = i % 4 >= 2;
        healthy(real_limits ? "full, playing, real limits" : "full, playing");
        check(state_of("total", "armed") == FAKE_TOTAL, "full %u: all %u words armed while playing", i, state_of("total", "armed"));
        printf("INFO full %u: audio late_max_us=%u over_period=%u of %u, %u of them once armed (period %u)\n", i, stat_of("late_max_us"), stat_of("late_over"),
               stat_of("periods"), stat_of("late_after"), stat_of("armed_at"));
        show_log("full, playing");
        real_limits = 0;
        end_player();
    }

    printf("== control: the cold form in a running player\n");
    unsigned broke = 0, sound = 0;
    for (unsigned i = 0; i < 3; i++) {
        start_player(1);
        sound += alive() && stat_of("calls") != ~0u && !stat_of("wrong");
        put(CONFIG, "LEVEL=full\nTEST=cold-form\n");
        attach("/xz-attach", "/lib/libxz-mods.so", NULL);
        ms(1500);
        broke += !alive() || stat_of("wrong") || stat_of("torn");
        end_player();
    }
    check(broke > 0 && sound == 3, "control: the cold form breaks the running player (%u of 3), so these tests can fail", broke);
end:
    printf("XZ-ATTACH-END %d\n", failures);
    fflush(stdout); sync(); ms(200);
    reboot(RB_POWER_OFF);
    for (;;) pause();
}
