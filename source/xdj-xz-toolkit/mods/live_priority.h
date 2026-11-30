/* SPDX-License-Identifier: MIT */
#ifndef XZ_LIVE_PRIORITY_H
#define XZ_LIVE_PRIORITY_H
/* Live stems: which deck's store the stems server feeds first. Pure: no clock, no thread, no shared file.
   live_stems.c steps it on its service thread every tick (100 ms); the decks' stream workers read the answer (one
   atomic per deck) before each build pass. Tests feed it sequences.

   Why. The stems server answers one file read at a time (OverCue Desktop: 8 KB reads, about 4.65 ms each, about
   4.2 chunks of 96 kHz stems a second in all; stems-server REPORT round 4). The unit's stores ask for pages in turn,
   so two decks building at once got about 2.1 chunks a second each, 0.79x real time: each built slower than it
   played, and a playing deck played the full mix where its stems were muted for minutes (owner's tracks on r164:
   deck 1 225 s, deck 2 134 s; gapcheck REPORT section 4). One deck alone builds at 1.57x. The owner's rule
   (2026-11-28): the deck that is playing audibly comes first.

   Rank of a deck, highest first:
     AUDIBLE  playing and on air (the stock mixer's on-air state for its channel: channel fader and crossfader),
     PLAYING  playing, not on air (or on air unknown),
     STILL    paused or cued.
   A rank change counts once it has held XZ_LIVE_PRIO_SETTLE_MS (a fader waved through, a jog nudge on a paused
   deck), except the first rank of a new track, which counts at once.

   Who builds, while two or more decks build a store that is not whole:
   - the owner is the deck with the highest rank; a deck takes it over only with a higher rank, never on a tie
     (no thrash); with no owner yet, a tie goes to the deck nearest to being covered (fewest chunks missing), then
     to the lower deck;
   - until the owner's store reaches XZ_LIVE_PRIO_SAFE_MS ahead of its playhead (or the end of the track), every
     other deck holds: it builds nothing and the owner gets every page the server sends;
   - from then on the owner holds and the others build, until the owner's lead falls below XZ_LIVE_PRIO_RETAKE_MS
     (it plays on, or jumps): then it takes the server back. The band between the two keeps the turns long.
   A deck whose store is whole, or that has no store (ejected, no live stems), takes no part; with fewer than two
   building, nobody holds. */
#include <stdint.h>
#include <string.h>

#define XZ_LIVE_PRIO_DECKS 2
#define XZ_LIVE_PRIO_SETTLE_MS 1500u
#define XZ_LIVE_PRIO_SAFE_MS 30000u
#define XZ_LIVE_PRIO_RETAKE_MS 20000u
#define XZ_LIVE_PRIO_TO_END UINT32_MAX /* lead_ms: the store is built from the playhead to the end of the track */

enum xz_live_rank { XZ_LIVE_RANK_STILL = 0, XZ_LIVE_RANK_PLAYING = 1, XZ_LIVE_RANK_AUDIBLE = 2 };

/* Bandwidth model (OverCue Desktop NFSv2 ~180-215 8 KB READs/s ceiling; 44.1 kHz playback needs 2.692 chunks/s
   per deck, 3.12 at +16% tempo):
     <= 48 kHz (44.1/48 kHz FLAC: ~12-15 calls/chunk -> ~12-15 chunks/s total, ~6+ chunks/s per deck with two
       active downloads = >2x real time): 40% of pipe per deck. Two <= 48 kHz decks sum to 80% <= 100%, so both
       download simultaneously without holding.
     >  48 kHz (88.2/96 kHz zlib: ~40 calls/chunk -> ~4.25-4.85 chunks/s total, ~2.1 chunks/s per deck = 0.79x
       real time -> starves): 65% of pipe per deck. Two 96 kHz decks (130%) or 96 + 44.1 kHz (105%) exceed 100%,
       so audible-deck-first hold engages. Unknown sample_rate (0) defaults conservatively to > 48 kHz (65%). */
#define XZ_LIVE_PRIO_PIPE_CAP 100u

/* One deck, one tick. */
struct xz_live_prio_in {
 uint32_t generation; /* the deck's track (0: none) */
 int building;        /* a live store is actively downloading pages over NFS (0 while still separating / whole) */
 int playing;         /* the deck's position moved in the last half second */
 int on_air;          /* 1 on air, 0 not, -1 unknown */
 uint32_t lead_ms;    /* store built without a gap ahead of the playhead (0: the playhead is not covered) */
 uint32_t need;       /* chunks still missing before the playhead is covered (tie break only) */
 uint32_t sample_rate;/* Hz of the live stems (44100/48000/96000; 0 = unknown, treated as > 48 kHz) */
};

