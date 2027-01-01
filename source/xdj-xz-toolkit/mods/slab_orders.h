/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_SLAB_ORDERS_H
#define XZ_SLAB_ORDERS_H
/* The kernel's caches of small objects take single pages where one fits. See slab_orders.c. Call about once a second
 * from one normal-priority thread; the first call starts a thread of its own. */
void xz_slab_orders_service(void);
/* One look at every cache: how many were changed. Host tests call it on a copy of /sys. */
int xz_slab_orders_look(void);
#endif
