/* SPDX-License-Identifier: MIT */
/* live_priority.h: which deck's live store the stems server feeds first (owner's rule 2026-11-28: the deck that is
 * playing audibly).
 *
 * Checked: one deck building holds nobody; both playing, one on air: the on-air deck builds alone until it is
 * 30 s ahead, then the other builds while it stays 20 s ahead, then it takes the server back; a fader swap mid-build
 * moves the server after the settle time and not before (a fader waved through moves nothing); one deck paused
 * yields to the playing one; equal ranks: the deck nearest to covered first, and the owner keeps it on a tie; a deck
 * ejected or whole lets the other build alone; a new track's rank counts at once; a store reaching the end of the
 * track counts as far enough ahead. Plus a simulation of the owner's case (96 kHz stems, 4.25 chunks a second in
 * all): the audible deck plays full mix for seconds, not minutes. */
#undef NDEBUG
#include "../../live_priority.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct xz_live_prio p;
static struct xz_live_prio_in in[2];
static struct xz_live_prio_out out;
static uint32_t now;

static void step(void) { xz_live_prio_step(&p, in, now, &out); }
static void run(unsigned ms) { for (unsigned t = 0; t < ms; t += 100) { now += 100; step(); } }
static void deck(int d, uint32_t generation, int building, int playing, int on_air, uint32_t lead_ms, uint32_t need)
{
 in[d] = (struct xz_live_prio_in){generation, building, playing, on_air, lead_ms, need, 0};
}
static void deck_rate(int d, uint32_t generation, int building, int playing, int on_air, uint32_t lead_ms, uint32_t need, uint32_t rate)
{
 in[d] = (struct xz_live_prio_in){generation, building, playing, on_air, lead_ms, need, rate};
}
static void fresh(void) { xz_live_prio_reset(&p); memset(in, 0, sizeof in); now = 1000; }

static void alone(void)
{
 fresh();
 deck(0, 7, 1, 1, 1, 0, 40);
 step();
 assert(!out.hold[0] && !out.hold[1] && out.owner == -1);
 deck(1, 9, 0, 1, 0, 0, 0); /* loaded, no live store */
 run(3000);
 assert(!out.hold[0] && !out.hold[1] && out.owner == -1);
}

static void one_on_air(void)
{
 fresh();
 deck(0, 7, 1, 1, 1, 0, 40); /* deck 1 playing on air */
 deck(1, 9, 1, 1, 0, 0, 10); /* deck 2 playing, fader down, nearer to covered */
 step();
 assert(out.owner == 0 && !out.hold[0] && out.hold[1] && out.rank[0] == XZ_LIVE_RANK_AUDIBLE && out.rank[1] == XZ_LIVE_RANK_PLAYING);
 in[0].lead_ms = 29999;
 run(500);
 assert(out.owner == 0 && !out.safe && out.hold[1]);
 in[0].lead_ms = 30000;
 step();
 assert(out.safe && out.hold[0] && !out.hold[1]);
 in[0].lead_ms = 20000; /* coasting: still far enough ahead */
 run(500);
 assert(out.safe && out.hold[0] && !out.hold[1]);
 in[0].lead_ms = 19999; /* the owner takes the server back */
 step();
 assert(!out.safe && !out.hold[0] && out.hold[1]);
 in[0].lead_ms = XZ_LIVE_PRIO_TO_END;
 step();
 assert(out.safe && out.hold[0] && !out.hold[1]);
 in[0].lead_ms = 0; /* a jump into a part not built */
 step();
 assert(!out.safe && !out.hold[0] && out.hold[1]);
}

static void fader_swap(void)
{
 fresh();
 deck(0, 7, 1, 1, 1, 0, 40);
 deck(1, 9, 1, 1, 0, 0, 40);
 step();
 assert(out.owner == 0 && out.hold[1]);
 uint32_t turns = p.turns;
 /* swapped: deck 2 up, deck 1 down */
 in[0].on_air = 0;
 in[1].on_air = 1;
 run(1400);
 assert(out.owner == 0 && out.hold[1] && !out.hold[0]); /* not yet: within the settle time */
 run(200);
 assert(out.owner == 1 && out.hold[0] && !out.hold[1] && out.rank[1] == XZ_LIVE_RANK_AUDIBLE);
 assert(p.turns == turns + 1);
 /* a fader waved through: deck 1 up for 1 s, then down again: nothing moves */
 in[0].on_air = 1;
 run(1000);
 in[0].on_air = 0;
 run(3000);
 assert(out.owner == 1 && out.hold[0] && p.turns == turns + 1);
 /* both on air: a tie keeps the owner */
 in[0].on_air = 1;
 in[0].need = 1;
 run(3000);
 assert(out.owner == 1 && out.hold[0] && out.rank[0] == XZ_LIVE_RANK_AUDIBLE);
}

