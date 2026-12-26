/* SPDX-License-Identifier: MIT */
/* Host test of the parts that need no player: the branch word, which instructions may move, the settings file and
 * the rule for each group. */
#undef NDEBUG
#include "attach_plan.h"
#include "attach_runtime.h"
#include "hot_hook.h"
#include "plan_words.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t target_of(uint32_t from, uint32_t word)
{
    return from + 8 + (uint32_t)((int32_t)(word << 8) >> 6);
}

int main(void)
{
    uint32_t word;
    for (unsigned i = 0; i < xz_attach_row_count; i++) {
        uint32_t from = xz_attach_rows[i].address;
        for (uint32_t slot = 0x4ad000; slot < 0x4ae000; slot += 16) {
            assert(!xz_hot_branch(from, slot, &word) && word >> 24 == 0xea && target_of(from, word) == slot);
            assert(!xz_hot_branch(slot + 12, from + 4, &word) && target_of(slot + 12, word) == from + 4);
        }
        assert(xz_attach_place_of(from) >= 0 && xz_attach_place_of(from) / 256 == xz_attach_rows[i].group);
        assert(xz_attach_place_of(from) / 256 < XZ_HOT_GROUPS);
    }
    assert(xz_attach_place_of(0x34ba4) == -1 && xz_attach_row_count <= XZ_HOT_HOOKS);
    assert(xz_hot_branch(0x8000, 0x8000 + 8 + 0x2000000, &word) == -1);
    assert(!xz_hot_branch(0x8000, 0x8000 + 8 + 0x1fffffc, &word) && target_of(0x8000, word) == 0x8008 + 0x1fffffc);
    assert(xz_hot_branch(0x4000000, 0x4000008 - 0x2000004, &word) == -1);
    assert(!xz_hot_branch(0x4000000, 0x4000008 - 0x2000000, &word));
    assert(xz_hot_branch(0x8002, 0x9000, &word) == -1 && xz_hot_branch(0x8000, 0x9002, &word) == -1);

    for (unsigned i = 0; i < sizeof plan_words / sizeof plan_words[0]; i++) assert(xz_hot_movable(plan_words[i]));
    static const uint32_t bound[] = {
        0xea000000 /* b */, 0xeb000000 /* bl */, 0xe59f3010 /* ldr r3,[pc,#16] */, 0xe28f1004 /* add r1,pc,#4 */,
        0xe1a0f00e /* mov pc,lr */, 0xe12fff1e /* bx lr */, 0xe12fff33 /* blx r3 */, 0x0a000001 /* beq */,
        0x13500000 /* cmpne */, 0xe92d8000 /* push {pc} */, 0xe92d2010 /* push {r4,sp} */, 0xe8bd8010 /* pop {r4,pc} */,
        0xef000000 /* svc */, 0xe08f0001 /* add r0,pc,r1 */, 0xe081000f /* add r0,r1,pc */, 0xe59ff004 /* ldr pc */,
        0xe1df10b4 /* ldrh r1,[pc,#4] */, 0xe121f000 /* msr */, 0xf57ff05f /* dmb */, 0xe51ff004 /* a cold hook */,
        0xe0010392 /* mul */, 0xed2d8b04 /* vpush */,
    };
    for (unsigned i = 0; i < sizeof bound / sizeof bound[0]; i++) {
        if (xz_hot_movable(bound[i])) printf("moved: %08x\n", (unsigned)bound[i]);
        assert(!xz_hot_movable(bound[i]));
    }

    char table[64];
    enum xz_attach_level level = XZ_ATTACH_FULL;
    assert(!xz_attach_parse("XZ_MODS_UI=1\nLEVEL=staged\n\nXZ_MODS_USB=/mnt/a=b", table, sizeof table, &level) && level == XZ_ATTACH_STAGED);
    assert(!strcmp(xz_attach_lookup(table, "XZ_MODS_UI"), "1") && !strcmp(xz_attach_lookup(table, "XZ_MODS_USB"), "/mnt/a=b"));
    assert(!xz_attach_lookup(table, "XZ_MODS") && !xz_attach_lookup(table, "XZ_MODS_USB_"));
    assert(!xz_attach_parse("LEVEL=full", table, sizeof table, &level) && level == XZ_ATTACH_FULL && !xz_attach_lookup(table, "LEVEL"));
    assert(xz_attach_parse("XZ_MODS_UI=1\n", table, sizeof table, &level) == -1);
    assert(xz_attach_parse("LEVEL=ful\n", table, sizeof table, &level) == -1 && xz_attach_parse("LEVEL=\n", table, sizeof table, &level) == -1);
    assert(xz_attach_parse("LEVEL=full\n=1\n", table, sizeof table, &level) == -1 && xz_attach_parse("LEVEL=full\nword\n", table, sizeof table, &level) == -1);
    assert(xz_attach_parse("LEVEL=full\nA=1234567890123456789012345678901234567890123456789012345678901\n", table, sizeof table, &level) == -1);

    for (unsigned group = 0; group < XZ_ATTACH_GROUPS; group++) {
        assert(xz_attach_allowed(group, XZ_ATTACH_STAGED, 0) == (group != XZ_ATTACH_AUDIO));
        assert(xz_attach_allowed(group, XZ_ATTACH_STAGED, 1) && xz_attach_allowed(group, XZ_ATTACH_FULL, 0));
    }
    assert(!xz_attach_allowed(XZ_ATTACH_GROUPS, XZ_ATTACH_FULL, 1));
    printf("PASS hot hook: %u words of the plan in branch range and movable, %u bound ones refused; settings file; group rules\n",
           xz_attach_row_count, (unsigned)(sizeof bound / sizeof bound[0]));
    return 0;
}
