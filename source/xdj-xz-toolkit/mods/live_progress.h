/* SPDX-License-Identifier: MIT */
#ifndef XZ_LIVE_PROGRESS_H
#define XZ_LIVE_PROGRESS_H
/* Live stems: one deck's way toward usable stems, as PLAY shows it. Pure: no clock, no thread, no shared file.
   live_stems.c feeds it on its service thread every tick (100 ms); tests feed it recorded or live sequences.

   What "usable" means. The stem engine plays a deck's stems from its RAM store only where the store covers the
   playhead XZ_OC_LIVE_LEAD_S (4 s) ahead (overcue_stream.c); short of that the deck plays its own audio. So:
   - usable: the store covered the playhead once for this job (the stream's coverage report). The bar is full at
     exactly this moment and makes way for the stem buttons. It never comes back for the job: a jump to a part
     not built yet plays the full mix there, as before;
   - whole: the share of the track built in the store, shown under the stem buttons until the track is whole.

   The bar (fill, per mille) is one scale toward usable across the job's stages and never goes down within one
   job (a new track or a new try is a new job):
   - waiting for the other deck's turn, queued at the stems server: 0, steady (nothing works for this deck yet);
   - the server working with no amount told (reading the track, separating without progress, the first pages not
     yet in): `indeterminate`, a moving bar, the stage in words;
   - an amount known (the server's own published/total in its queue entry, or the pages the helper found
     published): 95 % of that share. The share is of the whole track, and stems are usable before the whole track
     is in (pages come playhead first), so the bar may jump from there to full; it can never sit full with
     nothing usable;
   - every page at the server's side and the unit still building the store toward the playhead: from 95 % on by
     the unit's own work (the chunks still missing before the playhead is covered, against the most seen);
   - usable: 1000.

   The unit's own work is real (2026-11-27, r145 with OverCue Desktop's 96 kHz pages: the store grew at about
   playing speed, so the bar sat at 95 % for minutes): what it still has to do is told, not assumed away.
   - Lining up: the store builds only once the stems are lined up with the deck's audio, from the track file
     (also on a paused deck) or from the playing deck. All pages in and not lined up: "LINING UP" while that
     works or the deck plays; "LINES UP WHEN THE DECK PLAYS" only on a deck that does not move and whose track
     file cannot line it up (a format the stems worker does not decode). Words for a paused deck never show on a
     playing one.
   - Building: all pages in, lined up, the playhead not covered yet: "BUILDING".

   The stems server's turn (2026-11-28, live_priority.h): while two decks build at once, the deck playing on air gets
   every page and the other deck's store builds nothing. That deck, not usable yet, reads "WAITING FOR DECK n" (the
   wait for the other deck's turn at the server, the same words): words alone, no time left; the bar keeps its
   fill for when the deck builds again.

   Usable, then behind (2026-11-28, the owner: "they appeared but they aren't cutting out the parts of the song"):
   usable stays for the job, so the stem buttons keep their place and stay pressable, but when the store has not
   covered the playhead for XZ_LIVE_BEHIND_MS in a row (the deck plays the full mix there), `behind` is set until it
   covered it again for XZ_LIVE_AHEAD_MS in a row: PLAY draws the stem buttons as not acting, with "WAIT Dn" (held
   for the other deck, turn_deck) or "BUILDING". A paused deck cued into a part not built is behind too: PLAY would
   give the full mix. A whole track always covers.

   Time left (eta_s): measured during this job only. Two parts:
   - the server's: from the rate at which the share rises; gone when the rises stop for longer than twice their
     own cadence (3-10 s). Shown only when three estimates a second or more apart point at the same moment (within
     2 s or a quarter of the time left), as the latest of those moments;
   - the unit's: the chunks still missing before the playhead is covered, over the rate at which that number
     went down in the last 6 s (at least 1.5 s and three chunks). Measured on what is missing, not on what is built:
     a store built at playing speed under a playing deck builds all the time and gets no nearer (r145), and shows
     no time.
   While pages arrive, both added (the unit's part needs its rate, or nothing left to build, or the track file
   lining the stems up); with every page in, the unit's part alone. Rounded up to 5 s (with the server's part) or
   to the next second (the unit's alone). Otherwise -1 and the bar alone. Never from another job, never a guess. */
