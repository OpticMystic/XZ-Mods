/* SPDX-License-Identifier: MIT */
/* Fail-on-revert pixel-parity and zero-rescan verification for MODERN & CLASSIC rendering optimizations:
   1. xz_layered_heights norm_recip32 LUT & xz_layered_span_pixels vs 64-bit divided & xz_layered_pixel oracles;
   2. xz_disc, xz_ring, xz_round_rect, xz_blit_alpha, and xz_theme_rounded vs brute-force per-pixel oracles + clip guards;
   3. Unified MODERN split-playhead overview cache (sh_deck_overview_box) pixel parity + mprotect(PROT_NONE) no-rescan proof
      across PLAY (2D/4D), BROWSE (2D/4D quarters), INFO, SOURCE, and UTILITY + progressive stems_valid invalidation;
   4. Browse list waveform preview (render_preview_cell) incremental stepping + disjoint spans vs 64-bit 3-xz_rect oracle. */
#define _GNU_SOURCE
#ifdef NDEBUG
#error Render optimization verification requires active assertions
#endif

#include "../shell/shell_internal.h"
#include "../shell/shell_browse.h"
#include "../shell/shell_info.h"
#include "../shell/shell_source.h"
#include "../shell/shell_settings.h"
#include "../shell/shell_font.h"
#include "../ui/layered_wave.h"
#include "../ui/themes.h"

#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __linux__
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
static void on_unexpected_sample_read(int sig) {
 (void)sig;
 static const char msg[] =
  "FAIL modern overview cache: track samples were re-scanned during playhead motion after warm render\n";
 if (write(2, msg, sizeof msg - 1) < 0) _exit(3);
 _exit(1);
}
#endif

static uint32_t rng_next(uint32_t *state) {
 uint32_t x = *state;
 x ^= x << 13;
 x ^= x >> 17;
 x ^= x << 5;
 *state = x;
 return x;
}

static uint16_t to_rgb565(uint32_t c) {
 return (uint16_t)(((c >> 8) & 0xf800u) | ((c >> 5) & 0x7e0u) | ((c >> 3) & 31u));
}

/* ---- 1. CLASSIC layered_wave.c exactness ---- */
static uint32_t ref_floor_div(uint32_t v, uint32_t extent, uint32_t norm) {
 uint32_t h = (v * extent) / norm;
 return h > extent ? extent : h;
}

static void test_layered_wave_exactness(void) {
 static const uint32_t extents[] = {1, 2, 17, 32, 34, 52, 67, 128, 255};
 uint8_t sample[3];
 struct xz_layered_col col;

 /* Exhaustive boundary check across every norm in 1..1020 (norm_recip32 LUT) plus >1020 fallback. */
 for (uint32_t norm = 1; norm <= 1025; norm++) {
  for (size_t ei = 0; ei < sizeof extents / sizeof *extents; ei++) {
   uint32_t ext = extents[ei];
   uint32_t candidates[8] = {
    0, 1, 255,
    norm / ext,
    (norm + ext - 1u) / ext,
    (norm * 2u) / ext,
    765u / 3u,
    (norm > 1 ? (norm - 1u) / ext : 0)
   };
   for (size_t ci = 0; ci < 8; ci++) {
    uint32_t v = candidates[ci] > 255u ? 255u : candidates[ci];
    sample[0] = (uint8_t)v;
    sample[1] = (uint8_t)(255u - v);
    sample[2] = (uint8_t)((v * 131u) & 255u);
    struct xz_layered_data db = {sample, 1, norm, XZ_LAYERED_THREE_BAND, {0x001f, 0xfbe0, 0xffff}};
    assert(xz_layered_heights(&db, 0, 1, ext, &col) && col.valid);
    uint32_t core = sample[2], inner = sample[1] + core, total = sample[0] + inner;
    assert(col.h[0] == ref_floor_div(total, ext, norm));
    assert(col.h[1] == ref_floor_div(inner, ext, norm));
    assert(col.h[2] == ref_floor_div(core, ext, norm));
   }
  }
 }

 /* xz_layered_span_pixels vs per-distance xz_layered_pixel across 4,000 random columns. */
 uint32_t seed = 0x9e3779b9u;
 uint16_t span[255];
 for (unsigned iter = 0; iter < 4000; iter++) {
  uint32_t ext = (rng_next(&seed) % 255u) + 1u;
  uint32_t norm = (rng_next(&seed) % 1020u) + 1u;
  sample[0] = (uint8_t)(rng_next(&seed) % 260u > 255u ? 0u : rng_next(&seed) & 255u);
  sample[1] = (uint8_t)(rng_next(&seed) % 260u > 255u ? 0u : rng_next(&seed) & 255u);
  sample[2] = (uint8_t)(rng_next(&seed) % 260u > 255u ? 0u : rng_next(&seed) & 255u);
  enum xz_layered_kind kind = (iter & 1u) ? XZ_LAYERED_STEMS : XZ_LAYERED_THREE_BAND;
  struct xz_layered_data d = {
   sample, 1, norm, kind,
   {
    (iter & 4u) ? 0u : 0x299fu,
    (iter & 8u) ? 0u : 0xfbe0u,
    (iter & 16u) ? 0u : 0x07e0u
   }
  };
  assert(xz_layered_heights(&d, 0, 1, ext, &col));
  memset(span, 0xaa, sizeof span);
  unsigned n = xz_layered_span_pixels(&d, &col, span, ext);
  assert(n == (col.h[0] > ext ? ext : col.h[0]));
  for (uint32_t y = 0; y < ext; y++) {
   int want = xz_layered_pixel(&d, &col, y);
   if (y < n) {
    assert(want >= 0 && span[y] == (uint16_t)want);
   } else {
    assert(want < 0);
   }
  }
 }
}

