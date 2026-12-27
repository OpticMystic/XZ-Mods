/* SPDX-License-Identifier: MIT */
/* End-to-end regression test for GitHub #15: Rekordbox PWV6/PWV7 store
   (low, mid, high), which must reach sh_wave_lane / sh_wave_overview without
   rotation so MODERN RGB maps low->red, mid->green, high->blue. */
#ifdef NDEBUG
#error RGB wave band regression test requires active assertions
#endif
#include "../shell_analysis.h"
#include "../shell/shell_internal.h"
#include "../ui/layered_wave_source.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0755)
#endif

static void be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static size_t write_pmai(uint8_t *buf) {
    memcpy(buf, "PMAI", 4);
    be32(buf + 4, 28);
    be32(buf + 8, 28);
    memset(buf + 12, 0, 16);
    return 28;
}

static size_t write_pwv_section(uint8_t *buf, const char tag[4], uint32_t header_len,
                                const uint8_t *cols, uint32_t count) {
    memcpy(buf, tag, 4);
    be32(buf + 4, header_len);
    be32(buf + 8, header_len + count * 3);
    be32(buf + 12, 3);
    be32(buf + 16, count);
    if (header_len > 20) memset(buf + 20, 0, header_len - 20);
    memcpy(buf + header_len, cols, (size_t)count * 3);
    return header_len + (size_t)count * 3;
}

static void write_file(const char *path, const uint8_t *data, size_t n) {
    FILE *f = fopen(path, "wb");
    assert(f);
    assert(fwrite(data, 1, n, f) == n);
    assert(!fclose(f));
}

static void unpack_rgb565(uint16_t px, int *r, int *g, int *b) {
    *r = (int)(((px >> 11) & 31u) * 255u / 31u);
    *g = (int)(((px >> 5) & 63u) * 255u / 63u);
    *b = (int)((px & 31u) * 255u / 31u);
}

static uint16_t draw_lane_center(const struct xz_shell_column *col, enum xz_shell_wave_color mode, int offset_y) {
    uint16_t pixels[101];
    memset(pixels, 0, sizeof pixels);
    struct xz_shell_wave wave = {.columns = col, .count = 1, .span_ms = 1000};
    sh_wave_lane((struct xz_canvas){pixels, 1, 1, 101, 0},
                 (struct xz_shell_rect){0, 0, 1, 101}, 50, &wave, mode, 0, 1);
    return pixels[50 - offset_y];
}

static uint16_t draw_overview_pixel(const struct xz_shell_column *col, enum xz_shell_wave_color mode, int y) {
    uint16_t pixels[100];
    memset(pixels, 0, sizeof pixels);
    struct xz_shell_wave wave = {.columns = col, .count = 1, .span_ms = 1000};
    sh_wave_overview((struct xz_canvas){pixels, 1, 1, 100, 0},
                     (struct xz_shell_rect){0, 0, 1, 100}, &wave, mode, 0);
    return pixels[y];
}

