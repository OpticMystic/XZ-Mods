/* SPDX-License-Identifier: MIT */
/* xz_emutls.c: many threads meet at the same new variables. Each variable gets one place, every thread its own copy. */
#include "../../xz_emutls.c"
#include <sched.h>
#include <stdio.h>

#define COUNT 80
#define TOGETHER 60
#define WAVES 6
static struct variable v[COUNT];
static const int first_value[1024] = {7};
static unsigned arrived;
static int failed;

#define check(what) do { if (!(what)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #what); __atomic_store_n(&failed, 1, __ATOMIC_RELAXED); } } while (0)

static void *body(void *argument)
{
    int id = (int)(intptr_t)argument;
    for (int round = 0; round < 20; round++)
        for (int i = 0; i < COUNT; i++) {
            if (id < TOGETHER && !round) { /* the first time, everybody meets at each variable */
                __atomic_add_fetch(&arrived, 1, __ATOMIC_ACQ_REL);
                while (__atomic_load_n(&arrived, __ATOMIC_ACQUIRE) < (unsigned)(i + 1) * TOGETHER) sched_yield();
            }
            int *p = __emutls_get_address(&v[i]);
            check(!((uintptr_t)p & (v[i].align - 1)));
            check(*p == (round ? id * 100 + i + round - 1 : i % 3 ? 0 : 7));
            *p = id * 100 + i + round;
        }
    return NULL;
}

int main(void)
{
    for (int i = 0; i < COUNT; i++) {
        v[i].size = i == 5 ? sizeof first_value : 4 + 4 * (size_t)(i % 9);
        v[i].align = (size_t)1 << (2 + i % 6);
        v[i].initial = i % 3 ? NULL : first_value;
    }
    for (int wave = 0; wave < WAVES; wave++) {
        pthread_t thread[TOGETHER];
        for (int i = 0; i < TOGETHER; i++) check(!pthread_create(&thread[i], NULL, body, (void *)(intptr_t)(i + wave * 1000)));
        for (int i = 0; i < TOGETHER; i++) pthread_join(thread[i], NULL);
        for (int i = 0; i < THREADS; i++) check(!blocks[i].used);
    }
    uintptr_t most = 0;
    unsigned char seen[VARIABLES + 1] = {0};
    for (int i = 0; i < COUNT; i++) {
        if (v[i].index > most) most = v[i].index;
        check(v[i].index && v[i].index <= VARIABLES && !seen[v[i].index]);
        if (v[i].index <= VARIABLES) seen[v[i].index] = 1;
    }
    if (most != COUNT) { fprintf(stderr, "FAIL %d variables used %u places\n", COUNT, (unsigned)most); failed = 1; }
    if (!failed) printf("PASS emulated thread-locals: %d variables, %d threads at once, %d places\n", COUNT, TOGETHER, COUNT);
    return failed;
}
