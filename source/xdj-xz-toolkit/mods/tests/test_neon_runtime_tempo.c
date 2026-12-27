/* SPDX-License-Identifier: MIT */
/* Regression test for Bug 5: runtime.c xz_runtime_deck_global_input() must feed
 * xz_deck_select_feedback() on XZ_DS_KEY_TEMPO (0x410a) so Deck 3/4's tempo fader
 * neither freezes after SYNC off nor slams BPM without soft takeover pickup. */
#ifdef NDEBUG
#error Runtime tempo feedback regression test requires active assertions
#endif
#include "../runtime.c"
#include "../deck_select.c"
#include <assert.h>
#include <stdio.h>

/* Minimal runtime link stubs. */
static uint32_t fake_ms = 1000;
uint32_t xz_game_milliseconds(void) { return fake_ms; }
static struct xz_extra_decks mock_feedback;
static int mock_route_up = 1;
struct xz_extra_route xz_extra_decks_route(void) { return (struct xz_extra_route){.available = 1, .route_up = mock_route_up}; }
uint32_t xz_extra_decks_epoch(void) { return 1u; }
unsigned xz_extra_decks_control_revision(void) { return 1u; }
int xz_extra_decks_snapshot(struct xz_extra_decks *out) { *out = mock_feedback; return mock_route_up; }
void xz_extra_decks_publish_sides(int l, int r) { (void)l; (void)r; }
void xz_extra_decks_native_master_selected(unsigned d) { (void)d; }

static struct xz_extra_deck_event last_tempo_ev;
static unsigned tempo_deliveries, tempo_live_deliveries;
int xz_extra_deck_input(const struct xz_extra_deck_event *e) {
 if (e && e->kind == XZ_EXTRA_IN_TEMPO) {
  last_tempo_ev = *e;
  tempo_deliveries++;
  if (!e->held) tempo_live_deliveries++;
 }
 return 1;
}

void xz_cue_init(struct xz_cue *c, struct xz_cue_api a) { (void)c; (void)a; }
void xz_cue_settings(struct xz_cue *c, int g, int s) { (void)c; (void)g; (void)s; }
int xz_cue_before(struct xz_cue *c, const struct xz_cue_event *e) { (void)c; (void)e; return 0; }
void xz_cue_after(struct xz_cue *c, const struct xz_cue_event *e, int r) { (void)c; (void)e; (void)r; }
struct xz_cue_api xz_cue_native_api(struct xz_cue_native *n) { (void)n; struct xz_cue_api a = {0}; return a; }
int xz_cue_native_decode(struct xz_cue_native *n, void *self, const void *in, struct xz_cue_event *out) {
 (void)n; (void)self; (void)in; (void)out; return 0;
}
int xz_cue_native_verify(struct xz_cue_native *n, int fd, int (*prot)(uintptr_t, size_t)) { (void)n; (void)fd; (void)prot; return 0; }
int xz_fns_guard_install(void) { return 0; }
void xz_crash_record_start(void) {}
int xz_kernel_guard_start(void) { return 0; }
void xz_kernel_guard_stop(void) {}
int xz_jog_display_runtime_start(void) { return 0; }
void xz_jog_display_runtime_stop(void) {}
int xz_extra_decks_start(void) { return 0; }
void xz_extra_decks_stop(void) {}
int xz_sync_link_runtime_start(void) { return 0; }
void xz_sync_link_runtime_stop(void) {}
int xz_djlink_runtime_start(void) { return 0; }
void xz_djlink_runtime_stop(void) {}
int xz_link_runtime_start(void) { return 0; }
void xz_link_runtime_stop(void) {}
void xz_games_decide(void) {}
int xz_games_enabled(void) { return 0; }
int xz_doom_bridge_start(void) { return 0; }
int xz_doom_physical_key(void *s, const void *i) { (void)s; (void)i; return 0; }
int xz_doom_input_pending(void) { return 0; }
void xz_kart_runtime_display_probe(int (*p)(void)) { (void)p; }
int xz_kart_runtime_start(void) { return 0; }
void xz_kart_runtime_stop(void) {}
int xz_kart_runtime_physical(void *s, const void *i) { (void)s; (void)i; return 0; }
int xz_kart_runtime_input_pending(void) { return 0; }
int xz_kart_runtime_observe_key(unsigned ch, const void *i) { (void)ch; (void)i; return 0; }
int xz_ui_runtime_arcade_key(void *s, const void *i) { (void)s; (void)i; return 0; }
int xz_ui_runtime_arcade_input_pending(void) { return 0; }
int xz_ui_runtime_start(int a, int k, int c) { (void)a; (void)k; (void)c; return 0; }
void xz_ui_runtime_stop(void) {}
int xz_audio_trace_start(void) { return 0; }
void xz_audio_trace_stop(void) {}
int xz_ram_start(void) { return 0; }
void xz_ram_stop(void) {}
int xz_audio_start(void) { return 0; }
void xz_audio_stop(void) {}
void xz_key_runtime_observe(int o) { (void)o; }
int xz_key_runtime_start(void) { return 0; }
void xz_key_runtime_stop(void) {}
int xz_live_stems_start(void) { return 0; }
void xz_live_stems_stop(void) {}
enum xz_net_result xz_net_runtime_start(const struct xz_net_linux_config *c) { (void)c; return XZ_NET_OK; }
enum xz_net_result xz_net_runtime_stop(uint32_t t) { (void)t; return XZ_NET_OK; }
int xz_sdk_host_foreground(void) { return 0; }
int xz_mods_takeover_v1(void) { return 0; }
int xz_classic_load_start(void) { return 0; }
int xz_md5_file(const char *path, char hex[33]) { (void)path; if (hex) hex[0] = 0; return 0; }
int xz_ui_runtime_pad(const struct xz_cue_event *event, unsigned *trace_flags) { (void)event; (void)trace_flags; return 0; }

