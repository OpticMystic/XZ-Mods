/* SPDX-License-Identifier: MIT */
#ifndef XZ_STEM_LOAD_HOST_H
#define XZ_STEM_LOAD_HOST_H
/* A host stand-in for the unit around the stem loader of decks 1 and 2 (runtime.c, included here): the player's
 * memory for two decks, and a model of the USB stick. The stick serves one request at a time at stick_kbps, through a file
 * cache of 4 KiB pages with 128 KiB read-ahead; `page_ms` is charged per decoded stem page. Link with
 * --wrap=fread,pread,pread64,posix_fadvise,posix_fadvise64,drflac_open_memory (verify_stem_load.py). */
#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "../runtime.c"
#include "../../ram/budget.h"
#include "../stem_media.h"
#include <fcntl.h>
#include <stdarg.h>

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static double began;
static void say(const char *format, ...) {
    va_list a; va_start(a, format); printf("%7.2f s  ", now_s() - began); vprintf(format, a); va_end(a); puts(""); fflush(stdout);
}

/* ---- the stick ---- */
#define FILES 64
#define PAGES 65536u
static struct cached { dev_t dev; ino_t ino; unsigned char page[PAGES]; } cache[FILES];
static pthread_mutex_t cache_lock = PTHREAD_MUTEX_INITIALIZER, stick = PTHREAD_MUTEX_INITIALIZER;
static unsigned stick_kbps = 2700; /* atomic: pace() */
static double page_ms = 22; /* the unit: ram/extra.c; overcue_flat.h (79 ms a chunk of 3.3 pages) */
static uint64_t read_bytes[3]; /* atomics: from the stick, of the tracks, the stem files, the catalog */
static uint64_t looked_bytes;  /* atomic: asked for of the tracks through stdio: everything but a RAM copy */
static struct cached *cached_of(int fd, unsigned *kind) {
    struct stat st; char link[64], path[1024];
    *kind = 3u;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) return NULL;
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    ssize_t n = readlink(link, path, sizeof path - 1);
    if (n <= 0) return NULL;
    path[n] = 0;
    *kind = strstr(path, "/Contents/") ? 0u : strstr(path, "/CDJMODS/stems/") ? 1u : strstr(path, "/CDJMODS/") ? 2u : 3u;
    if (*kind == 3u) return NULL;
    for (unsigned i = 0; i < FILES; i++) {
        if (cache[i].ino == st.st_ino && cache[i].dev == st.st_dev) return &cache[i];
        if (!cache[i].ino) { cache[i].ino = st.st_ino; cache[i].dev = st.st_dev; return &cache[i]; }
    }
    abort();
}
static void pace(unsigned kbps) { __atomic_store_n(&stick_kbps, kbps, __ATOMIC_RELAXED); }
static void stick_read(int fd, uint64_t offset, uint64_t bytes) {
    unsigned kind;
    pthread_mutex_lock(&cache_lock);
    struct cached *c = cached_of(fd, &kind);
    pthread_mutex_unlock(&cache_lock);
    if (!c || !bytes) return;
    struct stat st; if (fstat(fd, &st)) return;
    for (uint64_t p = offset / 4096; p <= (offset + bytes - 1) / 4096 && p * 4096 < (uint64_t)st.st_size; p++) {
        if (__atomic_load_n(&c->page[p], __ATOMIC_ACQUIRE)) continue;
        pthread_mutex_lock(&stick);
        uint64_t end = p, last = ((uint64_t)st.st_size + 4095) / 4096;
        while (end < p + 32 && end < last && !__atomic_load_n(&c->page[end], __ATOMIC_ACQUIRE)) end++;
        if (end > p) {
            double t = (double)(end - p) * 4.096 / __atomic_load_n(&stick_kbps, __ATOMIC_RELAXED);
            struct timespec d = {(time_t)t, (long)((t - floor(t)) * 1e9)}; nanosleep(&d, NULL);
            __atomic_add_fetch(&read_bytes[kind], (end - p) * 4096, __ATOMIC_RELAXED);
            for (uint64_t q = p; q < end; q++) __atomic_store_n(&c->page[q], 1, __ATOMIC_RELEASE);
        }
        pthread_mutex_unlock(&stick);
    }
}
#ifdef XZ_HOST_MACRO_WRAP /* a linker without --wrap (zig): every call site is renamed by -D instead */
#undef fread
#undef pread
#undef pread64
#undef posix_fadvise
#undef posix_fadvise64
#define __real_fread fread
#define __real_pread64 pread64
#define __real_pread pread
extern ssize_t pread64(int, void *, size_t, off64_t);
extern ssize_t pread(int, void *, size_t, off_t);
extern size_t fread(void *, size_t, size_t, FILE *);
#endif
size_t __real_fread(void *, size_t, size_t, FILE *);
size_t __wrap_fread(void *out, size_t size, size_t n, FILE *f) {
    off_t at = ftello(f);
    unsigned kind = 3;
    pthread_mutex_lock(&cache_lock); (void)cached_of(fileno(f), &kind); pthread_mutex_unlock(&cache_lock);
    if (!kind) __atomic_add_fetch(&looked_bytes, (uint64_t)size * n, __ATOMIC_RELAXED);
    if (at >= 0) stick_read(fileno(f), (uint64_t)at, (uint64_t)size * n);
    return __real_fread(out, size, n, f);
}
ssize_t __real_pread64(int, void *, size_t, off64_t);
ssize_t __wrap_pread64(int fd, void *out, size_t n, off64_t at) { stick_read(fd, (uint64_t)at, n); return __real_pread64(fd, out, n, at); }
ssize_t __real_pread(int, void *, size_t, off_t);
ssize_t __wrap_pread(int fd, void *out, size_t n, off_t at) { stick_read(fd, (uint64_t)at, n); return __real_pread(fd, out, n, at); }
static int drop(int fd, off_t at, off_t n, int advice) {
    unsigned kind = 3;
    if (advice != POSIX_FADV_DONTNEED) return 0;
    pthread_mutex_lock(&cache_lock);
    struct cached *c = cached_of(fd, &kind);
    pthread_mutex_unlock(&cache_lock);
    uint64_t end = n ? (uint64_t)(at + n) / 4096 : PAGES;
    if (c) for (uint64_t p = (uint64_t)at / 4096; p < end && p < PAGES; p++) __atomic_store_n(&c->page[p], 0, __ATOMIC_RELEASE);
    return 0;
}
int __wrap_posix_fadvise(int fd, off_t at, off_t n, int advice) { return drop(fd, at, n, advice); }
int __wrap_posix_fadvise64(int fd, off_t at, off_t n, int advice) { return drop(fd, at, n, advice); }
#ifndef XZ_HOST_MACRO_WRAP
struct drflac; void *__real_drflac_open_memory(const void *, size_t, const void *);
void *__wrap_drflac_open_memory(const void *data, size_t n, const void *room) {
    if (page_ms > 0) { struct timespec d = {0, (long)(page_ms * 1e6)}; nanosleep(&d, NULL); }
    return __real_drflac_open_memory(data, n, room);
}
#endif

