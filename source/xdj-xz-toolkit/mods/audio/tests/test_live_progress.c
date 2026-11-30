/* SPDX-License-Identifier: MIT */
/* live_progress.h: one deck's way toward usable live stems, as PLAY draws it.
 *
 * Checked: the bar never goes down within a job, whatever the states do (random sequences); it is full exactly
 * when the store covered the playhead; the stages a DJ reads (waiting for the other deck, queued, reading,
 * separating, arriving, usable, complete, failures); a moving bar while the amount is unknown; time left only
 * from a steady measured rate, never too short for a steady rate, gone when the rate stalls or wanders; a failure
 * and a server back is a new job; usable stays usable when the server goes afterwards.
 * 2026-11-27: the unit's own work. Words for a paused deck never on a playing one; LINING UP and BUILDING with the
 * bar moving on the store's progress toward the playhead; time left that the unit's own work never exceeds by more
 * than 10 s (a store no faster than the deck shows none).
 * 2026-11-28: a deck held for the other deck's turn at the stems server reads WAITING FOR DECK n with no time; a usable
 * deck whose store lost the playhead for 1 s is behind (stem buttons not acting) until covered again for 2 s. */
#undef NDEBUG
#include "../../live_progress.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct xz_live_tracker k;
static struct { int aligned, moving, lining; uint32_t need; int covers; uint32_t wait; } unit; /* the stream's reports for the next steps */
static struct xz_live_progress out;
static uint64_t now;

static void step(uint32_t generation, uint32_t attempt, uint32_t state, uint32_t detail, uint32_t published, uint32_t pages,
                 int usable, uint32_t chunks, uint32_t built)
{
 struct xz_live_progress_in in = {now, generation, attempt, state, detail, published, pages, usable, chunks, built,
                                  unit.aligned, unit.moving, unit.lining, unit.need, unit.covers, unit.wait};
 uint16_t before = k.generation == generation && k.attempt == attempt && !XZ_LIVE_STAGE_FAILED(k.last_stage) ? k.fill : 0;
 xz_live_progress_step(&k, &in, &out);
 if (out.stage != XZ_LIVE_STAGE_NONE && !XZ_LIVE_STAGE_FAILED(out.stage)) assert(out.fill >= before);
 assert(out.fill <= 1000);
 assert((out.fill == 1000) == (out.stage == XZ_LIVE_STAGE_USABLE || out.stage == XZ_LIVE_STAGE_COMPLETE));
 assert(!(out.indeterminate && out.fill));
 /* Words for a paused deck never on a moving one, and no time while it waits for PLAY. */
 if (unit.moving) assert(out.all_in != XZ_LIVE_ALL_IN_ON_PLAY);
 if (out.all_in == XZ_LIVE_ALL_IN_ON_PLAY) assert(out.eta_s < 0 && !unit.aligned && !unit.lining);
 const char *full, *brief;
 if (xz_live_stage_words(out.stage, out.turn_deck, out.all_in, &full, &brief) && unit.moving) assert(!strstr(full, "WHEN THE DECK PLAYS"));
 /* Behind only on a usable deck that is not whole; a held deck shows no time. */
 if (out.behind) assert(out.stage == XZ_LIVE_STAGE_USABLE);
 if (out.stage == XZ_LIVE_STAGE_WAIT_TURN) assert(out.turn_deck);
}

#define S(...) step(__VA_ARGS__)
#define DETAIL(phase, turn, percent) ((uint32_t)(phase) | (uint32_t)(turn) << 4 | (uint32_t)(percent) << 8)

static void tick(unsigned ms) { now += (uint64_t)ms * 1000u; }

