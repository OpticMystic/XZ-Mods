/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_STICK_QUEUE_H
#define XZ_STICK_QUEUE_H
/* Each stick is read in larger pieces and the most urgent reader first. See stick_queue.c. Call about once a second from
 * one normal-priority thread; the first call starts a thread of its own. */
void xz_stick_queue_service(void);
/* One look at every stick: how many were changed. Host tests call it on a copy of /sys. */
int xz_stick_queue_look(void);
#endif
