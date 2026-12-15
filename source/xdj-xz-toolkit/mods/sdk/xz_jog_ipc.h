/* SPDX-License-Identifier: MIT */
#ifndef XZ_JOG_IPC_H
#define XZ_JOG_IPC_H

#include <stddef.h>
#include <stdint.h>
#include "../jog_display.h"

#define XZ_JOG_IPC_SOCKET "/tmp/xz-mods-jog.sock"
#define XZ_JOG_IPC_MAGIC 0x474f4a58u
#define XZ_JOG_IPC_VERSION 1u
#define XZ_JOG_IPC_WAVE_CELLS_BYTES 1800u
#define XZ_JOG_IPC_ART_FIFO_CAP 64u

enum xz_jog_ipc_cmd {
    XZ_JOG_IPC_SET_INFO = 1u,
    XZ_JOG_IPC_SET_WAVE = 2u,
    XZ_JOG_IPC_SET_ARTWORK_PACKET = 3u,
    XZ_JOG_IPC_CLEAR = 4u,
    XZ_JOG_IPC_RELEASE = 5u
};

struct xz_jog_ipc_header {
    uint32_t magic;
    uint32_t version;
    uint32_t cmd;
    uint32_t side;
    uint32_t seq;
    uint32_t payload_len;
};

struct xz_jog_ipc_info {
    uint32_t position_ms;
    uint32_t length_ms;
    uint32_t loop_in_ms;
    uint32_t loop_out_ms;
    int16_t tempo_rate;
    uint16_t bpm_x100;
    uint16_t track_bpm_x100;
    uint8_t tempo_range;
    uint8_t key_code;
    uint8_t sync_mode;
    uint8_t paused;
    uint8_t cued;
    uint8_t master;
    uint8_t vinyl_mode;
    uint8_t master_tempo;
    uint8_t remain;
    uint8_t slip;
    uint8_t loop_active;
    uint8_t status_known;
    uint8_t reserved[2];
};

struct xz_jog_ipc_wave {
    uint32_t header_flag;
    uint8_t rgb_cells[XZ_JOG_IPC_WAVE_CELLS_BYTES];
};

struct xz_jog_ipc_side_out {
    int have_snapshot;
    struct xz_jd_snapshot snapshot;
    int have_wave;
    uint32_t wave_revision;
    struct xz_jd_wave wave;
    int have_art_packet;
    uint32_t art_seq;
    uint8_t art_packet[XZ_JD_PACKET];
};

int xz_jog_ipc_start(const char *socket_path);
void xz_jog_ipc_stop(void);
void xz_jog_ipc_set_foreground_pid(int32_t pid, int32_t pgid);
int xz_jog_ipc_active(unsigned side_idx);
/* Non-blocking for the real-time jog thread: returns 1 if active & copied, 0 if inactive, -1 if mutex contended. */
int xz_jog_ipc_consume_side(unsigned side_idx, uint64_t now_ms, struct xz_jog_ipc_side_out *out);
void xz_jog_ipc_pop_art(unsigned side_idx, uint32_t art_seq);

/* Counters and synthetic peer-message entrypoint for host tests. */
uint32_t xz_jog_ipc_rejected_peers(void);
int xz_jog_ipc_handle_message_for_test(int32_t peer_pid, int32_t peer_pgid,
                                       const struct xz_jog_ipc_header *hdr,
                                       const uint8_t *payload);

#endif