static void stages(void)
{
 xz_live_tracker_reset(&k);
 now = 1000000;
 S(0, 0, XZ_LIVE_ST_IDLE, 0, 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_NONE);
 S(5, 1, XZ_LIVE_ST_NO_PROVIDER, 0, 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_NO_SERVER && !out.indeterminate && !out.fill);
 S(5, 1, XZ_LIVE_ST_ASKED, DETAIL(1, 1, 0), 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_WAIT_TURN && out.turn_deck == 1 && !out.indeterminate && !out.fill && out.eta_s < 0);
 S(5, 1, XZ_LIVE_ST_ASKED, DETAIL(2, 0, 0), 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_QUEUED && !out.indeterminate && !out.fill);
 S(5, 1, XZ_LIVE_ST_ASKED, DETAIL(3, 0, 0), 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_READING && out.indeterminate);
 S(5, 1, XZ_LIVE_ST_ASKED, 0, 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_STARTING && out.indeterminate);
 /* The server tells its share: 40 % -> 38 % of the bar. */
 S(5, 1, XZ_LIVE_ST_ASKED, DETAIL(3, 0, 41), 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_SEPARATING && !out.indeterminate && out.fill == 380);
 /* Listed with nothing counted yet: the bar keeps what it showed. */
 S(5, 1, XZ_LIVE_ST_LISTED, 0, 0, 100, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_ARRIVING && out.fill == 380 && !out.indeterminate);
 S(5, 1, XZ_LIVE_ST_RECEIVING, 0, 60, 100, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_ARRIVING && out.fill == 570);
 /* Every page at the server, store not there yet: never full. */
 S(5, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 0, 40, 10);
 assert(out.fill == 950 && out.stage == XZ_LIVE_STAGE_ARRIVING);
 S(5, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 10);
 assert(out.fill == 1000 && out.stage == XZ_LIVE_STAGE_USABLE && out.whole == 250);
 /* The store loses the playhead after a jump: still usable for this job (the buttons stay). */
 S(5, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 0, 40, 20);
 assert(out.stage == XZ_LIVE_STAGE_USABLE && out.whole == 500);
 S(5, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 0, 40, 40);
 assert(out.stage == XZ_LIVE_STAGE_COMPLETE && out.whole == 1000);
 /* The server goes after the stems were usable: they stay usable. */
 S(5, 1, XZ_LIVE_ST_LOST, 0, 100, 100, 0, 40, 40);
 assert(out.stage == XZ_LIVE_STAGE_COMPLETE);
 /* A new track: a new job from nothing. */
 S(6, 1, XZ_LIVE_ST_ASKED, 0, 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_STARTING && !out.fill && out.indeterminate);
 /* Failures read as failures; the bar's amount stays (not drawn); the server back is a new job. */
 S(6, 1, XZ_LIVE_ST_RECEIVING, 0, 30, 100, 0, 0, 0);
 assert(out.fill == 285);
 S(6, 1, XZ_LIVE_ST_LOST, 0, 30, 100, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_LOST && out.fill == 285);
 S(6, 1, XZ_LIVE_ST_ASKED, 0, 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_STARTING && !out.fill);
 S(6, 1, XZ_LIVE_ST_REFUSED, 0, 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_REFUSED);
 S(6, 1, XZ_LIVE_ST_ERROR, 0, 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_ERROR);
 /* Turned off or unloaded: nothing. */
 S(6, 1, XZ_LIVE_ST_OFF, 0, 0, 0, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_NONE);
 puts("stages: ok");
}

/* A steady server: 10 pages of 200 a second after a 3 s start. Time left appears only after 4 s of rising data,
   is never shorter than the true time to the whole track, and is within 10 s of it. */
static void steady_eta(void)
{
 xz_live_tracker_reset(&k);
 memset(&unit, 0, sizeof unit);
 unit.lining = 1; /* the track file lines the stems up meanwhile */
 now = 5000000;
 for (unsigned ms = 0; ms < 3000; ms += 100) { S(9, 1, XZ_LIVE_ST_ASKED, 0, 0, 0, 0, 0, 0); assert(out.eta_s < 0); tick(100); }
 uint64_t listed = now;
 int shown = 0, first_shown_ms = -1;
 for (;;) {
  uint32_t published = (uint32_t)((now - listed) / 100000u);
  if (published > 200) published = 200;
  int usable = published >= 120;
  S(9, 1, published ? XZ_LIVE_ST_RECEIVING : XZ_LIVE_ST_LISTED, 0, published, 200, usable, 50, usable ? 20 : 0);
  if (out.eta_s >= 0) {
   double truth = (200.0 - published) / 10.0;
   if (!(out.eta_s + 0.5 >= truth && out.eta_s <= truth + 10)) printf("eta %d truth %.1f at %u pages\n", (int)out.eta_s, truth, published);
   assert(out.eta_s + 0.5 >= truth && out.eta_s <= truth + 10);
   if (!shown) first_shown_ms = (int)((now - listed) / 1000u);
   shown++;
  }
  if (usable) { assert(out.fill == 1000 && out.eta_s < 0); break; }
  tick(100);
 }
 printf("steady: time left shown from %d ms after the first page, %d times\n", first_shown_ms, shown);
 assert(shown > 20 && first_shown_ms >= 4000);
}

