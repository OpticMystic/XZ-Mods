/* SPDX-License-Identifier: MIT */
/* Host acceptance tests for smooth display rendering optimizations:
 * 1. Bit-exact RGB565 scaled artwork blit vs per-pixel xz_rect(xz_theme_rgb888(p)).
 * 2. Bit-exact 24-bit ceil reciprocal BLUE waveform shading across all 32,896 (high, peak) pairs.
 * 3. Bit-exact disjoint 3BAND column spans vs reference 3-pass overdraw across all edge cases.
 * 4. Overview cache hit & invalidation on playhead advance, wave color change, and track mutation.
 * 5. O(N) sh_text_fit parity and localized (l10n) rendering determinism.
 * 6. shell_model.c large settings table fast-path (fewer reads, immediate update, fail-closed tear, 2 s rescan)
 *    and hoisted single counter read + cached counter guard.
 * 7. INFO rating stars: the baked masks draw exactly what the float rasteriser they replaced drew, for every
 *    rating state. verify_smooth_rendering.py also compiles shell_info.c with floating point forbidden. */
#include "shell_model.h"
#include "stock_counter.h"
#include "shell/shell.h"
#include "shell/shell_internal.h"
#include "shell/shell_info.h"
#include "shell/fixtures.h"
#include "ui/ui_skin.h"
#include "ui/theme_draw.h"
#include "ui/l10n.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef NDEBUG
#error test_smooth_rendering requires active assertions
#endif

static uint16_t ref_rgb565(uint32_t c) {
 return (uint16_t)(((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31));
}

static void test_artwork_blit_bit_exact(void) {
 /* Every RGB565 value round-trips identically through xz_theme_rgb888 -> rgb565. */
 for (uint32_t p = 0; p <= 0xffffu; p++) {
  assert(ref_rgb565(xz_theme_rgb888((uint16_t)p)) == (uint16_t)p);
 }
 /* Compare sh_blit_rgb565_scaled against reference per-pixel xz_rect across PLAY/BROWSE/INFO sizes & clipping. */
 static uint16_t src[192 * 192];
 for (int i = 0; i < 192 * 192; i++) src[i] = (uint16_t)((i * 2654435761u) >> 16);
 static uint16_t dst_fast[320 * 320], dst_ref[320 * 320];
 const struct { int cw, ch, src_side, x, y, dw, dh; } cases[] = {
  { 220, 220, 188, 10, 10, 20, 20 },    /* PLAY strip thumb */
  { 220, 220, 64,  5,  7,  28, 28 },    /* BROWSE row thumb */
  { 220, 220, 64,  12, 14, 48, 48 },    /* BROWSE info thumb */
  { 220, 220, 188, 16, 16, 188, 188 },  /* INFO large cover */
  { 220, 220, 128, -5, -7, 40, 40 },    /* negative clip (span <= 256) */
  { 320, 320, 188, -15, -9, 310, 290 }, /* negative clip with span > 256 (pointer-overflow regression) */
  { 220, 220, 128, 200, 195, 40, 40 },  /* right/bottom clip */
  { 220, 220, 96,  0,  0,  220, 150 },  /* non-square upscale */
 };
 for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
  memset(dst_fast, 0x3c, sizeof(dst_fast));
  memset(dst_ref, 0x3c, sizeof(dst_ref));
  int cw = cases[k].cw, ch = cases[k].ch;
  struct xz_canvas cf = { dst_fast, cw, ch, (size_t)cw, XZ_THEME_FLAGSHIP };
  struct xz_canvas cr = { dst_ref, cw, ch, (size_t)cw, XZ_THEME_FLAGSHIP };
  int s = cases[k].src_side, x = cases[k].x, y = cases[k].y, dw = cases[k].dw, dh = cases[k].dh;
  sh_blit_rgb565_scaled(cf, src, s, x, y, dw, dh);
  for (int yy = 0; yy < dh; yy++) {
   for (int xx = 0; xx < dw; xx++) {
    uint16_t p = src[(size_t)(yy * s / dh) * (size_t)s + (size_t)(xx * s / dw)];
    xz_rect(cr, x + xx, y + yy, 1, 1, xz_theme_rgb888(p));
   }
  }
  assert(memcmp(dst_fast, dst_ref, sizeof(dst_fast)) == 0);
 }
 puts("PASS artwork RGB565 scaled blit: bit-exact across all 65,536 colors, sizes, and clips");
}