int main(void) {
    const char *dir = "rgb-wave-bands-fixture";
    char path[256];
    MKDIR(dir);

    /* Four known Rekordbox (low, mid, high) columns. */
    static const uint8_t fixture_cols[4 * 3] = {
        220,   0,   0, /* 0: pure low (bass) */
          0, 220,   0, /* 1: pure mid */
          0,   0, 220, /* 2: pure high */
        200, 120,  40, /* 3: bass-heavy club track */
    };

    static uint8_t buf[2048];
    size_t n = write_pmai(buf);
    n += write_pwv_section(buf + n, "PWV7", 24, fixture_cols, 4);
    n += write_pwv_section(buf + n, "PWV6", 20, fixture_cols, 4);
    be32(buf + 8, (uint32_t)n);
    snprintf(path, sizeof path, "%s/ANLZ0000.2EX", dir);
    write_file(path, buf, n);

    struct xz_wave_load pwv7 = {0};
    assert(!xz_shana_three_band(dir, &pwv7));
    assert(pwv7.count == 4 && pwv7.bands);
    assert(memcmp(pwv7.bands, fixture_cols, sizeof fixture_cols) == 0);

    uint8_t *pwv6 = NULL;
    uint32_t pwv6_count = 0;
    assert(!xz_shana_preview(dir, &pwv6, &pwv6_count));
    assert(pwv6_count == 4 && pwv6);
    assert(memcmp(pwv6, fixture_cols, sizeof fixture_cols) == 0);

    struct xz_shell_column cols[4];
    for (int i = 0; i < 4; i++) {
        cols[i] = (struct xz_shell_column){pwv7.bands[i * 3], pwv7.bands[i * 3 + 1], pwv7.bands[i * 3 + 2]};
    }

    struct xz_shell_model model = {0};
    sh_wave_colors(&model);

    int r, g, b;
    /* MODERN RGB mode: low -> red, mid -> green, high -> blue, bass-heavy -> red-dominant. */
    unpack_rgb565(draw_lane_center(&cols[0], XZ_SHELL_WAVE_RGB, 0), &r, &g, &b);
    assert(r > 200 && g < 30 && b < 30);
    unpack_rgb565(draw_lane_center(&cols[1], XZ_SHELL_WAVE_RGB, 0), &r, &g, &b);
    assert(g > 200 && r < 30 && b < 30);
    unpack_rgb565(draw_lane_center(&cols[2], XZ_SHELL_WAVE_RGB, 0), &r, &g, &b);
    assert(b > 200 && r < 30 && g < 30);
    unpack_rgb565(draw_lane_center(&cols[3], XZ_SHELL_WAVE_RGB, 0), &r, &g, &b);
    assert(r > g && g > b);

    /* Overview in RGB mode matches lane ordering. */
    unpack_rgb565(draw_overview_pixel(&cols[0], XZ_SHELL_WAVE_RGB, 90), &r, &g, &b);
    assert(r > 200 && g < 30 && b < 30);
    unpack_rgb565(draw_overview_pixel(&cols[3], XZ_SHELL_WAVE_RGB, 90), &r, &g, &b);
    assert(r > g && g > b);

    /* MODERN BLUE mode: whitens on highs (col 2), not on lows (col 0) or mids (col 1). */
    int rl, gl, bl, rm, gm, bm, rh, gh, bh;
    unpack_rgb565(draw_lane_center(&cols[0], XZ_SHELL_WAVE_BLUE, 0), &rl, &gl, &bl);
    unpack_rgb565(draw_lane_center(&cols[1], XZ_SHELL_WAVE_BLUE, 0), &rm, &gm, &bm);
    unpack_rgb565(draw_lane_center(&cols[2], XZ_SHELL_WAVE_BLUE, 0), &rh, &gh, &bh);
    assert(rh > rl && gh > gl && rh > rm && gh > gm);

    /* MODERN 3-BAND mode: low -> blue, mid -> amber, high -> white. */
    unpack_rgb565(draw_lane_center(&cols[0], XZ_SHELL_WAVE_3BAND, 10), &r, &g, &b);
    assert(b > r && b > 150);
    unpack_rgb565(draw_lane_center(&cols[1], XZ_SHELL_WAVE_3BAND, 10), &r, &g, &b);
    assert(r > g && g > b && r > 180);
    unpack_rgb565(draw_lane_center(&cols[2], XZ_SHELL_WAVE_3BAND, 2), &r, &g, &b);
    assert(r > 200 && g > 200 && b > 200);

    xz_wave_load_free(&pwv7);
    free(pwv6);
    remove(path);
    remove(dir);
    puts("PASS rgb wave bands: PWV7/PWV6 low/mid/high preserved through sh_wave_lane and sh_wave_overview (RGB, BLUE, 3BAND)");
    return 0;
}

/* layered_wave_source.c's prepared-stems lookup is not used here. */
struct xz_oc_open_options;
int xz_oc_bundle_with(const char *source, char *folder, size_t capacity, const struct xz_oc_open_options *options) { (void)options;
    (void)source; (void)folder; (void)capacity;
    return -1;
}
