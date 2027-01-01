#ifndef XZ_CLASSIC_PACE_H
#define XZ_CLASSIC_PACE_H
/* How stock's own CLASSIC frames fit the panel, for the statistics line.
 *
 * Firmware 1.26 (gui_task -> ui_com_draw -> DS_HW_UpdateScreen) draws one frame a turn: it draws, composes, sleeps
 * until 16 ms after the last flip returned, then flips the whole surface with DSFLIP_WAITFORSYNC, which waits for the
 * next blank and copies 768 KB. Those 16 ms start after a blank and the copy, so stock never makes the next blank
 * (16.24 ms) but the one after: 30.8 frames a second is its rate, and a frame whose work does not fit in about 28 ms
 * waits for a third or fourth blank: 20.5, 15.4, 12.3 a second. There is nothing in between, so a few milliseconds
 * of the mods' decide a whole step. */
#include <stdint.h>
#include "../../../mods/clock_compat.h"
#define XZ_PACE_BLANK_US 16240u
struct xz_classic_pace {
    uint64_t left_us, left_cpu;   /* when the last flip returned; 0 none (another screen was up) */
    uint32_t frames[4];           /* frames of up to 2, of 3, of 4 and of 5 or more blanks, flip to flip */
    uint32_t work_us, work_max_us; /* from a flip's return to the next flip: stock's drawing, the mods' lanes in it, its sleep */
    uint32_t cpu_us;              /* the processor time of it: the rest is sleep, waits and being preempted */
};
static inline uint64_t xz_pace_thread_us(void) {
#ifdef CLOCK_THREAD_CPUTIME_ID
    struct timespec t;
    if (!xz_clock_gettime_compat(CLOCK_THREAD_CPUTIME_ID, &t)) return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
#endif
    return 0;
}
static inline void xz_pace_enter(struct xz_classic_pace *p, uint64_t now, uint64_t cpu) {
    if (!p->left_us || now < p->left_us || now - p->left_us >= 1000000u) return;
    uint32_t took = (uint32_t)(now - p->left_us);
    p->work_us += took;
    if (took > p->work_max_us) p->work_max_us = took;
    if (cpu >= p->left_cpu && cpu - p->left_cpu <= took + 1000u) p->cpu_us += (uint32_t)(cpu - p->left_cpu);
}
static inline void xz_pace_leave(struct xz_classic_pace *p, uint64_t now, uint64_t cpu) {
    if (p->left_us && now > p->left_us && now - p->left_us < 1000000u) {
        unsigned blanks = (unsigned)((now - p->left_us + XZ_PACE_BLANK_US / 2u) / XZ_PACE_BLANK_US);
        p->frames[blanks <= 2u ? 0 : blanks >= 5u ? 3 : blanks - 2u] += 1u;
    }
    p->left_us = now;
    p->left_cpu = cpu;
}
static inline void xz_pace_window(struct xz_classic_pace *p) {
    p->frames[0] = p->frames[1] = p->frames[2] = p->frames[3] = 0;
    p->work_us = p->work_max_us = p->cpu_us = 0;
}
#endif
