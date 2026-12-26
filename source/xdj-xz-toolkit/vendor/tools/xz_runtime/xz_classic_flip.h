#ifndef XZ_CLASSIC_FLIP_H
#define XZ_CLASSIC_FLIP_H
#include <stdint.h>
#include "mods_bridge.h"
/* CLASSIC's primary Flip (xz_directfb_hook.c classic_primary_flip): which pixels each stock flip publishes.
 *
 * Stock draws into one persistent back buffer and publishes only what it changed: Flip(region) copies that region
 * to the front buffer, several times a frame (waveform, time, meters). The mods paint their controls into the same
 * back buffer. Until 2026-12 every such flip was promoted to the whole 800x480 surface with DSFLIP_WAITFORSYNC
 * because a control might lie outside the region. DSFLIP_WAITFORSYNC blocks the stock interface thread until the
 * next blank, so n flips a frame took n refreshes: 3 to 5 flips made a 61.6 Hz screen run at 12 to 20.
 *
 * What firmware 1.26 does (read from its code on 2026-12-26; the paragraph above and the partial-flip rules below
 * were written from an assumption): its only Flip on this surface is DS_HW_UpdateScreen's, once a frame, for the whole
 * surface with DSFLIP_WAITFORSYNC. DirectFB runs without hardware there and keeps the back buffer in system memory
 * (DLBM_BACKSYSTEM), so that flip waits for the blank and copies all of it; the back buffer never moves. Every stock
 * frame therefore paints the controls once, the four-deck band with them, and none of the region rules is reached:
 * classic_whole counts every flip, classic_hidden stays 0/0. They stay for a stock player that does flip regions.
 * What a frame may cost, and what a frame that costs more loses: xz_classic_pace.h. What stock need not copy under
 * the band: xz_classic_compose.h.
 *
 * The rules, all on the stock interface thread:
 *  - The stock region is flipped with the stock flags. Nothing here waits for a blank in the steady state.
 *  - A region touching a rectangle the mods painted last time is repainted first: stock may have drawn over it.
 *  - Any other region is flipped untouched (no surface lock, no paint) until the paint is old: IDLE while nobody
 *    touches the panel, PERIOD for ACTIVE after a touch. A paint locks the surface for the CPU, renders the
 *    controls from a refreshed model and copies them with flips of their own, all on the stock interface thread
 *    inside a stock Flip. At PERIOD that fell on every second waveform frame, which the unmodded player never
 *    pays; the controls' own content (REC time, metrics, a notice, the key readout) moves far slower than that.
 *  - After a paint, painted rectangles outside the stock region are copied on their own (BLIT, no wait). Large
 *    ones (the four-deck mixer) at most once a PERIOD, unless the set of rectangles changed.
 *  - The first flip after MODERN, MODS or VJ content was on the panel publishes the whole surface once.
 *  - A rectangle the mods own (xz_mods_overlay_owned_v1: the four-deck band and side column, a DECK 3/4 half) is
 *    painted whole on every paint, over stock's deck panels, which stock goes on drawing underneath: both time
 *    counters every frame. Until 2026-12-26 each of those flips counted as "touching a control" and repainted every
 *    control first: two or more full paints in every 16 ms frame with four decks (120 a second in
 *    tests/test_classic_flip.c, against 10 with two), each with its surface lock, model reads and patches. Such a
 *    flip shows nothing of stock's, so it is dropped: no paint, no copy. The owned rectangles are repainted and
 *    copied every OWNED period instead, which is how often they reached the panel before. */
#define XZ_CLASSIC_FLIP_PERIOD_MS 33u
#define XZ_CLASSIC_FLIP_IDLE_MS 100u   /* unasked repaints while the panel is not touched */
#define XZ_CLASSIC_FLIP_ACTIVE_MS 500u /* after a touch event the controls repaint at PERIOD: press feedback */
#define XZ_CLASSIC_FLIP_OWNED_MS 33u   /* while the mods own a rectangle: its clocks and playheads move every frame */
#define XZ_CLASSIC_FLIP_SMALL_PIXELS 16384 /* the top band (800x18) and each key box: always copied */
#define XZ_CLASSIC_SURFACE_W 800
#define XZ_CLASSIC_SURFACE_H 480

