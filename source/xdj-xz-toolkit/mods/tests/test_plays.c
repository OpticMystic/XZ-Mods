/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* plays.c: the answer from its parts. Built by verify_plays.py. */
#undef NDEBUG
#define XZ_PLAYS_NO_RUNTIME
#include "../plays.c"
#include <assert.h>
#include <stdio.h>
int main(void)
{
    assert(xz_plays_of(0, 0, 0, 0) == 0);                                            /* all four say no: quiet */
    for (int part = 0; part < 4; part++) {
        int v[4] = {0, 0, 0, 0};
        v[part] = 1; assert(xz_plays_of(v[0], v[1], v[2], v[3]) == 1);               /* any one that plays or records */
        v[part] = -1; assert(xz_plays_of(v[0], v[1], v[2], v[3]) == -1);             /* any one that cannot be read: not known */
        for (int other = 0; other < 4; other++) if (other != part) {
            v[other] = 1; assert(xz_plays_of(v[0], v[1], v[2], v[3]) == 1);          /* one plays: that is known, whatever the rest */
            v[other] = 0;
        }
    }
    assert(xz_plays_of(-1, -1, -1, -1) == -1 && xz_plays_of(1, 1, 1, 1) == 1);
    puts("PASS anything that plays or records is yes, anything unreadable without one is not known");
    return 0;
}
