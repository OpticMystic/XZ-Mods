/* SPDX-License-Identifier: MIT */
#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include "stem_media.h"
#include "../xz_cloexec.h"
#include "../xz_mutex.h"
#include <limits.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>
#ifdef __GLIBC__
#include <stdio_ext.h>
#endif
#include <stdlib.h>
#include <string.h>
#include "aiff_reader.h"
#include "aac_reader.h"
#define DR_FLAC_NO_OGG
#include "vendor/dr_libs/dr_flac.h"
#include "vendor/dr_libs/dr_wav.h"
#include "vendor/dr_libs/dr_mp3.h"
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_INTEGER_CONVERSION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wtautological-compare"
#endif
#include "vendor/stb_vorbis.c"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#ifndef MP3_CACHE_FRAMES
#define MP3_CACHE_FRAMES 4096u
#endif
#ifndef MP3_CACHE_TILES
#define MP3_CACHE_TILES 16u
#endif
_Static_assert(MP3_CACHE_TILES * MP3_CACHE_FRAMES <= 65536u, "PCM tile cache must stay at or below 512 KiB");
#define FLAC_MARKS 48u
struct xz_stem_media {
    enum { MEDIA_WAV, MEDIA_FLAC, MEDIA_MP3, MEDIA_VORBIS, MEDIA_AIFF, MEDIA_AAC } kind;
    union { drwav wav; drflac *flac; drmp3 mp3; stb_vorbis *vorbis; struct xz_aiff aiff; struct xz_aac *aac; } decoder;
    FILE *file;
    uint32_t rate;
    uint64_t frames, position;
    struct xz_media_identity source; /* the file at open; zero when unknown */
    uint64_t source_at; /* file offset after the decoder's last read, plus one; 0 before the first */
    /* FLAC: places of the file this reader has decoded (flac_jump), the newest over the oldest. */
    struct flac_mark { uint64_t frame, byte; } flac_mark[FLAC_MARKS];
    unsigned flac_marks, flac_plain;
    /* Approximately 100 ms between seek points, at most 192 KiB per decoder. */
    drmp3_seek_point *seek_points; /* index's */
    struct xz_media_index *index;  /* MP3: what the scan of the file learned, shared with every reader of the same file */
    /* MP3 and AAC: fixed source-PCM tiles, at most 512 KiB. */
    float *pcm_cache;
    uint64_t cache_first[MP3_CACHE_TILES];
    size_t cache_frames[MP3_CACHE_TILES];
    unsigned cache_next, cache_attempted;
    /* XZ_STEM_MEDIA_STOCK_GRID: silent frames before the decoded audio (an MP3 Xing/Info frame's samples). */
    uint32_t lead;
    struct xz_stem_media *dispose_next;
};

static size_t media_read(void *f, void *out, size_t bytes) { return fread(out, 1, bytes, f); }
#define MEDIA_CALLBACKS(prefix, type, integer, SET, CUR) \
static type##_bool32 prefix##_seek(void *f, int offset, type##_seek_origin origin) { \
    return fseeko(f, offset, origin == SET ? SEEK_SET : origin == CUR ? SEEK_CUR : SEEK_END) == 0; \
} \
static type##_bool32 prefix##_tell(void *f, integer *out) { \
    int64_t at = ftello(f); if (at < 0) return 0; *out = at; return 1; \
}
MEDIA_CALLBACKS(wav, drwav, drwav_int64, DRWAV_SEEK_SET, DRWAV_SEEK_CUR)
MEDIA_CALLBACKS(flac, drflac, drflac_int64, DRFLAC_SEEK_SET, DRFLAC_SEEK_CUR)
MEDIA_CALLBACKS(mp3, drmp3, drmp3_int64, DRMP3_SEEK_SET, DRMP3_SEEK_CUR)
#undef MEDIA_CALLBACKS