/* ---- the player's memory: two decks ---- */
static unsigned char memory[0x10000];
static pthread_mutex_t memory_lock = PTHREAD_MUTEX_INITIALIZER;
static void put(uint32_t at, uint32_t value) { memcpy(memory + at - 0x10000, &value, 4); }
int xz_read_memory(uint32_t at, void *out, size_t n) {
    if (at == XZ126_PLAY_ENGINE_CELL && n == 4) { uint32_t value = 0x10000; memcpy(out, &value, 4); return 0; }
    if (at < 0x10000 || (uint64_t)at + n > 0x20000) return -1;
    pthread_mutex_lock(&memory_lock); memcpy(out, memory + at - 0x10000, n); pthread_mutex_unlock(&memory_lock); return 0;
}
int xz_hook_arm(uint32_t address, const unsigned char guard[8], void *replacement, void **original) {
    (void)address; (void)guard; (void)replacement; *original = (void *)(uintptr_t)1; return 0;
}
static char log_text[65536]; /* under memory_lock */
void xz_log(const char *s) {
    pthread_mutex_lock(&memory_lock);
    size_t used = strlen(log_text);
    if (used + strlen(s) + 2 < sizeof log_text) { strcat(log_text, s); strcat(log_text, "\n"); }
    pthread_mutex_unlock(&memory_lock);
    if (getenv("XZ_BENCH_LOG")) say("log: %s", s);
}

