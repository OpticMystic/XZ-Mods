#ifndef XZ_JOG_DISPLAY_H
#define XZ_JOG_DISPLAY_H
#include <stddef.h>
#include <stdint.h>
#include "jog_display_wave.h"

#define XZ_JD_FRAME 148u
#define XZ_JD_PACKET 64u
#define XZ_JD_FAMILIES 6u
#define XZ_JD_WAVE_PACKETS 128u
#define XZ_JD_ART_PACKETS 4784u
#define XZ_JD_STORAGE_BYTES ((4u+XZ_JD_WAVE_PACKETS+XZ_JD_ART_PACKETS)*2u*XZ_JD_PACKET)

enum xz_jd_result { XZ_JD_OK, XZ_JD_NOT_READY, XZ_JD_BAD_INPUT, XZ_JD_UNSUPPORTED, XZ_JD_RESTORING, XZ_JD_STALE };
enum xz_jd_phase { XZ_JD_NATIVE, XZ_JD_EXTRA_CLEAR, XZ_JD_EXTRA, XZ_JD_NATIVE_CLEAR, XZ_JD_REPLAY };
/* The jog MCU draws every layout itself. The player picks one with bits 4-5 of frame byte 7 and sends the
 * cover as the original JPEG file. Values as stock 1.26 writes them (JogCpuCom::setJogDispMode, 0x258bf4). */
enum xz_jd_layout { XZ_JD_LAYOUT_INFO=0, XZ_JD_LAYOUT_SIMPLE=1, XZ_JD_LAYOUT_ARTWORK=2 };
/* UTILITY > JOG DISPLAY MODE as its getter returns it (UiGetUtilJogDisplayMode). */
enum xz_jd_setting { XZ_JD_SETTING_UNKNOWN=-1, XZ_JD_SETTING_AUTO=0, XZ_JD_SETTING_INFO=1, XZ_JD_SETTING_SIMPLE=2, XZ_JD_SETTING_ARTWORK=3 };
/* 0: stock AUTO (SIMPLE, or INFO while BROWSE has a keyboard open). 1: AUTO shows ARTWORK when there is a cover. */
#ifndef XZ_JD_AUTO_PREFERS_ARTWORK
#define XZ_JD_AUTO_PREFERS_ARTWORK 0
#endif
/* The one place that picks the layout of a software deck. native is stock's own choice for this frame, and stock
 * never looks at the cover: a track without one gets the layout of the setting, as on decks 1 and 2. */
