/* SPDX-License-Identifier: MIT
 * Bounded MP4/M4A reader for AAC-LC tracks. Boxes: ISO/IEC 14496-12 (moov, trak, mdia, hdlr, stbl, stsd, stsz, stsc,
 * stco, co64), 14496-14 (mp4a, esds) and QuickTime's wave. Every size and count read from the file is checked against
 * its box and the file before use. The frames are decoded by vendor/faad3 (LGPL-2.1-or-later).
 *
 * Timeline: the stock player's FileReadMp4 (rbp 1.26, analyze 0x316d4, fileRead 0x29758): access unit n is samples
 * n*1024 to n*1024+1023, the length is the number of units times 1024, a mono track plays on both channels, and edit
 * lists are ignored, so the encoder's delay (2112 samples in Apple's files) is part of the track. Trimming it here, as
 * desktop players do, would put decks 3 and 4 about 48 ms off decks 1 and 2 and off the rekordbox grid.
 *
 * Everything is allocated and touched by xz_aac_init, on the thread that loads the track. Reading only reads the file
 * and computes. A damaged frame never fails a read: it is concealed or silent, one frame long, and the next goes on. */
#ifndef XZ_AAC_READER_H
#define XZ_AAC_READER_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stem_media.h"
#define FAADAPI /* linked in, not exported from the runtime */
#include "vendor/faad3/faad3.h"

#define XZ_AAC_FRAME 1024u
#define XZ_AAC_BYTES 8192u        /* largest access unit accepted; AAC-LC allows 1536 for a stereo track */
#define XZ_AAC_UNITS (1u << 20)   /* 6.7 hours at 44.1 kHz; the tables take 6 bytes a unit */
#define XZ_AAC_NONE UINT32_MAX

struct xz_aac {
    FILE *file;
    faad_decoder *decoder;
    uint32_t *offset;
    uint16_t *bytes;
    int borrowed;
    int cut;                      /* the file ends before the units its table lists */
    uint32_t units, rate, channels, asc_len; /* channels: of the file; the reader gives two */
    unsigned char asc[64];
    uint32_t held, next;          /* the unit in pcm, and the unit the decoder's history is ready for */
    uint64_t at;                  /* file position after the last read, or UINT64_MAX */
    int16_t pcm[XZ_AAC_FRAME * 2];
    unsigned char unit[XZ_AAC_BYTES];
};
struct xz_mp4_box { uint64_t body, end; };
struct xz_mp4_table { FILE *file; uint64_t at; uint32_t left; unsigned width, have, used; unsigned char data[1536]; };

static uint32_t xz_mp4_u32(const unsigned char *b) {
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}
static int xz_mp4_at(FILE *f, uint64_t at, void *out, size_t bytes) {
    return at <= INT64_MAX && !fseeko(f, (off_t)at, SEEK_SET) && fread(out, 1, bytes, f) == bytes;
}
/* The first box of a type in [at, end). budget bounds the boxes looked at in the whole file. */
static int xz_mp4_find(FILE *f, uint64_t at, uint64_t end, const char *type, struct xz_mp4_box *box, unsigned *budget) {
    unsigned char h[16];
    while (at < end && end - at >= 8) {
        if (!*budget || !xz_mp4_at(f, at, h, 8)) return 0;
        --*budget;
        uint64_t size = xz_mp4_u32(h), head = 8;
        if (size == 1) {
            if (end - at < 16 || fread(h + 8, 1, 8, f) != 8) return 0;
            size = (uint64_t)xz_mp4_u32(h + 8) << 32 | xz_mp4_u32(h + 12); head = 16;
        } else if (!size) size = end - at;
        if (size < head || size > end - at) return 0;
        if (!memcmp(h + 4, type, 4)) { box->body = at + head; box->end = at + size; return 1; }
        at += size;
    }
    return 0;
}
/* A full box with a table of count entries after skip bytes. */
static int xz_mp4_open_table(FILE *f, const struct xz_mp4_box *box, unsigned skip, unsigned width, struct xz_mp4_table *t) {
    unsigned char h[4];
    if (box->end - box->body < skip + 4u || !xz_mp4_at(f, box->body + skip, h, 4)) return 0;
    *t = (struct xz_mp4_table){.file = f, .at = box->body + skip + 4u, .left = xz_mp4_u32(h), .width = width};
    return t->left <= (box->end - t->at) / width;
}
static const unsigned char *xz_mp4_entry(struct xz_mp4_table *t) {
    if (t->used == t->have) {
        unsigned count = (unsigned)sizeof t->data / t->width;
        if (count > t->left) count = t->left;
        if (!count || !xz_mp4_at(t->file, t->at, t->data, count * t->width)) return NULL;
        t->at += count * t->width; t->left -= count; t->have = count * t->width; t->used = 0;
    }
    const unsigned char *entry = t->data + t->used;
    t->used += t->width;
    return entry;
}

