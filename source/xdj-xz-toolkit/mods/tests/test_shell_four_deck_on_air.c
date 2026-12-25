/* SPDX-License-Identifier: MIT */
/* Runtime host test of 4-deck ON AIR in MODERN (shell_runtime.c included directly against fake firmware 1.26
   memory): G_ON_AIR / G_ON_AIR_4CH code guards, stable double-read of MixerCpuCom +0x194, CH1..CH4 byte order
   (bytes 3..0 = CH1..CH4), UTILITY ON AIR DISPLAY OFF/unread, route_up=0 vs 1, and rendered badge pixels on
   Decks 3 & 4 identically to Decks 1 & 2. */
#ifdef NDEBUG
#error Four-deck ON AIR tests require active assertions
#endif
#include "../shell_runtime.c"
#include "../shell/shell_internal.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- fake firmware 1.26 memory ---- */
struct region { uint32_t at, n; unsigned char *bytes; };
static struct region mem[32];
static unsigned regions;
static int flip_root, flip_word;
static unsigned root_reads, word_reads;

static void map(uint32_t at, uint32_t n) {
 assert(regions < sizeof mem / sizeof *mem);
 mem[regions].at = at;
 mem[regions].n = n;
 mem[regions].bytes = calloc(1, n);
 assert(mem[regions].bytes != NULL);
 regions++;
}
static unsigned char *at_ptr(uint32_t a, size_t n) {
 for (unsigned i = 0; i < regions; i++)
  if (a >= mem[i].at && (uint64_t)a + n <= (uint64_t)mem[i].at + mem[i].n)
   return mem[i].bytes + (a - mem[i].at);
 return NULL;
}
static void put(uint32_t a, const void *p, size_t n) {
 unsigned char *d = at_ptr(a, n);
 assert(d != NULL);
 memcpy(d, p, n);
}
static void put32(uint32_t a, uint32_t v) { put(a, &v, 4); }

int xz_read_memory(uint32_t a, void *out, size_t n) {
 unsigned char *s = at_ptr(a, n);
 if (!s) return -1;
 memcpy(out, s, n);
 if (a == ON_AIR_ROOT && flip_root && (++root_reads & 1u) == 0u) {
  uint32_t v = 0x3200000u;
  memcpy(out, &v, 4);
 }
 if (a == 0x3101194u && flip_word && (++word_reads & 1u) == 0u) {
  uint32_t v = 0x01010101u;
  memcpy(out, &v, 4);
 }
 return 0;
}

static struct xz_extra_decks sample;
int xz_extra_decks_snapshot(struct xz_extra_decks *out) { *out = sample; return sample.route_up; }
int xz_extra_decks_snapshot_held(struct xz_extra_decks *out, struct xz_extra_analysis_hold *h) {
 (void)h;
 return xz_extra_decks_snapshot(out);
}
void xz_extra_decks_release_analysis(struct xz_extra_decks *out, struct xz_extra_analysis_hold *h) {
 (void)h;
 for (unsigned i = 0; i < 2; i++) { out->deck[i].wave.columns = NULL; out->deck[i].grid = NULL; }
}
int xz_native_four_mixer_order(void) { return 0; }
void xz_log(const char *message) { (void)message; }
int xz_arcade_native_clock_valid(xz_arcade_memory_read r, void *ctx) { (void)r; (void)ctx; return 0; }
const struct xz_shlib_track *xz_shlib_track(const struct xz_shlib *l, uint32_t id) { (void)l; (void)id; return NULL; }
const char *xz_shlib_text(const struct xz_shlib *l, uint32_t off) { (void)l; (void)off; return ""; }