static char path[2][1024];
static uint32_t frames[2];
static double loaded_at[2];
#ifndef XZ_LOAD_BEGIN /* the build before the fixes: xz_ram_track_load_begin */
#define XZ_LOAD_BEGIN xz_ram_native_load_begin
#endif
/* The stock player loads path[deck] on a deck: load_hook's work, without the firmware's. */
static void load(int deck) {
    uint32_t player = 0x11000u + (uint32_t)deck * 0x2000u, reader = player + 0x200, impl = player + 0x300, file = player + 0xa00;
    pthread_mutex_lock(&memory_lock);
    put(0x10100u + (uint32_t)deck * 4u, player); put(player + 0xc8, reader); put(player + 0x12c, reader); put(reader + 4, impl);
    put(reader + 0xc, 44100); put(impl + 0x694, file); put(file + 0x14, frames[deck]); put(file + 0x18, 44100);
    strcpy((char *)memory + impl - 0x10000, path[deck]);
    pthread_mutex_unlock(&memory_lock);
    struct xz126_deck_source source;
    XZ_LOAD_BEGIN();
    uint32_t gen = cancel_deck(deck, XZ_AUDIO_LOADING_TRACK), epoch = __atomic_add_fetch(&decks[deck].output_epoch, 1, __ATOMIC_ACQ_REL);
    if (xz126_deck_source_read(read_worker, NULL, 0x10000, (unsigned)deck, &source)) abort();
    queue_source(deck, gen, epoch, &source);
    loaded_at[deck] = now_s();
}
/* ram/runtime.c copy_read(): how the RAM copy of a deck's own file reads the stick. */
static int copy_read(void *fd, uint32_t offset, void *out, uint32_t n) {
    ssize_t got = __wrap_pread(*(int *)fd, out, n, offset);
    struct timespec pause = {0, 1000000}; nanosleep(&pause, NULL);
    return (int)got;
}
static int over; /* atomic */
static int copy_cancelled(void *unused) { (void)unused; return __atomic_load_n(&over, __ATOMIC_ACQUIRE); }
/* The RAM copy of a deck's own file, as ram/runtime.c load() makes it. 0 made. */
static int copy_track(int deck) {
    int fd = open(path[deck], O_RDONLY); struct stat st;
    if (fd < 0 || fstat(fd, &st)) abort();
    unsigned char *data = malloc((size_t)st.st_size);
    struct xz_ram_copy copy = {&fd, copy_read, copy_cancelled, NULL, NULL, NULL};
    xz_ram_copy_lock(0);
    int result = xz_ram_copy_all(data, (uint32_t)st.st_size, &copy);
    drop(fd, 0, 0, POSIX_FADV_DONTNEED);
    xz_ram_copy_unlock();
    close(fd); free(data);
    return result;
}
/* The two tracks of a stick made by stem_load_fixture.py. */
static void open_stick(const char *root) {
    put(0x1000c, 0x10100); put(0x10010, 0x10108); put(0x10100, 0x11000); put(0x10104, 0x13000);
    for (int d = 0; d < 2; d++) {
        snprintf(path[d], sizeof path[d], "%s/Contents/artist/track%d.flac", root, d + 1);
        struct xz_stem_media *m = xz_stem_media_open(path[d], 0);
        if (!m) { perror(path[d]); exit(1); }
        frames[d] = (uint32_t)xz_stem_media_frames(m); xz_stem_media_close(m);
    }
    memset(cache, 0, sizeof cache); memset(read_bytes, 0, sizeof read_bytes); looked_bytes = 0;
    began = now_s();
}
#endif
