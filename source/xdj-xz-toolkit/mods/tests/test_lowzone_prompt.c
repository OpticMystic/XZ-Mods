/* SPDX-License-Identifier: MIT */
/* ram/lowzone.h, the unit's own branch: where and how urgent a worker is at every step of locking and releasing memory.
   Built for ARM and run under qemu by verify_lowzone_prompt.py; the calls to the scheduler are a model. */
#undef NDEBUG
#define _GNU_SOURCE
#include <assert.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
static struct { int policy, priority; unsigned long cores; } now;
static unsigned moves, locks, parked, refuse_move;
/* An ordinary worker on the display's core alone gets no turn there: whatever it does next comes too late. */
static void turn(void) { if (now.policy == SCHED_OTHER && now.cores == 2ul) parked++; }
static int model_policy(void) { return now.policy; }
static int model_parameter(struct sched_param *p) { p->sched_priority = now.priority; return 0; }
static int model_set(int policy, const struct sched_param *p)
{
    turn();
    now.policy = policy; now.priority = p->sched_priority;
    return 0;
}
static long model_affinity(int number, unsigned long *cores)
{
    turn();
    if (number == SYS_sched_getaffinity) { *cores = now.cores; return sizeof *cores; }
    assert(number == SYS_sched_setaffinity);
    if (refuse_move) return -1;
    now.cores = *cores; moves++;
    return 0;
}
static int model_unmap(void *at, size_t bytes) { assert(at && bytes); return 0; }
static int model_lock(const void *at, size_t bytes) { locks++; assert(at && bytes && bytes <= 0x80000u); assert(now.policy == SCHED_FIFO && now.priority == (refuse_move ? 1 : 98) && now.cores == (refuse_move ? 5ul : 2ul)); return 0; }
#define sched_getscheduler(pid) model_policy()
#define sched_getparam(pid, p) model_parameter(p)
#define sched_setscheduler(pid, policy, p) model_set(policy, p)
#define syscall(number, pid, size, cores) model_affinity(number, (unsigned long *)(cores))
#define mlock model_lock
#define munlock model_lock
#define munmap model_unmap
#include "../ram/lowzone.h"
int main(void)
{
    static char memory[3 * XZ_LOWZONE_PIECE];
    for (refuse_move = 0; refuse_move < 2; refuse_move++) {
        now.policy = SCHED_OTHER; now.priority = 0; now.cores = 5ul; /* cores 0 and 2 */
        moves = locks = 0;
        assert(!xz_lowzone_mlock(memory, sizeof memory) && locks == 3);
        assert(now.policy == SCHED_OTHER && !now.priority && now.cores == 5ul);
        xz_lowzone_release(memory, sizeof memory);
        assert(locks == 6 && now.policy == SCHED_OTHER && !now.priority && now.cores == 5ul);
        assert(moves == (refuse_move ? 0u : 4u) && !parked);
    }
    refuse_move = 0;
    now.policy = SCHED_FIFO; now.priority = 98; now.cores = 2ul; moves = 0; /* a caller that is urgent itself is left alone */
    assert(!xz_lowzone_mlock(memory, 1) && !moves && now.policy == SCHED_FIFO && now.priority == 98 && now.cores == 2ul);
    puts("PASS a worker that locked or released memory is an ordinary one on its own cores only, never on the display's");
    return 0;
}