/* ---- 2. ui_draw.c & theme_draw.h exact pixel & clip-guard parity ---- */
static int ref_coverage(int px, int py, int cx8, int cy8, int outer8, int inner8) {
 int n = 0;
 for (int j = 0; j < 4; j++) {
  for (int i = 0; i < 4; i++) {
   int dx = px * 8 + 2 * i + 1 - cx8, dy = py * 8 + 2 * j + 1 - cy8;
   int d = dx * dx + dy * dy;
   n += d <= outer8 * outer8 && (inner8 <= 0 || d >= inner8 * inner8);
  }
 }
 return n * 255 / 16;
}

static void ref_annulus(struct xz_canvas c, int cx, int cy, int outer, int inner, uint32_t color) {
 if (!c.p || outer <= 0) return;
 int cx8 = cx * 8 + 4, cy8 = cy * 8 + 4, o8 = outer * 8, i8 = inner * 8;
 for (int y = cy - outer; y <= cy + outer; y++) {
  for (int x = cx - outer; x <= cx + outer; x++) {
   xz_plot(c, x, y, color, ref_coverage(x, y, cx8, cy8, o8, i8));
  }
 }
}

static void ref_round_rect(struct xz_canvas c, int x, int y, int w, int h, int radius, unsigned corners, uint32_t color) {
 if (w <= 0 || h <= 0) return;
 int r = radius, limit = (w < h ? w : h) / 2;
 if (r > limit) r = limit;
 if (r <= 0 || !(corners & 15u)) { xz_rect(c, x, y, w, h, color); return; }
 int top = y < 0 ? 0 : y, bottom = y + h > c.height ? c.height : y + h;
 for (int yy = top; yy < bottom; yy++) {
  int upper = yy < y + r, lower = yy >= y + h - r, cy8 = (upper ? y + r : y + h - r) * 8, from = x, to = x + w;
  if ((upper && (corners & 1u)) || (lower && (corners & 4u))) {
   for (int xx = x; xx < x + r; xx++) xz_plot(c, xx, yy, color, ref_coverage(xx, yy, (x + r) * 8, cy8, r * 8, 0));
   from = x + r;
  }
  if ((upper && (corners & 2u)) || (lower && (corners & 8u))) {
   for (int xx = x + w - r; xx < x + w; xx++) xz_plot(c, xx, yy, color, ref_coverage(xx, yy, (x + w - r) * 8, cy8, r * 8, 0));
   to = x + w - r;
  }
  xz_rect(c, from, yy, to - from, 1, color);
 }
}

static void ref_blit_alpha(struct xz_canvas c, int left, int top, int width, int height,
                           const unsigned char *cov, uint32_t color) {
 if (!c.p || !cov || width <= 0 || height <= 0) return;
 for (int row = 0; row < height; row++) {
  for (int col = 0; col < width; col++) {
   xz_plot(c, left + col, top + row, color, cov[(size_t)row * (size_t)width + (size_t)col]);
  }
 }
}

static void ref_theme_rounded(struct xz_theme_surface s, struct xz_theme_rect r, int radius,
                              uint32_t top, uint32_t bottom, unsigned alpha) {
 int x0, y0, x1, y1;
 if (!alpha || !xz_theme_clip(s, r, &x0, &y0, &x1, &y1)) return;
 radius = xz_theme_radius(r, radius);
 for (int yy = y0; yy < y1; yy++) {
  uint32_t row = xz_theme_mix(top, bottom, (unsigned)((yy - r.y) * 256 / (r.h > 1 ? r.h - 1 : 1)));
  for (int xx = x0; xx < x1; xx++) {
   unsigned a = (alpha * xz_theme_round_cov(r, radius, xx, yy)) >> 8;
   if (!a) continue;
   uint16_t *p = &s.pixels[(size_t)yy * s.stride + (size_t)xx];
   *p = xz_theme_rgb565(xz_theme_mix(xz_theme_rgb888(*p), row, a));
  }
 }
}

