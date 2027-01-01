#ifndef XZ_MODS_BRIDGE_H
#define XZ_MODS_BRIDGE_H
#include <stdint.h>
#define XZ_MODS_BRIDGE_V1 1u

struct xz_vj_connection_v1 {
    uint32_t version;
    uint32_t size;
    uint32_t listening;
    uint32_t connected;
    uint32_t discovery;
    uint32_t active;
    uint32_t stats_valid;
    uint32_t frame_hz_milli;
    char ipv4[16];
};

typedef int (*xz_mods_visible_fn_v1)(void);
typedef int (*xz_mods_native_touch_fn_v1)(void);
typedef int (*xz_mods_render_fn_v1)(uint16_t *, uint32_t, uint32_t, uint32_t,
                                   const struct xz_vj_connection_v1 *);
typedef int (*xz_mods_takeover_fn_v1)(void);
typedef uint32_t (*xz_mods_native_color_fn_v1)(uint32_t rgba);
typedef uint32_t (*xz_mods_native_surface_color_fn_v1)(uint32_t surface,uint32_t rgba);
typedef int (*xz_mods_native_style_fn_v1)(void);
/* Optional, lock-free: 1 when the next render that draws writes every pixel (the FLAGSHIP shell owns
   the screen), so the presenter does not copy its base frame underneath first. */
typedef int (*xz_mods_full_frame_fn_v1)(void);

/* Inclusive pixel bounds on the 800x480 surface. */
struct xz_mods_rect { int32_t x1, y1, x2, y2; };
#define XZ_MODS_OVERLAY_RECTS 16
/* Optional, same thread as the render, after it drew: the rectangles it wrote on this frame and on the one before
   (a control that went away is restored inside its old rectangle). Returns their count, 0 when nothing was written,
   -1 when the frame's extent is not known (a panel, a game, the shell): treat the whole surface as written. */
typedef int (*xz_mods_overlay_rects_fn_v1)(struct xz_mods_rect *out, int capacity);
/* Optional, lock-free: 1 while the mods draw into the stock waveform window (stem rows, DECK 3/4 lanes); *out is
   that window. */
typedef int (*xz_mods_overlay_wave_fn_v1)(struct xz_mods_rect *out);
/* Optional, same thread as the render, after xz_mods_overlay_rects_v1: those of its rectangles that are the mods'
   alone. The last frame painted every pixel of each from the mods' own model and every later frame does so again
   (the four-deck band and side column, a DECK 3/4 half over its stock deck panel), so nothing stock draws inside
   one is meant to reach the panel. Returns their count, 0 when there is none. A runtime without it owns none. */
typedef int (*xz_mods_overlay_owned_fn_v1)(struct xz_mods_rect *out, int capacity);