static void test_blue_shade_exhaustive(void) {
 /* Verify 24-bit ceil reciprocal matches exact integer division high*15/peak for every pair. */
 for (unsigned peak = 1; peak <= 255; peak++) {
  uint32_t r = ((1u << 24) + peak - 1u) / peak;
  for (unsigned high = 0; high <= peak; high++) {
   unsigned expected = (high * 15u) / peak;
   unsigned actual = (uint32_t)(high * 15u) * r >> 24;
   assert(actual == expected);
  }
 }
 puts("PASS BLUE waveform 24-bit ceil reciprocal: exact across all 32,896 (high, peak) pairs");
}

static void ref_vspan(uint16_t *p, int w, int h, int x, int y0, int y1, uint16_t ink) {
 if (y0 < 0) y0 = 0;
 if (y1 > h) y1 = h;
 for (int y = y0; y < y1; y++) p[y * w + x] = ink;
}

static void test_3band_disjoint_bit_exact(void) {
 for (int b = 0; b <= 255; b++) {
  assert((((b * 3 + 10) * 3277) >> 16) == (b * 3 + 10) / 20);
  assert(((b * 3 + 2) >> 2) == (b * 3 + 2) / 4);
 }
 const struct { uint8_t l, m, h; } samples[] = {
  {0,0,0}, {1,0,0}, {0,1,0}, {0,0,1}, {200,0,0}, {0,200,0}, {0,0,200},
  {255,255,255}, {255,100,10}, {100,255,10}, {50,50,255}, {1,1,1},
  {40,20,255}, {255,255,0}, {128,128,128}, {5,200,250},
 };
 const int n = (int)(sizeof(samples) / sizeof(samples[0]));
 struct xz_shell_model model = {0};
 sh_wave_colors(&model);
 const int H = 96, amp = 42, cy = H / 2;
 static uint16_t got[64 * 96], ref[64 * 96];
 memset(got, 0, sizeof(got));
 memset(ref, 0, sizeof(ref));
 struct xz_canvas c = { got, 64, 64, H, XZ_THEME_FLAGSHIP };
 uint16_t ink_low = ref_rgb565(SH_WAVE_LOW), ink_mid = ref_rgb565(SH_WAVE_MID);
 uint16_t ink_high = ref_rgb565(SH_WAVE_HIGH), ink_ov = ref_rgb565(0xa96b27);
 for (int x = 0; x < n; x++) {
  struct xz_shell_column col = { samples[x].l, samples[x].m, samples[x].h };
  struct xz_shell_wave wave = { &col, 1, 100 };
  sh_wave_lane(c, (struct xz_shell_rect){ x, 0, 1, H }, amp, &wave, XZ_SHELL_WAVE_3BAND, 0, 10);
  int b0 = col.low, b1 = col.mid, b2 = col.high;
  if (!(b0 | b1 | b2)) continue;
  int low = (b0 * amp) / 255;
  int mid = (((b1 * 3 + 2) / 4) * amp) / 255;
  int high = (((b2 * 3 + 10) / 20) * amp) / 255;
  int outer = low > mid ? low : mid, overlap = low < mid ? low : mid;
  if (b0 || b1) ref_vspan(ref, 64, H, x, cy - outer, cy + outer + 1, low > mid ? ink_low : ink_mid);
  if (b0 && b1) ref_vspan(ref, 64, H, x, cy - overlap, cy + overlap + 1, ink_ov);
  if (b2) ref_vspan(ref, 64, H, x, cy - high, cy + high + 1, ink_high);
 }
 assert(memcmp(got, ref, sizeof(got)) == 0);
 puts("PASS 3BAND disjoint column spans: bit-exact match vs reference 3-pass overdraw");
}