static void send_tempo_fader(unsigned char *self, float fader) {
 unsigned char pkt[24];
 memset(pkt, 0, sizeof pkt);
 uint16_t code = XZ_DS_KEY_TEMPO;
 memcpy(pkt + 8, &code, 2);
 pkt[10] = 1; /* left side (Deck 1 / Deck 3) */
 pkt[11] = XZ_DS_OP_FADER;
 int32_t delta = 0;
 memcpy(pkt + 12, &delta, 4);
 memcpy(pkt + 16, &fader, 4);
 fake_ms += 10;
 assert(xz_runtime_deck_global_input(self, pkt) == 1);
}

int main(void) {
 unsigned char self[64];
 memset(self, 0, sizeof self);
 self[0x26] = 1; /* channel 1 (left side) */

 xz_deck_select_init(&deck_select);
 installed = 1;
 observer = 0;

 memset(&mock_feedback, 0, sizeof mock_feedback);
 mock_feedback.route_up = 1;
 mock_feedback.deck[0].loaded = 1;
 mock_feedback.deck[0].known = XZ_EXTRA_KNOWN(XZ_EXTRA_F_TEMPO) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_TEMPO_RANGE) | XZ_EXTRA_KNOWN(XZ_EXTRA_F_SYNC);
 mock_feedback.deck[0].tempo_range = 10;
 mock_feedback.deck[0].tempo_x100 = 0;
 mock_feedback.deck[0].tempo_revision = 1;

 /* Switch left side to Deck 3 and engage fader at 0.0f. */
 assert(xz_runtime_deck_select_target(0, 1) == 1);
 send_tempo_fader(self, 0.0f);
 assert(tempo_live_deliveries == 1 && last_tempo_ev.tempo_position == 0);

 /* Part A (SYNC-off freeze): Deck 3 follows SYNC at +4.00% (pos +4000). Press SHIFT so
  * deck_select observes extra_following = 1, then turn SYNC off in the player WITHOUT pressing SHIFT.
  * Moving the fader through +0.40f -> +0.55f MUST unfreeze and take over Deck 3's tempo! */
 mock_feedback.deck[0].sync.requested = 1;
 mock_feedback.deck[0].sync.master_deck = 1;
 mock_feedback.deck[0].tempo_x100 = 400;
 mock_feedback.deck[0].tempo_revision = 2;
 assert(xz_runtime_deck_global_key(XZ_DS_KEY_SHIFT, 1, 0) == 0);
 assert(xz_runtime_deck_global_key(XZ_DS_KEY_SHIFT, 1, 2) == 0);
 assert(deck_select.side[0].extra_following == 1);

 /* Player turns SYNC off while holding +4.00%. */
 mock_feedback.deck[0].sync.requested = 0;
 mock_feedback.deck[0].tempo_revision = 3;
 tempo_live_deliveries = 0;
 send_tempo_fader(self, 0.20f); /* below +0.40f target: soft takeover holds */
 assert(tempo_live_deliveries == 0);
 send_tempo_fader(self, 0.50f); /* crosses +0.40f target: soft takeover picks up and delivers live tempo! */
 assert(tempo_live_deliveries == 1 && !last_tempo_ev.held && last_tempo_ev.tempo_position == 5000);

 /* Part B (zero-pickup BPM slam): While fader sits at +0.50f (+5.00%), Instant Doubles / range change
  * jumps Deck 3's tempo to -6.00% (pos -6000, revision 4). A tiny nudge to +0.45f (+4.50%) MUST NOT
  * slam Deck 3's BPM before crossing -0.60f! */
 mock_feedback.deck[0].tempo_x100 = -600;
 mock_feedback.deck[0].tempo_revision = 4;
 tempo_live_deliveries = 0;
 send_tempo_fader(self, 0.45f);
 assert(tempo_live_deliveries == 0 && last_tempo_ev.held == 1);
 send_tempo_fader(self, -0.65f); /* crosses -0.60f: soft takeover engages cleanly */
 assert(tempo_live_deliveries == 1 && !last_tempo_ev.held && last_tempo_ev.tempo_position == -6500);

 installed = 0; /* prevent hardware vtable destructor touch on exit */
 puts("PASS Bug 5: Deck 3/4 tempo fader receives live feedback on 0x410a (no SYNC-off freeze, no BPM slam)");
 return 0;
}
