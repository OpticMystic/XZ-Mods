/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* stick_cores.c against real processes: children carrying the exFAT helper's name, pinned to core 0 as stock's are,
   and a mount table of this test's own. What is checked is the kernel's own answer, sched_getaffinity. */
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <signal.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef NDEBUG
#error Assertions required
#endif
#define XZ_STICK_CORES_MOUNTS "mounts.txt"
#define XZ_STICK_CORES_OFF "sticks.off"
static unsigned walks;
static DIR *counted_opendir(const char *path) { walks++; return opendir(path); }
#define opendir counted_opendir
#include "../stick_cores.c"
#undef opendir
static unsigned logged;
void xz_log(const char *message) { logged++; assert(!strncmp(message, "STICK helper ", 13)); }

static int spawn(const char *name)
{
    int ready[2];
    char byte;
    assert(!pipe(ready));
    int pid = fork();
    assert(pid >= 0);
    if (!pid) {
        cpu_set_t set;
        CPU_ZERO(&set); CPU_SET(0, &set);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (sched_setaffinity(0, sizeof set, &set) || prctl(PR_SET_NAME, name) || write(ready[1], "", 1) != 1) _exit(1);
        for (;;) pause();
    }
    assert(read(ready[0], &byte, 1) == 1);
    close(ready[0]); close(ready[1]);
    return pid;
}
static void finish(int pid) { assert(!kill(pid, SIGKILL)); assert(waitpid(pid, NULL, 0) == pid); }
static unsigned cores(int pid)
{
    cpu_set_t set;
    unsigned mask = 0;
    CPU_ZERO(&set);
    assert(!sched_getaffinity(pid, sizeof set, &set));
    for (unsigned cpu = 0; cpu < 32; cpu++) if (CPU_ISSET(cpu, &set)) mask |= 1u << cpu;
    return mask;
}
static void table(const char *text)
{
    FILE *f = fopen("mounts.txt", "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}
#define ROOT_ROW "rootfs / rootfs rw 0 0\nnone /sys/fs/fuse/connections fusectl rw 0 0\n"
#define A "/dev/sda1 /media/usb2/sda1 fuseblk rw,nosuid,nodev,noatime,user_id=0,group_id=0,allow_other 0 0\n"
#define B "/dev/sdb1 /media/usb1/sdb1 fuseblk rw 0 0\n"
#define C "/dev/sdc1 /media/usb1/sdc1 fuseblk rw 0 0\n"
#define D "/dev/sdd1 /media/usb1/sdd1 fuseblk rw 0 0\n"
#define FAT "/dev/sde1 /media/usb1/sde1 vfat rw,flush 0 0\n"

int main(void)
{
    if (sysconf(_SC_NPROCESSORS_ONLN) < 3) { puts("SKIPPED: needs three processors"); return 77; }
    unlink("sticks.off");
    /* FAT32 sticks only: no helper, and /proc is never walked. */
    table(ROOT_ROW FAT);
    int bystander = spawn("mount.other");
    for (int i = 0; i < 5; i++) xz_stick_cores_service();
    assert(!walks && !logged && cores(bystander) == 1u);

    /* The report: the main stick in USB 2 (REC goes there) and three sticks on the hub, all exFAT. */
    int stick[4];
    for (int i = 0; i < 4; i++) { stick[i] = spawn("mount.exfat-fuse"); assert(cores(stick[i]) == 1u); }
    table(ROOT_ROW A B C D);
    xz_stick_cores_service();
    for (int i = 0; i < 4; i++)
        if (cores(stick[i]) != 5u) { printf("FAIL stick %d of 4 is still held on core 0 (cores 0x%x)\n", i + 1, cores(stick[i])); return 1; }
    assert(walks == 1 && logged == 4 && cores(bystander) == 1u);
    /* Everything known: no further walk, nothing set or logged again. */
    for (int i = 0; i < 20; i++) xz_stick_cores_service();
    assert(walks == 1 && logged == 4);

    /* A/B switch: stock's placement and back. */
    { FILE *f = fopen("sticks.off", "w"); assert(f); fclose(f); }
    xz_stick_cores_service();
    for (int i = 0; i < 4; i++) assert(cores(stick[i]) == 1u);
    assert(!unlink("sticks.off"));
    xz_stick_cores_service();
    for (int i = 0; i < 4; i++) assert(cores(stick[i]) == 5u);

    /* A guest is swapped while the others play. A mount without a helper costs one walk in five seconds. */
    finish(stick[1]);
    unsigned before = walks;
    for (int i = 0; i < 10; i++) xz_stick_cores_service();
    assert(walks == before && held == 3);
    stick[1] = spawn("mount.exfat-fuse");
    walked_at -= WALK_EVERY_MS;
    xz_stick_cores_service();
    assert(walks == before + 1 && held == 4);
    for (int i = 0; i < 4; i++) assert(cores(stick[i]) == 5u);

    /* Everything pulled: the list empties, the bystander was never touched. */
    for (int i = 0; i < 4; i++) finish(stick[i]);
    table(ROOT_ROW);
    before = walks;
    xz_stick_cores_service();
    assert(!held && walks == before && cores(bystander) == 1u);

    /* Three exFAT sticks on a USB hub mounting one after another inside WALK_EVERY_MS: sticks 2 and 3 must leave
       core 0 at once without waiting five seconds behind stick 1's walk. */
    stick[0] = spawn("mount.exfat-fuse");
    table(ROOT_ROW B);
    xz_stick_cores_service();
    assert(held == 1 && cores(stick[0]) == 5u);
    stick[1] = spawn("mount.exfat-fuse");
    table(ROOT_ROW B C);
    xz_stick_cores_service();
    assert(held == 2 && cores(stick[1]) == 5u);
    stick[2] = spawn("mount.exfat-fuse");
    table(ROOT_ROW B C D);
    xz_stick_cores_service();
    assert(held == 3 && cores(stick[2]) == 5u);
    for (int i = 0; i < 3; i++) finish(stick[i]);
    table(ROOT_ROW);
    xz_stick_cores_service();
    assert(!held);
    finish(bystander);
    puts("PASS stick helpers: every exFAT stick may use cores 0 and 2, swaps and the A/B switch are followed, FAT32 costs no walk");
    return 0;
}
