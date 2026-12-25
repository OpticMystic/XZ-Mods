#ifndef XZ_PRESENT_ADMIT_H
#define XZ_PRESENT_ADMIT_H
#include <stdint.h>
/* Late admission (xz_directfb_hook.c presenter_wait): a frame finished after its blank may still be copied into the
 * live scan-out for that refresh. The scan-out is one buffer, read by the panel top to bottom, so a copy that starts
 * after the beam has begun is overtaken by the beam partway down: every row above the crossing shows the previous
 * frame for that refresh, every row below the new one. On PLAY the deck lanes are stacked (MODERN: rows 27-335), so a
 * crossing among them shows an upper deck one frame behind a lower one for one refresh: the owner's "one deck out of
 * sync with the other for that frame jump" (2026-11-28; 6 ms admitted crossings down to row ~168, between DECK 1 and
 * DECK 2). Admission is only safe while the crossing stays above the first lane.
 *
 * Panel (measured 2026-11-14, cadence work): 525 lines a refresh at 61.58 Hz, 30.93 us a line, 45 blank lines, so
 * the beam reaches row 0 1392 us after the blank the vsync waiter reports. The copy writes 480 rows in about 1650 us
 * (PRESENT_BUDGET copy_total/copy_samples on r161), 3.44 us a row. */
#define XZ_PANEL_LINE_NS 30930u
#define XZ_PANEL_BLANK_US 1392u
#define XZ_PANEL_COPY_ROW_NS 3440u
#define XZ_PANEL_ROWS 480u
/* The first row of the PLAY lanes (MODERN's top bar is rows 0-26); a crossing must stay above it. */
#define XZ_PRESENT_SAFE_ROWS 27u
/* Time from the admission decision to the copy's first row (overlay checks, a preemption): kept as margin. */
#define XZ_PRESENT_ADMIT_SLACK_US 300u
/* The row where a copy starting `start_us` after the blank is overtaken by the beam: -1 when the copy starts ahead of
 * the beam (no tear), XZ_PANEL_ROWS when it never catches up (the whole refresh shows the previous frame: no tear). */
static inline int32_t xz_present_tear_row(uint32_t start_us) {
    if (start_us <= XZ_PANEL_BLANK_US) return -1;
    uint64_t row = (uint64_t)(start_us - XZ_PANEL_BLANK_US) * 1000u / (XZ_PANEL_LINE_NS - XZ_PANEL_COPY_ROW_NS);
    return row >= XZ_PANEL_ROWS ? (int32_t)XZ_PANEL_ROWS : (int32_t)row;
}
/* presenter_wait's rule: copy a frame for the newest blank, `blank_age_us` after it, while the window allows. */
static inline int xz_present_admit_late(uint64_t blank_age_us, uint32_t limit_us) {
    return limit_us && blank_age_us <= limit_us;
}
#define XZ_PRESENT_TEAR_ROW_CONST(us) ((us) <= XZ_PANEL_BLANK_US ? 0u : \
    ((us) - XZ_PANEL_BLANK_US) * 1000u / (XZ_PANEL_LINE_NS - XZ_PANEL_COPY_ROW_NS))
/* The default window: 1500 us, crossing at most at row (1500 + 300 - 1392) / 27.49 = 14. It was 6000 us (0.6.0,
 * r4 of the cadence work), which cut missed refreshes by a third but tore the lanes; a frame later than the window
 * now waits for the next blank and shows whole, one refresh later. /dev/shm/xz-present-late-us still sets it. */
#ifndef XZ_PRESENT_LATE_DEFAULT_US
#define XZ_PRESENT_LATE_DEFAULT_US 1500u
#endif
_Static_assert(XZ_PRESENT_TEAR_ROW_CONST(XZ_PRESENT_LATE_DEFAULT_US + XZ_PRESENT_ADMIT_SLACK_US) < XZ_PRESENT_SAFE_ROWS,
               "late admission window would tear the PLAY lanes");

