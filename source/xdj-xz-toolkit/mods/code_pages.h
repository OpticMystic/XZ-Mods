/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_CODE_PAGES_H
#define XZ_CODE_PAGES_H
#include <stddef.h>
#include <stdint.h>
/* Maps the program code that stock's audio thread runs before it runs it, so that the first call of a function never
 * takes a page fault there. See code_pages.c. Call about once a second from one normal-priority thread; it works once. */
void xz_code_pages_service(void);
/* Host-testable part: reads one byte of every page of [from, from + bytes). Returns the page faults this took. */
long xz_code_pages_ready(const void *from, size_t bytes);
#endif
