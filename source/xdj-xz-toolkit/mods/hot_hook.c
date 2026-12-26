/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "hot_hook.h"
#include <string.h>

#define LDR_PC_NEXT 0xe51ff004u /* ldr pc,[pc,#-4]: jump to the address in the next word */

int xz_hot_branch(uint32_t from, uint32_t to, uint32_t *word)
{
    int64_t distance = (int64_t)to - ((int64_t)from + 8);
    if (!word || (from & 3) || (to & 3) || distance < -0x2000000 || distance > 0x1fffffc) return -1;
    *word = 0xea000000u | (((uint32_t)(int32_t)distance >> 2) & 0xffffffu);
    return 0;
}

/* Only the shapes the firmware's prologues use are accepted; everything else is refused, not guessed. */
int xz_hot_movable(uint32_t word)
{
    unsigned rn = (word >> 16) & 15, rd = (word >> 12) & 15, rm = word & 15;
    if ((word >> 28) != 0xe) return 0;                                    /* unconditional instructions only */
    if ((word & 0x0fff0000u) == 0x092d0000u) return !(word & 0xa000u);    /* push {...} without sp or pc */
    if ((word & 0x0e000000u) == 0x04000000u) return rn != 15 && rd != 15; /* ldr/str, immediate offset */
    if ((word & 0x0fb00000u) == 0x03000000u) return rd != 15;             /* movw/movt */
    if ((word & 0x0e000090u) == 0x00000090u)                              /* ldrh/strh, immediate; no multiplies */
        return (word & 0x60u) && (word & 0x00400000u) && rn != 15 && rd != 15;
    if ((word & 0x0c000000u) == 0) {                                      /* data processing */
        unsigned op = (word >> 21) & 15, flags = (word >> 20) & 1;
        if (op >= 8 && op <= 11) { if (!flags) return 0; rd = 0; }        /* tst/teq/cmp/cmn; not msr or bx */
        if (op == 13 || op == 15) rn = 0;                                 /* mov/mvn have no first operand */
        if (!(word & 0x02000000u) && (rm == 15 || ((word & 0x10u) && ((word >> 8) & 15) == 15))) return 0;
        return rn != 15 && rd != 15;
    }
    return 0;
}

#ifdef __linux__
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define PAGE 4096u
/* The player's audio thread has the same priority (FIFO 99) and writes 64 frames every 1.45 ms into a buffer of 128.
 * The core it is tied to is taken last, when the thread sleeps between two periods, and is never held longer than
 * AUDIO_US. A core where it may run is found by asking the kernel, not assumed: if it may run anywhere, every core
 * keeps to the short times. No other core is held for as long as one period either: the audio thread may need a lock
 * whose owner was stopped there. The tests in an emulator, whose processors stop for milliseconds, use longer times. */
#ifndef XZ_HOT_MEET_US
#define XZ_HOT_MEET_US 500u     /* the other cores must meet within this, or everybody goes back to work */
#endif
#ifndef XZ_HOT_AUDIO_MEET_US
#define XZ_HOT_AUDIO_MEET_US 400u /* then the audio core within this: it comes when the audio thread sleeps */
#endif
#ifndef XZ_HOT_HOLD_US
#define XZ_HOT_HOLD_US 1300u    /* another core never waits longer than this for the writer */
#endif
#ifndef XZ_HOT_AUDIO_US
#define XZ_HOT_AUDIO_US 1000u   /* the audio core never longer than this */
#endif
#ifndef XZ_HOT_WRITE_US
#define XZ_HOT_WRITE_US 300u    /* words are written for this long, then the cores are let go and the rest follows */
#endif
#ifndef XZ_HOT_ASK_US
#define XZ_HOT_ASK_US 300u      /* the memory map is not free: every core goes back to work after this */
#endif

struct hook { uint32_t address, stock, armed; unsigned char group, place, state; };
static struct hook hooks[XZ_HOT_HOOKS];
static unsigned hook_count, slot_count;
static uint32_t slot_page;
static int memory = -1;
static xz_hot_group_of plan_of;

/* The player's text ends at 0x4ad000 and its data starts at 0x4b5000 (rbp 1.26, 64 KiB segment alignment): eight
 * pages nobody maps, in range of every hook. The pages under the image are the second choice. */
