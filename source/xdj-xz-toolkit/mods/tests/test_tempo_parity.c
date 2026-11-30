/* DECK 3/4 tempo against a stock deck at the same TEMPO fader position (GitHub #5: decks 3/4 play faster or slower than
   decks 1/2). The fader packet (code 0x410a, operation 5, position -1..1) goes through the production decoder,
   selector and player; the stock tempo is playengine::Tempo::setSliderPosition (firmware 1.26, 0x74bf0) with its
   STEP_TBL (range %, step in 0.01 %, scale): 6/2/0.5, 10/5/0.2, 16/5/0.2, 100/50/0.02, truncated toward zero.
   Prints, per range, how many fader positions give a different tempo and the largest difference in ppm. */
#define main upstream_player_main
#include "../test_extra_player.c"
#undef main
#include "../deck_select.h"

static struct xz_deck_select selector;
static int fader_packet(int side, float value) {
 unsigned char raw[24] = {0}; uint16_t code = 0x410a;
 memcpy(raw + 8, &code, 2); raw[10] = (unsigned char)(side + 1); raw[11] = 5;
 memcpy(raw + 16, &value, 4);
 struct xz_ds_key key; assert(xz_ds_key_decode_global(raw, &key));
 struct xz_ds_outcome result = xz_deck_select_global_player(&selector, &key, clock_ms);
 if (result.verdict != XZ_DS_DELIVER) return 0;
 assert(result.event.kind == XZ_EXTRA_IN_TEMPO);
 assert(input(result.event)); step();
 return 1;
}
static int32_t stock_x100(float f, int range) {
 int step = range == 6 ? 2 : range == 100 ? 50 : 5;
 double scale = range == 6 ? .5 : range == 100 ? .02 : .2;
 float s15 = f * (float)range;             /* vmul.f32 */
 double d = (double)s15 * scale * 100.;    /* vmul.f64 x2 */
 return (int32_t)d * step;                 /* vcvt.s32.f64 truncates; mul by the step */
}
int main(int argc, char **argv) {
 assert(argc == 2); assert(!pthread_mutex_init(&f.lock, NULL));
 snprintf(fixtures, sizeof fixtures, "%s", argv[1]);
 snprintf(anlz_dir, sizeof anlz_dir, "%s/anlz", argv[1]);
 struct xz_xp_env env = {{NULL, fake_link, fake_submit, fake_flush, fake_position, fake_transition}, now_ms, resolve, master_bpm, NULL, NULL, 0, 0};
 p = xz_xp_create(&env); assert(p); clock_ms = 1000; fake_route(4100); step();
 load(0, 1); step();
 xz_deck_select_init(&selector); xz_deck_select_route(&selector, 1);
 struct xz_ds_outcome selected; xz_deck_select_toggle(&selector, 0, &selected); assert(selected.toggled);
 const int ranges[] = {10, 16, 100, 6}; /* the deck starts at +-10 %; TEMPO RANGE cycles 6 -> 10 -> 16 -> WIDE -> 6 */
 unsigned total_bad = 0, total = 0;
 for (unsigned r = 0; r < 4; r++) {
  if (r) press(0, XZ_EXTRA_IN_TEMPO_RANGE);
  assert(view.deck[0].tempo_range == ranges[r] || (ranges[r] == 100 && view.deck[0].tempo_range >= 100));
  unsigned bad = 0, n = 0; double worst = 0;
  for (int sign = -1; sign <= 1; sign += 2) {
   clock_ms += 200; assert(fader_packet(0, 0.f));
   for (int i = 1; i <= 20000; i++) {
    float value = sign * (float)i / 20000.f;
    clock_ms++;
    if (!fader_packet(0, value)) continue;
    int32_t deck = view.deck[0].tempo_x100, stock = stock_x100(value, ranges[r]);
    n++;
    if (deck != stock) { bad++; double ppm = fabs((double)(deck - stock)) * 100.; if (ppm > worst) worst = ppm; }
   }
  }
  printf("TEMPO range=%d positions=%u different=%u (%.2f %%) worst=%.0f ppm\n", ranges[r], n, bad, 100. * bad / (n ? n : 1), worst);
  total_bad += bad; total += n;
 }
 printf("RESULT tempo-parity positions=%u different=%u (%.2f %%)\n", total, total_bad, 100. * total_bad / (total ? total : 1));
 xz_xp_destroy(p);
 /* The hardware fader's own value reaches the player (tempo_fader), so every position must give stock's tempo. */
 return total_bad == 0 && total > 0 ? 0 : 1;
}