int xz_media_identify(int fd, struct xz_media_identity *out) {
#ifdef _WIN32
    (void)fd; (void)out; return 0;
#else
    struct stat s;
    if (fstat(fd, &s) || !S_ISREG(s.st_mode) || s.st_size <= 0) return 0;
    *out = (struct xz_media_identity){s.st_dev, s.st_ino, (uint64_t)s.st_size,
        s.st_mtim.tv_sec, s.st_ctim.tv_sec, s.st_mtim.tv_nsec, s.st_ctim.tv_nsec};
    return 1;
#endif
}
int xz_media_same(const struct xz_media_identity *a, const struct xz_media_identity *b) {
    return a->device == b->device && a->inode == b->inode && a->bytes == b->bytes &&
        a->modified == b->modified && a->changed == b->changed &&
        a->modified_ns == b->modified_ns && a->changed_ns == b->changed_ns;
}
void xz_stem_media_source_identity(const struct xz_stem_media *m, struct xz_media_identity *id) {
    *id = m ? m->source : (struct xz_media_identity){0};
}
int xz_stem_media_source_snapshot(struct xz_stem_media *m, struct xz_media_identity *id, int *fd) {
    *fd = -1;
#ifndef _WIN32
    if (!m || !xz_media_identify(fileno(m->file), id)) return 0;
    *fd = fcntl(fileno(m->file), F_DUPFD_CLOEXEC, 0);
#else
    (void)m; (void)id;
#endif
    return *fd >= 0;
}
int xz_stem_media_source_dup(struct xz_stem_media *m) {
#ifndef _WIN32
    if (!m) return -1;
    return fcntl(fileno(m->file), F_DUPFD_CLOEXEC, 0);
#else
    (void)m; return -1;
#endif
}
int xz_stem_media_replace_file(struct xz_stem_media *m, const struct xz_media_identity *expected,
                               int prepared, int *old_fd) {
    *old_fd = -1;
#ifdef _WIN32
    (void)m; (void)expected; (void)prepared; return 0;
#else
    struct xz_media_identity current;
    int target = fileno(m->file), flags = fcntl(target, F_GETFD);
    off_t physical = lseek(target, 0, SEEK_CUR);
    if (flags < 0 || physical < 0 || lseek(prepared, physical, SEEK_SET) < 0) return 0;
    if (expected && (!xz_media_identify(target, &current) || !xz_media_same(expected, &current))) return 0;
#ifdef __GLIBC__
    /* The stream moves to a new descriptor and gives the old one back, unclosed. dup2 over the old one would
     * close it on the caller's thread, the deck's real-time worker, and a close of a file on the stick's FUSE
     * mount is a FLUSH request that waits behind every read queued at the stick (tens of milliseconds while
     * other decks load). The caller's background worker closes *old_fd. glibc's stream reads and seeks
     * through _fileno only; its buffer and offset stay valid because the new descriptor is at the same file
     * offset (above). */
    int moved = fcntl(prepared, flags & FD_CLOEXEC ? F_DUPFD_CLOEXEC : F_DUPFD, 0);
    if (moved < 0) return 0;
    m->file->_fileno = moved; clearerr(m->file); *old_fd = target;
    return 1;
#else
    *old_fd = dup(target);
    if (*old_fd < 0 || fcntl(*old_fd, F_SETFD, FD_CLOEXEC)) return 0;
    if (dup2(prepared, target) < 0) return 0;
    if (!fcntl(target, F_SETFD, flags)) return 1;
    if (dup2(*old_fd, target) < 0 || fcntl(target, F_SETFD, flags)) return -1;
    return 0;
#endif
#endif
}

/* What an open learns by reading the whole file. Immutable once made, and counted: an MP3's belongs to every reader
   of that file on that timeline together, whoever scanned it, and to whoever asked for it (xz_stem_media_index). */
struct xz_media_index {
    struct xz_media_index *next; /* the list of MP3 indexes, under index_lock */
    unsigned holders;            /* atomic */
    int listed, untrimmed;
    struct xz_media_identity source;
    int mp3, aac;
    uint64_t frames;
    uint32_t points, aac_units, asc_len;
    unsigned char asc[64];
    uint32_t *aac_offset;
    uint16_t *aac_bytes;
    drmp3_seek_point *point;
};
/* A few pointer steps are all that is done under it. Never taken on a real-time thread in ordinary use: opening and
   closing a reader both ask the stick. */
static pthread_mutex_t index_lock = XZ_MUTEX_INITIALIZER;
static struct xz_media_index *index_list;
static struct xz_media_index *index_hold(struct xz_media_index *x) {
    if (x) __atomic_add_fetch(&x->holders, 1, __ATOMIC_RELAXED);
    return x;
}
void xz_media_index_free(struct xz_media_index *x) {
    if (!x) return;
    /* Under the lock, so that index_find never takes one whose last holder has just gone. */
    pthread_mutex_lock(&index_lock);
    int last = !__atomic_sub_fetch(&x->holders, 1, __ATOMIC_ACQ_REL);
    if (last && x->listed)
        for (struct xz_media_index **at = &index_list; *at; at = &(*at)->next) if (*at == x) { *at = x->next; break; }
    pthread_mutex_unlock(&index_lock);
    if (!last) return;
    free(x->aac_offset);
    free(x->aac_bytes);
    free(x->point);
    free(x);
}
/* The index some reader or holder still has of this very file on this timeline, held for the caller, or NULL. */
static struct xz_media_index *index_find(const struct xz_media_identity *source, int untrimmed) {
    struct xz_media_index *x;
    if (!source->bytes) return NULL;
    pthread_mutex_lock(&index_lock);
    for (x = index_list; x; x = x->next) if (x->untrimmed == untrimmed && xz_media_same(&x->source, source)) break;
    index_hold(x);
    pthread_mutex_unlock(&index_lock);
    return x;
}

void xz_stem_media_close(struct xz_stem_media *m) {
    if (!m) return;
    switch (m->kind) {
    case MEDIA_WAV: drwav_uninit(&m->decoder.wav); break;
    case MEDIA_FLAC: drflac_close(m->decoder.flac); break;
    case MEDIA_MP3: drmp3_uninit(&m->decoder.mp3); break;
    case MEDIA_VORBIS: stb_vorbis_close(m->decoder.vorbis); break;
    case MEDIA_AIFF: break;
    case MEDIA_AAC: if (m->decoder.aac) xz_aac_close(m->decoder.aac); free(m->decoder.aac); break;
    }
    if (m->file) fclose(m->file);
    free(m->pcm_cache);
    xz_media_index_free(m->index);
    free(m);
}
void xz_stem_media_dispose_push(struct xz_stem_media **head, struct xz_stem_media *m) {
    if (!head || !m) return;
    m->dispose_next = *head;
    *head = m;
}
void xz_stem_media_close_list(struct xz_stem_media *head) {
    while (head) {
        struct xz_stem_media *next = head->dispose_next;
        head->dispose_next = NULL;
        xz_stem_media_close(head);
        head = next;
    }
}

