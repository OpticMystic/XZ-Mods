/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
/* The stand-in's executable, /root/pdj/rbp under the test's root: notes how it was started and waits. SIGTERM ends it
 * the orderly way, through the library's destructor. */
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>
static volatile sig_atomic_t over;
static void end(int number) { (void)number; over = 1; }
int main(int argc, char **argv) {
    const char *root = getenv("XZDEV_TEST_ROOT"), *preload = getenv("LD_PRELOAD");
    char path[512];
    cpu_set_t cores;
    int descriptors = 0;
    if (!root) return 2;
    for (int i = 3; i < 64; i++) {               /* what it inherited beyond standard input and output */
        char link[64], target[256];
        snprintf(link, sizeof link, "/proc/self/fd/%d", i);
        ssize_t n = readlink(link, target, sizeof target - 1);
        if (n > 0) { target[n] = 0; if (strstr(target, "stock-device")) descriptors++; }
    }
    unsigned long long blocked = 0, ignored = 0;  /* signals it inherited so */
    FILE *status = fopen("/proc/self/status", "re");
    while (status && fgets(path, sizeof path, status)) { sscanf(path, "SigBlk: %llx", &blocked); sscanf(path, "SigIgn: %llx", &ignored); }
    if (status) fclose(status);
    ignored &= 0x7ffffffbull & ~(1ull << (SIGINT - 1)) & ~(1ull << (SIGQUIT - 1)); /* a shell's & ignores these two, the loader's as well */
    sched_getaffinity(0, sizeof cores, &cores);
    snprintf(path, sizeof path, "%s/starts.log", root);
    FILE *f = fopen(path, "ae");
    if (!f) return 2;
    fprintf(f, "%ld nice=%d cores=%d signals=%llx/%llx inherited=%d preload=%s args=", (long)getpid(), getpriority(PRIO_PROCESS, 0), CPU_COUNT(&cores),
            blocked, ignored, descriptors, preload && *preload ? "yes" : "no");
    for (int i = 1; i < argc; i++) fprintf(f, "%s%s", i > 1 ? " " : "", argv[i]);
    fprintf(f, "\n");
    fclose(f);
    signal(SIGTERM, end);
    while (!over) usleep(20000);
    return 0;
}