#include <stdint.h>
#include <string.h>

/* What an ARRIVING deck with every page at the server waits for (xz_live_progress.all_in). */
enum { XZ_LIVE_ALL_IN_NO = 0, XZ_LIVE_ALL_IN_ON_PLAY, XZ_LIVE_ALL_IN_LINING, XZ_LIVE_ALL_IN_BUILDING };

enum xz_live_stage {
 XZ_LIVE_STAGE_NONE = 0,   /* nothing to show for this deck */
 XZ_LIVE_STAGE_NO_SERVER,  /* asked, no stems server on the Link */
 XZ_LIVE_STAGE_WAIT_TURN,  /* the other deck's stems first (one deck's turn at a time) */
 XZ_LIVE_STAGE_STARTING,   /* asked, the server has not said what it does with it */
 XZ_LIVE_STAGE_QUEUED,     /* in the server's queue behind other work */
 XZ_LIVE_STAGE_READING,    /* the server is working on it, no amount told */
 XZ_LIVE_STAGE_SEPARATING, /* the server is working on it, its share told */
 XZ_LIVE_STAGE_ARRIVING,   /* listed: pages arriving, not yet usable at the playhead */
 XZ_LIVE_STAGE_USABLE,     /* stems play at the playhead; the rest of the track still coming */
 XZ_LIVE_STAGE_COMPLETE,   /* the whole track built */
 XZ_LIVE_STAGE_REFUSED,    /* failures from here on */
 XZ_LIVE_STAGE_LOST,
 XZ_LIVE_STAGE_ERROR,
 XZ_LIVE_STAGE_NOT_ANSWERING, /* asked while the stems server is heard but has not answered this unit */
 XZ_LIVE_STAGES
};
#define XZ_LIVE_STAGE_FAILED(s) ((s) >= XZ_LIVE_STAGE_REFUSED)

/* One observation of the deck. state, detail: ls_bus.h (the player's view: OFF, NO PROVIDER, UNSUPPORTED on top).
   share: per mille of the whole track the server has published, 0 when unknown. */
struct xz_live_progress_in {
 uint64_t now_us;
 uint32_t generation, attempt; /* the job: a change starts over */
 uint32_t state, detail;
 uint32_t published, pages;    /* pages of every single published (the least of the three), pages per file */
 int usable;                   /* the store covers the playhead now (or covered it earlier in this job) */
 uint32_t chunks, built;       /* the store's chunks, built (the stem buttons' whole share; given once usable) */
 /* The unit's own side (the stream's state report): */
 int aligned;                  /* the stems are lined up: the store builds */
 int moving;                   /* the deck's position moved in the last half second */
 int lining;                   /* not lined up yet, and the track file is lining it up (works on a paused deck) */
 uint32_t need;                /* aligned: chunks still to build before the store covers the playhead */
 int covers;                   /* the store covers the playhead now (usable above also remembers earlier) */
 uint32_t wait_deck;           /* the deck (1-based) that has the stems server first while this one's store waits; 0 */
};

struct xz_live_progress {
 uint8_t stage;          /* enum xz_live_stage */
 uint8_t indeterminate;  /* working, amount unknown: draw a moving bar */
 uint8_t turn_deck;      /* WAIT_TURN: the deck (1-based) whose stems come first */
 uint8_t all_in;         /* ARRIVING with every page at the server: what it waits for (XZ_LIVE_ALL_IN_*) */
 uint16_t fill;          /* per mille toward usable; 1000 only when usable */
 uint16_t whole;         /* per mille of the track built (USABLE, COMPLETE) */
 int32_t eta_s;          /* seconds until the whole track is at the server's side, -1 when not measured */
 uint8_t behind;         /* USABLE: the store does not cover the playhead (the full mix plays): stem buttons not acting;
                            turn_deck then names the deck that has the server first (0: building) */
};

