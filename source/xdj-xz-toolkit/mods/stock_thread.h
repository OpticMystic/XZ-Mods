/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_STOCK_THREAD_H
#define XZ_STOCK_THREAD_H
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
/* A thread the player cannot create with its 8 MiB stack is created with a smaller one. See stock_thread.c. Call from the
 * runtime's constructor, before the player's own code has run. 0, or -1 when nothing was changed. */
int xz_stock_thread_start(void) __attribute__((weak)); /* some host tests link runtime.c alone */
/* The thread that reads DECK 1/2's file no longer runs before DECK 3/4 on their core. Same call place and results. */
int xz_stock_reader_start(void) __attribute__((weak));
/* Counts so far: threads that got a smaller stack, and threads that could not be created at all. */
void xz_stock_thread_read(uint32_t *smaller, uint32_t *refused);

/* ---- Host-testable parts ---- */
typedef int (*xz126_thread_read_fn)(void *context, uint32_t address, void *out, size_t n);
int xz126_stock_thread_check(xz126_thread_read_fn read, void *context); /* 0 firmware 1.26 */
int xz126_stock_reader_check(xz126_thread_read_fn read, void *context); /* 0 firmware 1.26 */
int xz126_stock_thread_rank(int asked); /* the priority a thread of the player gets for the one asked */
typedef int (*xz_thread_make_fn)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
size_t xz126_stock_thread_least(uint32_t entry); /* the smallest stack a thread with this entry may get */
struct xz_stock_thread_result { int first_error; size_t stack; int last_error; };
/* pthread_create as the player calls it, through make. When the first attempt is refused for lack of memory or address
 * space, tries again with smaller stacks, the largest first, none below least. Returns what the caller gets: 0, or the
 * first error. */
int xz_stock_thread_create(xz_thread_make_fn make, pthread_t *thread, const pthread_attr_t *asked, void *(*entry)(void *),
                           void *argument, size_t least, struct xz_stock_thread_result *result);
#endif
