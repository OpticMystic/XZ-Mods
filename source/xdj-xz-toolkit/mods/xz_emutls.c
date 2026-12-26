/* SPDX-License-Identifier: MIT */
/* Thread-local variables without the C library's part in them (build.py: -femulated-tls).
 *
 * A library with a PT_TLS segment that is opened in a running player changes something for every thread: glibc 2.13
 * then allocates that library's whole block (0.8 MiB here) at a thread's first touch, under the loader lock and with
 * malloc, also on a real-time thread. With emulated thread-locals the library has no PT_TLS segment, and the
 * compiler calls the function below for each address. It takes storage from a fixed arena, per thread and per
 * variable, with atomic operations only: no lock, no system call, no malloc while the arena lasts. The block of a
 * thread hangs on a pthread key: glibc 2.13 keeps the first 32 keys in the thread's own descriptor, and allocates
 * memory at a thread's first use of a later one. attach_runtime.c refuses to attach with such a key.
 *
 * The runtime and the display receiver each have their own copy (hidden). */
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define VARIABLES 96            /* build.py checks the count */
#define THREADS 192
#ifndef XZ_EMUTLS_ARENA
#define XZ_EMUTLS_ARENA (4u << 20)
#endif

/* The layout the compiler emits for each variable (GCC and LLVM). */
struct variable { size_t size, align; uintptr_t index; const void *initial; };

struct thread_block {
    uint32_t used;                       /* 1 while a thread owns the block */
    unsigned char ready[VARIABLES];      /* the owner's copy is initialised */
    void *storage[VARIABLES];            /* kept when the thread ends, for the next owner */
};
static struct thread_block blocks[THREADS];
static unsigned char arena[XZ_EMUTLS_ARENA] __attribute__((aligned(64)));
static uint32_t arena_used;
static struct variable *owners[VARIABLES]; /* place n belongs to this variable, for good */
static pthread_key_t key;
static int key_made;

static void thread_ended(void *block)
{
    struct thread_block *b = block;
    memset(b->ready, 0, sizeof b->ready);
    if (b >= blocks && b < blocks + THREADS) __atomic_store_n(&b->used, 0, __ATOMIC_RELEASE);
    /* A block from calloc (more than THREADS at once) is not returned: it is small and does not happen in use. */
}

/* Before every other constructor of the library, so before any thread can touch a variable. */
__attribute__((constructor(101))) static void make_key(void)
{
    if (!key_made && !pthread_key_create(&key, thread_ended)) key_made = 1;
}

static struct thread_block *take_block(void)
{
    struct thread_block *b = NULL;
    for (unsigned i = 0; i < THREADS && !b; i++) {
        uint32_t unused = 0;
        if (__atomic_compare_exchange_n(&blocks[i].used, &unused, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) b = &blocks[i];
    }
    if (!b) b = calloc(1, sizeof *b);
    if (!b || !key_made || pthread_setspecific(key, b)) abort();
    return b;
}

static void *take_storage(size_t size, size_t align)
{
    size_t need = size + (align > 64 ? align : 0);
    need = (need + 63) & ~(size_t)63;
    uint32_t at = __atomic_load_n(&arena_used, __ATOMIC_RELAXED);
    unsigned char *p = NULL;
    while (need <= XZ_EMUTLS_ARENA - at)
        if (__atomic_compare_exchange_n(&arena_used, &at, at + (uint32_t)need, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            p = arena + at;
            break;
        }
    if (!p && !(p = malloc(size + align))) abort();
    return (void *)(((uintptr_t)p + align - 1) & ~(uintptr_t)(align - 1));
}

/* The variable's place, counted from 1. Everybody looks from the start and takes the first free place, so threads that
 * meet here with the same variable end at the same one. */
static uintptr_t index_of(struct variable *v)
{
    for (uintptr_t i = 0; i < VARIABLES; i++) {
        struct variable *owner = NULL;
        if (__atomic_compare_exchange_n(&owners[i], &owner, v, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED) || owner == v) {
            __atomic_store_n(&v->index, i + 1, __ATOMIC_RELAXED);
            return i + 1;
        }
    }
    abort(); /* build.py refuses a library with more variables */
}

__attribute__((visibility("hidden"))) unsigned xz_emutls_key(void) { return key_made ? (unsigned)key : ~0u; }

__attribute__((visibility("hidden"))) void *__emutls_get_address(struct variable *v)
{
    /* Only a number, and nothing else is published with it: no barrier, this runs for every access. */
    uintptr_t index = __atomic_load_n(&v->index, __ATOMIC_RELAXED);
    struct thread_block *b = key_made ? pthread_getspecific(key) : NULL;
    if (!index) index = index_of(v);
    index--;
    if (!b) b = take_block();
    if (!b->ready[index]) {
        if (!b->storage[index]) b->storage[index] = take_storage(v->size, v->align ? v->align : 1);
        if (v->initial) memcpy(b->storage[index], v->initial, v->size);
        else memset(b->storage[index], 0, v->size);
        b->ready[index] = 1;
    }
    return b->storage[index];
}
