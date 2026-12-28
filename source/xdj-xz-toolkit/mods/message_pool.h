/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_MESSAGE_POOL_H
#define XZ_MESSAGE_POOL_H
#include <stddef.h>
#include <stdint.h>
/* Memory for the small messages stock's audio thread makes and deletes, without the heap's lock. See message_pool.c.
 *
 * Call about once a second from one normal-priority thread (network/service.c does), never from a real-time one: the
 * first call that finds firmware 1.26 with its imports bound puts the pool in place, later ones look after it. */
void xz_message_pool_service(void);

/* ---- Host-testable parts ---- */
#define XZ_MESSAGE_SLOT 48u    /* the largest message is 40 bytes, a list node 12 */
#define XZ_MESSAGE_SLOTS 4096u /* three for each 192 recorded frames: six seconds of a recorder that cannot write */
typedef void *(*xz_message_new_fn)(size_t);
typedef void (*xz_message_delete_fn)(void *);
/* Readies the pool; original: the functions for everything that is not its business. */
void xz_message_pool_begin(xz_message_new_fn original_new, xz_message_delete_fn original_delete);
/* operator new as called from the instruction before from, and operator delete. Any thread; no lock, no system call. */
void *xz_message_pool_new(size_t size, uint32_t from);
void xz_message_pool_delete(void *);
unsigned xz_message_pool_misses(void); /* messages that found the pool empty and went to the heap */
typedef int (*xz126_message_read_fn)(void *context, uint32_t address, void *out, size_t n);
/* 1 when this is firmware 1.26 and both imports are bound; original[0] new, [1] delete. 0 not yet, -1 another firmware. */
int xz126_message_pool_check(xz126_message_read_fn read, void *context, uint32_t original[2]);
#endif