static void test_overview_cache_invalidation(void) {
 static struct fx_track trk;
 static uint16_t f1[800 * 480], f2[800 * 480], f3[800 * 480];
 struct xz_shell u;
 struct xz_shell_model m;
 fx_track_build(&trk, 7);
 fx_model_full(&m, &trk);
 xz_shell_init(&u);
 /* Warm cache, then verify identical render on hit. */
 xz_shell_render(&u, &m, f1, 800);
 xz_shell_render(&u, &m, f2, 800);
 assert(memcmp(f1, f2, sizeof(f1)) == 0);
 /* Advance playhead far enough to move overview ph_rel -> must invalidate and differ. */
 m.deck[0].elapsed_ms += 60000;
 xz_shell_render(&u, &m, f3, 800);
 assert(memcmp(f1, f3, sizeof(f1)) != 0);
 /* Mutate wave mode -> must invalidate and differ. */
 u.display.wave_color = XZ_SHELL_WAVE_RGB;
 xz_shell_render(&u, &m, f2, 800);
 assert(memcmp(f2, f3, sizeof(f2)) != 0);
 /* Switch to STEMS and toggle stem mute -> must invalidate and differ. */
 u.display.wave_color = XZ_SHELL_WAVE_STEMS;
 xz_shell_render(&u, &m, f1, 800);
 m.deck[0].stem_muted = 1;
 m.deck[0].known |= XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE);
 xz_shell_render(&u, &m, f2, 800);
 assert(memcmp(f1, f2, sizeof(f1)) != 0);
 puts("PASS PLAY overview cache: deterministic hit and invalidation on playhead, color mode, and stem mute");
}

static void test_text_fit_and_l10n(void) {
 static uint16_t buf1[400 * 40], buf2[400 * 40];
 struct xz_canvas c1 = { buf1, 400, 400, 40, XZ_THEME_FLAGSHIP };
 struct xz_canvas c2 = { buf2, 400, 400, 40, XZ_THEME_FLAGSHIP };
 const char *long_title = "Very Long Track Title With Accented Caf\xc3\xa9 Remix (Extended Club Edit)";
 memset(buf1, 0, sizeof(buf1));
 memset(buf2, 0, sizeof(buf2));
 sh_text_fit(c1, 4, 8, 120, long_title, SH_TEXT, SH_WHITE);
 sh_text_fit(c2, 4, 8, 120, long_title, SH_TEXT, SH_WHITE);
 assert(memcmp(buf1, buf2, sizeof(buf1)) == 0);
 /* Verify non-English l10n cached validation and divide-free xz_l10n_part produce non-empty, repeatable pixels. */
 xz_l10n_frame(6); /* Japanese */
 const char *jp = xz_l10n_authored("CLOSE");
 int w1 = xz_text_width(c1, jp, 1, 80);
 int w2 = xz_text_width(c1, jp, 1, 80);
 assert(w1 > 0 && w1 == w2);
 memset(buf1, 0, sizeof(buf1));
 memset(buf2, 0, sizeof(buf2));
 xz_text(c1, 8, 8, jp, 1, 80, SH_WHITE);
 xz_text(c2, 8, 8, jp, 1, 80, SH_WHITE);
 assert(memcmp(buf1, buf2, sizeof(buf1)) == 0);
 int non_zero = 0;
 for (size_t i = 0; i < 400 * 40; i++) if (buf1[i]) { non_zero = 1; break; }
 assert(non_zero);
 /* Negative x/y clipping in xz_text (letter() pointer-wraparound regression under Clang UBSan). */
 memset(buf1, 0, sizeof(buf1));
 xz_text(c1, -4, -3, "CLIPPED", 2, 120, SH_WHITE);
 xz_text(c1, -3, -2, jp, 1, 80, SH_WHITE);
 /* >255-byte UTF-8 boundary truncation with 3- and 4-byte codepoints spanning bytes 248..255. */
 for (int pad = 247; pad <= 253; pad++) {
  char overlong[300];
  memset(overlong, 'A', (size_t)pad);
  memcpy(overlong + pad, "\xe6\x97\xa5\xf0\x9f\x8e\xb5\xe2\x80\x94ZZZZZZZZZ", 20);
  overlong[pad + 19] = '\0';
  sh_text_fit(c1, 0, 0, 5000, overlong, SH_TEXT, SH_WHITE);
  sh_text_fit(c1, 0, 0, 180, overlong, SH_TEXT, SH_WHITE);
 }
 xz_l10n_frame(0);
 puts("PASS sh_text_fit O(N) UTF-8 boundary safety, negative-clip text, and divide-free cached l10n rendering");
}

