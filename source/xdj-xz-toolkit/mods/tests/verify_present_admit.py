"""Late admission must never tear the PLAY lanes (owner 2026-11-28: "one deck out of sync with the other for that
frame jump"). Compiles vendor/tools/xz_runtime/xz_present_admit.h, the rule presenter_wait() uses, against the panel
model in the same header, and checks the hook really uses it.

  python verify_present_admit.py --zig ZIG [--out DIR]
Checks: every blank age the default window admits (plus the admission slack) is overtaken by the beam above row 27;
the 0.6.0 window (6000 us) admitted ages whose crossing falls among the lanes, down into DECK 1's (DECK 3 rows 27-103,
DECK 1 104-180, DECK 2 181-257: DECK 1 a frame behind DECK 2, the reported case) so the check would have failed
there; no window means no admission; the hook calls xz_present_admit_late and no longer defines its own default."""
from pathlib import Path
import argparse
import subprocess
import tempfile

ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument("--zig", required=True)
ap.add_argument("--out")
a = ap.parse_args()
root = Path(__file__).resolve().parents[2]
runtime = root / "vendor/tools/xz_runtime"
hook = (runtime / "xz_directfb_hook.c").read_text(encoding="utf-8")
assert "xz_present_admit_late(blank_age, late_limit)" in hook, "presenter_wait does not use the shared admission rule"
assert "#define XZ_PRESENT_LATE_DEFAULT_US" not in hook, "the hook defines its own late window again"
assert '#include "xz_present_admit.h"' in hook
assert "xz_display_threads_quiesce(" in hook, "display threads do not quiesce cleanly in Classic mode"
assert "xz_next_present_project(" in hook, "next_present does not use O(1) projection"
assert "stock_flipped_ms" in hook and "XZ_STOCK_BREATH_FLIP_MS" in hook, "xz_stock_breath still sleeps on gui_task in Classic mode"
assert "xz_wake_wait(&overlay_wake" in hook, "framebuffer_presenter does not sleep lock-free in Classic mode"

