/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_DRIVE_WATCH_H
#define XZ_DRIVE_WATCH_H
/* When a drive turns read-only, goes or comes, the player's log says so with the time, and has the kernel's lines.
 * See drive_watch.c. Call about once a second from one normal-priority thread; the first call starts a thread of its
 * own. */
void xz_drive_watch_service(void);
/* One look at the mounts: how many drives changed (came, went, turned read-only or writable again). Bits of
 * kernel_lines.h in *why say what the kernel's lines are wanted for. seconds: the time since the system's start. */
int xz_drive_watch_look(unsigned long seconds, unsigned *why);
#endif