struct xz_classic_flip {
    struct xz_mods_rect rect[XZ_MODS_OVERLAY_RECTS];
    struct xz_mods_rect retired[XZ_MODS_OVERLAY_RECTS];
    int count;               /* rectangles of the last paint; -1 unknown */
    int retired_count;       /* unblitted rectangles dropped by the latest paint: copy once to clear ghosts */
    uint32_t unblitted;      /* bit i: rect[i] has painted/restored pixels not yet blitted to front */
    uint32_t owned;          /* bit i: rect[i] is the mods' alone, painted whole by the last paint */
    int painted;             /* the last attempt painted and nothing invalidated it since */
    int publish_all;         /* large rectangles must be copied with the next paint */
    uint32_t painted_ms, published_ms;
};

static inline int xz_rect_valid(const struct xz_mods_rect *r) { return r->x1 <= r->x2 && r->y1 <= r->y2; }
static inline int xz_rect_clamp(struct xz_mods_rect *r) {
    if (!r || !xz_rect_valid(r)) return 0;
    if (r->x2 < 0 || r->y2 < 0 || r->x1 >= XZ_CLASSIC_SURFACE_W || r->y1 >= XZ_CLASSIC_SURFACE_H) return 0;
    if (r->x1 < 0) r->x1 = 0;
    if (r->y1 < 0) r->y1 = 0;
    if (r->x2 >= XZ_CLASSIC_SURFACE_W) r->x2 = XZ_CLASSIC_SURFACE_W - 1;
    if (r->y2 >= XZ_CLASSIC_SURFACE_H) r->y2 = XZ_CLASSIC_SURFACE_H - 1;
    return 1;
}
static inline int xz_rect_meets(const struct xz_mods_rect *a, const struct xz_mods_rect *b) {
    return a->x1 <= b->x2 && b->x1 <= a->x2 && a->y1 <= b->y2 && b->y1 <= a->y2;
}
static inline int xz_rect_holds(const struct xz_mods_rect *outer, const struct xz_mods_rect *inner) {
    return outer->x1 <= inner->x1 && outer->y1 <= inner->y1 && outer->x2 >= inner->x2 && outer->y2 >= inner->y2;
}
static inline int64_t xz_rect_pixels(const struct xz_mods_rect *r) {
    struct xz_mods_rect c;
    if (!r) return 0;
    c = *r;
    if (!xz_rect_clamp(&c)) return 0;
    return ((int64_t)c.x2 - (int64_t)c.x1 + 1) * ((int64_t)c.y2 - (int64_t)c.y1 + 1);
}
/* While the mods draw stem rows or DECK 3/4 lanes into the stock waveform window, a stock region touching that
 * window covers all of it, whatever part of it stock meant to publish. 1 when the region grew. */
static inline int xz_classic_flip_grow(struct xz_mods_rect *region, const struct xz_mods_rect *wave) {
    struct xz_mods_rect r, w;
    if (!region || !wave) return 0;
    r = *region;
    w = *wave;
    if (!xz_rect_clamp(&r) || !xz_rect_clamp(&w) || !xz_rect_meets(&r, &w) || xz_rect_holds(&r, &w)) return 0;
    if (w.x1 < r.x1) r.x1 = w.x1;
    if (w.y1 < r.y1) r.y1 = w.y1;
    if (w.x2 > r.x2) r.x2 = w.x2;
    if (w.y2 > r.y2) r.y2 = w.y2;
    *region = r;
    return 1;
}
/* How old a paint may grow before a flip that touches no control repaints. input_ms: the last touch event, 0 none. */
static inline uint32_t xz_classic_flip_period(uint32_t now_ms, uint32_t input_ms) {
    return input_ms && (uint32_t)(now_ms - input_ms) < XZ_CLASSIC_FLIP_ACTIVE_MS ? XZ_CLASSIC_FLIP_PERIOD_MS
                                                                                 : XZ_CLASSIC_FLIP_IDLE_MS;
}
/* Does this region (NULL: the whole surface) reach a rectangle the mods painted? Unknown rectangles: yes. */
static inline int xz_classic_flip_touches(const struct xz_classic_flip *s, const struct xz_mods_rect *region) {
    if (!region || !xz_rect_valid(region) || s->count < 0) return 1;
    for (int i = 0; i < s->count; ++i) if (xz_rect_meets(region, &s->rect[i])) return 1;
    return 0;
}
/* Must the mods paint before this region (NULL: the whole surface) reaches the panel? period_ms: xz_classic_flip_period. */
static inline int xz_classic_flip_paints(const struct xz_classic_flip *s, const struct xz_mods_rect *region,
                                         uint32_t now_ms, uint32_t period_ms) {
    if (!s->painted || s->retired_count > 0 || xz_classic_flip_touches(s, region)) return 1;
    return (uint32_t)(now_ms - s->painted_ms) >= period_ms; /* a clock step back repaints too */
}
/* The paint attempt's result. count < 0: painted, extent unknown. A failed attempt (busy, a stock window) keeps the
 * old rectangles and tries again on the next flip, which then publishes everything the mods paint. */