static void paused(void)
{
 fresh();
 deck(0, 7, 1, 0, 1, 0, 5);  /* deck 1 cued, fader up, paused */
 deck(1, 9, 1, 1, 0, 0, 40); /* deck 2 playing, fader down */
 step();
 assert(out.owner == 1 && out.hold[0] && !out.hold[1] && out.rank[0] == XZ_LIVE_RANK_STILL);
 /* PLAY on deck 1 (fader up): audible after the settle time */
 in[0].playing = 1;
 run(1600);
 assert(out.owner == 0 && out.hold[1] && !out.hold[0]);
 /* on air unknown (the mixer could not be read): playing counts */
 fresh();
 deck(0, 7, 1, 0, -1, 0, 5);
 deck(1, 9, 1, 1, -1, 0, 40);
 step();
 assert(out.owner == 1 && out.rank[1] == XZ_LIVE_RANK_PLAYING && out.hold[0]);
}

static void equal(void)
{
 fresh();
 deck(0, 7, 1, 1, 1, 0, 30);
 deck(1, 9, 1, 1, 1, 0, 12);
 step();
 assert(out.owner == 1 && out.hold[0] && !out.hold[1]); /* nearer to covered first */
 in[0].need = 2;
 in[1].need = 30;
 run(5000);
 assert(out.owner == 1 && out.hold[0]); /* no thrash on a tie */
 fresh();
 deck(0, 7, 1, 1, 1, 0, 12);
 deck(1, 9, 1, 1, 1, 0, 12);
 step();
 assert(out.owner == 0 && out.hold[1]); /* the lower deck on a full tie */
 fresh();
 deck(0, 7, 1, 0, 0, 0, 12);
 deck(1, 9, 1, 0, 0, 0, 12);
 step();
 assert(out.owner == 0 && out.hold[1]); /* both cued and paused: still one at a time */
}

static void ejected(void)
{
 fresh();
 deck(0, 7, 1, 1, 1, 0, 40);
 deck(1, 9, 1, 1, 0, 0, 40);
 step();
 assert(out.owner == 0 && out.hold[1]);
 deck(0, 0, 0, 0, -1, 0, 0); /* deck 1 ejected */
 step();
 assert(!out.hold[0] && !out.hold[1] && out.owner == -1);
 /* a new track on deck 1, playing on air from the start: its rank counts at once */
 deck(0, 8, 1, 1, 1, 0, 40);
 step();
 assert(out.owner == 0 && out.hold[1] && out.rank[0] == XZ_LIVE_RANK_AUDIBLE);
 /* deck 1's store whole: deck 2 builds alone */
 in[0].building = 0;
 step();
 assert(!out.hold[0] && !out.hold[1] && out.owner == -1);
 /* deck 2 gets a new track while deck 1 builds: deck 2 paused, deck 1 audible keeps it */
 fresh();
 deck(0, 7, 1, 1, 1, 0, 40);
 deck(1, 9, 1, 1, 1, 0, 40);
 step();
 assert(out.owner == 0);
 deck(1, 10, 1, 0, 1, 0, 2);
 step();
 assert(out.owner == 0 && out.hold[1]);
}

/* The owner's case at 96 kHz: one chunk (16,384 frames at 44.1 kHz, 0.372 s) built at 4.25 a second in all,
   both decks playing from 0, deck 1 on air, deck 2 fader down; then the faders swap at 120 s. Counts the seconds
   each deck plays the full mix (its playhead not covered 4 s ahead) while on air. */
