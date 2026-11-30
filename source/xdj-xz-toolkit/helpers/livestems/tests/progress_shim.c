/* SPDX-License-Identifier: MIT */
/* mods/live_progress.h as a shared library for verify_progress.py: the very code PLAY's bar runs on the unit,
   fed from what the real helper publishes. Host tests only. */
#include "../../../mods/live_progress.h"

static struct xz_live_tracker trackers[2];

int shim_step(int deck, unsigned long long now_us, unsigned generation, unsigned attempt, unsigned state, unsigned detail,
              unsigned published, unsigned pages, int usable, unsigned chunks, unsigned built, struct xz_live_progress *out)
{
 if (deck < 0 || deck > 1 || !out) return -1;
 struct xz_live_progress_in in = {now_us, generation, attempt, state, detail, published, pages, usable, chunks, built};
 xz_live_progress_step(&trackers[deck], &in, out);
 return out->stage;
}

void shim_reset(void) { for (int d = 0; d < 2; d++) xz_live_tracker_reset(&trackers[d]); }