static inline void xz_classic_flip_paint_done(struct xz_classic_flip *s, int drawn, const struct xz_mods_rect *rect,
                                              int count, uint32_t now_ms) {
    s->owned = 0; /* xz_classic_flip_own names them again after a paint whose rectangles are known */
    if (!drawn) { s->painted = 0; s->publish_all = 1; return; }
    if (count < 0 || count > XZ_MODS_OVERLAY_RECTS || (count > 0 && !rect)) {
        s->count = -1;
        s->retired_count = 0;
        s->unblitted = 0;
        s->publish_all = 1;
        s->painted = 1;
        s->painted_ms = now_ms;
        return;
    }
    struct xz_mods_rect clean[XZ_MODS_OVERLAY_RECTS];
    int clean_count = 0;
    for (int i = 0; i < count; ++i) {
        struct xz_mods_rect r = rect[i];
        if (!xz_rect_clamp(&r)) continue;
        clean[clean_count++] = r;
    }
    /* Any previously painted rectangle that was not yet blitted to the front buffer and has now dropped out of
     * the active set (e.g. a large picker or four-deck band that closed inside PERIOD) must still be blitted once
     * so stale pixels cannot linger on the panel. */
    int overflow = 0;
    for (int j = 0; j < s->count && !overflow; ++j) {
        if (!(s->unblitted & (1u << j))) continue;
        int covered = 0;
        for (int i = 0; i < clean_count && !covered; ++i) covered = xz_rect_holds(&clean[i], &s->rect[j]);
        for (int i = 0; i < s->retired_count && !covered; ++i) covered = xz_rect_holds(&s->retired[i], &s->rect[j]);
        if (covered) continue;
        if (s->retired_count >= XZ_MODS_OVERLAY_RECTS) { overflow = 1; break; }
        s->retired[s->retired_count++] = s->rect[j];
    }
    if (overflow || clean_count + s->retired_count > XZ_MODS_OVERLAY_RECTS) {
        s->count = -1;
        s->retired_count = 0;
        s->unblitted = 0;
        s->publish_all = 1;
        s->painted = 1;
        s->painted_ms = now_ms;
        return;
    }
    int same = clean_count == s->count;
    for (int i = 0; same && i < clean_count; ++i)
        same = xz_rect_holds(&s->rect[i], &clean[i]) && xz_rect_holds(&clean[i], &s->rect[i]);
    if (!same) s->publish_all = 1;
    for (int i = 0; i < clean_count; ++i) s->rect[i] = clean[i];
    s->count = clean_count;
    s->unblitted = clean_count ? ((1u << clean_count) - 1u) : 0u;
    s->painted = 1;
    s->painted_ms = now_ms;
}
/* After xz_classic_flip_paint_done: which of the paint's rectangles the mods own (count <= 0: none). A rectangle
 * counts only when the paint reported it with the same bounds. */
