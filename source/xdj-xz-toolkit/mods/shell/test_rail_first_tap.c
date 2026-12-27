#ifdef NDEBUG
#error Shell acceptance requires active assertions
#endif
#include "browse_fixtures.h"
#include "shell_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { RAIL_SEARCH = XZ_SHELL_CAT_COUNT, ENTRIES = XZ_SHELL_CAT_COUNT + 1 };
static struct fx_track track;
static struct bx_library lib;
static uint16_t pixels_a[XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT];
static uint16_t pixels_b[XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT];
static struct xz_shell_action out[XZ_SHELL_ACTIONS];

/* Capture the exact RGB565 interior of one rendered rail slot (excluding outer border and scrollbar). */
static int capture_slot_pixels(const uint16_t *fb, struct xz_shell_rect r, uint16_t *buf) {
 int idx = 0;
 for (int y = r.y + 2; y < r.y + r.h - 2; y++) {
  for (int x = r.x + 2; x < r.x + r.w - 8; x++) {
   buf[idx++] = fb[y * XZ_SHELL_WIDTH + x];
  }
 }
 return idx;
}

static size_t send(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_event_kind kind, int x, int y, int delta) {
 struct xz_shell_event e = {kind, x, y, delta, 0, -1};
 return xz_shell_input(u, m, &e, out);
}

static size_t press_key(struct xz_shell *u, const struct xz_shell_model *m, enum xz_shell_key k) {
 struct xz_shell_event e = {XZ_SHELL_KEY, 0, 0, 0, k, -1};
 return xz_shell_input(u, m, &e, out);
}

