/* SPDX-License-Identifier: MIT */
#ifndef XZ_SETTINGS_H
#define XZ_SETTINGS_H
#include <stddef.h>
#include "ui/beat_jump.h"
#include "ui/band_colors.h"
#include "ui/stem_colors.h"
#include "ui/stem_pads.h"
enum xz_browse_column { XZ_BROWSE_TITLE, XZ_BROWSE_ARTIST, XZ_BROWSE_KEY, XZ_BROWSE_BPM, XZ_BROWSE_COLUMN_COUNT };
enum xz_key_format_preference { XZ_KEY_FORMAT_NATIVE, XZ_KEY_FORMAT_CLASSIC, XZ_KEY_FORMAT_CAMELOT };

/* The interface decides who draws the player screen: MODERN is the FLAGSHIP
   shell (its own look, modern_theme), CLASSIC is the stock layout restyled by
   classic_theme. It is the one switch for screen ownership. */
enum xz_interface { XZ_INTERFACE_CLASSIC = 0, XZ_INTERFACE_MODERN = 1 };
#define XZ_CLASSIC_THEME_COUNT 24 /* ORIGINAL..ANALOG; theme 24 FLAGSHIP is the modern interface's look */
#define XZ_MODERN_THEME_COUNT 1   /* STANDARD */

enum xz_takeover_assign {
    XZ_TAKEOVER_LINK = 0,
    XZ_TAKEOVER_REKORDBOX = 1, /* retired: the REKORDBOX key's VJ.TOOLS SCREEN choice replaced it; loads as LINK */
    XZ_TAKEOVER_ONSCREEN = 2,
    XZ_TAKEOVER_COUNT = 3
};
/* What the physical REKORDBOX key does: rekordbox_press for a plain press, rekordbox_shift with either
   deck's SHIFT held. Stored numbers: append, never renumber. STOCK is the key's own action (export mode
   playback over the network). */
enum xz_rekordbox_action {
    XZ_REKORDBOX_MODS = 0,      /* opens and closes MODS (the shell's own MODS screen in MODERN) */
    XZ_REKORDBOX_STOCK = 1,
    XZ_REKORDBOX_INTERFACE = 2, /* switches MODERN <-> CLASSIC */
    XZ_REKORDBOX_VJ_SCREEN = 3, /* switches the VJ.Tools screen */
    XZ_REKORDBOX_STEMS = 4,     /* shows or hides the stem rows */
    XZ_REKORDBOX_NOTHING = 5,
    XZ_REKORDBOX_DECK_VIEW = 6, /* steps DECK VIEW 2 -> 4 (1 2 3 4) -> 4 (3 1 2 4) -> 2 */
    XZ_REKORDBOX_MODS_OFF = 7,  /* toggles MODS OFF for this session without saving to USB */
    XZ_REKORDBOX_ACTIONS = 8
};
/* DECK VIEW: what the play screen shows. Display only: sound, mixer channels and which deck each side
   controls do not change. Values are ui/layout_cycle.h enum xz_deck_layout. */
enum xz_deck_view { XZ_DECK_VIEW_TWO = 0, XZ_DECK_VIEW_FOUR = 1, XZ_DECK_VIEW_MIXER = 2, XZ_DECK_VIEW_COUNT = 3 };
/* Ableton Link: OFF, or SEND (the session follows the unit's tempo master). A mode that lets the decks follow the
   session would be the next value. */
