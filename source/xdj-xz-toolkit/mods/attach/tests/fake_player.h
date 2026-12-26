/* SPDX-License-Identifier: MIT */
#ifndef XZ_FAKE_PLAYER_H
#define XZ_FAKE_PLAYER_H
#include <stdint.h>
/* fake_player.c stands in for rbp: every hooked function at its real address, with the two instructions the real one
 * starts with, called without pause from several threads. A stock function i returns FAKE_STOCK + i; the stand-in
 * for its hook (fake_runtime.c) calls the original and adds FAKE_HOOKED. */
#define FAKE_STOCK 0x5700u
#define FAKE_HOOKED 0x10000u
struct fake_hook { uint32_t address; unsigned char guard[8]; };
#define FAKE_IMPORT_STUB 0xe8d4u
#define FAKE_STATS "/tmp/fake-player.stats"
#define FAKE_PLAY "/tmp/fake-player.play"
#define FAKE_STOP "/tmp/fake-player.stop"
#endif