static uint16_t pixels_a[XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT];
static uint16_t pixels_b[XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT];
static uint16_t rgb565(uint32_t c) { return (uint16_t)(((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) | ((c >> 3) & 31)); }
static int count_color(const uint16_t *f, struct xz_shell_rect r, uint32_t color) {
 int n = 0;
 for (int y = r.y; y < r.y + r.h; y++)
  for (int x = r.x; x < r.x + r.w; x++)
   n += f[y * XZ_SHELL_WIDTH + x] == rgb565(color);
 return n;
}

static void setup_firmware(void) {
 map(0xc8728u, 16); put(0xc8728u, mixer_on_air_code, 16);
 map(0xc87b8u, 4);  put32(0xc87b8u, ON_AIR_ROOT);
 map(0x25c8e0u, 16); put(0x25c8e0u, onair_state_code, 16);
 for (int i = 0; i < 4; i++) {
  map(onair_4ch_loads[i].at, 4);
  put(onair_4ch_loads[i].at, onair_4ch_loads[i].code, 4);
 }
 map(ON_AIR_ROOT, 4);   put32(ON_AIR_ROOT, 0x3100000u);
 map(0x3100000u, 0x60); put32(0x3100050u, 0x3101000u);
 map(0x3101000u, 0x1a4);
}

static void init_decks(void) {
 memset(&model, 0, sizeof model);
 memset(&shell, 0, sizeof shell);
 memset(&sample, 0, sizeof sample);
 xz_shell_init(&shell);
 xz_deck_layout_load(XZ_LAYOUT_FOUR);
 extra_reset();
 sample.route_up = 1;
 for (int i = 0; i < 2; i++) {
  model.deck[i].known = K(LOADED) | K(TITLE) | K(TOTAL) | K(ELAPSED);
  model.deck[i].loaded = 1;
  model.deck[i].title = i ? "Deck 2" : "Deck 1";
  model.deck[i].total_ms = 240000;
  model.deck[i].elapsed_ms = 30000;
  sample.deck[i].known = XZ_EXTRA_KNOWN(XZ_EXTRA_F_TITLE) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_TOTAL) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_ELAPSED);
  sample.deck[i].loaded = 1;
  snprintf(sample.deck[i].title, sizeof sample.deck[i].title, "Deck %d", i + 3);
  sample.deck[i].total_ms = 240000;
  sample.deck[i].elapsed_ms = 30000;
 }
}