int main(void) {
 struct xz_shell u;
 struct xz_shell_model m;
 struct xz_shell_browse_model b;
 fx_track_build(&track, 7);
 bx_build(&lib);
 fx_model_full(&m, &track);
 m.capabilities |= XZ_SHELL_CAP_BROWSE | XZ_SHELL_CAP_SEARCH | XZ_SHELL_CAP_LOAD;
 m.browse = &b;

 /* Build bit-exact RGB565 reference swatches (plain + blue-selected) for every rail entry (0..11 + SEARCH). */
 static uint16_t ref_plain[ENTRIES][64 * 48];
 static uint16_t ref_sel[ENTRIES][64 * 48];
 int npx = 0;
 for (int k = 0; k < ENTRIES; k++) {
  for (int sel = 0; sel < 2; sel++) {
   bx_tracks(&b, &lib, XZ_SHELL_BROWSE);
   if (k == RAIL_SEARCH) {
    b.category_known = 0;
    b.category_available = 0;
    m.capabilities |= XZ_SHELL_CAP_SEARCH;
   } else {
    b.category_known = 1u << k;
    b.category_available = 1u << k;
    b.category = (enum xz_shell_browse_category)(sel ? k : (k + 1) % XZ_SHELL_CAT_COUNT);
    m.capabilities &= ~(uint32_t)XZ_SHELL_CAP_SEARCH;
   }
   xz_shell_init(&u);
   xz_shell_browse_reset();
   assert(press_key(&u, &m, XZ_SHELL_KEY_BROWSE) == 0);
   if (!sel) u.stack[u.depth - 1].focus = 1; /* FOCUS_LIST: unselected swatch */
   assert(xz_shell_render(&u, &m, pixels_a, XZ_SHELL_WIDTH));
   struct xz_shell_rect r0 = xz_shell_browse_rect(&u, &m, XZ_SHELL_BR_RAIL, 0);
   npx = capture_slot_pixels(pixels_a, r0, sel ? ref_sel[k] : ref_plain[k]);
   assert(npx > 0 && npx <= 64 * 48);
  }
 }
 size_t bytes = (size_t)npx * sizeof(uint16_t);
 for (int i = 0; i < ENTRIES; i++) {
  for (int j = i + 1; j < ENTRIES; j++) {
   assert(memcmp(ref_plain[i], ref_plain[j], bytes) != 0);
   assert(memcmp(ref_sel[i], ref_sel[j], bytes) != 0);
  }
 }

 m.capabilities |= XZ_SHELL_CAP_SEARCH;
 /* Test both fresh player start (rail_first=0) and reopened browse after scrolling rail to bottom (rail_first=5). */
 for (int scrolled = 0; scrolled < 2; scrolled++) {
  for (int start_cat = 0; start_cat < XZ_SHELL_CAT_COUNT; start_cat++) {
   for (int slot = 0; slot < 8; slot++) {
    if (start_cat == XZ_SHELL_CAT_PLAYLIST) {
     bx_folders(&b, &lib, XZ_SHELL_BROWSE);
    } else {
     bx_tracks(&b, &lib, XZ_SHELL_BROWSE);
    }
    b.category_known = bx_all_categories();
    b.category_available = bx_all_categories();
    b.category = (enum xz_shell_browse_category)start_cat;

    xz_shell_init(&u);
    xz_shell_browse_reset();
    if (scrolled) {
     /* Scroll sidebar to the bottom, then exit to PLAY and press BROWSE again (new un-begun view, focus==0). */
     assert(press_key(&u, &m, XZ_SHELL_KEY_BROWSE) == 0);
     struct xz_shell_rect r7 = xz_shell_browse_rect(&u, &m, XZ_SHELL_BR_RAIL, 7);
     send(&u, &m, XZ_SHELL_TOUCH_DOWN, r7.x + 20, r7.y + 10, 0);
     send(&u, &m, XZ_SHELL_TOUCH_MOVE, r7.x + 20, r7.y + 10 - 400, 0);
     send(&u, &m, XZ_SHELL_TOUCH_UP, r7.x + 20, r7.y + 10 - 400, 0);
     assert(press_key(&u, &m, XZ_SHELL_KEY_BACK_HOLD) == 0 && xz_shell_screen(&u) == XZ_SHELL_PLAY);
    }
    assert(press_key(&u, &m, XZ_SHELL_KEY_BROWSE) == 0 && xz_shell_screen(&u) == XZ_SHELL_BROWSE);
    assert(u.stack[u.depth - 1].focus == 0);

    /* Render the un-begun BROWSE screen and read which category is actually drawn in each slot. */
    assert(xz_shell_render(&u, &m, pixels_a, XZ_SHELL_WIDTH));
    struct xz_shell_rect rs = xz_shell_browse_rect(&u, &m, XZ_SHELL_BR_RAIL, slot);
    static uint16_t slot_pre[64 * 48], slot_mid[64 * 48];
    capture_slot_pixels(pixels_a, rs, slot_pre);
    int drawn = -1;
    for (int k = 0; k < ENTRIES; k++) {
     if (memcmp(slot_pre, ref_plain[k], bytes) == 0 || memcmp(slot_pre, ref_sel[k], bytes) == 0) {
      drawn = k;
      break;
     }
    }
    assert(drawn >= 0);

    /* First touch after opening BROWSE: TOUCH_DOWN triggers begin(), rail must not jump visually. */
    int cx = rs.x + rs.w / 2, cy = rs.y + rs.h / 2;
    assert(send(&u, &m, XZ_SHELL_TOUCH_DOWN, cx, cy, 0) == 0);
    assert(xz_shell_render(&u, &m, pixels_b, XZ_SHELL_WIDTH));
    capture_slot_pixels(pixels_b, rs, slot_mid);
    assert(memcmp(slot_pre, slot_mid, bytes) == 0);

    /* TOUCH_UP must open the exact category drawn in that slot (never RATING when PLAYLIST was drawn). */
    size_t n = send(&u, &m, XZ_SHELL_TOUCH_UP, cx, cy, 0);
    if (drawn == RAIL_SEARCH) {
     assert(xz_shell_screen(&u) == XZ_SHELL_SEARCH);
    } else {
     assert(n == 1 && out[0].kind == XZ_SHELL_ACT_BROWSE && out[0].id == XZ_SHELL_BROWSE_CATEGORY);
     assert(out[0].value == drawn);
    }
   }
  }
 }
 puts("PASS first sidebar tap opens the exact category drawn in every un-begun rail state");
 return 0;
}
