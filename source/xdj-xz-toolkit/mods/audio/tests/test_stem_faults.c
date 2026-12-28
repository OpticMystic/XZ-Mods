/* SPDX-License-Identifier: MIT */
/* Four-stem sets with something wrong with them, and tracks shorter than a set is usually lined up on
   (verify_stem_faults.py makes the files). Link with --wrap=fread.
     damaged SOURCE DECK.s16 STEMS STEM PAGE deck12|deck34   one page of one stem holds other bytes than were written:
                                      the stem is silent for that page, everything else plays bit for bit
     reads SOURCE DECK.s16 STEMS deck12|deck34    a read of the stick that fails once, and one that is wrong once: exact
     pulled SOURCE DECK.s16 STEMS deck12|deck34   every read fails: the stems end and the deck plays its track
     lines-up SOURCE DECK.s16 STEMS AT deck12|deck34   the deck stands at frame AT when its set opens
     full-mix SOURCE DECK.s16 PAGE deck12    an OverCue set whose full mix has a damaged page: its stems do not mind, and the
                                      page is not taken for a stem's
     hurry SOURCE DECK.s16            pages read without their SHA-256: thousands of damaged ones, each is found by the
                                      checksums of its FLAC frames
     never SOURCE DECK.s16 deck34     a set that cannot be lined up ends; it is not "loading" for ever */
#ifdef NDEBUG
#error these checks are assertions
#endif
#define _GNU_SOURCE
#include "../overcue_stream.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define PAGE 32768
enum { DRUMS, INST, VOCAL, BASS };
static const char *const stem_name[4] = {"drums", "inst", "vocal", "bass"};
static int16_t *deck, *stem[4];
static size_t frames, stem_length;
static int bad_stem = -1; static int64_t bad_page;
/* The stick: page reads (over 16 KiB) from the call `fail_from` on, `fail_count` of them, come back short or changed. */
static int page_reads, fail_from = -1, fail_count, fail_changed;
size_t __real_fread(void *, size_t, size_t, FILE *);
size_t __wrap_fread(void *out, size_t size, size_t n, FILE *f) {
    size_t got = __real_fread(out, size, n, f);
    if (size * n <= 16384) return got;
    int from = __atomic_load_n(&fail_from, __ATOMIC_ACQUIRE), at = __atomic_fetch_add(&page_reads, 1, __ATOMIC_ACQ_REL);
    if (from < 0 || at < from || at >= from + fail_count) return got;
    if (!fail_changed) return got / 2;
    ((unsigned char *)out)[size * n / 2] ^= 0x55;
    return got;
}
/* Holds the lining up until the deck stands where the test wants it. */
static int held;
int xz_ram_track_load_window(void) { return __atomic_load_n(&held, __ATOMIC_ACQUIRE); }
void xz_log(const char *text) { printf("  log: %s\n", text); }