/* Which encoder wrote an MP3's Xing/Info tag extension: drmp3_init reports the tag (from "Xing"/"Info") during the
   open, on the opening thread. */
static __thread int mp3_tag_encoder_lame;
static void prefault_pages(void *base, size_t bytes) {
    volatile unsigned char *p = (volatile unsigned char *)base;
    for (size_t off = 0; off < bytes; off += 4096u) p[off] = 0;
    if (bytes) p[bytes - 1u] = 0;
}

static int ascii_ieq4(const unsigned char *p, const char *lit) {
    for (int i = 0; i < 4; i++) {
        unsigned c = p[i];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c != (unsigned char)lit[i]) return 0;
    }
    return 1;
}
static void mp3_tag_meta(void *user, const drmp3_metadata *md) {
    (void)user;
    /* dr_mp3 reports an "Info" (CBR) tag as DRMP3_METADATA_TYPE_VBRI and a "Xing" tag as XING: check the bytes. */
    if ((md->type != DRMP3_METADATA_TYPE_XING && md->type != DRMP3_METADATA_TYPE_VBRI) || !md->pRawData) return;
    const unsigned char *p = md->pRawData; size_t n = md->rawDataSize;
    if (n < 8 || (memcmp(p, "Info", 4) && memcmp(p, "Xing", 4))) return;
    unsigned flags = p[7];
    size_t at = 8 + ((flags & 1) ? 4 : 0) + ((flags & 2) ? 4 : 0) + ((flags & 4) ? 100 : 0) + ((flags & 8) ? 4 : 0);
    /* Match "LAME" case-insensitively: LAME 3.100 writes "Lame3.100" while older versions wrote "LAME3.98r",
       and stock keeps both untrimmed on decks 1/2. */
    mp3_tag_encoder_lame = n >= at + 4 && ascii_ieq4(p + at, "lame");
}
/* Allocate and pre-fault the 512 KiB PCM tile cache here on the loader thread. Doing this
   lazily inside xz_stem_media_read() left 128 demand-zero mmap pages that faulted on the RT deck
   worker (8 faults per new 32 KiB tile) and blocked up to 400 ms behind mmap_sem writers. */
static void allocate_cache(struct xz_stem_media *m) {
    size_t cache_bytes = MP3_CACHE_TILES * MP3_CACHE_FRAMES * 2u * sizeof(float);
    m->cache_attempted = 1;
    m->pcm_cache = malloc(cache_bytes);
    if (m->pcm_cache) prefault_pages(m->pcm_cache, cache_bytes);
}
/* 1 for raw ADTS AAC, also behind an ID3v2 tag; -1 when the file cannot be read. The stream is left at its start.
   An ADTS sync word passes the MPEG audio test of the MP3 branch, but its layer bits are never an MP3's. */
static int raw_adts(FILE *f, const unsigned char *magic) {
    unsigned char h[10], sync[2] = {magic[0], magic[1]};
    if (!memcmp(magic, "ID3", 3)) {
        int ok = fread(h, 1, sizeof h, f) == sizeof h && !((h[6] | h[7] | h[8] | h[9]) & 128u);
        off_t tag = ok ? 10 + (h[5] & 16u ? 10 : 0) + ((off_t)h[6] << 21 | (off_t)h[7] << 14 | (off_t)h[8] << 7 | h[9]) : 0;
        ok = ok && !fseeko(f, tag, SEEK_SET) && fread(sync, 1, 2, f) == 2;
        if (fseeko(f, 0, SEEK_SET)) return -1;
        if (!ok) return 0;
    }
    return sync[0] == 255 && (sync[1] & 0xf6) == 0xf0;
}
struct xz_media_index *xz_stem_media_index(const struct xz_stem_media *m) {
    if (!m || !m->source.bytes) return NULL;
    /* Without its table (no index) every open would scan the file, and every seek would decode up to its target. */
    if (m->kind == MEDIA_MP3) return index_hold(m->index);
    if (m->kind == MEDIA_AAC && (!m->decoder.aac || !m->decoder.aac->units || !m->decoder.aac->asc_len)) return NULL;
    struct xz_media_index *x = calloc(1, sizeof(*x));
    if (!x) return NULL;
    x->holders = 1; x->source = m->source; x->aac = m->kind == MEDIA_AAC; x->frames = m->frames;
    if (x->aac) {
        const struct xz_aac *a = m->decoder.aac;
        x->aac_units = a->units; x->asc_len = a->asc_len;
        memcpy(x->asc, a->asc, a->asc_len);
        x->aac_offset = malloc(a->units * sizeof(*x->aac_offset));
        x->aac_bytes = malloc(a->units * sizeof(*x->aac_bytes));
        if (!x->aac_offset || !x->aac_bytes) { xz_media_index_free(x); return NULL; }
        memcpy(x->aac_offset, a->offset, a->units * sizeof(*x->aac_offset));
        memcpy(x->aac_bytes, a->bytes, a->units * sizeof(*x->aac_bytes));
    }
    return x;
}
/* The length and the seek table of an MP3 nobody has open, from one pass over the file. It took two passes for a file
   whose Xing/Info tag states its length and three for any other, and the stem alignment then opened the same file and
   did it all again: at the stick's 2.7 MB/s the stems of a three-minute MP3 came about 5 s later than a FLAC's.
   0: the file has no length. The decoder is at the start of the stream after it. */
