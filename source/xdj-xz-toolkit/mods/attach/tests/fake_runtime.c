/* SPDX-License-Identifier: MIT */
/* Stands in for the modules of the runtime around the real attach_runtime.c, attach_plan.c and hot_hook.c: registers
 * every hook of the plan, with a replacement that calls the original. */
#define _GNU_SOURCE
#include "../../attach_runtime.h"
#include "../../hot_hook.h"
#include "fake_player.h"
#include "fake_hooks.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <unistd.h>

typedef uint32_t (*call_t)(uint32_t, uint32_t, uint32_t, uint32_t);
static call_t original[FAKE_COUNT];
_Thread_local uint32_t per_thread_calls = 7;  /* through xz_emutls.c, from every calling thread */

static uint32_t hooked(unsigned i, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    call_t stock = __atomic_load_n(&original[i], __ATOMIC_RELAXED);
    if (!stock || per_thread_calls++ < 7) return 0;
    return stock(a, b, c, d) | FAKE_HOOKED;
}
#define HOOK(i) static uint32_t hook_##i(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return hooked(i, a, b, c, d); }
FAKE_EACH(HOOK)
#define NAME(i) hook_##i,
static const call_t replacements[FAKE_COUNT] = {FAKE_EACH(NAME)};

void xz_log(const char *text)
{
    int fd = open("/tmp/attach.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    struct timespec t;
    char when[24];
    clock_gettime(CLOCK_MONOTONIC, &t);
    int n = snprintf(when, sizeof when, " t=%ld\n", (long)t.tv_sec * 1000 + t.tv_nsec / 1000000);
    if (write(fd, text, strlen(text)) < 0 || write(fd, when, (size_t)n) < 0) {}
    close(fd);
}
int xz_read_memory(uint32_t address, void *out, size_t n) { memcpy(out, (void *)(uintptr_t)address, n); return 0; }
#define OWN(name) __attribute__((alias(#name), visibility("hidden")))
__attribute__((visibility("default"))) int umount2(const char *target, int flags) { (void)target; (void)flags; return 0; }
__attribute__((visibility("default"))) int umount(const char *target) { (void)target; return 0; }
extern OWN(umount2) int xz_own_umount2(const char *target, int flags);
extern OWN(umount) int xz_own_umount(const char *target);
__attribute__((visibility("default"))) ssize_t sendto(int f, const void *p, size_t n, int l, const struct sockaddr *a, socklen_t s) { (void)f; (void)p; (void)l; (void)a; (void)s; return (ssize_t)n; }
__attribute__((visibility("default"))) ssize_t recvfrom(int f, void *p, size_t n, int l, struct sockaddr *a, socklen_t *s) { (void)f; (void)p; (void)n; (void)l; (void)a; (void)s; return 0; }
extern OWN(sendto) ssize_t xz_own_sendto(int f, const void *p, size_t n, int l, const struct sockaddr *a, socklen_t s);
extern OWN(recvfrom) ssize_t xz_own_recvfrom(int f, void *p, size_t n, int l, struct sockaddr *a, socklen_t *s);

int xz_runtime_started(void) { return 0; }
int xz_runtime_player_known(void) { return 1; }

/* The cold form (8 bytes, no care) in a running player: what the hot form is for. */
static void cold_form(uint32_t address, const unsigned char guard[8], uint32_t to, call_t *stock)
{
    uint32_t *t = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memcpy(t, guard, 8); t[2] = 0xe51ff004; t[3] = address + 8;
    __builtin___clear_cache((char *)t, (char *)(t + 4));
    *stock = (call_t)(uintptr_t)t;
    uint32_t page = address & ~4095u;
    mprotect((void *)(uintptr_t)page, 8192, PROT_READ | PROT_WRITE | PROT_EXEC);
    ((volatile uint32_t *)(uintptr_t)address)[0] = 0xe51ff004;
    ((volatile uint32_t *)(uintptr_t)address)[1] = to;
    __builtin___clear_cache((char *)(uintptr_t)address, (char *)(uintptr_t)address + 8);
    mprotect((void *)(uintptr_t)page, 8192, PROT_READ | PROT_EXEC);
}

int xz_runtime_attach_start(void)
{
    const char *test = xz_mods_getenv("TEST");
    for (unsigned i = 0; i < FAKE_COUNT; i++) {
        uint32_t address = fake_hooks[i].address, stock;
        if (address == 0x13ad0c || address == 0xd9fb8 || address >= 0x4b5000) continue; /* attach_runtime.c's own */
        memcpy(&stock, fake_hooks[i].guard, 4);
        if (address == 0x479090 || address == 0x478d3c || address == 0x3ea45c) {
            __atomic_store_n(&original[i], (call_t)(uintptr_t)stock, __ATOMIC_SEQ_CST);
            if (xz_hot_word(address, stock, (uint32_t)(uintptr_t)replacements[i])) return XZ_ATTACH_START_REFUSED;
        } else if (test && !strcmp(test, "cold-form")) {
            cold_form(address, fake_hooks[i].guard, (uint32_t)(uintptr_t)replacements[i], &original[i]);
        } else if (xz_hot_code(address, fake_hooks[i].guard, (void *)replacements[i], (void **)&original[i])) {
            xz_log("fake: refused"); return XZ_ATTACH_START_REFUSED;
        }
        if (test && !strcmp(test, "refuse") && i == 41) return XZ_ATTACH_START_REFUSED;
    }
    return XZ_ATTACH_OK;
}
