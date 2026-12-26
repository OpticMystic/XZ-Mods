/* SPDX-License-Identifier: MIT */
/* How did the player die? Appends one record per fatal signal (first eight per process) and one for exit() to
 * /dev/shm/xz-crash.log, then lets the stock handler (or the default action) run exactly as before.
 *
 * Stock rbp installs its own handlers for SIGBUS, SIGSEGV, SIGILL and SIGTRAP (exception_initialize): on its
 * registered thread it siglongjmps back to a recovery point, on any other thread it returns. SIGABRT (glibc's heap
 * checks) has no stock handler. Deaths of the Link file service left no kernel line and no log, so the record is
 * the evidence: signal, code, fault address, pc, lr, sp, r0-r12, 16 stack words, the thread id and its name.
 * The handler uses only async-signal-safe calls (open, write, read, close, syscall). It chains to whatever was
 * installed before it; xz_crash_record_service re-arms (normal-priority worker) when stock replaces it later. */
#define _GNU_SOURCE
#include "crash_record.h"
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

#ifndef CRASH_LOG
#define CRASH_LOG "/dev/shm/xz-crash.log"
#endif
static const int watched[] = {SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGABRT, SIGFPE};
#define WATCHED (int)(sizeof watched / sizeof watched[0])
static struct sigaction previous[WATCHED];
static int records;
static volatile sig_atomic_t fatal_latch;

static uintptr_t context_pc(const void *context)
{
    if (!context) return 0;
    const ucontext_t *uc = (const ucontext_t *)context;
#if defined(__arm__)
    return (uintptr_t)uc->uc_mcontext.arm_pc;
#elif defined(__x86_64__) && defined(REG_RIP)
    return (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__i386__) && defined(REG_EIP)
    return (uintptr_t)uc->uc_mcontext.gregs[REG_EIP];
#elif defined(__aarch64__)
    return (uintptr_t)uc->uc_mcontext.pc;
#else
    (void)uc;
    return 0;
#endif
}

static int is_sync_fault(int sig, const siginfo_t *si)
{
    if (sig != SIGSEGV && sig != SIGBUS && sig != SIGILL && sig != SIGFPE && sig != SIGTRAP) return 0;
    return !si || si->si_code > 0;
}

static char *hex(char *p, uint32_t v)
{
    static const char d[] = "0123456789abcdef";
    for (int i = 7; i >= 0; i--) *p++ = d[(v >> (i * 4)) & 15];
    return p;
}
static char *dec(char *p, long v)
{
    char t[24]; int n = 0;
    if (v < 0) { *p++ = '-'; v = -v; }
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 23);
    while (n) *p++ = t[--n];
    return p;
}
static char *str(char *p, const char *s) { while (*s) *p++ = *s++; return p; }

static void write_record(const char *what, int sig, const siginfo_t *si, const ucontext_t *uc)
{
    char line[640], *p = line;
    long tid = syscall(SYS_gettid);
    p = str(p, what); p = str(p, " sig="); p = dec(p, sig);
    p = str(p, " tid="); p = dec(p, tid); p = str(p, " pid="); p = dec(p, (long)getpid());
    char comm[32] = {0}, path[48], *q = path;
    q = str(q, "/proc/self/task/"); q = dec(q, tid); q = str(q, "/comm"); *q = 0;
    int c = open(path, O_RDONLY);
    if (c >= 0) { ssize_t n = read(c, comm, sizeof comm - 1); close(c); if (n > 0) comm[n - (comm[n - 1] == '\n')] = 0; }
    p = str(p, " thread="); p = str(p, comm[0] ? comm : "?");
    if (si) { p = str(p, " code="); p = dec(p, si->si_code); p = str(p, " addr="); p = hex(p, (uint32_t)(uintptr_t)si->si_addr); }
#if defined(__arm__)
    if (uc) {
        const mcontext_t *m = &uc->uc_mcontext;
        p = str(p, " pc="); p = hex(p, m->arm_pc); p = str(p, " lr="); p = hex(p, m->arm_lr);
        p = str(p, " sp="); p = hex(p, m->arm_sp); p = str(p, " fault="); p = hex(p, m->fault_address);
        const unsigned long r[13] = {m->arm_r0, m->arm_r1, m->arm_r2, m->arm_r3, m->arm_r4, m->arm_r5, m->arm_r6,
                                     m->arm_r7, m->arm_r8, m->arm_r9, m->arm_r10, m->arm_fp, m->arm_ip};
        p = str(p, " r=");
        for (int i = 0; i < 13; i++) { p = hex(p, (uint32_t)r[i]); *p++ = i < 12 ? ',' : ' '; }
        /* 16 words of the faulting stack, read through /proc/self/mem so a bad sp cannot fault again here */
        int mem = open("/proc/self/mem", O_RDONLY);
        uint32_t words[16];
        if (mem >= 0 && pread(mem, words, sizeof words, (off_t)m->arm_sp) == (ssize_t)sizeof words) {
            p = str(p, "stack=");
            for (int i = 0; i < 16; i++) { p = hex(p, words[i]); *p++ = i < 15 ? ',' : ' '; }
        }
        if (mem >= 0) close(mem);
    }
#else
    (void)uc;
#endif
    *p++ = '\n';
    int fd = open(CRASH_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) { ssize_t w = write(fd, line, (size_t)(p - line)); (void)w; close(fd); }
}