static int mp3_index(struct xz_stem_media *m, int untrimmed) {
    drmp3 *mp3 = &m->decoder.mp3;
    drmp3_scan_result scan;
    int scanned = drmp3_scan(mp3, &scan);
    /* A length in the tag is taken from there, without its delay and padding; it reads nothing. */
    m->frames = scanned && mp3->totalPCMFrameCount == UINT64_MAX ? scan.pcmFrameCount : drmp3_get_pcm_frame_count(mp3);
    uint64_t desired = m->frames / (m->rate / 10u);
    uint32_t count = desired > 8192u ? 8192u : desired < 2048u ? 2048u : (uint32_t)desired;
    drmp3_seek_point *points = calloc(count, sizeof(*points));
    struct xz_media_index *x = points ? calloc(1, sizeof(*x)) : NULL;
    if (x && (scanned ? drmp3_scan_seek_points(&scan, mp3->streamStartOffset, &count, points) :
                        drmp3_calculate_seek_points(mp3, &count, points))) {
        x->holders = 1; x->source = m->source; x->mp3 = 1; x->untrimmed = untrimmed;
        x->frames = m->frames; x->points = count; x->point = points;
        drmp3_bind_seek_table(mp3, count, points);
        m->index = x; m->seek_points = points;
        if (x->source.bytes && m->frames && !ferror(m->file)) { /* a scan the stick cut short is nobody else's */
            pthread_mutex_lock(&index_lock);
            x->listed = 1; x->next = index_list; index_list = x;
            pthread_mutex_unlock(&index_lock);
        }
    } else { free(x); free(points); }
    if (scanned) drmp3_scan_free(&scan);
    return m->frames != 0;
}
static struct xz_stem_media *media_open(const char *path, int untrimmed, struct xz_media_index *index, int *why) {
    unsigned char magic[8] = {0};
    int unused, adts;
    if (!why) why = &unused;
    *why = XZ_MEDIA_UNREADABLE;
    FILE *f = fopen(path, XZ_FOPEN_READ_CLOEXEC); /* a helper the player starts must not hold the stick */
    if (!f) return NULL;
    size_t n = fread(magic, 1, sizeof(magic), f);
    if (n < 4 || fseeko(f, 0, SEEK_SET)) { fclose(f); return NULL; }
    struct xz_stem_media *m = calloc(1, sizeof(*m));
    if (!m) { fclose(f); return NULL; }
    m->file = f;
    if (!xz_media_identify(fileno(f), &m->source)) m->source = (struct xz_media_identity){0};
    unsigned channels;
    if (!memcmp(magic, "fLaC", 4)) {
        m->kind = MEDIA_FLAC; m->decoder.flac = drflac_open(media_read, flac_seek, flac_tell, f, NULL);
        if (!m->decoder.flac) { fclose(f); free(m); return NULL; }
        m->rate = m->decoder.flac->sampleRate; channels = m->decoder.flac->channels;
        m->frames = m->decoder.flac->totalPCMFrameCount;
    } else if (!memcmp(magic, "OggS", 4)) {
        int error = 0;
        m->kind = MEDIA_VORBIS; m->decoder.vorbis = stb_vorbis_open_file(f, 0, &error, NULL);
        if (!m->decoder.vorbis) { fclose(f); free(m); return NULL; }
        stb_vorbis_info info = stb_vorbis_get_info(m->decoder.vorbis);
        m->rate = info.sample_rate; channels = (unsigned)info.channels;
        m->frames = stb_vorbis_stream_length_in_samples(m->decoder.vorbis);
    } else if (!memcmp(magic, "RIFF", 4) || !memcmp(magic, "RF64", 4)) {
        m->kind = MEDIA_WAV;
        if (!drwav_init(&m->decoder.wav, media_read, wav_seek, wav_tell, f, NULL)) { fclose(f); free(m); return NULL; }
        m->rate = m->decoder.wav.sampleRate; channels = m->decoder.wav.channels;
        m->frames = m->decoder.wav.totalPCMFrameCount;
    } else if (!memcmp(magic, "FORM", 4)) {
        m->kind = MEDIA_AIFF;
        if (!xz_aiff_init(&m->decoder.aiff, f)) { xz_stem_media_close(m); return NULL; }
        m->rate = m->decoder.aiff.rate; channels = m->decoder.aiff.channels;
        m->frames = m->decoder.aiff.frames;
    } else if (!memcmp(magic + 4, "ftyp", 4)) {
        m->kind = MEDIA_AAC;
        m->decoder.aac = calloc(1, sizeof(*m->decoder.aac));
        int aac_ok = m->decoder.aac && (index ? (index->aac && xz_aac_init_indexed(m->decoder.aac, f,
            index->aac_units, index->asc, index->asc_len, index->aac_offset, index->aac_bytes, why)) :
            xz_aac_init(m->decoder.aac, f, why));
        if (!aac_ok) { xz_stem_media_close(m); return NULL; }
        m->rate = m->decoder.aac->rate; channels = 2; /* mono plays on both, as on the stock decks */
        m->frames = (uint64_t)m->decoder.aac->units * XZ_AAC_FRAME;
        if (index) { m->position = UINT64_MAX; m->cache_attempted = 1; } /* reads whole tiles once: a PCM tile cache would only cost its 512 KiB */
        else allocate_cache(m);
    } else if ((adts = raw_adts(f, magic)) != 0) {
        if (adts > 0) *why = XZ_MEDIA_AAC_TYPE;
        fclose(f); free(m); return NULL;
    } else if (!memcmp(magic, "ID3", 3) || (magic[0] == 255 && (magic[1] & 224) == 224)) {
        m->kind = MEDIA_MP3;
        mp3_tag_encoder_lame = 0;
        if (!drmp3_init(&m->decoder.mp3, media_read, mp3_seek, mp3_tell, mp3_tag_meta, f, NULL)) { fclose(f); free(m); return NULL; }
        if (untrimmed) {
            /* Stock's timeline, measured on the unit (AUTO CUE 2026-11-25, live stems r146/r148 2026-11-27):
               the encoder delay of a Xing/Info tag written by LAME ("LAME3.98r", "Lame3.100", case-insensitive)
               is not trimmed, while the same delay field written by another encoder (track 46, "Lavc58.18": 576)
               is trimmed. XZ_STEM_MEDIA_UNTRIMMED_ALL (3) keeps every tag's delay untrimmed (live stems decks 1/2). */
            if (mp3_tag_encoder_lame || untrimmed == XZ_STEM_MEDIA_UNTRIMMED_ALL) m->decoder.mp3.delayInPCMFrames = 0;
            m->decoder.mp3.paddingInPCMFrames = 0;
        }
        /* The stock player decodes a Xing/Info tag frame as a frame of audio (silence); dr_mp3 drops that frame.
           Measured on the unit (2026-11-25, timing LEDGER 1f): a LAME file played on stock's grid only with the
           delay kept and that frame's samples in front. */
        if (untrimmed == XZ_STEM_MEDIA_STOCK_GRID && (m->decoder.mp3.isVBR || m->decoder.mp3.isCBR))
            m->lead = m->decoder.mp3.sampleRate >= 32000 ? 1152u : 576u;
        m->rate = m->decoder.mp3.sampleRate; channels = m->decoder.mp3.channels;
        struct xz_media_index *known = index ? index_hold(index) : index_find(&m->source, untrimmed);
        if (known) {
            m->index = known;
            if (!known->mp3 || !drmp3_bind_seek_table(&m->decoder.mp3, known->points, known->point)) {
                xz_stem_media_close(m); return NULL;
            }
            m->frames = known->frames; m->seek_points = known->point;
        }
        if (index) {
            m->position = UINT64_MAX; /* the first read seeks, as the scan's rewind does */
            m->cache_attempted = 1; /* reads whole tiles once: a PCM tile cache would only cost its 512 KiB */
        } else {
            /* What the checks below refuse is not scanned first. */
            if (channels != 2 || m->rate < 32000 || m->rate > 96000 || (!known && !mp3_index(m, untrimmed)) ||
                !drmp3_seek_to_pcm_frame(&m->decoder.mp3, 0)) {
                xz_stem_media_close(m); return NULL;
            }
            allocate_cache(m);
        }
    } else { fclose(f); free(m); return NULL; }
    if (channels != 2 || m->rate < 32000 || m->rate > 96000 || !m->frames || m->frames > UINT32_MAX) {
        xz_stem_media_close(m); return NULL;
    }
    return m;
}