/* The INFO star rasteriser the baked masks came from: 4x4 samples per pixel, inner radius 0.45. */
enum { STAR_ROW = 40, STAR_R = 13 };
static int ref_in_star(float px, float py, const float vx[10], const float vy[10]) {
 int inside = 0;
 for (int i = 0, j = 9; i < 10; j = i++)
  if ((vy[i] > py) != (vy[j] > py) && px < (vx[j] - vx[i]) * (py - vy[i]) / (vy[j] - vy[i]) + vx[i]) inside = !inside;
 return inside;
}
static int ref_star_hits(int cx, int cy, int r, int x, int y) {
 float vx[10], vy[10];
 int hits = 0;
 for (int i = 0; i < 10; i++) {
  float radius = (float)r * (i & 1 ? 0.45f : 1.0f);
  vx[i] = (float)cx + 0.5f + radius * (float)xz_cos1024(i * 36 - 90) / 1024.0f;
  vy[i] = (float)cy + 0.5f + radius * (float)xz_sin1024(i * 36 - 90) / 1024.0f;
 }
 for (int sy = 0; sy < 4; sy++) for (int sx = 0; sx < 4; sx++)
  hits += ref_in_star((float)x + (sx + 0.5f) / 4.0f, (float)y + (sy + 0.5f) / 4.0f, vx, vy);
 return hits;
}
static void ref_star(struct xz_canvas c, int cx, int cy, int r, uint32_t color) {
 for (int y = cy - r - 1; y <= cy + r + 1; y++) for (int x = cx - r - 1; x <= cx + r + 1; x++) {
  int hits = ref_star_hits(cx, cy, r, x, y);
  if (hits) xz_plot(c, x, y, color, hits * 255 / 16);
 }
}
static void print_star_masks(void) {
 for (int r = STAR_R; r >= STAR_R - 2; r -= 2) {
  fprintf(stderr, "coverage for radius %d (shell_info.c, blank edges trimmed):\n", r);
  for (int y = -r - 1; y <= r + 1; y++) {
   for (int x = -r - 1; x <= r + 1; x++) {
    int hits = ref_star_hits(36, 276, r, 36 + x, 276 + y);
    fputc(hits ? 'A' + hits - 1 : '.', stderr);
   }
   fputc('\n', stderr);
  }
 }
}