enum xz_jd_layout xz_jd_layout_for(unsigned native,int setting,int art_shown);
#define XZ_JD_ART_PAYLOAD 58u
/* Stock's producer (Ui_SetJogArtworkData, 0xed8d0): a 24-bit file length, then the file, 58 bytes a packet. */
#define XZ_JD_ART_MAX_BYTES (XZ_JD_ART_PACKETS*XZ_JD_ART_PAYLOAD-3u)
enum xz_jd_art_state { XZ_JD_ART_NONE, XZ_JD_ART_BUSY, XZ_JD_ART_READY };
/* Valid for one prepare call only. BUSY keeps the sending position: the owner of the bytes is writing. */
struct xz_jd_art { enum xz_jd_art_state state; const uint8_t *jpeg; uint32_t bytes, revision; };
unsigned xz_jd_art_packets(uint32_t bytes); /* 0 if stock would refuse the size */
int xz_jd_art_packet(const uint8_t *jpeg,uint32_t bytes,unsigned side,unsigned index,uint8_t out[64]);
enum xz_jd_sync_mode { XZ_JD_SYNC_OFF=0, XZ_JD_SYNC_LOCKED=1, XZ_JD_SYNC_BLINK=2 };
/* One cue mark as the display takes it. color: stock's palette index (xz_jd_color). */
enum xz_jd_mark_kind { XZ_JD_MARK_NONE=0, XZ_JD_MARK_CUE=1, XZ_JD_MARK_LOOP=2 };
struct xz_jd_mark { uint32_t ms:23, kind:2, color:7; }; /* a track is shorter than 128 minutes */
#define XZ_JD_HOT_MARKS 8u
#define XZ_JD_MEMORY_MARKS 10u /* stock sends the first ten */
struct xz_jd_marks { struct xz_jd_mark hot[XZ_JD_HOT_MARKS], stored[XZ_JD_HOT_MARKS], memory[XZ_JD_MEMORY_MARKS]; };
struct xz_jd_snapshot {
    uint64_t generation, captured_ms;
    uint32_t position_ms, length_ms;
    uint8_t logical_deck, paused;
    int16_t tempo_rate; /* Exact signed UiGetPlayTempoRate wire units. */
    uint8_t tempo_range, vinyl_mode, master_tempo, tempo_known;
    uint8_t status_known, cued, master, sync_mode, loop_active, slip;
    uint8_t loop_edit, slip_active; /* Owned button-lamp state; no loop time wire conversion. */
    uint16_t bpm_x100, track_bpm_x100;
    uint8_t key_code; /* Qualified native spelling code; 0 clears unknown/missing key. */
    uint8_t remain; /* Native TIME MODE flag; position remains elapsed milliseconds. */
    uint8_t held_playing; /* Transport is still PLAY while Vinyl holds its audio. */
    uint32_t loop_in_ms, loop_out_ms; /* also the loop RELOOP returns to (loop_kept) */
    uint8_t cue_known; uint32_t cue_ms; /* current cue */
    uint8_t deck_modes;  /* the fields below are read; 0 keeps the packet of a source that has none (USB apps) */
    uint8_t auto_cue, touch, cue_play, loop_kept, grid;
    uint8_t quantize, quantize_den; /* 1, 2, 4, 8: QUANTIZE BEAT VALUE 1/n; 0 unknown */
    uint8_t on_air, ring_flash;     /* the channel is live and ON AIR DISPLAY is on; JOG RING INDICATOR is on */
    uint32_t slip_ms;               /* where the background plays while slip_active */
    int16_t scan_x10;               /* SEARCH's scan speed in tenths, negative backwards; 0 not scanning */
    struct xz_jd_marks marks;
};
struct xz_jd_family {
    uint8_t *bank[2];
    uint16_t capacity, count, building_count, next, replay;
    uint32_t version, replay_version;
    uint8_t active, complete;
};
/* A flashing lamp starts lit when its state begins, as stock's LedStat keeps it. */
struct xz_jd_flash { uint32_t since_ms; uint16_t half_ms; };
enum xz_jd_flasher { XZ_JD_FLASH_PLAY, XZ_JD_FLASH_CUE, XZ_JD_FLASH_LOOP, XZ_JD_FLASH_RING, XZ_JD_FLASH_ON_AIR, XZ_JD_FLASHES };
#define XZ_JD_MARK_FAMILIES 3u
/* The needle while SEARCH scans, in 1/255 turns: where the scan began, the shift that keeps a speed change smooth. */
struct xz_jd_needle { uint32_t since_ms; uint16_t scan; uint8_t from, shift; };
/* The modes of a deck without a track; stock lights them all the same. */
struct xz_jd_idle { uint8_t known, vinyl, slip, master_tempo, remain, auto_cue; };
struct xz_jd {
    struct xz_jd_family family[XZ_JD_FAMILIES];
    uint64_t native_epoch, software_generation;
    uint32_t freshness_ms;
    uint16_t observed_sequence, wire_sequence;
    uint8_t physical_side, selected, clear_next, replay_family, replay_ticks;
    uint8_t observed, ever_owned, unavailable;
    enum xz_jd_phase phase;
    const struct xz_jd_wave *software_wave; /* side-owned immutable value, not producer storage */
    uint32_t wave_revision;
    uint16_t wave_next;
    uint8_t wave_since_info,after_info,have_info,native_pending;
    uint64_t last_info_ms;
    struct xz_jd_snapshot last_info;
    uint32_t art_bytes,art_revision;  /* the cover being sent; identity only, never its memory */
    uint16_t art_next;                /* packets already sent since the last clear */
    int8_t setting; uint8_t layout;
    struct xz_jd_flash flash[XZ_JD_FLASHES];
    struct xz_jd_idle idle;
    struct xz_jd_needle needle;
    struct xz_jd_marks marks_shown;  /* the marks the display holds, by kind of mark in marks_sent (bits) */
    uint32_t marks_length_ms; uint8_t marks_sent;
};
struct xz_jd_transaction { struct xz_jd next; uint8_t frame[XZ_JD_FRAME]; int result,selected,phase_before; };

