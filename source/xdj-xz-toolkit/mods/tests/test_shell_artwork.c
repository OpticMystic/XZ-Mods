/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#error Artwork verification requires active assertions
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "../shell_artwork.h"
#include "../shell_library.h"
#include "../settings.h"
#include "../shell/shell.h"
#include "../shell/shell_internal.h"
#include "../shell/shell_browse.h"
#include "../shell/shell_info.h"
#include "../shell/shell_settings.h"
int xz_shrt_shell_owned_setting(int id);

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "../vendor/stb/stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>
#define mkdir(path, mode) _mkdir(path)
#endif

static int ready_count;
static void on_art_ready(void *user) {
 (void)user;
 __atomic_add_fetch(&ready_count, 1, __ATOMIC_RELEASE);
}

static void msleep(unsigned ms) {
 struct timespec ts = { ms / 1000u, (long)(ms % 1000u) * 1000000L };
 nanosleep(&ts, NULL);
}

static int wait_for_result(struct xz_shart *ctx, int slot, uint64_t gen, uint32_t track_id,
                           const char *root, const char *rel, int kind,
                           uint16_t *buf, size_t cap, uint32_t *rev, int *side) {
 for (int tries = 0; tries < 200; tries++) {
  enum xz_shart_status st = xz_shart_query(ctx, slot, gen, track_id, root, rel, kind, buf, cap, rev, side);
  if (st == XZ_SHART_HIT || st == XZ_SHART_MISS_NEG || st == XZ_SHART_INVALID) return (int)st;
  msleep(10);
 }
 return -99;
}

static void write_solid_png(const char *path, int w, int h, unsigned char r, unsigned char g, unsigned char b) {
 unsigned char *px = malloc((size_t)w * (size_t)h * 3u);
 assert(px);
 for (int i = 0; i < w * h; i++) { px[i*3] = r; px[i*3+1] = g; px[i*3+2] = b; }
 assert(stbi_write_png(path, w, h, 3, px, w * 3));
 free(px);
}

static void write_solid_jpg(const char *path, int w, int h, unsigned char r, unsigned char g, unsigned char b) {
 unsigned char *px = malloc((size_t)w * (size_t)h * 3u);
 assert(px);
 for (int i = 0; i < w * h; i++) { px[i*3] = r; px[i*3+1] = g; px[i*3+2] = b; }
 assert(stbi_write_jpg(path, w, h, 3, px, 90));
 free(px);
}

