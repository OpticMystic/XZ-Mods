/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#include "plays.h"

/* The questions are those the developer bridge asks before it replaces the player (dev_bridge_runtime.c, busy), without
 * its queue, which only a stick with the bridge's token opens and only MODERN serves:
 *   MASTER REC  the recorder's own state (recorder_state.h): its writer has a file open.
 *   DECK 1, 2   stock's Player object, as the shell's clock reads it (arcade/native_clock.h): the play flags it keeps,
 *               asked for and in effect, and the hand on the platter, which is heard too. The same read in CLASSIC and
 *               MODERN; it needs firmware 1.26's layout, which is checked once.
 *   DECK 3, 4   the players' published state (extra_decks.h). Without their route they cannot play.
 * A part that cannot be read makes the whole answer "cannot tell", unless another part already says yes. */
int xz_plays_of(int recorder, int deck1, int deck2, int deck34)
{
    if (recorder > 0 || deck1 > 0 || deck2 > 0 || deck34 > 0) return 1;
    return recorder < 0 || deck1 < 0 || deck2 < 0 || deck34 < 0 ? -1 : 0;
}
#ifndef XZ_PLAYS_NO_RUNTIME
#include "runtime.h"
#include "recorder_state.h"
#include "extra_decks.h"
#include "arcade/native_clock.h"
#pragma weak xz_recorder_state
#pragma weak xz_extra_decks_snapshot
#pragma weak xz_arcade_native_clock_valid
#pragma weak xz_native_position_clock_read_timed
static int memory(void *context, uint32_t address, void *out, size_t n)
{
    (void)context;
    return xz_read_memory(address, out, n);
}
static int recorder(void)
{
    struct xz_recorder_state state;
    if (!xz_recorder_state || xz_recorder_state(&state) || !state.known) return -1;
    return state.recording ? 1 : 0;
}
static int native(unsigned deck)
{
    static int layout; /* 0 not looked at, 1 firmware 1.26's, -1 not */
    struct xz_arcade_track_clock clock = {0};
    if (!xz_arcade_native_clock_valid || !xz_native_position_clock_read_timed) return -1;
    int known = __atomic_load_n(&layout, __ATOMIC_RELAXED);
    if (!known) {
        known = xz_arcade_native_clock_valid(memory, NULL) ? 1 : -1;
        __atomic_store_n(&layout, known, __ATOMIC_RELAXED);
    }
    if (known < 0) return -1;
    /* Its result is whether there is a clock (a track with a grid). The play state is read before that is known. */
    (void)xz_native_position_clock_read_timed(memory, NULL, deck, &clock, NULL, NULL);
    if (!(clock.observed & XZ_ARCADE_CLOCK_STATE) || (clock.observed & XZ_ARCADE_CLOCK_BOUNDARY)) return -1;
    if (clock.observed & XZ_ARCADE_CLOCK_TRANSPORT) return clock.requested_playing || clock.effective_playing || clock.jog_touching;
    return clock.playing || clock.manual;
}
static int extra(void)
{
    static struct xz_extra_decks decks; /* large; one asker at a time */
    static int asking;
    int plays = 0;
    if (!xz_extra_decks_snapshot) return 0; /* a build without DECK 3/4 */
    if (__atomic_exchange_n(&asking, 1, __ATOMIC_ACQUIRE)) return -1;
    if (xz_extra_decks_snapshot(&decks))
        for (unsigned i = 0; i < XZ_EXTRA_DECKS; i++) plays |= decks.deck[i].playing || decks.deck[i].held_playing;
    __atomic_store_n(&asking, 0, __ATOMIC_RELEASE);
    return plays;
}
int xz_plays_now(void)
{
    const int rec = recorder();
    if (rec > 0) return 1;
    const int one = native(0);
    if (one > 0) return 1;
    const int two = native(1);
    if (two > 0) return 1;
    return xz_plays_of(rec, one, two, extra());
}
#endif