static void seed_buf(uint16_t *buf, size_t n, uint32_t s) {
 for (size_t i = 0; i < n; i++) buf[i] = (uint16_t)(rng_next(&s) & 0xffffu);
}

static void test_draw_primitives_and_theme_rounded_parity(void) {
 enum { STRIDE = 104, W = 96, H = 80, N = STRIDE * H };
 uint16_t got[N], want[N];

 /* xz_disc and xz_ring across radii, thicknesses, and boundary clips. */
 static const int centers[][2] = {{48, 40}, {-3, 12}, {97, 40}, {20, -4}, {50, 81}};
 for (size_t ci = 0; ci < sizeof centers / sizeof *centers; ci++) {
  for (int r = 0; r <= 36; r += 3) {
   seed_buf(got, N, 0x12345678u + (uint32_t)r + (uint32_t)ci * 97u);
   memcpy(want, got, sizeof want);
   struct xz_canvas cg = {got, STRIDE, W, H, 0}, cw = {want, STRIDE, W, H, 0};
   xz_disc(cg, centers[ci][0], centers[ci][1], r, 0x29a7ff);
   ref_annulus(cw, centers[ci][0], centers[ci][1], r, 0, 0x29a7ff);
   assert(!memcmp(got, want, sizeof got));
   for (int th = 1; th <= r + 2; th += 4) {
    seed_buf(got, N, 0x87654321u + (uint32_t)(r * 31 + th));
    memcpy(want, got, sizeof want);
    xz_ring(cg, centers[ci][0], centers[ci][1], r, th, 0xff7820);
    ref_annulus(cw, centers[ci][0], centers[ci][1], r, th >= r ? 0 : r - th, 0xff7820);
    assert(!memcmp(got, want, sizeof got));
   }
  }
 }

 /* xz_round_rect across all corner masks, radii, and edge clips. */
 for (unsigned corners = 0; corners <= 15u; corners++) {
  for (int r = 0; r <= 18; r += 3) {
   seed_buf(got, N, 0x55aa0011u + corners * 41u + (uint32_t)r);
   memcpy(want, got, sizeof want);
   struct xz_canvas cg = {got, STRIDE, W, H, 0}, cw = {want, STRIDE, W, H, 0};
   xz_round_rect(cg, -5, 7, 44, 31, r, corners, 0x42e39a);
   ref_round_rect(cw, -5, 7, 44, 31, r, corners, 0x42e39a);
   xz_round_rect(cg, 61, -3, 41, 86, r, corners, 0xe84a5f);
   ref_round_rect(cw, 61, -3, 41, 86, r, corners, 0xe84a5f);
   assert(!memcmp(got, want, sizeof got));
  }
 }

 /* xz_blit_alpha across synthetic masks, real shell_font_big glyphs, negative clips, and INT_MIN/INT_MAX guards. */
 unsigned char mask[19 * 23];
 uint32_t mseed = 0xdeadbeefu;
 for (size_t i = 0; i < sizeof mask; i++) {
  unsigned v = rng_next(&mseed) & 3u;
  mask[i] = v == 0 ? 0 : v == 3 ? 255 : (unsigned char)(rng_next(&mseed) & 255u);
 }
 seed_buf(got, N, 0x13572468u);
 memcpy(want, got, sizeof want);
 struct xz_canvas cg = {got, STRIDE, W, H, 0}, cw = {want, STRIDE, W, H, 0};
 static const int offs[][2] = {{-7, -9}, {0, 0}, {40, 25}, {85, 66}, {-19, 10}, {96, 10}, {10, 80}};
 for (size_t oi = 0; oi < sizeof offs / sizeof *offs; oi++) {
  xz_blit_alpha(cg, offs[oi][0], offs[oi][1], 19, 23, mask, 0xf3c623);
  ref_blit_alpha(cw, offs[oi][0], offs[oi][1], 19, 23, mask, 0xf3c623);
 }
 for (size_t gi = 0; gi < XZ_SHELL_FONT_GLYPHS; gi++) {
  const struct xz_shell_glyph *g = &xz_shell_font_big[gi];
  int gx = -4 + (int)gi * 8, gy = 30;
  xz_blit_alpha(cg, gx + g->x, gy + g->y, g->width, g->height, xz_shell_font_coverage + g->offset, 0xffffff);
  ref_blit_alpha(cw, gx + g->x, gy + g->y, g->width, g->height, xz_shell_font_coverage + g->offset, 0xffffff);
 }
 xz_blit_alpha(cg, INT_MIN, INT_MIN, 19, 23, mask, 0xffffff);
 xz_blit_alpha(cg, INT_MAX, INT_MAX, 19, 23, mask, 0xffffff);
 assert(!memcmp(got, want, sizeof got));

 /* xz_theme_rounded across narrow/corner-only clips, alphas, gradients, and guard canaries. */
 static const unsigned alphas[] = {0, 1, 70, 110, 180, 255, 256};
 static const struct { int cx, cy, cw, ch; } clips[] = {
  {0, 0, W, H},
  {4, 5, 10, 12},   /* entirely inside left corner (r.x + radius > x1) */
  {78, 55, 9, 14},  /* entirely inside right corner (r.x + r.w - radius < x0) */
  {35, 20, 12, 30}, /* entirely inside middle solid span */
  {14, 10, 20, 50}  /* straddles left corner and middle span */
 };
 for (size_t cli = 0; cli < sizeof clips / sizeof *clips; cli++) {
  for (size_t ai = 0; ai < sizeof alphas / sizeof *alphas; ai++) {
   for (int rad = 0; rad <= 26; rad += 5) {
    seed_buf(got, N, 0x2468ace0u + (uint32_t)(cli * 131 + ai * 17 + (size_t)rad));
    for (int y = 0; y < H; y++) {
     for (int x = 0; x < STRIDE; x++) {
      if (x < clips[cli].cx || x >= clips[cli].cx + clips[cli].cw ||
          y < clips[cli].cy || y >= clips[cli].cy + clips[cli].ch) {
       got[y * STRIDE + x] = 0x5a3cu;
      }
     }
    }
    memcpy(want, got, sizeof want);
    struct xz_theme_surface sg = {got, STRIDE, W, H, clips[cli].cx, clips[cli].cy, clips[cli].cw, clips[cli].ch};
    struct xz_theme_surface sw = {want, STRIDE, W, H, clips[cli].cx, clips[cli].cy, clips[cli].cw, clips[cli].ch};
    struct xz_theme_rect rect = {2, 3, 88, 70};
    xz_theme_rounded(sg, rect, rad, 0xe8f0ff, (rad & 1) ? 0xe8f0ff : 0x182848, alphas[ai]);
    ref_theme_rounded(sw, rect, rad, 0xe8f0ff, (rad & 1) ? 0xe8f0ff : 0x182848, alphas[ai]);
    assert(!memcmp(got, want, sizeof got));
    for (int y = 0; y < H; y++) {
     for (int x = 0; x < STRIDE; x++) {
      if (x < clips[cli].cx || x >= clips[cli].cx + clips[cli].cw ||
          y < clips[cli].cy || y >= clips[cli].cy + clips[cli].ch) {
       assert(got[y * STRIDE + x] == 0x5a3cu);
      }
     }
    }
   }
  }
 }
}

