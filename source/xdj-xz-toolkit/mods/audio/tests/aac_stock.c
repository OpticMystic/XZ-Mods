/* SPDX-License-Identifier: MIT */
/* ARM (qemu-arm) harness for the AAC decoder inside the player's own rbp 1.26, which the user supplies: nothing of it
   is in this repository. Used by verify_aac.py --rbp; not part of any runtime.
     pcm RBP ADTS OUT        decks 1/2's decoder on the same access units, 16-bit, to compare with decks 3/4's
     guard RBP SEED COUNT    noise into that decoder between PROT_NONE guards with SIGSEGV recovery
     swapped RBP SEED COUNT  the same with the player's own SIGSEGV handler installed
   guard and swapped are why decks 3/4 do not call it (vendor/faad3/UPSTREAM.md): its TNS filter can run out of its
   workspace, and while the player looks up a track its handler returns to the faulting instruction for ever. */
#define _GNU_SOURCE
#include <elf.h>
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#define GUARD (1u << 20)
#define WORKSPACE 20480u /* 20,000 bytes */
typedef void *(*init_fn)(uint32_t *);
typedef int (*decode_fn)(void *, const uint8_t *, int, int16_t *, int *);
static const init_fn init = (init_fn)0x3b03b4;       /* TMC_AACDec_Init */
static const decode_fn decode = (decode_fn)0x3b04b8; /* TMC_AACDec_Decode */
static sigjmp_buf recover;
static uintptr_t fault;
static unsigned long returns;
static void die(const char *what) { perror(what); exit(2); }
static void ours(int s, siginfo_t *i, void *c) { (void)s; (void)c; fault = (uintptr_t)i->si_addr; siglongjmp(recover, 1); }
/* rbp signal_handler 0x12af38: siglongjmp on the one registered thread, plain return on every other. Installed and
   removed around each library lookup (exception_initialize 0x12b108: DsqlContent_GetSongInf, GetFilePath, ...). */
static void players(int s) {
    (void)s;
    if (++returns < 100000) return;
    printf("LIVELOCK: one bad access faulted %lu times, the thread never left it\n", returns);
    fflush(stdout); _exit(0);
}
static void load(const char *path) {
    int fd = open(path, O_RDONLY);
    Elf32_Ehdr e;
    if (fd < 0 || pread(fd, &e, sizeof e, 0) != (ssize_t)sizeof e) die(path);
    for (int i = 0; i < e.e_phnum; ++i) {
        Elf32_Phdr p;
        if (pread(fd, &p, sizeof p, (off_t)(e.e_phoff + (unsigned)i * sizeof p)) != (ssize_t)sizeof p) die(path);
        if (p.p_type != PT_LOAD || !(p.p_flags & PF_X)) continue;
        uintptr_t begin = p.p_vaddr & ~4095u;
        size_t bytes = (p.p_vaddr + p.p_memsz - begin + 4095u) & ~4095u;
        if (mmap((void *)begin, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != (void *)begin ||
            pread(fd, (void *)p.p_vaddr, p.p_filesz, (off_t)p.p_offset) != (ssize_t)p.p_filesz ||
            mprotect((void *)begin, bytes, PROT_READ | PROT_EXEC)) die("map rbp");
    }
    close(fd);
}
static void start(uint8_t *workspace, unsigned rate) {
    uint32_t p[5] = {(uint32_t)workspace, 0, rate, 0, 99};
    memset(workspace, 0, WORKSPACE);
    if (init(p) != workspace || p[4]) { fputs("TMC_AACDec_Init refused\n", stderr); exit(2); }
}
static uint32_t state;
static uint32_t rnd(void) { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
int main(int argc, char **argv) {
    static uint8_t in[8192];
    static int16_t out[2048];
    int info[4];
    if (argc != 5) return 2;
    load(argv[2]);
    uint8_t *arena = mmap(NULL, 2 * GUARD + WORKSPACE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), *workspace = arena + GUARD;
    if (arena == MAP_FAILED || mprotect(workspace, WORKSPACE, PROT_READ | PROT_WRITE)) die("workspace");
    if (!strcmp(argv[1], "pcm")) {
        FILE *f = fopen(argv[3], "rb"), *o = fopen(argv[4], "wb");
        unsigned char h[7];
        int started = 0;
        if (!f || !o) die(argv[3]);
        while (fread(h, 1, sizeof h, f) == sizeof h) {
            unsigned bytes = ((h[3] & 3u) << 11 | (unsigned)h[4] << 3 | h[5] >> 5) - 7u;
            if (bytes > 1536 || fread(in, 1, bytes, f) != bytes) die("access unit");
            if (!started) start(workspace, (h[2] >> 2 & 15u) - 3u); /* 0 48k, 1 44.1k, 2 32k */
            started = 1;
            if (decode(workspace, in, (int)bytes, out, info)) { fputs("stock decoder error\n", stderr); return 1; }
            for (unsigned i = 0; i < 1024; ++i) { /* mono goes to both channels, as fileRead does */
                int16_t s[2] = {out[i * (unsigned)info[1]], out[i * (unsigned)info[1] + (unsigned)info[1] - 1u]};
                if (fwrite(s, sizeof s, 1, o) != 1) die(argv[4]);
            }
        }
        return fclose(o) != 0;
    }
    int swapped = !strcmp(argv[1], "swapped");
    state = (uint32_t)strtoul(argv[3], NULL, 0) | 1u;
    unsigned long count = strtoul(argv[4], NULL, 0), caught = 0, outside = 0;
    struct sigaction a;
    memset(&a, 0, sizeof a);
    if (swapped) a.sa_handler = players; else { a.sa_sigaction = ours; a.sa_flags = SA_SIGINFO | SA_NODEFER; }
    sigaction(SIGSEGV, &a, NULL);
    start(workspace, 1);
    for (volatile unsigned long k = 0; k < count; ++k) {
        int bytes = 1 + (int)(rnd() % 1536);
        for (int i = 0; i < bytes; ++i) in[i] = (uint8_t)rnd();
        if (sigsetjmp(recover, 1)) {
            caught++;
            if (fault < (uintptr_t)arena || fault >= (uintptr_t)arena + 2 * GUARD + WORKSPACE) outside++;
            start(workspace, 1);
            continue;
        }
        (void)decode(workspace, in, bytes, out, info);
    }
    printf("%lu units, %lu runaway faults caught, %lu outside the guards\n", count, caught, outside);
    return outside != 0;
}
