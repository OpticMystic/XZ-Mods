/* SPDX-License-Identifier: MIT */
/* MD5 written from the description in RFC 1321. */
#define _GNU_SOURCE
#include "xz_md5.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#ifndef XZ_MD5_READ
#define XZ_MD5_READ read /* the host test substitutes short, interrupted and failing reads */
#endif

/* T[i] = floor(2^32 * |sin(i + 1)|), RFC 1321 section 3.4. */
static const uint32_t sines[64] = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au,
    0xa8304613u, 0xfd469501u, 0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu,
    0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u, 0xf61e2562u, 0xc040b340u,
    0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
    0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u,
    0x676f02d9u, 0x8d2a4c8au, 0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu,
    0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u, 0x289b7ec6u, 0xeaa127fau,
    0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
    0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u,
    0xffeff47du, 0x85845dd1u, 0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u,
    0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u
};

static void transform(uint32_t state[4], const unsigned char block[64])
{
    static const unsigned char shifts[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    uint32_t words[16], a = state[0], b = state[1], c = state[2], d = state[3];
    for (unsigned i = 0; i < 16; i++)
        words[i] = (uint32_t)block[4 * i] | (uint32_t)block[4 * i + 1] << 8 |
                   (uint32_t)block[4 * i + 2] << 16 | (uint32_t)block[4 * i + 3] << 24;
    for (unsigned i = 0; i < 64; i++) {
        uint32_t mix;
        unsigned word, shift = shifts[i / 16][i % 4];
        if (i < 16) { mix = (b & c) | (~b & d); word = i; }
        else if (i < 32) { mix = (b & d) | (c & ~d); word = (5 * i + 1) % 16; }
        else if (i < 48) { mix = b ^ c ^ d; word = (3 * i + 5) % 16; }
        else { mix = c ^ (b | ~d); word = (7 * i) % 16; }
        mix += a + words[word] + sines[i];
        a = d; d = c; c = b;
        b += mix << shift | mix >> (32 - shift);
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
}

void xz_md5_init(struct xz_md5 *md5)
{
    md5->state[0] = 0x67452301u; md5->state[1] = 0xefcdab89u;
    md5->state[2] = 0x98badcfeu; md5->state[3] = 0x10325476u;
    md5->length = 0;
}

void xz_md5_update(struct xz_md5 *md5, const void *data, size_t size)
{
    const unsigned char *in = data;
    size_t held = (size_t)(md5->length % 64);
    md5->length += size;
    while (size) {
        size_t take = 64 - held < size ? 64 - held : size;
        memcpy(md5->block + held, in, take);
        held += take; in += take; size -= take;
        if (held == 64) { transform(md5->state, md5->block); held = 0; }
    }
}

void xz_md5_final(struct xz_md5 *md5, unsigned char digest[16])
{
    static const unsigned char padding[64] = {0x80};
    unsigned char bits[8];
    uint64_t count = md5->length * 8;
    size_t held = (size_t)(md5->length % 64);
    for (unsigned i = 0; i < 8; i++) bits[i] = (unsigned char)(count >> (8 * i));
    /* 0x80 and zeros up to 56 bytes into a block, then the length in bits, low byte first. */
    xz_md5_update(md5, padding, held < 56 ? 56 - held : 120 - held);
    xz_md5_update(md5, bits, sizeof(bits));
    for (unsigned i = 0; i < 16; i++) digest[i] = (unsigned char)(md5->state[i / 4] >> (8 * (i % 4)));
}

int xz_md5_file(const char *path, char hex[33])
{
    static const char digits[] = "0123456789abcdef";
    unsigned char chunk[4096], digest[16];
    struct xz_md5 md5;
    ssize_t got;
    int fd;
    hex[0] = 0;
    do fd = open(path, O_RDONLY | O_CLOEXEC); while (fd < 0 && errno == EINTR);
    if (fd < 0) return 0;
    xz_md5_init(&md5);
    for (;;) {
        got = XZ_MD5_READ(fd, chunk, sizeof(chunk));
        if (got > 0) xz_md5_update(&md5, chunk, (size_t)got);
        else if (got == 0 || errno != EINTR) break;
    }
    close(fd);
    if (got != 0) return 0;
    xz_md5_final(&md5, digest);
    for (unsigned i = 0; i < 16; i++) {
        hex[2 * i] = digits[digest[i] >> 4];
        hex[2 * i + 1] = digits[digest[i] & 15];
    }
    hex[32] = 0;
    return 1;
}
