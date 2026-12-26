/* SPDX-License-Identifier: MIT */
#ifndef XZ_MD5_H
#define XZ_MD5_H
/* MD5 (RFC 1321) computed inside the player, so that checking which rbp is running starts no child process
 * (xz_spawn.h). It identifies a known build; it is not a defence against a forged file. No allocation. */
#include <stddef.h>
#include <stdint.h>

struct xz_md5 {
    uint32_t state[4];
    uint64_t length; /* bytes taken so far */
    unsigned char block[64];
};

void xz_md5_init(struct xz_md5 *md5);
void xz_md5_update(struct xz_md5 *md5, const void *data, size_t size);
void xz_md5_final(struct xz_md5 *md5, unsigned char digest[16]);
/* Hashes the whole file into 32 lowercase hex digits. 1 on success. 0 when it cannot be opened or any read
 * fails, and hex is then empty: a partial file never yields a digest. */
int xz_md5_file(const char *path, char hex[33]);
#endif