/* A share that rises in bursts far apart and then stops: no time left before 4 s of rises, none once a pause runs
   past twice the rises' cadence, none after the final stall. */
static void erratic_eta(void)
{
 xz_live_tracker_reset(&k);
 memset(&unit, 0, sizeof unit);
 unit.lining = 1;
 now = 9000000;
 static const unsigned at_ms[] = {0, 500, 700, 6000, 6100, 6200, 15000, 15100};
 static const unsigned pages[] = {1, 30, 31, 32, 60, 61, 62, 110};
 unsigned i = 0;
 int shown_while_erratic = 0;
 for (unsigned ms = 0; ms < 40000; ms += 100) {
  while (i + 1 < sizeof at_ms / sizeof *at_ms && at_ms[i + 1] <= ms) i++;
  S(10, 1, XZ_LIVE_ST_RECEIVING, 0, pages[i], 200, 0, 0, 0);
  if (out.eta_s >= 0) shown_while_erratic++;
  if (ms < 4000 || (ms >= 12300 && ms < 15000) || ms > 15100 + 10100) assert(out.eta_s < 0); /* too early; stalled */
  tick(100);
 }
 printf("erratic: time left shown on %d of 400 ticks, never early or through a stall\n", shown_while_erratic);
}

/* A provider that never tells an amount (the phone as its exports read; the XZ Mods app's server before listing):
   moving bar, no time, until the pages come. */
static void no_progress(void)
{
 xz_live_tracker_reset(&k);
 now = 1;
 for (unsigned ms = 0; ms < 30000; ms += 100) {
  S(11, 1, XZ_LIVE_ST_ASKED, ms < 10000 ? 0 : DETAIL(3, 0, 1), 0, 0, 0, 0, 0);
  assert(out.indeterminate && !out.fill && out.eta_s < 0);
  tick(100);
 }
 S(11, 1, XZ_LIVE_ST_LISTED, 0, 0, 80, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_ARRIVING && out.indeterminate);
 S(11, 1, XZ_LIVE_ST_RECEIVING, 0, 2, 80, 1, 30, 2);
 assert(out.fill == 1000 && out.stage == XZ_LIVE_STAGE_USABLE);
 puts("no progress: moving bar, no time, full at usable");
}

/* Every page in: what the unit still does, in words and on the bar. */
static void unit_words(void)
{
 xz_live_tracker_reset(&k);
 memset(&unit, 0, sizeof unit);
 now = 70000000;
 const char *full, *brief;
 /* Paused, and the track file cannot line it up: the words for a paused deck. */
 S(20, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 0, 0, 0);
 assert(out.all_in == XZ_LIVE_ALL_IN_ON_PLAY && out.fill == 950 && out.eta_s < 0);
 assert(xz_live_stage_words(out.stage, 0, out.all_in, &full, &brief) == 1 && strstr(full, "LINES UP WHEN THE DECK PLAYS"));
 /* It plays (the coordinator's case, oc-real-1 005-0107.1s): never those words. */
 unit.moving = 1; tick(100);
 S(20, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 0, 0, 0);
 assert(out.all_in == XZ_LIVE_ALL_IN_LINING);
 assert(xz_live_stage_words(out.stage, 0, out.all_in, &full, &brief) == 1 && strstr(full, "LINING UP") && !strstr(full, "WHEN"));
 /* Paused again but the track file lines it up: LINING UP too. */
 unit.moving = 0; unit.lining = 1; tick(100);
 S(20, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 0, 0, 0);
 assert(out.all_in == XZ_LIVE_ALL_IN_LINING);
 /* Lined up: BUILDING, and the bar moves from 95 % with the chunks built toward the playhead. */
 unit.lining = 0; unit.aligned = 1; unit.need = 12;
 uint16_t last = 0;
 for (unsigned i = 0; i < 12; i++) {
  tick(250);
  S(20, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 0, 0, 0);
  assert(out.all_in == XZ_LIVE_ALL_IN_BUILDING && out.fill >= 950 && out.fill < 1000 && out.fill >= last);
  assert(xz_live_stage_words(out.stage, 0, out.all_in, &full, &brief) == 1 && strstr(full, "BUILDING"));
  if (i) assert(out.fill > last);
  last = out.fill;
  unit.need--;
 }
 tick(250);
 S(20, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 40);
 assert(out.stage == XZ_LIVE_STAGE_COMPLETE && out.fill == 1000);
 puts("unit words: paused words only on a still deck that cannot line up; LINING UP; BUILDING with a moving bar");
}

