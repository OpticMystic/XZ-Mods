/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_STICK_CORES_H
#define XZ_STICK_CORES_H
#include <stdint.h>
/* Lets the file-system helper of every exFAT stick run on cores 0 and 2. See stick_cores.c.
 *
 * Call about once a second from one normal-priority thread (network/service.c does). Never from a real-time
 * thread: it reads /proc. Creates no thread and takes no lock; the helpers are the only processes it touches. */
void xz_stick_cores_service(void);
#endif