static inline void xz_classic_flip_own(struct xz_classic_flip *s, const struct xz_mods_rect *owned, int count) {
    s->owned = 0;
    if (!s->painted || s->count < 0 || !owned) return;
    for (int k = 0; k < count && k < XZ_MODS_OVERLAY_RECTS; ++k) {
        struct xz_mods_rect r = owned[k];
        if (!xz_rect_clamp(&r)) continue;
        for (int i = 0; i < s->count; ++i)
            if (xz_rect_holds(&s->rect[i], &r) && xz_rect_holds(&r, &s->rect[i])) s->owned |= 1u << i;
    }
}
/* What is left of a stock region once the rectangles the mods own are taken out of it: 0 nothing (the region lies
 * inside one), 1 the region as it was, 2 a smaller *region. An owned rectangle is taken out only where that leaves
 * one rectangle: it spans the region's width from its top or bottom edge, or its height from its left or right
 * edge. Anything else keeps the region, and the flip repaints first as before. */
static inline int xz_classic_flip_outside(const struct xz_classic_flip *s, struct xz_mods_rect *region) {
    int changed = 0;
    if (!region || !xz_rect_valid(region) || !s->painted || s->count < 0 || s->retired_count > 0) return 1;
    if (region->x1 < 0 || region->y1 < 0 || region->x2 >= XZ_CLASSIC_SURFACE_W || region->y2 >= XZ_CLASSIC_SURFACE_H)
        return 1; /* not a region of this panel: DirectFB's own clipping decides */
    for (int i = 0; i < s->count; ++i) {
        const struct xz_mods_rect *o = &s->rect[i];
        if (!(s->owned >> i & 1u) || !xz_rect_meets(region, o)) continue;
        if (xz_rect_holds(o, region)) return 0;
        if (o->x1 <= region->x1 && o->x2 >= region->x2) {
            if (o->y1 <= region->y1) { region->y1 = o->y2 + 1; changed = 1; }
            else if (o->y2 >= region->y2) { region->y2 = o->y1 - 1; changed = 1; }
        } else if (o->y1 <= region->y1 && o->y2 >= region->y2) {
            if (o->x1 <= region->x1) { region->x1 = o->x2 + 1; changed = 1; }
            else if (o->x2 >= region->x2) { region->x2 = o->x1 - 1; changed = 1; }
        }
    }
    return changed ? 2 : 1;
}
/* The repaint period with the last paint's rectangles: OWNED while the mods own one, else xz_classic_flip_period. */
static inline uint32_t xz_classic_flip_cadence(const struct xz_classic_flip *s, uint32_t now_ms, uint32_t input_ms) {
    uint32_t period = xz_classic_flip_period(now_ms, input_ms);
    return s->painted && s->owned && period > XZ_CLASSIC_FLIP_OWNED_MS ? XZ_CLASSIC_FLIP_OWNED_MS : period;
}
/* The painted rectangles to copy after the stock region (NULL: the whole surface went out). */
static inline int xz_classic_flip_extras(struct xz_classic_flip *s, const struct xz_mods_rect *region, uint32_t now_ms,
                                         struct xz_mods_rect out[XZ_MODS_OVERLAY_RECTS]) {
    int n = 0, large = s->publish_all || (uint32_t)(now_ms - s->published_ms) >= XZ_CLASSIC_FLIP_PERIOD_MS;
    if (!region) {
        s->unblitted = 0;
        s->retired_count = 0;
        s->publish_all = 0;
        s->published_ms = now_ms;
        return 0;
    }
    for (int i = 0; i < s->count; ++i) {
        if (xz_rect_holds(region, &s->rect[i])) {
            s->unblitted &= ~(1u << i);
            continue;
        }
        if (large || xz_rect_pixels(&s->rect[i]) <= XZ_CLASSIC_FLIP_SMALL_PIXELS) {
            if (n < XZ_MODS_OVERLAY_RECTS) {
                out[n++] = s->rect[i];
                s->unblitted &= ~(1u << i);
            }
        }
    }
    for (int i = 0; i < s->retired_count; ++i) {
        if (xz_rect_holds(region, &s->retired[i])) continue;
        int held = 0;
        for (int k = 0; k < n && !held; ++k) held = xz_rect_holds(&out[k], &s->retired[i]);
        if (!held && n < XZ_MODS_OVERLAY_RECTS) out[n++] = s->retired[i];
    }
    s->retired_count = 0;
    if (large) { s->publish_all = 0; s->published_ms = now_ms; }
    return n;
}
#endif