#define XZ_LIVE_BEHIND_MS 1000u /* not covered this long in a row: behind */
#define XZ_LIVE_AHEAD_MS 2000u  /* covered this long in a row: no longer behind */

#define XZ_LIVE_RATE_SAMPLES 16
struct xz_live_tracker {
 uint32_t generation, attempt;
 int active, usable;
 uint8_t last_stage;      /* what the previous step showed */
 uint16_t fill;
 uint16_t share;          /* the largest share seen */
 uint64_t rose_us;        /* when it last rose */
 uint32_t samples;        /* samples held */
 uint64_t t[XZ_LIVE_RATE_SAMPLES];
 uint16_t q[XZ_LIVE_RATE_SAMPLES];
 uint64_t estimate_at[3]; /* the last three estimates, oldest first, and when they were made */
 int32_t estimate[3];        /* seconds left, as each said */
 uint32_t estimates;
 /* The chunks missing before the playhead, and when, at most four a second, while lined up. */
 uint32_t built_samples;
 uint64_t bt[XZ_LIVE_RATE_SAMPLES];
 uint32_t bq[XZ_LIVE_RATE_SAMPLES];
 uint32_t need_max;       /* the most chunks seen missing before the playhead, while all in */
 uint8_t behind, cover_seen; /* behind as shown; cover_seen: cover_since holds the start of the current run */
 uint8_t cover_state;     /* the coverage of that run */
 uint64_t cover_since;    /* when the store last turned to covering or to not covering the playhead */
};

enum { XZ_LIVE_ST_OFF = 0, XZ_LIVE_ST_NO_PROVIDER = 1, XZ_LIVE_ST_IDLE = 2, XZ_LIVE_ST_UNSUPPORTED = 3, XZ_LIVE_ST_ASKED = 4,
       XZ_LIVE_ST_LISTED = 5, XZ_LIVE_ST_RECEIVING = 6, XZ_LIVE_ST_COMPLETE = 7, XZ_LIVE_ST_REFUSED = 8, XZ_LIVE_ST_LOST = 9,
       XZ_LIVE_ST_ERROR = 10 }; /* = enum ls_state (ls_bus.h), repeated so this header stands alone */

static inline void xz_live_tracker_reset(struct xz_live_tracker *k) { memset(k, 0, sizeof *k); }

/* The words PLAY shows for a stage: `full` after "LIVE STEMS · " (MODERN), `brief` for CLASSIC's narrow slot.
   1 a stage, 2 a failure (red), 0 none (nothing asked; usable and complete, where the stem buttons say it).
   ARRIVING with every page in reads what the unit still does: "ALL IN · LINING UP", "ALL IN · BUILDING", or, on a
   deck that does not move and whose track file cannot line the stems up, "ALL IN · LINES UP WHEN THE DECK PLAYS".
   STARTING reads "READING TRACK": asked, and the server has said nothing yet; the XZ Mods app's server spends this
   time copying the track from the stick. READING reads "SEPARATING": the server says it works on the track but
   tells no amount (the phone app, as its exports read). */