static const uint32_t page_choice[] = {0x4ad000, 0x4ae000, 0x4b4000, 0x7000, 0x6000, 0x5000};

static uint32_t now_us(void)
{
    struct timespec t;
    syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t); /* clock_gettime is in librt in glibc 2.13 */
    return (uint32_t)t.tv_sec * 1000000u + (uint32_t)t.tv_nsec / 1000u;
}

static uint32_t peek(uint32_t address)
{
    return __atomic_load_n((const uint32_t *)(uintptr_t)address, __ATOMIC_ACQUIRE);
}

/* One word through /proc/self/mem. The kernel stores it with one aligned store, on a private copy of the page, then
 * cleans it from the data cache and invalidates the instruction cache and branch predictor on every core
 * (flush_ptrace_access). No page protection changes, so the memory map is not rewritten under the other threads. */
static int poke(uint32_t address, uint32_t word)
{
    ssize_t n;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    do n = pwrite(memory, &word, 4, (off_t)address); while (n < 0 && errno == EINTR);
    return n == 4 && peek(address) == word ? 0 : -1;
}

int xz_hot_prepare(xz_hot_group_of plan)
{
    if (slot_page) return 0;
    if (!plan || sysconf(_SC_PAGESIZE) != (long)PAGE) return -1;
    if (memory < 0) memory = open("/proc/self/mem", O_RDWR | O_CLOEXEC);
    if (memory < 0) return -1;
    for (unsigned i = 0; i < sizeof page_choice / sizeof page_choice[0]; i++) {
        void *want = (void *)(uintptr_t)page_choice[i];
        /* A hint, never MAP_FIXED: a page somebody uses is left alone. */
        void *page = mmap(want, PAGE, PROT_READ | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (page == MAP_FAILED) continue;
        if (page == want && !poke(page_choice[i], LDR_PC_NEXT)) {
            slot_page = page_choice[i]; plan_of = plan;
            return 0;
        }
        munmap(page, PAGE);
    }
    close(memory); memory = -1;
    return -1;
}

static struct hook *admit(uint32_t address, uint32_t expected)
{
    int where = plan_of ? plan_of(address) : -1;
    if (!slot_page || (address & 3) || where < 0 || where >= XZ_HOT_GROUPS * 256 || hook_count >= XZ_HOT_HOOKS) return NULL;
    for (unsigned i = 0; i < hook_count; i++) if (hooks[i].address == address) return NULL;
    /* The same word written back: proves the page can be written, and gives it its private copy now rather than
       while the cores are held. */
    if (peek(address) != expected || poke(address, expected)) return NULL;
    struct hook *h = &hooks[hook_count];
    h->address = address; h->stock = expected;
    h->group = (unsigned char)(where / 256); h->place = (unsigned char)(where % 256);
    return h;
}

static void admitted(struct hook *h, uint32_t armed)
{
    h->armed = armed;
    __atomic_store_n(&h->state, XZ_HOT_PENDING, __ATOMIC_RELEASE);
    __atomic_store_n(&hook_count, hook_count + 1, __ATOMIC_RELEASE);
}

int xz_hot_code(uint32_t address, const unsigned char guard[8], void *replacement, void **original)
{
    uint32_t first, second, slot = slot_page + 16u * slot_count, enter, back;
    if (!guard || !replacement || !original || !slot_page || 16u * (slot_count + 1u) > PAGE) return -1;
    memcpy(&first, guard, 4); memcpy(&second, guard + 4, 4);
    if (!xz_hot_movable(first) || xz_hot_branch(address, slot, &enter) ||
        xz_hot_branch(slot + 12, address + 4, &back)) return -1;
    struct hook *h = admit(address, first);
    if (!h || peek(address + 4) != second) return -1;
    if (poke(slot + 4, (uint32_t)(uintptr_t)replacement) || poke(slot, LDR_PC_NEXT) ||
        poke(slot + 12, back) || poke(slot + 8, first)) return -1;
    slot_count++;
    __atomic_store_n(original, (void *)(uintptr_t)(slot + 8), __ATOMIC_SEQ_CST);
    admitted(h, enter);
    return 0;
}

int xz_hot_word(uint32_t address, uint32_t expected, uint32_t value)
{
    struct hook *h = admit(address, expected);
    if (!h) return -1;
    admitted(h, value);
    return 0;
}

unsigned xz_hot_count(unsigned group, enum xz_hot_state state)
{
    unsigned n = 0, count = __atomic_load_n(&hook_count, __ATOMIC_ACQUIRE);
    for (unsigned i = 0; i < count; i++) n += hooks[i].group == group && hooks[i].state == state;
    return n;
}

/* ---- holding the cores ---- */

struct meeting { uint32_t arrived, over, left_early, asking, asked_at; };
struct seat { struct meeting *m; sem_t start; int cpu, ready; uint32_t limit, held; pthread_t thread; };

static int take_core(int cpu)
{
    cpu_set_t one;
    struct sched_param top = {.sched_priority = 99};
    CPU_ZERO(&one); CPU_SET(cpu, &one);
    return sched_setaffinity(0, sizeof one, &one) || sched_setscheduler(0, SCHED_FIFO, &top) ? -1 : 0;
}

static void *hold_core(void *argument)
{
    struct seat *seat = argument;
    struct meeting *m = seat->m;
    int ok = !take_core(seat->cpu);
    __atomic_store_n(&seat->ready, ok ? 1 : -1, __ATOMIC_RELEASE);
    while (sem_wait(&seat->start) && errno == EINTR) {}
    if (!ok || __atomic_load_n(&m->over, __ATOMIC_ACQUIRE)) return NULL;
    uint32_t since = now_us();
    __atomic_add_fetch(&m->arrived, 1, __ATOMIC_ACQ_REL);
    while (!__atomic_load_n(&m->over, __ATOMIC_ACQUIRE))
        if (now_us() - since > seat->limit ||
            (__atomic_load_n(&m->asking, __ATOMIC_ACQUIRE) && (int32_t)(now_us() - m->asked_at) > (int32_t)XZ_HOT_ASK_US)) {
            __atomic_store_n(&m->left_early, 1, __ATOMIC_RELEASE);
            break;
        }
    seat->held = now_us() - since;
    return NULL;
}

/* The cores where a thread of this process with priority 99 may run, this file's own aside. ~0: none was found.
 * tied: one such thread that is tied to one core, the audio thread. */
static unsigned audio_cores(int *tied)
{
    char path[64], text[512];
    unsigned cores = 0;
    if (tied) *tied = 0;
    struct dirent *entry;
    DIR *tasks = opendir("/proc/self/task");
    if (!tasks) return ~0u;
    while ((entry = readdir(tasks))) {
        int tid = atoi(entry->d_name), field = 2, fd;
        cpu_set_t set;
        if (tid <= 0) continue;
        snprintf(path, sizeof path, "/proc/self/task/%d/stat", tid);
        if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0) continue;
        ssize_t n = read(fd, text, sizeof text - 1);
        close(fd);
        if (n <= 0) continue;
        text[n] = 0;
        char *at = strrchr(text, ')');
        while (at && field < 40) { at = strchr(at + 1, ' '); field++; }
        if (!at || atoi(at + 1) != 99) continue;
        CPU_ZERO(&set);
        if (sched_getaffinity(tid, sizeof set, &set)) return ~0u;
        unsigned its = 0;
        for (unsigned cpu = 0; cpu < 32; cpu++) if (CPU_ISSET(cpu, &set)) its |= 1u << cpu;
        cores |= its;
        if (tied && its && !(its & (its - 1))) *tied = tid;
    }
    closedir(tasks);
    return cores ? cores : ~0u;
}

