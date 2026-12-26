/* SPDX-License-Identifier: MIT */
#ifndef XZ_HOT_HOOK_H
#define XZ_HOT_HOOK_H
#include <stddef.h>
#include <stdint.h>
/* Hooks for a player that is already running (docs/live-attach.md).
 *
 * At a cold start xz_hook_arm writes eight bytes over a prologue before main() has started a second thread. In a
 * running player that is not safe: a thread between the two words, or a core that sees one new word and one old
 * one, jumps into nothing. The hot form changes ONE aligned word, the first instruction, into a branch:
 *
 *     hooked function          one page inside the +/-32 MiB branch range
 *     addr:    b slot          slot:    ldr pc,[pc,#-4] ; .word replacement     (the way in)
 *     addr+4:  untouched       slot+8:  <first instruction> ; b addr+4          (the way to the stock code)
 *
 * The old word and the new word are both a correct first instruction, so it does not matter which one a thread
 * meets. Registering (xz_hot_code, xz_hot_word) builds the slot and publishes *original; the player's own code is
 * unchanged until xz_hot_arm writes the words of one group.
 *
 * xz_hot_arm starts to write only when no other thread of the player runs: one SCHED_FIFO 99 thread per core meets the
 * others, and one of them writes (through /proc/self/mem, which also does the cache maintenance on all cores)
 * while the rest hold their cores. Every other thread continues through a return from the kernel, which is the
 * context synchronisation the architecture asks for after its code was changed.
 *
 * No core waits longer than its limit, whatever the writer does, and the audio core least of all. So a group may take
 * more than one meeting, and in between the player runs with the first words of the group and not the last ones. That
 * has to be right at every word: attach_plan.c says why it is. */

#define XZ_HOT_HOOKS 96
#define XZ_HOT_GROUPS 16

enum xz_hot_state { XZ_HOT_FREE, XZ_HOT_PENDING, XZ_HOT_ARMED, XZ_HOT_BLOCKED };

struct xz_hot_result {
    unsigned written;      /* words changed */
    unsigned attempts;     /* meetings of the cores that were needed */
    uint32_t pause_us;     /* longest meeting, given up ones included; core 0 was held unless slept or map_waits */
    uint32_t audio_us;     /* the same for the core the player's audio thread is tied to */
    unsigned map_waits;    /* meetings given up because a stopped thread held the lock of the memory map */
    int slept;             /* 1: the writer slept between the words all the same */
    int exclusive;         /* 1: every word was written, if need be again, with all cores held */
};

/* The plan's answer for an address (attach_plan.h): group * 256 + place in the group, or -1 when the hook has no hot
 * plan. The words of a group are written in the order of their places, which matters when a core was not held to the
 * end. */
typedef int (*xz_hot_group_of)(uint32_t address);

/* Reserves the slot page. 0 ready, -1 no page in branch range or the player's memory cannot be written. */
int xz_hot_prepare(xz_hot_group_of plan);
int xz_hot_code(uint32_t address, const unsigned char guard[8], void *replacement, void **original);
int xz_hot_word(uint32_t address, uint32_t expected, uint32_t value);
/* 0 armed (or nothing pending in the group), 1 not now (the cores did not meet: try again), -1 refused: a word was
 * not what was registered, the group was put back and is blocked. */
int xz_hot_arm(unsigned group, struct xz_hot_result *out);
unsigned xz_hot_count(unsigned group, enum xz_hot_state state);
unsigned long xz_hot_audio_periods(void); /* grows while the player's audio thread runs; 0: it was not found */

/* Pure parts, for the host tests. */
int xz_hot_branch(uint32_t from, uint32_t to, uint32_t *word);  /* ARM "b to" placed at from; -1 out of range */
int xz_hot_movable(uint32_t word);                              /* 1: runs the same from another address */
#endif
