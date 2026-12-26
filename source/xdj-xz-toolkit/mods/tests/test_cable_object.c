/* SPDX-License-Identifier: MIT */
/* The loopback-cable picture through its public calls, as raw bytes for verify_cable_object.py: every picture box of
   the interface, the whole loop, every state and failing part, the travelling signal, and the operation counts the
   budget is compared with. Usage: test_cable_object OUTPUT */
#include "ui/cable_anim.h"
#include <stdio.h>
#include <stdlib.h>

static FILE *out;
static void put(const void *p, size_t n) { if (fwrite(p, 1, n, out) != n) { perror("write"); exit(2); } }
static void frame(const struct xz_cable_picture *pic, const struct xz_cable_look *look, uint32_t t, int signal, uint32_t budget) {
 uint32_t ops = xz_cable_draw(pic, t, look, signal, budget);
 put(&ops, sizeof ops); put(pic->px, (size_t)pic->w * (size_t)pic->h * sizeof *pic->px);
}
int main(int argc, char **argv) {
 /* MODERN card, CLASSIC card, MODERN 4 DECKS, CLASSIC 4 DECKS, and the master with its larger lettering */
 static const int sizes[][2] = {{262, 68}, {196, 58}, {300, 116}, {196, 74}, {1280, 376}};
 static const struct xz_cable_palette palette = {0x0c0c0c, 0x161616, 0x050505, 0x9a9a9a, 0xffa82e, 0x007de1, 0xffffff,
  0x28e028, 0xff4619, 0x4a4a4a, 0xb8b8b8, 0xffffff, 0};
 if (argc != 2 || !(out = fopen(argv[1], "wb"))) return 2;
 for (size_t s = 0; s < sizeof sizes / sizeof *sizes; s++) {
  int w = sizes[s][0], h = sizes[s][1];
  struct xz_cable_picture pic = {calloc((size_t)w * (size_t)h, sizeof(uint16_t)), calloc((size_t)w * (size_t)h, 1), w, h};
  if (!pic.px || !pic.cov) return 2;
  struct xz_cable_look look;
  xz_cable_look_of(&look, &palette, 1, 0);
  /* 16 ms steps of the interface at a stride off the baked 60 fps grid, so poses and visibility interpolate */
  uint32_t step = w > 400 ? 1008u : 48u;
  for (uint32_t t = 0; t < xz_cable_loop_ms(); t += step) frame(&pic, &look, t, XZ_CABLE_SIGNAL_LOOP, UINT32_MAX);
  frame(&pic, &look, 2000u, XZ_CABLE_SIGNAL_LOOP, 1u);           /* over the budget: the picture stays */
  for (int state = 1; state <= 7; state++) for (int part = 0; part <= (state == 6 ? 4 : 0); part++) {
   xz_cable_look_of(&look, &palette, state, part);
   frame(&pic, &look, xz_cable_rest_ms(look.mark), XZ_CABLE_SIGNAL_NONE, 0);
  }
  xz_cable_look_of(&look, &palette, 2, 0);
  for (int signal = 0; signal <= 1160; signal += w > 400 ? 290 : 29) frame(&pic, &look, 0, signal, 0);
  for (int mark = XZ_CABLE_MARK_USB1; mark <= XZ_CABLE_MARK_SELECTOR; mark++) for (uint32_t t = 0; t < xz_cable_loop_ms(); t += 97u) {
   int at[3] = {0, 0, 0}; at[2] = xz_cable_anchor(w, h, t, mark, &at[0], &at[1]); put(at, sizeof at);
  }
  free(pic.px); free(pic.cov);
 }
 return fclose(out) ? 2 : 0;
}
