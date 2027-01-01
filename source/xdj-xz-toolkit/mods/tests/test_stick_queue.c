/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* stick_queue.c on a copy of /sys/block: ordinary files, so a write replaces the first characters and nothing chooses. */
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <sys/stat.h>
#define XZ_STICK_QUEUE_NO_RUNTIME
#define XZ_STICK_QUEUE_SYS "sys"
#define XZ_STICK_QUEUE_OFF "off"
#include "../stick_queue.c"
static unsigned lines;
static char last[256];
void xz_log(const char *text) { lines++; snprintf(last, sizeof last, "%s", text); }
static void file(const char *path, const char *text) { FILE *f = fopen(path, "w"); assert(f && fputs(text, f) >= 0 && !fclose(f)); }
static void plug(char stick, const char *scheduler, const char *size)
{
    char p[96];
    snprintf(p, sizeof p, "sys/sd%c", stick); mkdir(p, 0755);
    snprintf(p, sizeof p, "sys/sd%c/queue", stick); mkdir(p, 0755);
    snprintf(p, sizeof p, "sys/sd%c/queue/scheduler", stick); unlink(p); file(p, scheduler);
    snprintf(p, sizeof p, "sys/sd%c/queue/max_sectors_kb", stick); unlink(p); file(p, size);
}
static int is(char stick, const char *name, const char *text)
{
    char now[96];
    return !get(stick, name, now, sizeof now) && !strncmp(now, text, strlen(text));
}
static void pull(char stick)
{
    char p[96];
    snprintf(p, sizeof p, "rm -rf sys/sd%c", stick); assert(!system(p));
}
int main(void)
{
    mkdir("sys", 0755);
    assert(!xz_stick_queue_look() && !lines);                       /* no stick */
    plug('a', "[noop] deadline cfq \n", "8\n");
    plug('c', "[noop] deadline cfq \n", "8\n");                       /* a hub gives further letters, with gaps */
    assert(xz_stick_queue_look() == 2 && lines == 2);
    assert(is('a', "scheduler", "cfq") && is('a', "max_sectors_kb", "64") && is('c', "scheduler", "cfq") && is('c', "max_sectors_kb", "64"));
    plug('a', "noop deadline [cfq] \n", "64\n");
    plug('c', "noop deadline [cfq] \n", "64\n");                      /* as the kernel shows it then */
    assert(!xz_stick_queue_look() && lines == 2);
    /* Just plugged in, before stock's script ran, and somebody else's choice: neither is touched. */
    plug('a', "noop deadline [cfq] \n", "120\n");
    plug('b', "noop [deadline] cfq \n", "8\n");
    plug('d', "[noop] deadline cfq \n", "32\n");
    assert(!xz_stick_queue_look() && lines == 2 && is('a', "max_sectors_kb", "120") && is('b', "scheduler", "noop [") && is('d', "max_sectors_kb", "32"));
    pull('a'); pull('b'); pull('d');
    plug('a', "[noop] deadline cfq \n", "8\n");                       /* pulled and plugged in again: udev set stock's */
    assert(xz_stick_queue_look() == 1 && lines == 3 && is('a', "scheduler", "cfq"));
    /* Switched off: a new stick keeps stock's. */
    file("off", ""); plug('b', "[noop] deadline cfq \n", "8\n");
    assert(!xz_stick_queue_look() && is('b', "max_sectors_kb", "8"));
    unlink("off"); assert(xz_stick_queue_look() == 1 && lines == 4);
    /* A kernel that refuses (no such scheduler): said once, stock's settings stay, and again for the next stick. */
    if (geteuid()) {
        plug('e', "[noop] deadline \n", "8\n"); assert(!chmod("sys/sde/queue/scheduler", 0444));
        for (int i = 0; i < 5; i++) assert(!xz_stick_queue_look());
        assert(lines == 5 && strstr(last, "sde keeps stock's queue") && is('e', "max_sectors_kb", "8"));
        pull('e'); assert(!xz_stick_queue_look());
        plug('e', "[noop] deadline \n", "8\n"); assert(!chmod("sys/sde/queue/scheduler", 0444));
        assert(!xz_stick_queue_look() && lines == 6);
    }
    puts("PASS every stick with stock's queue settings gets the others once, also plugged in later; other settings stay");
    return 0;
}