struct xz_live_prio_deck {
 uint32_t generation;
 uint8_t rank, raw;   /* the rank that counts, and the latest one seen */
 uint32_t raw_since_ms;
};

struct xz_live_prio {
 struct xz_live_prio_deck deck[XZ_LIVE_PRIO_DECKS];
 int owner;           /* -1: none */
 int safe;            /* the owner is far enough ahead that the others build */
 uint32_t turns;      /* owner changes */
};

struct xz_live_prio_out {
 uint8_t hold[XZ_LIVE_PRIO_DECKS]; /* 1: this deck's store builds nothing now */
 uint8_t rank[XZ_LIVE_PRIO_DECKS];
 int8_t owner;        /* -1: no contention */
 uint8_t safe;
 uint8_t changed;     /* the owner changed on this step (for a log line) */
};

static inline void xz_live_prio_reset(struct xz_live_prio *p)
{
 memset(p, 0, sizeof *p);
 p->owner = -1;
}

static inline uint8_t xz_live_prio_rank(const struct xz_live_prio_in *in)
{
 if (!in->playing) return XZ_LIVE_RANK_STILL;
 return in->on_air == 1 ? XZ_LIVE_RANK_AUDIBLE : XZ_LIVE_RANK_PLAYING;
}

static inline unsigned xz_live_prio_demand(uint32_t sample_rate)
{
 return sample_rate > 0 && sample_rate <= 48000u ? 40u : 65u;
}

static inline void xz_live_prio_step(struct xz_live_prio *p, const struct xz_live_prio_in in[XZ_LIVE_PRIO_DECKS], uint32_t now_ms,
                                     struct xz_live_prio_out *out)
{
 memset(out, 0, sizeof *out);
 out->owner = -1;
 int building = 0;
 unsigned demand = 0;
 for (int d = 0; d < XZ_LIVE_PRIO_DECKS; d++) {
  struct xz_live_prio_deck *k = &p->deck[d];
  uint8_t raw = xz_live_prio_rank(&in[d]);
  if (k->generation != in[d].generation) { /* a new track: its first rank counts at once */
   k->generation = in[d].generation;
   k->rank = k->raw = raw;
   k->raw_since_ms = now_ms;
  } else if (raw != k->raw) {
   k->raw = raw;
   k->raw_since_ms = now_ms;
  } else if (k->rank != raw && (uint32_t)(now_ms - k->raw_since_ms) >= XZ_LIVE_PRIO_SETTLE_MS) k->rank = raw;
  out->rank[d] = k->rank;
  if (in[d].generation && in[d].building) {
   building++;
   demand += xz_live_prio_demand(in[d].sample_rate);
  }
 }
 int before = p->owner;
 if (p->owner >= 0 && (!in[p->owner].generation || !in[p->owner].building)) { p->owner = -1; p->safe = 0; }
 if (building < 2 || demand <= XZ_LIVE_PRIO_PIPE_CAP) {
  p->owner = -1;
  p->safe = 0;
  return; /* no pipe saturation: nobody holds (and no owner change is reported) */
 }
 int best = -1;
 for (int d = 0; d < XZ_LIVE_PRIO_DECKS; d++) {
  if (!in[d].generation || !in[d].building) continue;
  if (best < 0 || p->deck[d].rank > p->deck[best].rank ||
      (p->deck[d].rank == p->deck[best].rank && in[d].need < in[best].need))
   best = d;
 }
 if (p->owner < 0 || p->deck[best].rank > p->deck[p->owner].rank) {
  if (p->owner != best) p->turns++;
  p->owner = best;
  p->safe = 0;
 }
 uint32_t lead = in[p->owner].lead_ms;
 if (!p->safe && lead >= XZ_LIVE_PRIO_SAFE_MS) p->safe = 1;
 else if (p->safe && lead < XZ_LIVE_PRIO_RETAKE_MS) p->safe = 0;
 for (int d = 0; d < XZ_LIVE_PRIO_DECKS; d++)
  out->hold[d] = (uint8_t)(in[d].generation && in[d].building && (p->safe ? d == p->owner : d != p->owner));
 out->owner = (int8_t)p->owner;
 out->safe = (uint8_t)p->safe;
 out->changed = (uint8_t)(p->owner != before);
}
#endif