test = r'''
#include <assert.h>
#include <stdio.h>
#include "xz_present_admit.h"
#ifdef NDEBUG
#error assertions required
#endif
static int admitted_rows(uint32_t limit, int32_t *lowest) {
    int any = 0; *lowest = -1;
    for (uint32_t age = 0; age <= 13000; age += 10) {
        if (!xz_present_admit_late(age, limit)) continue;
        int32_t row = xz_present_tear_row(age + XZ_PRESENT_ADMIT_SLACK_US);
        if (row > *lowest) *lowest = row;
        any = 1;
    }
    return any;
}
int main(void) {
    int32_t lowest;
    /* The panel model: no crossing before the beam starts, rows grow with lateness, capped at the panel. */
    assert(xz_present_tear_row(0) == -1 && xz_present_tear_row(XZ_PANEL_BLANK_US) == -1);
    assert(xz_present_tear_row(XZ_PANEL_BLANK_US + 2749) == 100);
    assert(xz_present_tear_row(40000) == (int32_t)XZ_PANEL_ROWS);
    /* The default window keeps every admitted crossing in the top bar. */
    assert(admitted_rows(XZ_PRESENT_LATE_DEFAULT_US, &lowest) && lowest < (int32_t)XZ_PRESENT_SAFE_ROWS);
    printf("default window %u us: lowest crossing row %d (lanes start at %u)\n", XZ_PRESENT_LATE_DEFAULT_US, lowest, XZ_PRESENT_SAFE_ROWS);
    /* The 0.6.0 window: admitted crossings reach into DECK 1's lane (DECK 1 drawn a frame behind DECK 2 below it). */
    assert(admitted_rows(6000, &lowest) && lowest >= 104 && lowest < 181);
    printf("0.6.0 window 6000 us: lowest crossing row %d (DECK 3 lane 27-103, DECK 1 104-180, DECK 2 181-257)\n", lowest);
    assert(xz_present_tear_row(4400 + XZ_PRESENT_ADMIT_SLACK_US) >= 104); /* 4.4 ms admissions measured 2026-11-14 */
    /* No window, no late copy. */
    assert(!admitted_rows(0, &lowest));
    assert(!xz_present_admit_late(1, 0) && xz_present_admit_late(1500, 1500) && !xz_present_admit_late(1501, 1500));
    /* Flywheel Q8 period tracker: converges sub-microsecond and ignores missed-blank jumps. */
    uint32_t pq8 = 0;
    for (int i = 0; i < 64; i++) pq8 = xz_vsync_period_step_q8(pq8, (i & 1) ? 16240u : 16241u);
    assert(xz_vsync_period_from_q8(pq8) == 16240u || xz_vsync_period_from_q8(pq8) == 16241u);
    uint32_t before_jump = pq8;
    assert(xz_vsync_period_step_q8(pq8, 48720u) == before_jump);
    assert(xz_vsync_period_step_q8(pq8, 4000u) == before_jump);
    /* Flywheel duplicate-IRQ absorption: late IRQ for the already-bridged blank absorbs; next blank does not. */
    assert(xz_vsync_blank_already_presented(16240u + 500u, 16240u, 16240u));
    assert(xz_vsync_blank_already_presented(16240u, 16240u, 16240u));
    assert(!xz_vsync_blank_already_presented(32480u, 16240u, 16240u));
    /* Flywheel planner: normal future blank, safe late admission above lanes, and skip when past late window. */
    int admit = 0;
    assert(xz_vsync_flywheel_plan(100000u, 16240u, 108500u, 1500u, XZ_VSYNC_FLYWHEEL_GRACE_US, &admit) == 116240u && !admit);
    assert(xz_vsync_flywheel_plan(100000u, 16240u, 116240u + 600u, 1500u, XZ_VSYNC_FLYWHEEL_GRACE_US, &admit) == 116240u && admit);
    assert(xz_vsync_flywheel_plan(100000u, 16240u, 116240u + 2000u, 1500u, XZ_VSYNC_FLYWHEEL_GRACE_US, &admit) == 132480u && !admit);
    /* Wall-clock jump disables flywheel safely. */
    assert(xz_vsync_flywheel_plan(1000000u, 16240u, 500000u, 1500u, XZ_VSYNC_FLYWHEEL_GRACE_US, &admit) == 0u && !admit);
    assert(xz_vsync_flywheel_plan(1000000u, 16240u, 3000000u, 1500u, XZ_VSYNC_FLYWHEEL_GRACE_US, &admit) == 0u && !admit);
    /* Flywheel grace + admission slack stays strictly inside vertical blanking (row -1, zero tearing). */
    assert(xz_present_tear_row(XZ_VSYNC_FLYWHEEL_GRACE_US + XZ_PRESENT_ADMIT_SLACK_US) == -1);
    /* Classic-mode display thread quiesce rule: quiesce only when neither overlay nor pipeline is active. */
    assert(xz_display_threads_quiesce(0, 0) == 1);
    assert(xz_display_threads_quiesce(1, 0) == 0);
    assert(xz_display_threads_quiesce(0, 1) == 0);
    assert(xz_display_threads_quiesce(1, 1) == 0);
    /* O(1) next-present projection: works identically for 1 frame and after a 1-hour Classic stay. */
    uint32_t seq = 10;
    uint64_t p1 = xz_next_present_project(1000000ULL, 1005000ULL, 16240u, &seq);
    assert(p1 == 1016240ULL && seq == 11);
    seq = 10;
    uint64_t hour_later = 1000000ULL + 3600ULL * 1000000ULL;
    uint64_t p_hour = xz_next_present_project(1000000ULL, hour_later, 16240u, &seq);
    assert(p_hour > hour_later && p_hour - hour_later <= 16240ULL && seq == 10u + (uint32_t)((p_hour - 1000000ULL) / 16240ULL));
    seq = 5;
    assert(xz_next_present_project(0, hour_later, 16240u, &seq) == 0 && seq == 5);
    assert(xz_next_present_project(1000000ULL, 900000ULL, 16240u, &seq) == 1000000ULL && seq == 5);
    puts("PASS present admission + vsync flywheel + Classic quiesce + O(1) next-present projection");
    return 0;
}
'''
out = Path(a.out) if a.out else Path(tempfile.mkdtemp(prefix="present-admit-"))
out.mkdir(parents=True, exist_ok=True)
(out / "test_present_admit.c").write_text(test, encoding="utf-8")
exe = out / "test_present_admit.exe"
subprocess.run([str(Path(a.zig).resolve()), "cc", "-O2", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-std=c11",
                "-I", str(runtime), str(out / "test_present_admit.c"), "-o", str(exe)], check=True)
subprocess.run([str(exe)], check=True)
print("PASS verify_present_admit")
