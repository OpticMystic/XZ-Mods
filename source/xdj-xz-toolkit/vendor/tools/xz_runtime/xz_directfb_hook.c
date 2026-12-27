// SPDX-License-Identifier: MPL-2.0
// Reboot-reversible in-process DirectFB overlay seam for XDJ-XZ firmware 1.26.

#define _GNU_SOURCE
#include <directfb.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <linux/fb.h>
#include <pthread.h>
#include "../../../mods/xz_mutex.h"
#include "../../../mods/xz_wake.h"
#include <sched.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "mods_bridge.h"
#include "xz_present_timing.h"
#include "xz_display_reports.h"
#include "xz_frame_copy.h"
#include "../../../mods/network/receiver_address.h"
#include "../../../mods/network/ports.h"
#include "../../../mods/ui/pixel_font.h"

typedef DFBResult (*DirectFBCreateFn)(IDirectFB **ret_interface);
typedef DFBResult (*CreateSurfaceFn)(
    IDirectFB *thiz,
    const DFBSurfaceDescription *desc,
    IDirectFBSurface **ret_interface
);
typedef DFBResult (*GetDisplayLayerFn)(
    IDirectFB *thiz,
    DFBDisplayLayerID id,
    IDirectFBDisplayLayer **ret_interface
);
typedef DFBResult (*GetLayerSurfaceFn)(
    IDirectFBDisplayLayer *thiz,
    IDirectFBSurface **ret_interface
);
typedef DFBResult (*CreateInputEventBufferFn)(
    IDirectFB *thiz,
    DFBInputDeviceCapabilities caps,
    DFBBoolean global,
    IDirectFBEventBuffer **buffer
);
typedef DFBResult (*CreateEventBufferFn)(
    IDirectFB *thiz,
    IDirectFBEventBuffer **buffer
);
typedef DFBResult (*GetInputDeviceFn)(
    IDirectFB *thiz,
    DFBInputDeviceID id,
    IDirectFBInputDevice **device
);
typedef DFBResult (*InputCreateEventBufferFn)(
    IDirectFBInputDevice *thiz,
    IDirectFBEventBuffer **buffer
);
typedef DFBResult (*GetInputEventFn)(
    IDirectFBEventBuffer *thiz,
    DFBEvent *event
);
typedef int (*OpenFn)(const char *path, int flags, ...);
typedef int (*OpenAtFn)(int dirfd, const char *path, int flags, ...);
typedef ssize_t (*ReadFn)(int fd, void *buffer, size_t count);
typedef ssize_t (*WriteFn)(int fd, const void *buffer, size_t count);
typedef int (*IoctlFn)(int fd, unsigned long request, void *argument);
typedef DFBResult (*FlipFn)(
    IDirectFBSurface *thiz,
    const DFBRegion *region,
    DFBSurfaceFlipFlags flags
);

static CreateSurfaceFn original_create_surface;
static GetDisplayLayerFn original_get_display_layer;
static GetLayerSurfaceFn original_get_layer_surface;
static CreateInputEventBufferFn original_create_input_event_buffer;
static CreateEventBufferFn original_create_event_buffer;
static GetInputDeviceFn original_get_input_device;
static InputCreateEventBufferFn original_input_create_event_buffer;
static GetInputEventFn original_get_input_event;
static OpenFn original_open;
static OpenFn original_open64;
static OpenAtFn original_openat;
static ReadFn original_read;
static WriteFn original_write;
static IoctlFn original_ioctl;
static FlipFn original_primary_flip;
static DFBResult (*original_primary_blit)(IDirectFBSurface *, IDirectFBSurface *, const DFBRectangle *, int, int);
typedef DFBResult (*SurfaceColorFn)(IDirectFBSurface *,uint8_t,uint8_t,uint8_t,uint8_t);
typedef DFBResult (*SurfaceStringFn)(IDirectFBSurface *,const char *,int,int,int,DFBSurfaceTextFlags);
static SurfaceColorFn original_surface_color, original_surface_clear;
static SurfaceStringFn original_surface_string;
__attribute__((visibility("default"))) uint32_t xz_native_surface_style_proof_v1[8]={1};
static IDirectFBSurface *primary_surface;
static IDirectFB *directfb_interface;
static int logged_overlay;
static int primary_poll_started;
static int listener_started;
static int discovery_started;
static volatile uint32_t flip_count;
static volatile uint32_t filmstrip_draw_count;
static volatile uint32_t tick_count;
static volatile uint32_t preview_draw_count;
static volatile uint32_t preview_frame_count;
static volatile uint32_t framebuffer_present_count;
enum { VSYNC_PROBING, VSYNC_LOCKED, VSYNC_UNAVAILABLE };
static volatile uint32_t vsync_state = VSYNC_UNAVAILABLE;
static volatile uint32_t vsync_count;            /* blanks in the current stats window */
/* The display threads' rest in CLASSIC (display_rest_note): 1 while the vsync waiter stays out of the ioctl, written by
 * the presenter alone, and the presenter's looks for an overlay in the current stats window. */
static uint32_t display_rest;
static volatile uint32_t display_rest_polls;
static volatile uint32_t present_late_count;     /* present intervals over 20 ms in the window */
static volatile uint32_t present_timer_ticks;    /* presenter ticks paced by the timer, not a blank */
static volatile uint32_t present_missed_vsync;   /* blanks that passed between two presents beyond the first */
static volatile uint32_t present_skipped;        /* ticks with the overlay up but no new frame prepared */
/* A frame that finishes shortly after its blank is still copied for that refresh instead of waiting a whole
 * period for the next one, but only while the beam will overtake the copy above the PLAY lanes: rows above the
 * crossing show the previous frame for that refresh (xz_present_admit.h, the panel model and the bound). 0 restores
 * the old wait. */
#include "xz_present_admit.h"
#include "xz_classic_flip.h"
#include "xz_classic_compose.h"
#include "xz_classic_pace.h"
/* Stock interface thread only (compose_thread: the first thread that flips in CLASSIC). */
static struct xz_classic_compose classic_compose;
static struct xz_classic_pace classic_pace;
static pthread_t compose_thread;
static int compose_thread_known;
/* The panel shows something other than stock's flips (a presenter copied into the scan-out, or a stock flip was
 * held back): CLASSIC's next flip publishes the whole surface once. */
static uint32_t classic_front_stale = 1;
static volatile uint32_t classic_paints, classic_patches, classic_restores; /* in the stats window */
static volatile uint32_t classic_touched; /* of classic_paints: stock's region reached a painted control */
static volatile uint32_t classic_whole;   /* stock flips of its whole surface: a redraw of the whole screen */
/* Stock flips that lay inside a rectangle the mods own (the four-deck band, a DECK 3/4 half): dropped, with no paint
 * and no copy; and those cut down to the part outside one. Before 2026-12-26 each was a classic_touched paint. */
static volatile uint32_t classic_hidden, classic_clipped;
/* The time stock's own flips took in the stats window, and the longest: its wait for the blank and for the
 * framebuffer's lock (vsync_waiter holds that lock before every blank) are inside it; the mods' paints are not. */
static volatile uint32_t classic_flip_us, classic_flip_max_us;
static void classic_flip_cost(uint64_t began, uint64_t ended) {
    if (ended < began || ended - began >= 1000000u) return; /* a wall-clock step */
    uint32_t took = (uint32_t)(ended - began);
    __atomic_fetch_add(&classic_flip_us, took, __ATOMIC_RELAXED);
    if (took > __atomic_load_n(&classic_flip_max_us, __ATOMIC_RELAXED)) __atomic_store_n(&classic_flip_max_us, took, __ATOMIC_RELAXED);
}
/* What CLASSIC's paints cost the stock interface thread in the stats window: the time from the capture to the
 * painted rectangles (surface lock, the mods' render, unlock) plus the flips of the mods' own rectangles; and the
 * longest one. Stock's own flip is not counted. */
static volatile uint32_t classic_paint_us, classic_paint_max_us;
static uint64_t monotonic_us(void);
static void classic_paint_cost(uint64_t began, uint64_t ended) {
    if (ended < began || ended - began >= 1000000u) return; /* a wall-clock step */
    uint32_t took = (uint32_t)(ended - began);
    __atomic_fetch_add(&classic_paint_us, took, __ATOMIC_RELAXED);
    if (took > __atomic_load_n(&classic_paint_max_us, __ATOMIC_RELAXED)) __atomic_store_n(&classic_paint_max_us, took, __ATOMIC_RELAXED);
}
/* wallclock_ms of the last touch event, 0 none: CLASSIC repaints its controls at the short period for a while after
 * one (xz_classic_flip.h). Written by whichever thread reads the event, read by the stock interface thread. */
static uint32_t classic_input_ms;
static uint32_t wallclock_ms(void);
static void classic_input_seen(void) {
    uint32_t now = wallclock_ms();
    __atomic_store_n(&classic_input_ms, now ? now : 1u, __ATOMIC_RELEASE);
}
static uint32_t present_late_limit_us = XZ_PRESENT_LATE_DEFAULT_US;
static volatile uint32_t present_late_admitted;  /* frames copied after their blank in the window */
static volatile uint32_t present_late_admit_max_us;
/* With the presenter owning the screen the stock flip below returns at once. That removed the only point where
 * the stock interface thread used to wait, so it ran flat out at real-time priority on core 1. Normal-priority
 * kernel work for that core then woke 16 ms late on average and up to 91 ms late while idle, and jobs that need
 * every core (page-cache drains on USB removal, mlock) waited behind it. Spacing stock frames restores the wait.
 * 0 restores the old behaviour. */
#ifndef XZ_STOCK_FRAME_FLOOR_US
#define XZ_STOCK_FRAME_FLOOR_US 40000u
#endif
static uint32_t stock_frame_floor_us = XZ_STOCK_FRAME_FLOOR_US;
static uint64_t monotonic_us(void);
static uint64_t stock_rested_us;          /* stock interface thread only: when it last slept here */
static volatile uint32_t stock_breaths;   /* rests taken from the event loop in the stats window */
static volatile uint32_t stock_breaths_spared; /* rests not taken there because stock was publishing CLASSIC frames */
static void stock_frame_pace(void) {
    static uint64_t previous; /* stock interface thread only */
    uint32_t floor = __atomic_load_n(&stock_frame_floor_us, __ATOMIC_ACQUIRE);
    if (!floor) return;
    uint64_t now = monotonic_us(), wait = 4000u; /* the display threads share this core; leave kernel work a gap */
    if (previous && now >= previous && now - previous < floor && floor - (now - previous) > wait) wait = floor - (now - previous);
    usleep((useconds_t)wait);
    previous = stock_rested_us = monotonic_us();
}
static int overlay_is_active(void);
static uint32_t dp_state_atomic;
static struct xz_wake overlay_wake;
static uint32_t overlay_wake_seen;
static void overlay_wake_threads(void) {
    xz_wake_set(&overlay_wake);
}
static __attribute__((unused)) void overlay_wait_quiesce(unsigned ms) {
    uint32_t ticket = xz_wake_ticket(&overlay_wake);
    if (xz_display_threads_quiesce(overlay_is_active(), (int)__atomic_load_n(&dp_state_atomic, __ATOMIC_ACQUIRE)))
        xz_wake_wait(&overlay_wake, ticket, ms);
}
/* Pacing above only runs when the stock thread draws a frame. If it loops through its event dispatch without
 * drawing (for example while it waits on a device removal), this gives the core 1 ms in every 20 ms so kernel
 * work for that core still runs. The runtime calls it from the stock event hook.
 *
 * Not while stock publishes its own frames in CLASSIC. There its flips reach DirectFB and it keeps its own frame
 * clock, as the unmodded player does; stock_frame_pace never runs (classic_primary_flip returns before it), so
 * stock_rested_us never moved and this slept 1 ms in every 20 ms of every CLASSIC frame, about 47 times a second,
 * before the event stock was about to handle: a sleep the unmodded player does not take, on the thread that draws
 * the waveform. A stock thread that stops publishing (the loop this is for) is rested again XZ_STOCK_BREATH_FLIP_MS
 * after its last flip. */
