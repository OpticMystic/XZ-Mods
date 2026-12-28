/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_STOCK_MUTEX_H
#define XZ_STOCK_MUTEX_H
#include <pthread.h>
#include <stdint.h>
/* Makes the mutexes that stock's audio thread shares with other threads lend priority. See stock_mutex.c. Call from the
 * runtime's constructor, before the player's own code has run. 0, or -1 when nothing was changed. */
int xz_stock_mutex_start(void) __attribute__((weak)); /* some host tests link runtime.c alone */

/* ---- Host-testable parts ---- */
typedef int (*xz126_mutex_read_fn)(void *context, uint32_t address, void *out, size_t n);
int xz126_stock_mutex_check(xz126_mutex_read_fn read, void *context); /* 0 firmware 1.26 */
/* pthread_mutex_init as called from the instruction before from. */
int xz_stock_mutex_init(pthread_mutex_t *, const pthread_mutexattr_t *, uint32_t from);
#endif
