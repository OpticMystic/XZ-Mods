/* SPDX-License-Identifier: MIT */
/* Host acceptance tests for smooth UI ownership transitions and zero-syscall MODERN steady state:
 * 1. Closing MODS in MODERN keeps xz_mods_visible_v1() == 1 and xz_mods_full_frame_v1() == 1
 *    across the transition until the shell reclaims, preventing any stock CLASSIC flash frame.
 * 2. MODS menu open in MODERN returns xz_mods_full_frame_v1() == 1 (skipping 1.5 MB base copy).
 * 3. MODERN PLAY steady state performs ZERO stock_dialog reads in visible/full_frame/render/counter_mask.
 * 4. Switching to CLASSIC clears shell_returning and preserves CLASSIC stock-dialog yielding. */
#define main controls_original_main
#include "../ui/test_runtime_controls.c"
#undef main
void xz_layered_wave_configure(int mode, const uint32_t rgb[3]) { (void)mode; (void)rgb; }
#include "../stock_dialog_fixture.h"
#include "../stock_dialog.c"

static int fixture_shell_live, fixture_shell_frames, fixture_shell_calls;
int xz_shell_runtime_show_utility(void) { return fake_shell_running ? 1 : 0; }
int xz_shell_runtime_frame(uint16_t *pixels, size_t stride, const struct xz_shell_runtime_frame_input *in) {
 fixture_shell_calls++;
 if (!fixture_shell_live || !in->eligible) { fake_owns = 0; return 0; }
 fake_owns = 1;
 fixture_shell_frames++;
 for (unsigned y = 0; y < 480; y++)
  for (unsigned x = 0; x < 800; x++)
   pixels[y * stride + x] = 0x2468;
 return 1;
}

static uint32_t stock_reads;
/* Count every stock_dialog poll by observing xz_stock_dialog_active through stock_dialog_fixture.h. */
static uint16_t frame_buf[800 * 480];

static void *hold_ui_mutex_thread(void *arg) {
 int *phase = (int *)arg;
 pthread_mutex_lock(&ui_mutex);
 __atomic_store_n(phase, 1, __ATOMIC_RELEASE);
 while (__atomic_load_n(phase, __ATOMIC_ACQUIRE) == 1) sched_yield();
 pthread_mutex_unlock(&ui_mutex);
 return NULL;
}