/* Crystal-phase-locked vsync flywheel (xz_directfb_hook.c presenter_wait):
 * On the XDJ-XZ (i.MX6 Linux 3.0.101 mxc_ipuv3_fb), MXCFB_WAIT_FOR_VSYNC occasionally misses 1-6 consecutive
 * IPUv3 interrupts (32.48 / 48.72 / 64.96 / 113.70 ms) even with zero other /dev/fb0 ioctls and zero nanosleep
 * jitter, while the panel hardware keeps scanning at a crystal-locked 16,240 us cadence (+-45 us measured
 * across up to 7 blanks). Once VSYNC_LOCKED has locked the exact period (Q8 fixed point) and hardware blank
 * phase, presenter_wait() bounds its wait to expected_blank + XZ_VSYNC_FLYWHEEL_GRACE_US (450 us): hardware
 * IRQs arriving normally wake first (~99.5% of frames), while missed IRQs bridge cleanly inside vertical
 * blanking (450 + 300 = 750 us < 1392 us blanking, zero tearing). */
#define XZ_VSYNC_FLYWHEEL_GRACE_US 450u
#define XZ_VSYNC_FLYWHEEL_MAX 12u
_Static_assert(XZ_PRESENT_TEAR_ROW_CONST(XZ_VSYNC_FLYWHEEL_GRACE_US + XZ_PRESENT_ADMIT_SLACK_US) == 0u,
               "flywheel grace + slack must stay inside vertical blanking");

static inline uint32_t xz_vsync_period_step_q8(uint32_t period_q8, uint64_t dt_us) {
    if (dt_us < 12000u || dt_us > 22000u) return period_q8;
    if (!period_q8) return (uint32_t)(dt_us << 8);
    return (uint32_t)(((uint64_t)period_q8 * 63u + (dt_us << 8) + 32u) >> 6);
}
static inline uint64_t xz_vsync_period_from_q8(uint32_t period_q8) {
    uint64_t us = period_q8 ? (uint64_t)((period_q8 + 128u) >> 8) : 16240u;
    return (us >= 12000u && us <= 22000u) ? us : 16240u;
}
/* True when a hardware blank at hw_blank_us corresponds to a refresh the flywheel already presented at
 * last_logical_us (within half a period), so it re-anchors phase without presenting the same refresh twice. */
static inline int xz_vsync_blank_already_presented(uint64_t hw_blank_us, uint64_t last_logical_us, uint64_t period_us) {
    if (!last_logical_us || period_us < 12000u) return 0;
    if (hw_blank_us <= last_logical_us) return 1;
    return (hw_blank_us - last_logical_us) < (period_us / 2u);
}
/* Plans the next crystal-locked blank from anchor_us. If that blank passed its grace instant but is still
 * within late_limit_us (above PLAY lanes), sets *admit_now = 1 and returns that blank; otherwise sets
 * *admit_now = 0 and returns the next future blank whose wake deadline is expected_us + grace_us (> now_us). */
static inline uint64_t xz_vsync_flywheel_plan(uint64_t anchor_us, uint64_t period_us, uint64_t now_us,
                                              uint32_t late_limit_us, uint32_t grace_us, int *admit_now) {
    *admit_now = 0;
    if (!anchor_us || period_us < 12000u || period_us > 22000u) return 0;
    if (now_us + 250000u < anchor_us || (now_us > anchor_us && now_us - anchor_us > 1000000u)) return 0;
    uint64_t next = anchor_us + period_us;
    while (now_us >= next + grace_us) {
        if (xz_present_admit_late(now_us - next, late_limit_us)) {
            *admit_now = 1;
            return next;
        }
        next += period_us;
    }
    return next;
}
/* Display background threads (vsync_waiter at FIFO 27 and framebuffer_presenter at FIFO 26 on CPU 1)
 * must quiesce while Classic owns the screen (overlay inactive and async pipeline idle) so they never
 * contend on kernel fb_info->lock or preempt Classic's RR 24 gui_task during stock flips. */
static inline int xz_display_threads_quiesce(int overlay_active, int dp_active) {
    return !overlay_active && !dp_active;
}
/* O(1) projection of the next blank strictly after now_us from anchor last_us (avoids long loops
 * after returning from a quiesced Classic session). */
static inline uint64_t xz_next_present_project(uint64_t last_us, uint64_t now_us, uint64_t period_us,
                                               uint32_t *seq_io) {
    if (!last_us || period_us < 12000u || period_us > 22000u) return last_us;
    if (last_us > now_us) return last_us;
    uint64_t steps = (now_us - last_us) / period_us + 1u;
    if (seq_io) *seq_io += (uint32_t)steps;
    return last_us + steps * period_us;
}
#endif
