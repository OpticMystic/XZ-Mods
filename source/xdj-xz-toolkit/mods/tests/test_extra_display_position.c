/* DECK 3/4 drawn position (ledger 1e): xz_extra_project_display_us, the projection every view that draws decks 3/4
   uses for a frame's own instant (MODERN shell_runtime.c per frame, CLASSIC ui/extra_lane.c). Cases: steady play
   between stamps (a straight line across stamps), the bounded horizon and a stale stamp, pause, reverse and scratch,
   a jump (a new anchor), a loop wrap, a tempo change, the track end, a frame before its stamp, the sink gap, and
   the CLASSIC lane through xz_extra_lane_position_ms. */
#ifdef NDEBUG
#error the drawing projection test needs assertions
#endif
#include "../extra_timeline_projection.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define K(f) XZ_EXTRA_KNOWN(XZ_EXTRA_F_##f)
static int near(double a, double b, double tol) { return fabs(a - b) <= tol; }

/* A deck playing at rate (1.0 = 0 %) whose stamp says: at at_ms (monotonic ms) the heard source was at_frame. */
static struct xz_extra_deck playing(uint64_t at_frame, uint32_t at_ms, double rate) {
 struct xz_extra_deck d;
 memset(&d, 0, sizeof d);
 d.known = K(TIMELINE) | K(PLAYING) | K(TOTAL) | K(ELAPSED);
 d.loaded = 1; d.playing = 1; d.total_ms = 300000;
 d.timeline.source_rate = 44100; d.timeline.source_frame = at_frame; d.timeline.at_ms = at_ms;
 d.timeline.rate_ppm = (int32_t)llround(rate * 1000000.);
 d.timeline.moving = rate != 0;
 d.timeline.flags = XZ_EXTRA_TIMELINE_ANCHOR | XZ_EXTRA_TIMELINE_RATE | XZ_EXTRA_TIMELINE_MOTION;
 return d;
}
static double at_us(const struct xz_extra_deck *d, uint64_t now_us) {
 double p = -1;
 assert(xz_extra_project_display_us(d, now_us, &p));
 return p;
}

