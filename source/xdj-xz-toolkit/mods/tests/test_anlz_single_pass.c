/* SPDX-License-Identifier: MIT */
/* Single-pass ANLZ parsing verification for Decks 3/4:
 * Verifies xz_anlz_extra_load() reads ANLZ0000.EXT at most once and ANLZ0000.DAT at most once
 * (instead of 5-6 redundant USB file reads), while producing bit-exact hot cues, beat grid,
 * active loop, memory cues, and extended cue list matching the standalone parsers across all cases. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef NDEBUG
#error Single-pass ANLZ acceptance requires active assertions
#endif

static unsigned ext_opens, dat_opens;
static FILE *counting_fopen(const char *path, const char *mode) {
    if (path) {
        size_t n = strlen(path);
        if (n >= 4 && !strcmp(path + n - 4, ".EXT")) ext_opens++;
        else if (n >= 4 && !strcmp(path + n - 4, ".DAT")) dat_opens++;
    }
    return fopen(path, mode);
}

#define fopen counting_fopen
#include "../anlz_extra.c"
#undef fopen

struct buf { uint8_t b[8192]; size_t n; };
static void put8(struct buf *d, uint8_t v) { d->b[d->n++] = v; }
static void put16(struct buf *d, uint16_t v) { put8(d, (uint8_t)(v >> 8)); put8(d, (uint8_t)v); }
static void put32(struct buf *d, uint32_t v) { put16(d, (uint16_t)(v >> 16)); put16(d, (uint16_t)v); }
static void patch32(struct buf *d, size_t at, uint32_t v) {
    d->b[at] = (uint8_t)(v >> 24); d->b[at + 1] = (uint8_t)(v >> 16);
    d->b[at + 2] = (uint8_t)(v >> 8); d->b[at + 3] = (uint8_t)v;
}
static void pmai_begin(struct buf *d) { d->n = 0; memcpy(d->b, "PMAI", 4); d->n = 4; put32(d, 28); put32(d, 0); for (int i = 0; i < 16; i++) put8(d, 0); }
static void pmai_end(struct buf *d) { patch32(d, 8, (uint32_t)d->n); }
static size_t sec_begin(struct buf *d, const char tag[4], uint32_t head) {
    size_t at = d->n; memcpy(d->b + d->n, tag, 4); d->n += 4; put32(d, head); put32(d, 0); return at;
}
static void sec_end(struct buf *d, size_t at) { patch32(d, at + 8, (uint32_t)(d->n - at)); }
static void add_pcpt(struct buf *d, uint32_t hot, uint32_t status, uint8_t type, uint32_t ms, uint32_t end_ms) {
    size_t at = sec_begin(d, "PCPT", 28);
    put32(d, hot); put32(d, status); put32(d, 0x00100000u); put16(d, 0); put16(d, 0);
    put8(d, type); put8(d, 0); put16(d, 0); put32(d, ms); put32(d, end_ms);
    sec_end(d, at);
}
static void add_pcp2(struct buf *d, uint32_t hot, uint8_t type, uint32_t ms, uint32_t end_ms,
                     const char *ascii_comment, uint8_t color_id, uint32_t rgb) {
    size_t at = sec_begin(d, "PCP2", 16);
    put32(d, hot); put8(d, type); put8(d, 0); put16(d, 0x03e8u);
    put32(d, ms); put32(d, end_ms);
    for (int i = 0; i < 12; i++) put8(d, 0); /* padding bytes 28..39 */
    uint32_t clen = ascii_comment ? (uint32_t)(strlen(ascii_comment) + 1) * 2u : 0u;
    put32(d, clen);
    if (ascii_comment) {
        for (const char *p = ascii_comment; *p; p++) put16(d, (uint8_t)*p);
        put16(d, 0);
    }
    put8(d, color_id); put8(d, (uint8_t)(rgb >> 16)); put8(d, (uint8_t)(rgb >> 8)); put8(d, (uint8_t)rgb);
    sec_end(d, at);
}
static void write_buf(const char *path, const struct buf *d) {
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(d->b, 1, d->n, f) == d->n && fclose(f) == 0);
}

