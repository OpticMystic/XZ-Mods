/* SPDX-License-Identifier: MIT */
/* One Ogg Vorbis file of a four-stem set (mods/audio/foreign_stems.c), checked with the player's decoder and its
 * options (mods/audio/stem_media.c). On Windows files are opened by UTF-8 path, as in overcue_windows.c. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
static FILE *open_stem(const char *path) {
    wchar_t wide[4096];
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 4096) ? _wfopen(wide, L"rb") : NULL;
}
#else
static FILE *open_stem(const char *path) { return fopen(path, "rb"); }
#endif
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_INTEGER_CONVERSION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wtautological-compare"
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#include "../mods/audio/vendor/stb_vorbis.c"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#define BLOCK 8192

static int block(stb_vorbis *v, unsigned n, float *out) {
    unsigned got = 0;
    while (got < n) {
        int more = stb_vorbis_get_samples_float_interleaved(v, 2, out + got * 2, (int)(n - got) * 2);
        if (more <= 0) return 0;
        got += (unsigned)more;
    }
    for (unsigned i = 0; i < n * 2; i++) if (!isfinite(out[i])) return 0;
    return 1;
}

/* The file's frame count when it decodes completely to finite 44.1 kHz stereo audio, in order and again after a jump
 * back to the middle, as the player reads it after a seek; 0 otherwise. */
uint64_t xz_vorbis_stem_check(const char *path) {
    int error = 0;
    FILE *file = open_stem(path);
    if (!file) return 0;
    stb_vorbis *v = stb_vorbis_open_file(file, 0, &error, NULL);
    if (!v) { fclose(file); return 0; }
    stb_vorbis_info info = stb_vorbis_get_info(v);
    static float pcm[BLOCK * 2], kept[BLOCK * 2];
    uint64_t frames = stb_vorbis_stream_length_in_samples(v);
    int ok = info.sample_rate == 44100 && info.channels == 2 && frames;
    uint64_t middle = frames / 2 / BLOCK * BLOCK;
    for (uint64_t at = 0; ok && at < frames; at += BLOCK) {
        unsigned n = frames - at < BLOCK ? (unsigned)(frames - at) : BLOCK;
        ok = block(v, n, pcm);
        if (at == middle) memcpy(kept, pcm, sizeof(kept));
    }
    if (ok) {
        unsigned n = frames - middle < BLOCK ? (unsigned)(frames - middle) : BLOCK;
        ok = stb_vorbis_seek(v, (unsigned)middle) && block(v, n, pcm);
        for (unsigned i = 0; ok && i < n * 2; i++) ok = fabsf(pcm[i] - kept[i]) < 1e-4f;
    }
    stb_vorbis_close(v);
    fclose(file);
    return ok ? frames : 0;
}
