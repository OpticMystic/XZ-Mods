/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* Stock's MASTER REC objects in the gig's stock memory, for the real recorder_state.c, recorder_poll.c and
   recorder_ring.c (included: its code guards are private). The recorder's own guards are the ones its host test has. */
#define main recorder_state_test_main
#include "../test_recorder_state.c"
#undef main
#undef CHECK
#include "../../recorder_ring.c"
#include "gig.h"

static uint32_t input_at, writer_at, comp_at, text_at[2];

int gig_rec_code(uint32_t address, void *out, size_t n) {
 for (unsigned i = 0; i < sizeof code / sizeof *code; i++)
  if (address >= code[i].a && address + n <= code[i].a + code[i].n) { memcpy(out, code[i].b + (address - code[i].a), n); return 0; }
 for (unsigned i = 0; i < sizeof guards / sizeof *guards; i++)
  if (address >= guards[i].address && address + n <= guards[i].address + guards[i].length) {
   memcpy(out, guards[i].bytes + (address - guards[i].address), n); return 0;
  }
 return -1;
}
void gig_rec_layout(uint32_t engine, uint32_t scratch, uint32_t ring_at) {
 input_at = scratch; writer_at = scratch + 0x100; comp_at = scratch + 0x400; text_at[0] = scratch + 0x808; text_at[1] = scratch + 0x1008;
 gig_memory_put(engine + XZ126_REC_ENGINE_INPUT, input_at);
 gig_memory_put(input_at + XZ126_REC_INPUT_WRITER, writer_at);
 gig_memory_put(writer_at, XZ126_REC_WRITER_VTABLE); gig_memory_put(writer_at + 0x3c, XZ126_REC_WRITER_VTABLE2);
 gig_memory_put(writer_at + 0x84, comp_at);
 gig_memory_put(comp_at + 4, ring_at);
 gig_rec_set(0, 0, 0, "/media/usb1/sda1/PIONEER REC/REC000.WAV");
}
/* As WavWriter leaves its fields; the path is a new string each time (stock's String is immutable). */
void gig_rec_set(int recording, int32_t file, uint32_t frames, const char *path) {
 static int which; static char shown[256];
 if (strcmp(shown, path)) {
  which ^= 1; snprintf(shown, sizeof shown, "%s", path);
  uint32_t at_ = text_at[which]; unsigned n = 0;
  gig_memory_put(at_ - 8, 1); gig_memory_put(at_ - 4, 256);
  for (; shown[n]; n++) gig_memory_put(at_ + 4 * n, (unsigned char)shown[n]);
  gig_memory_put(at_ + 4 * n, 0);
  gig_memory_put(writer_at + 0x8c, at_);
 }
 uint32_t index = frames % XZ126_REC_RING_FRAMES;
 gig_memory_put(writer_at + 0xa8, (uint32_t)file);
 gig_memory_put(writer_at + 0x98, recording ? 0 : 2);
 gig_memory_put(writer_at + 0x7c, frames);
 gig_memory_put(comp_at + 0x08, index); gig_memory_put(comp_at + 0x0c, index);
 unsigned char on = recording != 0;
 gig_memory_bytes(writer_at + 0x9c, &on, 1);
}