enum xz_ableton_link { XZ_ABLETON_LINK_OFF, XZ_ABLETON_LINK_SEND, XZ_ABLETON_LINK_MODES };
struct xz_settings {
    /* theme is derived, never chosen: xz_settings_look(ui_interface, classic_theme).
       It keeps its wire slot so older records migrate (24 = MODERN). */
    int stems, gate, smart, theme, stem_page, shift_pages, pad_feedback, shift_keysync;
    int fb_takeover, takeover_assign, spare_eq, stem_bank;
    struct xz_jump_settings jump;
    int stems_overlay; /* enum xz_stem_layout, persisted 0 hidden / 1 original below */
    int wave_mode; /* 0 stock, 1 3-band, 2 stems */
    int browse_columns[3], browse_key_prefix, browse_traffic, key_format;
    int stem_colors[3]; /* palette choices in drums, harmonics, vocals order */
    int key_feedback; /* 0 stock countdown, 1 effective-key display */
    int metrics_enabled; /* optional on-device CPU/RAM/SoC top bar */
    int ram_debug; /* optional free-RAM box beside STEMS */
    int rekordbox_menu; /* derived on every write: rekordbox_press == MODS, for older runtimes */
    int stem_order; /* xz_stem_orders index: left-to-right stems of the rows and pads A/B/C */
    int ui_interface; /* enum xz_interface */
    int classic_theme; /* 0..XZ_CLASSIC_THEME_COUNT-1, used while CLASSIC */
    int modern_theme; /* 0..XZ_MODERN_THEME_COUNT-1, used while MODERN */
    int rekordbox_press, rekordbox_shift; /* enum xz_rekordbox_action; a record without them migrates (SETTINGS.md) */
    int modern_stems; /* MODERN's stem layout: enum xz_stem_layout or XZ_MODERN_STEMS_PADS (ui/wave_viewport.h) */
    int deck_view; /* enum xz_deck_view; a record without it keeps the current view (2 DECKS by default) */
    int deck_view_button; /* retired: the DECKS button always shows; reads as 1, written as 1 */
    int browse_preview; /* MODERN browse tile: 0 hidden/collapsed (default), 1 shown */
    int band_colors[3]; /* 3-BAND colours, enum xz_wave_band order: ui/band_colors.h choices, 0 STANDARD */
    /* MODERN's own display settings, the shell's (shell/shell.h struct xz_shell_display and its zoom), stored in
       the shell's numbering. One block: a record holds all six or none. */
    int modern_wave_color; /* enum xz_shell_wave_color, UTILITY's WAVEFORM COLOR: 0 BLUE, 1 RGB, 2 3BAND (default), 3 STEMS */
    int wave_position;     /* enum xz_shell_wave_position: 0 CENTER (default), 1 LEFT */
    int key_display;       /* enum xz_shell_key_display: 0 as the deck shows it (default), 1 classic, 2 alphanumeric */
    int wave_zoom;         /* 0..XZ_SHELL_ZOOM_MAX (6), default XZ_SHELL_ZOOM_DEFAULT (3) */
    int usb_colors;        /* enum xz_shell_usb_colors: 0 ALL (default), 1 TILE, 2 OFF */
    int hidden_parts;      /* bit per enum xz_shell_indicator set: hidden (mode lamps, quantize lamp, bypass, titles),
                              plus XZ_HIDE_FOUR_STEMS (bit 4), XZ_HIDE_ARTWORK (bit 5) and XZ_FOUR_STEMS_LANES (bit 6) */
    int network_dhcp; /* field 59, default on; only MODS-owned DHCP */
    int controller_locale; /* wire field 58; 0 English, 1..14 independent mod locales */
    int modern_browse_columns; /* optional field 57: shell column bitmask, 0 keeps automatic columns, 0..4095 */
    int pro_dj_link_decks; /* field 60, default off: DECK 3 and DECK 4 announced on Pro DJ Link (djlink_runtime.h) */
    int ableton_link; /* field 61, enum xz_ableton_link, default off (link_runtime.h) */
    int recording_tracklist; /* field 62, default XZ_RECORDING_TRACKLIST_DEFAULT: a TXT/CUE list beside each MASTER REC
                                file, written when the file closes (tracklist_runtime.h) */
    int live_stems; /* field 63, XZ_LIVE_STEMS_*, on by default, experimental: stems that a computer on the Link
                       separates while the track is loaded (live_stems.h); on, decks 1 and 2 ask for every track
                       without prepared stems */
    int readouts_opt_in; /* field 64, derived: written 1; older records without it reset legacy 0.7.x forced
                            ram_debug=1 + metrics_enabled=1 to 0. */
};
/* RECORDING TRACKLIST when no record names it: 0 off, 1 on. One constant, so the default is one edit. */
#define XZ_RECORDING_TRACKLIST_DEFAULT 0
/* LIVE STEMS (field 63). On by default (owner, 2026-11-28): 0 and 1 both read as on, because test builds before r162
   wrote 0 for "never touched"; only 2, written when the user switches LIVE STEMS off in MODS, is off. On is written
   as 1, which every earlier 0.6.1 build also reads as on. A record without the field (0.6.0) keeps the default. */
#define XZ_LIVE_STEMS_ON 1
#define XZ_LIVE_STEMS_OFF 2
static inline int xz_live_stems_setting_on(int value) { return value != XZ_LIVE_STEMS_OFF; }
/* hidden_parts bit 4: MODERN's 4 DECKS view hides its stem buttons. The STEMS button sets and clears it there
   (ui/wave_viewport.h xz_stems_press); the 2 DECKS layout, modern_stems, stays as it is. Bit 6: they stand on each
   deck's own waveform, not in the one panel below the four. While bit 4 is set, bit 6 changes nothing. */
#define XZ_HIDE_FOUR_STEMS 16
/* hidden_parts bit 5: MODERN hides album artwork in the browser, INFO and play decks (0 = shown, default). */
#define XZ_HIDE_ARTWORK 32
#define XZ_FOUR_STEMS_LANES 64
#define XZ_HIDDEN_PARTS_MAX 127
/* The theme every renderer draws: FLAGSHIP (24) while MODERN, else the classic theme. */
int xz_settings_look(int ui_interface, int classic_theme);
void xz_settings_default(struct xz_settings *);
int xz_settings_parse(const char *, struct xz_settings *);
/* Like parse; *present receives how many leading fields the record wrote.
   Older records stop early, and those absent fields are unset, not Off. */
int xz_settings_parse_present(const char *, struct xz_settings *, unsigned *present);
/* Copies only the record's present fields over the applied settings, so an
   explicit Off is kept and an unset field inherits. -1 leaves current as is. */
int xz_settings_overlay(struct xz_settings *current, const struct xz_settings *record, unsigned present);
int xz_settings_format(const struct xz_settings *, char *, size_t);
/* These run on the settings worker, never the audio or input callback. */
int xz_settings_load(const char *usb, struct xz_settings *);
int xz_settings_load_present(const char *usb, struct xz_settings *, unsigned *present);
int xz_settings_save(const char *usb, const struct xz_settings *);
int xz_settings_save_mount(const char *usb, unsigned long mount_id, const struct xz_settings *);
/* Mounted local USB partition discovery. Worker only; never reads firmware. */
int xz_settings_find_usb(unsigned slot, char out[1024]);
unsigned long xz_settings_mount_id(const char *usb);
#endif