/* One MPEG-4 descriptor: its body in [*p, returned end), or NULL. */
static const unsigned char *xz_mp4_descriptor(const unsigned char **p, const unsigned char *end, unsigned tag) {
    const unsigned char *b = *p;
    if (end - b < 2 || *b++ != tag) return NULL;
    uint32_t size = 0;
    for (int i = 0; i < 4; ++i) {
        if (b == end) return NULL;
        size = size << 7 | (*b & 127u);
        if (!(*b++ & 128u)) break;
    }
    if (size > (size_t)(end - b)) return NULL;
    *p = b;
    return b + size;
}
/* The AudioSpecificConfig inside an esds box, or NULL when the box does not hold AAC. */
static const unsigned char *xz_mp4_config(const unsigned char *p, size_t bytes, uint32_t *length) {
    const unsigned char *end = p + bytes;
    if (bytes < 4) return NULL;
    p += 4;
    if (!(end = xz_mp4_descriptor(&p, end, 3)) || end - p < 3) return NULL;
    unsigned flags = p[2];
    p += 3;
    if (flags & 0x80) { if (end - p < 2) return NULL; p += 2; }
    if (flags & 0x40) { if (end - p < 1 || end - p < 1 + p[0]) return NULL; p += 1 + p[0]; }
    if (flags & 0x20) { if (end - p < 2) return NULL; p += 2; }
    if (!(end = xz_mp4_descriptor(&p, end, 4)) || end - p < 13) return NULL;
    if (p[0] != 0x40 && p[0] != 0x67) return NULL; /* MPEG-4 AAC, MPEG-2 AAC-LC */
    p += 13;
    if (!(end = xz_mp4_descriptor(&p, end, 5))) return NULL;
    *length = (uint32_t)(end - p);
    return p;
}

static void xz_aac_close(struct xz_aac *a) {
    faad_decoder_close(&a->decoder);
    if (!a->borrowed) { free(a->offset); free(a->bytes); }
    a->offset = NULL; a->bytes = NULL;
}

static int xz_aac_open_config(struct xz_aac *a, const unsigned char *config, uint32_t length, int *why) {
    faad_config options;
    faad_stream_info info = {.struct_size = sizeof info};
    if (faad_config_init(&options, sizeof options) != FAAD_OK) return 0;
    options.stream_format = FAAD_STREAM_RAW;
    /* 16 bits, rounded and clipped as the stock decoder's output is: the same file, the same samples on every deck. */
    options.output_format = FAAD_OUTPUT_16BIT;
    if (faad_decoder_open(&options, config, length, &a->decoder) != FAAD_OK ||
        faad_decoder_get_info(a->decoder, &info) != FAAD_OK) return 0;
    if (info.object_type != FAAD_OBJ_LC) { *why = XZ_MEDIA_HE_AAC; return 0; }
    if (info.frame_samples != XZ_AAC_FRAME || !info.channels || info.channels > 2 || info.sample_rate < 32000 ||
        info.max_output_bytes > sizeof a->pcm) return 0;
    a->rate = info.sample_rate; a->channels = info.channels;
    if (length <= sizeof a->asc) { memcpy(a->asc, config, length); a->asc_len = length; }
    *why = XZ_MEDIA_UNREADABLE;
    return 1;
}

/* Opens the decoder from the sample description. */
static int xz_aac_describe(struct xz_aac *a, const struct xz_mp4_box *stsd, unsigned *budget, int *why) {
    unsigned char h[36], esds[512];
    if (stsd->end - stsd->body < 8 + sizeof h || !xz_mp4_at(a->file, stsd->body + 8, h, sizeof h)) return 0;
    uint64_t entry = stsd->body + 8, size = xz_mp4_u32(h);
    if (size < sizeof h || size > stsd->end - entry) return 0;
    *why = XZ_MEDIA_AAC_TYPE;
    if (!memcmp(h + 4, "alac", 4)) *why = XZ_MEDIA_ALAC;
    if (memcmp(h + 4, "mp4a", 4)) return 0;
    unsigned version = (unsigned)h[16] << 8 | h[17]; /* QuickTime's longer sound descriptions */
    uint64_t children = entry + sizeof h + (version == 1 ? 16u : version == 2 ? 36u : 0u);
    struct xz_mp4_box box, wave;
    if (!xz_mp4_find(a->file, children, entry + size, "esds", &box, budget) &&
        (!xz_mp4_find(a->file, children, entry + size, "wave", &wave, budget) ||
         !xz_mp4_find(a->file, wave.body, wave.end, "esds", &box, budget))) return 0;
    size_t bytes = box.end - box.body < sizeof esds ? (size_t)(box.end - box.body) : sizeof esds;
    if (!xz_mp4_at(a->file, box.body, esds, bytes)) return 0;
    uint32_t length = 0;
    const unsigned char *config = xz_mp4_config(esds, bytes, &length);
    if (!config || !length) return 0;
    return xz_aac_open_config(a, config, length, why);
}