struct xz_stem_media *xz_stem_media_open(const char *path, int untrimmed) {
    return media_open(path, untrimmed, NULL, NULL);
}
struct xz_stem_media *xz_stem_media_open_why(const char *path, int untrimmed, int *why) {
    return media_open(path, untrimmed, NULL, why);
}
struct xz_stem_media *xz_stem_media_open_indexed(const char *path, int untrimmed, struct xz_media_index *index) {
    struct xz_stem_media *m = index ? media_open(path, untrimmed, index, NULL) : NULL;
    if (m && (!xz_media_same(&m->source, &index->source) || m->frames != index->frames)) {
        xz_stem_media_close(m); m = NULL;
    }
    return m;
}

uint32_t xz_stem_media_rate(const struct xz_stem_media *m) { return m ? m->rate : 0; }
uint64_t xz_stem_media_frames(const struct xz_stem_media *m) { return m ? m->frames + m->lead : 0; }
uint32_t xz_stem_media_lead(const struct xz_stem_media *m) { return m ? m->lead : 0; }
int xz_stem_media_lossless(const struct xz_stem_media *m) { return m && (m->kind == MEDIA_WAV || m->kind == MEDIA_AIFF || m->kind == MEDIA_FLAC); }
int xz_stem_media_aac(const struct xz_stem_media *m) { return m && m->kind == MEDIA_AAC; }
uint64_t xz_stem_media_source_offset(const struct xz_stem_media *m) { return m ? m->source_at : 0; }

/* A seek near the last read of a FLAC. dr_flac searches the whole file for every place, with probes megabytes apart. On the
   unit each can be a read of a busy stick, and REV seeks 11 times a second: steps of 50 to 213 ms on 2026-12-28, of which
   5 ms were work. But a frame is never larger than its samples stored plainly, so the last read's end in the file and the
   distance in samples say between which bytes the place is. Where that does not hold (a damaged file) the whole file is
   searched as before. */