/* How often the audio thread has gone back to sleep, which it does after every period; 0 when it is not found. For
 * one thread at a time, not while a group is armed. */
unsigned long xz_hot_audio_periods(void)
{
    static int thread;
    char path[64], text[2048];
    for (int look = 0; look < 2; look++) {
        if (!thread) audio_cores(&thread);
        if (!thread) return 0;
        snprintf(path, sizeof path, "/proc/self/task/%d/status", thread);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        ssize_t n = fd < 0 ? 0 : read(fd, text, sizeof text - 1);
        if (fd >= 0) close(fd);
        text[n > 0 ? n : 0] = 0;
        char *at = strstr(text, "\nvoluntary_ctxt_switches:");
        if (at) return strtoul(at + 25, NULL, 10);
        thread = 0; /* it ended: another one may have taken over */
    }
    return 0;
}

/* How often this thread went to sleep in the kernel. */
static long sleeps(void)
{
    struct rusage use;
    return getrusage(RUSAGE_THREAD, &use) ? -1 : use.ru_nvcsw;
}

/* 1: a write to the player's program would not have to wait. The kernel takes the lock of the memory map for each
 * one. When a thread was stopped while it held that lock, the first write would sleep until the other cores are let
 * go, and the words would change while the player runs. A read takes the same lock and changes nothing. Once it went
 * through with every core held, no thread is left that could take the lock before the words are written. While it
 * waits the other cores leave: one of them may be what the lock's owner needs. */