/* Where every access unit is. A file cut short keeps the units it still has. */
static int xz_aac_index(struct xz_aac *a, const struct xz_mp4_box *stbl, uint64_t file_bytes, unsigned *budget) {
    struct xz_mp4_box box;
    struct xz_mp4_table sizes, runs, chunks;
    unsigned char h[8];
    if (!xz_mp4_find(a->file, stbl->body, stbl->end, "stsz", &box, budget) || box.end - box.body < 12 ||
        !xz_mp4_at(a->file, box.body + 4, h, 8)) return 0;
    uint32_t fixed = xz_mp4_u32(h), units = xz_mp4_u32(h + 4);
    if (!units || units > XZ_AAC_UNITS || fixed > XZ_AAC_BYTES || (uint64_t)units * fixed > file_bytes) return 0;
    if (!fixed && !xz_mp4_open_table(a->file, &box, 8, 4, &sizes)) return 0;
    a->offset = malloc(units * sizeof *a->offset);
    a->bytes = malloc(units * sizeof *a->bytes);
    if (!a->offset || !a->bytes) return 0;
    for (uint32_t i = 0; i < units; ++i) {
        const unsigned char *entry = fixed ? NULL : xz_mp4_entry(&sizes);
        uint32_t bytes = fixed ? fixed : entry ? xz_mp4_u32(entry) : UINT32_MAX;
        if (bytes > XZ_AAC_BYTES) return 0;
        a->bytes[i] = (uint16_t)bytes;
    }
    if (!xz_mp4_find(a->file, stbl->body, stbl->end, "stsc", &box, budget) ||
        !xz_mp4_open_table(a->file, &box, 4, 12, &runs)) return 0;
    if (xz_mp4_find(a->file, stbl->body, stbl->end, "stco", &box, budget)) {
        if (!xz_mp4_open_table(a->file, &box, 4, 4, &chunks)) return 0;
    } else if (!xz_mp4_find(a->file, stbl->body, stbl->end, "co64", &box, budget) ||
               !xz_mp4_open_table(a->file, &box, 4, 8, &chunks)) return 0;
    uint32_t total = chunks.left, per_chunk = 0, next_run = 0, next_per_chunk = 0, i = 0;
    uint32_t runs_left = runs.left;
    for (uint32_t chunk = 1; chunk <= total && i < units; ++chunk) {
        if (next_run < chunk && runs_left) {
            const unsigned char *entry = xz_mp4_entry(&runs);
            if (!entry) return 0;
            --runs_left; next_run = xz_mp4_u32(entry); next_per_chunk = xz_mp4_u32(entry + 4);
            if (next_run < chunk || (chunk == 1 && next_run != 1)) return 0;
        }
        if (next_run == chunk) per_chunk = next_per_chunk;
        if (!per_chunk) break; /* no chunk is empty; without this a table of them, as long as the file, is read to its end */
        const unsigned char *entry = xz_mp4_entry(&chunks);
        if (!entry) return 0;
        uint64_t at = xz_mp4_u32(entry);
        if (chunks.width == 8) at = at << 32 | xz_mp4_u32(entry + 4);
        for (uint32_t n = 0; n < per_chunk && i < units; ++n, ++i) {
            if (at > UINT32_MAX || at + a->bytes[i] > file_bytes) { a->cut = 1; units = i; break; }
            a->offset[i] = (uint32_t)at; at += a->bytes[i];
        }
    }
    a->units = i;
    return i != 0;
}