/* ---- 3. Unified MODERN split-playhead overview cache + mprotect(PROT_NONE) proof ---- */
static void *alloc_pages(size_t raw_bytes, size_t *mapped_bytes) {
 size_t page = 4096;
#ifdef __linux__
 long ps = sysconf(_SC_PAGESIZE);
 if (ps > 0) page = (size_t)ps;
 *mapped_bytes = ((raw_bytes + page - 1u) / page) * page;
 void *p = mmap(NULL, *mapped_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
 assert(p != MAP_FAILED);
 return p;
#else
 *mapped_bytes = ((raw_bytes + page - 1u) / page) * page;
 void *p = calloc(1, *mapped_bytes);
 assert(p != NULL);
 return p;
#endif
}

static void free_pages(void *p, size_t mapped_bytes) {
#ifdef __linux__
 assert(!munmap(p, mapped_bytes));
#else
 (void)mapped_bytes;
 free(p);
#endif
}

static void uncached_overview_box(struct xz_canvas c, struct xz_shell_rect box, int top_pad, int rail_after,
                                  const struct xz_shell *u, const struct xz_shell_model *m, int deck,
                                  int draw, int played_x) {
 const struct xz_shell_deck *d = (m && deck >= 0 && deck < XZ_SHELL_DECKS) ? &m->deck[deck] : NULL;
 xz_rect(c, box.x, box.y, box.w, box.h, SH_BLACK);
 if (!rail_after) xz_rect(c, box.x, box.y + box.h - 1, box.w, 1, SH_RAIL);
 if (draw && d) {
  struct xz_shell_rect wr = {box.x, box.y + top_pad, box.w, box.h - (top_pad || rail_after ? 1 : 0)};
  sh_deck_overview(c, wr, u, m, d, played_x);
 }
 if (rail_after) xz_rect(c, box.x, box.y + box.h - 1, box.w, 1, SH_RAIL);
}

#ifdef __linux__
/* Protect interior sample pages that ov_wave_fingerprint's 16-point stride never touches, while any full
   or partial overview sample scan reads every page and immediately triggers SIGSEGV. */
static void set_interior_guard_pages(const struct xz_shell_column *cols, uint32_t count, int prot) {
 long ps = sysconf(_SC_PAGESIZE);
 size_t page = ps > 0 ? (size_t)ps : 4096u;
 uintptr_t base = (uintptr_t)cols;
 size_t total_bytes = (size_t)count * sizeof *cols;
 uint32_t step = count <= 16u ? 1u : (count >> 4);
 for (size_t off = 0; off + page <= total_bytes; off += page) {
  uintptr_t lo = base + off, hi = lo + page;
  int touched = 0;
  for (uint32_t i = 0; i < count; i += step) {
   uintptr_t a = (uintptr_t)&cols[i], b = a + sizeof cols[i];
   if (b > lo && a < hi) { touched = 1; break; }
  }
  uintptr_t la = (uintptr_t)&cols[count - 1], lb = la + sizeof cols[count - 1];
  if (lb > lo && la < hi) touched = 1;
  if (!touched) assert(!mprotect((void *)lo, page, prot));
 }
}
#endif

static void test_modern_overview_split_cache_and_mprotect(void) {
#ifdef __linux__
 signal(SIGSEGV, on_unexpected_sample_read);
 signal(SIGBUS, on_unexpected_sample_read);
#endif
 enum { SAMPLES = 55800, OV_SAMPLES = 24000, VALID_BYTES = (SAMPLES + 7) / 8 };
 size_t wave_map = 0, ov_map = 0, stem_map = 0, valid_map = 0;
 struct xz_shell_column *wave_cols = alloc_pages((size_t)SAMPLES * sizeof *wave_cols, &wave_map);
 struct xz_shell_column *ov_cols = alloc_pages((size_t)OV_SAMPLES * sizeof *ov_cols, &ov_map);
 struct xz_shell_column *stem_cols = alloc_pages((size_t)SAMPLES * sizeof *stem_cols, &stem_map);
 uint8_t *stems_valid = alloc_pages(VALID_BYTES, &valid_map);

 uint32_t seed = 0x4d4f4453u;
 for (int i = 0; i < SAMPLES; i++) {
  wave_cols[i] = (struct xz_shell_column){
   (uint8_t)(rng_next(&seed) & 255u),
   (uint8_t)(rng_next(&seed) & 255u),
   (uint8_t)(rng_next(&seed) & 255u)
  };
  stem_cols[i] = (struct xz_shell_column){
   (uint8_t)(rng_next(&seed) & 255u),
   (uint8_t)(rng_next(&seed) & 255u),
   (uint8_t)(rng_next(&seed) & 255u)
  };
 }
 for (int i = 0; i < OV_SAMPLES; i++) {
  ov_cols[i] = (struct xz_shell_column){
   (uint8_t)(rng_next(&seed) & 255u),
   (uint8_t)(rng_next(&seed) & 255u),
   (uint8_t)(rng_next(&seed) & 255u)
  };
 }
 memset(stems_valid, 0xff, VALID_BYTES);
 for (int b = 0; b < VALID_BYTES; b += 7) stems_valid[b] = 0; /* partial progressive stems */

 struct xz_shell u;
 xz_shell_init(&u);
 struct xz_shell_source_model src_model = {0};
 for (int t = 0; t < 2; t++) {
  src_model.device[t].known = (1u << XZ_SHELL_D_STATUS) | (1u << XZ_SHELL_D_NAME);
  src_model.device[t].status = XZ_SHELL_DEVICE_READY;
  src_model.device[t].name = t ? "USB 2" : "USB 1";
 }
 struct xz_shell_browse_row brow = {0};
 brow.kind = XZ_SHELL_ROW_TRACK;
 brow.known = (1u << XZ_SHELL_RF_TITLE) | (1u << XZ_SHELL_RF_BPM) | (1u << XZ_SHELL_RF_KEY);
 brow.title = "Cache Proof";
 brow.bpm_x100 = 12800;
 brow.key = "8A";
 struct xz_shell_browse_model bmodel = {0};
 bmodel.screen = XZ_SHELL_BROWSE;
 bmodel.known = (1u << XZ_SHELL_BF_TOTAL) | (1u << XZ_SHELL_BF_LEVEL);
 bmodel.total = 1;
 bmodel.window_start = 0;
 bmodel.window_count = 1;
 bmodel.rows = &brow;
 bmodel.level_name = "TRACKS";
 struct xz_shell_settings_model set_model = {0};
 struct xz_shell_info_model info_model = {0};

 struct xz_shell_model m;
 memset(&m, 0, sizeof m);
 m.capabilities = XZ_SHELL_CAP_BROWSE | XZ_SHELL_CAP_SOURCE | XZ_SHELL_CAP_SET_SETTING;
 m.deck_count = 4;
 m.play_view_count = 2;
 m.browse = &bmodel;
 m.source = &src_model;
 m.settings_screen = &set_model;
 m.info = &info_model;
 for (int d = 0; d < 4; d++) {
  struct xz_shell_deck *dk = &m.deck[d];
  dk->known = XZ_SHELL_KNOWN(XZ_SHELL_F_LOADED) | XZ_SHELL_KNOWN(XZ_SHELL_F_TITLE) |
              XZ_SHELL_KNOWN(XZ_SHELL_F_BPM) | XZ_SHELL_KNOWN(XZ_SHELL_F_TEMPO) |
              XZ_SHELL_KNOWN(XZ_SHELL_F_ELAPSED) | XZ_SHELL_KNOWN(XZ_SHELL_F_TOTAL) |
              XZ_SHELL_KNOWN(XZ_SHELL_F_TIME_MODE) | XZ_SHELL_KNOWN(XZ_SHELL_F_OVERVIEW) |
              XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_WAVE) | XZ_SHELL_KNOWN(XZ_SHELL_F_STEM_MUTE);
  dk->loaded = 1;
  dk->title = "Overview Split Proof";
  dk->bpm_x100 = 12800;
  dk->total_ms = 240000;
  dk->elapsed_ms = 0;
  dk->overview = (struct xz_shell_wave){ov_cols, OV_SAMPLES, 240000};
  /* Deck 0 uses overview (1200 cols) + stems (55800 cols); Deck 1 uses full 55800-col wave as overview. */
  if (d & 1) dk->overview = (struct xz_shell_wave){wave_cols, SAMPLES, 240000};
  dk->stems = (struct xz_shell_wave){stem_cols, SAMPLES, 240000};
  dk->stems_valid = stems_valid;
  xz_shell_info_player(&info_model.deck[d], dk);
 }

 uint16_t *fb_got = calloc(800 * 480, sizeof *fb_got);
 uint16_t *fb_want = calloc(800 * 480, sizeof *fb_want);
 assert(fb_got && fb_want);
 struct xz_canvas cg = {fb_got, 800, 800, 480, 0};
 struct xz_canvas cw = {fb_want, 800, 800, 480, 0};

 /* Part A: Bit-exact pixel parity of sh_deck_overview_box vs uncached sh_deck_overview across all modes & playheads. */
 static const enum xz_shell_wave_color modes[] = {
  XZ_SHELL_WAVE_BLUE, XZ_SHELL_WAVE_RGB, XZ_SHELL_WAVE_3BAND, XZ_SHELL_WAVE_STEMS
 };
 static const int phs[] = {-1, 0, 1, 19, 137, 250, 438, 439, 440, 500};
 static const struct { int pad, after; } styles[] = {{0, 1}, {1, 0}, {0, 0}};
 struct xz_shell_rect box = {40, 210, 400, 28};
 for (size_t mi = 0; mi < sizeof modes / sizeof *modes; mi++) {
  u.display.wave_color = modes[mi];
  for (int mute_case = 0; mute_case < (modes[mi] == XZ_SHELL_WAVE_STEMS ? 2 : 1); mute_case++) {
   m.deck[0].stem_muted = mute_case ? 4u : 0u;
   sh_wave_colors(&m);
   for (size_t si = 0; si < sizeof styles / sizeof *styles; si++) {
    for (int deck = 0; deck < 2; deck++) {
     for (size_t pi = 0; pi < sizeof phs / sizeof *phs; pi++) {
      memset(fb_got, 0x33, 800 * 480 * sizeof *fb_got);
      memset(fb_want, 0x33, 800 * 480 * sizeof *fb_want);
      sh_deck_overview_box(cg, box, styles[si].pad, styles[si].after, &u, &m, deck, 1, phs[pi]);
      uncached_overview_box(cw, box, styles[si].pad, styles[si].after, &u, &m, deck, 1, phs[pi]);
      assert(!memcmp(fb_got, fb_want, 800 * 480 * sizeof *fb_got));
     }
    }
   }
  }
 }
 m.deck[0].stem_muted = 0;

 /* Part B: Progressive stems_valid invalidation — completing missing stem columns must update rendered pixels. */
 u.display.wave_color = XZ_SHELL_WAVE_STEMS;
 /* Force high stem amplitude in columns 0..559 while overview is 0 there. */
 for (int i = 0; i < 560; i++) stem_cols[i] = (struct xz_shell_column){255, 255, 255};
 for (int i = 0; i < 400; i++) ov_cols[i] = (struct xz_shell_column){0, 0, 0};
 memset(stems_valid, 0, 70);
 memset(fb_got, 0, 800 * 480 * sizeof *fb_got);
 sh_deck_overview_box(cg, box, 0, 0, &u, &m, 0, 1, 140);
 memcpy(fb_want, fb_got, 800 * 480 * sizeof *fb_want);
 memset(stems_valid, 0xff, 70); /* progressive stem worker completes columns 0..559 */
 memset(fb_got, 0, 800 * 480 * sizeof *fb_got);
 sh_deck_overview_box(cg, box, 0, 0, &u, &m, 0, 1, 140);
 assert(memcmp(fb_got, fb_want, 800 * 480 * sizeof *fb_got) != 0);
 memset(fb_want, 0, 800 * 480 * sizeof *fb_want);
 uncached_overview_box(cw, box, 0, 0, &u, &m, 0, 1, 140);
 assert(!memcmp(fb_got, fb_want, 800 * 480 * sizeof *fb_got));

 /* Part C: For each of the 5 MODERN overview screen families (PLAY 2D & 4D, BROWSE 2D & 4D quarters, INFO,
    SOURCE, UTILITY), warm at elapsed_ms = 0, mark interior sample pages PROT_NONE, and sweep playhead across
    the entire track without a single sample rescan! */
 for (int d = 0; d < 4; d++) m.deck[d].stems_valid = NULL;
 static const enum xz_shell_screen screens[] = {
  XZ_SHELL_PLAY, XZ_SHELL_BROWSE, XZ_SHELL_INFO, XZ_SHELL_SOURCE, XZ_SHELL_UTILITY
 };
 for (size_t mi = 0; mi < sizeof modes / sizeof *modes; mi++) {
  u.display.wave_color = modes[mi];
  for (int four = 0; four < 2; four++) {
   m.deck_count = four ? 4 : 2;
   m.play_view_count = four ? 4 : 2;
   for (size_t si = 0; si < sizeof screens / sizeof *screens; si++) {
    u.depth = 1;
    u.stack[0].screen = screens[si];
    for (int d = 0; d < 4; d++) m.deck[d].elapsed_ms = 0;
    xz_shell_render(&u, &m, fb_got, 800);
#ifdef __linux__
    set_interior_guard_pages(wave_cols, SAMPLES, PROT_NONE);
    set_interior_guard_pages(ov_cols, OV_SAMPLES, PROT_NONE);
    /* PLAY's scrolling detail lane (sh_deck_lane) reads d->stems as elapsed_ms advances in STEMS mode;
       all non-PLAY screens have only overviews, and PLAY's overview box itself is checked directly below. */
    if (!(screens[si] == XZ_SHELL_PLAY && modes[mi] == XZ_SHELL_WAVE_STEMS))
     set_interior_guard_pages(stem_cols, SAMPLES, PROT_NONE);
    assert(!mprotect(stems_valid, valid_map, PROT_NONE));
#endif
    for (int step = 0; step <= 12; step++) {
     int32_t ms = step * 20000;
     for (int d = 0; d < 4; d++) m.deck[d].elapsed_ms = ms;
     xz_shell_render(&u, &m, fb_got, 800);
    }
#ifdef __linux__
    if (screens[si] == XZ_SHELL_PLAY && modes[mi] == XZ_SHELL_WAVE_STEMS) {
     set_interior_guard_pages(stem_cols, SAMPLES, PROT_NONE);
     for (int step = 0; step <= 12; step++) {
      for (int d = 0; d < (four ? 4 : 2); d++) {
       struct xz_shell_rect pov = xz_shell_play_rect(&m, XZ_SHELL_R_OVERVIEW, d);
       int ph = pov.x + (step * (pov.w - 1)) / 12;
       sh_deck_overview_box(cg, pov, 1, 0, &u, &m, d, 1, ph);
      }
     }
    }
    set_interior_guard_pages(wave_cols, SAMPLES, PROT_READ | PROT_WRITE);
    set_interior_guard_pages(ov_cols, OV_SAMPLES, PROT_READ | PROT_WRITE);
    set_interior_guard_pages(stem_cols, SAMPLES, PROT_READ | PROT_WRITE);
    assert(!mprotect(stems_valid, valid_map, PROT_READ | PROT_WRITE));
#endif
   }
  }
 }

 free(fb_got);
 free(fb_want);
 free_pages(wave_cols, wave_map);
 free_pages(ov_cols, ov_map);
 free_pages(stem_cols, stem_map);
 free_pages(stems_valid, valid_map);
}