/* Optional counters, read by the receiver for its statistics line only (/tmp/xz_directfb_stats): what the mods' work
   costs the stock interface thread in CLASSIC. uint32_t arrays, word 0 a version of 1.
   xz_mods_classic_cost_v1 (ui_runtime.c), word 1 the word count: [2] model refreshes run by the worker, [3] their
   summed microseconds, [4] refreshes a closed frame still ran on its own thread, [5] their summed microseconds,
   [6] frames drawn from the worker's model. Running totals; the line shows each second's difference as
   classic_refresh=[2]/[3]/[4]/[5]/[6]. With a word count of 9 or more: [7] refreshes that found the key master
   gained or lost, [8] whole-screen redraws the mods asked of stock, shown as classic_master=[7]/[8]. Both are 0
   while a track plays and nothing is pressed; a count there is the mods making stock redraw everything.
   With a word count of 11 or more: [9] refreshes that could not confirm the key master and showed the last
   confirmed one, [10] redraws for the browse list's colours not asked because the play screen showed, as
   classic_hold=[9]/[10]. Before 2026-12-26 each of these redrew stock's whole screen, its MASTER badge included.
   The receiver's own classic_whole is stock's flips of its whole surface in the window, whoever asked, and
   classic_flip=us/max_us the time stock's own flips took (its wait for the blank and for the framebuffer's lock
   included, the mods' paints not) and the longest one.
   xz_native_wave_cost_v1 (ui/native_wave_runtime.c): [1] waveform unlocks the mods worked in, [2] their summed
   microseconds, [3] the longest, which the receiver clears each second, [4] the summed microseconds of the
   waveform locks. The line shows classic_wave=[1]/[2]/[3]/[4].
   The receiver's own classic_paint_us and classic_paint_max_us are the paints of the controls and the flips of
   their rectangles (stock's flip of its own region is not counted).
   Since 2026-12-26, also the receiver's own: classic_hidden=dropped/cut, stock flips that lay inside a rectangle
   the mods own (xz_mods_overlay_owned_v1) and were dropped, and those cut down to the part outside one. In the
   play frame of tests/test_classic_flip.c (two counter flips a frame under the four-deck band) dropped is about
   100 a second and classic_paints 27; before, each was a classic_touched paint, 120 a second. Not measured on a
   unit. 0/0 in 2 DECKS with both sides on decks 1 and 2.
   breaths_spared beside stock_breaths: the 1 ms event-loop rests not taken because stock was publishing CLASSIC
   frames. While a deck plays in CLASSIC, stock_breaths is 0 and breaths_spared about 45; in MODERN it is 0.
   display_rest=resting/looks: 1 while the display threads rest because stock publishes CLASSIC, and how often the
   presenter looked whether an overlay is up (about 30 a second). vsync_hz and timer_ticks are 0 then, and
   classic_flip's longest time no longer holds a wait for the vsync waiter. 0/0 in MODERN and with MODS open.
   classic_native=worker/own (xz_classic_native_cost_v1): gathers of decks 1 and 2 for the four-deck band by the
   CLASSIC worker (about 10 a second) and by a paint on stock's thread (0 while the worker runs).
   sync_poll=polls/reads/rested (xz_mods_sync_poll_v1): full reads of the stock clock on stock's thread, their
   guarded reads, and polls reduced to the load fence because nobody follows that clock. With a DECK 3/4 on SYNC or
   LINK on about 28/1500/0, otherwise about 12/600/18; until 2026-12-26 about 30 polls of 126 reads, always.

   How stock's frames fit the panel (the receiver's own, xz_classic_pace.h). Stock flips its whole surface once a frame
   and waits for a blank with it, so classic_whole is every flip, classic_paints one a frame, classic_hidden 0/0.
   classic_pace=2/3/4/5+: this second's frames by the blanks they took, flip to flip. 30/0/0/0 is stock's own full
   rate, 30.8 a second; a frame under 3 is one at 20.5, under 4 at 15.4, under 5+ at 12.3 or less.
   classic_work=us/max_us/cpu_us: the time between flips (stock's drawing with the mods' lanes in it, stock's sleep up
   to 16 ms) and the processor time in it. Per frame, divide by classic_whole. A frame must stay under about 28000.
   us far above cpu_us with frames over 16 ms: other threads had the core or stock waited; us near cpu_us: drawing.
   classic_scroll=frames/us (xz_layered_wave_proof_v1 [7], [8]): the waveform surface from lock to unlock, stock's
   loop and the mods' columns. classic_wave has the mods' share after it (lanes of decks 3 and 4, stem rows).
   classic_band=copied/own/drawn (xz_classic_band_cost_v1): four-deck paints that copied the worker's picture, paints
   that drew the band on stock's thread, pictures the worker drew. With the worker well: 30/0/30.
   stock_columns (xz_layered_stock_columns_v1): waveform columns stock drew itself, 0 with 3-BAND or STEMS on both decks,
   about 33000 with stock's own waveform.
   classic_under=blits/kpixels/replayed (xz_classic_compose.h): stock's copies cut short under rectangles the mods own,
   the thousand pixels not copied, and parts copied after all because the band left the screen. 0/0/0 with two decks. */

/* Optional mod exports, resolved dynamically. Zero from render means no draw. */
int xz_mods_visible_v1(void);
int xz_mods_native_touch_v1(void);
int xz_mods_render_v1(uint16_t *pixels, uint32_t width, uint32_t height,
                    uint32_t stride_pixels, const struct xz_vj_connection_v1 *connection);
int xz_mods_takeover_v1(void);
int xz_mods_full_frame_v1(void);
int xz_mods_overlay_rects_v1(struct xz_mods_rect *out, int capacity);
int xz_mods_overlay_wave_v1(struct xz_mods_rect *out);
int xz_mods_overlay_owned_v1(struct xz_mods_rect *out, int capacity);
/* Optional transactional full-PLAY pipeline. No ABI change to render_v1. */
struct xz_pipeline_request_v1 { uint32_t version,size,token,epoch; uint64_t target_wall_us; };
typedef int (*xz_mods_pipeline_eligible_fn_v1)(void);
typedef int (*xz_mods_pipeline_epoch_fn_v1)(uint32_t,int,int);
typedef int (*xz_mods_pipeline_prepare_fn_v1)(uint16_t *,uint32_t,uint32_t,uint32_t,const struct xz_vj_connection_v1 *,const struct xz_pipeline_request_v1 *);
typedef int (*xz_mods_pipeline_accept_fn_v1)(uint32_t,uint32_t,uint64_t);
int xz_mods_pipeline_eligible_v1(void);
int xz_mods_pipeline_epoch_v1(uint32_t,int,int);
int xz_mods_pipeline_prepare_v1(uint16_t *,uint32_t,uint32_t,uint32_t,const struct xz_vj_connection_v1 *,const struct xz_pipeline_request_v1 *);
int xz_mods_pipeline_accept_v1(uint32_t,uint32_t,uint64_t);

/* Receiver export: calibrated native press/release edges, unchanged VJTE wire. */
void xz_vj_touch_v1(int down, int x, int y);
#endif