/* All calls belong to the native serializer owner thread. Storage remains owned
 * by this state until shutdown. No allocation, locks, syscalls or device I/O. */
int xz_jd_init(struct xz_jd *, unsigned physical_side, void *storage, size_t storage_bytes, uint32_t freshness_ms);
/* Call with an authoritative native media identity/generation, before packets
 * for that media are observed. Packet track number alone is not an identity. */
void xz_jd_native_epoch(struct xz_jd *, uint64_t epoch);
/* Optional owner-thread priming from a complete native cached producer batch.
 * Streaming observation inside step uses the same validated packet format. */
int xz_jd_capture(struct xz_jd *, const uint8_t packet[XZ_JD_PACKET]);
int xz_jd_ready(const struct xz_jd *);
int xz_jd_select(struct xz_jd *, unsigned logical_deck, const struct xz_jd_snapshot *, uint64_t now_ms);
/* Keep software control assignment visible while its track telemetry is absent.
   Emits clear/unavailable packets, never the hidden native deck's live state. */
int xz_jd_select_unavailable(struct xz_jd *, unsigned logical_deck);
/* Input must be ORIGINAL output of native assemble, before previous overrides.
 * A stale software snapshot keeps logical ownership but clears displayed data.
 * Native frame routing/configuration is retained; only proven display fields
 * are changed. Certified PC/HID ownership is returned without mutation; uncertified LINK
 * selection is accepted only with the native local secondary block. */
int xz_jd_step(struct xz_jd *, const uint8_t native_frame[XZ_JD_FRAME], const struct xz_jd_snapshot *, uint64_t now_ms, uint8_t output[XZ_JD_FRAME]);
/* Native observation survives a rejected proposal. Emission state advances only
   on commit. wave belongs to this side until replaced under its owner guard. */
int xz_jd_prepare(struct xz_jd *,const uint8_t native_frame[XZ_JD_FRAME],unsigned selected,
 const struct xz_jd_snapshot *,uint64_t now_ms,const struct xz_jd_wave *,uint32_t wave_revision,
 struct xz_jd_transaction *);
/* As xz_jd_prepare, with the loaded track's cover (NULL: none) and the UTILITY setting. */
int xz_jd_prepare_assets(struct xz_jd *,const uint8_t native_frame[XZ_JD_FRAME],unsigned selected,
 const struct xz_jd_snapshot *,uint64_t now_ms,const struct xz_jd_wave *,uint32_t wave_revision,
 const struct xz_jd_art *,int setting,struct xz_jd_transaction *);
int xz_jd_prepare_app(struct xz_jd *,const uint8_t native_frame[XZ_JD_FRAME],
 const struct xz_jd_snapshot *,uint64_t now_ms,const struct xz_jd_wave *,uint32_t wave_revision,
 const uint8_t *art_packet_64,struct xz_jd_transaction *);
void xz_jd_commit(struct xz_jd *,const struct xz_jd_transaction *);
uint32_t xz_jd_crc(const uint8_t payload[144]);
uint8_t xz_jd_key_code(const char key[8]);
/* Stock's index for a hot cue colour (0xRRGGBB): its position in stock's table of 64, 0 when it is not there. */
uint8_t xz_jd_color(uint32_t rgb);
/* The number stock gives a loop length in beats (1/64 to 512): 1 when the length is no beat size. */
uint8_t xz_jd_loop_size(uint32_t length_ms,uint32_t bpm_x100);
void xz_jd_clear_packet(unsigned logical_deck, unsigned family, uint8_t output[64]);
#endif