/* The stems server's turn and a store that falls behind the playhead (2026-11-28). */
static void turns_and_behind(void)
{
 xz_live_tracker_reset(&k);
 memset(&unit, 0, sizeof unit);
 now = 90000000;
 const char *full, *brief;
 /* Every page in, lined up and building, deck 1 has the server first: WAITING FOR DECK 1, no bar, no time. */
 unit.aligned = 1; unit.moving = 1; unit.need = 12;
 S(30, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_ARRIVING && out.all_in == XZ_LIVE_ALL_IN_BUILDING);
 uint16_t fill = out.fill;
 unit.wait = 1;
 for (unsigned i = 0; i < 20; i++) {
  tick(250);
  unit.need++; /* the playhead runs on, nothing builds */
  S(30, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 0, 0, 0);
  assert(out.stage == XZ_LIVE_STAGE_WAIT_TURN && out.turn_deck == 1 && out.eta_s < 0 && out.fill >= fill && !out.all_in);
 }
 assert(xz_live_stage_words(out.stage, out.turn_deck, out.all_in, &full, &brief) == 1 && !strcmp(full, "WAITING FOR DECK %u"));
 /* Its turn: BUILDING again, the bar where it was. */
 unit.wait = 0;
 tick(250);
 S(30, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 0, 0, 0);
 assert(out.stage == XZ_LIVE_STAGE_ARRIVING && out.all_in == XZ_LIVE_ALL_IN_BUILDING && out.fill >= fill);
 /* Pages still arriving at the server and held: WAITING too, no time from the server's rate. */
 xz_live_tracker_reset(&k);
 unit.wait = 2;
 for (unsigned i = 0; i < 20; i++) { tick(1000); S(31, 1, XZ_LIVE_ST_RECEIVING, 0, 5 * i, 100, 0, 0, 0); }
 assert(out.stage == XZ_LIVE_STAGE_WAIT_TURN && out.turn_deck == 2 && out.eta_s < 0 && out.fill > 0);
 /* Usable and covering: stem buttons, not behind. */
 xz_live_tracker_reset(&k);
 unit.wait = 0; unit.need = 0; unit.covers = 1;
 S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 10);
 assert(out.stage == XZ_LIVE_STAGE_USABLE && !out.behind);
 /* The playhead overtakes the store: behind after 1 s in a row, not before; a short gap does not count. */
 unit.covers = 0;
 tick(500); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 10);
 assert(!out.behind);
 unit.covers = 1;
 tick(100); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 10);
 unit.covers = 0;
 tick(100); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 10);
 tick(900); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 10);
 assert(!out.behind && out.stage == XZ_LIVE_STAGE_USABLE);
 tick(100); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 10);
 assert(out.behind && out.stage == XZ_LIVE_STAGE_USABLE && out.turn_deck == 0 && out.fill == 1000);
 /* Held for deck 2 meanwhile: the buttons say WAIT D2. */
 unit.wait = 2;
 tick(100); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 10);
 assert(out.behind && out.turn_deck == 2 && out.stage == XZ_LIVE_STAGE_USABLE);
 /* Covered again: still behind for 2 s in a row, then not. */
 unit.wait = 0; unit.covers = 1;
 tick(100); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 20);
 tick(1800); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 20);
 tick(100); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 20);
 assert(out.behind);
 tick(100); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 20);
 assert(!out.behind && out.turn_deck == 0);
 /* A whole track is never behind. */
 unit.covers = 0;
 tick(3000); S(32, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, 1, 40, 40);
 assert(out.stage == XZ_LIVE_STAGE_COMPLETE && !out.behind);
 memset(&unit, 0, sizeof unit);
 puts("turns and behind: WAITING FOR DECK n while held (no time, bar kept); behind after 1 s uncovered, back after 2 s covered");
}