/* The files for the jog displays: which one is taken, and what is refused. */
static struct { int calls, lane; uint64_t cookie[2]; size_t len; uint8_t bytes[XZ_SHART_MAX_FILE_BYTES]; } jog;
static int jog_flag;
static int on_jog_file(void *user, int lane, const uint64_t cookie[2], const uint8_t *bytes, size_t len) {
 assert(user == &jog && (bytes != NULL) == (len != 0) && len <= sizeof(jog.bytes));
 jog.calls++; jog.lane = lane; jog.cookie[0] = cookie[0]; jog.cookie[1] = cookie[1]; jog.len = len;
 if (len) memcpy(jog.bytes, bytes, len);
 __atomic_store_n(&jog_flag, 1, __ATOMIC_RELEASE);
 return 0;
}
static size_t slurp(const char *path, uint8_t *out, size_t cap) {
 FILE *f = fopen(path, "rb");
 assert(f);
 size_t n = fread(out, 1, cap, f);
 fclose(f);
 return n;
}
static void spill(const char *path, const uint8_t *bytes, size_t n) {
 FILE *f = fopen(path, "wb");
 assert(f && fwrite(bytes, 1, n, f) == n);
 fclose(f);
}
static size_t ask(struct xz_shart *ctx, int lane, const char *usb, const char *rel, uint64_t tag) {
 uint64_t cookie[2] = { tag, ~tag };
 __atomic_store_n(&jog_flag, 0, __ATOMIC_RELEASE);
 int rc;
 while ((rc = xz_shart_file(ctx, lane, 0, usb, rel, cookie)) == -2) msleep(1);
 assert(rc == 0);
 for (int i = 0; i < 1000 && !__atomic_load_n(&jog_flag, __ATOMIC_ACQUIRE); i++) msleep(5);
 assert(__atomic_load_n(&jog_flag, __ATOMIC_ACQUIRE) && jog.lane == lane && jog.cookie[0] == tag && jog.cookie[1] == ~tag);
 return jog.len;
}
static void test_jog_files(struct xz_shart *ctx, const char *usb, const char *subdir) {
 static uint8_t small[XZ_SHART_MAX_FILE_BYTES], big[XZ_SHART_MAX_FILE_BYTES], bent[XZ_SHART_MAX_FILE_BYTES];
 char a[512], m[512];
 snprintf(a, sizeof(a), "%s/a1.jpg", subdir);
 snprintf(m, sizeof(m), "%s/a1_m.jpg", subdir);
 write_solid_jpg(a, 80, 80, 200, 10, 10);
 write_solid_jpg(m, 240, 240, 10, 200, 10);
 size_t ns = slurp(a, small, sizeof(small)), nb = slurp(m, big, sizeof(big));
 assert(xz_shart_jpeg_ok(small, ns) && xz_shart_jpeg_ok(big, nb));
 const char *rel = "/PIONEER/Artwork/a1.jpg";
 xz_shart_on_file(ctx, on_jog_file, &jog);
 /* The 240x240 file beside the listed one, unchanged; the listed one when it is missing or damaged. */
 assert(ask(ctx, 0, usb, rel, 11) == nb && !memcmp(jog.bytes, big, nb));
 spill(m, big, nb / 2);
 assert(ask(ctx, 1, usb, rel, 12) == ns && !memcmp(jog.bytes, small, ns));
 memcpy(bent, big, nb); memset(bent + 160, 0, 200); /* tables wiped: the markers no longer line up */
 spill(m, bent, nb);
 assert(ask(ctx, 1, usb, rel, 13) == ns);
 assert(remove(m) == 0 && ask(ctx, 0, usb, rel, 14) == ns);
 /* Nothing usable: an answer without bytes, never a guess. */
 spill(a, small, ns - 2);
 assert(ask(ctx, 0, usb, rel, 15) == 0);
 assert(ask(ctx, 0, usb, "/PIONEER/Artwork/none.jpg", 16) == 0);
 assert(ask(ctx, 0, usb, "/PIONEER/Artwork/../../outside.jpg", 17) == 0);
 assert(ask(ctx, 0, usb, "/PIONEER/Artwork/red.png", 18) == 0);
 assert(ask(ctx, 0, usb, "/PIONEER/Artwork/huge.png", 19) == 0);
 write_solid_jpg(a, 801, 40, 1, 2, 3);
 assert(ask(ctx, 0, usb, rel, 20) == 0);
 write_solid_jpg(a, 800, 40, 1, 2, 3);
 assert(ask(ctx, 0, usb, rel, 21) > 0);
 /* The header rules, on every truncation and every damaged byte of the headers (sanitizers watch the bounds). */
 for (size_t n = 0; n < ns; n++) {
  uint8_t *exact = malloc(n ? n : 1);
  assert(exact);
  memcpy(exact, small, n);
  if (n >= 4) { exact[n - 2] = 0xff; exact[n - 1] = 0xd9; }
  (void)xz_shart_jpeg_ok(exact, n);
  assert(n >= 200 || !xz_shart_jpeg_ok(exact, n < 4 ? n : 4));
  free(exact);
 }
 size_t sof = 2;
 while (!(small[sof + 1] >= 0xc0 && small[sof + 1] <= 0xc3)) sof += 2u + (((size_t)small[sof + 2] << 8) | small[sof + 3]);
 for (size_t i = 0; i < sof + 12; i++) for (int v = 0; v < 256; v++) {
  uint8_t was = small[i];
  small[i] = (uint8_t)v; (void)xz_shart_jpeg_ok(small, ns); small[i] = was;
 }
 small[sof + 9] = 4; assert(!xz_shart_jpeg_ok(small, ns)); /* CMYK */
 small[sof + 9] = 3; small[sof + 5] = 0; small[sof + 6] = 0; assert(!xz_shart_jpeg_ok(small, ns)); /* no height */
 /* The largest file stock's packets can carry, and one byte more. */
 memset(bent, 0, sizeof(bent));
 memcpy(bent, big, nb - 2);
 size_t most = 4784u * 58u - 3u;
 bent[most - 2] = 0xff; bent[most - 1] = 0xd9; assert(xz_shart_jpeg_ok(bent, most));
 bent[most - 1] = 0xff; bent[most] = 0xd9; assert(!xz_shart_jpeg_ok(bent, most + 1));
 uint64_t cookie[2] = { 0, 0 };
 assert(xz_shart_file(NULL, 0, 0, usb, rel, cookie) == -1 && xz_shart_file(ctx, 2, 0, usb, rel, cookie) == -1);
 assert(xz_shart_file(ctx, 0, XZ_SHART_SLOTS, usb, rel, cookie) == -1 && xz_shart_file(ctx, 0, 0, "", rel, cookie) == -1);
 assert(xz_shart_file(ctx, 0, 0, usb, "", cookie) == -1 && xz_shart_file(ctx, 0, 0, usb, rel, NULL) == -1);
 xz_shart_on_file(ctx, NULL, NULL);
 puts("PASS jog cover files: 240x240 first, listed file next, damaged, foreign, oversize and CMYK files refused");
}

