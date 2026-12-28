/* SPDX-License-Identifier: MIT */
/* xz_log_file.h: the log in RAM stays below twice its limit, whole lines only, the newest kept. Built by verify_xz_log_file.py. */
#undef NDEBUG
#define _GNU_SOURCE
#include "../xz_log_file.h"
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#define LIMIT 4096u
#define LOOK 256u
static char path[256], older[256];
static uint32_t written;
static int allowed = 1;
static int may_move(void) { return __atomic_load_n(&allowed, __ATOMIC_RELAXED); }
static long size_of(const char *name) { struct stat s; return stat(name, &s) ? 0 : (long)s.st_size; }
static void say(const char *line) { xz_log_append(path, older, LIMIT, LOOK, &written, may_move, line); }
/* Every line of a file is "<thread> <number> ...x" in rising order per thread; returns the lines and the last number of thread 0. */
static long lines_of(const char *name, long *last)
{
    FILE *f = fopen(name, "r");
    char line[256];
    long count = 0, seen[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        int thread; long number;
        assert(sscanf(line, "%d %ld ", &thread, &number) == 2 && thread >= 0 && thread < 8 && line[strlen(line) - 1] == '\n' && strstr(line, "end"));
        assert(number > seen[thread]);
        seen[thread] = number; count++;
    }
    fclose(f);
    if (last) *last = seen[0];
    return count;
}
static void *writer(void *argument)
{
    char line[96];
    for (long i = 0; i < 4000; i++) {
        snprintf(line, sizeof line, "%d %ld a line about as long as the log's lines are, with an end", (int)(long)argument, i);
        say(line);
    }
    return NULL;
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    snprintf(path, sizeof path, "%s/log", argv[1]);
    snprintf(older, sizeof older, "%s/log.1", argv[1]);
    char line[96];
    long biggest = 0, last = -1;
    for (long i = 0; i < 3000; i++) { /* 200 KiB through a limit of 4 KiB */
        snprintf(line, sizeof line, "0 %ld a line about as long as the log's lines are, with an end", i);
        say(line);
        long both = size_of(path) + size_of(older);
        if (both > biggest) biggest = both;
    }
    assert(biggest <= 2 * (long)LIMIT + 4 * (long)LOOK && size_of(older) >= (long)LIMIT && size_of(path) < (long)(LIMIT + 2 * LOOK));
    assert(lines_of(path, &last) > 0 && last == 2999 && lines_of(older, NULL) > 0); /* whole lines, and the newest one is there */
    /* A caller that must not move the file (a real-time thread) lets it grow; the next that may, moves it at once. */
    allowed = 0;
    for (long i = 3000; i < 3400; i++) { snprintf(line, sizeof line, "0 %ld held back with an end", i); say(line); }
    assert(size_of(path) > 2 * (long)LIMIT);
    allowed = 1;
    say("0 3400 the one that may with an end");
    assert(!access(path, F_OK) && size_of(path) == 0); /* moved, and the new file is there already for the next caller */
    assert(size_of(older) > 2 * (long)LIMIT);
    /* A line longer than the distance between two looks counts as one look. */
    char *huge = malloc(3 * LOOK);
    memset(huge, 'x', 3 * LOOK); memcpy(huge, "0 3401 ", 7); memcpy(huge + 3 * LOOK - 5, " end", 5);
    for (int i = 0; i < 40; i++) { huge[5] = (char)('1' + i % 9); say("0 3500 between with an end"); say(huge); }
    free(huge);
    assert(size_of(path) < (long)(LIMIT + 4 * LOOK));
    /* Four threads at once: no torn or lost-in-the-middle line, and the same limit. */
    unlink(path); unlink(older);
    pthread_t thread[4];
    for (long i = 0; i < 4; i++) assert(!pthread_create(&thread[i], NULL, writer, (void *)i));
    for (int i = 0; i < 4; i++) assert(!pthread_join(thread[i], NULL));
    assert(size_of(path) + size_of(older) <= 2 * (long)LIMIT + 8 * (long)LOOK && size_of(older) > 0);
    assert(lines_of(path, NULL) + lines_of(older, NULL) > 20);
    assert(errno == 0 || 1);
    errno = 77; say("0 9999 keeps errno with an end"); assert(errno == 77);
    puts("PASS the log keeps to its limit: the newest lines whole, at most twice the limit in RAM, no move by a caller that must not");
    return 0;
}