/* ---- 4. Browse list waveform preview (render_preview_cell) pixel parity ---- */
static void ref_preview_cell(struct xz_canvas c, const struct xz_shell_column *preview, uint32_t preview_count,
                             int col_x, int col_w, int row_y) {
 const uint32_t *band = sh_wave_band_rgb();
 int x0 = col_x + 4, w = col_w - 8, h = 38 - 8, base = row_y + 38 - 4;
 xz_rect(c, col_x, row_y, col_w, 38, SH_BLACK);
 for (int x = 0; x < w; x++) {
  uint32_t from = (uint32_t)((uint64_t)x * preview_count / (uint32_t)w);
  uint32_t to = (uint32_t)((uint64_t)(x + 1) * preview_count / (uint32_t)w);
  if (to <= from) to = from + 1u;
  int v0 = 0, v1 = 0, v2 = 0;
  for (uint32_t i = from; i < to && i < preview_count; i++) {
   const struct xz_shell_column *q = &preview[i];
   if (q->low > v0) v0 = q->low;
   if (q->mid > v1) v1 = q->mid;
   if (q->high > v2) v2 = q->high;
  }
  int hh = v2 * h / 255, hm = v1 * h / 255, hl = v0 * h * 4 / 5 / 255;
  if (hh > 0) xz_rect(c, x0 + x, base - hh, 1, hh, band[2]);
  if (hm > 0) xz_rect(c, x0 + x, base - hm, 1, hm, band[1]);
  if (hl > 0) xz_rect(c, x0 + x, base - hl, 1, hl, band[0]);
 }
}

