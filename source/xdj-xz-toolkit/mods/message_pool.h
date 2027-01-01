/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_MESSAGE_POOL_H
#define XZ_MESSAGE_POOL_H
#include <stddef.h>
#include <stdint.h>
/* Memory for all that stock's audio thread takes and gives back, without the heap's lock. See message_pool.c.
 *
 * Call about once a second from one normal-priority thread (network/service.c does), never from a real-time one: the
 * first call that finds firmware 1.26 with its imports bound puts the pool in place, later ones look after it. */
void xz_message_pool_service(void);
/* The calling thread is stock's audio thread: from its hook, for every block. */
void xz_message_pool_thread(void);

/* ---- Host-testable parts ---- */
#define XZ_MESSAGE_SLOT 48u    /* the largest message is 40 bytes, a list node 12 */
#define XZ_MESSAGE_SLOTS 4096u /* three for each 192 recorded frames: six seconds of a recorder that cannot write */
#define XZ_MESSAGE_LARGEST 2048u /* the largest piece that is taken from here */
#define XZ_MESSAGE_IMPORTS 8
/* The player's own functions for memory. */
struct xz_message_heap {
    void *(*make)(size_t), *(*make_array)(size_t), *(*malloc)(size_t), *(*calloc)(size_t, size_t), *(*realloc)(void *, size_t);
    void (*free)(void *);
    size_t (*usable)(void *); /* the bytes a piece has */
};
/* Readies the pool; original: the functions for everything that is not its business. */
void xz_message_pool_begin(const struct xz_message_heap *original);
/* What the player's imports become. Any thread; on the audio thread no lock and no system call while a slot fits.
 * from: the return address of the call of operator new. */
void *xz_message_pool_new(size_t size, uint32_t from);
void *xz_message_pool_new_array(size_t size);
void *xz_message_pool_malloc(size_t size);
void *xz_message_pool_calloc(size_t count, size_t size);
void *xz_message_pool_realloc(void *, size_t size);
void xz_message_pool_free(void *);
unsigned xz_message_pool_late(void);   /* gives the heap what the audio thread gave back: the number of pieces */
unsigned xz_message_pool_misses(void); /* times no slot was free or large enough, and the heap served */
typedef int (*xz126_message_read_fn)(void *context, uint32_t address, void *out, size_t n);
/* 1 when this is firmware 1.26 and both imports are bound; original: as struct xz_message_heap,
 * then operator delete and delete[]. 0 not yet, -1 another firmware. */
int xz126_message_pool_check(xz126_message_read_fn read, void *context, uint32_t original[XZ_MESSAGE_IMPORTS]);
#endif
