/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_PAGE_BATCHES_H
#define XZ_PAGE_BATCHES_H
/* The kernel hands free pages to a core a few at a time, not 31. See page_batches.c. Once a power-on, from a thread of
 * normal priority that may wait: 1 when it was changed, 0 when there was nothing to do, -1 when it could not be done. */
int xz_page_batches_set(void);
#endif