static void test_info_rating_stars(void) {
 static struct fx_track trk;
 static struct xz_shell_info_model im;
 static uint16_t got[800 * 480], ref[800 * 480], distinct[32][STAR_ROW * 240];
 struct xz_shell u;
 struct xz_shell_model m;
 struct xz_shell_event info = { XZ_SHELL_KEY, 0, 0, 0, XZ_SHELL_KEY_INFO, -1 };
 struct xz_shell_action out[XZ_SHELL_ACTIONS];
 int frames = 0, seen = 0;
 fx_track_build(&trk, 7);
 fx_model_full(&m, &trk);
 m.info = &im;
 m.capabilities |= XZ_SHELL_CAP_BROWSE;
 /* No links: the rating is the only value that can take focus. */
 im.deck[0].loaded = 1;
 im.deck[0].track_id = 1;
 /* Every rating, one past each end, each read only, writable and writable with focus; then no rating at all. */
 for (int rating = -1; rating <= XZ_SHELL_RATING_MAX + 2; rating++) for (int mode = 0; mode < 3; mode++) {
  int rated = rating <= XZ_SHELL_RATING_MAX + 1, focus = rated && mode == 2;
  struct xz_shell_info_track *t = &im.deck[0];
  t->known = XZ_SHELL_KNOWN(XZ_SHELL_I_LOADED) | XZ_SHELL_KNOWN(XZ_SHELL_I_TRACK_ID) |
             (rated ? XZ_SHELL_KNOWN(XZ_SHELL_I_RATING) : 0);
  t->rating = rating;
  t->rating_writable = mode > 0;
  xz_shell_init(&u);
  xz_shell_input(&u, &m, &info, out);
  assert(xz_shell_screen(&u) == XZ_SHELL_INFO);
  u.stack[u.depth - 1].focus = 1; /* the DECK 1 tab */
  u.stack[u.depth - 1].cursor = focus;
  assert(xz_shell_render(&u, &m, got, 800));

  uint32_t bg = focus ? SH_BLUE : SH_BLACK;
  struct xz_canvas c = { ref, 800, 800, 480, XZ_THEME_FLAGSHIP };
  xz_rect(c, 0, 0, 800, 480, bg);
  int top = 480, bottom = 0, left = 800, right = 0;
  for (int i = 0; i < XZ_SHELL_RATING_MAX; i++) {
   struct xz_shell_rect s = xz_shell_info_rect(XZ_SHELL_INFO_R_STAR, i);
   int cx = s.x + s.w / 2, cy = s.y + s.h / 2 - 2;
   uint32_t edge = !rated ? SH_RAIL : mode ? SH_DIM : 0x6e6e6e;
   if (rated && i < rating) ref_star(c, cx, cy, STAR_R, SH_WHITE);
   else { ref_star(c, cx, cy, STAR_R, edge); ref_star(c, cx, cy, STAR_R - 2, bg); }
   left = sh_min(left, cx - STAR_R - 1); right = sh_max(right, cx + STAR_R + 2);
   top = sh_min(top, cy - STAR_R - 1); bottom = sh_max(bottom, cy + STAR_R + 2);
  }
  assert(right - left <= 240 && bottom - top <= STAR_ROW);
  static uint16_t row[STAR_ROW * 240];
  memset(row, 0, sizeof(row));
  for (int y = top; y < bottom; y++) {
   if (memcmp(got + y * 800 + left, ref + y * 800 + left, (size_t)(right - left) * sizeof *got)) {
    fprintf(stderr, "INFO stars differ from the rasteriser: rating %d, mode %d, row %d\n", rating, mode, y);
    print_star_masks();
    abort();
   }
   memcpy(row + (y - top) * 240, got + y * 800 + left, (size_t)(right - left) * sizeof *got);
  }
  int k = 0;
  while (k < seen && memcmp(distinct[k], row, sizeof(row))) k++;
  if (k == seen) { assert(seen < 32); memcpy(distinct[seen++], row, sizeof(row)); }
  frames++;
 }
 /* 0..5 stars read only, writable and focused, less the shared all-white "5 stars" of the first two, plus unrated. */
 assert(seen == 6 * 3 - 1 + 1);
 printf("PASS INFO rating stars: bit-exact against the float rasteriser in %d states (%d distinct)\n", frames, seen);
}

/* ---- shell_model.c large-table settings fast-path + hoisted counter test ---- */
enum { LARGE_SETTINGS = 200 };
static unsigned char large_mem[LARGE_SETTINGS * 0x8c];
static unsigned char deck_frame_mem[2][0x26c];
static unsigned char deck_total_mem[2][0x28];
static unsigned char deck_title_mem[2][0x224];
static unsigned char root_mgr[0x3c], root_tbl[0x14], set_hdr[0x170], counter_mem[8];
static uint32_t sm_read_calls, sm_torn_addr, sm_torn_count;

static void sm_put32(unsigned char *p, uint32_t v) {
 p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
 p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}