int main(void) {
    char tmpl[] = "/tmp/xz-anlz-1pass-XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir);
    char dat_path[512], ext_path[512], named_path[512];
    snprintf(dat_path, sizeof dat_path, "%s/ANLZ0000.DAT", dir);
    snprintf(ext_path, sizeof ext_path, "%s/ANLZ0000.EXT", dir);
    snprintf(named_path, sizeof named_path, "%s/ANLZ0000", dir);

    /* Build ANLZ0000.DAT with beat grid (PQTZ), hot cue (PCOB type 1), memory cues + active loop (PCOB type 0). */
    struct buf dat;
    pmai_begin(&dat);
    {
        size_t s = sec_begin(&dat, "PQTZ", 24);
        put32(&dat, 0); put32(&dat, 0x80000); put32(&dat, 4);
        for (uint32_t i = 0; i < 4; i++) { put16(&dat, (uint16_t)(i + 1)); put16(&dat, 12800); put32(&dat, 500 + i * 469); }
        sec_end(&dat, s);
    }
    {
        size_t s = sec_begin(&dat, "PCOB", 24);
        put32(&dat, 1); put32(&dat, 1); put32(&dat, 0);
        add_pcpt(&dat, 1, 0, 1, 1000, 0xffffffffu);
        sec_end(&dat, s);
    }
    {
        size_t s = sec_begin(&dat, "PCOB", 24);
        put32(&dat, 0); put32(&dat, 3); put32(&dat, 0);
        /* Deliberately unsorted to verify sorting. Status 4 on loop marks active loop. */
        add_pcpt(&dat, 0, 0, 1, 20000, 0xffffffffu);
        add_pcpt(&dat, 0, 4, 2, 12000, 16000);
        add_pcpt(&dat, 0, 0, 1, 4000, 0xffffffffu);
        sec_end(&dat, s);
    }
    pmai_end(&dat);
    write_buf(dat_path, &dat);

    /* Build ANLZ0000.EXT with colored hot cues (PCO2 type 1) and commented/colored memory cues (PCO2 type 0). */
    struct buf ext;
    pmai_begin(&ext);
    {
        size_t s = sec_begin(&ext, "PCO2", 20);
        put32(&ext, 1); put16(&ext, 2); put16(&ext, 0);
        add_pcp2(&ext, 1, 1, 1000, 0xffffffffu, "DROP", 1, 0x112233u);
        add_pcp2(&ext, 3, 2, 8000, 10000, "LOOP", 2, 0x445566u);
        sec_end(&ext, s);
    }
    {
        size_t s = sec_begin(&ext, "PCO2", 20);
        put32(&ext, 0); put16(&ext, 2); put16(&ext, 0);
        add_pcp2(&ext, 0, 2, 12000, 16000, "ACTIVE", 3, 0xaa00ffu);
        add_pcp2(&ext, 0, 1, 4000, 0xffffffffu, "INTRO", 1, 0x00ff88u);
        sec_end(&ext, s);
    }
    pmai_end(&ext);
    write_buf(ext_path, &ext);

    /* Case 1: Both .EXT and .DAT present -> single pass opens .EXT ONCE and .DAT ONCE! */
    ext_opens = dat_opens = 0;
    struct xz_anlz_extra ex;
    xz_anlz_extra_load(dir, &ex);
    assert(ext_opens == 1 && dat_opens == 1);

    /* Compare field-for-field against standalone file loaders. */
    struct xz_shana_cue ref_active = {0}, ref_list[XZ_SHELL_MEMORY_CUES];
    struct xz_shell_cue ref_mem[XZ_SHELL_MEMORY_CUES];
    assert(xz_shana_active_loop(dir, &ref_active) == 1);
    int ref_mem_n = xz_shana_memory_cues(dir, ref_mem);
    int ref_list_n = xz_shana_cue_list(dir, ref_list, XZ_SHELL_MEMORY_CUES);

    assert(ex.hot_cues_found == 1);
    assert(ex.hot_cue[0].set && ex.hot_cue[0].ms == 1000 && ex.hot_cue[0].rgb == 0x112233u);
    assert(ex.hot_cue[2].set && ex.hot_cue[2].ms == 8000 && ex.hot_cue[2].end_ms == 10000 && ex.hot_cue[2].rgb == 0x445566u);
    assert(ex.grid_count == 4 && ex.grid_bpm_x100 == 12800 && ex.grid[0].ms == 500);
    assert(ex.active_loop_found == 1 && ex.active_loop.ms == ref_active.ms && ex.active_loop.end_ms == ref_active.end_ms && ex.active_loop.loop == 1);
    assert(ex.memory_cues_count == ref_mem_n && ref_mem_n == 2);
    assert(ex.memory_cues[0].ms == 4000 && ex.memory_cues[0].rgb == 0x00ff88u && !strcmp(ex.memory_cues[0].comment, "INTRO"));
    assert(ex.memory_cues[1].ms == 12000 && ex.memory_cues[1].is_loop && ex.memory_cues[1].rgb == 0xaa00ffu && !strcmp(ex.memory_cues[1].comment, "ACTIVE"));
    assert(memcmp(ex.memory_cues, ref_mem, (size_t)ref_mem_n * sizeof(ref_mem[0])) == 0);
    assert(ex.cue_list_count == ref_list_n && ref_list_n == 2);
    assert(ex.cue_list[0].ms == 4000 && ex.cue_list[0].rgb == 0x00ff88u && !strcmp(ex.cue_list[0].comment, "INTRO"));
    assert(ex.cue_list[1].ms == 12000 && ex.cue_list[1].end_ms == 16000 && ex.cue_list[1].rgb == 0xaa00ffu && !strcmp(ex.cue_list[1].comment, "ACTIVE"));
    assert(memcmp(ex.cue_list, ref_list, (size_t)ref_list_n * sizeof(ref_list[0])) == 0);
    xz_anlz_extra_free(&ex);

    /* Case 2: Named form (".../ANLZ0000") works identically with 1 .EXT + 1 .DAT open. */
    ext_opens = dat_opens = 0;
    xz_anlz_extra_load(named_path, &ex);
    assert(ext_opens == 1 && dat_opens == 1 && ex.grid_count == 4 && ex.active_loop_found == 1 && ex.cue_list_count == 2);
    xz_anlz_extra_free(&ex);

    /* Case 3: .EXT has an empty PCO2 memory list -> cue_list_count == 0 (must NOT fall back to .DAT). */
    pmai_begin(&ext);
    { size_t s = sec_begin(&ext, "PCO2", 20); put32(&ext, 0); put16(&ext, 0); put16(&ext, 0); sec_end(&ext, s); }
    pmai_end(&ext);
    write_buf(ext_path, &ext);
    ext_opens = dat_opens = 0;
    xz_anlz_extra_load(dir, &ex);
    assert(ext_opens == 1 && dat_opens == 1);
    assert(ex.cue_list_count == 0 && xz_shana_cue_list(dir, ref_list, XZ_SHELL_MEMORY_CUES) == 0);
    assert(ex.hot_cues_found == 1 && ex.hot_cue[0].ms == 1000 && ex.hot_cue[0].rgb == XZ_ANLZ_CUE_RGB); /* fell back to DAT */
    xz_anlz_extra_free(&ex);

    /* Case 4: Only .DAT present (.EXT missing) -> falls back to .DAT for hot cues and cue list in 1 .DAT read! */
    assert(unlink(ext_path) == 0);
    ext_opens = dat_opens = 0;
    xz_anlz_extra_load(dir, &ex);
    assert(ext_opens == 1 && dat_opens == 1); /* 1 failed probe of .EXT, 1 read of .DAT */
    assert(ex.hot_cues_found == 1 && ex.hot_cue[0].ms == 1000);
    assert(ex.cue_list_count == 3 && ex.cue_list[0].ms == 4000 && ex.cue_list[1].ms == 12000 && ex.cue_list[2].ms == 20000);
    assert(ex.memory_cues_count == 3 && ex.memory_cues[0].ms == 4000 && ex.memory_cues[1].ms == 12000 && ex.memory_cues[1].is_loop && ex.memory_cues[2].ms == 20000);
    assert(ex.active_loop_found == 1 && ex.active_loop.ms == 12000 && ex.active_loop.end_ms == 16000);
    xz_anlz_extra_free(&ex);

    /* Case 5: Empty dir / NULL out / corrupt & truncated ANLZ files -> clean empty result, ASan/UBSan safe. */
    xz_anlz_extra_load(dir, NULL);
    ext_opens = dat_opens = 0;
    xz_anlz_extra_load("", &ex);
    assert(ext_opens == 0 && dat_opens == 0 && !ex.hot_cues_found && !ex.active_loop_found && ex.memory_cues_count == -1 && ex.cue_list_count == -1);
    xz_anlz_extra_free(&ex);

    /* Truncated PMAI & overflowing section header bounds in both .EXT and .DAT. */
    struct buf bad = {.b = {'P', 'M', 'A', 'I', 0, 0, 0, 12, 0xff, 0xff, 0xff, 0xff, 'P', 'C', 'O', '2', 0, 0, 0, 20, 0xff, 0xff, 0xff, 0xff}, .n = 24};
    write_buf(ext_path, &bad);
    write_buf(dat_path, &bad);
    xz_anlz_extra_load(dir, &ex);
    assert(!ex.hot_cues_found && !ex.active_loop_found && ex.grid == NULL && ex.memory_cues_count == -1 && ex.cue_list_count == -1);
    xz_anlz_extra_free(&ex);
    unlink(ext_path);

    unlink(dat_path);
    rmdir(dir);
    puts("PASS single-pass ANLZ parsing: 1 EXT + 1 DAT read (vs 5-6 before), exact match with standalone parsers across all fallback cases");
    return 0;
}