static inline int xz_live_stage_words(unsigned stage, unsigned turn_deck, unsigned all_in, const char **full, const char **brief)
{
 if (stage == XZ_LIVE_STAGE_ARRIVING && all_in == XZ_LIVE_ALL_IN_ON_PLAY) { *full = "ALL IN \xc2\xb7 LINES UP WHEN THE DECK PLAYS"; *brief = "ON PLAY"; return 1; }
 if (stage == XZ_LIVE_STAGE_ARRIVING && all_in == XZ_LIVE_ALL_IN_LINING) { *full = "ALL IN \xc2\xb7 LINING UP"; *brief = "LINING UP"; return 1; }
 if (stage == XZ_LIVE_STAGE_ARRIVING && all_in == XZ_LIVE_ALL_IN_BUILDING) { *full = "ALL IN \xc2\xb7 BUILDING"; *brief = "BUILDING"; return 1; }
 static const char *const words[XZ_LIVE_STAGES][2] = {
  [XZ_LIVE_STAGE_NO_SERVER] = {"NO STEMS SERVER FOUND", "NO SERVER"},
  [XZ_LIVE_STAGE_WAIT_TURN] = {"WAITING FOR DECK %u", "WAIT D%u"},
  [XZ_LIVE_STAGE_STARTING] = {"READING TRACK", "READING"},
  [XZ_LIVE_STAGE_QUEUED] = {"QUEUED", "QUEUED"},
  [XZ_LIVE_STAGE_READING] = {"SEPARATING", "SPLITTING"},
  [XZ_LIVE_STAGE_SEPARATING] = {"SEPARATING", "SPLITTING"},
  [XZ_LIVE_STAGE_ARRIVING] = {"ARRIVING", "ARRIVING"},
  [XZ_LIVE_STAGE_REFUSED] = {"STEMS SERVER DID NOT TAKE THIS TRACK", "REFUSED"},
  [XZ_LIVE_STAGE_LOST] = {"STEMS SERVER GONE", "SERVER GONE"},
  [XZ_LIVE_STAGE_ERROR] = {"STEMS SERVER COULD NOT READ THE TRACK", "FAILED"},
  [XZ_LIVE_STAGE_NOT_ANSWERING] = {"STEMS SERVER NOT ANSWERING", "NO ANSWER"},
 };
 (void)turn_deck;
 if (stage >= XZ_LIVE_STAGES || !words[stage][0]) return 0;
 *full = words[stage][0];
 *brief = words[stage][1];
 return XZ_LIVE_STAGE_FAILED(stage) ? 2 : 1;
}

/* The share the server has published, per mille: its own queue entry's percent (detail bits 8-15, percent + 1)
   or the pages the helper found published, whichever says more. */
static inline uint16_t xz_live_share(const struct xz_live_progress_in *in)
{
 uint32_t percent = (in->detail >> 8) & 255u, share = percent ? (percent - 1u) * 10u : 0;
 if (in->pages && in->published) {
  uint32_t pages = (uint32_t)((uint64_t)(in->published < in->pages ? in->published : in->pages) * 1000u / in->pages);
  if (pages > share) share = pages;
 }
 return (uint16_t)(share > 1000u ? 1000u : share);
}

/* How fast the chunks missing before the playhead go down, a second, over the last 6 s of samples: at least
   1.5 s and three chunks; 0 otherwise (also when they do not go down). */
static inline double xz_live_build_rate(const struct xz_live_tracker *k)
{
 if (k->built_samples < 2) return 0;
 uint32_t n = k->built_samples < XZ_LIVE_RATE_SAMPLES ? k->built_samples : XZ_LIVE_RATE_SAMPLES;
 uint32_t newest = (k->built_samples - 1u) % XZ_LIVE_RATE_SAMPLES, oldest = newest;
 for (uint32_t i = 1; i < n; i++) {
  uint32_t at = (newest + XZ_LIVE_RATE_SAMPLES - i) % XZ_LIVE_RATE_SAMPLES;
  if (k->bt[newest] - k->bt[at] > 6000000u) break;
  oldest = at;
 }
 uint64_t span = k->bt[newest] - k->bt[oldest];
 if (span < 1500000u || k->bq[oldest] < k->bq[newest] + 3u) return 0;
 return (double)(k->bq[oldest] - k->bq[newest]) * 1e6 / (double)span;
}

/* Rate over the held samples: per mille per second between the oldest sample of the last 20 s and the newest.
   Needs 4 s of span and three rises; 0 otherwise. */