static int map_is_free(struct meeting *m)
{
    uint32_t word;
    long before = sleeps();
    m->asked_at = now_us();
    __atomic_store_n(&m->asking, 1, __ATOMIC_RELEASE);
    int is_free = pread(memory, &word, 4, (off_t)slot_page) == 4 && before >= 0 && sleeps() == before;
    __atomic_store_n(&m->asking, 0, __ATOMIC_RELEASE);
    return is_free;
}

struct job { int (*work)(void *); void *context; struct xz_hot_result *out; int rc; };

static int arrived(struct meeting *m, uint32_t wanted, uint32_t limit)
{
    uint32_t begin = now_us();
    while (__atomic_load_n(&m->arrived, __ATOMIC_ACQUIRE) < wanted) if (now_us() - begin > limit) return 0;
    return 1;
}

/* Runs work() on core 0 while one thread of ours holds each other core. rc 1: the cores did not meet, nothing ran. */
static void *lead(void *argument)
{
    struct job *job = argument;
    struct meeting m = {0};
    struct seat seat[8];
    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    int others = 0, ready = 1, last;
    unsigned audio = audio_cores(NULL);
    if (cores < 1 || cores > 8) return NULL;
    /* Tied to one core that is not this one: that core comes last. Otherwise the last one does. */
    int tied = audio && !(audio & (audio - 1)) && !(audio & 1) && __builtin_ctz(audio) < cores;
    last = tied ? __builtin_ctz(audio) : (int)cores - 1;
    for (int n = 1; n < cores; n++) {
        int cpu = n == cores - 1 ? last : n < last ? n : n + 1;
        memset(&seat[others], 0, sizeof seat[others]);
        seat[others].m = &m; seat[others].cpu = cpu;
        seat[others].limit = !tied || cpu == last ? XZ_HOT_AUDIO_US : XZ_HOT_HOLD_US;
        if (sem_init(&seat[others].start, 0, 0)) { ready = 0; break; }
        if (pthread_create(&seat[others].thread, NULL, hold_core, &seat[others])) { sem_destroy(&seat[others].start); ready = 0; break; }
        others++;
    }
    for (int i = 0; i < others; i++) {
        for (int wait = 0; wait < 500 && !__atomic_load_n(&seat[i].ready, __ATOMIC_ACQUIRE); wait++) usleep(1000);
        if (__atomic_load_n(&seat[i].ready, __ATOMIC_ACQUIRE) != 1) ready = 0;
    }
    if (ready && !take_core(0)) {
        const struct sched_param normal = {.sched_priority = 0};
        uint32_t begin = now_us(), held;
        /* The audio core only when the others are already here. */
        for (int i = 0; i + 1 < others; i++) sem_post(&seat[i].start);
        if (arrived(&m, others ? (uint32_t)others - 1 : 0, tied ? XZ_HOT_MEET_US : XZ_HOT_AUDIO_MEET_US / 2)) {
            int is_free = map_is_free(&m); /* once before the audio core is asked, once with it */
            if (is_free && others) sem_post(&seat[others - 1].start);
            if (is_free && arrived(&m, (uint32_t)others, tied ? XZ_HOT_AUDIO_MEET_US : XZ_HOT_AUDIO_MEET_US / 2) &&
                (is_free = map_is_free(&m)) && !__atomic_load_n(&m.left_early, __ATOMIC_ACQUIRE)) {
                long before = sleeps();
                job->rc = job->work(job->context);
                int slept = sleeps() != before;
                if (slept) job->out->slept = 1;
                if (slept || __atomic_load_n(&m.left_early, __ATOMIC_ACQUIRE)) job->out->exclusive = 0;
            }
            if (!is_free) job->out->map_waits++;
        }
        __atomic_store_n(&m.over, 1, __ATOMIC_RELEASE);
        held = now_us() - begin;
        if (held > job->out->pause_us) job->out->pause_us = held;
        sched_setscheduler(0, SCHED_OTHER, &normal);
    }
    __atomic_store_n(&m.over, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < others; i++) sem_post(&seat[i].start);
    for (int i = 0; i < others; i++) { pthread_join(seat[i].thread, NULL); sem_destroy(&seat[i].start); }
    if (others && seat[others - 1].held > job->out->audio_us) job->out->audio_us = seat[others - 1].held;
    return NULL;
}