static uint32_t pixels_checksum(const uint16_t *p, size_t n) {
 uint32_t h = 2166136261u;
 for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
 return h;
}

static uint16_t surface[XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT];
static uint32_t surf_checksum(void) {
 return pixels_checksum(surface, (size_t)XZ_SHELL_WIDTH * XZ_SHELL_HEIGHT);
}

int main(int argc, char **argv) {
 const char *work = argc > 1 ? argv[1] : "/tmp/xz-art-test";
 char usb[256], outside[384], artdir[384], subdir[384], cmd_path[512], link_path[512];
 snprintf(usb, sizeof(usb), "%s/usb", work);
 snprintf(outside, sizeof(outside), "%s/outside.png", work);
 snprintf(artdir, sizeof(artdir), "%s/PIONEER", usb);
 snprintf(subdir, sizeof(subdir), "%s/PIONEER/Artwork", usb);
 assert(mkdir(work, 0755) == 0 || errno == EEXIST);
 assert(mkdir(usb, 0755) == 0 || errno == EEXIST);
 assert(mkdir(artdir, 0755) == 0 || errno == EEXIST);
 assert(mkdir(subdir, 0755) == 0 || errno == EEXIST);

 /* 1. Generate valid PNG, wide-aspect JPEG, oversize-dim PNG, oversize-byte file, corrupt file, and symlink escape. */
 snprintf(cmd_path, sizeof(cmd_path), "%s/red.png", subdir);
 write_solid_png(cmd_path, 64, 64, 248, 0, 0);

 snprintf(cmd_path, sizeof(cmd_path), "%s/wide.jpg", subdir);
 write_solid_jpg(cmd_path, 120, 40, 0, 252, 0);

 snprintf(cmd_path, sizeof(cmd_path), "%s/tall_big.png", subdir);
 write_solid_png(cmd_path, 1025, 32, 0, 0, 248);

 snprintf(cmd_path, sizeof(cmd_path), "%s/huge.png", subdir);
 {
  FILE *f = fopen(cmd_path, "wb");
  assert(f);
  unsigned char zero[1024];
  memset(zero, 0xAA, sizeof(zero));
  for (int i = 0; i < 513; i++) assert(fwrite(zero, 1, sizeof(zero), f) == sizeof(zero));
  fclose(f);
 }

 snprintf(cmd_path, sizeof(cmd_path), "%s/bad.jpg", subdir);
 {
  FILE *f = fopen(cmd_path, "wb");
  assert(f);
  assert(fwrite("not a real jpeg", 1, 15, f) == 15);
  fclose(f);
 }

 write_solid_png(outside, 32, 32, 0, 0, 248);
#ifndef _WIN32
 snprintf(link_path, sizeof(link_path), "%s/escape.png", subdir);
 unlink(link_path);
 assert(symlink(outside, link_path) == 0);
#else
 (void)link_path;
#endif

 /* 2. Path validation tests (traversal, backslash, symlink outside usb_root). */
 char resolved[1024];
 assert(xz_shart_resolve_path(usb, "/PIONEER/Artwork/red.png", resolved, sizeof(resolved)) == 0);
 assert(xz_shart_resolve_path(usb, "/PIONEER/Artwork/../../outside.png", resolved, sizeof(resolved)) != 0);
 assert(xz_shart_resolve_path(usb, "/PIONEER/Artwork/../Artwork/red.png", resolved, sizeof(resolved)) != 0);
 assert(xz_shart_resolve_path(usb, "PIONEER\\Artwork\\red.png", resolved, sizeof(resolved)) != 0);
#ifndef _WIN32
 assert(xz_shart_resolve_path(usb, "/PIONEER/Artwork/escape.png", resolved, sizeof(resolved)) != 0);
#endif
 assert(xz_shart_resolve_path(usb, "", resolved, sizeof(resolved)) != 0);
 assert(xz_shart_resolve_path(usb, "/", resolved, sizeof(resolved)) != 0);

 struct xz_shart *ctx = xz_shart_create(on_art_ready, NULL);
 assert(ctx);

 /* 3. Async decode PNG thumb + JPEG wide-aspect cover (letterboxed black top/bottom, green center). */
 uint16_t thumb[XZ_SHART_THUMB_SIDE * XZ_SHART_THUMB_SIDE];
 uint16_t cover[XZ_SHART_COVER_SIDE * XZ_SHART_COVER_SIDE];
 uint32_t rev = 0;
 int side = 0;
 assert(wait_for_result(ctx, 0, 100, 1, usb, "/PIONEER/Artwork/red.png", XZ_SHART_KIND_THUMB,
                        thumb, sizeof(thumb)/sizeof(*thumb), &rev, &side) == XZ_SHART_HIT);
 assert(side == XZ_SHART_THUMB_SIDE && rev > 0);
 assert((thumb[0] >> 11) >= 28 && ((thumb[0] >> 5) & 0x3f) <= 2 && (thumb[0] & 0x1f) <= 2);

 uint32_t rev2 = 0;
 assert(wait_for_result(ctx, 0, 100, 2, usb, "/PIONEER/Artwork/wide.jpg", XZ_SHART_KIND_COVER,
                        cover, sizeof(cover)/sizeof(*cover), &rev2, &side) == XZ_SHART_HIT);
 assert(side == XZ_SHART_COVER_SIDE && rev2 > 0);
 /* Top/bottom letterbox rows must be black, middle row green. */
 assert(cover[5 * XZ_SHART_COVER_SIDE + XZ_SHART_COVER_SIDE / 2] == 0);
 uint16_t center_px = cover[(XZ_SHART_COVER_SIDE / 2) * XZ_SHART_COVER_SIDE + XZ_SHART_COVER_SIDE / 2];
 assert(((center_px >> 5) & 0x3f) >= 56 && (center_px >> 11) <= 3);

 /* Cover decode also warms thumb cache for the same track. */
 uint32_t rev2t = 0;
 assert(xz_shart_query(ctx, 0, 100, 2, usb, "/PIONEER/Artwork/wide.jpg", XZ_SHART_KIND_THUMB,
                       thumb, sizeof(thumb)/sizeof(*thumb), &rev2t, &side) == XZ_SHART_HIT);
 assert(side == XZ_SHART_THUMB_SIDE && rev2t > 0);

 /* 4. Oversize dimensions, oversize bytes, corrupt file -> MISS_NEG + negative cache avoids re-decoding. */
 assert(wait_for_result(ctx, 0, 100, 3, usb, "/PIONEER/Artwork/tall_big.png", XZ_SHART_KIND_THUMB,
                        thumb, sizeof(thumb)/sizeof(*thumb), &rev, &side) == XZ_SHART_MISS_NEG);
 assert(wait_for_result(ctx, 0, 100, 4, usb, "/PIONEER/Artwork/huge.png", XZ_SHART_KIND_THUMB,
                        thumb, sizeof(thumb)/sizeof(*thumb), &rev, &side) == XZ_SHART_MISS_NEG);
 assert(wait_for_result(ctx, 0, 100, 5, usb, "/PIONEER/Artwork/bad.jpg", XZ_SHART_KIND_THUMB,
                        thumb, sizeof(thumb)/sizeof(*thumb), &rev, &side) == XZ_SHART_MISS_NEG);
 struct xz_shart_stats st1, st2;
 assert(xz_shart_stats(ctx, &st1) == 0 && st1.decodes_fail == 3);
 /* Second lookup hits negative cache immediately without extra worker decode failure. */
 assert(xz_shart_query(ctx, 0, 100, 5, usb, "/PIONEER/Artwork/bad.jpg", XZ_SHART_KIND_THUMB,
                       thumb, sizeof(thumb)/sizeof(*thumb), &rev, &side) == XZ_SHART_MISS_NEG);
 msleep(20);
 assert(xz_shart_stats(ctx, &st2) == 0 && st2.decodes_fail == 3);

#ifndef _WIN32
 /* Symlink outside usb_root returns MISS_NEG cleanly and counts invalid_paths. */
 assert(wait_for_result(ctx, 0, 100, 6, usb, "/PIONEER/Artwork/escape.png", XZ_SHART_KIND_THUMB,
                        thumb, sizeof(thumb)/sizeof(*thumb), &rev, &side) == XZ_SHART_MISS_NEG);
 assert(xz_shart_stats(ctx, &st2) == 0 && st2.invalid_paths >= 1);
#endif

 test_jog_files(ctx, usb, subdir);

 /* 5. LRU eviction beyond 64 thumbs and 8 covers + slot invalidation. */
 for (uint32_t i = 0; i < 72; i++) {
  char rel[64];
  snprintf(rel, sizeof(rel), "/PIONEER/Artwork/t%u.png", i);
  snprintf(cmd_path, sizeof(cmd_path), "%s/t%u.png", subdir, i);
  write_solid_png(cmd_path, 16, 16, (unsigned char)(i * 3), 100, 200);
  uint32_t r = 0;
  assert(wait_for_result(ctx, 0, 100, 1000 + i, usb, rel, XZ_SHART_KIND_THUMB,
                         thumb, sizeof(thumb)/sizeof(*thumb), &r, &side) == XZ_SHART_HIT);
 }
 for (uint32_t i = 0; i < 12; i++) {
  char rel[64];
  snprintf(rel, sizeof(rel), "/PIONEER/Artwork/c%u.png", i);
  snprintf(cmd_path, sizeof(cmd_path), "%s/c%u.png", subdir, i);
  write_solid_png(cmd_path, 16, 16, 20, (unsigned char)(i * 20), 220);
  uint32_t r = 0;
  assert(wait_for_result(ctx, 0, 100, 2000 + i, usb, rel, XZ_SHART_KIND_COVER,
                         cover, sizeof(cover)/sizeof(*cover), &r, &side) == XZ_SHART_HIT);
 }
 assert(xz_shart_stats(ctx, &st2) == 0 && st2.thumb_entries == 64 && st2.cover_entries == 8);

 /* Slot 1 unaffected by invalidating slot 0. */
 uint32_t s1_rev = 0;
 assert(wait_for_result(ctx, 1, 55, 77, usb, "/PIONEER/Artwork/red.png", XZ_SHART_KIND_THUMB,
                        thumb, sizeof(thumb)/sizeof(*thumb), &s1_rev, &side) == XZ_SHART_HIT);
 xz_shart_invalidate_slot(ctx, 0);
 assert(xz_shart_stats(ctx, &st2) == 0 && st2.thumb_entries == 1 && st2.cover_entries == 0);
 assert(xz_shart_query(ctx, 1, 55, 77, usb, "/PIONEER/Artwork/red.png", XZ_SHART_KIND_THUMB,
                       thumb, sizeof(thumb)/sizeof(*thumb), &s1_rev, &side) == XZ_SHART_HIT);

 /* 6. Settings + shell UI integration: XZ_HIDE_ARTWORK=32 toggle changes rendered pixels & info_player. */
 struct xz_settings cfg;
 xz_settings_default(&cfg);
 assert((cfg.hidden_parts & XZ_HIDE_ARTWORK) == 0);
 cfg.hidden_parts = XZ_HIDDEN_PARTS_MAX;
 assert(cfg.hidden_parts == XZ_HIDDEN_PARTS_MAX);
 char serialized[1024];
 int nbytes = xz_settings_format(&cfg, serialized, sizeof(serialized));
 assert(nbytes > 0 && nbytes < 1023);
 struct xz_settings parsed;
 assert(xz_settings_parse(serialized, &parsed) == 0 && parsed.hidden_parts == XZ_HIDDEN_PARTS_MAX);

 struct xz_shell u;
 xz_shell_init(&u);
 assert(!u.display.artwork_hidden);
 struct xz_shell_setting_item item;
 assert(sh_settings_item(&u, &(struct xz_shell_model){0}, XZ_SHELL_ITEM_ARTWORK, &item));
 assert(item.current == 0 && !strcmp(item.label, "ALBUM ARTWORK"));
 struct xz_shell_action acts[XZ_SHELL_ACTIONS];
 assert(sh_settings_set(&u, XZ_SHELL_ITEM_ARTWORK, 1, acts) == 1);
 assert(u.display.artwork_hidden == 1 && acts[0].id == XZ_SHELL_ITEM_ARTWORK && acts[0].value == 1);
 assert(xz_shell_restore_setting(&u, XZ_SHELL_ITEM_ARTWORK, 0) && u.display.artwork_hidden == 0);
 assert(!xz_shell_restore_setting(&u, XZ_SHELL_ITEM_ARTWORK, 2));
 assert(xz_shrt_shell_owned_setting(XZ_SHELL_ITEM_ARTWORK));

 struct xz_shell_browse_row rows[1];
 memset(rows, 0, sizeof(rows));
 rows[0].kind = XZ_SHELL_ROW_TRACK;
 rows[0].id = 1;
 rows[0].title = "Track One";
 rows[0].artist = "Artist One";
 rows[0].artwork = thumb;
 rows[0].artwork_side = XZ_SHART_THUMB_SIDE;
 rows[0].known = (1u << XZ_SHELL_RF_TITLE) | (1u << XZ_SHELL_RF_ARTIST) | (1u << XZ_SHELL_RF_ARTWORK);

 struct xz_shell_browse_model bm = {
  .screen = XZ_SHELL_BROWSE, .category = XZ_SHELL_CAT_TRACK,
  .total = 1, .window_start = 0, .window_count = 1, .rows = rows,
  .column_count = 1, .columns = { XZ_SHELL_COL_TITLE },
  .known = (1u << XZ_SHELL_BF_CATEGORY) | (1u << XZ_SHELL_BF_TOTAL) | (1u << XZ_SHELL_BF_LIST) | (1u << XZ_SHELL_BF_COLUMNS),
 };
 struct xz_shell_model sm = { .deck_count = 2, .browse = &bm };
 memset(&u, 0, sizeof(u));
 xz_shell_init(&u);
 u.stack[0].screen = XZ_SHELL_BROWSE;
 u.depth = 1;
 xz_shell_render_frame(&u, &sm, surface, XZ_SHELL_WIDTH);
 uint32_t with_art = surf_checksum();
 assert(xz_shell_restore_setting(&u, XZ_SHELL_ITEM_ARTWORK, 1));
 xz_shell_render_frame(&u, &sm, surface, XZ_SHELL_WIDTH);
 uint32_t hidden_art = surf_checksum();
 assert(with_art != hidden_art);

 struct xz_shell_info_track info;
 struct xz_shell_deck d = { .loaded = 1, .title = "A", .artwork = cover, .artwork_side = XZ_SHART_COVER_SIDE,
                            .known = XZ_SHELL_KNOWN(XZ_SHELL_F_LOADED) | XZ_SHELL_KNOWN(XZ_SHELL_F_TITLE) | XZ_SHELL_KNOWN(XZ_SHELL_F_ARTWORK) };
 xz_shell_info_player(&info, &d);
 assert((info.known & XZ_SHELL_KNOWN(XZ_SHELL_I_ARTWORK)) && info.artwork == cover && info.artwork_side == XZ_SHART_COVER_SIDE);

 xz_shart_destroy(ctx);
 puts("PASS shell artwork: PNG/JPEG decode, aspect RGB565, path/symlink/size/dim bounds, LRU, negative cache, toggle & INFO");
 return 0;
}