int main(void) {
 setup_firmware();
 check_guards();
 assert(has(G_ON_AIR) && has(G_ON_AIR_4CH));

 /* Exact byte/bit layout of MixerCpuCom +0x194 (little-endian word, bytes 3..0 = CH1..CH4). */
 init_decks();
 util_on_air_display = 1;
 for (unsigned mask = 0; mask < 16u; mask++) {
  unsigned char raw[4] = {
   (unsigned char)((mask >> 3) & 1u), /* byte 0: CH4 (Deck 4) */
   (unsigned char)((mask >> 2) & 1u), /* byte 1: CH3 (Deck 3) */
   (unsigned char)((mask >> 1) & 1u), /* byte 2: CH2 (Deck 2) */
   (unsigned char)((mask >> 0) & 1u), /* byte 3: CH1 (Deck 1) */
  };
  put(0x3101194u, raw, 4);
  on_air_valid = read_on_air_word(&on_air_word);
  assert(on_air_valid);
  for (int d = 0; d < 2; d++) {
   int on = xz_shrt_on_air(on_air_word, d, util_on_air_display);
   assert(on == (int)((mask >> d) & 1u));
   model.deck[d].on_air = on;
   model.deck[d].known |= K(ON_AIR);
  }
  extra_refresh_locked(1000);
  assert(model.deck_count == 4);
  for (int d = 0; d < 4; d++) {
   assert((model.deck[d].known & K(ON_AIR)) && model.deck[d].on_air == (int)((mask >> d) & 1u));
  }
 }

 /* Render verification: Decks 3 & 4 show the SH_RED ON AIR badge identically to Decks 1 & 2. */
 {
  unsigned char all_off[4] = {0, 0, 0, 0};
  put(0x3101194u, all_off, 4);
  on_air_valid = read_on_air_word(&on_air_word);
  assert(on_air_valid);
  for (int d = 0; d < 2; d++) { model.deck[d].on_air = xz_shrt_on_air(on_air_word, d, util_on_air_display); model.deck[d].known |= K(ON_AIR); }
  extra_refresh_locked(1100);
  assert(xz_shell_render(&shell, &model, pixels_a, XZ_SHELL_WIDTH));

  unsigned char ch34_on[4] = {1, 1, 0, 0}; /* byte 0 = CH4 ON, byte 1 = CH3 ON */
  put(0x3101194u, ch34_on, 4);
  on_air_valid = read_on_air_word(&on_air_word);
  assert(on_air_valid);
  for (int d = 0; d < 2; d++) { model.deck[d].on_air = xz_shrt_on_air(on_air_word, d, util_on_air_display); model.deck[d].known |= K(ON_AIR); }
  extra_refresh_locked(1200);
  assert(model.deck[0].on_air == 0 && model.deck[1].on_air == 0 && model.deck[2].on_air == 1 && model.deck[3].on_air == 1);
  assert(xz_shell_render(&shell, &model, pixels_b, XZ_SHELL_WIDTH));

  for (int d = 0; d < 4; d++) {
   struct xz_shell_rect lane = xz_shell_play_rect(&model, XZ_SHELL_R_LANE, d);
   struct xz_shell_rect corner = {lane.x + lane.w - 80, lane.y + 20, 80, 22};
   int off_red = count_color(pixels_a, corner, SH_RED);
   int on_red = count_color(pixels_b, corner, SH_RED);
   if (d >= 2) assert(on_red > off_red + 100);
   else assert(on_red == off_red);
  }
 }

 /* UTILITY ON AIR DISPLAY OFF hides ON AIR on all 4 decks even with all 4 channels live. */
 {
  unsigned char all_on[4] = {1, 1, 1, 1};
  put(0x3101194u, all_on, 4);
  util_on_air_display = 0;
  on_air_valid = read_on_air_word(&on_air_word);
  assert(on_air_valid);
  for (int d = 0; d < 2; d++) { model.deck[d].on_air = xz_shrt_on_air(on_air_word, d, util_on_air_display); model.deck[d].known |= K(ON_AIR); }
  extra_refresh_locked(1300);
  for (int d = 0; d < 4; d++) assert((model.deck[d].known & K(ON_AIR)) && model.deck[d].on_air == 0);
  assert(xz_shell_render(&shell, &model, pixels_b, XZ_SHELL_WIDTH));
  for (int d = 2; d < 4; d++) {
   struct xz_shell_rect lane = xz_shell_play_rect(&model, XZ_SHELL_R_LANE, d);
   struct xz_shell_rect corner = {lane.x + lane.w - 80, lane.y + 20, 80, 22};
   assert(count_color(pixels_b, corner, SH_RED) == count_color(pixels_a, corner, SH_RED));
  }
 }

 /* UTILITY ON AIR DISPLAY unread leaves ON AIR unknown on Decks 3 & 4. */
 util_on_air_display = -1;
 extra_refresh_locked(1400);
 assert(!(model.deck[2].known & K(ON_AIR)) && !model.deck[2].on_air);
 assert(!(model.deck[3].known & K(ON_AIR)) && !model.deck[3].on_air);

 /* Route down clears Decks 3 & 4 ON AIR even when display is ON and CH3/CH4 are live. */
 util_on_air_display = 1;
 sample.route_up = 0;
 extra_refresh_locked(1500);
 assert(model.deck_count == 2 && !(model.deck[2].known & K(ON_AIR)) && !(model.deck[3].known & K(ON_AIR)));

 /* Unstable root pointer or torn word read is rejected cleanly. */
 sample.route_up = 1;
 flip_root = 1; root_reads = 0;
 assert(!read_on_air_word(&on_air_word));
 flip_root = 0;
 {
  unsigned char ch3_only[4] = {0, 1, 0, 0};
  put(0x3101194u, ch3_only, 4);
 }
 flip_word = 1; word_reads = 0;
 assert(!read_on_air_word(&on_air_word));
 flip_word = 0;
 on_air_valid = 0;
 extra_refresh_locked(1600);
 assert(!(model.deck[2].known & K(ON_AIR)) && !(model.deck[3].known & K(ON_AIR)));

 /* Mismatched UiGetMixerOnAir4ch code byte disables G_ON_AIR_4CH while keeping G_ON_AIR. */
 {
  unsigned char bad[4] = {0x00, 0x00, 0xdd, 0xe5};
  put(0xc8874u, bad, 4);
  check_guards();
  assert(has(G_ON_AIR) && !has(G_ON_AIR_4CH));
  on_air_valid = read_on_air_word(&on_air_word);
  assert(on_air_valid);
  extra_refresh_locked(1700);
  assert(!(model.deck[2].known & K(ON_AIR)) && !(model.deck[3].known & K(ON_AIR)));
 }

 for (unsigned i = 0; i < regions; i++) free(mem[i].bytes);
 puts("PASS shell_runtime 4-deck ON AIR: guards, stable reads, CH1..CH4 bytes, display OFF/unread, route_up, and render");
 return 0;
}
