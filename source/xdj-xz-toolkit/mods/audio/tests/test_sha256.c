/* SPDX-License-Identifier: MIT */
/* SHA-256 of standard input, given to it in pieces of the sizes on the command line, over and over (verify_sha256.py);
   "speed N": N blocks of 8 KiB instead, nothing printed. */
#include "../vendor/sha256/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    SHA256_CTX c; unsigned char sum[32]; sha256_init(&c);
    if (argc == 3 && !strcmp(argv[1], "speed")) {
        static unsigned char block[8192]; for (size_t i = 0; i < sizeof block; i++) block[i] = (unsigned char)(i * 7);
        for (int n = atoi(argv[2]); n > 0; n--) sha256_update(&c, block, sizeof block);
        sha256_final(&c, sum); return sum[0] == 1 && sum[1] == 2 && sum[2] == 3;
    }
    size_t size = 0, room = 1u << 20, n; unsigned char *data = malloc(room);
    while (data && (n = fread(data + size, 1, room - size, stdin))) { size += n; if (size == room) data = realloc(data, room *= 2); }
    if (!data) return 1;
    for (size_t at = 0, k = 1; at < size; k++) {
        size_t piece = argc > 1 ? strtoul(argv[1 + (k - 1) % (size_t)(argc - 1)], NULL, 10) : size;
        if (piece > size - at) piece = size - at;
        unsigned char *exact = malloc(piece ? piece : 1); memcpy(exact, data + at, piece); /* a read past the piece is seen */
        sha256_update(&c, exact, piece); free(exact); at += piece;
    }
    sha256_final(&c, sum);
    for (int i = 0; i < 32; i++) printf("%02x", sum[i]);
    putchar('\n'); free(data); return 0;
}
