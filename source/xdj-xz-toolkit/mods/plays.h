/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_PLAYS_H
#define XZ_PLAYS_H
/* Whether anything is heard or recorded now: a deck plays (any of the four) or MASTER REC writes. For work that may only be
 * done while the player is silent. 1 yes, 0 no, -1 cannot tell (another firmware, a read that failed): to be taken as yes.
 * From any thread that is not real-time: it reads the player's memory, about forty short reads. See plays.c. */
int xz_plays_now(void);

/* ---- Host-testable part ---- */
/* The answer from its four parts, each 1, 0 or -1: the recorder, DECK 1, DECK 2, DECK 3/4. */
int xz_plays_of(int recorder, int deck1, int deck2, int deck34);
#endif
