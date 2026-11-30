/* SPDX-License-Identifier: MIT */
#ifndef XZ_NETWORK_FNS_GUARD_H
#define XZ_NETWORK_FNS_GUARD_H
#include <stdint.h>
/* One request at a time in the stock Link file service (fns_guard.c). Install from the runtime constructor,
 * before the service threads exist. */
struct xz_fns_guard_stats { uint64_t requests, contended; int installed;
                            int keep_mounts; uint64_t mounts_kept, mounts_released; };
/* Installs the request guard and, with it, the UMNT/UMNTALL hooks that keep a client's mount (fns_guard.c). */
int xz_fns_guard_install(void);
/* 1 = answer a UMNT and keep the export's entries (pool words: size and bytes free; under 1 MiB free: stock). */
int xz_fns_keep_mount(uint32_t pool_size, uint32_t pool_free);
void xz_fns_guard_read(struct xz_fns_guard_stats *);
const unsigned char *xz_fns_guard_prologue(void); /* the 8 bytes xz_hook_arm checks at 0x3286c0 */
#endif
