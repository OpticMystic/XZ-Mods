/* SPDX-License-Identifier: MIT
 * Compiles the vendored FAAD3 decoder (vendor/faad3, LGPL-2.1-or-later) into the including file: AAC-LC, one or two
 * channels, 1024-sample frames. SBR, parametric stereo, DRC, DAB and coupling are not built; their sources are not
 * vendored. Include it once, last. */
#define MAX_CHANNELS 2
#define FAAD_DISABLE_SBR
#define FAAD_DISABLE_PS
#define FAAD_DISABLE_DRC
#define FAAD_DISABLE_DAB
#define COMMON_PREFIX faad_
/* A C library in strict mode hides M_PI, and stb_vorbis then leaves its own behind, in single precision. The decoder's
 * tables need it whole: with that one, one sample in two thousand was rounded the other way than in the desktop app. */
#undef M_PI
#define M_PI 3.14159265358979323846
#include "vendor/faad3/sfb_tables.c"
#include "vendor/faad3/fft.c"
#include "vendor/faad3/bits.c"
#include "vendor/faad3/asc.c"
#include "vendor/faad3/huffman.c"
#include "vendor/faad3/dequant.c"
#include "vendor/faad3/tns.c"
#include "vendor/faad3/stereo.c"
#include "vendor/faad3/imdct.c"
#include "vendor/faad3/syntax.c"
#include "vendor/faad3/decoder.c"
/* The two entry points of upstream's sbr.c, as it defines them without SBR. */
faad_status sbr_decode_extension(struct faad_decoder *dec, BitReader *bs, uint32_t ch0, uint32_t syntax_id, bool crc) {
    (void)dec; (void)bs; (void)ch0; (void)syntax_id; (void)crc;
    return FAAD_OK;
}
void sbr_apply(struct faad_decoder *dec, uint32_t num_ch, float *pcm) { (void)dec; (void)num_ch; (void)pcm; }
