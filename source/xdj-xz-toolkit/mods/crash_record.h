/* SPDX-License-Identifier: MIT */
#ifndef XZ_CRASH_RECORD_H
#define XZ_CRASH_RECORD_H
/* Record how the player dies (crash_record.c): fatal signals with fault address, registers and the faulting
 * thread's name, and exit(), appended to /dev/shm/xz-crash.log; then the stock handler or default runs as before. */
void xz_crash_record_start(void);   /* runtime constructor */
void xz_crash_record_service(void); /* normal-priority worker, about once a second: re-arm after stock installs its own */
#endif