static void on_signal(int sig, siginfo_t *si, void *context)
{
    int index = -1;
    for (int i = 0; i < WATCHED; i++) if (watched[i] == sig) index = i;
    if (__atomic_add_fetch(&records, 1, __ATOMIC_RELAXED) <= 8) write_record("CRASH", sig, si, context);
    if (index < 0) return;
    uintptr_t pc_before = context_pc(context);
    int sync_fault = is_sync_fault(sig, si);
    const struct sigaction *was = &previous[index];
    if (was->sa_flags & SA_SIGINFO) {
        if (was->sa_sigaction && was->sa_sigaction != on_signal) {
            was->sa_sigaction(sig, si, context);
            /* Stock rbp's exception handler siglongjmps on its registered thread, but returns on every other
             * thread with arm_pc unchanged; returning here would re-execute the faulting instruction forever. */
            if (sig != SIGABRT && (!sync_fault || (pc_before && context_pc(context) != pc_before))) return;
        }
    } else if (was->sa_handler != SIG_DFL && was->sa_handler != SIG_IGN) {
        was->sa_handler(sig);
        if (!sync_fault && sig != SIGABRT) return;
    } else if (was->sa_handler == SIG_IGN) {
        if (!sync_fault && sig != SIGABRT) return;
    }
    /* Default action: latch against 1 Hz re-arming, put SIG_DFL back, and let the fault end the process. */
    __atomic_store_n(&fatal_latch, 1, __ATOMIC_RELEASE);
    struct sigaction def; memset(&def, 0, sizeof def); def.sa_handler = SIG_DFL; sigemptyset(&def.sa_mask);
    sigaction(sig, &def, NULL);
    if (sig == SIGABRT || sig == SIGTRAP || sig == SIGFPE || (si && si->si_code <= 0)) raise(sig);
}

static void on_exit_record(void) { write_record("EXIT", 0, NULL, NULL); }

void xz_crash_record_service(void)
{
    if (__atomic_load_n(&fatal_latch, __ATOMIC_ACQUIRE)) return;
    for (int i = 0; i < WATCHED; i++) {
        struct sigaction now;
        if (sigaction(watched[i], NULL, &now)) continue;
        if ((now.sa_flags & SA_SIGINFO) && now.sa_sigaction == on_signal) continue;
        struct sigaction mine; memset(&mine, 0, sizeof mine);
        mine.sa_sigaction = on_signal; mine.sa_flags = SA_SIGINFO | SA_NODEFER; sigemptyset(&mine.sa_mask);
        previous[i] = now; /* stock's (or the default) runs after the record */
        sigaction(watched[i], &mine, NULL);
    }
}

void xz_crash_record_start(void)
{
    xz_crash_record_service();
    atexit(on_exit_record);
}
