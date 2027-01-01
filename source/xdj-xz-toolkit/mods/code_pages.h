/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_CODE_PAGES_H
#define XZ_CODE_PAGES_H
#include <stddef.h>
#include <stdint.h>
/* Maps the program code that stock's audio thread runs before it runs it, so that the first call of a function never
 * takes a page fault there, and keeps it in memory. See code_pages.c. Call about once a second from one normal-priority thread; it works once. */
void xz_code_pages_service(void);
/* ---- Host-testable parts ---- */
/* Keeps the pages of [from, from + bytes) that are in memory where they are, and leaves out holes of more than 64 KiB
 * that nobody has used: no memory is spent on those. Returns the bytes kept; what is not mapped is left out. */
size_t xz_code_pages_pin(const void *from, size_t bytes);
/* Is the memory from there on, one mapping, locked already? pagemap and pageflags: /proc/self/pagemap and /proc/kpageflags, open.
 * Asks for the first page that is in memory. 0 also when that cannot be told. */
int xz_code_pages_locked(int pagemap, int pageflags, const void *from, size_t bytes);
/* Reads one byte of every page of [from, from + bytes). Returns the page faults this took. */
long xz_code_pages_ready(const void *from, size_t bytes);
/* Keeps every page of [from, from + bytes) in memory. 0, or the last error number. */
int xz_code_pages_lock(const void *from, size_t bytes);
/* Is this loaded object one whose code or data stock's audio thread uses? */
int xz_code_pages_library(const char *path);
/* Tells the kernel, through this file, not to move pages about. 0, or -1. */
int xz_code_pages_stay(const char *path);
#endif