/* On a thread of its own, so the caller keeps its scheduling and cores. */
static int with_cores_held(int (*work)(void *), void *context, struct xz_hot_result *out)
{
    struct job job = {work, context, out, 1};
    pthread_t thread;
    out->attempts++;
    if (pthread_create(&thread, NULL, lead, &job)) return 1;
    pthread_join(thread, NULL);
    return job.rc;
}

/* ---- groups ---- */

/* next: the words before it are done. at: how far the last meeting came. */
struct change { int begun; unsigned count, next, at; struct hook *list[XZ_HOT_HOOKS]; struct xz_hot_result *out; };

/* Before the cores are held: which words, in the order of their places. */
static void choose(struct change *c, unsigned group)
{
    unsigned count = __atomic_load_n(&hook_count, __ATOMIC_ACQUIRE);
    for (unsigned i = 0; i < count; i++) {
        struct hook *h = &hooks[i];
        if (h->group != group || h->state != XZ_HOT_PENDING) continue;
        unsigned at = c->count++;
        for (; at && c->list[at - 1]->place > h->place; at--) c->list[at] = c->list[at - 1];
        c->list[at] = h;
    }
}

/* The kernel refused a write it accepted at registration: the group becomes stock again, last word first. */
static int put_back(struct change *c)
{
    for (unsigned k = c->count; k-- > 0;) if (peek(c->list[k]->address) == c->list[k]->armed) (void)poke(c->list[k]->address, c->list[k]->stock);
    return -1;
}

/* From the first word that is not done, for as long as the cores may be held. */
static int write_words(void *context)
{
    struct change *c = context;
    uint32_t begin = now_us();
    /* All or nothing: every word is checked before the first one changes. */
    for (unsigned i = 0; !c->begun && i < c->count; i++) if (peek(c->list[i]->address) != c->list[i]->stock) return -1;
    c->begun = 1;
    for (c->at = c->next; c->at < c->count; c->at++) {
        if (c->at > c->next && now_us() - begin > XZ_HOT_WRITE_US) break;
        if (poke(c->list[c->at]->address, c->list[c->at]->armed)) return put_back(c);
    }
    return 0;
}

int xz_hot_arm(unsigned group, struct xz_hot_result *out)
{
    struct xz_hot_result none, *result = out ? out : &none;
    struct change change = {.out = result};
    int rc = 0;
    memset(result, 0, sizeof *result);
    choose(&change, group);
    result->exclusive = 1;
    for (int failed = 0; change.next < change.count;) {
        result->exclusive = 1;
        rc = with_cores_held(write_words, &change, result);
        if (rc < 0) break;
        if (rc && !change.begun) return 1;
        /* Only a complete meeting counts: words written while a core had left, or while the writer slept, are written
         * once more. Until the last one the player runs with a part of the group, which is right (attach_plan.c). */
        if (!rc && result->exclusive) { change.next = change.at; failed = 0; }
        else if (++failed == 40) {
            result->exclusive = 0; /* the rest without the other cores */
            for (rc = 0; !rc && change.next < change.count; change.next++)
                if (poke(change.list[change.next]->address, change.list[change.next]->armed)) rc = put_back(&change);
            break;
        }
        usleep(3000); /* two periods of the audio thread */
    }
    for (unsigned i = 0; i < change.count; i++) change.list[i]->state = rc ? XZ_HOT_BLOCKED : XZ_HOT_ARMED;
    if (!rc) result->written = change.count;
    return rc;
}
#endif