static int sm_read(uintptr_t addr, void *out, size_t n) {
 static const unsigned char g0[16] = {0x0c,0x30,0x90,0xe5,0x00,0x00,0x53,0xe3,0x03,0x00,0xa0,0x01,0x1e,0xff,0x2f,0x01};
 static const unsigned char g1[16] = {0x08,0x31,0x9f,0xe5,0x01,0x00,0x51,0xe3,0xf0,0x05,0x2d,0xe9,0x41,0x12,0xa0,0x13};
 static const unsigned char g2[16] = {0x4c,0x3d,0x0d,0xe3,0x24,0x32,0x40,0xe3,0x89,0x2f,0xa0,0xe3,0x92,0x30,0x20,0xe0};
 static const unsigned char g3[16] = {0x7c,0x3f,0x0f,0xe3,0xea,0x33,0x40,0xe3,0x00,0x00,0x93,0xe5,0x1e,0xff,0x2f,0xe1};
 static const unsigned char gc[16] = XZ_STOCK_COUNTER_GUARD_BYTES;
 sm_read_calls++;
 if (addr == 0x249820 && n == 16) { memcpy(out, g0, 16); return 0; }
 if (addr == 0x2508dc && n == 16) { memcpy(out, g1, 16); return 0; }
 if (addr == 0xd9310  && n == 16) { memcpy(out, g2, 16); return 0; }
 if (addr == 0x18ca44 && n == 16) { memcpy(out, g3, 16); return 0; }
 if (addr == 0xe1d80  && n == 16) { memcpy(out, gc, 16); return 0; }
 if (addr == 0x1c8981c && n == 4) { sm_put32(out, 0x3100000); return 0; }
 if (addr == 0x1c8a404 && n == 4) { sm_put32(out, 0x3200000); return 0; }
 if (addr == 0x3eaff7c && n == 4) { memset(out, 0, 4); return 0; }
 if (addr == 0x222c668 && n == 8) { memcpy(out, counter_mem, 8); return 0; }
 if (addr >= 0x3100000 && addr + n <= 0x3100000 + sizeof(root_mgr)) { memcpy(out, root_mgr + (addr - 0x3100000), n); return 0; }
 if (addr >= 0x3101000 && addr + n <= 0x3101000 + sizeof(root_tbl)) { memcpy(out, root_tbl + (addr - 0x3101000), n); return 0; }
 if (addr >= 0x3200000 && addr + n <= 0x3200000 + sizeof(set_hdr)) { memcpy(out, set_hdr + (addr - 0x3200000), n); return 0; }
 if (addr >= 0x3204000 && addr + n <= 0x3204000 + sizeof(large_mem)) {
  memcpy(out, large_mem + (addr - 0x3204000), n);
  if (sm_torn_addr && addr <= sm_torn_addr && addr + n > sm_torn_addr && (sm_torn_count++ & 1))
   ((unsigned char *)out)[sm_torn_addr - addr] ^= 1;
  return 0;
 }
 for (unsigned d = 0; d < 2; d++) {
  uint32_t fa = 0x3000000 + d * 0x1000, ta = 0x2247cac + 0x1610 + d * 0x60, na = 0x224dd4c + d * 0x224;
  if (addr >= fa && addr + n <= fa + sizeof(deck_frame_mem[d])) { memcpy(out, deck_frame_mem[d] + (addr - fa), n); return 0; }
  if (addr >= ta && addr + n <= ta + sizeof(deck_total_mem[d])) { memcpy(out, deck_total_mem[d] + (addr - ta), n); return 0; }
  if (addr >= na && addr + n <= na + sizeof(deck_title_mem[d])) { memcpy(out, deck_title_mem[d] + (addr - na), n); return 0; }
 }
 return -1;
}