/* Decodes one unit into pcm, silence when nothing came of it. -1: the file could not be read. */
static int xz_aac_unit(struct xz_aac *a, uint32_t unit) {
    uint32_t bytes = a->bytes[unit], used = 0, written = 0;
    if (bytes) {
        if (a->at != a->offset[unit] && fseeko(a->file, (off_t)a->offset[unit], SEEK_SET)) return -1;
        a->at = UINT64_MAX;
        if (fread(a->unit, 1, bytes, a->file) != bytes) return -1;
        a->at = (uint64_t)a->offset[unit] + bytes;
    }
    if (bytes && faad_decode_frame(a->decoder, a->unit, bytes, &used, a->pcm, sizeof a->pcm, &written, NULL) == FAAD_OK) {
        if (written == sizeof a->pcm) return 0;
        if (written == sizeof a->pcm / 2) {
            for (unsigned i = XZ_AAC_FRAME; i--;) a->pcm[i * 2] = a->pcm[i * 2 + 1] = a->pcm[i];
            return 0;
        }
    }
    memset(a->pcm, 0, sizeof a->pcm);
    faad_decoder_flush(a->decoder);
    return 0;
}

/* Reads n stereo frames from first; all of them lie inside units * 1024. Returns the frames read. */
static size_t xz_aac_read(struct xz_aac *a, uint64_t first, size_t frames, float *out) {
    size_t done = 0;
    while (done < frames) {
        uint32_t unit = (uint32_t)((first + done) / XZ_AAC_FRAME), from = (uint32_t)((first + done) % XZ_AAC_FRAME);
        if (unit != a->held) {
            a->held = XZ_AAC_NONE;
            if (unit != a->next) {
                /* A unit's samples need the one before it (the transform's overlap) and nothing older. */
                a->next = XZ_AAC_NONE;
                faad_decoder_flush(a->decoder);
                if (unit && xz_aac_unit(a, unit - 1)) return done;
            }
            a->next = XZ_AAC_NONE;
            if (xz_aac_unit(a, unit)) return done;
            a->held = unit; a->next = unit + 1;
        }
        size_t count = XZ_AAC_FRAME - from;
        if (count > frames - done) count = frames - done;
        for (size_t i = 0; i < count * 2; ++i) out[done * 2 + i] = (float)a->pcm[from * 2 + i] * (1.0f / 32768.0f);
        done += count;
    }
    return done;
}

/* 1 when the file is an AAC-LC track this reader plays; otherwise 0 and why. xz_aac_close either way. */
static int xz_aac_init(struct xz_aac *a, FILE *file, int *why) {
    unsigned budget = 4096;
    struct xz_mp4_box moov, trak, mdia, box, stbl;
    unsigned char h[12];
    a->file = file; a->held = a->next = XZ_AAC_NONE; a->at = UINT64_MAX;
    *why = XZ_MEDIA_UNREADABLE;
    if (fseeko(file, 0, SEEK_END)) return 0;
    int64_t bytes = ftello(file);
    if (bytes <= 0 || !xz_mp4_find(file, 0, (uint64_t)bytes, "moov", &moov, &budget)) return 0;
    for (uint64_t at = moov.body; xz_mp4_find(file, at, moov.end, "trak", &trak, &budget); at = trak.end) {
        if (!xz_mp4_find(file, trak.body, trak.end, "mdia", &mdia, &budget) ||
            !xz_mp4_find(file, mdia.body, mdia.end, "hdlr", &box, &budget) || box.end - box.body < sizeof h ||
            !xz_mp4_at(file, box.body, h, sizeof h) || memcmp(h + 8, "soun", 4)) continue;
        if (!xz_mp4_find(file, mdia.body, mdia.end, "minf", &box, &budget) ||
            !xz_mp4_find(file, box.body, box.end, "stbl", &stbl, &budget) ||
            !xz_mp4_find(file, stbl.body, stbl.end, "stsd", &box, &budget) ||
            !xz_aac_describe(a, &box, &budget, why) || !xz_aac_index(a, &stbl, (uint64_t)bytes, &budget)) return 0;
        memset(a->unit, 0, sizeof a->unit);
        float first[2];
        return xz_aac_read(a, 0, 1, first) == 1; /* also touches every buffer reading uses */
    }
    return 0;
}

static inline int xz_aac_init_indexed(struct xz_aac *a, FILE *file, uint32_t units, const unsigned char *asc,
                               uint32_t asc_len, uint32_t *offset, uint16_t *bytes, int *why) {
    a->file = file; a->held = a->next = XZ_AAC_NONE; a->at = UINT64_MAX;
    if (!units || !asc || !asc_len || !offset || !bytes || !xz_aac_open_config(a, asc, asc_len, why)) return 0;
    a->offset = offset; a->bytes = bytes; a->borrowed = 1; a->units = units;
    memset(a->unit, 0, sizeof a->unit);
    return 1;
}
#endif