static void nap(unsigned ms) { struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L}; nanosleep(&t, NULL); }
static int16_t *load(const char *path, size_t *count) {
    FILE *f = fopen(path, "rb"); if (!f) perror(path);
    assert(f);
    fseek(f, 0, SEEK_END); long bytes = ftell(f); rewind(f);
    int16_t *pcm = malloc((size_t)bytes); assert(pcm && __real_fread(pcm, 1, (size_t)bytes, f) == (size_t)bytes); fclose(f);
    *count = (size_t)bytes / 4; return pcm;
}
static struct xz_oc_status status(struct xz_oc_stream *s) { struct xz_oc_status now; xz_oc_stream_status(s, &now); return now; }
static struct xz_oc_stream *open_deck(const char *source, int owned, int32_t at) {
    char error[256] = "";
    __atomic_store_n(&held, 1, __ATOMIC_RELEASE);
    struct xz_oc_stream *s = owned ? xz_oc_stream_open_owned(source, 44100, frames, XZ_STEM_MEDIA_STOCK_GRID, error, sizeof error, NULL, NULL)
                                   : xz_oc_stream_open(source, 44100, error, sizeof error);
    if (!s) fprintf(stderr, "%s\n", error);
    assert(s);
    if (!owned) xz_oc_stream_track_frames(s, frames);
    xz_oc_stream_position(s, at);
    __atomic_store_n(&held, 0, __ATOMIC_RELEASE);
    return s;
}
static int whole(struct xz_oc_stream *s) { /* 1 built, 0 the stems ended or did not come in 20 s */
    for (int i = 0; i < 4000; i++, nap(5)) {
        struct xz_oc_status now = status(s);
        if (now.state == XZ_OC_ERROR) return 0;
        if (now.aligned_from && now.flat_chunks && now.flat_built == now.flat_chunks) return 1;
    }
    return 0;
}
static float clamp(float v) { return v > 1 ? 1 : v < -1 ? -1 : v; }
static int32_t part(unsigned r, int64_t at, unsigned c) {
    if (at < 0 || (size_t)at >= stem_length || ((int)r == bad_stem && at / PAGE == bad_page)) return 0;
    return stem[r][at * 2 + c];
}
/* The whole track without `muted`, every sample; returns the frames checked. */
static size_t play(struct xz_oc_stream *s, unsigned muted) {
    float level[4] = {1, 1, 1, 1}; static float pcm[512 * 2]; level[muted] = 0;
    for (int twice = 0; twice < 2; twice++) { for (int i = 0; i < 1024; i++) pcm[i] = deck[i] / 32768.f; xz_oc_stream_mix4_trace(s, pcm, 512, 0, level, NULL); } /* the fade */
    size_t at = 0;
    for (; at + 512 <= frames; at += 512) {
        for (int i = 0; i < 1024; i++) pcm[i] = deck[at * 2 + (size_t)i] / 32768.f;
        xz_oc_stream_mix4_trace(s, pcm, 512, (int64_t)at, level, NULL);
        for (int i = 0; i < 1024; i++) {
            int32_t want = 0;
            for (unsigned r = 0; r < 4; r++) if (r != muted) want += part(r, (int64_t)at + i / 2, (unsigned)i & 1);
            float exact = clamp((float)want / 32768.f);
            if (pcm[i] != exact) { fprintf(stderr, "frame %zu: %.9g, not %.9g\n", at + (size_t)i / 2, (double)pcm[i], (double)exact); abort(); }
        }
    }
    return at;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0); assert(argc > 4);
    const char *mode = argv[1], *source = argv[2]; const int owned = !strcmp(argv[argc - 1], "deck34");
    deck = load(argv[3], &frames);
    if (strcmp(mode, "never") && strcmp(mode, "full-mix") && strcmp(mode, "hurry")) for (unsigned r = 0; r < 4; r++) {
        char path[4096]; snprintf(path, sizeof path, "%s/%s.s16", argv[4], stem_name[r]); stem[r] = load(path, &stem_length);
    }
    struct xz_oc_stream *s;
    if (!strcmp(mode, "damaged")) {
        for (unsigned r = 0; r < 4; r++) if (!strcmp(argv[5], stem_name[r])) bad_stem = (int)r;
        bad_page = atoll(argv[6]); s = open_deck(source, owned, 0);
        assert(whole(s));
        size_t n = 0; for (unsigned r = 0; r < 4; r++) n += play(s, r);
        printf("PASS one damaged page of %s: %zu frames exact, the stem silent for its page\n", argv[5], n);
    } else if (!strcmp(mode, "reads")) {
        for (fail_changed = 0; fail_changed < 2; fail_changed++) {
            __atomic_store_n(&fail_from, -1, __ATOMIC_RELEASE); page_reads = 0; fail_count = 1;
            __atomic_store_n(&fail_from, 30, __ATOMIC_RELEASE);
            s = open_deck(source, owned, 0); assert(whole(s) && __atomic_load_n(&page_reads, __ATOMIC_ACQUIRE) > 31);
            size_t n = play(s, VOCAL); xz_oc_stream_close(s);
            printf("PASS one %s read: %zu frames exact\n", fail_changed ? "wrong" : "failed", n);
        }
        s = NULL;
    } else if (!strcmp(mode, "pulled")) {
        fail_count = 1 << 30; fail_from = 30; s = open_deck(source, owned, 0);
        assert(!whole(s));
        float level[4] = {1, 1, 0, 1}, pcm[1024]; int back = 0; int64_t at = 0;
        for (int i = 0; i < 400 && back < 3; i++, at += 512, nap(2)) {
            for (int k = 0; k < 1024; k++) pcm[k] = deck[at * 2 + k] / 32768.f;
            xz_oc_stream_mix4_trace(s, pcm, 512, at, level, NULL);
            int same = 1; for (int k = 0; k < 1024; k++) same &= pcm[k] == deck[at * 2 + k] / 32768.f;
            back = same ? back + 1 : 0;
        }
        assert(back == 3 && __atomic_load_n(&page_reads, __ATOMIC_ACQUIRE) < 60);
        puts("PASS a stick that answers no more: the stems end, the deck plays its track");
    } else if (!strcmp(mode, "lines-up")) {
        s = open_deck(source, owned, (int32_t)atol(argv[5]));
        assert(whole(s) && (double)status(s).aligned_offset == 0);
        printf("PASS lined up with the deck at frame %s of %zu, %zu frames exact\n", argv[5], frames, play(s, DRUMS));
    } else if (!strcmp(mode, "full-mix")) {
        const int64_t page = atoll(argv[4]); static float pcm[2048 * 2]; static int16_t raw[2048 * 2];
        s = open_deck(source, owned, 0); assert(whole(s) && s->assets.roles != 4);
        assert(xz_oc_read(&s->assets.reference, page * PAGE, 2048, raw) == XZ_OC_DAMAGED);
        assert(prepared_read(s, 7, page * PAGE, 2048, pcm) == XZ_OC_DAMAGED && prepared_read(s, 0, page * PAGE, 2048, pcm) == XZ_OC_DAMAGED);
        assert(!s->damaged_count && status(s).state != XZ_OC_ERROR && !prepared_read(s, 7, (page - 2) * PAGE, 2048, pcm));
        /* No levels ask for a full mix: a plan names one stem at a time. */
        const unsigned count = s->role_count;
        for (unsigned four = 0; four < 2; four++) for (unsigned code = 0; code < 625; code++) {
            const float at[5] = {0, .25f, .5f, 1, 2}, level[4] = {at[code % 5], at[code / 5 % 5], at[code / 25 % 5], at[code / 125]};
            struct xz_oc_plan plan; s->role_count = four ? 4 : 3; assert(!stream_plan(s, level, &plan));
            for (unsigned i = 0; i < 3; i++) assert(!(plan.mask[i] & (plan.mask[i] - 1u)) && plan.mask[i] < (four ? 16u : 8u));
        }
        s->role_count = count;
        puts("PASS a damaged page of a full mix is no stem's, and no plan reads a full mix");
    } else if (!strcmp(mode, "hurry")) {
        /* One flipped bit, a flipped byte, a block of zeros, and what the stick does: 8 KiB of another place of this or another
           stem file, at any byte. */
        struct xz_oc_assets a; char error[200] = ""; assert(!xz_oc_open(source, &a, error, sizeof error)); s = NULL;
        static unsigned char good[XZ_OC_COMPRESSED_MAX], other[8192]; static int16_t want[PAGE * 2], got[PAGE * 2]; uint32_t x = 12345; unsigned tried = 0, same = 0;
        for (unsigned i = 0; i < 4000; i++) {
#define DICE(n) ((x ^= x << 13, x ^= x >> 17, x ^= x << 5) % (uint32_t)(n))
            struct xz_oc_file *f = &a.role[DICE(4)], *g = &a.role[DICE(4)]; const uint32_t page = DICE(f->page_count - 1), from = DICE(g->page_count - 1);
            const struct xz_oc_page p = f->pages[page];
            assert(!fseek(f->file, (long)p.offset, SEEK_SET) && __real_fread(good, 1, p.compressed, f->file) == p.compressed);
            FILE *file = f->file; unsigned char *bad = malloc(p.offset + p.compressed); assert(bad); memcpy(bad + p.offset, good, p.compressed);
            const uint32_t at = DICE(p.compressed), n = p.compressed - at < 8192 ? p.compressed - at : 8192;
            switch (i % 4) {
            case 0: bad[p.offset + at] ^= (unsigned char)(1u << DICE(8)); break;
            case 1: bad[p.offset + at] ^= (unsigned char)(1u + DICE(255)); break;
            case 2: memset(bad + p.offset + at, 0, n); break;
            default: assert(!fseek(g->file, (long)(g->pages[from].offset + DICE(4096)), SEEK_SET) && __real_fread(other, 1, n, g->file) == n); memcpy(bad + p.offset + at, other, n);
            }
            if (!memcmp(bad + p.offset, good, p.compressed)) { free(bad); continue; }
            f->hurry = 1; for (unsigned k = 0; k < XZ_OC_PAGE_SLOTS; k++) f->cached_page[k] = UINT32_MAX;
            assert(!xz_oc_read(f, (int64_t)page * PAGE, PAGE, want));
            for (unsigned k = 0; k < XZ_OC_PAGE_SLOTS; k++) f->cached_page[k] = UINT32_MAX;
            f->file = fmemopen(bad, p.offset + p.compressed, "rb"); assert(f->file);
            const int rc = xz_oc_read(f, (int64_t)page * PAGE, PAGE, got); fclose(f->file); f->file = file; free(bad); tried++;
            if (!rc) { same += !memcmp(want, got, sizeof want); assert(!memcmp(want, got, sizeof want)); } /* bits that carry no sound */
            else assert(rc == XZ_OC_DAMAGED);
        }
        xz_oc_close(&a);
        printf("PASS %u damaged pages without a SHA-256: %u found, %u of them sounded the same, none was let through\n", tried, tried - same, same);
    } else {
        assert(!strcmp(mode, "never")); s = open_deck(source, owned, 0);
        int i = 0; for (; i < 2000 && status(s).state != XZ_OC_ERROR; i++) nap(5);
        assert(status(s).state == XZ_OC_ERROR);
        printf("PASS a set that does not fit the track ends after %.1f s\n", i * .005);
    }
    xz_oc_stream_close(s); free(deck); for (unsigned r = 0; r < 4; r++) free(stem[r]);
    return 0;
}
