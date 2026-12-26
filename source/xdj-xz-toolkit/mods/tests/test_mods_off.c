/* SPDX-License-Identifier: MIT */
/* Session-only MODS OFF verification through the real ui_runtime.c hooks. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define main controls_original_main
#include "../ui/test_runtime_controls.c"
#undef main
#include "../stock_dialog_fixture.h"
#include "../stock_dialog.c"

static int last_wave_mode = -1, last_metrics_en = -1, metrics_calls;
static int encoder_rot_calls, encoder_push_calls;
static uint16_t test_frame[800 * 480];

void xz_layered_wave_configure(int requested, const uint32_t rgb[3]) {
    (void)rgb;
    last_wave_mode = requested;
}
void xz_metrics_enable(int enabled) {
    last_metrics_en = enabled;
    metrics_calls++;
}
int xz_shell_runtime_frame(uint16_t *pixels, size_t stride, const struct xz_shell_runtime_frame_input *in) {
    if (!fake_shell_running || !in->eligible || in->theme != XZ_THEME_FLAGSHIP) {
        fake_owns = 0;
        return 0;
    }
    fake_owns = 1;
    for (unsigned y = 0; y < 480; y++)
        for (unsigned x = 0; x < 800; x++)
            pixels[y * stride + x] = 0x1234;
    return 1;
}
static int fake_encoder_rotate(int delta) { (void)delta; encoder_rot_calls++; return 1; }
static int fake_encoder_push(void *a, void *b, void *c, void *d) {
    (void)a; (void)b; (void)c; (void)d;
    encoder_push_calls++;
    return 1;
}
static int present(void) {
    memset(test_frame, 0, sizeof test_frame);
    return xz_mods_render_v1(test_frame, 800, 480, 800, NULL) != 0;
}
static void send_key(uint16_t code, unsigned op) {
    unsigned char input[16] = {0};
    memcpy(input + 8, &code, 2);
    input[11] = (unsigned char)op;
    menu_back_key_hook(NULL, input);
}

int main(void) {
    unsigned char self_buf[128] = {0};
    void *self = self_buf;
    started = 1; audio_available = 1; key_available = 1; settings_readonly = 1;
    xz_ui_init(&ui); xz_ui_init(&inline_ui);
    xz_native_touch_init(&touch, &ui, &model, apply, NULL);
    stock_touch = stock;
    stock_uikey_rekordbox = fake_stock_rekordbox;
    stock_global_key = fake_global;
    stock_encoder_rotate = fake_encoder_rotate;
    stock_encoder_push = fake_encoder_push;
    rekordbox_shift_held = fake_shift_held;

    /* 1. MODERN session with panels, stems, metrics, RAM debug, wave mode 2, VJ takeover active. */
    struct xz_settings s; xz_settings_default(&s);
    assert(s.rekordbox_press == XZ_REKORDBOX_INTERFACE && s.rekordbox_shift == XZ_REKORDBOX_STOCK);
    s.ui_interface = XZ_UI_INTERFACE_MODERN;
    s.theme = xz_settings_look(s.ui_interface, s.classic_theme);
    s.stems = 1; s.wave_mode = 2; s.metrics_enabled = 1; s.ram_debug = 1;
    s.gate = 1; s.smart = 1; s.fb_takeover = 1; s.deck_view = XZ_DECK_VIEW_FOUR;
    s.rekordbox_press = XZ_REKORDBOX_MODS_OFF;
    s.rekordbox_shift = XZ_REKORDBOX_INTERFACE;
    pthread_mutex_lock(&ui_mutex);
    profile_apply_locked(&s, "test-mods-off");
    model.enabled |= XZ_UI_GATE | XZ_UI_SMART;
    audio_status[0].state = XZ_AUDIO_EXPERIMENTAL_READY;
    model.deck[0].stem_count = 3;
    settings_pending = 0;
    uint32_t rev_before = settings_save_revision;
    panel_show_locked();
    play_key_open_locked(0);
    __atomic_store_n(&play_key_visible, 1, __ATOMIC_RELEASE);
    network_enabled = network_connected = 1;
    pthread_mutex_unlock(&ui_mutex);
    assert(!xz_mods_is_off() && touch.visible && play_key.open);
    assert(last_metrics_en == 1 && xz_mods_ram_debug_v1.enabled == 1 && last_wave_mode == 2);
    assert((model.enabled & (XZ_UI_STEM | XZ_UI_GATE | XZ_UI_SMART)) == (XZ_UI_STEM | XZ_UI_GATE | XZ_UI_SMART));

    /* First plain press: MODS OFF activates, UI/inputs yield, saved state stays intact, nothing queued. */
    assert(rekordbox_contact(0, 0) == 1);
    assert(xz_mods_is_off() == 1);
    assert(!touch.visible && !__atomic_load_n(&visible, __ATOMIC_ACQUIRE));
    assert(!play_key.open && !__atomic_load_n(&play_key_visible, __ATOMIC_ACQUIRE));
    assert(!fake_shell_running && __atomic_load_n(&stock_counter_classic, __ATOMIC_ACQUIRE) == 1);
    assert(last_wave_mode == 0 && last_metrics_en == 0 && xz_mods_ram_debug_v1.enabled == 0);
    assert(!__atomic_load_n(&fb_takeover_active, __ATOMIC_ACQUIRE));
    assert(__atomic_load_n(&inline_requested, __ATOMIC_ACQUIRE) == XZ_STEM_LAYOUT_HIDDEN);
    assert(!xz_mods_visible_v1() && !xz_mods_full_frame_v1() && !xz_mods_pipeline_eligible_v1() && !xz_mods_takeover_v1());
    assert(!present());
    assert(settings_pending == 0 && settings_save_revision == rev_before);
    assert(model.ui_interface == XZ_UI_INTERFACE_MODERN && model.wave_mode == 2 && model.fb_takeover == 1);
    assert(model.metrics_enabled == 1 && model.ram_debug == 1 && requested_stems == 1);
    assert((model.enabled & (XZ_UI_STEM | XZ_UI_GATE | XZ_UI_SMART)) == (XZ_UI_STEM | XZ_UI_GATE | XZ_UI_SMART));

    /* While MODS OFF: non-MODS_OFF REKORDBOX combo, encoder, touch, MENU/BACK, and pads pass to stock. */
    int stock_rb_before = fake_stock_calls;
    assert(rekordbox_contact(1, 1) == 0);
    assert(fake_stock_calls == stock_rb_before + 1 && xz_mods_is_off() == 1 && model.ui_interface == XZ_UI_INTERFACE_MODERN);
    int rot_before = encoder_rot_calls, push_before = encoder_push_calls, touch_before = stock_calls, glob_before = fake_global_calls;
    assert(encoder_rotate_hook(1) == 1 && encoder_rot_calls == rot_before + 1);
    uint32_t push_entry[4] = {1, 0, 0, 0};
    assert(encoder_push_hook(push_entry, NULL, NULL, NULL) == 1 && encoder_push_calls == push_before + 1);
    contact(self, 200, 200, 1); contact(self, 200, 200, 0);
    assert(stock_calls == touch_before + 2);
    send_key(0x20b, 0); send_key(0x20b, 2);
    assert(fake_global_calls == glob_before + 2 && !touch.visible);
    send_key(0x4207, 0); send_key(0x4207, 2);
    assert(fake_global_calls == glob_before + 4 && !touch.visible);
    struct xz_cue_event pad_ev = {.deck = 0, .pad = 0, .pad_page = 0, .mode_button = -1, .hotcue_mode = 1};
    unsigned trace_flags = 99, rgb = 0; int lit = 0;
    model.stem_page = 1; model.pad_feedback = 1; xz_ui_runtime_pad_native_page(0, 1); pad_ev.pad_page = 1;
    assert(xz_ui_runtime_pad(&pad_ev, &trace_flags) == 0);
    assert(xz_ui_runtime_pad_color(0, 0, &rgb, &lit) == 0);

    /* Recovery even when a stock caution window is active: second press turns MODS back ON cleanly. */
    status = 0x1adb118; caution_text(status_text, "E-8304: USB ACCESS ERROR");
    assert(rekordbox_contact(0, 0) == -1); /* swallowed in rekordbox_over_window without calling stock */
    status = 0; status_text[0] = 0;
    assert(xz_mods_is_off() == 0);
    assert(model.ui_interface == XZ_UI_INTERFACE_MODERN && fake_shell_running);
    assert(last_wave_mode == 2 && last_metrics_en == 1 && xz_mods_ram_debug_v1.enabled == 1);
    assert(__atomic_load_n(&fb_takeover_active, __ATOMIC_ACQUIRE) == 1);
    assert(xz_ui_runtime_pad_color(0, 0, &rgb, &lit) != 0);
    assert(settings_pending == 0 && settings_save_revision == rev_before);

    /* 2. CLASSIC mode + SHIFT+REKORDBOX = MODS OFF + lazy Classic skin theme routing. */
    assert(fixture_skin_theme == 0); /* MODERN with shell available keeps Classic skin pack unloaded (theme 0) */
    s.ui_interface = XZ_UI_INTERFACE_CLASSIC;
    s.classic_theme = 7;
    s.theme = xz_settings_look(s.ui_interface, s.classic_theme);
    s.rekordbox_press = XZ_REKORDBOX_INTERFACE;
    s.rekordbox_shift = XZ_REKORDBOX_MODS_OFF;
    s.fb_takeover = 0;
    pthread_mutex_lock(&ui_mutex);
    profile_apply_locked(&s, "test-classic-off");
    settings_pending = 0;
    rev_before = settings_save_revision;
    pthread_mutex_unlock(&ui_mutex);
    assert(fixture_skin_theme == 7); /* Switching MODERN -> Classic themed requests the Classic skin pack */
    assert(!xz_mods_is_off() && last_metrics_en == 1);
    assert(rekordbox_contact(1, 1) == 1 && xz_mods_is_off() == 1);
    assert(fixture_skin_theme == 0);
    assert(last_metrics_en == 0 && !xz_mods_ram_debug_v1.enabled && !present());
    /* Plain REKORDBOX (assigned to INTERFACE) now passes to stock while MODS OFF. */
    stock_rb_before = fake_stock_calls;
    assert(rekordbox_contact(0, 0) == 0 && fake_stock_calls == stock_rb_before + 1 && model.ui_interface == XZ_UI_INTERFACE_CLASSIC);
    /* SHIFT+REKORDBOX restores MODS cleanly. */
    assert(rekordbox_contact(1, 1) == 1 && xz_mods_is_off() == 0);
    assert(fixture_skin_theme == 7);
    assert(last_metrics_en == 1 && xz_mods_ram_debug_v1.enabled == 1 && present());
    assert(settings_pending == 0 && settings_save_revision == rev_before);
    /* Switching Classic themed -> MODERN via appearance_changed releases Classic skin pack (theme 0). */
    pthread_mutex_lock(&ui_mutex);
    model.ui_interface = XZ_UI_INTERFACE_MODERN;
    appearance_changed();
    pthread_mutex_unlock(&ui_mutex);
    assert(fixture_skin_theme == 0 && fake_shell_running);

    puts("PASS MODS OFF: session-only yield/restore in MODERN & CLASSIC, stock passthrough over dialogs, settings/guards preserved");
    return 0;
}
