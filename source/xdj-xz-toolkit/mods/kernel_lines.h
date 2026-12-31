/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_KERNEL_LINES_H
#define XZ_KERNEL_LINES_H
#include <stddef.h>
/* What the kernel says about sticks, USB and I/O errors, in the player's log. See kernel_lines.c. */

/* Who asks for the kernel's last lines: bits, so that asks made together are written together. */
enum {
    XZ_KERNEL_LINES_REC = 1u,       /* the player refused MASTER REC */
    XZ_KERNEL_LINES_LOOPBACK = 2u,  /* the DECK 3/4 route ended */
    XZ_KERNEL_LINES_DRIVE = 4u,     /* a drive went or came */
    XZ_KERNEL_LINES_READ_ONLY = 8u, /* a drive turned read-only */
};
/* From any thread, the real-time ones included: one atomic OR and nothing else. The lines are written by the thread
 * of drive_watch.c within half a second. */
void xz_kernel_lines_ask(unsigned why);
/* What has been asked for since the last call, and none of it after. */
unsigned xz_kernel_lines_asked(void);
/* One look at the kernel's buffer from a thread of normal priority: the lines about usb, sd, FAT-fs and I/O errors that
 * are new since the last look go into the log. With why != 0 the last few such lines are written whether new or not,
 * under a line that says who asked. seconds: the time since the system's start, for the lines. Returns the lines
 * written. */
int xz_kernel_lines_look(unsigned why, unsigned long seconds);

/* The parts, for host tests. */
/* 1 for a line (n bytes, no newline, its "<level>" already taken off) about USB, a hub, a SCSI disk, FAT or an I/O error. */
int xz_kernel_line_wanted(const char *line, size_t n);
/* Where in now[0..n) what is new begins, given the end of the look before (tail, tail_n bytes; none at the first look):
 * after the last place tail is found. Not found: 0, and *round is set, for the buffer has gone round since. */
size_t xz_kernel_lines_new(const char *now, size_t n, const char *tail, size_t tail_n, int *round);
#endif
