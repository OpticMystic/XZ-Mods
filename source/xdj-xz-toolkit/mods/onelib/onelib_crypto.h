/* SPDX-License-Identifier: MIT */
#ifndef XZ_ONELIB_CRYPTO_H
#define XZ_ONELIB_CRYPTO_H
/* The three primitives a SQLCipher 4 page needs, written from their standards for the Device Library Plus reader:
   SHA-512 (FIPS 180-4), HMAC (RFC 2104) with PBKDF2 (RFC 8018) over it, and AES-256 decryption in CBC mode
   (FIPS 197, SP 800-38A). Decryption only: nothing here ever encrypts or writes. Portable C99. */
#include <stddef.h>
#include <stdint.h>

struct xz_sha512 { uint64_t h[8]; uint64_t bytes; uint8_t block[128]; size_t used; };
void xz_sha512_init(struct xz_sha512 *);
void xz_sha512_update(struct xz_sha512 *, const void *data, size_t n);
void xz_sha512_final(struct xz_sha512 *, uint8_t out[64]);

/* HMAC-SHA512 with the key's inner and outer states computed once (a page tag, or 256,000 PBKDF2 rounds). */
struct xz_hmac512 { struct xz_sha512 inner, outer; };
void xz_hmac512_key(struct xz_hmac512 *, const uint8_t *key, size_t n);
/* A copy of the keyed state: update it, then finish it. */
void xz_hmac512_finish(const struct xz_hmac512 *keyed, struct xz_sha512 *inner_with_message, uint8_t out[64]);
void xz_hmac512(const struct xz_hmac512 *keyed, const void *data, size_t n, uint8_t out[64]);

/* PBKDF2-HMAC-SHA512, out_n <= 64 (one block: SQLCipher's 32-byte keys). cancel: stop when it turns nonzero (-1). */
int xz_pbkdf2_sha512(const uint8_t *password, size_t password_n, const uint8_t *salt, size_t salt_n,
                     uint32_t rounds, uint8_t *out, size_t out_n, const int *cancel);

struct xz_aes256 { uint32_t rk[60]; }; /* decryption round keys */
void xz_aes256_decrypt_key(struct xz_aes256 *, const uint8_t key[32]);
/* n a multiple of 16; in and out may be the same buffer. */
void xz_aes256_cbc_decrypt(const struct xz_aes256 *, const uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n);
#endif