int main(void) {
 started = 1; settings_readonly = 1;
 xz_ui_init(&ui); xz_ui_init(&inline_ui);
 xz_native_touch_init(&touch, &ui, &model, apply, NULL);
 stock_touch = stock;

 /* 1. Put runtime in MODERN with shell owning. */
 model.ui_interface = XZ_UI_INTERFACE_MODERN;
 model.theme = XZ_THEME_FLAGSHIP;
 interface_publish_locked();
 fake_shell_running = fake_owns = fixture_shell_live = 1;
 assert(xz_mods_visible_v1() == 1);
 assert(xz_mods_full_frame_v1() == 1);
 assert(xz_mods_stock_counter_mask_v1() == 0);

 /* 2. Open MODS panel in MODERN: shell yields ownership, MODS stays full-frame (no 1.5 MB copy). */
 panel_show_locked();
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1);
 assert(fake_owns == 0);
 assert(xz_mods_visible_v1() == 1);
 assert(xz_mods_full_frame_v1() == 1);

 /* 3. Close MODS panel via XZ_UI_CLOSE: BEFORE the next render runs, fake_owns is still 0,
  *    yet visible AND full_frame MUST stay 1 (shell_returning) so stock never flips a CLASSIC frame! */
 struct xz_ui_action close_act = { .kind = XZ_UI_CLOSE };
 apply(NULL, &close_act, 1);
 assert(touch.visible == 0 && visible == 0 && fake_owns == 0);
 assert(xz_mods_visible_v1() == 1);
 assert(xz_mods_full_frame_v1() == 1);

 /* 4. Next render immediately reclaims shell ownership and draws MODERN, then clears shell_returning. */
 int before_frames = fixture_shell_frames;
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1);
 assert(fixture_shell_frames == before_frames + 1);
 assert(fake_owns == 1 && shell_returning == 0);
 assert(frame_buf[240 * 800 + 400] == 0x2468);
 assert(xz_mods_visible_v1() == 1 && xz_mods_full_frame_v1() == 1);

 /* 5. Close via panel_hide_locked(1) also preserves continuous ownership without a 0-visibility gap. */
 panel_show_locked();
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1);
 assert(fake_owns == 0);
 panel_hide_locked(1);
 assert(visible == 0 && fake_owns == 0);
 assert(xz_mods_visible_v1() == 1 && xz_mods_full_frame_v1() == 1);
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1);
 assert(fake_owns == 1 && shell_returning == 0);

 /* 6. MODERN PLAY steady-state syscall test: temporarily mark stock_dialog_fixture failed=1;
  *    visible/full_frame/counter_mask/render MUST NOT fail or invoke stock_dialog_up(). */
 failed = 1;
 stock_reads = 0;
 assert(xz_mods_visible_v1() == 1);
 assert(xz_mods_full_frame_v1() == 1);
 assert(xz_mods_stock_counter_mask_v1() == 0);
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1);
 failed = 0;

 /* 7. Switching to CLASSIC clears shell_returning and restores CLASSIC dialog yield & counter mask. */
 panel_show_locked();
 panel_hide_locked(1);
 assert(shell_returning == 1);
 model.ui_interface = XZ_UI_INTERFACE_CLASSIC;
 model.theme = 0;
 fake_shell_running = fake_owns = fixture_shell_live = 0;
 interface_publish_locked();
 assert(shell_returning == 0);
 browse = 0x1adb0d8;
 assert(xz_mods_visible_v1() == 0);
 assert(xz_mods_full_frame_v1() == 0);
 browse = 0;
 ids[0] = 103;
 assert(xz_mods_stock_counter_mask_v1() == 1u);

 /* 8. Direct CLASSIC -> MODERN switch (with active counter alert from CLASSIC):
  *    arms shell_returning immediately (no 0-visibility gap), and first MODERN render clears
  *    stale previous_mask once so subsequent frames stay completely zero-poll! */
 struct xz_ui_action to_modern = { .kind = XZ_UI_SET_INTERFACE, .index = XZ_INTERFACE_MODERN };
 fixture_shell_live = 1; fake_owns = 0;
 apply(NULL, &to_modern, 1);
 assert(fake_shell_running == 1 && fake_owns == 0 && shell_returning == 1);
 assert(xz_mods_visible_v1() == 1 && xz_mods_full_frame_v1() == 1);
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1);
 assert(fake_owns == 1 && shell_returning == 0);
 /* Even though ids[0] was 103 on entry, MODERN steady state must now be 100% zero-poll. */
 failed = 1;
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1);
 assert(xz_mods_stock_counter_mask_v1() == 0);
 failed = 0; ids[0] = 0;

 /* 9. XZ_UI_OPEN_UTILITY and game exits (rhythm_lab_to_dj / wave_rider_to_dj / arcade_to_dj)
  *    keep visible_v1 == 1 and full_frame_v1 == 1 across the handback to MODERN. */
 panel_show_locked();
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1 && fake_owns == 0);
 struct xz_ui_action open_util = { .kind = XZ_UI_OPEN_UTILITY };
 apply(NULL, &open_util, 1);
 assert(visible == 0 && fake_owns == 0 && shell_returning == 1);
 assert(xz_mods_visible_v1() == 1 && xz_mods_full_frame_v1() == 1);
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1 && fake_owns == 1);

 panel_show_locked(); fake_owns = 0; lab_previous_takeover = model.fb_takeover;
 rhythm_lab_to_dj();
 assert(visible == 0 && shell_returning == 1 && xz_mods_visible_v1() == 1 && xz_mods_full_frame_v1() == 1);
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1 && fake_owns == 1);

 panel_show_locked(); fake_owns = 0; wave_rider_previous_takeover = model.fb_takeover;
 wave_rider_to_dj();
 assert(visible == 0 && shell_returning == 1 && xz_mods_visible_v1() == 1 && xz_mods_full_frame_v1() == 1);
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1 && fake_owns == 1);

 panel_show_locked(); fake_owns = 0; arcade_present = 1; arcade_previous_takeover = model.fb_takeover;
 arcade_to_dj();
 assert(visible == 0 && shell_returning == 1 && xz_mods_visible_v1() == 1 && xz_mods_full_frame_v1() == 1);
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1 && fake_owns == 1);

 /* 10. Busy ui_mutex or declining shell while shell_returning == 1 must return 0 (hold last frame)
  *     and NEVER paint a CLASSIC badge onto stale mods_present_frame pixels! */
 panel_show_locked();
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1 && fake_owns == 0);
 panel_hide_locked(1);
 assert(shell_returning == 1);
 memset(frame_buf, 0x5a, sizeof(frame_buf));
 int phase = 0;
 pthread_t holder;
 assert(pthread_create(&holder, NULL, hold_ui_mutex_thread, &phase) == 0);
 while (__atomic_load_n(&phase, __ATOMIC_ACQUIRE) == 0) sched_yield();
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 0);
 __atomic_store_n(&phase, 2, __ATOMIC_RELEASE);
 pthread_join(holder, NULL);
 for (size_t i = 0; i < 800 * 480; i++) assert(frame_buf[i] == 0x5a5a);
 assert(shell_returning == 1);

 /* Declining shell while shell_returning == 1 also returns 0 without painting CLASSIC badge. */
 fixture_shell_live = 0;
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 0);
 for (size_t i = 0; i < 800 * 480; i++) assert(frame_buf[i] == 0x5a5a);
 assert(shell_returning == 0);
 fixture_shell_live = 1;

 /* 11. MODERN -> CLASSIC toggle (Bug #3 regression):
  *     Once switched to CLASSIC, if shell still holds owns_flag, the first render relinquishes ownership once
  *     (exactly 1 shell call, 0 frames drawn), and steady-state CLASSIC flips make ZERO xz_shell_runtime_frame() calls! */
 assert(xz_mods_render_v1(frame_buf, 800, 480, 800, NULL) == 1 && fake_owns == 1);
 struct xz_ui_action to_classic = { .kind = XZ_UI_SET_INTERFACE, .index = XZ_INTERFACE_CLASSIC };
 apply(NULL, &to_classic, 1);
 assert(model.ui_interface == XZ_UI_INTERFACE_CLASSIC);
 assert(shell_returning == 0);
 /* Simulate real shell_runtime where the shell stays running and owns_flag stays 1 until the relinquish call. */
 fake_shell_running = 1; fake_owns = 1;
 int frames_before = fixture_shell_frames, calls_before = fixture_shell_calls;
 (void)xz_mods_render_v1(frame_buf, 800, 480, 800, NULL);
 assert(fake_owns == 0 && fixture_shell_frames == frames_before && fixture_shell_calls == calls_before + 1);
 assert(xz_mods_visible_v1() == 0 && xz_mods_full_frame_v1() == 0);
 /* Steady-state CLASSIC: 10 consecutive renders must NOT invoke xz_shell_runtime_frame() at all. */
 calls_before = fixture_shell_calls;
 for (int i = 0; i < 10; i++) {
  (void)xz_mods_render_v1(frame_buf, 800, 480, 800, NULL);
  assert(fixture_shell_calls == calls_before && fixture_shell_frames == frames_before);
  assert(xz_mods_visible_v1() == 0 && xz_mods_full_frame_v1() == 0);
 }
 fake_shell_running = 0;

 puts("PASS smooth UI transitions: zero-flash MODS/games/CLASSIC->MODERN transitions, busy-lock & decline safety, zero-poll MODERN & zero-shell CLASSIC steady state");
 return 0;
}
