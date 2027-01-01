/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_DRAW_SLOTS_H
#define XZ_DRAW_SLOTS_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifndef _WIN32
#include <pthread.h>
#endif
/* Large buffers a drawing thread keeps between calls, without paying for them in every thread.
 *
 * The runtime is LD_PRELOADed, so its thread-local block is static TLS: glibc 2.13 takes it out of the stack of
 * every thread the player creates and zero-fills all of it, whether or not that thread ever draws. A 300 KB
 * _Thread_local array therefore costs 300 KB of RAM about fifty times over. Two or three threads draw.
 *
 * XZ_DRAW_SLOT_POOL(type, name) keeps XZ_DRAW_SLOTS buffers in .bss (no RAM until touched) and one thread-local
 * pointer per thread:
 *   name()          this thread's buffer, claimed on the first call. NULL when every slot is taken: the caller
 *                   then leaves the player's own pixels alone, as for a frame it may not draw.
 *   name_held()     this thread's buffer if it has one, else NULL. For a thread that may never have drawn.
 *   name_prepare(n) once, from the start-up thread before the hooks are armed: makes the first n slots resident
 *                   and lets a thread that exits hand its slot back.
 * The drawing threads run at real-time priority, so a claim is one compare-and-swap per slot: no lock, no
 * allocation, no system call. A slot is all zero when claimed, like fresh thread-local storage. */
#define XZ_DRAW_SLOTS 4u
/* glibc keeps the first 32 keys' values inside the thread itself; pthread_setspecific allocates for later ones, which
 * a real-time thread must not do. With a later key, slots are simply not handed back (the drawing threads live as
 * long as the player). */
#define XZ_DRAW_SLOT_KEYS 32u
#define XZ_DRAW_SLOT_PAGE 4096u

/* Writes every page without changing it; atomic, so it is harmless even if a slot is already in use. */
static inline void xz_draw_slot_touch(void *start, size_t bytes) {
    for (size_t at = 0; at < bytes; at += XZ_DRAW_SLOT_PAGE) __atomic_fetch_add((uint8_t *)start + at, 0, __ATOMIC_RELAXED);
    if (bytes) __atomic_fetch_add((uint8_t *)start + bytes - 1, 0, __ATOMIC_RELAXED);
}

#ifndef _WIN32
#define XZ_DRAW_SLOT_EXIT(type, name) \
static pthread_key_t name##_key; \
static uint32_t name##_key_ready; \
/* The owner's exit: only it uses the slot, so it clears it for the next owner here, not on a drawing thread. */ \
static void name##_release(void *slot) { \
    size_t index = (size_t)((type *)slot - name##_slots); \
    name##_mine = NULL; \
    memset(slot, 0, sizeof(type)); \
    __atomic_store_n(&name##_taken[index], 0u, __ATOMIC_RELEASE); \
} \
static void name##_on_exit(void) { \
    if (__atomic_load_n(&name##_key_ready, __ATOMIC_ACQUIRE)) (void)pthread_setspecific(name##_key, name##_mine); \
} \
static void name##_exit_prepare(void) { \
    if (__atomic_load_n(&name##_key_ready, __ATOMIC_ACQUIRE) || pthread_key_create(&name##_key, name##_release)) return; \
    if ((uintptr_t)name##_key >= XZ_DRAW_SLOT_KEYS) { (void)pthread_key_delete(name##_key); return; } \
    __atomic_store_n(&name##_key_ready, 1u, __ATOMIC_RELEASE); \
}
#else
#define XZ_DRAW_SLOT_EXIT(type, name) \
static void name##_on_exit(void) {} \
static void name##_exit_prepare(void) {}
#endif

#define XZ_DRAW_SLOT_POOL(type, name) \
static type name##_slots[XZ_DRAW_SLOTS]; \
static uint32_t name##_taken[XZ_DRAW_SLOTS]; \
static _Thread_local type *name##_mine; \
XZ_DRAW_SLOT_EXIT(type, name) \
static __attribute__((noinline)) type *name##_claim(void) { \
    for (size_t i = 0; i < XZ_DRAW_SLOTS; i++) { \
        uint32_t unowned = 0; \
        if (!__atomic_compare_exchange_n(&name##_taken[i], &unowned, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) continue; \
        name##_mine = &name##_slots[i]; \
        name##_on_exit(); \
        return name##_mine; \
    } \
    return NULL; \
} \
static inline __attribute__((unused)) type *name(void) { return name##_mine ? name##_mine : name##_claim(); } \
static inline __attribute__((unused)) type *name##_held(void) { return name##_mine; } \
static __attribute__((unused)) void name##_prepare(size_t resident) { \
    name##_exit_prepare(); \
    if (resident > XZ_DRAW_SLOTS) resident = XZ_DRAW_SLOTS; \
    xz_draw_slot_touch(name##_slots, resident * sizeof(type)); \
}
#endif
