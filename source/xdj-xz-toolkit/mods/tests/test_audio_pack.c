/* SPDX-License-Identifier: GPL-2.0-only */
/* The transport's private float-to-24-bit packing for test_audio_objects.c; its source stays a byte-identical copy. */
#include "../audio/usb_transport/usb_transport.c"

__attribute__((visibility("default"))) int xz_test_pack(const float *pcm, unsigned frames, uint8_t *out);
int xz_test_pack(const float *pcm, unsigned frames, uint8_t *out) {
    static struct block b;
    if (!pack_block(&b, pcm, frames)) return 0;
    memcpy(out, b.pcm, frames * 6);
    return 1;
}
