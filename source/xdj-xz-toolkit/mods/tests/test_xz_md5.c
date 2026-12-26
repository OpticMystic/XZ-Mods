/* SPDX-License-Identifier: MIT */
/* xz_md5.c: RFC 1321 vectors, block boundaries, every split of an update, and file reads that are short,
 * interrupted or failing. With an argument, prints the digest of that file (tests/verify_xz_md5.py). */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static ssize_t test_read(int fd, void *out, size_t size);
#define XZ_MD5_READ test_read
#include "../xz_md5.c"

static size_t read_limit;          /* 0: whole requests */
static unsigned interrupt_every;   /* 0: never */
static unsigned fail_at;           /* 1-based call that fails; 0: never */
static unsigned reads;

static ssize_t test_read(int fd, void *out, size_t size)
{
    reads++;
    if (fail_at && reads == fail_at) { errno = EIO; return -1; }
    if (interrupt_every && reads % interrupt_every == 0) { errno = EINTR; return -1; }
    if (read_limit && size > read_limit) size = read_limit;
    return read(fd, out, size);
}

static void digest_of(const unsigned char *data, size_t size, size_t first, char hex[33])
{
    struct xz_md5 md5;
    unsigned char digest[16];
    xz_md5_init(&md5);
    xz_md5_update(&md5, data, first);
    xz_md5_update(&md5, data + first, size - first);
    xz_md5_final(&md5, digest);
    for (unsigned i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", digest[i]);
}

/* RFC 1321 appendix A.5. */
static const char *const vectors[][2] = {
    {"", "d41d8cd98f00b204e9800998ecf8427e"},
    {"a", "0cc175b9c0f1b6a831c399e269772661"},
    {"abc", "900150983cd24fb0d6963f7d28e17f72"},
    {"message digest", "f96b697d7cb7938d525a2f31aaf161d0"},
    {"abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b"},
    {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789", "d174ab98d277d9f5a5611c2c9f419d9f"},
    {"12345678901234567890123456789012345678901234567890123456789012345678901234567890",
     "57edf4a22be3c955ac49da2e2107b67a"},
};

/* Bytes (31 * i + 7) % 256; digests from Python's hashlib. */
static const struct { size_t size; const char *hex; } lengths[] = {
    {0u, "d41d8cd98f00b204e9800998ecf8427e"},
    {1u, "89e74e640b8c46257a29de0616794d5d"},
    {55u, "c9e512626618c9980ef21a96597af94c"},
    {56u, "ecde7caa08e9f5657c863df107cac60a"},
    {57u, "b17b1a018dd6a4d1edda8aca15f17846"},
    {63u, "2f0301069e1c40af7f6c8f843b1b13f2"},
    {64u, "b6bf87c24b1bc334e2541387a92b981b"},
    {65u, "f168246f08b6134d66bd2a10343fa9f1"},
    {119u, "d5dc3d8264de3aa24dee105910ee27fe"},
    {120u, "bcc139b3848923904860d1eefd6e5923"},
    {121u, "10aac7fe9e1def45870b0aa1c3a2faf0"},
    {127u, "27670172396247fa5f68637f13f8933d"},
    {128u, "3e85b70ffc8df5c735ecf2a8f14f1bee"},
    {129u, "e45ecac9930fe93de302f98ba673ba36"},
    {4095u, "374a73c9e9e475a75a620dd3b0819034"},
    {4096u, "88c3b31b216d705c77b752990f1b55f5"},
    {4097u, "90af61113bbfa322fccc11b4c75f4808"},
    {8192u, "4448bc4b5b98051a0a8f767b1d69ebcb"},
    {100000u, "7354f16d06a013232daa23cfa7a092df"},
};
static unsigned char pattern[100000];

int main(int argc, char **argv)
{
    char hex[33];
    if (argc > 1) {
        if (!xz_md5_file(argv[1], hex)) return 1;
        puts(hex);
        return 0;
    }
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
        size_t size = strlen(vectors[i][0]);
        for (size_t first = 0; first <= size; first++) {
            digest_of((const unsigned char *)vectors[i][0], size, first, hex);
            assert(!strcmp(hex, vectors[i][1]));
        }
    }
    for (size_t i = 0; i < sizeof(pattern); i++) pattern[i] = (unsigned char)(31 * i + 7);
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        for (size_t first = 0; first <= lengths[i].size && first <= 130; first++) {
            digest_of(pattern, lengths[i].size, first, hex);
            assert(!strcmp(hex, lengths[i].hex));
        }
    }

    char path[] = "/tmp/xz-md5-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && write(fd, pattern, sizeof(pattern)) == (ssize_t)sizeof(pattern) && !close(fd));
    const char *want = lengths[sizeof(lengths) / sizeof(lengths[0]) - 1].hex;

    assert(xz_md5_file(path, hex) && !strcmp(hex, want));
    read_limit = 7;
    assert(xz_md5_file(path, hex) && !strcmp(hex, want));
    interrupt_every = 3;
    assert(xz_md5_file(path, hex) && !strcmp(hex, want));
    read_limit = 0; interrupt_every = 2;
    assert(xz_md5_file(path, hex) && !strcmp(hex, want));
    interrupt_every = 0;
    /* A failure on the first read, in the middle, and on the read that would have reported the end. */
    const unsigned whole = (unsigned)((sizeof(pattern) + 4095) / 4096);
    const unsigned failures[] = {1, 2, whole, whole + 1};
    for (size_t i = 0; i < sizeof(failures) / sizeof(failures[0]); i++) {
        reads = 0; fail_at = failures[i];
        strcpy(hex, "unchanged");
        assert(!xz_md5_file(path, hex) && !hex[0]);
    }
    fail_at = 0;
    assert(!unlink(path));
    assert(!xz_md5_file(path, hex) && !hex[0]);
    assert(!xz_md5_file("/", hex) && !hex[0]); /* opens, but read() fails */
    puts("PASS xz_md5: RFC 1321 vectors, block boundaries, split updates, short, interrupted and failed reads");
    return 0;
}