#define FLAC_NEAR_FRAMES (1u << 18)
/* A jump to another part of a FLAC, on a drive that has nothing of that part in memory.
   dr_flac's own search went to the seek table's point before the place and read a header there, then to a guess at 60 % of the
   plain size from it, then halved or guessed again: three or four places some hundred KiB apart. Each was a read of the stream's
   buffer (a FAT32 cluster) that the kernel had not read ahead, and mostly another when the frame crossed the buffer's end: 4 to 6
   waits for the drive one after another, on the deck's real-time thread with its output queue flushed (33 to 66 ms on the unit,
   2027-01-01, of which 14 were work).
   Here the place is guessed between the two nearest known ones: the seek table's points, the file's ends, and what this reader
   decoded before. Between a seek table's points, 10 s apart, the guess was 12 KiB early to 23 KiB late for nine of ten places in two
   tracks, and never over 120 KiB off. The kernel is asked once for the stretch from 32 KiB before the guess (POSIX_FADV_WILLNEED:
   it asks the drive and does not wait, mm/fadvise.c and mm/readahead.c of 3.0.101; one or two of the drive's 64 KiB requests), and
   one frame is decoded where the stretch begins. It says exactly where that is. Mostly the place follows within the stretch; else the
   frame is the next guess's nearest known place, and a file without a seek table is learned that way.
   0: not found this way (a seek table that is wrong, a damaged file): the search above goes on as before, for this reader always. */