#ifndef XZ_STOCK_BREATH_FLIP_MS
#define XZ_STOCK_BREATH_FLIP_MS 100u
#endif
static uint32_t stock_flipped_ms; /* stock interface thread only: its last CLASSIC flip (wallclock_ms), 0 none */
void xz_stock_breath(void) {
    if (!__atomic_load_n(&stock_frame_floor_us, __ATOMIC_ACQUIRE)) return;
    uint64_t now = monotonic_us();
    if (now >= stock_rested_us && now - stock_rested_us < 20000u) return;
    /* monotonic_us and wallclock_ms read the same clock: this is wallclock_ms() without a second call. */
    if (stock_flipped_ms && (uint32_t)((uint32_t)(now / 1000u) - stock_flipped_ms) < XZ_STOCK_BREATH_FLIP_MS) {
        stock_breaths_spared += 1;
        return;
    }
    usleep(1000);
    stock_rested_us = monotonic_us();
    stock_breaths += 1;
}
static void stock_frame_control_tick(void) {
    int fd = open("/dev/shm/xz-stock-frame-us", O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return;
    char value[8] = {0}; ssize_t length = read(fd, value, sizeof(value) - 1); close(fd);
    if (length <= 0) return;
    unsigned long floor = strtoul(value, NULL, 10);
    if (floor <= 100000ul) __atomic_store_n(&stock_frame_floor_us, (uint32_t)floor, __ATOMIC_RELEASE);
}
static void present_late_control_tick(void) {
    int fd = open("/dev/shm/xz-present-late-us", O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return;
    char value[8] = {0}; ssize_t length = read(fd, value, sizeof(value) - 1); close(fd);
    if (length <= 0) return;
    unsigned long limit = strtoul(value, NULL, 10);
    if (limit <= 12000ul) __atomic_store_n(&present_late_limit_us, (uint32_t)limit, __ATOMIC_RELEASE);
}
static volatile uint32_t present_hist[5];        /* present intervals: <14, 14-18, 18-26, 26-34, 34+ ms */
static struct timeval stats_window_started;
static int framebuffer_presenter_started;
static int primary_60hz_presenter_started;
static pthread_mutex_t primary_present_mutex = XZ_MUTEX_INITIALIZER;
static pthread_once_t mods_bridge_once = PTHREAD_ONCE_INIT;
static xz_mods_visible_fn_v1 mods_visible;
static xz_mods_native_touch_fn_v1 mods_native_touch;
static xz_mods_render_fn_v1 mods_render;
static xz_mods_pipeline_eligible_fn_v1 mods_pipeline_eligible;
static xz_mods_pipeline_epoch_fn_v1 mods_pipeline_epoch;
static xz_mods_pipeline_prepare_fn_v1 mods_pipeline_prepare;
static xz_mods_pipeline_accept_fn_v1 mods_pipeline_accept;
static uint32_t dp_render_owned,dp_requested=1,dp_waiter_requested=2,dp_waiter_applied=2;
static __thread struct xz_pipeline_request_v1 dp_render_request;
static struct {uint32_t tick,period;uint64_t wall,mono;int valid;} dp_blank;
static int dp_set_cpu(unsigned cpu);
static xz_mods_takeover_fn_v1 mods_takeover;
static xz_mods_native_color_fn_v1 mods_native_color;
static xz_mods_native_surface_color_fn_v1 mods_native_surface_color;
static xz_mods_native_style_fn_v1 mods_native_style;
static xz_mods_full_frame_fn_v1 mods_full_frame;
static xz_mods_overlay_rects_fn_v1 mods_overlay_rects;
static xz_mods_overlay_wave_fn_v1 mods_overlay_wave;
static xz_mods_overlay_owned_fn_v1 mods_overlay_owned;
static unsigned (*mods_stock_counter_mask)(void);
/* Optional counters the mods keep of their work on the stock interface thread in CLASSIC (ui_runtime.c
 * xz_mods_classic_cost_v1, ui/native_wave_runtime.c xz_native_wave_cost_v1): read here, for the stats line only. */
static uint32_t *mods_classic_cost, *mods_wave_cost;
static uint32_t *mods_master_cost; /* mods_classic_cost when it also has words 7 and 8 (mods_bridge.h) */
static uint32_t *mods_hold_cost;   /* and words 9 and 10 */
static uint32_t *mods_native_cost, *mods_sync_cost; /* xz_classic_native_cost_v1, xz_mods_sync_poll_v1 */
static uint32_t *mods_scroll_cost, *mods_band_cost, *mods_stock_columns; /* xz_layered_wave_proof_v1, xz_classic_band_cost_v1, xz_layered_stock_columns_v1 */
static void (*mods_native_frame)(const uint16_t *,uint32_t,uint32_t,uint32_t);
static xz_network_address_fn_v1 mods_network_address;
static int (*mods_game_active)(void);
static uint32_t vj_listener_ready;
static uint32_t vj_discovery_ready;
static uint32_t vj_received_image_count;
static pthread_mutex_t mods_status_mutex = XZ_MUTEX_INITIALIZER;

#define VJFS_PORT XZ_PORT_RECEIVER
#define VJFS_MAX_WIDTH 800
#define VJFS_MAX_HEIGHT 480
#define VJFS_MAX_BYTES (VJFS_MAX_WIDTH * VJFS_MAX_HEIGHT * 2)
/* Hold the overlay through a stalled second of network input rather than
 * blinking the stock UI back on between packets. */
#define VJFS_OVERLAY_GRACE_MS 2500u
#define VJFS_MAX_ASSET_WIDTH 4096
#define VJFS_MAX_ASSET_HEIGHT 120
#define VJFS_MAX_ASSET_BYTES (VJFS_MAX_ASSET_WIDTH * VJFS_MAX_ASSET_HEIGHT * 2)
#define VJFS_MAX_PREVIEW_WIDTH 400
#define VJFS_MAX_PREVIEW_HEIGHT 225
#define VJFS_MAX_PREVIEW_BYTES (VJFS_MAX_PREVIEW_WIDTH * VJFS_MAX_PREVIEW_HEIGHT * 2)
#define VJFS_PREVIEW_DEST_WIDTH 440
#define VJFS_PREVIEW_DEST_HEIGHT 248
#define VJFS_PREVIEW_REGION_BOTTOM 300

struct __attribute__((packed)) vjfs_header {
    char magic[4];
    uint8_t version;
    uint8_t deck;
    uint16_t flags;
    uint32_t sequence;
    uint16_t width;
    uint16_t height;
    uint16_t x;
    uint16_t y;
    uint32_t payload_length;
    float playhead;
};

struct __attribute__((packed)) vjte_event {
    char magic[4];
    uint8_t version;
    uint8_t type;
    uint16_t flags;
    uint32_t sequence;
    uint16_t x;
    uint16_t y;
    int32_t value;
};

static pthread_mutex_t frame_mutex = XZ_MUTEX_INITIALIZER;
static uint8_t latest_frame[VJFS_MAX_BYTES];
static uint8_t incoming_frame[VJFS_MAX_BYTES];
static uint8_t filmstrip_asset[VJFS_MAX_ASSET_BYTES];
static uint8_t incoming_asset[VJFS_MAX_ASSET_BYTES];
static uint8_t preview_frame[VJFS_MAX_PREVIEW_BYTES];
static uint8_t previous_preview_frame[VJFS_MAX_PREVIEW_BYTES];
static uint8_t incoming_preview[VJFS_MAX_PREVIEW_BYTES];
static uint16_t blended_preview[VJFS_MAX_PREVIEW_WIDTH * VJFS_MAX_PREVIEW_HEIGHT];
static uint8_t composite_frame[VJFS_MAX_BYTES];
/* Persistent RAW base patches only: transient overlays never become base history. */
static uint16_t mods_present_storage[VJFS_MAX_WIDTH * VJFS_MAX_HEIGHT + 32] __attribute__((aligned(64)));
static uint16_t *mods_present_frame = mods_present_storage;
/* Protected VJ output: a declining native renderer may still modify its buffer. */
static uint16_t vj_composite_frame[VJFS_MAX_WIDTH * VJFS_MAX_HEIGHT];
/* Published only after complete validated pixels. Independent of mods_takeover:
 * connection.active calls back into that UI and cannot bootstrap content ownership. */
static uint32_t content_main_ms, content_preview_ms, content_filmstrip_ms;
static unsigned content_exclusive;
static uint32_t composite_base_sequence = UINT32_MAX;
static uint32_t latest_frame_length;
static uint16_t latest_width;
static uint16_t latest_height;
static uint16_t latest_x;
static uint16_t latest_y;
static uint32_t latest_sequence;
static int latest_visible;
/* Flag bit 2 on a base frame: this frame owns the whole surface, so the cached
 * preview and filmstrip regions must not be drawn over it. The clip gallery is
 * a full-screen view, and without this the deck keeps compositing the last
 * video frame and strip it received into the middle of it. */
#define VJFS_FLAG_EXCLUSIVE 4u
static int latest_exclusive;
static struct timeval latest_received_at;
static uint16_t asset_width;
static uint16_t asset_height;
static uint16_t asset_top;
static int asset_valid;
static uint16_t latest_scroll_px;
static uint16_t previous_scroll_px;
static float latest_scroll_px_f;
static float previous_scroll_px_f;
static float scroll_velocity_px_ms;
static int tick_valid;
static struct timeval latest_tick_received_at;
static uint16_t preview_width;
static uint16_t preview_height;
static uint16_t preview_x;
static uint16_t preview_y;
static uint16_t preview_x_map[VJFS_PREVIEW_DEST_WIDTH];
static uint16_t preview_y_map[VJFS_PREVIEW_DEST_HEIGHT];
static int preview_valid;
static struct timeval latest_preview_received_at;
static int previous_preview_valid;
static float preview_frame_interval_ms = 41.667f;
static struct timeval last_present_started;
static float present_interval_min_ms;
static float present_interval_max_ms;
/* Milliseconds since boot, restamped by every accepted VJ packet. The overlay
 * gate reads this without frame_mutex: a torn or stale read costs one frame,
 * whereas the old trylock handed the entire screen back to the stock UI every
 * time the receive thread happened to hold the lock. */
static volatile uint32_t last_activity_ms;

static volatile int vjfs_client_fd = -1;
static volatile uint32_t touch_sequence;
static volatile int touch_x = -1;
static volatile int touch_y = -1;
static volatile int touch_down;
static volatile int raw_touch_fd = -1;
/* Observational only: raw reports remain unchanged for the native calibration path. */
__attribute__((visibility("default"))) uint32_t xz_touch_ingress_proof_v1[8]={1,8*4};
/* The jog-wheel displays are not framebuffers: rbp drives them over SPI links
 * to sub-microcontrollers. Nothing documents that framing, so the first step to
 * drawing on them is a bounded capture of what rbp already sends. */
#define XZ_SUBUCOM_TRACE_LIMIT 30
#define SUBUCOM_TRANSFER_IOCTL 0x40107000ul
static volatile int subucom_fd_a = -1;
static volatile int subucom_fd_b = -1;
static volatile int subucom_traced;
/* Serato can set the jog-wheel logo, and the community protocol notes put that
 * behind an authenticated HID channel with an extended header for large
 * transfers. On this side of the wire that traffic lands on /dev/hidg0, so a
 * bounded trace here is what will show the upload the first time a host does
 * it. Nothing on the SPI links carried it. */
#define XZ_HIDG_TRACE_LIMIT 24
static volatile int hidg_fd = -1;
static volatile int hidg_traced;

/* AK4187 word 1 decreases from left to right; word 2 increases downward.
 * Calibrated from half-tempo, TAG and pad-8 center taps on the 800x480 panel. */
#define XZ_TOUCH_RAW_TOP 1093
#define XZ_TOUCH_RAW_BOTTOM 3970
#define XZ_TOUCH_RAW_LEFT 4019
#define XZ_TOUCH_RAW_RIGHT 772

#define XZ_RBP_PRIMARY_SURFACE_GLOBAL ((volatile IDirectFBSurface **)0x1c8a1d4u)

struct mxcfb_gbl_alpha {
    int enable;
    int alpha;
};

struct mxcfb_color_key {
    int enable;
    uint32_t color_key;
};

struct mxcfb_pos {
    uint16_t x;
    uint16_t y;
};

#define MXCFB_WAIT_FOR_VSYNC _IOW('F', 0x20, uint32_t)
#define MXCFB_SET_GBL_ALPHA _IOW('F', 0x21, struct mxcfb_gbl_alpha)
#define MXCFB_SET_CLR_KEY _IOW('F', 0x22, struct mxcfb_color_key)
#define MXCFB_SET_OVERLAY_POS _IOWR('F', 0x24, struct mxcfb_pos)

static void send_touch_event(uint8_t type, int x, int y, int value);

static void resolve_mods_bridge(void) {
    mods_visible = (xz_mods_visible_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_visible_v1");
    mods_native_touch = (xz_mods_native_touch_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_native_touch_v1");
    mods_render = (xz_mods_render_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_render_v1");
    mods_pipeline_eligible=(xz_mods_pipeline_eligible_fn_v1)dlsym(RTLD_DEFAULT,"xz_mods_pipeline_eligible_v1");
    mods_pipeline_epoch=(xz_mods_pipeline_epoch_fn_v1)dlsym(RTLD_DEFAULT,"xz_mods_pipeline_epoch_v1");
    mods_pipeline_prepare=(xz_mods_pipeline_prepare_fn_v1)dlsym(RTLD_DEFAULT,"xz_mods_pipeline_prepare_v1");
    mods_pipeline_accept=(xz_mods_pipeline_accept_fn_v1)dlsym(RTLD_DEFAULT,"xz_mods_pipeline_accept_v1");
    mods_takeover = (xz_mods_takeover_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_takeover_v1");
    mods_native_color = (xz_mods_native_color_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_native_color_v1");
    mods_native_surface_color = (xz_mods_native_surface_color_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_native_surface_color_v1");
    mods_native_style = (xz_mods_native_style_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_native_style_v1");
    mods_full_frame = (xz_mods_full_frame_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_full_frame_v1");
    mods_overlay_rects = (xz_mods_overlay_rects_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_overlay_rects_v1");
    mods_overlay_wave = (xz_mods_overlay_wave_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_overlay_wave_v1");
    mods_overlay_owned = (xz_mods_overlay_owned_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_overlay_owned_v1");
    mods_stock_counter_mask=(unsigned(*)(void))dlsym(RTLD_DEFAULT,"xz_mods_stock_counter_mask_v1");
    mods_classic_cost = (uint32_t *)dlsym(RTLD_DEFAULT, "xz_mods_classic_cost_v1");
    if (mods_classic_cost && (mods_classic_cost[0] != 1u || mods_classic_cost[1] < 7u)) mods_classic_cost = NULL;
    mods_master_cost = mods_classic_cost && mods_classic_cost[1] >= 9u ? mods_classic_cost : NULL;
    mods_hold_cost = mods_classic_cost && mods_classic_cost[1] >= 11u ? mods_classic_cost : NULL;
    mods_wave_cost = (uint32_t *)dlsym(RTLD_DEFAULT, "xz_native_wave_cost_v1");
    if (mods_wave_cost && mods_wave_cost[0] != 1u) mods_wave_cost = NULL;
    mods_native_cost = (uint32_t *)dlsym(RTLD_DEFAULT, "xz_classic_native_cost_v1");
    if (mods_native_cost && mods_native_cost[0] != 1u) mods_native_cost = NULL;
    mods_sync_cost = (uint32_t *)dlsym(RTLD_DEFAULT, "xz_mods_sync_poll_v1");
    if (mods_sync_cost && mods_sync_cost[0] != 1u) mods_sync_cost = NULL;
    mods_scroll_cost = (uint32_t *)dlsym(RTLD_DEFAULT, "xz_layered_wave_proof_v1");
    if (mods_scroll_cost && mods_scroll_cost[0] != 2u) mods_scroll_cost = NULL;
    mods_band_cost = (uint32_t *)dlsym(RTLD_DEFAULT, "xz_classic_band_cost_v1");
    if (mods_band_cost && mods_band_cost[0] != 1u) mods_band_cost = NULL;
    mods_stock_columns = (uint32_t *)dlsym(RTLD_DEFAULT, "xz_layered_stock_columns_v1");
    mods_native_frame=(void(*)(const uint16_t*,uint32_t,uint32_t,uint32_t))dlsym(RTLD_DEFAULT,"xz_mods_native_frame_v1");
    mods_network_address = (xz_network_address_fn_v1)dlsym(RTLD_DEFAULT, "xz_mods_network_address_v1");
}

static int mods_panel_visible(void) {
    return mods_visible && mods_visible();
}

static int mods_owns_native_touch(void) {
    return mods_native_touch && mods_native_touch();
}

static void log_line(const char *line) {
    int fd = open("/tmp/xz_directfb_hook.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    /* /tmp shares the firmware's 512 KiB writable filesystem. */
    if (lseek(fd, 0, SEEK_END) >= 64 * 1024 && ftruncate(fd, 0) < 0) {
        close(fd);
        return;
    }
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
    close(fd);
}

static uint32_t overlay_file_enabled;
/* Read-only vsync timing diagnostic (lock-free, no I/O): separates nanosleep overshoot from
   ioctl(MXCFB_WAIT_FOR_VSYNC) / lock_fb_info stalls, counts other /dev/fb0 ioctls, and tracks
   crystal-phase flywheel bridges ([16]=flywheel_ticks, [17]=dup_absorbed, [18]=max_run, [19]=period_q8). */
enum { XZ_VD_HDR = 20, XZ_VD_WORDS = 8, XZ_VD_CAP = 32 };
__attribute__((visibility("default"))) uint32_t xz_vsync_diag_v1[XZ_VD_HDR + XZ_VD_WORDS * XZ_VD_CAP] = {
    1u, XZ_VD_HDR, XZ_VD_WORDS, XZ_VD_CAP
};
static volatile int vsync_fb_fd = -1;

static void display_report_tick(void) {
    __atomic_store_n(&dp_requested,access("/dev/shm/xz-display-force-serial",F_OK)!=0,__ATOMIC_RELEASE);
    __atomic_store_n(&overlay_file_enabled, access("/tmp/xz_overlay_enabled", F_OK) == 0, __ATOMIC_RELEASE);
    xz_frame_copy_control_tick();
    present_late_control_tick();
    stock_frame_control_tick();
    xz_receiver_present_trace_enable_v1(access("/dev/shm/xz-present-trace-off", F_OK) != 0);
}

static void write_display_report(unsigned kind, const char *text, size_t length) {
    if (kind == 0u) { log_line(text); return; }
    int fd = open("/tmp/xz_directfb_stats", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd >= 0) { write(fd, text, length); close(fd); }
}

static void capture_touch_fd(const char *path, int fd) {
    if (fd < 0) return;
    if (strstr(path, "ak4187") || strstr(path, "ti_tsc")) {
        raw_touch_fd = fd;
        log_line("TOUCH_DEVICE_HOOKED");
    } else if (strstr(path, "subucom_spi3.0")) {
        subucom_fd_a = fd;
        log_line("SUBUCOM_A_HOOKED");
    } else if (strstr(path, "subucom_spi3.1")) {
        subucom_fd_b = fd;
        log_line("SUBUCOM_B_HOOKED");
    } else if (strstr(path, "hidg")) {
        hidg_fd = fd;
        log_line("HIDG_HOOKED");
    } else if (strcmp(path, "/dev/fb0") == 0 && vsync_fb_fd >= 0 && fd != vsync_fb_fd) {
        __atomic_add_fetch(&xz_vsync_diag_v1[10], 1u, __ATOMIC_RELAXED);
    }
}

static int call_open(OpenFn function, const char *path, int flags, va_list *args) {
    mode_t mode = 0;
    int fd;
    if (flags & O_CREAT) {
        mode = (mode_t)va_arg(*args, int);
        fd = function(path, flags, mode);
    } else {
        fd = function(path, flags);
    }
    capture_touch_fd(path, fd);
    return fd;
}

int open(const char *path, int flags, ...) {
    va_list args;
    int result;
    if (!original_open) original_open = (OpenFn)dlsym(RTLD_NEXT, "open");
    va_start(args, flags);
    result = call_open(original_open, path, flags, &args);
    va_end(args);
    return result;
}

int open64(const char *path, int flags, ...) {
    va_list args;
    int result;
    if (!original_open64) original_open64 = (OpenFn)dlsym(RTLD_NEXT, "open64");
    va_start(args, flags);
    result = call_open(original_open64, path, flags, &args);
    va_end(args);
    return result;
}

int openat(int dirfd, const char *path, int flags, ...) {
    va_list args;
    mode_t mode = 0;
    int fd;
    if (!original_openat) original_openat = (OpenAtFn)dlsym(RTLD_NEXT, "openat");
    va_start(args, flags);
    if (flags & O_CREAT) {
        mode = (mode_t)va_arg(args, int);
        fd = original_openat(dirfd, path, flags, mode);
    } else {
        fd = original_openat(dirfd, path, flags);
    }
    va_end(args);
    capture_touch_fd(path, fd);
    return fd;
}

ssize_t read(int fd, void *buffer, size_t count) {
    ssize_t result;
    if (!original_read) original_read = (ReadFn)dlsym(RTLD_NEXT, "read");
    result = original_read(fd, buffer, count);
    if (fd == hidg_fd && result > 8 && hidg_traced < XZ_HIDG_TRACE_LIMIT) {
        const uint8_t *bytes = (const uint8_t *)buffer;
        char line[192];
        int offset;
        size_t index;
        size_t shown = (size_t)result < 32 ? (size_t)result : 32;
        hidg_traced++;
        offset = snprintf(line, sizeof(line), "HIDG_RX len=%d |", (int)result);
        for (index = 0; index < shown && offset > 0 && offset < (int)sizeof(line) - 4; ++index) {
            offset += snprintf(line + offset, sizeof(line) - offset, " %02x", bytes[index]);
        }
        log_line(line);
    }
    if (fd == raw_touch_fd && result >= 6) {
        const uint8_t *report=(const uint8_t *)buffer;
        classic_input_seen();
        uint32_t flags=(uint32_t)report[0]|(uint32_t)report[1]<<8;
        __atomic_add_fetch(&xz_touch_ingress_proof_v1[2],1,__ATOMIC_RELAXED);
        __atomic_or_fetch(&xz_touch_ingress_proof_v1[3],flags,__ATOMIC_RELAXED);
        __atomic_store_n(&xz_touch_ingress_proof_v1[4],flags,__ATOMIC_RELAXED);
        __atomic_store_n(&xz_touch_ingress_proof_v1[5],(uint32_t)report[2]|(uint32_t)report[3]<<8,__ATOMIC_RELAXED);
        __atomic_store_n(&xz_touch_ingress_proof_v1[6],(uint32_t)report[4]|(uint32_t)report[5]<<8,__ATOMIC_RELAXED);
        __atomic_store_n(&xz_touch_ingress_proof_v1[7],(uint32_t)result,__ATOMIC_RELAXED);
#ifdef XZ_MODS_BRIDGE_V1
        /* The native solver supplies calibrated edges through xz_vj_touch_v1.
         * Do not also emit the guessed raw coordinates below. */
        if (mods_owns_native_touch()) return result;
#endif
        const uint8_t *bytes = (const uint8_t *)buffer;
        int pressed = bytes[0] != 0;
        int raw_horizontal = (int)bytes[2] | ((int)bytes[3] << 8);
        int raw_vertical = (int)bytes[4] | ((int)bytes[5] << 8);
        int x = (raw_horizontal - XZ_TOUCH_RAW_LEFT) * 799 /
                (XZ_TOUCH_RAW_RIGHT - XZ_TOUCH_RAW_LEFT);
        int y = (raw_vertical - XZ_TOUCH_RAW_TOP) * 479 /
                (XZ_TOUCH_RAW_BOTTOM - XZ_TOUCH_RAW_TOP);
        if (x < 0) x = 0;
        if (x > 799) x = 799;
        if (y < 0) y = 0;
        if (y > 479) y = 479;
        touch_x = x;
        touch_y = y;
        /* The 6-byte layout above was inferred, not documented. Logging the
         * raw report on every press/release edge is what makes a wrong guess
         * visible instead of silently mapping touches to the wrong pixel. */
        if (pressed != touch_down) {
            char raw_line[160];
            snprintf(raw_line, sizeof(raw_line),
                     "TOUCH_RAW n=%d %02x %02x %02x %02x %02x %02x -> %s %d,%d",
                     (int)result, bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5],
                     pressed ? "down" : "up", x, y);
            log_line(raw_line);
        }
        if (pressed && !touch_down) send_touch_event(1, x, y, 1);
        else if (!pressed && touch_down) send_touch_event(2, x, y, 0);
        touch_down = pressed;
    }
    return result;
}

ssize_t write(int fd, const void *buffer, size_t count) {
    if (!original_write) original_write = (WriteFn)dlsym(RTLD_NEXT, "write");
    if ((fd == subucom_fd_a || fd == subucom_fd_b) && subucom_traced < XZ_SUBUCOM_TRACE_LIMIT) {
        const uint8_t *bytes = (const uint8_t *)buffer;
        size_t shown = count < 16 ? count : 16;
        size_t index;
        char line[160];
        int offset;
        subucom_traced++;
        offset = snprintf(line, sizeof(line), "SUBUCOM_TX %c len=%u",
                          fd == subucom_fd_a ? 'a' : 'b', (unsigned)count);
        for (index = 0; index < shown && offset > 0 && offset < (int)sizeof(line) - 4; ++index) {
            offset += snprintf(line + offset, sizeof(line) - offset, " %02x", bytes[index]);
        }
        log_line(line);
    }
    return original_write(fd, buffer, count);
}

static volatile uint32_t vsync_fb_pan_epoch;

int ioctl(int fd, unsigned long request, ...) {
    va_list args;
    void *argument;
    int rc;
    if (!original_ioctl) original_ioctl = (IoctlFn)dlsym(RTLD_NEXT, "ioctl");
    va_start(args, request);
    argument = va_arg(args, void *);
    va_end(args);
    /* The sub-MCU links carry a 116-byte and a 20-byte control frame every
     * tick, which drowns anything interesting. A jog-display image would be a
     * large, rare transfer, so only those are worth a log line. */
    if ((fd == subucom_fd_a || fd == subucom_fd_b)
        && request == SUBUCOM_TRANSFER_IOCTL
        && argument
        && subucom_traced < XZ_SUBUCOM_TRACE_LIMIT) {
        const uint32_t *fields = (const uint32_t *)argument;
        if (fields[1] > 512u) {
            const uint8_t *payload = (const uint8_t *)(uintptr_t)fields[2];
            char line[256];
            int offset;
            size_t index;
            subucom_traced++;
            offset = snprintf(line, sizeof(line), "SUBUCOM_BULK %c len=%u f0=%08x |",
                              fd == subucom_fd_a ? 'a' : 'b', fields[1], fields[0]);
            for (index = 0; index < 32 && offset > 0 && offset < (int)sizeof(line) - 4; ++index) {
                offset += snprintf(line + offset, sizeof(line) - offset, " %02x", payload[index]);
            }
            log_line(line);
        }
    }
    if (vsync_fb_fd >= 0 && fd != vsync_fb_fd && ((request >> 8) & 0xfful) == (unsigned long)'F') {
        __atomic_add_fetch(&xz_vsync_diag_v1[11], 1u, __ATOMIC_RELAXED);
    }
    rc = original_ioctl(fd, request, argument);
    if (rc == 0 && (request == FBIOPAN_DISPLAY || request == FBIOPUT_VSCREENINFO)) {
        __atomic_add_fetch(&vsync_fb_pan_epoch, 1u, __ATOMIC_RELEASE);
    }
    return rc;
}

/* A running counter of the mods' since the last stats line. Statistics writer only (one thread at a time: the
 * stock interface thread in CLASSIC, the presenter otherwise; a line from both in one window only skews a count). */
static uint32_t classic_cost_window(const uint32_t *counters, unsigned word, unsigned slot) {
    static uint32_t before[23];
    if (!counters) return 0;
    uint32_t value = __atomic_load_n(&counters[word], __ATOMIC_RELAXED), delta = value - before[slot];
    before[slot] = value;
    return delta;
}
static void write_runtime_stats_if_due(void) {
    struct timeval now;
    long elapsed_ms;
    char line[1408]; /* as xz_display_reports.h: a line the queue cannot hold is dropped */
    int length;
    int fd;
    gettimeofday(&now, NULL);
    if (stats_window_started.tv_sec == 0) {
        stats_window_started = now;
        return;
    }
    elapsed_ms = (now.tv_sec - stats_window_started.tv_sec) * 1000L +
                 (now.tv_usec - stats_window_started.tv_usec) / 1000L;
    if (elapsed_ms < 1000) return;
    length = snprintf(
        line,
        sizeof(line),
        "window_ms=%ld flip_hz=%.1f framebuffer_present_hz=%.1f present_interval_min_ms=%.2f present_interval_max_ms=%.2f preview_draw_hz=%.1f preview_frame_hz=%.1f filmstrip_draw_hz=%.1f tick_hz=%.1f preview=%ux%u asset=%ux%u scroll=%.2f vsync=%s vsync_hz=%.1f present_late=%u timer_ticks=%u missed_vsync=%u present_skipped=%u present_hist=%u/%u/%u/%u/%u late_admitted=%u late_admit_max_us=%u late_limit_us=%u stock_floor_us=%u stock_breaths=%u classic_paints=%u classic_patches=%u classic_restores=%u classic_touched=%u classic_paint_us=%u classic_paint_max_us=%u classic_wave=%u/%u/%u/%u classic_refresh=%u/%u/%u/%u/%u classic_master=%u/%u classic_hold=%u/%u classic_whole=%u classic_flip=%u/%u classic_hidden=%u/%u breaths_spared=%u display_rest=%u/%u classic_native=%u/%u sync_poll=%u/%u/%u classic_pace=%u/%u/%u/%u classic_work=%u/%u/%u classic_scroll=%u/%u classic_band=%u/%u/%u stock_columns=%u classic_under=%u/%u/%u\n",
        elapsed_ms,
        (double)flip_count * 1000.0 / (double)elapsed_ms,
        (double)framebuffer_present_count * 1000.0 / (double)elapsed_ms,
        present_interval_min_ms,
        present_interval_max_ms,
        (double)preview_draw_count * 1000.0 / (double)elapsed_ms,
        (double)preview_frame_count * 1000.0 / (double)elapsed_ms,
        (double)filmstrip_draw_count * 1000.0 / (double)elapsed_ms,
        (double)tick_count * 1000.0 / (double)elapsed_ms,
        preview_width,
        preview_height,
        asset_width,
        asset_height,
        latest_scroll_px_f,
        vsync_state == VSYNC_LOCKED ? "locked" : vsync_state == VSYNC_PROBING ? "probing" : "off",
        (double)vsync_count * 1000.0 / (double)elapsed_ms,
        present_late_count,
        present_timer_ticks,
        present_missed_vsync,
        present_skipped,
        present_hist[0], present_hist[1], present_hist[2], present_hist[3], present_hist[4],
        present_late_admitted, present_late_admit_max_us, __atomic_load_n(&present_late_limit_us, __ATOMIC_ACQUIRE),
        __atomic_load_n(&stock_frame_floor_us, __ATOMIC_ACQUIRE), stock_breaths,
        __atomic_exchange_n(&classic_paints, 0u, __ATOMIC_RELAXED),
        __atomic_exchange_n(&classic_patches, 0u, __ATOMIC_RELAXED),
        __atomic_exchange_n(&classic_restores, 0u, __ATOMIC_RELAXED),
        __atomic_exchange_n(&classic_touched, 0u, __ATOMIC_RELAXED),
        __atomic_exchange_n(&classic_paint_us, 0u, __ATOMIC_RELAXED),
        __atomic_exchange_n(&classic_paint_max_us, 0u, __ATOMIC_RELAXED),
        classic_cost_window(mods_wave_cost, 1u, 0), classic_cost_window(mods_wave_cost, 2u, 1),
        mods_wave_cost ? __atomic_exchange_n(&mods_wave_cost[3], 0u, __ATOMIC_RELAXED) : 0u,
        classic_cost_window(mods_wave_cost, 4u, 7),
        classic_cost_window(mods_classic_cost, 2u, 2), classic_cost_window(mods_classic_cost, 3u, 3),
        classic_cost_window(mods_classic_cost, 4u, 4), classic_cost_window(mods_classic_cost, 5u, 5),
        classic_cost_window(mods_classic_cost, 6u, 6),
        classic_cost_window(mods_master_cost, 7u, 8), classic_cost_window(mods_master_cost, 8u, 9),
        classic_cost_window(mods_hold_cost, 9u, 10), classic_cost_window(mods_hold_cost, 10u, 11),
        __atomic_exchange_n(&classic_whole, 0u, __ATOMIC_RELAXED),
        __atomic_exchange_n(&classic_flip_us, 0u, __ATOMIC_RELAXED),
        __atomic_exchange_n(&classic_flip_max_us, 0u, __ATOMIC_RELAXED),
        __atomic_exchange_n(&classic_hidden, 0u, __ATOMIC_RELAXED),
        __atomic_exchange_n(&classic_clipped, 0u, __ATOMIC_RELAXED),
        stock_breaths_spared,
        __atomic_load_n(&display_rest, __ATOMIC_ACQUIRE), display_rest_polls,
        classic_cost_window(mods_native_cost, 1u, 12), classic_cost_window(mods_native_cost, 2u, 13),
        classic_cost_window(mods_sync_cost, 1u, 14), classic_cost_window(mods_sync_cost, 2u, 15), classic_cost_window(mods_sync_cost, 3u, 16),
        classic_pace.frames[0], classic_pace.frames[1], classic_pace.frames[2], classic_pace.frames[3],
        classic_pace.work_us, classic_pace.work_max_us, classic_pace.cpu_us,
        classic_cost_window(mods_scroll_cost, 7u, 17), classic_cost_window(mods_scroll_cost, 8u, 18),
        classic_cost_window(mods_band_cost, 1u, 19), classic_cost_window(mods_band_cost, 2u, 20), classic_cost_window(mods_band_cost, 3u, 21),
        classic_cost_window(mods_stock_columns, 0u, 22),
        classic_compose.blits, classic_compose.pixels / 1000u, classic_compose.replays
    );
    if (length < 0) return;
    if ((size_t)length >= sizeof(line)) length = (int)sizeof(line) - 1;
    if (!xz_display_report_submit(1u, line, (size_t)length)) {
        fd = open("/tmp/xz_directfb_stats", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd >= 0) { write(fd, line, (size_t)length); close(fd); }
    }
    flip_count = 0;
    filmstrip_draw_count = 0;
    tick_count = 0;
    preview_draw_count = 0;
    preview_frame_count = 0;
    framebuffer_present_count = 0;
    vsync_count = 0;
    present_late_count = 0;
    present_timer_ticks = 0;
    present_missed_vsync = 0;
    present_skipped = 0;
    present_late_admitted = 0;
    present_late_admit_max_us = 0;
    stock_breaths = 0;
    stock_breaths_spared = 0;
    display_rest_polls = 0;
    xz_pace_window(&classic_pace);
    classic_compose.blits = classic_compose.pixels = classic_compose.replays = 0;
    memset((void *)present_hist, 0, sizeof(present_hist));
    present_interval_min_ms = 0.0f;
    present_interval_max_ms = 0.0f;
    stats_window_started = now;
}

static void put_pixel(uint16_t *row, int x, uint16_t value) {
    row[x] = value;
}

static int frame_is_fresh(void) {
    struct timeval now;
    long age_ms;
    if (!latest_visible) return 0;
    gettimeofday(&now, NULL);
    age_ms = (now.tv_sec - latest_received_at.tv_sec) * 1000L +
             (now.tv_usec - latest_received_at.tv_usec) / 1000L;
    return age_ms >= 0 && age_ms <= 2500;
}

/* gettimeofday only: this firmware's glibc predates the GLIBC_2.17
 * clock_gettime symbol, and linking it makes rbp refuse to start. A backwards
 * wall-clock step is treated as "active" by the caller, so a clock adjustment
 * cannot blink the stock UI back on. */
static uint32_t wallclock_ms(void) {
    struct timeval now;
    gettimeofday(&now, NULL);
    return (uint32_t)((uint32_t)now.tv_sec * 1000u + (uint32_t)(now.tv_usec / 1000));
}

static int content_stamp_fresh(uint32_t stamp, uint32_t now, uint32_t grace) {
    int32_t age = (int32_t)(now - stamp);
    return stamp != 0u && age >= 0 && (uint32_t)age <= grace;
}

/* Optional additive ABI: no locks, rendering, UI callbacks, or connection requirement.
 * Existing content remains eligible through the same brief reconnect picture grace. */
__attribute__((visibility("default"))) int xz_receiver_vj_content_v1(void) {
    uint32_t now = wallclock_ms();
    if (content_stamp_fresh(__atomic_load_n(&content_main_ms, __ATOMIC_ACQUIRE), now, 2500u)) return 1;
    if (__atomic_load_n(&content_exclusive, __ATOMIC_ACQUIRE)) return 0;
    return content_stamp_fresh(__atomic_load_n(&content_preview_ms, __ATOMIC_ACQUIRE), now, 1000u) ||
           content_stamp_fresh(__atomic_load_n(&content_filmstrip_ms, __ATOMIC_ACQUIRE), now, 2500u);
}

/* frame_mutex held: asset alone has no presentation clock; ticks alone have no pixels. */
static void publish_filmstrip_content(void) {
    uint32_t stamp = (uint32_t)((uint32_t)latest_tick_received_at.tv_sec * 1000u +
                               (uint32_t)(latest_tick_received_at.tv_usec / 1000));
    int eligible = asset_valid && tick_valid && asset_width && asset_height && asset_top < 480;
    __atomic_store_n(&content_filmstrip_ms, eligible ? (stamp ? stamp : 1u) : 0u, __ATOMIC_RELEASE);
}

static void mark_overlay_activity(void) {
    uint32_t stamp = wallclock_ms();
    last_activity_ms = stamp ? stamp : 1u;
    overlay_wake_threads();
}

static int vj_overlay_is_active(void) {
    uint32_t last;
    uint32_t now;
    if (mods_takeover && !mods_takeover()) return 0;
    if (__atomic_load_n(&overlay_file_enabled, __ATOMIC_ACQUIRE)) return 1;
    last = last_activity_ms;
    if (last == 0u) return 0;
    now = wallclock_ms();
    if (now < last) return 1;
    return (now - last) <= VJFS_OVERLAY_GRACE_MS;
}

static int overlay_is_active(void) {
    return mods_panel_visible() || vj_overlay_is_active();
}

static void connection_snapshot(struct xz_vj_connection_v1 *out) {
    static struct xz_vj_connection_v1 cached;
    static uint32_t checked_at;
    static uint32_t previous_images;
    static int sampled;
    uint32_t now = wallclock_ms();
    memset(out, 0, sizeof(*out));
    if (pthread_mutex_trylock(&mods_status_mutex) == 0) {
        uint32_t elapsed = now - checked_at;
        if (!sampled || elapsed >= 1000u) {
            uint32_t images = __atomic_load_n(&vj_received_image_count, __ATOMIC_RELAXED);
            int fd = socket(AF_INET, SOCK_DGRAM, 0);
            xz_receiver_network_ipv4(fd, mods_network_address, cached.ipv4);
            if (fd >= 0) close(fd);
            if (sampled && elapsed >= 1000u && elapsed <= 5000u) {
                cached.frame_hz_milli = (uint32_t)((uint64_t)(images - previous_images) * 1000000u / elapsed);
                cached.stats_valid = 1;
            } else {
                cached.frame_hz_milli = 0;
                cached.stats_valid = 0;
            }
            previous_images = images;
            checked_at = now;
            sampled = 1;
        }
        *out = cached;
        pthread_mutex_unlock(&mods_status_mutex);
    }
    out->version = XZ_MODS_BRIDGE_V1;
    out->size = (uint32_t)sizeof(*out);
    out->listening = __atomic_load_n(&vj_listener_ready, __ATOMIC_ACQUIRE);
    out->discovery = __atomic_load_n(&vj_discovery_ready, __ATOMIC_ACQUIRE);
    out->connected = vjfs_client_fd >= 0;
    out->active = vj_overlay_is_active() != 0;
    if (!out->connected) { out->stats_valid = 0; out->frame_hz_milli = 0; }
}

static int xz_dp_bridge_owned(void){return __atomic_load_n(&dp_render_owned,__ATOMIC_ACQUIRE)!=0;}
static int render_mods(uint16_t *pixels, uint32_t width, uint32_t height, uint32_t stride) {
    struct xz_vj_connection_v1 connection;
    if (!mods_render || (xz_dp_bridge_owned() && !dp_render_request.token)) return 0;
    connection_snapshot(&connection);
    if(dp_render_request.token)return mods_pipeline_prepare(pixels,width,height,stride,&connection,&dp_render_request)==1;
    return mods_render(pixels, width, height, stride, &connection) == 1;
}

struct preparation_budget {
    uint64_t raw_us, compose_us;
    unsigned raw_patches, compose_calls, render_calls;
};
static unsigned update_composite_base(void);
static void draw_composite_frame(uint8_t *output);
static uint64_t monotonic_us(void);
static void compose_base_for_present(uint8_t *output, struct preparation_budget *budget) {
    uint64_t started = budget ? monotonic_us() : 0;
    draw_composite_frame(output);
    if (budget) {
        budget->compose_us += monotonic_us() - started;
        budget->compose_calls++;
    }
}
static const uint8_t *composite_for_present(struct preparation_budget *budget, uint16_t *destination) {
    /* Keep the original latest-packet/trylock sampling even while MODERN hides VJ.
     * Only cheap RAW patches persist; preview/filmstrip work is demand-driven. */
    uint64_t started = budget ? monotonic_us() : 0;
    unsigned patches = update_composite_base();
    if (budget) {
        budget->raw_us += monotonic_us() - started;
        budget->raw_patches += patches;
    }
    /* An async slot is a complete-frame destination, never a VJ/partial canvas. */
    if (destination) {
        if (!dp_render_request.token || !mods_pipeline_prepare || !mods_full_frame || !mods_full_frame()) return NULL;
        if (budget) budget->render_calls++;
        return render_mods(destination, 800, 480, 800) ? (const uint8_t *)destination : NULL;
    }
    if (dp_render_request.token) return NULL;
    mods_present_frame = mods_present_storage + xz_frame_copy_render_offset();
    if (mods_render && mods_full_frame && mods_full_frame()) {
        if (budget) budget->render_calls++;
        if (render_mods(mods_present_frame, 800, 480, 800)) return (const uint8_t *)mods_present_frame;
        if (dp_render_request.token || mods_panel_visible() || !vj_overlay_is_active()) return NULL;
    }
    if(dp_render_request.token)return NULL;
    /* Restore from RAW before current overlays, clearing moved/expired pixels.
     * Keep this output protected: even a declining native renderer can write. */
    compose_base_for_present((uint8_t *)vj_composite_frame, budget);
    if (mods_render) {
        memcpy(mods_present_frame, vj_composite_frame, XZ_FRAME_BYTES);
        if (budget) budget->render_calls++;
        if (render_mods(mods_present_frame, 800, 480, 800))
            return (const uint8_t *)mods_present_frame;
        if (dp_render_request.token || mods_panel_visible()) return NULL;
    }
    return (const uint8_t *)vj_composite_frame;
}

__attribute__((visibility("default"))) uint32_t xz_kart_primary_display_proof_v1[14] = {1};
static unsigned diagnostic_display_writer;
static unsigned diagnostic_primary_logged;
static int diagnostic_primary_enabled(void) {
    const char *enabled = getenv("XZ_KART_DIAGNOSTIC_PRIMARY_DISPLAY");
    return enabled && strcmp(enabled, "1") == 0;
}
static int diagnostic_primary_active(int overlay_enabled) {
    return overlay_enabled && diagnostic_primary_enabled() && latest_exclusive &&
           mods_game_active && mods_game_active();
}
static int diagnostic_writer_claim(unsigned writer) {
    unsigned idle = 0;
    return __atomic_compare_exchange_n(&diagnostic_display_writer, &idle, writer, 0,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static void diagnostic_writer_release(void) {
    __atomic_store_n(&diagnostic_display_writer, 0u, __ATOMIC_RELEASE);
}
static int diagnostic_background_begin(int overlay_enabled) {
    if (!diagnostic_primary_enabled()) return 1;
    if (diagnostic_primary_active(overlay_enabled)) {
        __atomic_fetch_add(&xz_kart_primary_display_proof_v1[10], 1u, __ATOMIC_RELAXED);
        return 0;
    }
    if (!diagnostic_writer_claim(1u)) {
        __atomic_fetch_add(&xz_kart_primary_display_proof_v1[13], 1u, __ATOMIC_RELAXED);
        return 0;
    }
    return 1;
}
static void diagnostic_background_end(void) {
    if (diagnostic_primary_enabled()) diagnostic_writer_release();
}

static void draw_latest_frame(uint8_t *pixels, int pitch, int surface_width, int surface_height) {
    int width;
    int height;
    int x;
    int y;
    if (pthread_mutex_trylock(&frame_mutex) != 0) return;
    if (!frame_is_fresh()) {
        pthread_mutex_unlock(&frame_mutex);
        return;
    }
    width = latest_width;
    height = latest_height;
    x = latest_x;
    y = latest_y;
    if (x + width > surface_width) width = surface_width - x;
    if (y + height > surface_height) height = surface_height - y;
    if (x >= 0 && y >= 0 && width > 0 && height > 0) {
        for (int row = 0; row < height; ++row) {
            memcpy(
                pixels + (y + row) * pitch + x * 2,
                latest_frame + row * latest_width * 2,
                (size_t)width * 2
            );
        }
        if (diagnostic_primary_active(1)) __atomic_fetch_add(&xz_kart_primary_display_proof_v1[11], 1u, __ATOMIC_RELAXED);
    }
    pthread_mutex_unlock(&frame_mutex);
}

static void draw_cached_filmstrip(uint8_t *pixels, int pitch, int surface_width, int surface_height) {
    uint16_t width;
    uint16_t height;
    uint16_t top;
    int scroll;
    struct timeval now;
    long age_ms;
    if (pthread_mutex_trylock(&frame_mutex) != 0) return;
    if (!asset_valid || !tick_valid) {
        pthread_mutex_unlock(&frame_mutex);
        return;
    }
    gettimeofday(&now, NULL);
    age_ms = (now.tv_sec - latest_tick_received_at.tv_sec) * 1000L +
             (now.tv_usec - latest_tick_received_at.tv_usec) / 1000L;
    if (age_ms < 0 || age_ms > 2500) {
        pthread_mutex_unlock(&frame_mutex);
        return;
    }
    width = asset_width;
    height = asset_height;
    top = asset_top;
    scroll = (int)(latest_scroll_px_f + scroll_velocity_px_ms * (float)age_ms + 0.5f);
    if (width <= (uint16_t)surface_width) scroll = 0;
    else if (scroll < 0) scroll = 0;
    else if (scroll > (int)width - surface_width) scroll = (int)width - surface_width;
    if (top >= (uint16_t)surface_height || height == 0) {
        pthread_mutex_unlock(&frame_mutex);
        return;
    }
    if (top + height > (uint16_t)surface_height) height = (uint16_t)surface_height - top;
    for (int row = 0; row < height; ++row) {
        int copy_width = surface_width;
        if (scroll + copy_width > width) copy_width = width - scroll;
        if (copy_width > 0) {
            memcpy(
                pixels + (top + row) * pitch,
                filmstrip_asset + (row * width + scroll) * 2,
                (size_t)copy_width * 2
            );
        }
    }
    filmstrip_draw_count += 1;
    pthread_mutex_unlock(&frame_mutex);
}

static uint16_t blend_rgb565(uint16_t from, uint16_t to, int phase256) {
    int inverse = 256 - phase256;
    int from_r = (from >> 11) & 0x1f;
    int from_g = (from >> 5) & 0x3f;
    int from_b = from & 0x1f;
    int to_r = (to >> 11) & 0x1f;
    int to_g = (to >> 5) & 0x3f;
    int to_b = to & 0x1f;
    int red = (from_r * inverse + to_r * phase256) >> 8;
    int green = (from_g * inverse + to_g * phase256) >> 8;
    int blue = (from_b * inverse + to_b * phase256) >> 8;
    return (uint16_t)((red << 11) | (green << 5) | blue);
}

static void draw_cached_preview(uint8_t *pixels, int pitch, int surface_width, int surface_height) {
    struct timeval now;
    long age_ms;
    uint16_t width;
    uint16_t height;
    uint16_t x;
    uint16_t y;
    const uint16_t *scaled_source;
    if (pthread_mutex_trylock(&frame_mutex) != 0) return;
    if (!preview_valid) {
        pthread_mutex_unlock(&frame_mutex);
        return;
    }
    gettimeofday(&now, NULL);
    age_ms = (now.tv_sec - latest_preview_received_at.tv_sec) * 1000L +
             (now.tv_usec - latest_preview_received_at.tv_usec) / 1000L;
    if (age_ms < 0 || age_ms > 1000) {
        pthread_mutex_unlock(&frame_mutex);
        return;
    }
    width = preview_width;
    height = preview_height;
    x = preview_x;
    y = preview_y;
    if (x + VJFS_PREVIEW_DEST_WIDTH > (uint16_t)surface_width ||
        y + VJFS_PREVIEW_DEST_HEIGHT > (uint16_t)surface_height) {
        pthread_mutex_unlock(&frame_mutex);
        return;
    }
    if (previous_preview_valid) {
        int phase256 = (int)((float)age_ms * 256.0f / preview_frame_interval_ms);
        int count = width * height;
        const uint16_t *previous = (const uint16_t *)previous_preview_frame;
        const uint16_t *current = (const uint16_t *)preview_frame;
        if (phase256 < 0) phase256 = 0;
        if (phase256 > 256) phase256 = 256;
        for (int index = 0; index < count; ++index) {
            blended_preview[index] = blend_rgb565(previous[index], current[index], phase256);
        }
        scaled_source = blended_preview;
    } else {
        scaled_source = (const uint16_t *)preview_frame;
    }
    for (int dest_y = 0; dest_y < VJFS_PREVIEW_DEST_HEIGHT; ++dest_y) {
        uint16_t *row = (uint16_t *)(pixels + (y + dest_y) * pitch) + x;
        const uint16_t *source = scaled_source + preview_y_map[dest_y] * width;
        for (int dest_x = 0; dest_x < VJFS_PREVIEW_DEST_WIDTH; ++dest_x) {
            row[dest_x] = source[preview_x_map[dest_x]];
        }
    }
    preview_draw_count += 1;
    pthread_mutex_unlock(&frame_mutex);
}

static unsigned update_composite_base(void) {
    unsigned patches = 0;
    if (pthread_mutex_trylock(&frame_mutex) == 0) {
        if (frame_is_fresh() && latest_sequence != composite_base_sequence) {
            int width = latest_width;
            int height = latest_height;
            int x = latest_x;
            int y = latest_y;
            if (x + width > 800) width = 800 - x;
            if (y + height > 480) height = 480 - y;
            if (x >= 0 && y >= 0 && width > 0 && height > 0) {
                for (int row = 0; row < height; ++row) {
                    memcpy(
                        composite_frame + (y + row) * 1600 + x * 2,
                        latest_frame + row * latest_width * 2,
                        (size_t)width * 2
                    );
                }
                composite_base_sequence = latest_sequence;
                patches = 1;
            }
        }
        pthread_mutex_unlock(&frame_mutex);
    }
    return patches;
}

static void draw_composite_frame(uint8_t *output) {
    memcpy(output, composite_frame, sizeof(composite_frame));
    if (!latest_exclusive) {
        draw_cached_preview(output, 1600, 800, 480);
        draw_cached_filmstrip(output, 1600, 800, 480);
    }
}

/* ---- vertical blank ----
 * The i.MX framebuffer driver answers MXCFB_WAIT_FOR_VSYNC (FBIO_WAITFORVSYNC) by sleeping until the
 * display's next vertical blank and fails with a timeout when none comes. A helper thread sits in that
 * call and publishes each blank; the presenter wakes on it. The helper proves the cadence before the
 * presenter trusts it (30 intervals of 12-22 ms in a row), gives up on errors or on a call that returns
 * without waiting, and the presenter falls back to a drift-free 16.667 ms timer whenever no blank
 * arrives within 40 ms. XZ_PRESENT_VSYNC=0 keeps the timer only. */
static pthread_mutex_t vsync_mutex = XZ_MUTEX_INITIALIZER;
static pthread_cond_t vsync_cond = PTHREAD_COND_INITIALIZER;
static volatile uint32_t vsync_sequence;
static uint64_t vsync_last_mono_us; /* diagnostic event observation, not hardware scanout time */
static uint64_t vsync_last_us, vsync_period_us = 16240u; /* under vsync_mutex; period: moving average */
static uint32_t vsync_period_q8 = 16240u << 8;           /* under vsync_mutex; Q8 sub-microsecond period */
static uint64_t timer_next_us;                           /* presenter thread: the timer's next tick */

static uint64_t monotonic_us(void) {
    struct timeval now;
    gettimeofday(&now, NULL);
    return (uint64_t)now.tv_sec * 1000000u + (uint64_t)now.tv_usec;
}

/* The presenter and its vsync waiter start on the I/O core at FIFO 20/21. Beside the stock interface thread
 * (XZ_DISPLAY_CPU=1 XZ_DISPLAY_PRIORITY=26) they missed a third as many refreshes in live tests, but as the
 * boot default that placement starved the helpers they create and the unit froze within fifteen minutes, so
 * it stays an explicit experiment. The opt-in pipeline keeps its own placement. Core 3 belongs to audio. */
static void display_home(int *cpu, int *priority) {
    const char *pipeline = getenv("XZ_DISPLAY_PIPELINE");
    /* Core 1, above the stock interface thread (RR 24), whose hidden frames are paced below. Core 2 belongs to
     * the stock file reader and the DECK 3/4 audio threads, which outrank the display and preempted it about
     * 100 times a second: 3 to 17 missed refreshes per 30 s there against 0 here with two decks. */
    *cpu = 1; *priority = 26;
    if (pipeline && !strcmp(pipeline, "1")) { *cpu = 2; *priority = 20; return; }
    const char *core = getenv("XZ_DISPLAY_CPU"), *level = getenv("XZ_DISPLAY_PRIORITY");
    if (core && core[0] >= '0' && core[0] <= '2' && !core[1]) *cpu = core[0] - '0';
    if (level) { long value = strtol(level, NULL, 10); if (value >= 1 && value <= 40) *priority = (int)value; }
}
/* ---- the display threads rest while stock publishes CLASSIC ----
 * With no overlay up (no MODERN, MODS, game or VJ picture) the presenter shows nothing and nobody asks when the next
 * blank is, yet until 2026-12-26 both threads ran for every blank there, above the stock interface thread (RR 24) on
 * its own core: the waiter (FIFO 27) woke twice and sat in the vsync ioctl for the last 4 ms before every blank, the
 * presenter (FIFO 26) woke once. The kernel holds the framebuffer's lock for that whole ioctl, so a stock flip that
 * needs the lock in those 4 ms (a quarter of the time) slept until the blank, and one that then waits for a blank
 * itself had just missed it and slept a whole refresh more. A CLASSIC frame has several flips; the unmodded player
 * has no such neighbour.
 *  - After XZ_DISPLAY_REST_AFTER_MS without an overlay the presenter parks the waiter outside the ioctl (xz_wake.h;
 *    no condition variable) and only looks every XZ_DISPLAY_REST_POLL_US whether an overlay is up.
 *  - An overlay ends the rest: the waiter goes straight into the ioctl and the presenter waits for the first blank it
 *    reports. Opening MODS or MODERN from CLASSIC starts at most one poll later than it did; from the first blank on
 *    everything is as before. The proven cadence and its period are kept, the old blank is forgotten, so nothing
 *    counts the rest as missed blanks or runs a timeline across it.
 * Not before the cadence is proven at boot, and not while the opt-in pipeline runs. */
#ifndef XZ_DISPLAY_REST_AFTER_MS
#define XZ_DISPLAY_REST_AFTER_MS 500u
#endif
#ifndef XZ_DISPLAY_REST_POLL_US
#define XZ_DISPLAY_REST_POLL_US 33000u
#endif
static uint32_t display_idle_ms;             /* presenter only: when it last saw an overlay go, 0 while one is up */
static struct xz_wake display_wake;          /* the presenter ends the rest: the waiter may enter the ioctl again */
/* The waiter, between blanks: 1 when it was parked, so what it remembers of the last blank is void. */
static int vsync_waiter_rests(void) {
    if (!__atomic_load_n(&display_rest, __ATOMIC_ACQUIRE)) return 0;
    pthread_mutex_lock(&vsync_mutex);
    vsync_last_us = vsync_last_mono_us = 0; /* no timeline: xz_receiver_next_present_us_v1 answers 0 */
    pthread_mutex_unlock(&vsync_mutex);
    for (;;) {
        uint32_t ticket = xz_wake_ticket(&display_wake);
        if (!__atomic_load_n(&display_rest, __ATOMIC_ACQUIRE)) break;
        xz_wake_wait(&display_wake, ticket, 1000);
    }
    return 1;
}
/* The presenter, after each look at the overlay in its loop. */
static void display_rest_note(int overlay, uint32_t now_ms, int busy) {
    if (!xz_display_threads_quiesce(overlay, busy)) { display_idle_ms = 0; return; }
    if (!display_idle_ms) { display_idle_ms = now_ms ? now_ms : 1u; return; }
    if ((uint32_t)(now_ms - display_idle_ms) < XZ_DISPLAY_REST_AFTER_MS ||
        __atomic_load_n(&vsync_state, __ATOMIC_ACQUIRE) == VSYNC_PROBING) return;
    __atomic_store_n(&display_rest, 1u, __ATOMIC_RELEASE);
}
/* How long before the expected blank the waiter enters the ioctl (and takes the framebuffer lock). */
#define XZ_VSYNC_LOCK_WINDOW_US 4000u
static void *vsync_waiter(void *argument) {
    int fd = (int)(intptr_t)argument;
    vsync_fb_fd = fd;
    syscall(SYS_prctl, PR_SET_NAME, "xz-vsync", 0, 0, 0);
    int good = 0, failures = 0, instant = 0;
    uint64_t last = 0, last_mono = 0;
    {
        int home_cpu, home_priority;
        display_home(&home_cpu, &home_priority);
        struct sched_param scheduling = { .sched_priority = home_priority + 1 };
        cpu_set_t affinity;
        CPU_ZERO(&affinity);
        CPU_SET(home_cpu, &affinity);
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &scheduling);
        pthread_setaffinity_np(pthread_self(), sizeof(affinity), &affinity);
    }
    for (;;) {
        uint32_t requested=__atomic_load_n(&dp_waiter_requested,__ATOMIC_ACQUIRE);
        if(requested!=__atomic_load_n(&dp_waiter_applied,__ATOMIC_ACQUIRE)){
            __atomic_store_n(&dp_waiter_applied,dp_set_cpu(requested)?requested:UINT32_MAX,__ATOMIC_RELEASE);
        }
        if (vsync_waiter_rests()) { last = last_mono = 0; instant = 0; }
        /* The kernel holds the framebuffer's lock for the whole of this ioctl. Sitting in it back to back kept
         * the lock about 97% of the time, and this thread took it again before a waiter could run: a stock
         * flip from the interface thread (same core, lower priority) then never got it. Seen on the unit: one
         * real flip during start-up and the stock interface thread stayed in lock_fb_info for good (no
         * interface, no owner tick), and the screen server's open of /dev/fb0 never returned. So stay out of
         * the ioctl until shortly before the next blank is due: the lock is free for most of every frame, and
         * the blank is still observed by the ioctl itself, so its timing is unchanged. A late wake-up only
         * costs one observation; the presenter's timer covers it. */
        uint64_t m_pre_sleep = xz_pt_mono();
        uint32_t rest_asked = 0;
        if (last) {
            pthread_mutex_lock(&vsync_mutex);
            uint64_t period = vsync_period_us;
            pthread_mutex_unlock(&vsync_mutex);
            uint64_t due = last + period, at_us = monotonic_us();
            if (period >= 12000u && period <= 22000u && at_us >= last && at_us + XZ_VSYNC_LOCK_WINDOW_US < due) {
                uint64_t rest = due - XZ_VSYNC_LOCK_WINDOW_US - at_us;
                rest_asked = (uint32_t)rest;
                struct timespec pause = { 0, (long)rest * 1000L };
                if (nanosleep(&pause, NULL) < 0 && errno == EINTR)
                    __atomic_add_fetch(&xz_vsync_diag_v1[9], 1u, __ATOMIC_RELAXED);
            }
        }
        uint64_t m_post_sleep = xz_pt_mono();
        uint32_t zero = 0;
        int result = ioctl(fd, MXCFB_WAIT_FOR_VSYNC, &zero);
        int saved_errno = result < 0 ? errno : 0;
        uint64_t now = monotonic_us();
        uint64_t m_post_ioctl = xz_pt_mono();
        uint64_t observed_mono = (__atomic_load_n(&dp_render_owned,__ATOMIC_ACQUIRE)||__atomic_load_n(&xz_present_timing_control_v1[2], __ATOMIC_ACQUIRE)) ? m_post_ioctl : 0;
        if (last_mono && m_post_ioctl >= last_mono) {
            uint32_t pre_s = (uint32_t)(m_pre_sleep >= last_mono ? m_pre_sleep - last_mono : 0);
            uint32_t post_s = (uint32_t)(m_post_sleep >= last_mono ? m_post_sleep - last_mono : 0);
            uint32_t post_i = (uint32_t)(m_post_ioctl - last_mono);
            uint32_t sleep_dur = (uint32_t)(m_post_sleep >= m_pre_sleep ? m_post_sleep - m_pre_sleep : 0);
            uint32_t ioctl_dur = (uint32_t)(m_post_ioctl >= m_post_sleep ? m_post_ioctl - m_post_sleep : 0);
            if (sleep_dur > xz_vsync_diag_v1[12]) xz_vsync_diag_v1[12] = sleep_dur;
            if (ioctl_dur > xz_vsync_diag_v1[13]) xz_vsync_diag_v1[13] = ioctl_dur;
            if (post_i > xz_vsync_diag_v1[14]) xz_vsync_diag_v1[14] = post_i;
            if (result < 0 || post_i >= 20000u) {
                if (post_i >= 20000u) xz_vsync_diag_v1[5]++;
                if (post_i >= 40000u) xz_vsync_diag_v1[6]++;
                uint32_t slot = xz_vsync_diag_v1[15]++ % XZ_VD_CAP;
                uint32_t *e = xz_vsync_diag_v1 + XZ_VD_HDR + slot * XZ_VD_WORDS;
                e[0] = (uint32_t)last_mono; e[1] = pre_s; e[2] = post_s; e[3] = post_i;
                e[4] = rest_asked; e[5] = (uint32_t)result; e[6] = (uint32_t)saved_errno;
                e[7] = __atomic_load_n(&xz_vsync_diag_v1[11], __ATOMIC_RELAXED);
            }
        }
        if (result < 0) {
            if (saved_errno == EINTR) { xz_vsync_diag_v1[7]++; continue; }
            xz_vsync_diag_v1[8]++;
            if (++failures >= 5) break;
            good = 0;
            last = 0;
            last_mono = 0;
            continue;
        }
        xz_vsync_diag_v1[4]++;
        last_mono = m_post_ioctl;
        failures = 0;
        if (last) {
            uint64_t interval = now - last;
            if (interval < 4000u) {
                /* A call that does not wait would spin; three in a row end the helper. */
                if (++instant >= 3) break;
            } else {
                instant = 0;
                if (interval >= 12000u && interval <= 22000u) {
                    if (good < 30 && ++good == 30) {
                        __atomic_store_n(&vsync_state, VSYNC_LOCKED, __ATOMIC_RELEASE);
                        log_line("PRESENTER_VSYNC_LOCKED");
                    }
                }
            }
        }
        pthread_mutex_lock(&vsync_mutex);
        if (last && now >= last) {
            vsync_period_q8 = xz_vsync_period_step_q8(vsync_period_q8, now - last);
            vsync_period_us = xz_vsync_period_from_q8(vsync_period_q8);
            xz_vsync_diag_v1[19] = vsync_period_q8;
        }
        vsync_last_us = now;
        vsync_last_mono_us = observed_mono;
        last = now;
        __atomic_add_fetch(&vsync_sequence, 1u, __ATOMIC_RELEASE);
        vsync_count += 1;
        pthread_cond_broadcast(&vsync_cond);
        pthread_mutex_unlock(&vsync_mutex);
    }
    __atomic_store_n(&vsync_state, VSYNC_UNAVAILABLE, __ATOMIC_RELEASE);
    log_line("PRESENTER_VSYNC_UNAVAILABLE timer pacing");
    return NULL;
}

static void vsync_start(int fd) {
    const char *setting = getenv("XZ_PRESENT_VSYNC");
    pthread_t thread;
    if (setting && strcmp(setting, "0") == 0) {
        log_line("PRESENTER_VSYNC_DISABLED");
        return;
    }
    __atomic_store_n(&vsync_state, VSYNC_PROBING, __ATOMIC_RELEASE);
    if (xz_display_thread_create(&thread, vsync_waiter, (void *)(intptr_t)fd) == 0) pthread_detach(thread);
    else __atomic_store_n(&vsync_state, VSYNC_UNAVAILABLE, __ATOMIC_RELEASE);
}

/* Export for the mods: when the frame being rendered now will be shown (the presenter copies it at the
 * next blank), in gettimeofday microseconds. 0 while the presenter has no timeline yet. */
__attribute__((visibility("default"))) uint64_t xz_receiver_next_present_us_v1(void) {
    if(dp_render_request.token)return dp_render_request.target_wall_us;
    uint64_t query_begin = xz_pt_capture ? xz_pt_mono() : 0;
    uint32_t target_sequence = 0, target_period = 0;
    uint64_t now = monotonic_us(), at = 0;
    if (__atomic_load_n(&vsync_state, __ATOMIC_ACQUIRE) == VSYNC_LOCKED) {
        pthread_mutex_lock(&vsync_mutex);
        uint64_t period = vsync_period_us ? vsync_period_us : 16240u;
        at = vsync_last_us;
        target_sequence = vsync_sequence; target_period = (uint32_t)period;
        pthread_mutex_unlock(&vsync_mutex);
        at = xz_next_present_project(at, now, period, &target_sequence);
    } else {
        at = timer_next_us;
        if (at && at < now) at = now;
    }
    xz_pt_target_query(at, now, query_begin, target_sequence, target_period);
    return at;
}
/* Returns at the next vertical blank when the blank is proven, else on a fixed 60 Hz timeline that
 * does not drift with the work done in each tick. */
static uint32_t presenter_admitted_sequence; /* the blank this thread last returned for; presenter only */
static uint64_t presenter_last_blank_us;     /* presenter only: wall timestamp of last presented logical blank */
static uint64_t presenter_last_blank_mono_us;/* presenter only: mono timestamp of last presented logical blank */
static uint32_t presenter_flywheel_run;      /* presenter only: consecutive missed-IRQ flywheel bridges */
static int dp_state;
/* The presenter at rest: 1 while no overlay is up, after one poll's sleep. When one is, the waiter runs again and the
 * presenter keeps no blank from before the rest: the next one it returns for is the first the waiter reports. */
static int display_resting(void) {
    if (!__atomic_load_n(&display_rest, __ATOMIC_ACQUIRE)) return 0;
    usleep(XZ_DISPLAY_REST_POLL_US);
    display_rest_polls += 1;
    if (!overlay_is_active()) return 1;
    presenter_last_blank_us = presenter_last_blank_mono_us = 0;
    presenter_flywheel_run = 0;
    presenter_admitted_sequence = __atomic_load_n(&vsync_sequence, __ATOMIC_ACQUIRE);
    display_idle_ms = 0;
    __atomic_store_n(&display_rest, 0u, __ATOMIC_RELEASE);
    xz_wake_set(&display_wake);
    return 0;
}
static void presenter_wait(uint64_t *deadline_us) {
    dp_blank.valid=0;
    xz_pt_wait_entry();
    if (__atomic_load_n(&vsync_state, __ATOMIC_ACQUIRE) == VSYNC_LOCKED) {
        uint32_t seen;
        struct timeval now;
        struct timespec until;
        int woke = 0;
        pthread_mutex_lock(&vsync_mutex);
        seen = vsync_sequence;
        uint64_t period = vsync_period_us >= 12000u && vsync_period_us <= 22000u ? vsync_period_us : 16240u;
        uint32_t late_limit = dp_state ? 0u : __atomic_load_n(&present_late_limit_us, __ATOMIC_ACQUIRE);
        uint64_t now_us = monotonic_us();
        /* If a hardware IRQ arrived late for the same refresh the flywheel already presented (< period/2
         * after presenter_last_blank_us), absorb its sequence and re-anchor phase without presenting twice. */
        if (seen != presenter_admitted_sequence && presenter_flywheel_run && vsync_last_us &&
            xz_vsync_blank_already_presented(vsync_last_us, presenter_last_blank_us, period)) {
            presenter_admitted_sequence = seen;
            presenter_last_blank_us = vsync_last_us;
            presenter_last_blank_mono_us = vsync_last_mono_us;
            presenter_flywheel_run = 0;
            __atomic_add_fetch(&xz_vsync_diag_v1[17], 1u, __ATOMIC_RELAXED);
        }
        /* Both readings come from monotonic_us(), which is gettimeofday here. vsync_last_mono_us is another
         * clock and is zero unless tracing, so it cannot date the blank. A wall-clock step only skips one admission. */
        uint64_t blank_age = now_us - vsync_last_us;
        if (seen != presenter_admitted_sequence && vsync_last_us && xz_present_admit_late(blank_age, late_limit)) {
            /* This blank has not been presented and the beam is still near the top of the panel. */
            xz_pt_wait_register(seen - 1u, vsync_last_us, vsync_last_mono_us, (uint32_t)period);
            presenter_admitted_sequence = seen;
            presenter_last_blank_us = vsync_last_us;
            presenter_last_blank_mono_us = vsync_last_mono_us;
            presenter_flywheel_run = 0;
            dp_blank.tick=seen;dp_blank.period=(uint32_t)period;dp_blank.wall=vsync_last_us;dp_blank.mono=vsync_last_mono_us;dp_blank.valid=1;
            xz_pt_wait_observed(seen, vsync_last_us, vsync_last_mono_us, 1);
            pthread_mutex_unlock(&vsync_mutex);
            present_late_admitted += 1;
            if (blank_age > present_late_admit_max_us) present_late_admit_max_us = (uint32_t)blank_age;
            *deadline_us = vsync_last_us + period;
            xz_pt_wait_exit(0);
            return;
        }
        if ((!presenter_flywheel_run || seen != presenter_admitted_sequence) && vsync_last_us) {
            presenter_admitted_sequence = seen;
            presenter_last_blank_us = vsync_last_us;
            presenter_last_blank_mono_us = vsync_last_mono_us;
            presenter_flywheel_run = 0;
        }
        int flywheel_ok = !dp_state && presenter_last_blank_us && presenter_flywheel_run < XZ_VSYNC_FLYWHEEL_MAX;
        int flywheel_admit_now = 0;
        uint64_t expected_blank_us = flywheel_ok
            ? xz_vsync_flywheel_plan(presenter_last_blank_us, period, now_us, late_limit, XZ_VSYNC_FLYWHEEL_GRACE_US, &flywheel_admit_now)
            : 0u;
        xz_pt_wait_register(seen, presenter_last_blank_us ? presenter_last_blank_us : vsync_last_us,
                            presenter_last_blank_mono_us ? presenter_last_blank_mono_us : vsync_last_mono_us, (uint32_t)period);
        if (flywheel_admit_now && expected_blank_us) {
            uint64_t step_blanks = (expected_blank_us - presenter_last_blank_us + period / 2u) / period;
            presenter_last_blank_us = expected_blank_us;
            if (presenter_last_blank_mono_us) presenter_last_blank_mono_us += step_blanks * period;
            presenter_flywheel_run++;
            __atomic_add_fetch(&xz_vsync_diag_v1[16], 1u, __ATOMIC_RELAXED);
            if (presenter_flywheel_run > xz_vsync_diag_v1[18]) xz_vsync_diag_v1[18] = presenter_flywheel_run;
            uint64_t obs_mono = presenter_last_blank_mono_us;
            if (!obs_mono) {
                uint64_t m = xz_pt_mono(), lag = now_us > expected_blank_us ? now_us - expected_blank_us : 0u;
                obs_mono = m > lag ? m - lag : m;
            }
            xz_pt_wait_observed(seen, expected_blank_us, obs_mono, 1);
            pthread_mutex_unlock(&vsync_mutex);
            present_timer_ticks += 1;
            *deadline_us = expected_blank_us + period;
            timer_next_us = *deadline_us;
            xz_pt_wait_exit(1);
            return;
        }
        if (expected_blank_us) {
            uint64_t wake_us = expected_blank_us + XZ_VSYNC_FLYWHEEL_GRACE_US;
            until.tv_sec = (time_t)(wake_us / 1000000u);
            until.tv_nsec = (long)(wake_us % 1000000u) * 1000L;
        } else {
            gettimeofday(&now, NULL);
            long ns = now.tv_usec * 1000L + 55000000L;
            until.tv_sec = now.tv_sec + ns / 1000000000L;
            until.tv_nsec = ns % 1000000000L;
        }
        while (vsync_sequence == seen) {
            if (pthread_cond_timedwait(&vsync_cond, &vsync_mutex, &until) != 0) break;
        }
        woke = vsync_sequence != seen;
        if (woke) {
            presenter_admitted_sequence = vsync_sequence;
            presenter_last_blank_us = vsync_last_us;
            presenter_last_blank_mono_us = vsync_last_mono_us;
            presenter_flywheel_run = 0;
            dp_blank.tick=vsync_sequence;dp_blank.period=(uint32_t)vsync_period_us;dp_blank.wall=vsync_last_us;dp_blank.mono=vsync_last_mono_us;dp_blank.valid=1;
            xz_pt_wait_observed(vsync_sequence, vsync_last_us, vsync_last_mono_us, 1);
            pthread_mutex_unlock(&vsync_mutex);
            *deadline_us = vsync_last_us + period;
            xz_pt_wait_exit(0);
            return;
        }
        if (expected_blank_us) {
            /* Hardware IRQ missed: bridge this blank tear-free at expected_blank + 450 us (inside 1392 us blanking). */
            uint64_t step_blanks = (expected_blank_us - presenter_last_blank_us + period / 2u) / period;
            presenter_last_blank_us = expected_blank_us;
            if (presenter_last_blank_mono_us) presenter_last_blank_mono_us += step_blanks * period;
            presenter_flywheel_run++;
            __atomic_add_fetch(&xz_vsync_diag_v1[16], 1u, __ATOMIC_RELAXED);
            if (presenter_flywheel_run > xz_vsync_diag_v1[18]) xz_vsync_diag_v1[18] = presenter_flywheel_run;
            uint64_t obs_mono = presenter_last_blank_mono_us;
            if (!obs_mono) {
                uint64_t nw = monotonic_us(), m = xz_pt_mono(), lag = nw > expected_blank_us ? nw - expected_blank_us : 0u;
                obs_mono = m > lag ? m - lag : m;
            }
            xz_pt_wait_observed(seen, expected_blank_us, obs_mono, 1);
            pthread_mutex_unlock(&vsync_mutex);
            present_timer_ticks += 1;
            *deadline_us = expected_blank_us + period;
            timer_next_us = *deadline_us;
            xz_pt_wait_exit(1);
            return;
        }
        xz_pt_wait_observed(vsync_sequence, vsync_last_us, vsync_last_mono_us, 0);
        pthread_mutex_unlock(&vsync_mutex);
        /* Flywheel capped (> 12 consecutive missed IRQs) or dp_state: do not sleep an extra 16.67 ms on top. */
        present_timer_ticks += 1;
        *deadline_us = monotonic_us() + 16667u;
        timer_next_us = *deadline_us;
        xz_pt_wait_exit(1);
        return;
    }
    present_timer_ticks += 1;
    uint64_t now = monotonic_us();
    /* Resynchronise after an overrun, and after a wall-clock step in either direction. */
    if (!*deadline_us || now > *deadline_us + 16667u || *deadline_us > now + 2u * 16667u) *deadline_us = now;
    *deadline_us += 16667u;
    timer_next_us = *deadline_us;
    if (*deadline_us > now) usleep((useconds_t)(*deadline_us - now));
    xz_pt_wait_exit(1);
}

static inline void dp_set_state(int s) {
    dp_state = s;
    __atomic_store_n(&dp_state_atomic, (uint32_t)s, __ATOMIC_RELEASE);
}

#include "xz_display_pipeline_worker.h"
#include "xz_pipeline_timing.h"
#include "xz_display_pipeline_consumer.h"

static void *framebuffer_presenter(void *unused) {
    int fd;
    struct fb_fix_screeninfo fix;
    struct fb_var_screeninfo var;
    uint8_t *mapping;
    size_t mapping_length;
    (void)unused;
    syscall(SYS_prctl, PR_SET_NAME, "xz-present", 0, 0, 0);
    {
        int home_cpu, home_priority;
        display_home(&home_cpu, &home_priority);
        struct sched_param scheduling = { .sched_priority = home_priority };
        cpu_set_t affinity;
        int priority_ok = pthread_setschedparam(pthread_self(), SCHED_FIFO, &scheduling) == 0;
        CPU_ZERO(&affinity);
        CPU_SET(home_cpu, &affinity);
        int affinity_ok = pthread_setaffinity_np(pthread_self(), sizeof(affinity), &affinity) == 0;
        char placed[80];
        snprintf(placed, sizeof placed, "FRAMEBUFFER_PRESENTER_RT priority=%d cpu=%d", home_priority, home_cpu);
        if (priority_ok && affinity_ok) log_line(placed);
        else log_line("FRAMEBUFFER_PRESENTER_RT unavailable");
    }
    fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0 || ioctl(fd, FBIOGET_FSCREENINFO, &fix) < 0 || ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0) {
        if (fd >= 0) close(fd);
        log_line("ERROR framebuffer presenter setup failed");
        return NULL;
    }
    if (var.bits_per_pixel != 16 || var.xres < 800 || var.yres < 480 ||
        var.yres_virtual < 480 || fix.line_length < 1600 ||
        fix.smem_len < (uint32_t)fix.line_length * 480u) {
        close(fd);
        log_line("ERROR framebuffer presenter incompatible mode");
        return NULL;
    }
    mapping_length = fix.smem_len;
    mapping = mmap(NULL, mapping_length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        close(fd);
        log_line("ERROR framebuffer presenter mmap failed");
        return NULL;
    }
    uint8_t *scanout = mapping;
    if ((uint64_t)var.xoffset * 2u + 1600u <= (uint64_t)fix.line_length &&
        ((uint64_t)var.yoffset + 480u) * (uint64_t)fix.line_length <= (uint64_t)fix.smem_len) {
        scanout = mapping + (size_t)var.yoffset * (size_t)fix.line_length + (size_t)var.xoffset * 2u;
    }
    int was_overlay = 0;
    uint32_t seen_pan_epoch = __atomic_load_n(&vsync_fb_pan_epoch, __ATOMIC_ACQUIRE);
    log_line("FRAMEBUFFER_BG_SCANOUT_PRESENTER_STARTED target_hz=60 mode=800x480x1");
    __atomic_store_n(&overlay_file_enabled, access("/tmp/xz_overlay_enabled", F_OK) == 0, __ATOMIC_RELEASE);
    if (xz_frame_copy_initialize()) log_line("FRAME_COPY_LIBC_READY aligned RGB565 buffer");
    if (!xz_display_reports_start(write_display_report, display_report_tick)) log_line("DISPLAY_REPORT_WORKER_UNAVAILABLE reports will be dropped");
    dp_start();
    vsync_start(fd);
    /* Present, then prepare. Each tick copies the frame prepared on the previous tick into scanout right
     * after the vertical blank (the copy outruns the beam, so it never tears), then composes and renders
     * the next frame, which has until the next blank to finish. A frame's render time therefore never
     * moves its present instant, and the renderer's clock is a fixed one-period ahead of what is shown. */
    const uint8_t *prepared = NULL;
    uint64_t deadline_us = 0;
    uint32_t presented_sequence = 0;
    uint64_t copy_total = 0, compose_total = 0, render_total = 0;
    uint64_t copy_max = 0, compose_max = 0, render_max = 0;
    uint64_t prepare_total = 0, prepare_max = 0, raw_total = 0, raw_max = 0;
    unsigned budget_samples = 0, copy_samples = 0, compose_samples = 0, render_attempts = 0, raw_patches = 0;
    for (;;) {
        if (!dp_state && __atomic_load_n(&display_rest, __ATOMIC_ACQUIRE)) {
            was_overlay = 0;
            prepared = NULL;
            deadline_us = 0;
            xz_pt_cancel();
            write_runtime_stats_if_due();
        }
        if (!dp_state && display_resting()) { presented_sequence = 0; continue; }
        if(dp_state){xz_pt_enabled=0;xz_pt_capture=0;xz_pt_cancel();__atomic_store_n(&xz_present_timing_control_v1[2],0u,__ATOMIC_RELEASE);}
        else xz_pt_begin();
        presenter_wait(&deadline_us);
        int overlay_enabled = overlay_is_active();
        display_rest_note(overlay_enabled, wallclock_ms(), dp_state || xz_dp_load(&dp_waiter_requested) != xz_dp_load(&dp_waiter_applied));
        if (!overlay_enabled) {
            was_overlay = 0;
        } else {
            uint32_t pan_epoch = __atomic_load_n(&vsync_fb_pan_epoch, __ATOMIC_ACQUIRE);
            if (!was_overlay || pan_epoch != seen_pan_epoch) {
                struct fb_var_screeninfo cur_var;
                int vrc = original_ioctl ? original_ioctl(fd, FBIOGET_VSCREENINFO, &cur_var)
                                         : ioctl(fd, FBIOGET_VSCREENINFO, &cur_var);
                if (vrc == 0) {
                    var = cur_var;
                    if ((uint64_t)var.xoffset * 2u + 1600u <= (uint64_t)fix.line_length &&
                        ((uint64_t)var.yoffset + 480u) * (uint64_t)fix.line_length <= (uint64_t)fix.smem_len)
                        scanout = mapping + (size_t)var.yoffset * (size_t)fix.line_length + (size_t)var.xoffset * 2u;
                    else
                        scanout = mapping;
                }
                seen_pan_epoch = pan_epoch;
                was_overlay = 1;
            }
        }
        if(dp_state){
            prepared=NULL;
            if(dp_state==1)dp_consume(scanout,fix.line_length,overlay_enabled,&presented_sequence);
            if(dp_state==2)dp_drain();
            write_runtime_stats_if_due();
            continue;
        }
        if (xz_pt_enabled && overlay_enabled) xz_pt_row[4] |= PT_OVERLAY;
        if (overlay_enabled && diagnostic_background_begin(overlay_enabled)) {
            if (xz_pt_enabled) xz_pt_row[4] |= PT_BACKGROUND;
            if (!prepared) present_skipped += 1;
            if (prepared) {
                uint32_t sequence = __atomic_load_n(&vsync_sequence, __ATOMIC_ACQUIRE);
                if (presented_sequence && __atomic_load_n(&vsync_state, __ATOMIC_ACQUIRE) == VSYNC_LOCKED &&
                    sequence - presented_sequence > 1u && sequence - presented_sequence < 120u)
                    present_missed_vsync += sequence - presented_sequence - 1u;
                presented_sequence = sequence;
                struct timeval started;
                gettimeofday(&started, NULL);
                if (last_present_started.tv_sec != 0) {
                    float interval_ms = (float)((started.tv_sec - last_present_started.tv_sec) * 1000L) +
                                        (float)(started.tv_usec - last_present_started.tv_usec) / 1000.0f;
                    if (interval_ms >= 0.0f && interval_ms < 1000.0f) {
                        if (present_interval_min_ms == 0.0f || interval_ms < present_interval_min_ms) present_interval_min_ms = interval_ms;
                        if (interval_ms > present_interval_max_ms) present_interval_max_ms = interval_ms;
                        if (interval_ms > 20.0f) present_late_count += 1;
                        present_hist[interval_ms < 14.0f ? 0 : interval_ms < 18.0f ? 1 : interval_ms < 26.0f ? 2 : interval_ms < 34.0f ? 3 : 4] += 1;
                    }
                }
                last_present_started = started;
                xz_pt_copy_begin(sequence, fix.line_length == 1600u);
                uint64_t copy_start = monotonic_us();
                xz_frame_copy_present(scanout, fix.line_length, prepared);
                __atomic_store_n(&classic_front_stale, 1u, __ATOMIC_RELEASE);
                uint64_t copy_us = monotonic_us() - copy_start;
                xz_pt_copy_end();
                copy_total += copy_us; copy_samples++;
                if (copy_us > copy_max) copy_max = copy_us;
                framebuffer_present_count += 1;
                if(dp_blank.valid&&__atomic_load_n(&vsync_state,__ATOMIC_ACQUIRE)==VSYNC_LOCKED&&dp_activate()){
                    prepared=NULL;dp_notify(dp_blank.tick,dp_blank.wall+dp_blank.period);
                    diagnostic_background_end();xz_pt_publish(__atomic_load_n(&vsync_sequence,__ATOMIC_ACQUIRE));continue;
                }
                if(dp_state){prepared=NULL;diagnostic_background_end();xz_pt_publish(__atomic_load_n(&vsync_sequence,__ATOMIC_ACQUIRE));continue;}
            }
            struct preparation_budget preparation = {0};
            xz_pt_prepare_begin();
            uint64_t stage_start = monotonic_us();
            prepared = composite_for_present(&preparation, NULL);
            uint64_t prepare_us = monotonic_us() - stage_start;
            xz_pt_prepare_end(prepared != NULL, __atomic_load_n(&vsync_sequence, __ATOMIC_ACQUIRE));
            /* render_* remains wrapper-inclusive, excluding measured raw update and output composition.
             * samples counts preparations; compose_samples and render_attempts count work. */
            uint64_t compose_us = preparation.raw_us + preparation.compose_us;
            uint64_t render_us = prepare_us >= compose_us ? prepare_us - compose_us : 0;
            raw_total += preparation.raw_us;
            raw_patches += preparation.raw_patches;
            if (preparation.raw_us > raw_max) raw_max = preparation.raw_us;
            compose_total += preparation.compose_us;
            compose_samples += preparation.compose_calls;
            render_attempts += preparation.render_calls;
            render_total += render_us;
            prepare_total += prepare_us;
            if (preparation.compose_us > compose_max) compose_max = preparation.compose_us;
            if (render_us > render_max) render_max = render_us;
            if (prepare_us > prepare_max) prepare_max = prepare_us;
            if (++budget_samples == 120u) {
                char budget_line[768];
                snprintf(budget_line,sizeof budget_line,"PRESENT_BUDGET samples=120 copy_samples=%u copy_total_us=%llu copy_max_us=%llu compose_total_us=%llu compose_max_us=%llu render_total_us=%llu render_max_us=%llu compose_samples=%u render_attempts=%u prepare_total_us=%llu prepare_max_us=%llu raw_total_us=%llu raw_max_us=%llu raw_patches=%u",
                         copy_samples, (unsigned long long)copy_total, (unsigned long long)copy_max,
                         (unsigned long long)compose_total, (unsigned long long)compose_max,
                         (unsigned long long)render_total, (unsigned long long)render_max,
                         compose_samples, render_attempts, (unsigned long long)prepare_total, (unsigned long long)prepare_max,
                         (unsigned long long)raw_total, (unsigned long long)raw_max, raw_patches);
                if (!xz_display_report_submit(0u, budget_line, strlen(budget_line))) log_line(budget_line);
                budget_samples = copy_samples = compose_samples = render_attempts = raw_patches = 0;
                copy_total = compose_total = render_total = 0;
                copy_max = compose_max = render_max = 0;
                prepare_total = prepare_max = raw_total = raw_max = 0;
            }
            write_runtime_stats_if_due();
            diagnostic_background_end();
        } else {
            prepared = NULL;
            xz_pt_cancel();
        }
        xz_pt_publish(__atomic_load_n(&vsync_sequence, __ATOMIC_ACQUIRE));
    }
    munmap(mapping, mapping_length);
    close(fd);
    return NULL;
}

static void draw_probe_overlay(IDirectFBSurface *surface) {
    int width = 0;
    int height = 0;
    int pitch = 0;
    void *pixels = NULL;
    DFBSurfacePixelFormat format = DSPF_UNKNOWN;
    const int top = 176;
    const int overlay_height = 120;
    const uint16_t probe_color = (63u << 5) | 31u;  // cyan, visually distinct from XZ amber

    if (!overlay_is_active()) return;
    if (surface->GetSize(surface, &width, &height) != DFB_OK) return;
    if (diagnostic_primary_active(1)) {
        __atomic_fetch_add(&xz_kart_primary_display_proof_v1[2], 1u, __ATOMIC_RELAXED);
        xz_kart_primary_display_proof_v1[6] = (uint32_t)width;
        xz_kart_primary_display_proof_v1[7] = (uint32_t)height;
    }
    if (surface->GetPixelFormat(surface, &format) != DFB_OK) return;
    if (diagnostic_primary_active(1)) xz_kart_primary_display_proof_v1[8] = (uint32_t)format;
    if (format != DSPF_RGB16) return;
    if (width < 16 || height < top + overlay_height) return;
    if (surface->Lock(surface, DSLF_WRITE, &pixels, &pitch) != DFB_OK || !pixels) return;

    if (diagnostic_primary_active(1)) xz_kart_primary_display_proof_v1[9] = (uint32_t)pitch;
    draw_latest_frame((uint8_t *)pixels, pitch, width, height);
    if (!latest_exclusive) {
        draw_cached_preview((uint8_t *)pixels, pitch, width, height);
        draw_cached_filmstrip((uint8_t *)pixels, pitch, width, height);
    }

    if (access("/tmp/xz_overlay_enabled", F_OK) == 0) {
        for (int y = 0; y < overlay_height; ++y) {
            uint16_t *row = (uint16_t *)((uint8_t *)pixels + (top + y) * pitch);
            if (y < 4 || y >= overlay_height - 4) {
                for (int x = 0; x < width; ++x) put_pixel(row, x, probe_color);
            } else {
                for (int x = 0; x < 4; ++x) put_pixel(row, x, probe_color);
                for (int x = width - 4; x < width; ++x) put_pixel(row, x, probe_color);
                if (y >= 48 && y < 72) {
                    for (int x = 60; x < width - 60; ++x) put_pixel(row, x, probe_color);
                }
            }
        }
    }
    surface->Unlock(surface);
    if (diagnostic_primary_active(1)) __atomic_fetch_add(&xz_kart_primary_display_proof_v1[3], 1u, __ATOMIC_RELAXED);
    if (!logged_overlay) {
        log_line("OVERLAY_DRAWN primary RGB16 surface");
        logged_overlay = 1;
    }
}

static int draw_mods_on_surface(IDirectFBSurface *surface) {
    int width = 0, height = 0, pitch = 0, drawn = 0;
    void *pixels = NULL;
    DFBSurfacePixelFormat format = DSPF_UNKNOWN;
    if (!mods_render) return 0;
    if (surface->GetSize(surface, &width, &height) != DFB_OK || width < 800 || height < 480) return 0;
    if (surface->GetPixelFormat(surface, &format) != DFB_OK || format != DSPF_RGB16) return 0;
    if (surface->Lock(surface, DSLF_WRITE, &pixels, &pitch) != DFB_OK || !pixels) return 0;
    if (pitch >= width * 2 && (pitch & 1) == 0)
        drawn = render_mods((uint16_t *)pixels, (uint32_t)width, (uint32_t)height, (uint32_t)pitch / 2u);
    surface->Unlock(surface);
    return drawn;
}

/* Capture only the native stock backbuffer, before a presenter can suppress
 * its Flip. DSLF_WRITE selects that backbuffer; this function only reads it. */
static void capture_mods_native(IDirectFBSurface *surface){
    if(!mods_native_frame||!mods_stock_counter_mask||!mods_stock_counter_mask())return;
    int width=0,height=0,pitch=0;void *pixels=NULL;DFBSurfacePixelFormat format=DSPF_UNKNOWN;
    if(surface->GetSize(surface,&width,&height)!=DFB_OK||width!=800||height!=480||
       surface->GetPixelFormat(surface,&format)!=DFB_OK||format!=DSPF_RGB16)return;
    if(surface->Lock(surface,DSLF_WRITE,&pixels,&pitch)!=DFB_OK)return;
    if(pixels&&pitch>=1600&&pitch<=32768&&!(pitch&1))mods_native_frame(pixels,800,480,(uint32_t)pitch/2);
    surface->Unlock(surface);
}

static DFBResult hooked_primary_blit(IDirectFBSurface *thiz, IDirectFBSurface *source, const DFBRectangle *from, int x, int y) {
    if (!classic_compose.owned_count || !compose_thread_known || !pthread_equal(compose_thread, pthread_self()))
        return original_primary_blit(thiz, source, from, x, y);
    return xz_compose_draw(&classic_compose, thiz, source, from, x, y, original_primary_blit);
}
/* Stock's own picture goes back under the mods' rectangles: before anything but a CLASSIC paint of them uses the back
 * buffer. */
static void classic_compose_end(IDirectFBSurface *surface) {
    if (!compose_thread_known || !pthread_equal(compose_thread, pthread_self())) return;
    if (classic_compose.count) xz_compose_replay(&classic_compose, surface, original_primary_blit);
    classic_compose.owned_count = 0;
}
/* CLASSIC with no panel, shell or VJ picture: stock owns the screen and the mods only add their controls
 * (xz_classic_flip.h has the rules). Stock interface thread only. */
static DFBResult classic_primary_flip(IDirectFBSurface *thiz, const DFBRegion *region, DFBSurfaceFlipFlags flags) {
    static struct xz_classic_flip state = { .count = -1 };
    struct xz_mods_rect stock = {0}, unclipped_stock = {0}, wave, rects[XZ_MODS_OVERLAY_RECTS];
    const struct xz_mods_rect *bounds = NULL;
    DFBRegion grown, unclipped_grown;
    const DFBRegion *unclipped_region = region;
    int clipped = 0;
    if (!region || (region->x1 <= 0 && region->y1 <= 0 && region->x2 >= XZ_CLASSIC_SURFACE_W - 1 && region->y2 >= XZ_CLASSIC_SURFACE_H - 1))
        __atomic_fetch_add(&classic_whole, 1u, __ATOMIC_RELAXED);
    if (region) {
        stock = (struct xz_mods_rect){ region->x1, region->y1, region->x2, region->y2 };
        bounds = &stock;
        if (mods_overlay_wave && mods_overlay_wave(&wave) && xz_classic_flip_grow(&stock, &wave)) {
            unclipped_grown = (DFBRegion){ stock.x1, stock.y1, stock.x2, stock.y2 };
            region = &unclipped_grown;
            unclipped_region = region;
        }
        unclipped_stock = stock;
    }
    uint32_t now = wallclock_ms();
    stock_flipped_ms = now ? now : 1u; /* stock is publishing its own frames: xz_stock_breath leaves it alone */
    uint32_t period = xz_classic_flip_cadence(&state, now, __atomic_load_n(&classic_input_ms, __ATOMIC_ACQUIRE));
    int restore = __atomic_exchange_n(&classic_front_stale, 0u, __ATOMIC_ACQ_REL) != 0;
    int drawn = 0;
    DFBResult result;
    if (bounds && !restore && state.owned && (uint32_t)(now - state.painted_ms) < period) {
        /* Stock drew under a rectangle the mods own and no paint is due: that part has nothing to show. */
        struct xz_mods_rect left = stock;
        int outside = xz_classic_flip_outside(&state, &left);
        if (!outside && !(flags & DSFLIP_WAIT)) { /* a flip that waits for the blank keeps its wait */
            __atomic_fetch_add(&classic_hidden, 1u, __ATOMIC_RELAXED);
            return DFB_OK;
        }
        if (outside == 2) {
            stock = left;
            grown = (DFBRegion){ stock.x1, stock.y1, stock.x2, stock.y2 };
            region = &grown;
            clipped = 1;
            __atomic_fetch_add(&classic_clipped, 1u, __ATOMIC_RELAXED);
        }
    }
    if (restore || xz_classic_flip_paints(&state, bounds, now, period)) {
        uint64_t paint_began = monotonic_us();
        if (state.painted && state.count >= 0 && xz_classic_flip_touches(&state, bounds))
            __atomic_fetch_add(&classic_touched, 1u, __ATOMIC_RELAXED);
        /* A counter error is stock's picture: the capture needs all of it. */
        if (classic_compose.count && mods_stock_counter_mask && mods_stock_counter_mask()) classic_compose_end(thiz);
        capture_mods_native(thiz);
        drawn = draw_mods_on_surface(thiz);
        struct xz_mods_rect covers[XZ_MODS_OVERLAY_RECTS];
        int covering = drawn && mods_overlay_owned ? mods_overlay_owned(covers, XZ_MODS_OVERLAY_RECTS) : 0;
        if (classic_compose.count && !xz_compose_covered(&classic_compose, covers, covering)) {
            /* The band is not on this paint: what stock drew under the last one shows, and the paint goes over it. */
            classic_compose_end(thiz);
            if (drawn) {
                drawn = draw_mods_on_surface(thiz);
                covering = drawn && mods_overlay_owned ? mods_overlay_owned(covers, XZ_MODS_OVERLAY_RECTS) : 0;
            }
        }
        if (!compose_thread_known) { compose_thread = pthread_self(); compose_thread_known = 1; }
        if (pthread_equal(compose_thread, pthread_self())) xz_compose_own(&classic_compose, covers, original_primary_blit ? covering : 0);
        if (!drawn && mods_panel_visible()) {
            /* A panel opened during this call; the presenter shows it. */
            __atomic_store_n(&classic_front_stale, 1u, __ATOMIC_RELEASE);
            return DFB_OK;
        }
        if (!drawn && clipped) {
            /* Mods yielded (MODS OFF or stock dialog): do not clip out owned rectangles from stock's repaint. */
            stock = unclipped_stock;
            region = unclipped_region;
        }
        xz_classic_flip_paint_done(&state, drawn, rects, drawn ? mods_overlay_rects(rects, XZ_MODS_OVERLAY_RECTS) : 0, now);
        if (drawn && mods_overlay_owned) {
            struct xz_mods_rect owned[XZ_MODS_OVERLAY_RECTS];
            xz_classic_flip_own(&state, owned, mods_overlay_owned(owned, XZ_MODS_OVERLAY_RECTS));
        }
        __atomic_fetch_add(&classic_paints, 1u, __ATOMIC_RELAXED);
        classic_paint_cost(paint_began, monotonic_us());
    }
    if (restore) {
        /* BLIT keeps the back buffer the one stock and the mods go on drawing into. */
        __atomic_fetch_add(&classic_restores, 1u, __ATOMIC_RELAXED);
        if (drawn) (void)xz_classic_flip_extras(&state, NULL, now, rects);
        else { state.retired_count = 0; state.unblitted = 0; }
        return original_primary_flip(thiz, NULL, flags | DSFLIP_BLIT | DSFLIP_WAITFORSYNC);
    }
    if (drawn && state.count < 0) {
        /* Promoting a partial region to whole-surface must keep DSFLIP_BLIT so it never swaps buffers behind stock. */
        DFBSurfaceFlipFlags whole_flags = flags | (region ? DSFLIP_BLIT : 0u) | DSFLIP_WAITFORSYNC;
        (void)xz_classic_flip_extras(&state, NULL, now, rects);
        result = original_primary_flip(thiz, NULL, whole_flags);
        if (!(whole_flags & DSFLIP_BLIT)) state.painted = 0;
        return result;
    }
    uint64_t flip_began = monotonic_us();
    result = original_primary_flip(thiz, region, flags);
    classic_flip_cost(flip_began, monotonic_us());
    if (!region && !(flags & DSFLIP_BLIT)) state.painted = 0; /* the buffers may have been swapped */
    int extra = drawn ? xz_classic_flip_extras(&state, bounds, now, rects) : 0;
    uint64_t patches_began = extra ? monotonic_us() : 0;
    for (int i = 0; i < extra; ++i) {
        const DFBRegion patch = { rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2 };
        (void)original_primary_flip(thiz, &patch, DSFLIP_BLIT);
        __atomic_fetch_add(&classic_patches, 1u, __ATOMIC_RELAXED);
    }
    if (extra) classic_paint_cost(patches_began, monotonic_us());
    return result;
}

static DFBResult hooked_primary_flip(
    IDirectFBSurface *thiz,
    const DFBRegion *region,
    DFBSurfaceFlipFlags flags
) {
    int overlay_enabled = overlay_is_active();
    uint32_t prev_overlay = __atomic_exchange_n(&overlay_wake_seen, (uint32_t)(overlay_enabled != 0), __ATOMIC_ACQ_REL);
    if (overlay_enabled && !prev_overlay) overlay_wake_threads();
    int mods_drawn;
    DFBResult result;
    if (!overlay_enabled && mods_render && mods_overlay_rects) {
        xz_pace_enter(&classic_pace, monotonic_us(), xz_pace_thread_us());
        result = classic_primary_flip(thiz, region, flags);
        xz_pace_leave(&classic_pace, monotonic_us(), xz_pace_thread_us());
        flip_count += 1;
        write_runtime_stats_if_due();
        return result;
    }
    classic_compose_end(thiz);
    classic_pace.left_us = 0;
    capture_mods_native(thiz);
    if (overlay_enabled) __atomic_store_n(&classic_front_stale, 1u, __ATOMIC_RELEASE);
    int native_primary = diagnostic_primary_active(overlay_enabled);
    uint32_t copied_before = __atomic_load_n(&xz_kart_primary_display_proof_v1[11], __ATOMIC_RELAXED);
    if (native_primary) {
        __atomic_fetch_add(&xz_kart_primary_display_proof_v1[1], 1u, __ATOMIC_RELAXED);
        if (!diagnostic_writer_claim(2u)) {
            __atomic_fetch_add(&xz_kart_primary_display_proof_v1[12], 1u, __ATOMIC_RELAXED);
            return DFB_OK;
        }
    }
    if (framebuffer_presenter_started && overlay_enabled && !native_primary) {
        flip_count += 1;
        stock_frame_pace();
        return DFB_OK;
    }
    if (primary_60hz_presenter_started && overlay_enabled && !native_primary) {
        /* The dedicated presenter owns full-surface flips while VJ output is
         * active. Stock rendering may continue updating the backbuffer. */
        flip_count += 1;
        stock_frame_pace();
        return DFB_OK;
    }
    if (directfb_interface && overlay_enabled) directfb_interface->WaitIdle(directfb_interface);
    if (!framebuffer_presenter_started || native_primary) draw_probe_overlay(thiz);
    /* Closed-panel badge is painted onto stock flips too. A busy/no-draw
     * renderer must leave the original partial-flip region and flags intact. */
    mods_drawn = draw_mods_on_surface(thiz);
    if (mods_render && mods_panel_visible() && !mods_drawn) {
        if (native_primary) diagnostic_writer_release();
        return DFB_OK;
    }
    if (directfb_interface && overlay_enabled) directfb_interface->WaitIdle(directfb_interface);
    // The XZ normally flips only its dirty region. Overlay pixels can lie
    // outside that region, so promote the whole backbuffer only while an
    // overlay frame is active. The stock partial-flip path is untouched when
    // the overlay is disabled.
    result = original_primary_flip(
        thiz,
        (overlay_enabled || mods_drawn) ? NULL : region,
        (overlay_enabled || mods_drawn) ? (flags | DSFLIP_WAITFORSYNC) : flags
    );
    if (native_primary) {
        __atomic_fetch_add(&xz_kart_primary_display_proof_v1[4], 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&xz_kart_primary_display_proof_v1[5], (uint32_t)result, __ATOMIC_RELAXED);
        if (result == DFB_OK && __atomic_load_n(&xz_kart_primary_display_proof_v1[11], __ATOMIC_RELAXED) != copied_before &&
            !__atomic_exchange_n(&diagnostic_primary_logged, 1u, __ATOMIC_RELAXED))
            fprintf(stderr, "OOL_PRIMARY_DISPLAY first_copy_flip result=%d width=%u height=%u format=%u pitch=%u\n",
                    result, xz_kart_primary_display_proof_v1[6], xz_kart_primary_display_proof_v1[7],
                    xz_kart_primary_display_proof_v1[8], xz_kart_primary_display_proof_v1[9]);
        diagnostic_writer_release();
    }
    flip_count += 1;
    write_runtime_stats_if_due();
    return result;
}

static void *primary_60hz_presenter(void *unused) {
    void *pixels = NULL;
    int pitch = 0;
    int locked = 0;
    (void)unused;
    log_line("PRIMARY_60HZ_FRONTBUFFER_PRESENTER_STARTED target_hz=60");
    for (;;) {
        struct timeval started;
        struct timeval finished;
        long elapsed_us;
        gettimeofday(&started, NULL);
        if (overlay_is_active() && primary_surface && original_primary_flip) {
            pthread_mutex_lock(&primary_present_mutex);
            if (!locked) {
                /* A read lock maps the currently visible/front buffer on this
                 * DirectFB 1.4 flipping surface. The mapping is writable on
                 * the XZ framebuffer; keep it locked to block stock drawing
                 * and update scanout memory directly without another flip. */
                if (primary_surface->Lock(primary_surface, DSLF_READ, &pixels, &pitch) == DFB_OK && pixels) {
                    locked = 1;
                    log_line("PRIMARY_60HZ_FRONTBUFFER_LOCK_ACQUIRED");
                } else {
                    log_line("ERROR primary 60Hz exclusive lock failed");
                }
            }
            if (locked && pitch >= 1600) {
                const uint8_t *present_frame = composite_for_present(NULL, NULL);
                if (present_frame) {
                    for (int row = 0; row < 480; ++row) {
                        memcpy((uint8_t *)pixels + (size_t)row * pitch,
                               present_frame + (size_t)row * 1600u,
                               1600u);
                    }
                    __atomic_store_n(&classic_front_stale, 1u, __ATOMIC_RELEASE);
                    framebuffer_present_count += 1;
                }
                write_runtime_stats_if_due();
            }
            pthread_mutex_unlock(&primary_present_mutex);
        } else if (locked && primary_surface) {
            primary_surface->Unlock(primary_surface);
            locked = 0;
            pixels = NULL;
            pitch = 0;
            log_line("PRIMARY_60HZ_FRONTBUFFER_LOCK_RELEASED");
        }
        gettimeofday(&finished, NULL);
        elapsed_us = (finished.tv_sec - started.tv_sec) * 1000000L +
                     (finished.tv_usec - started.tv_usec);
        if (elapsed_us < 16667) usleep((useconds_t)(16667 - elapsed_us));
    }
    return NULL;
}

static int read_full(int fd, void *buffer, size_t length) {
    uint8_t *cursor = (uint8_t *)buffer;
    while (length > 0) {
        ssize_t received = recv(fd, cursor, length, 0);
        if (received == 0) return 0;
        if (received < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        cursor += received;
        length -= (size_t)received;
    }
    return 1;
}

static uint16_t rgb332_to_rgb565(uint8_t pixel) {
    uint16_t r3 = (uint16_t)((pixel >> 5) & 0x07u);
    uint16_t g3 = (uint16_t)((pixel >> 2) & 0x07u);
    uint16_t b2 = (uint16_t)(pixel & 0x03u);
    uint16_t r5 = (uint16_t)((r3 << 2) | (r3 >> 1));
    uint16_t g6 = (uint16_t)((g3 << 3) | g3);
    uint16_t b5 = (uint16_t)((b2 << 3) | (b2 << 1) | (b2 >> 1));
    return (uint16_t)((r5 << 11) | (g6 << 5) | b5);
}

static void handle_vjfs_client(int client) {
    struct vjfs_header header;
    while (read_full(client, &header, sizeof(header))) {
        uint32_t expected;
        if (memcmp(header.magic, "VJVP", 4) == 0) {
            struct timeval now;
            long interval_ms;
            if ((header.version != 1 && header.version != 2) || header.width == 0 || header.height == 0 ||
                header.width > VJFS_MAX_PREVIEW_WIDTH || header.height > VJFS_MAX_PREVIEW_HEIGHT ||
                header.x + VJFS_PREVIEW_DEST_WIDTH > 800 ||
                header.y + VJFS_PREVIEW_DEST_HEIGHT > VJFS_PREVIEW_REGION_BOTTOM ||
                header.payload_length != (uint32_t)header.width * (uint32_t)header.height * (header.version == 2 ? 1u : 2u)) {
                log_line("VJFS_REJECT_BAD_PREVIEW");
                return;
            }
            expected = header.payload_length;
            if (!read_full(client, incoming_preview, expected)) {
                log_line("VJFS_REJECT_SHORT_PREVIEW");
                return;
            }
            if (header.version == 2) {
                uint32_t pixel_count = (uint32_t)header.width * (uint32_t)header.height;
                uint32_t index = pixel_count;
                while (index > 0) {
                    uint16_t expanded;
                    index -= 1;
                    expanded = rgb332_to_rgb565(incoming_preview[index]);
                    incoming_preview[index * 2u] = (uint8_t)(expanded & 0xffu);
                    incoming_preview[index * 2u + 1u] = (uint8_t)(expanded >> 8);
                }
                expected = pixel_count * 2u;
            }
            gettimeofday(&now, NULL);
            pthread_mutex_lock(&frame_mutex);
            interval_ms = (now.tv_sec - latest_preview_received_at.tv_sec) * 1000L +
                          (now.tv_usec - latest_preview_received_at.tv_usec) / 1000L;
            if (preview_valid && preview_width == header.width && preview_height == header.height) {
                memcpy(previous_preview_frame, preview_frame, expected);
                previous_preview_valid = 1;
                if (interval_ms >= 10 && interval_ms <= 250) {
                    preview_frame_interval_ms = preview_frame_interval_ms * 0.75f + (float)interval_ms * 0.25f;
                }
            } else {
                previous_preview_valid = 0;
            }
            memcpy(preview_frame, incoming_preview, expected);
            preview_width = header.width;
            preview_height = header.height;
            preview_x = header.x;
            preview_y = header.y;
            for (int map_x = 0; map_x < VJFS_PREVIEW_DEST_WIDTH; ++map_x) {
                preview_x_map[map_x] = (uint16_t)((uint32_t)map_x * header.width / VJFS_PREVIEW_DEST_WIDTH);
            }
            for (int map_y = 0; map_y < VJFS_PREVIEW_DEST_HEIGHT; ++map_y) {
                preview_y_map[map_y] = (uint16_t)((uint32_t)map_y * header.height / VJFS_PREVIEW_DEST_HEIGHT);
            }
            preview_valid = 1;
            latest_preview_received_at = now;
            uint32_t content_stamp = (uint32_t)((uint32_t)now.tv_sec * 1000u + (uint32_t)(now.tv_usec / 1000));
            __atomic_store_n(&content_preview_ms, content_stamp ? content_stamp : 1u, __ATOMIC_RELEASE);
            preview_frame_count += 1;
            __atomic_fetch_add(&vj_received_image_count, 1u, __ATOMIC_RELAXED);
            pthread_mutex_unlock(&frame_mutex);
            mark_overlay_activity();
            continue;
        }
        if (memcmp(header.magic, "VJFA", 4) == 0) {
            /* Version 2 carries RGB332, one byte per pixel, and is expanded
             * here exactly as the preview already is. Halving the strip on the
             * wire is what lets it be sent at the full display cadence over the
             * deck's 100 Mbit link. Version 1 RGB565 stays accepted. */
            int packed_asset = header.version == 2;
            uint32_t asset_bytes_per_pixel = packed_asset ? 1u : 2u;
            if ((header.version != 1 && header.version != 2) ||
                header.width == 0 || header.height == 0 ||
                header.width > VJFS_MAX_ASSET_WIDTH || header.height > VJFS_MAX_ASSET_HEIGHT ||
                header.y + header.height > 480 ||
                header.payload_length !=
                    (uint32_t)header.width * (uint32_t)header.height * asset_bytes_per_pixel) {
                log_line("VJFS_REJECT_BAD_ASSET");
                return;
            }
            expected = header.payload_length;
            if (!read_full(client, incoming_asset, expected)) {
                log_line("VJFS_REJECT_SHORT_ASSET");
                return;
            }
            pthread_mutex_lock(&frame_mutex);
            if (packed_asset) {
                uint16_t *destination = (uint16_t *)filmstrip_asset;
                for (uint32_t index = 0; index < expected; ++index) {
                    destination[index] = rgb332_to_rgb565(incoming_asset[index]);
                }
            } else {
                memcpy(filmstrip_asset, incoming_asset, expected);
            }
            asset_width = header.width;
            asset_height = header.height;
            asset_top = header.y;
            asset_valid = 1;
            publish_filmstrip_content();
            pthread_mutex_unlock(&frame_mutex);
            mark_overlay_activity();
            continue;
        }
        if (memcmp(header.magic, "VJFT", 4) == 0) {
            struct timeval now;
            long dt_ms;
            float next_scroll;
            if (header.version != 1 || header.payload_length != 0 ||
                header.height == 0 || header.height > VJFS_MAX_ASSET_WIDTH ||
                header.x == 0 || header.x > VJFS_MAX_ASSET_HEIGHT || header.y + header.x > 480) {
                log_line("VJFS_REJECT_BAD_TICK");
                return;
            }
            gettimeofday(&now, NULL);
            next_scroll = (header.flags & 2u) != 0 ? header.playhead : (float)header.width;
            if (!(next_scroll >= 0.0f && next_scroll <= 65535.0f)) next_scroll = (float)header.width;
            pthread_mutex_lock(&frame_mutex);
            dt_ms = (now.tv_sec - latest_tick_received_at.tv_sec) * 1000L +
                    (now.tv_usec - latest_tick_received_at.tv_usec) / 1000L;
            previous_scroll_px = latest_scroll_px;
            previous_scroll_px_f = latest_scroll_px_f;
            if (tick_valid && dt_ms > 0 && dt_ms < 1000) {
                scroll_velocity_px_ms = (next_scroll - previous_scroll_px_f) / (float)dt_ms;
                if (scroll_velocity_px_ms > 4.0f) scroll_velocity_px_ms = 4.0f;
                if (scroll_velocity_px_ms < -4.0f) scroll_velocity_px_ms = -4.0f;
            }
            latest_scroll_px = header.width;
            latest_scroll_px_f = next_scroll;
            latest_tick_received_at = now;
            tick_valid = 1;
            publish_filmstrip_content();
            tick_count += 1;
            pthread_mutex_unlock(&frame_mutex);
            mark_overlay_activity();
            continue;
        }
        if (memcmp(header.magic, "VJFS", 4) != 0 || (header.version != 1 && header.version != 2)) {
            log_line("VJFS_REJECT_BAD_MAGIC_OR_VERSION");
            return;
        }
        {
            uint32_t pixel_count = (uint32_t)header.width * (uint32_t)header.height;
            uint32_t wire_bytes = header.version == 2 ? pixel_count : pixel_count * 2u;
            expected = pixel_count * 2u;
        if (
            header.width == 0 || header.height == 0 ||
            header.width > VJFS_MAX_WIDTH || header.height > VJFS_MAX_HEIGHT ||
            header.x + header.width > 800 || header.y + header.height > 480 ||
            header.payload_length != wire_bytes || expected > VJFS_MAX_BYTES
        ) {
            log_line("VJFS_REJECT_BAD_DIMENSIONS");
            return;
        }
        if (!read_full(client, incoming_frame, wire_bytes)) {
            log_line("VJFS_REJECT_SHORT_PAYLOAD");
            return;
        }
        if (header.version == 2) {
            uint32_t index = pixel_count;
            while (index > 0) {
                uint16_t expanded;
                index -= 1;
                expanded = rgb332_to_rgb565(incoming_frame[index]);
                incoming_frame[index * 2u] = (uint8_t)(expanded & 0xffu);
                incoming_frame[index * 2u + 1u] = (uint8_t)(expanded >> 8);
            }
        }
        }
        pthread_mutex_lock(&frame_mutex);
        memcpy(latest_frame, incoming_frame, expected);
        latest_frame_length = expected;
        latest_width = header.width;
        latest_height = header.height;
        latest_x = header.x;
        latest_y = header.y;
        latest_sequence = header.sequence;
        latest_visible = (header.flags & 1u) != 0;
        latest_exclusive = (header.flags & VJFS_FLAG_EXCLUSIVE) != 0;
        gettimeofday(&latest_received_at, NULL);
        uint32_t content_stamp = (uint32_t)((uint32_t)latest_received_at.tv_sec * 1000u +
                                             (uint32_t)(latest_received_at.tv_usec / 1000));
        __atomic_store_n(&content_exclusive, latest_exclusive, __ATOMIC_RELEASE);
        __atomic_store_n(&content_main_ms, latest_visible ? (content_stamp ? content_stamp : 1u) : 0u, __ATOMIC_RELEASE);
        __atomic_fetch_add(&vj_received_image_count, 1u, __ATOMIC_RELAXED);
        pthread_mutex_unlock(&frame_mutex);
        if (latest_visible) mark_overlay_activity();
    }
}

/* Helper workers of this bridge are created from stock threads and inherit their single core. */
static void helper_roam(void) {
    /* Cores 0 and 2: never the display core (1), never the audio core (3). */
    cpu_set_t cores;
    CPU_ZERO(&cores);
    CPU_SET(0, &cores); CPU_SET(2, &cores);
    pthread_setaffinity_np(pthread_self(), sizeof(cores), &cores);
}
static void *vjfs_client_thread(void *argument) {
    helper_roam();
    int client = (int)(intptr_t)argument;
    log_line("VJFS_CLIENT_CONNECTED");
    handle_vjfs_client(client);
    close(client);
    pthread_mutex_lock(&frame_mutex);
    /* Only the link ends here. The last frame, preview and filmstrip stay until their own age limits (2.5 s,
     * 1 s, 2.5 s) and the overlay until VJFS_OVERLAY_GRACE_MS, so a client that reconnects at once (the VJ.Tools
     * Library did about every 4 s) never blinks the takeover off and on. The runtime holds the link for 2 s
     * (ui_runtime.c LINK_HOLD_MS) and then switches the overlay off itself for a real disconnect. */
    if (vjfs_client_fd == client) vjfs_client_fd = -1;
    pthread_mutex_unlock(&frame_mutex);
    log_line("VJFS_CLIENT_DISCONNECTED");
    return NULL;
}

/* Discovery opens and closes TCP without sending a frame. It must not evict
 * the display owner or clear the overlay. Peek preserves the first header for
 * handle_vjfs_client; the timeout bounds clients that connect but stay silent. */
static int vjfs_client_has_header(int client) {
    struct vjfs_header header;
    struct timeval timeout = {0, 500000};
    ssize_t received;
    if (setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) return 0;
    do {
        received = recv(client, &header, sizeof(header), MSG_PEEK | MSG_WAITALL);
    } while (received < 0 && errno == EINTR);
    timeout.tv_usec = 0;
    if (setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) return 0;
    if (received != sizeof(header)) return 0;
    if (memcmp(header.magic, "VJFT", 4) == 0) return header.version == 1;
    return (header.version == 1 || header.version == 2) &&
        (memcmp(header.magic, "VJFS", 4) == 0 ||
         memcmp(header.magic, "VJFA", 4) == 0 ||
         memcmp(header.magic, "VJVP", 4) == 0);
}

#include "xz_screen_server.h"

static void *vjfs_listener(void *unused) {
    helper_roam();
    int server;
    int one = 1;
    struct sockaddr_in address;
    (void)unused;
    server = socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0) {
        log_line("ERROR VJFS socket failed");
        return NULL;
    }
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(VJFS_PORT);
    if (bind(server, (struct sockaddr *)&address, sizeof(address)) < 0 || listen(server, 1) < 0) {
        log_line("ERROR VJFS bind/listen failed");
        close(server);
        return NULL;
    }
#ifdef XZ_MODS_BRIDGE_V1
    __atomic_store_n(&vj_listener_ready, 1u, __ATOMIC_RELEASE);
#endif
    log_line("VJFS_LISTENING port=46705");
    for (;;) {
        struct sockaddr_in client_address;
        socklen_t client_length=sizeof(client_address);
        int client = accept(server, (struct sockaddr *)&client_address, &client_length);
        pthread_t client_thread;
        int previous;
        if (client < 0) {
            if (errno == EINTR) continue;
            break;
        }
        /* The native game owns local display IPC while its lease is live.
         * Retrying desktop previews must not evict the game connection. */
        if(!mods_game_active) mods_game_active=(int (*)(void))dlsym(RTLD_DEFAULT,"xz_mods_game_active_v1");
        if(mods_game_active && mods_game_active() && client_address.sin_addr.s_addr!=htonl(INADDR_LOOPBACK)) {
            close(client); continue;
        }
        if (!vjfs_client_has_header(client)) {
            close(client);
            continue;
        }
        previous = vjfs_client_fd;
        if (previous >= 0 && previous != client) shutdown(previous, SHUT_RDWR);
        vjfs_client_fd = client;
        if (pthread_create(&client_thread, NULL, vjfs_client_thread, (void *)(intptr_t)client) == 0) {
            pthread_detach(client_thread);
        } else {
            vjfs_client_fd = -1;
            close(client);
            log_line("ERROR VJFS client thread failed");
        }
    }
#ifdef XZ_MODS_BRIDGE_V1
    __atomic_store_n(&vj_listener_ready, 0u, __ATOMIC_RELEASE);
#endif
    close(server);
    return NULL;
}

static void *vj_discovery_listener(void *unused) {
    helper_roam();
    int fd;
    int one = 1;
    struct sockaddr_in address;
    (void)unused;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return NULL;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(XZ_PORT_DISCOVERY);
    if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        close(fd);
        log_line("ERROR VJ discovery bind failed");
        return NULL;
    }
    __atomic_store_n(&vj_discovery_ready, 1u, __ATOMIC_RELEASE);
    log_line("VJ_DISCOVERY_LISTENING udp=46706");
    for (;;) {
        char request[64];
        struct sockaddr_in peer;
        socklen_t peer_length = sizeof(peer);
        ssize_t count = recvfrom(fd, request, sizeof(request) - 1, 0, (struct sockaddr *)&peer, &peer_length);
        if (count <= 0) continue;
        request[count] = '\0';
        if (strncmp(request, "VJDISCOVER", 10) == 0) {
            char response[96], ip[16];
            if (!xz_receiver_network_ipv4(fd, mods_network_address, ip))
                memcpy(ip, "0.0.0.0", 8);
            snprintf(response, sizeof(response), "VJXZ 1 %s %d", ip, XZ_PORT_RECEIVER);
            sendto(fd, response, strlen(response), 0, (struct sockaddr *)&peer, peer_length);
        }
    }
    return NULL;
}

static int send_touch_event_checked(int client, uint8_t type, int x, int y, int value,
                                    int owned_release) {
    struct vjte_event event;
    if (client < 0 || client != vjfs_client_fd || x < 0 || y < 0) return 0;
    /* Only the native contact owner can finish an already-forwarded gesture
     * after the mod panel takes over. No new press gets this exemption. */
    if (owned_release) {
        if (type != 2) return 0;
    } else if (mods_panel_visible() || !overlay_is_active()) return 0;
    if (x > 65535) x = 65535;
    if (y > 65535) y = 65535;
    memset(&event, 0, sizeof(event));
    memcpy(event.magic, "VJTE", 4);
    event.version = 1;
    event.type = type;
    event.sequence = touch_sequence++;
    event.x = (uint16_t)x;
    event.y = (uint16_t)y;
    event.value = value;
    if (send(client, &event, sizeof(event), MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)sizeof(event)) {
        char sent_line[96];
        snprintf(sent_line, sizeof(sent_line), "VJTE_SENT type=%u %d,%d", (unsigned)type, x, y);
        log_line(sent_line);
        return 1;
    } else {
        log_line("VJTE_SEND_FAILED");
    }
    return 0;
}

static void send_touch_event(uint8_t type, int x, int y, int value) {
    (void)send_touch_event_checked(vjfs_client_fd, type, x, y, value, 0);
}

__attribute__((visibility("default")))
void xz_vj_touch_v1(int down, int x, int y) {
    static int native_client = -1;
    static int native_x, native_y;
    int pressed = down != 0;
    int valid_point = x >= 0 && x < 800 && y >= 0 && y < 480;
    if (pressed) {
        int client = vjfs_client_fd;
        if (native_client >= 0 || mods_panel_visible() || !valid_point) return;
        if (send_touch_event_checked(client, 1, x, y, 1, 0)) {
            native_client = client;
            native_x = x;
            native_y = y;
        }
    } else if (native_client >= 0) {
        int client = native_client;
        native_client = -1;
        (void)send_touch_event_checked(client, 2, valid_point ? x : native_x,
                                      valid_point ? y : native_y, 0, 1);
    }
}

static DFBResult hooked_input_get_event(IDirectFBEventBuffer *thiz, DFBEvent *event) {
    DFBResult result = original_get_input_event(thiz, event);
    if (result == DFB_OK && event && event->clazz == DFEC_INPUT) classic_input_seen();
    if (result == DFB_OK && event && event->clazz == DFEC_INPUT && !mods_owns_native_touch()) {
        DFBInputEvent *input = &event->input;
        if (input->type == DIET_AXISMOTION && (input->flags & DIEF_AXISABS)) {
            if (input->axis == DIAI_X) touch_x = input->axisabs;
            else if (input->axis == DIAI_Y) touch_y = input->axisabs;
        } else if (input->type == DIET_BUTTONPRESS) {
            touch_down = 1;
            send_touch_event(1, touch_x, touch_y, input->button);
        } else if (input->type == DIET_BUTTONRELEASE) {
            if (touch_down) send_touch_event(2, touch_x, touch_y, input->button);
            touch_down = 0;
        }
    }
    return result;
}

static void hook_input_event_buffer(IDirectFBEventBuffer *buffer, const char *log_message) {
    if (!buffer || buffer->GetEvent == hooked_input_get_event) return;
    original_get_input_event = buffer->GetEvent;
    buffer->GetEvent = hooked_input_get_event;
    log_line(log_message);
}

static DFBResult hooked_create_input_event_buffer(
    IDirectFB *thiz,
    DFBInputDeviceCapabilities caps,
    DFBBoolean global,
    IDirectFBEventBuffer **buffer
) {
    DFBResult result = original_create_input_event_buffer(thiz, caps, global, buffer);
    if (result == DFB_OK && buffer) hook_input_event_buffer(*buffer, "INPUT_EVENT_BUFFER_HOOKED");
    return result;
}

static DFBResult hooked_create_event_buffer(IDirectFB *thiz, IDirectFBEventBuffer **buffer) {
    DFBResult result = original_create_event_buffer(thiz, buffer);
    if (result == DFB_OK && buffer) hook_input_event_buffer(*buffer, "GENERIC_EVENT_BUFFER_HOOKED");
    return result;
}

static DFBResult hooked_input_create_event_buffer(
    IDirectFBInputDevice *thiz,
    IDirectFBEventBuffer **buffer
) {
    DFBResult result = original_input_create_event_buffer(thiz, buffer);
    if (result == DFB_OK && buffer) hook_input_event_buffer(*buffer, "DEVICE_EVENT_BUFFER_HOOKED");
    return result;
}

static DFBResult hooked_get_input_device(
    IDirectFB *thiz,
    DFBInputDeviceID id,
    IDirectFBInputDevice **device
) {
    DFBResult result = original_get_input_device(thiz, id, device);
    if (result == DFB_OK && device && *device && (*device)->CreateEventBuffer != hooked_input_create_event_buffer) {
        original_input_create_event_buffer = (*device)->CreateEventBuffer;
        (*device)->CreateEventBuffer = hooked_input_create_event_buffer;
        log_line("INPUT_DEVICE_HOOKED");
    }
    return result;
}

static uint32_t native_style_rgba(IDirectFBSurface *surface,uint8_t r,uint8_t g,uint8_t b,uint8_t a) {
    uint32_t rgba=(uint32_t)r|((uint32_t)g<<8)|((uint32_t)b<<16)|((uint32_t)a<<24);
    if(mods_native_surface_color)return mods_native_surface_color((uint32_t)(uintptr_t)surface,rgba);
    return mods_native_color?mods_native_color(rgba):rgba;
}
static DFBResult styled_surface_color(IDirectFBSurface *surface,uint8_t r,uint8_t g,uint8_t b,uint8_t a) {
    uint32_t color=native_style_rgba(surface,r,g,b,a);
    __atomic_fetch_add(&xz_native_surface_style_proof_v1[1],1,__ATOMIC_RELAXED);
    return original_surface_color(surface,(uint8_t)color,(uint8_t)(color>>8),(uint8_t)(color>>16),(uint8_t)(color>>24));
}
static DFBResult styled_surface_clear(IDirectFBSurface *surface,uint8_t r,uint8_t g,uint8_t b,uint8_t a) {
    uint32_t color=native_style_rgba(surface,r,g,b,a);
    __atomic_fetch_add(&xz_native_surface_style_proof_v1[2],1,__ATOMIC_RELAXED);
    return original_surface_clear(surface,(uint8_t)color,(uint8_t)(color>>8),(uint8_t)(color>>16),(uint8_t)(color>>24));
}
static DFBResult styled_surface_string(IDirectFBSurface *surface,const char *text,int bytes,int x,int y,DFBSurfaceTextFlags flags) {
    int theme=mods_native_style?mods_native_style():0;
    IDirectFBFont *font=NULL;int ascender=0,widths[257]={0},length;
    DFBRectangle rectangles[128];int rectangle_count=0;
    if((theme!=7&&theme!=10)||!text||flags||bytes< -1||bytes>256||x< -4096||x>4096||y< -4096||y>4096)
        goto stock;
    length=bytes<0?(int)strnlen(text,257):bytes;
    if(length<1||length>256)goto stock;
    for(int i=0;i<length;i++)if((unsigned char)text[i]<32||(unsigned char)text[i]>126)goto stock;
    if(surface->GetFont(surface,&font)!=DFB_OK||!font)goto stock;
    if(font->GetAscender(font,&ascender)!=DFB_OK||ascender<7||ascender>64)goto release_stock;
    for(int i=1;i<=length;i++){
        if(font->GetStringWidth(font,text,i,&widths[i])!=DFB_OK||widths[i]<widths[i-1]||widths[i]>4096)goto release_stock;
        if(text[i-1]!=' '&&widths[i]==widths[i-1])goto release_stock;
    }
    font->Release(font);font=NULL;
    for(int i=0;i<length;i++)for(int row=0;row<7;row++){
        unsigned bits=xz_pixel_font_row((unsigned char)text[i],(unsigned)row);
        int advance=widths[i+1]-widths[i],ink_width=advance>5?advance-1:advance;
        for(int col=0;col<5;){
            if(!(bits&(1u<<(4-col)))){col++;continue;}
            int end=col+1;while(end<5&&(bits&(1u<<(4-end))))end++;
            int left=x+widths[i]+col*ink_width/5,right=x+widths[i]+end*ink_width/5;
            int top=y-ascender+row*ascender/7,bottom=y-ascender+(row+1)*ascender/7;
            if(right>left&&bottom>top){
                rectangles[rectangle_count++]=(DFBRectangle){left,top,right-left,bottom-top};
                if(rectangle_count==128){
                    DFBResult result=surface->FillRectangles(surface,rectangles,rectangle_count);
                    if(result!=DFB_OK)return result;
                    rectangle_count=0;
                }
            }
            col=end;
        }
    }
    if(rectangle_count){DFBResult result=surface->FillRectangles(surface,rectangles,rectangle_count);if(result!=DFB_OK)return result;}
    __atomic_fetch_add(&xz_native_surface_style_proof_v1[3],1,__ATOMIC_RELAXED);
    return DFB_OK;
release_stock:
    font->Release(font);
stock:
    __atomic_fetch_add(&xz_native_surface_style_proof_v1[4],1,__ATOMIC_RELAXED);
    return original_surface_string(surface,text,bytes,x,y,flags);
}
static void hook_native_surface_style(IDirectFBSurface *surface) {
    if(!surface||!mods_native_color)return;
    DFBSurfacePixelFormat format=DSPF_UNKNOWN;
    if(surface->GetPixelFormat(surface,&format)!=DFB_OK||format!=DSPF_RGB16)return;
    if(surface->SetColor!=styled_surface_color){
        SurfaceColorFn candidate=surface->SetColor,empty=NULL;
        __atomic_compare_exchange_n(&original_surface_color,&empty,candidate,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
        if(candidate&&__atomic_load_n(&original_surface_color,__ATOMIC_ACQUIRE)==candidate){surface->SetColor=styled_surface_color;__atomic_fetch_add(&xz_native_surface_style_proof_v1[5],1,__ATOMIC_RELAXED);}
        else __atomic_fetch_add(&xz_native_surface_style_proof_v1[7],1,__ATOMIC_RELAXED);
    }
    if(surface->Clear!=styled_surface_clear){
        SurfaceColorFn candidate=surface->Clear,empty=NULL;
        __atomic_compare_exchange_n(&original_surface_clear,&empty,candidate,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
        if(candidate&&__atomic_load_n(&original_surface_clear,__ATOMIC_ACQUIRE)==candidate)surface->Clear=styled_surface_clear;
    }
    if(surface->DrawString!=styled_surface_string){
        SurfaceStringFn candidate=surface->DrawString,empty=NULL;
        __atomic_compare_exchange_n(&original_surface_string,&empty,candidate,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
        if(candidate&&__atomic_load_n(&original_surface_string,__ATOMIC_ACQUIRE)==candidate){surface->DrawString=styled_surface_string;__atomic_fetch_add(&xz_native_surface_style_proof_v1[6],1,__ATOMIC_RELAXED);}
    }
}

__attribute__((visibility("default"))) void xz_vj_skin_surface_v1(uint32_t surface) {
    pthread_once(&mods_bridge_once,resolve_mods_bridge);
    hook_native_surface_style((IDirectFBSurface *)(uintptr_t)surface);
}

/* One original for every primary surface, as for the flip: they are interfaces of one library. */
static void hook_primary_blit(IDirectFBSurface *surface) {
    if (!surface->Blit || surface->Blit == hooked_primary_blit) return;
    original_primary_blit = surface->Blit;
    surface->Blit = hooked_primary_blit;
}
static DFBResult hooked_create_surface(
    IDirectFB *thiz,
    const DFBSurfaceDescription *desc,
    IDirectFBSurface **ret_interface
) {
    DFBResult result = original_create_surface(thiz, desc, ret_interface);
    if(result==DFB_OK&&ret_interface&&*ret_interface)hook_native_surface_style(*ret_interface);
    if (
        result == DFB_OK && ret_interface && *ret_interface && desc &&
        (desc->flags & DSDESC_CAPS) && (desc->caps & DSCAPS_PRIMARY)
    ) {
        primary_surface = *ret_interface;
        original_primary_flip = primary_surface->Flip;
        primary_surface->Flip = hooked_primary_flip;
        hook_primary_blit(primary_surface);
        log_line("PRIMARY_SURFACE_HOOKED");
    }
    return result;
}

static void hook_primary_surface(IDirectFBSurface *surface, const char *source) {
    hook_native_surface_style(surface);
    if (!surface || surface->Flip == hooked_primary_flip) return;
    primary_surface = surface;
    original_primary_flip = surface->Flip;
    surface->Flip = hooked_primary_flip;
    hook_primary_blit(surface);
    log_line(source);
}

static void *poll_rbp_primary_surface(void *unused) {
    helper_roam();
    int attempt = 0;
    (void)unused;
    /* rbp can publish s_primary later than any fixed deadline, especially on a
     * hot restart. Giving up used to leave Flip() unhooked for the rest of the
     * session, which lets the stock UI paint straight over VJ output. Converge
     * instead, and re-arm if rbp swaps the surface out from under us. */
    for (;;) {
        IDirectFBSurface *surface = (IDirectFBSurface *)*XZ_RBP_PRIMARY_SURFACE_GLOBAL;
        if (surface && surface->Flip && surface->Flip != hooked_primary_flip) {
            hook_primary_surface(surface, "RBP_S_PRIMARY_SURFACE_HOOKED");
        }
        usleep(attempt < 200 ? 50000 : 250000);
        if (attempt < 200) attempt += 1;
    }
    return NULL;
}

static DFBResult hooked_layer_get_surface(
    IDirectFBDisplayLayer *thiz,
    IDirectFBSurface **ret_interface
) {
    DFBResult result = original_get_layer_surface(thiz, ret_interface);
    if (result == DFB_OK && ret_interface && *ret_interface) {
        hook_primary_surface(*ret_interface, "PRIMARY_LAYER_SURFACE_HOOKED");
    }
    return result;
}

static DFBResult hooked_get_display_layer(
    IDirectFB *thiz,
    DFBDisplayLayerID id,
    IDirectFBDisplayLayer **ret_interface
) {
    DFBResult result = original_get_display_layer(thiz, id, ret_interface);
    if (result == DFB_OK && ret_interface && *ret_interface) {
        if ((*ret_interface)->GetSurface != hooked_layer_get_surface) {
            original_get_layer_surface = (*ret_interface)->GetSurface;
            (*ret_interface)->GetSurface = hooked_layer_get_surface;
            log_line("DISPLAY_LAYER_HOOKED");
        }
    }
    return result;
}

DFBResult DirectFBCreate(IDirectFB **ret_interface) {
    static DirectFBCreateFn real_create;
    DFBResult result;
    pthread_once(&mods_bridge_once, resolve_mods_bridge);
    if (!real_create) real_create = (DirectFBCreateFn)dlsym(RTLD_NEXT, "DirectFBCreate");
    if (!real_create) {
        log_line("ERROR DirectFBCreate RTLD_NEXT missing");
        return DFB_FAILURE;
    }
    result = real_create(ret_interface);
    if (result == DFB_OK && ret_interface && *ret_interface) {
        directfb_interface = *ret_interface;
        original_create_surface = (*ret_interface)->CreateSurface;
        (*ret_interface)->CreateSurface = hooked_create_surface;
        original_get_display_layer = (*ret_interface)->GetDisplayLayer;
        (*ret_interface)->GetDisplayLayer = hooked_get_display_layer;
        original_create_input_event_buffer = (*ret_interface)->CreateInputEventBuffer;
        (*ret_interface)->CreateInputEventBuffer = hooked_create_input_event_buffer;
        original_create_event_buffer = (*ret_interface)->CreateEventBuffer;
        (*ret_interface)->CreateEventBuffer = hooked_create_event_buffer;
        original_get_input_device = (*ret_interface)->GetInputDevice;
        (*ret_interface)->GetInputDevice = hooked_get_input_device;
        log_line("DIRECTFB_INTERFACE_HOOKED");
        xz_screen_start();
        if (!primary_poll_started) {
            pthread_t thread;
            primary_poll_started = 1;
            if (pthread_create(&thread, NULL, poll_rbp_primary_surface, NULL) == 0) {
                pthread_detach(thread);
            } else {
                log_line("ERROR primary surface poll thread failed");
            }
        }
        const char *vj_network = getenv("XZ_VJ_NETWORK");
        int network_enabled = !(vj_network && strcmp(vj_network, "0") == 0);
        if (!network_enabled) log_line("VJ_NETWORK_DISABLED: local display and diagnostics remain active");
        if (network_enabled && !listener_started) {
            pthread_t listener;
            listener_started = 1;
            if (pthread_create(&listener, NULL, vjfs_listener, NULL) == 0) {
                pthread_detach(listener);
            } else {
                log_line("ERROR VJFS listener thread failed");
            }
        }
        if (network_enabled && !discovery_started) {
            pthread_t discovery;
            discovery_started = 1;
            if (pthread_create(&discovery, NULL, vj_discovery_listener, NULL) == 0) {
                pthread_detach(discovery);
            } else {
                discovery_started = 0;
                log_line("ERROR VJ discovery thread failed");
            }
        }
        /*
         * Render into rbp's real DirectFB primary backbuffer in
         * hooked_primary_flip(). The separate /dev/fb1 foreground-page
         * presenter produced correct framebuffer memory but DISP3 FG stayed at
         * yoffset=0 on this kernel, so the LCD never composited page 1. The
         * primary surface is the display path the stock UI already proves.
         */
        if (!framebuffer_presenter_started) {
            pthread_t framebuffer_thread;
            framebuffer_presenter_started = 1;
            if (xz_display_thread_create(&framebuffer_thread, framebuffer_presenter, NULL) == 0) {
                pthread_detach(framebuffer_thread);
            } else {
                framebuffer_presenter_started = 0;
                log_line("ERROR framebuffer presenter thread failed");
            }
        }
        /* v30 visibility control: use only the stock-proven primary Flip()
         * path. Independent presenter experiments targeted non-visible
         * buffers on this firmware and remain disabled until surface
         * ownership can be proven. */
        if (0 && !primary_60hz_presenter_started) {
            pthread_t presenter;
            primary_60hz_presenter_started = 1;
            if (pthread_create(&presenter, NULL, primary_60hz_presenter, NULL) == 0) {
                pthread_detach(presenter);
            } else {
                primary_60hz_presenter_started = 0;
                log_line("ERROR primary 60Hz presenter thread failed");
            }
        }
        log_line("PRIMARY_SURFACE_COMPOSITOR_ENABLED");
    }
    return result;
}