static void owners_case(void)
{
 const double chunk_s = 16384.0 / 44100.0, rate = 4.25;
 double head[2] = {0, 0}, built_to[2] = {0, 0};
 double full_mix_on_air[2] = {0, 0}, full_mix[2] = {0, 0}, length_s = 407;
 fresh();
 for (int t = 0; t < 4000; t++) { /* 400 s in 100 ms steps */
  int swap = t >= 1200;
  for (int d = 0; d < 2; d++) {
   double lead = built_to[d] - head[d];
   int whole = built_to[d] >= length_s;
   deck(d, (uint32_t)(7 + d), !whole, head[d] < length_s, swap ? d == 1 : d == 0,
        whole || built_to[d] >= length_s ? XZ_LIVE_PRIO_TO_END : lead >= 4.0 ? (uint32_t)(lead * 1000) : 0,
        lead >= 4.0 ? 0 : (uint32_t)((4.0 - lead) / chunk_s) + 1);
  }
  now += 100;
  step();
  int builders = 0;
  for (int d = 0; d < 2; d++) builders += built_to[d] < length_s && !out.hold[d];
  for (int d = 0; d < 2 && builders; d++) {
   if (built_to[d] >= length_s || out.hold[d]) continue;
   double chunks = rate * 0.1 / builders;
   /* the store builds from the playhead forward: a playhead past the built part starts it there */
   if (built_to[d] < head[d]) built_to[d] = head[d];
   built_to[d] += chunks * chunk_s;
  }
  for (int d = 0; d < 2; d++) {
   int covered = built_to[d] - head[d] >= 4.0 || built_to[d] >= length_s;
   int on_air = swap ? d == 1 : d == 0;
   if (!covered && head[d] < length_s) { full_mix[d] += 0.1; if (on_air) full_mix_on_air[d] += 0.1; }
   head[d] += 0.1;
  }
 }
 printf("owner's case model: full mix while on air deck 1 %.1f s, deck 2 %.1f s; full mix off air deck 1 %.1f s, deck 2 %.1f s\n",
        full_mix_on_air[0], full_mix_on_air[1], full_mix[0] - full_mix_on_air[0], full_mix[1] - full_mix_on_air[1]);
 assert(full_mix_on_air[0] < 10.0); /* about 7 s: 4 s ahead at 0.57 s a second */
 assert(full_mix_on_air[1] < 15.0); /* after the swap: the settle time plus catching up from its playhead */
}

/* Separating deck does not hold cached deck; 44.1/48 kHz simultaneous downloads proceed without hold;
   96 kHz contention still engages audible-deck-first hold. */
static void bandwidth_and_separating(void)
{
 /* 1. Deck 1 separating (building=0, e.g. LS_ASKED or LS_LISTED with 0 pages), Deck 2 cached downloading at 96 kHz:
       Deck 2 downloads immediately without hold. */
 fresh();
 deck_rate(0, 7, 0, 1, 1, 0, 40, 96000);
 deck_rate(1, 9, 1, 1, 0, 0, 40, 96000);
 step();
 assert(!out.hold[0] && !out.hold[1] && out.owner == -1);
 /* Once Deck 1 starts receiving 96 kHz pages (building=1), audible-deck-first hold engages smoothly. */
 in[0].building = 1;
 step();
 assert(out.owner == 0 && !out.hold[0] && out.hold[1]);

 /* 2. Both decks actively downloading at 44.1 kHz (40% + 40% = 80% <= 100%): simultaneous downloads, NO hold. */
 fresh();
 deck_rate(0, 7, 1, 1, 1, 0, 40, 44100);
 deck_rate(1, 9, 1, 1, 0, 0, 40, 44100);
 run(3000);
 assert(!out.hold[0] && !out.hold[1] && out.owner == -1);
 /* Same at 48 kHz and mixed 44.1/48 kHz. */
 in[0].sample_rate = 48000;
 step();
 assert(!out.hold[0] && !out.hold[1] && out.owner == -1);

 /* 3. Two 96 kHz decks (65% + 65% = 130% > 100%): audible-deck-first hold engages. */
 fresh();
 deck_rate(0, 7, 1, 1, 1, 0, 40, 96000);
 deck_rate(1, 9, 1, 1, 0, 0, 40, 96000);
 step();
 assert(out.owner == 0 && !out.hold[0] && out.hold[1]);

 /* 4. Mixed 96 kHz + 44.1 kHz (65% + 40% = 105% > 100%): audible-deck-first hold protects the 96 kHz pipe. */
 fresh();
 deck_rate(0, 7, 1, 1, 1, 0, 40, 96000);
 deck_rate(1, 9, 1, 1, 0, 0, 40, 44100);
 step();
 assert(out.owner == 0 && !out.hold[0] && out.hold[1]);
}

int main(void)
{
 alone();
 one_on_air();
 fader_swap();
 paused();
 equal();
 ejected();
 owners_case();
 bandwidth_and_separating();
 puts("live priority: all checks passed");
 return 0;
}