#define FLAC_JUMP_STAGES 6u
#define FLAC_READ_AHEAD 4104u /* dr_flac has read up to this much more of the file than it has decoded */
static void flac_learn(struct xz_stem_media *m, uint64_t end) {
    const drflac *flac = m->decoder.flac;
    /* The frame that is decoded ends at most FLAC_READ_AHEAD before the stream's place: there the next one starts. */
    struct flac_mark mark = {flac->currentPCMFrame + flac->currentFLACFrame.pcmFramesRemaining, end - FLAC_READ_AHEAD / 2u};
    if (end < flac->firstFLACFramePosInBytes + FLAC_READ_AHEAD) return;
    if (m->flac_marks) {
        const struct flac_mark *last = &m->flac_mark[(m->flac_marks - 1u) % FLAC_MARKS];
        uint64_t away = last->frame < mark.frame ? mark.frame - last->frame : last->frame - mark.frame;
        if (away < 1u << 17) return; /* playing on: one every three seconds */
    }
    m->flac_mark[m->flac_marks++ % FLAC_MARKS] = mark;
}
static void flac_between(const struct flac_mark *known, uint64_t target, struct flac_mark *lo, struct flac_mark *hi) {
    if (known->frame <= target) { if (known->frame >= lo->frame) *lo = *known; }
    else if (known->frame < hi->frame) *hi = *known;
}
/* Asks the kernel for the file from *asked to end, in whole buffers of the stream, and moves *asked there. */
static void flac_ask(struct xz_stem_media *m, uint64_t *asked, uint64_t end, size_t buffer) {
    end = (end + buffer - 1u) / buffer * buffer;
    if (end > m->source.bytes) end = m->source.bytes;
    if (end <= *asked) return;
#if defined(POSIX_FADV_WILLNEED) && !defined(_WIN32)
    (void)posix_fadvise(fileno(m->file), (off_t)*asked, (off_t)(end - *asked), POSIX_FADV_WILLNEED);
#endif
    *asked = end;
}
static int flac_jump(struct xz_stem_media *m, uint64_t target) {
    drflac *flac = m->decoder.flac;
    uint64_t first = flac->firstFLACFramePosInBytes, block = flac->maxBlockSizeInPCMFrames;
    /* No frame is larger than its samples stored plainly, and few come near it. */
    uint64_t plain = block * flac->channels * ((flac->bitsPerSample + 7u) / 8u) + 64u;
    if (m->flac_plain || !first || !block || m->source.bytes <= first || target >= m->frames) return 0;
    struct flac_mark lo = {0, first}, hi = {m->frames, m->source.bytes};
    for (uint32_t i = 0; i < flac->seekpointCount; i++) {
        const drflac_seekpoint *p = &flac->pSeekpoints[i];
        struct flac_mark known = {p->firstPCMFrame, first + p->flacFrameOffset};
        if (p->firstPCMFrame < m->frames && p->pcmFrameCount && p->flacFrameOffset < m->source.bytes - first)
            flac_between(&known, target, &lo, &hi);
    }
    for (unsigned i = 0; i < m->flac_marks && i < FLAC_MARKS; i++) flac_between(&m->flac_mark[i], target, &lo, &hi);
    size_t buffer = 4096u;
#ifdef __GLIBC__
    buffer = __fbufsize(m->file); /* the stream reads whole buffers from a multiple of its size */
    if (!buffer || buffer & (buffer - 1u)) buffer = 4096u;
#endif
    for (unsigned stage = 0; stage < FLAC_JUMP_STAGES; stage++) {
        if (hi.frame <= lo.frame || hi.byte <= lo.byte || hi.byte > m->source.bytes || lo.byte < first) break;
        uint64_t frame = block * (hi.byte - lo.byte) / (hi.frame - lo.frame) + 1u; /* a frame's bytes in this part, on average */
        uint64_t guess = lo.byte + (uint64_t)((double)(target - lo.frame) / (double)(hi.frame - lo.frame) * (double)(hi.byte - lo.byte));
        /* The guess is the further off the further the known places are: three frames of this part and a sixteenth of the way to
           the nearer one are gone back, 32 KiB at most for 16-bit samples. Not to before the known place below: a learned one is
           up to half FLAC_READ_AHEAD off, either way. */
        uint64_t nearer = guess - lo.byte < hi.byte - guess ? guess - lo.byte : hi.byte - guess;
        uint64_t back = 3u * frame + nearer / 16u, least = lo.byte > first + FLAC_READ_AHEAD ? lo.byte - FLAC_READ_AHEAD : first;
        if (back > 2u * plain) back = 2u * plain;
        uint64_t at = guess > least + back ? guess - back : least;
        drflac_uint64 found = 0;
        /* A guess between places far apart only finds the next nearer place: one frame of it is asked for, not the stretch. */
        uint64_t asked = at / buffer * buffer;
        flac_ask(m, &asked, at + (nearer / 8u > 4u * plain ? 2u : 6u) * plain, buffer);
        if (!drflac_seek_to_frame_at_byte(flac, at, &found)) return 0;
        off_t end = ftello(m->file);
        if (end < 0 || found + block < lo.frame || found > hi.frame) break; /* the known places are not this file's */
        flac_learn(m, (uint64_t)end);
        if (found <= target && target - found <= 8u * block) {
            uint64_t skip = target - found;
            /* What the deck reads now, where the stretch does not hold it: the frames up to the place and three more. */
            flac_ask(m, &asked, (uint64_t)end + (skip / block + 3u) * (frame + frame / 2u), buffer);
            return !skip || drflac_read_pcm_frames_f32(flac, skip, NULL) == skip;
        }
        struct flac_mark here = {found + flac->currentFLACFrame.pcmFramesRemaining, (uint64_t)end - FLAC_READ_AHEAD / 2u};
        if (found <= target) lo = here; else hi = here;
    }
    m->flac_plain = 1;
    return 0;
}
static int flac_place(struct xz_stem_media *m, uint64_t target) {
    drflac *flac = m->decoder.flac;
    uint64_t at = m->position, blocks = 3u * (uint64_t)flac->maxBlockSizeInPCMFrames;
    uint64_t away = target < at ? at - target : target - at, frame = (uint64_t)flac->channels * ((flac->bitsPerSample + 7u) / 8u);
    if (at != UINT64_MAX && at && m->source_at > 1u && blocks && away <= FLAC_NEAR_FRAMES) {
        /* The file was read up to 4 KiB further than it was decoded. Headers and footers take under 32 bytes a block. */
        uint64_t end = m->source_at - 1u, before = blocks, after = blocks;
        if (target < at) before += away; else after += away;
        before = before * frame + away / 16u + 16384u; after = after * frame + away / 16u + 16384u;
        /* Twice: the bytes at the lower bound can pass for a frame's header, CRC and all. Not those at another one. */
        for (unsigned again = 0; again < 2; again++, before += blocks * frame / 2u + 977u)
            if (drflac_seek_to_pcm_frame_between(flac, target, end > before ? end - before : 0, end + after)) return 1;
    }
    return flac_jump(m, target) || drflac_seek_to_pcm_frame(flac, target);
}
static int media_read_uncached(struct xz_stem_media *m, int64_t first, size_t frames, float *out) {
    if (!m || !out || frames > 262144) return -1;
    memset(out, 0, frames * 2 * sizeof(*out));
    if (first < 0) {
        uint64_t skip = (uint64_t)(-(first + 1)) + 1;
        if (skip >= frames) return 0;
        out += (size_t)skip * 2; frames -= (size_t)skip; first = 0;
    }
    if ((uint64_t)first >= m->frames) return 0;
    if (frames > m->frames - (uint64_t)first) frames = (size_t)(m->frames - (uint64_t)first);
    if ((uint64_t)first != m->position) {
        int ok = 0;
        switch (m->kind) {
        case MEDIA_WAV: ok = drwav_seek_to_pcm_frame(&m->decoder.wav, (uint64_t)first); break;
        case MEDIA_FLAC: ok = flac_place(m, (uint64_t)first); break;
        case MEDIA_MP3: {
            /* dr_mp3's internal currentPCMFrame includes encoder delay, while
             * read counts and this API use trimmed PCM. Discard a logical delta;
             * its absolute forward seek mixes those two coordinate systems. */
            uint64_t raw_target = (uint64_t)first + m->decoder.mp3.delayInPCMFrames;
            if (m->seek_points && raw_target >= m->seek_points[0].pcmFrameIndex) {
                ok = drmp3_seek_to_pcm_frame(&m->decoder.mp3, raw_target);
                if (ok) break;
                /* A damaged frame can defeat indexed preroll. Reset before the
                 * exact sequential fallback, including after a partial seek. */
                if (!drmp3_seek_to_pcm_frame(&m->decoder.mp3, 0)) break;
                ok = drmp3_read_pcm_frames_s16(&m->decoder.mp3, (uint64_t)first, NULL) == (uint64_t)first;
                break;
            }
            uint64_t from = m->position;
            ok = 1;
            if ((uint64_t)first < from) { ok = drmp3_seek_to_pcm_frame(&m->decoder.mp3, 0); from = 0; }
            uint64_t skip = (uint64_t)first - from;
            /* stem_mp3.c uses the decoder's s16 output; this is its discard path. */
            if (ok && drmp3_read_pcm_frames_s16(&m->decoder.mp3, skip, NULL) != skip) ok = 0;
            break;
        }
        case MEDIA_VORBIS: ok = stb_vorbis_seek(m->decoder.vorbis, (unsigned)first); break;
        case MEDIA_AIFF: ok = xz_aiff_seek(&m->decoder.aiff, (uint64_t)first); break;
        case MEDIA_AAC: ok = 1; break; /* xz_aac_read finds its own place */
        }
        if (!ok) { m->position = UINT64_MAX; return -1; }
    }
    uint64_t got = 0;
    switch (m->kind) {
    case MEDIA_WAV: got = drwav_read_pcm_frames_f32(&m->decoder.wav, frames, out); break;
    case MEDIA_FLAC: got = drflac_read_pcm_frames_f32(m->decoder.flac, frames, out); break;
    case MEDIA_MP3: got = drmp3_read_pcm_frames_f32(&m->decoder.mp3, frames, out); break;
    case MEDIA_VORBIS: got = (unsigned)stb_vorbis_get_samples_float_interleaved(m->decoder.vorbis, 2, out, (int)frames * 2); break;
    case MEDIA_AIFF: got = xz_aiff_read(&m->decoder.aiff, frames, out); break;
    case MEDIA_AAC: got = xz_aac_read(m->decoder.aac, (uint64_t)first, frames, out); break;
    }
    m->position = (uint64_t)first + got;
    /* The stream's own position: no system call once the stream has read (the C library keeps the offset). */
    { off_t at = m->file ? ftello(m->file) : (off_t)-1; m->source_at = at < 0 ? 0 : (uint64_t)at + 1u; }
    if (got != frames) { m->position = UINT64_MAX; return -1; }
    if (m->kind == MEDIA_FLAC && m->source_at) flac_learn(m, m->source_at - 1u);
    for (size_t i = 0; i < frames * 2; ++i) if (!isfinite(out[i])) {
        m->position = UINT64_MAX; return -1;
    }
    return 0;
}