static void test_browse_preview_cell_parity(void) {
 static const uint32_t counts[8] = {1, 2, 7, 103, 104, 105, 397, 1543};
 struct xz_shell_column *pools[8];
 struct xz_shell_browse_row rows[8];
 memset(rows, 0, sizeof rows);
 uint32_t seed = 0x70726576u;
 for (int i = 0; i < 8; i++) {
  pools[i] = calloc(counts[i], sizeof *pools[i]);
  assert(pools[i]);
  for (uint32_t j = 0; j < counts[i]; j++) {
   pools[i][j] = (struct xz_shell_column){
    (uint8_t)(rng_next(&seed) & 255u),
    (uint8_t)(rng_next(&seed) & 255u),
    (uint8_t)(rng_next(&seed) & 255u)
   };
  }
  rows[i].kind = XZ_SHELL_ROW_TRACK;
  rows[i].known = (1u << XZ_SHELL_RF_TITLE) | (1u << XZ_SHELL_RF_PREVIEW);
  rows[i].title = "Preview Parity";
  rows[i].preview = pools[i];
  rows[i].preview_count = counts[i];
 }

 struct xz_shell_browse_model bm;
 memset(&bm, 0, sizeof bm);
 bm.screen = XZ_SHELL_BROWSE;
 bm.known = (1u << XZ_SHELL_BF_TOTAL) | (1u << XZ_SHELL_BF_LEVEL);
 bm.total = 8;
 bm.window_start = 0;
 bm.window_count = 8;
 bm.rows = rows;
 bm.level_name = "TRACKS";

 struct xz_shell u;
 xz_shell_init(&u);
 u.depth = 1;
 u.stack[0].screen = XZ_SHELL_BROWSE;
 u.stack[0].focus = 1; /* list focused */
 u.stack[0].cursor = 8; /* none of rows 0..7 selected, keeping pure preview cell background */
 u.display.wave_color = XZ_SHELL_WAVE_3BAND;

 struct xz_shell_model m;
 memset(&m, 0, sizeof m);
 m.capabilities = XZ_SHELL_CAP_BROWSE;
 m.deck_count = 2;
 m.browse = &bm;
 m.browse_preview = 1;

 uint16_t *fb_got = calloc(800 * 480, sizeof *fb_got);
 uint16_t *fb_ref = calloc(800 * 480, sizeof *fb_ref);
 assert(fb_got && fb_ref);
 xz_shell_render(&u, &m, fb_got, 800);
 sh_wave_colors(&m);
 struct xz_canvas cref = {fb_ref, 800, 800, 480, 0};
 /* On XZ_SHELL_BROWSE, list_x = 64 (RAIL_W), COL_PREVIEW is column 0 with width 112, LIST_Y = 80, ROW_H = 38. */
 for (int i = 0; i < 8; i++) {
  int ry = 80 + i * 38;
  ref_preview_cell(cref, pools[i], counts[i], 64, 112, ry);
  for (int yy = ry; yy < ry + 38; yy++) {
   for (int xx = 64; xx < 64 + 112; xx++) {
    assert(fb_got[yy * 800 + xx] == fb_ref[yy * 800 + xx]);
    (void)to_rgb565;
   }
  }
  free(pools[i]);
 }
 free(fb_got);
 free(fb_ref);
}

int main(void) {
 test_layered_wave_exactness();
 test_draw_primitives_and_theme_rounded_parity();
 test_modern_overview_split_cache_and_mprotect();
 test_browse_preview_cell_parity();
 puts("PASS render optimizations: exact layered heights/spans, AA shapes/glyphs/theme_rounded clip parity, "
      "split MODERN overview cache (0 sample rescans under PROT_NONE + progressive stem invalidation), "
      "and browse waveform preview cell parity");
 return 0;
}