static inline double xz_live_rate(const struct xz_live_tracker *k)
{
 if (k->samples < 3) return 0;
 uint32_t n = k->samples < XZ_LIVE_RATE_SAMPLES ? k->samples : XZ_LIVE_RATE_SAMPLES;
 uint32_t newest = (k->samples - 1u) % XZ_LIVE_RATE_SAMPLES, oldest = newest;
 uint32_t rises = 0;
 for (uint32_t i = 1; i < n; i++) {
  uint32_t at = (newest + XZ_LIVE_RATE_SAMPLES - i) % XZ_LIVE_RATE_SAMPLES;
  if (k->t[newest] - k->t[at] > 20000000u) break;
  oldest = at;
  rises++;
 }
 if (rises < 2) return 0;
 uint64_t span = k->t[newest] - k->t[oldest];
 if (span < 4000000u || k->q[newest] <= k->q[oldest]) return 0;
 return (double)(k->q[newest] - k->q[oldest]) * 1e6 / (double)span;
}

static inline void xz_live_progress_step(struct xz_live_tracker *k, const struct xz_live_progress_in *in, struct xz_live_progress *out)
{
 memset(out, 0, sizeof *out);
 out->eta_s = -1;
 if (k->generation != in->generation || k->attempt != in->attempt) {
  xz_live_tracker_reset(k);
  k->generation = in->generation;
  k->attempt = in->attempt;
 }
 unsigned phase = in->detail & 15u, turn = (in->detail >> 4) & 15u;
 uint32_t s = in->state;
 /* Nothing asked, off, no track: nothing to show, and the job's record is dropped. */
 if (!in->generation || !in->attempt || s == XZ_LIVE_ST_OFF || s == XZ_LIVE_ST_IDLE || s == XZ_LIVE_ST_UNSUPPORTED) {
  uint32_t g = k->generation, a = k->attempt;
  xz_live_tracker_reset(k);
  k->generation = g;
  k->attempt = a;
  return;
 }
 k->active = 1;
 if (in->usable) k->usable = 1;
 uint16_t share = xz_live_share(in);
 /* Samples for the rate: rises of the share from its first amount on (a wait before the server starts is not its
    rate), with their time, at most two a second (16 of them span 8 s at least). */
 uint32_t last = k->samples ? (k->samples - 1u) % XZ_LIVE_RATE_SAMPLES : 0;
 if (share && (!k->samples || (share > k->q[last] && in->now_us - k->t[last] >= 500000u))) {
  uint32_t at = k->samples % XZ_LIVE_RATE_SAMPLES;
  k->t[at] = in->now_us;
  k->q[at] = share;
  k->samples++;
 }
 if (share > k->share || !k->rose_us) { k->share = share; k->rose_us = in->now_us; }
 /* Samples of what is missing: while lined up, at most four a second. More missing than before (a jump, a store
    built again) starts them over. */
 if (in->aligned) {
  uint32_t lastb = k->built_samples ? (k->built_samples - 1u) % XZ_LIVE_RATE_SAMPLES : 0;
  if (k->built_samples && in->need > k->bq[lastb]) k->built_samples = 0;
  if (!k->built_samples || in->now_us - k->bt[lastb] >= 250000u) {
   uint32_t at = k->built_samples % XZ_LIVE_RATE_SAMPLES;
   k->bt[at] = in->now_us;
   k->bq[at] = in->need;
   k->built_samples++;
  }
 } else k->built_samples = 0;
 enum xz_live_stage stage;
 int indeterminate = 0;
 uint32_t fill = 0;
 switch (s) {
 case XZ_LIVE_ST_REFUSED: stage = XZ_LIVE_STAGE_REFUSED; break;
 case XZ_LIVE_ST_LOST: stage = XZ_LIVE_STAGE_LOST; break;
 case XZ_LIVE_ST_ERROR: stage = XZ_LIVE_STAGE_ERROR; break;
 case XZ_LIVE_ST_NO_PROVIDER: stage = XZ_LIVE_STAGE_NO_SERVER; break;
 case XZ_LIVE_ST_ASKED:
  if (phase == 1 && turn) { stage = XZ_LIVE_STAGE_WAIT_TURN; out->turn_deck = (uint8_t)turn; }
  else if (phase == 2) stage = XZ_LIVE_STAGE_QUEUED;
  else if (phase == 3 && share) stage = XZ_LIVE_STAGE_SEPARATING;
  else if (phase == 3) { stage = XZ_LIVE_STAGE_READING; indeterminate = 1; }
  else { stage = XZ_LIVE_STAGE_STARTING; indeterminate = 1; }
  break;
 default: /* LISTED, RECEIVING, COMPLETE */
  stage = XZ_LIVE_STAGE_ARRIVING;
  indeterminate = !share;
  break;
 }
 /* Back from a failure (the server returned and the deck asks again): a new job, from an empty bar. */
 if (XZ_LIVE_STAGE_FAILED(k->last_stage) && !XZ_LIVE_STAGE_FAILED(stage)) {
  uint32_t g = k->generation, a = k->attempt;
  xz_live_tracker_reset(k);
  k->generation = g;
  k->attempt = a;
  k->active = 1;
  k->share = share;
  k->rose_us = in->now_us;
  if (in->usable) k->usable = 1;
 }
 if (stage == XZ_LIVE_STAGE_SEPARATING || stage == XZ_LIVE_STAGE_ARRIVING) fill = (uint32_t)share * 950u / 1000u;
 /* Every page at the server's side: what the unit still does. Words for a paused deck only on one that does not
    move; the bar from 95 % on by the unit's own building toward the playhead. */
 uint8_t all_in = 0;
 if (stage == XZ_LIVE_STAGE_ARRIVING && share >= 1000u) {
  if (!in->aligned) all_in = in->moving || in->lining ? XZ_LIVE_ALL_IN_LINING : XZ_LIVE_ALL_IN_ON_PLAY;
  else {
   all_in = XZ_LIVE_ALL_IN_BUILDING;
   if (in->need > k->need_max) k->need_max = in->need;
   if (k->need_max) fill = 950u + 49u * (k->need_max - (in->need < k->need_max ? in->need : k->need_max)) / k->need_max;
  }
 }
 /* Held for the other deck's turn at the stems server (live_priority.h) while not usable yet. */
 int held = !k->usable && in->wait_deck && stage == XZ_LIVE_STAGE_ARRIVING;
 if (held) {
  stage = XZ_LIVE_STAGE_WAIT_TURN;
  out->turn_deck = (uint8_t)(in->wait_deck > 15u ? 15u : in->wait_deck);
  all_in = 0;
 }
 /* Usable wins over everything after it: a server lost later leaves the stems built so far playing (the rest of
    the track plays the deck's own audio), so the stem buttons stay; the connected sign says the server is gone. */
 if (k->usable) {
  fill = 1000;
  indeterminate = 0;
  out->whole = (uint16_t)(in->chunks ? (uint64_t)(in->built < in->chunks ? in->built : in->chunks) * 1000u / in->chunks : 0);
  stage = in->chunks && in->built >= in->chunks ? XZ_LIVE_STAGE_COMPLETE : XZ_LIVE_STAGE_USABLE;
 }
 /* Behind: usable, and the store has not covered the playhead for a second in a row. */
 int covering = in->covers ? 1 : 0;
 if (!k->cover_seen || k->cover_state != covering) { k->cover_seen = 1; k->cover_state = (uint8_t)covering; k->cover_since = in->now_us; }
 if (stage != XZ_LIVE_STAGE_USABLE) k->behind = 0;
 else if (!covering && !k->behind && in->now_us - k->cover_since >= (uint64_t)XZ_LIVE_BEHIND_MS * 1000u) k->behind = 1;
 else if (covering && k->behind && in->now_us - k->cover_since >= (uint64_t)XZ_LIVE_AHEAD_MS * 1000u) k->behind = 0;
 if (k->behind) {
  out->behind = 1;
  out->turn_deck = (uint8_t)(in->wait_deck > 15u ? 15u : in->wait_deck);
 }
 k->last_stage = (uint8_t)stage;
 if (fill > 999u && !k->usable) fill = 999u;
 if (fill < k->fill) fill = k->fill; /* never down within a job, through every stage, failures included */
 k->fill = (uint16_t)fill;
 if (fill) indeterminate = 0;     /* an amount is known: the bar stands for it */
 out->stage = (uint8_t)stage;
 out->indeterminate = (uint8_t)(indeterminate && !XZ_LIVE_STAGE_FAILED(stage) && stage != XZ_LIVE_STAGE_NO_SERVER &&
                                stage != XZ_LIVE_STAGE_WAIT_TURN && stage != XZ_LIVE_STAGE_QUEUED);
 out->fill = (uint16_t)fill;
 out->all_in = stage == XZ_LIVE_STAGE_ARRIVING ? all_in : 0;
 /* The unit's part of the time left: the chunks missing before the playhead is covered over the rate they go
    down; 0 when nothing is missing; -1 not known (not lined up, or not going down). */
 double unit_s = -1;
 if (in->aligned) {
  double built_rate = xz_live_build_rate(k);
  unit_s = !in->need ? 0 : built_rate > 0 ? (double)in->need / built_rate : -1;
 }
 if (!k->usable && !held && !XZ_LIVE_STAGE_FAILED(stage) && share >= 1000u && unit_s > 0)
  out->eta_s = (int32_t)unit_s + 1; /* every page in: the unit's own work alone */
 /* Time left while pages arrive: only while it means something to the DJ (before usable, with an amount rising). */
 if (!k->usable && !held && !XZ_LIVE_STAGE_FAILED(stage) && share < 1000u) {
  double rate = xz_live_rate(k);
  uint64_t since_rise = in->now_us - k->rose_us;
  /* The rises' own cadence: a pause longer than twice it (3 s at least, 10 s at most) is a stall, and what was
     measured no longer holds. Between rises the time counts down, so it never stands still on the screen. */
  uint32_t n = k->samples < XZ_LIVE_RATE_SAMPLES ? k->samples : XZ_LIVE_RATE_SAMPLES;
  uint32_t newest = k->samples ? (k->samples - 1u) % XZ_LIVE_RATE_SAMPLES : 0, oldest = k->samples ? (k->samples - n) % XZ_LIVE_RATE_SAMPLES : 0;
  uint64_t cadence = n > 1 ? 2u * (k->t[newest] - k->t[oldest]) / (n - 1u) : 0;
  if (cadence < 3000000u) cadence = 3000000u;
  if (cadence > 10000000u) cadence = 10000000u;
  if (since_rise > cadence) k->estimates = 0;
  else if (rate > 0) {
   double left = (1000.0 - share) / rate - (double)since_rise / 1e6;
   int32_t estimate = (int32_t)(left < 1.0 ? 1.0 : left + 0.999);
   uint32_t last = k->estimates ? (k->estimates - 1u) % 3u : 0;
   if (!k->estimates || in->now_us - k->estimate_at[last] >= 1000000u) {
    uint32_t at = k->estimates % 3u;
    k->estimate[at] = estimate;
    k->estimate_at[at] = in->now_us;
    k->estimates++;
   }
   if (k->estimates >= 3) {
    /* Agreement is about the moment the estimates point at (when each was made plus what it said), so a correct
       countdown agrees with itself. Shown: the latest of those moments, counted from now, up to the next 5 s. */
    int64_t lo = 0, hi = 0;
    for (unsigned i = 0; i < 3; i++) {
     int64_t finish = (int64_t)(k->estimate_at[i] / 1000u) + (int64_t)k->estimate[i] * 1000;
     if (!i || finish < lo) lo = finish;
     if (!i || finish > hi) hi = finish;
    }
    int64_t left_ms = hi - (int64_t)(in->now_us / 1000u), spread = hi - lo;
    /* The unit's part on top: its rate known, or nothing left to build, or the track file lining it up. A deck
       that waits for PLAY to line up shows no time. */
    int unit_known = unit_s >= 0 || (!in->aligned && in->lining);
    if (unit_s > 0) left_ms += (int64_t)(unit_s * 1000.0) + 1000;
    if (unit_known && left_ms > 0 && left_ms < 3600000 && (spread <= 2000 || spread * 4 <= left_ms))
     out->eta_s = (int32_t)((left_ms + 4999) / 5000 * 5);
   }
  }
 }
}
#endif