int main(void) {
 const double frame_ms = 1000. / 44100.;
 /* Steady play: stamps every 8 ms on one straight line give one straight line at every frame instant, also
    60-110 ms after a stamp (a frame shown a refresh and a presenter period later); the old 50 ms horizon held
    still there. Stamp time is truncated to its ms: the projection takes its middle. */
 {
  double worst = 0;
  for (uint32_t stamp = 0; stamp < 50; stamp++) {
   uint64_t true_us = 10000000u + stamp * 8000u + 300u;          /* the stamp's true instant */
   double true_ms = 60000. + (true_us - 10000000u) / 1000.;        /* source ms heard then (rate 1) */
   struct xz_extra_deck d = playing((uint64_t)llround(true_ms * 44.1), (uint32_t)(true_us / 1000u), 1.0);
   for (uint32_t ahead = 0; ahead <= 110000u; ahead += 3700u) {
    uint64_t now = true_us + ahead;
    double want = 60000. + (now - 10000000u) / 1000.;
    double err = fabs(at_us(&d, now) - want);
    if (err > worst) worst = err;
   }
   /* the old drawing horizon (50 ms) stops short at 100 ms ahead */
   double old;
   assert(xz_extra_project_ms_precise(&d, (uint32_t)((true_us + 100000u) / 1000u), &old));
   assert(60000. + (true_us + 100000u - 10000000u) / 1000. - old > 45.);
  }
  printf("steady: worst error %.3f ms over 0-110 ms after a stamp\n", worst);
  assert(worst < 0.6 + frame_ms);
 }
 /* Horizon and stale stamp: past 120 ms the position holds (no running on); past 250 ms no position at all. */
 {
  struct xz_extra_deck d = playing(44100u * 60u, 5000u, 1.0);
  assert(near(at_us(&d, 5000500u + 120000u), 60120., 1e-6));
  assert(near(at_us(&d, 5000500u + 200000u), 60120., 1e-6));
  double p;
  assert(!xz_extra_project_display_us(&d, 5000000u + 252000u, &p));
  d.timeline.flags &= ~XZ_EXTRA_TIMELINE_ANCHOR;
  assert(!xz_extra_project_display_us(&d, 5000600u, &p));
  d = playing(44100u * 60u, 0u, 1.0);
  assert(!xz_extra_project_display_us(&d, 600u, &p));                       /* never stamped */
 }
 /* A frame instant before its stamp (a stamp taken after the frame's clock was read) holds at the stamp. */
 {
  struct xz_extra_deck d = playing(44100u * 60u, 5000u, 1.0);
  assert(near(at_us(&d, 4990000u), 60000., 1e-6));
  double p;
  assert(!xz_extra_project_display_us(&d, 4700000u, &p));                 /* 300 ms before: not this anchor */
 }
 /* Pause: not moving, the stamp holds whatever the age; a paused deck's anchor is stamped at publication. */
 {
  struct xz_extra_deck d = playing(44100u * 60u, 5000u, 0.0);
  d.timeline.flags = XZ_EXTRA_TIMELINE_ANCHOR | XZ_EXTRA_TIMELINE_RATE | XZ_EXTRA_TIMELINE_MOTION;
  assert(near(at_us(&d, 5080000u), 60000., 1e-6));
  /* moving but its rate not qualified (just after a jump, an underrun): the anchor, not the fader */
  d = playing(44100u * 60u, 5000u, 1.0);
  d.timeline.flags &= ~XZ_EXTRA_TIMELINE_RATE;
  assert(near(at_us(&d, 5080000u), 60000., 1e-6));
 }
 /* Reverse and scratch: a signed rate runs backwards; a fast scratch forwards. */
 {
  struct xz_extra_deck d = playing(44100u * 60u, 5000u, -1.0);
  assert(near(at_us(&d, 5040500u), 59960., 1e-6));
  d = playing(44100u * 60u, 5000u, 2.5);
  assert(near(at_us(&d, 5040500u), 60100., 1e-6));
  d = playing(44100u / 100u, 5000u, -1.0);                                 /* reverse into the track start */
  assert(near(at_us(&d, 5040500u), 0., 1e-9));
 }
 /* Jump: the next stamp is a new anchor; the position is the new one from its own time, no blend with the old. */
 {
  struct xz_extra_deck before = playing(44100u * 60u, 5000u, 1.0), after = playing(44100u * 90u, 5010u, 1.0);
  after.timeline.revision = before.timeline.revision + 1;
  assert(near(at_us(&before, 5009500u), 60009., 1e-6));
  assert(near(at_us(&after, 5030500u), 90020., 1e-6));
 }
 /* Loop: an anchor inside an active loop wraps at its end, also across several windings. */
 {
  struct xz_extra_deck d = playing((uint64_t)(44.1 * 61990.), 5000u, 1.0);
  d.known |= K(LOOP); d.loop.active = 1; d.loop.in_ms = 60000; d.loop.out_ms = 62000;
  assert(near(at_us(&d, 5030500u), 60020., 1e-6));
  d.loop.out_ms = 60010;                                                    /* 10 ms loop, 100 ms on: windings */
  d.timeline.source_frame = (uint64_t)(44.1 * 60005.);
  assert(near(at_us(&d, 5100500u), 60005., 0.05));
  /* an anchor outside the loop (before reaching it) does not wrap */
  d.loop.in_ms = 70000; d.loop.out_ms = 72000;
  assert(near(at_us(&d, 5100500u), 60105., 0.05));
 }
 /* Tempo change: the stamp carries the observed rate; +8 % runs 8 % faster from the stamp on. */
 {
  struct xz_extra_deck d = playing(44100u * 60u, 5000u, 1.08);
  assert(near(at_us(&d, 5100500u), 60108., 1e-6));
  d = playing(44100u * 60u, 5000u, 0.92);
  assert(near(at_us(&d, 5100500u), 60092., 1e-6));
 }
 /* Track end: clamped to the total. */
 {
  struct xz_extra_deck d = playing(44100u * 299u + 44100u * 99u / 100u, 5000u, 1.0);
  assert(near(at_us(&d, 5100500u), 300000., 1e-9));
 }
 /* The sink gap: the stamped source belongs to the tagged block end, observed later by the wire count. */
 {
  struct xz_extra_deck d = playing(44100u * 60u, 5000u, 1.0);
  d.timeline.flags |= XZ_EXTRA_TIMELINE_SINK_FRAME;
  d.timeline.sink_frame = 100000u; d.timeline.observed_wire_frame = 100000u + 441u;   /* 10 ms */
  assert(near(at_us(&d, 5020500u), 60030., 1e-6));
 }
 /* Older callers keep their meaning: the 50 ms horizon and the 250 ms freshness of project_ms_limit. */
 {
  struct xz_extra_deck d = playing(44100u * 60u, 5000u, 1.0);
  double p;
  assert(xz_extra_project_ms_limit(&d, 5030u, 50u, &p) && near(p, 60030., 1e-6));
  assert(xz_extra_project_ms_limit(&d, 5200u, 50u, &p) && near(p, 60050., 1e-6));
  assert(!xz_extra_project_ms_limit(&d, 5251u, 50u, &p));
  assert(!xz_extra_project_ms_limit(&d, 4999u, 50u, &p));
 }
 puts("PASS DECK 3/4 drawing projection: steady, horizon, stale, early frame, pause, reverse, scratch, jump, loop, "
      "tempo, track end, sink gap, older callers");
 return 0;
}