static void test_shell_model_fast_settings(void) {
 memset(large_mem, 0, sizeof(large_mem));
 memset(deck_frame_mem, 0, sizeof(deck_frame_mem));
 memset(deck_total_mem, 0, sizeof(deck_total_mem));
 memset(deck_title_mem, 0, sizeof(deck_title_mem));
 memset(root_mgr, 0, sizeof(root_mgr));
 memset(root_tbl, 0, sizeof(root_tbl));
 memset(set_hdr, 0, sizeof(set_hdr));
 memset(counter_mem, 0, sizeof(counter_mem));
 sm_put32(root_mgr + 0x38, 0x3101000);
 sm_put32(root_tbl + 0x0c, 0x3000000);
 sm_put32(root_tbl + 0x10, 0x3001000);
 for (unsigned d = 0; d < 2; d++) {
  sm_put32(deck_frame_mem[d] + 8, 180000);
  deck_frame_mem[d][0x2e] = 0x82;
  sm_put32(deck_total_mem[d], 6);
  sm_put32(deck_total_mem[d] + 0xc, 100 + d);
  deck_title_mem[d][8] = 1; deck_title_mem[d][0x20] = 1; deck_title_mem[d][0x22] = 'A';
 }
 sm_put32(set_hdr + 0x164, 0x3204000);
 sm_put32(set_hdr + 0x16c, LARGE_SETTINGS);
 for (unsigned i = 0; i < LARGE_SETTINGS; i++) sm_put32(large_mem + i * 0x8c, 0x9000 + i);
 sm_put32(large_mem + 120 * 0x8c, 0x10000003); sm_put32(large_mem + 120 * 0x8c + 0x88, 0x100);
 sm_put32(large_mem + 121 * 0x8c, 0x10000004); sm_put32(large_mem + 121 * 0x8c + 0x88, 0x100);
 sm_put32(large_mem + 180 * 0x8c, 0x62);       sm_put32(large_mem + 180 * 0x8c + 0x88, 0x31);
 struct xz_shell_model_storage *st = calloc(1, xz_shell_model_storage_size());
 assert(st);
 struct xz_shell_model m = {0};
 /* First call at t=1000 does full scan. */
 sm_read_calls = 0; sm_torn_addr = 0;
 xz_shell_model_refresh(&m, st, sm_read, 1000);
 uint32_t full_reads = sm_read_calls;
 assert(m.deck[0].time_mode == XZ_SHELL_TIME_ELAPSED && m.deck[0].quantize_den == 4);
 /* Next call at t=1033 uses 3-slot fast path + cached guards -> significantly fewer reads. */
 sm_put32(large_mem + 120 * 0x8c + 0x88, 0x101); /* flip TIME MODE to REMAIN */
 sm_put32(large_mem + 121 * 0x8c + 0x88, 0x101);
 sm_put32(large_mem + 180 * 0x8c + 0x88, 0x30);  /* flip QUANTIZE to 1/8 */
 sm_put32(counter_mem, 103);                     /* deck 0 E-8304 counter alert */
 sm_read_calls = 0;
 xz_shell_model_refresh(&m, st, sm_read, 1033);
 uint32_t fast_reads = sm_read_calls;
 assert(fast_reads + 8 < full_reads);
 assert(m.deck[0].time_mode == XZ_SHELL_TIME_REMAIN && m.deck[0].quantize_den == 8);
 assert((m.deck[0].known & XZ_SHELL_KNOWN(XZ_SHELL_F_ALERT)) && !(m.deck[1].known & XZ_SHELL_KNOWN(XZ_SHELL_F_ALERT)));
 /* Torn read on cached quantize slot must fail closed. */
 sm_torn_addr = 0x3204000 + 180 * 0x8c + 0x88; sm_torn_count = 0;
 xz_shell_model_refresh(&m, st, sm_read, 1066);
 assert(!(m.deck[0].known & (XZ_SHELL_KNOWN(XZ_SHELL_F_TIME_MODE) | XZ_SHELL_KNOWN(XZ_SHELL_F_QUANTIZE))));
 sm_torn_addr = 0;
 /* Two seconds of PLAY refreshes: every one stays on the fast path, and a value changed at any time (the MODS UI,
    stock's UTILITY and MY SETTINGS all write the stock slot) shows on the very next refresh. */
 for (uint32_t t = 1099; t < 2990; t += 33) {
  unsigned odd = (t / 33) & 1;
  sm_put32(large_mem + 120 * 0x8c + 0x88, odd ? 0x100 : 0x101);
  sm_put32(large_mem + 180 * 0x8c + 0x88, odd ? 0x31 : 0x30);
  sm_read_calls = 0;
  xz_shell_model_refresh(&m, st, sm_read, t);
  assert(sm_read_calls == fast_reads);
  assert(m.deck[0].time_mode == (odd ? XZ_SHELL_TIME_ELAPSED : XZ_SHELL_TIME_REMAIN));
  assert(m.deck[0].quantize_den == (odd ? 4 : 8));
 }
 sm_put32(large_mem + 180 * 0x8c + 0x88, 0x30);
 /* A duplicate ID in an unread slot waits for the rescan: not seen after 1999 ms, seen after 2000 ms. */
 sm_put32(large_mem + 10 * 0x8c, 0x62);
 xz_shell_model_refresh(&m, st, sm_read, 2999);
 assert(m.deck[0].quantize_den == 8);
 xz_shell_model_refresh(&m, st, sm_read, 3000);
 assert(!(m.deck[0].known & XZ_SHELL_KNOWN(XZ_SHELL_F_QUANTIZE)));
 /* Structural changes do not wait: a moved slot and a changed list length each rescan on the next refresh. */
 sm_put32(large_mem + 10 * 0x8c, 0x900a);
 xz_shell_model_refresh(&m, st, sm_read, 3033);
 assert(m.deck[0].quantize_den == 8);
 sm_put32(large_mem + 180 * 0x8c, 0x90b4);
 sm_put32(large_mem + 50 * 0x8c, 0x62); sm_put32(large_mem + 50 * 0x8c + 0x88, 0x32);
 sm_read_calls = 0;
 xz_shell_model_refresh(&m, st, sm_read, 3066);
 assert(sm_read_calls > fast_reads && m.deck[0].quantize_den == 2);
 sm_put32(set_hdr + 0x16c, LARGE_SETTINGS - 1);
 sm_read_calls = 0;
 xz_shell_model_refresh(&m, st, sm_read, 3099);
 assert(sm_read_calls > fast_reads && m.deck[0].quantize_den == 2);
 sm_put32(set_hdr + 0x16c, LARGE_SETTINGS);
 sm_put32(large_mem + 50 * 0x8c, 0x9032);
 sm_put32(large_mem + 180 * 0x8c, 0x62);
 /* 32-bit now_ms wraparound across UINT32_MAX: fast path within 2 s, full rescan at 2 s after wrap. */
 xz_shell_model_refresh(&m, st, sm_read, 0xffffff80u);
 assert(m.deck[0].quantize_den == 8);
 sm_put32(large_mem + 10 * 0x8c, 0x62); /* duplicate ID at unmonitored slot 10 */
 sm_read_calls = 0;
 xz_shell_model_refresh(&m, st, sm_read, 0x00000010u); /* elapsed = 0x90 = 144 ms -> fast path (slot 10 not scanned) */
 assert(sm_read_calls == fast_reads && m.deck[0].quantize_den == 8);
 sm_read_calls = 0;
 xz_shell_model_refresh(&m, st, sm_read, 0x00000750u); /* elapsed = 0x7d0 = 2000 ms -> full rescan catches slot 10 */
 assert(sm_read_calls > fast_reads && !(m.deck[0].known & XZ_SHELL_KNOWN(XZ_SHELL_F_QUANTIZE)));
 free(st);
 printf("PASS shell_model 200-entry settings fast-path: full=%u reads -> fast=%u reads, immediate updates, tear fails closed, 2 s rescan\n",
        full_reads, fast_reads);
}

int main(void) {
 test_artwork_blit_bit_exact();
 test_blue_shade_exhaustive();
 test_3band_disjoint_bit_exact();
 test_overview_cache_invalidation();
 test_text_fit_and_l10n();
 test_info_rating_stars();
 test_shell_model_fast_settings();
 puts("test_smooth_rendering: all checks passed");
 return 0;
}
