#ifndef XZ_CLASSIC_COMPOSE_H
#define XZ_CLASSIC_COMPOSE_H
/* What stock composes under a rectangle the mods own is left out, exactly.
 *
 * Every CLASSIC frame stock copies all its windows inside the bounding box of what changed into the back buffer
 * (firmware 1.26 DS_HW_UpdateScreen: IDirectFBSurface::Blit, software, with a colour key: about 6.5 instructions a
 * pixel), then flips the whole surface. The waveform is at the top and the clocks at the bottom, so that box is
 * nearly the screen, and with the four-deck band up some 170000 pixels of every window under it, a third of the
 * screen, were copied only to be painted over (xz_mods_overlay_owned_v1) before the flip.
 *
 * The part of a blit inside an owned rectangle is kept back instead, in order. When the paint before the flip has
 * covered every owned rectangle again, the kept parts are dropped. When it has not (the band went away, a panel, a
 * busy or failed paint, MODS off) they are drawn first and the paint is repeated, so what reaches the panel is what
 * it was without this. tests/test_classic_compose.c compares the surface after every flip over random frames.
 *
 * Stock interface thread only (the first thread that flips). No lock, no allocation. A kept part names its source
 * surface: stock composes and flips in one call and frees no window in between. DirectFB types come from the
 * including file. */
#define XZ_COMPOSE_OWNED 4
#define XZ_COMPOSE_KEPT 96
struct xz_compose_part { IDirectFBSurface *source; DFBRectangle from; int x, y; };
struct xz_classic_compose {
    struct xz_mods_rect owned[XZ_COMPOSE_OWNED];
    int owned_count, count;
    struct xz_compose_part kept[XZ_COMPOSE_KEPT];
    uint32_t blits, pixels, replays; /* the statistics window: blits cut, pixels not copied, kept parts drawn after all */
};
typedef DFBResult (*xz_compose_blit)(IDirectFBSurface *, IDirectFBSurface *, const DFBRectangle *, int, int);

/* The kept parts reach the surface after all, in stock's order. */
static inline void xz_compose_replay(struct xz_classic_compose *c, IDirectFBSurface *to, xz_compose_blit blit) {
    for (int i = 0; i < c->count; ++i) (void)blit(to, c->kept[i].source, &c->kept[i].from, c->kept[i].x, c->kept[i].y);
    c->replays += (uint32_t)c->count;
    c->count = 0;
}
/* Does the last paint's list of owned rectangles still cover all of those that parts were kept back for? */
static inline int xz_compose_covered(const struct xz_classic_compose *c, const struct xz_mods_rect *now, int count) {
    for (int i = 0; i < c->owned_count; ++i) {
        int held = 0;
        for (int k = 0; k < count && !held; ++k) held = xz_rect_holds(&now[k], &c->owned[i]);
        if (!held) return 0;
    }
    return 1;
}
/* The rectangles whose blits are kept back until the next flip: 0 none. */
static inline void xz_compose_own(struct xz_classic_compose *c, const struct xz_mods_rect *now, int count) {
    c->count = 0;
    c->owned_count = 0;
    if (count < 0 || count > XZ_COMPOSE_OWNED) return;
    for (int i = 0; i < count; ++i) {
        struct xz_mods_rect r = now[i];
        if (xz_rect_clamp(&r)) c->owned[c->owned_count++] = r;
    }
}
static inline DFBResult xz_compose_draw(struct xz_classic_compose *c, IDirectFBSurface *to, IDirectFBSurface *source,
                                        const DFBRectangle *from, int x, int y, xz_compose_blit blit) {
    enum { OPEN = 24 };
    struct xz_mods_rect open[OPEN], next[OPEN];
    int opened = 1, first = c->count;
    uint32_t hidden = 0;
    if (!c->owned_count || !from || from->w <= 0 || from->h <= 0 || from->w > 4096 || from->h > 4096 ||
        x < -4096 || x > 4096 || y < -4096 || y > 4096)
        return blit(to, source, from, x, y);
    open[0] = (struct xz_mods_rect){ x, y, x + from->w - 1, y + from->h - 1 };
    for (int k = 0; k < c->owned_count; ++k) {
        const struct xz_mods_rect *o = &c->owned[k];
        int n = 0;
        for (int i = 0; i < opened; ++i) {
            struct xz_mods_rect r = open[i];
            if (n + 4 > OPEN) goto whole;
            if (!xz_rect_meets(&r, o)) { next[n++] = r; continue; }
            if (r.y1 < o->y1) { next[n++] = (struct xz_mods_rect){ r.x1, r.y1, r.x2, o->y1 - 1 }; r.y1 = o->y1; }
            if (r.y2 > o->y2) { next[n++] = (struct xz_mods_rect){ r.x1, o->y2 + 1, r.x2, r.y2 }; r.y2 = o->y2; }
            if (r.x1 < o->x1) { next[n++] = (struct xz_mods_rect){ r.x1, r.y1, o->x1 - 1, r.y2 }; r.x1 = o->x1; }
            if (r.x2 > o->x2) { next[n++] = (struct xz_mods_rect){ o->x2 + 1, r.y1, r.x2, r.y2 }; r.x2 = o->x2; }
            if (c->count >= XZ_COMPOSE_KEPT) goto whole;
            c->kept[c->count++] = (struct xz_compose_part){ source, { from->x + r.x1 - x, from->y + r.y1 - y,
                                                                      r.x2 - r.x1 + 1, r.y2 - r.y1 + 1 }, r.x1, r.y1 };
            hidden += (uint32_t)(r.x2 - r.x1 + 1) * (uint32_t)(r.y2 - r.y1 + 1);
        }
        for (int i = 0; i < n; ++i) open[i] = next[i];
        opened = n;
    }
    if (c->count == first) return blit(to, source, from, x, y); /* meets none of them */
    c->blits += 1u;
    c->pixels += hidden;
    {
        DFBResult result = DFB_OK;
        for (int i = 0; i < opened; ++i) {
            DFBRectangle part = { from->x + open[i].x1 - x, from->y + open[i].y1 - y,
                                  open[i].x2 - open[i].x1 + 1, open[i].y2 - open[i].y1 + 1 };
            DFBResult one = blit(to, source, &part, open[i].x1, open[i].y1);
            if (one != DFB_OK) result = one;
        }
        return result;
    }
whole:
    /* No room to keep more: everything kept so far is drawn, in order, and the rest of this frame goes straight through. */
    c->count = first;
    xz_compose_replay(c, to, blit);
    c->owned_count = 0;
    return blit(to, source, from, x, y);
}
#endif