int xz_stem_media_read(struct xz_stem_media *m, int64_t first, size_t frames, float *out) {
    if (!m || !out || frames > 262144) return -1;
    if (m->lead) {
        /* The lead reads as silence: subtract without signed 64-bit overflow when first < 0. */
        if (first < 0) {
            uint64_t before = (uint64_t)(-(first + 1)) + 1 + m->lead;
            if (before >= frames) { memset(out, 0, frames * 2 * sizeof(*out)); return 0; }
            memset(out, 0, (size_t)before * 2 * sizeof(*out));
            out += (size_t)before * 2; frames -= (size_t)before; first = 0;
        } else {
            first -= (int64_t)m->lead;
        }
    }
    if (!m->pcm_cache) return media_read_uncached(m, first, frames, out);
    memset(out, 0, frames * 2 * sizeof(*out));
    if (first < 0) {
        uint64_t skip = (uint64_t)(-(first + 1)) + 1;
        if (skip >= frames) return 0;
        out += (size_t)skip * 2; frames -= (size_t)skip; first = 0;
    }
    if ((uint64_t)first >= m->frames) return 0;
    if (frames > m->frames - (uint64_t)first) frames = (size_t)(m->frames - (uint64_t)first);
    while (frames) {
        uint64_t tile = (uint64_t)first / MP3_CACHE_FRAMES * MP3_CACHE_FRAMES;
        unsigned slot;
        for (slot = 0; slot < MP3_CACHE_TILES; ++slot)
            if (m->cache_frames[slot] && m->cache_first[slot] == tile) break;
        if (slot == MP3_CACHE_TILES) {
            slot = m->cache_next;
            m->cache_next = (m->cache_next + 1u) % MP3_CACHE_TILES;
            m->cache_frames[slot] = 0;
            size_t count = (size_t)(m->frames - tile);
            if (count > MP3_CACHE_FRAMES) count = MP3_CACHE_FRAMES;
            if (media_read_uncached(m, (int64_t)tile, count,
                    m->pcm_cache + slot * MP3_CACHE_FRAMES * 2u)) return -1;
            m->cache_first[slot] = tile;
            m->cache_frames[slot] = count;
        }
        size_t offset = (size_t)((uint64_t)first - tile);
        size_t count = m->cache_frames[slot] - offset;
        if (count > frames) count = frames;
        memcpy(out, m->pcm_cache + (slot * MP3_CACHE_FRAMES + offset) * 2u,
               count * 2u * sizeof(*out));
        first += (int64_t)count; frames -= count; out += count * 2u;
    }
    return 0;
}

void xz_stem_media_warm(struct xz_stem_media *m, uint64_t first, unsigned tiles) {
    if (!m || !m->pcm_cache || !tiles) return;
    if (tiles > MP3_CACHE_TILES) tiles = MP3_CACHE_TILES;
    uint64_t pos = first > m->lead ? first - m->lead : 0;
    uint64_t tile = pos / MP3_CACHE_FRAMES * MP3_CACHE_FRAMES;
    for (unsigned i = 0; i < tiles && tile < m->frames; ++i, tile += MP3_CACHE_FRAMES) {
        unsigned slot;
        for (slot = 0; slot < MP3_CACHE_TILES; ++slot)
            if (m->cache_frames[slot] && m->cache_first[slot] == tile) break;
        if (slot < MP3_CACHE_TILES) continue;
        slot = m->cache_next;
        m->cache_next = (m->cache_next + 1u) % MP3_CACHE_TILES;
        m->cache_frames[slot] = 0;
        size_t count = (size_t)(m->frames - tile);
        if (count > MP3_CACHE_FRAMES) count = MP3_CACHE_FRAMES;
        if (media_read_uncached(m, (int64_t)tile, count, m->pcm_cache + slot * MP3_CACHE_FRAMES * 2u)) break;
        m->cache_first[slot] = tile;
        m->cache_frames[slot] = count;
    }
}

/* Last: the decoder's own macros and static names reach nothing above. */
#include "faad3_lc.h"