/* Time left against the unit's real work: a store built at random speeds (0.5 to 15 chunks a second) under a deck
   paused or playing (2.7 chunks a second, as at 44.1 kHz), 12 chunks to build before the playhead, every page in.
   Usable when nothing is missing. Any time shown must not be exceeded by more than 10 s; a store no faster than the
   deck never gets there and must show none. */
static void unit_eta(void)
{
 srand(11);
 unsigned shown_jobs = 0, never_jobs = 0;
 for (unsigned job = 0; job < 400; job++) {
  xz_live_tracker_reset(&k);
  memset(&unit, 0, sizeof unit);
  now = 100000000;
  double build = 0.5 + (rand() % 1450) / 100.0, deck = rand() % 2 ? 2.7 : 0.0, need = 12;
  unit.aligned = 1; unit.moving = deck > 0;
  struct { uint64_t at; int eta; } shown[1200];
  unsigned n = 0;
  uint64_t usable_at = 0;
  for (unsigned i = 0; i < 1200 && !usable_at; i++) { /* 120 s */
   unit.need = (uint32_t)ceil(need);
   S(30 + job, 1, XZ_LIVE_ST_COMPLETE, 0, 100, 100, need <= 0, 40, 10);
   if (need <= 0) { usable_at = now; break; }
   if (out.eta_s >= 0) { shown[n].at = now; shown[n].eta = out.eta_s; n++; }
   tick(100);
   need += (deck - build) * 0.1;
   if (need > 12) need = 12;
  }
  for (unsigned i = 0; i < n; i++) {
   double late = usable_at ? (double)(usable_at - shown[i].at) / 1e6 - shown[i].eta : 1e9;
   if (late > 10) printf("job %u: build %.2f deck %.1f: %d s shown, usable %.1f s later\n", job, build, deck, shown[i].eta,
                         usable_at ? (double)(usable_at - shown[i].at) / 1e6 : -1.0);
   assert(late <= 10);
  }
  shown_jobs += n > 0;
  never_jobs += !usable_at;
 }
 printf("unit time left: 400 jobs, time shown in %u, %u never usable (store no faster than the deck) and none of those showed a time\n",
        shown_jobs, never_jobs);
}

static void fuzz(void)
{
 srand(7);
 for (unsigned job = 0; job < 2000; job++) {
  xz_live_tracker_reset(&k);
  uint32_t generation = 1 + job % 3, attempt = 1 + rand() % 2;
  for (unsigned i = 0; i < 300; i++) {
   tick(50 + rand() % 400);
   uint32_t state = (uint32_t)(rand() % 11), pages = (uint32_t)(rand() % 3 ? 100 : 0);
   uint32_t detail = (uint32_t)(rand() % 4) | (uint32_t)(rand() % 3) << 4 | (uint32_t)(rand() % 102) << 8;
   if (rand() % 50 == 0) { generation++; }
   unit.aligned = rand() % 2; unit.moving = rand() % 2; unit.lining = rand() % 2; unit.need = (uint32_t)(rand() % 20);
   unit.covers = rand() % 2; unit.wait = (uint32_t)(rand() % 4 ? 0 : 1 + rand() % 2);
   S(generation, attempt, state, detail, (uint32_t)(rand() % 120), pages, rand() % 20 == 0, 40, (uint32_t)(rand() % 41));
  }
 }
 memset(&unit, 0, sizeof unit);
 puts("fuzz: 600000 steps, the bar never went down within a job, full only when usable, no paused words on a moving deck");
}

int main(void)
{
 setvbuf(stdout, NULL, _IONBF, 0);
 stages();
 steady_eta();
 erratic_eta();
 no_progress();
 unit_words();
 turns_and_behind();
 unit_eta();
 fuzz();
 puts("PASS live progress");
 return 0;
}
