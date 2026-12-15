/* SPDX-License-Identifier: MIT */
#ifdef NDEBUG
#error Jog IPC acceptance requires active assertions
#endif
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "../sdk/xz_jog_ipc.h"
#include "../jog_display.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#if defined(XZ_JOG_IPC_LIVE_SOCKET) && !defined(_WIN32)
#include <errno.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static void write16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void swap64(uint8_t *out, const uint8_t *in) {
    for (unsigned i = 0; i < 64u; i++) out[i] = in[i ^ 3u];
}

static void make_native_packet(unsigned side, unsigned seq_idx, unsigned cmd, unsigned number, unsigned count, uint8_t out_pkt[64]) {
    memset(out_pkt, (int)(0x10u + (seq_idx & 0x1fu)), 64u);
    out_pkt[0] = (uint8_t)(side << 4);
    out_pkt[1] = (uint8_t)cmd;
    if (cmd != 0x21u) {
        write16(out_pkt + 2, (uint16_t)number);
        write16(out_pkt + 4, (uint16_t)count);
    }
}

static void make_native_frame(unsigned side, uint16_t wire_seq, const uint8_t pkt[64], uint8_t frame[XZ_JD_FRAME]) {
    memset(frame, 0, XZ_JD_FRAME);
    frame[0] = 0x55;
    frame[1] = 0xaa;
    frame[2] = 0x01;
    frame[4] = 0x06;
    frame[5] = 0x0f;
    write16(frame + 8, wire_seq);
    swap64(frame + 12, pkt);
    frame[0x4e] = 0x40;
    frame[0x50] = 0x01;
    frame[0x53] = (uint8_t)(side << 4);
    uint32_t crc = xz_jd_crc(frame);
    memcpy(frame + 144, &crc, 4u);
}

static void prime_native(struct xz_jd *jd, unsigned side, uint64_t epoch) {
    static const uint8_t cmds[6] = { 0x21u, 0x2du, 0x30u, 0x3fu, 0x2cu, 0x33u };
    xz_jd_native_epoch(jd, epoch);
    for (unsigned f = 0; f < 6u; f++) {
        uint8_t pkt[64];
        make_native_packet(side, f + 1u, cmds[f], 1u, 1u, pkt);
        assert(xz_jd_capture(jd, pkt) == XZ_JD_OK);
    }
    assert(xz_jd_ready(jd) == 1);
}

static void test_auth_and_protocol(void) {
    struct xz_jog_ipc_header hdr = {
        .magic = XZ_JOG_IPC_MAGIC,
        .version = XZ_JOG_IPC_VERSION,
        .cmd = XZ_JOG_IPC_SET_INFO,
        .side = 1u,
        .seq = 1u,
        .payload_len = (uint32_t)sizeof(struct xz_jog_ipc_info)
    };
    struct xz_jog_ipc_info info;
    memset(&info, 0, sizeof(info));
    info.length_ms = 180000u;
    info.position_ms = 30000u;
    info.bpm_x100 = 12800u;
    info.track_bpm_x100 = 12800u;
    info.tempo_range = 10u;
    static const char key_8a[8] = "8A";
    info.key_code = xz_jd_key_code(key_8a);
    info.sync_mode = XZ_JD_SYNC_LOCKED;
    info.status_known = 1u;

    /* 1. No foreground app PID -> rejected. */
    xz_jog_ipc_set_foreground_pid(0, 0);
    assert(xz_jog_ipc_active(0) == 0);
    assert(xz_jog_ipc_handle_message_for_test(4242, 0, &hdr, (const uint8_t *)&info) != 0);
    assert(xz_jog_ipc_rejected_peers() >= 1u);

    /* 2. Authorized foreground PID vs unauthorized peer PID (and non-matching PGID). */
    xz_jog_ipc_set_foreground_pid(4242, 0);
    uint32_t before_rej = xz_jog_ipc_rejected_peers();
    assert(xz_jog_ipc_handle_message_for_test(4243, 4242, &hdr, (const uint8_t *)&info) != 0);
    assert(xz_jog_ipc_rejected_peers() == before_rej + 1u);

    /* With explicit isolated PGID, group member succeeds. */
    xz_jog_ipc_set_foreground_pid(4242, 4242);
    assert(xz_jog_ipc_handle_message_for_test(4243, 4242, &hdr, (const uint8_t *)&info) == 0);
    assert(xz_jog_ipc_active(0) == 1 && xz_jog_ipc_active(1) == 0);

    /* 3. Invalid header/bounds checks. */
    struct xz_jog_ipc_header bad = hdr;
    bad.magic = 0x11223344u;
    assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &bad, (const uint8_t *)&info) != 0);
    bad = hdr; bad.version = 99u;
    assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &bad, (const uint8_t *)&info) != 0);
    bad = hdr; bad.side = 3u;
    assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &bad, (const uint8_t *)&info) != 0);
    bad = hdr; bad.payload_len = 2049u;
    assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &bad, (const uint8_t *)&info) != 0);

    struct xz_jog_ipc_info bad_info = info;
    bad_info.position_ms = bad_info.length_ms + 1u;
    assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &hdr, (const uint8_t *)&bad_info) != 0);
    bad_info = info;
    bad_info.tempo_range = 7u;
    assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &hdr, (const uint8_t *)&bad_info) != 0);

    /* 4. Waveform encoding + artwork 0x33 packet FIFO (non-0x33 rejected). */
    struct xz_jog_ipc_wave wave_msg;
    wave_msg.header_flag = 1u;
    for (unsigned i = 0; i < XZ_JOG_IPC_WAVE_CELLS_BYTES; i++) wave_msg.rgb_cells[i] = (uint8_t)((i * 7u) & 0xffu);
    struct xz_jog_ipc_header whdr = { XZ_JOG_IPC_MAGIC, XZ_JOG_IPC_VERSION, XZ_JOG_IPC_SET_WAVE, 1u, 2u, (uint32_t)sizeof(wave_msg) };
    assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &whdr, (const uint8_t *)&wave_msg) == 0);

    uint8_t pkt[64];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x30u; pkt[1] = 0x21u; /* non-0x33 rejected */
    struct xz_jog_ipc_header ahdr = { XZ_JOG_IPC_MAGIC, XZ_JOG_IPC_VERSION, XZ_JOG_IPC_SET_ARTWORK_PACKET, 1u, 3u, 64u };
    assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &ahdr, pkt) != 0);

    /* Push 66 packets -> FIFO bounded at 64, keeps newest 64 (seq tags 3..66). */
    for (unsigned i = 1u; i <= 66u; i++) {
        memset(pkt, (int)i, sizeof(pkt));
        pkt[0] = 0x30u; pkt[1] = 0x33u; write16(pkt + 2, (uint16_t)i); write16(pkt + 4, 66u);
        assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &ahdr, pkt) == 0);
    }

    struct xz_jog_ipc_side_out side_out;
    assert(xz_jog_ipc_consume_side(0u, 1000u, &side_out) == 1);
    assert(side_out.have_snapshot && side_out.snapshot.bpm_x100 == 12800u && side_out.snapshot.captured_ms == 1000u);
    assert(side_out.snapshot.logical_deck == 3u && (side_out.snapshot.generation & (1ull << 63)));
    assert(side_out.have_wave && side_out.wave_revision == 1u);
    assert(side_out.have_art_packet && side_out.art_packet[1] == 0x33u && (side_out.art_packet[0] >> 4) == 1u);
    assert((side_out.art_packet[2] | ((unsigned)side_out.art_packet[3] << 8)) == 3u);

    /* 5. Full xz_jd_prepare_app -> XZ_JD_EXTRA_CLEAR -> art FIFO -> info/wave -> RELEASE -> native restore. */
    static uint8_t storage[XZ_JD_STORAGE_BYTES];
    struct xz_jd jd;
    assert(xz_jd_init(&jd, 1u, storage, sizeof(storage), 1000u) == XZ_JD_OK);
    prime_native(&jd, 1u, 101u);

    uint8_t native_pkt[64], native_frame[XZ_JD_FRAME];
    make_native_packet(1u, 9u, 0x21u, 1u, 1u, native_pkt);
    make_native_frame(1u, 100u, native_pkt, native_frame);

    /* 5 clear frames emit clear packets stamped with physical side 1 and leave stock status untouched. */
    struct xz_jd_transaction tx;
    for (unsigned step = 0; step < 5u; step++) {
        make_native_frame(1u, (uint16_t)(101u + step), native_pkt, native_frame);
        assert(xz_jog_ipc_consume_side(0u, 1000u + step * 10u, &side_out) == 1);
        int res = xz_jd_prepare_app(&jd, native_frame, &side_out.snapshot, 1000u + step * 10u,
                                    &side_out.wave, side_out.wave_revision,
                                    side_out.have_art_packet ? side_out.art_packet : NULL, &tx);
        assert(res == XZ_JD_OK && tx.phase_before == XZ_JD_EXTRA_CLEAR);
        assert((tx.frame[0x53] >> 4) == 1u && tx.frame[0x50] == 0x01u);
        xz_jd_commit(&jd, &tx);
    }
    /* Artwork packet was NOT prematurely dropped during XZ_JD_EXTRA_CLEAR! */
    assert(xz_jog_ipc_consume_side(0u, 1060u, &side_out) == 1 && side_out.have_art_packet);
    assert((side_out.art_packet[2] | ((unsigned)side_out.art_packet[3] << 8)) == 3u);

    /* Now in XZ_JD_EXTRA: emits art packet 3..66 in order, popping each after commit. */
    for (unsigned expect = 3u; expect <= 66u; expect++) {
        make_native_frame(1u, (uint16_t)(110u + expect), native_pkt, native_frame);
        assert(xz_jog_ipc_consume_side(0u, 1100u + expect * 10u, &side_out) == 1);
        assert(side_out.have_art_packet);
        assert((side_out.art_packet[2] | ((unsigned)side_out.art_packet[3] << 8)) == expect);
        int res = xz_jd_prepare_app(&jd, native_frame, &side_out.snapshot, 1100u + expect * 10u,
                                    &side_out.wave, side_out.wave_revision, side_out.art_packet, &tx);
        assert(res == XZ_JD_OK && tx.phase_before == XZ_JD_EXTRA);
        uint8_t emitted_pkt[64];
        swap64(emitted_pkt, tx.frame + 12);
        assert(emitted_pkt[1] == 0x33u && (emitted_pkt[0] >> 4) == 1u);
        assert((emitted_pkt[2] | ((unsigned)emitted_pkt[3] << 8)) == expect);
        assert((tx.frame[0x53] >> 4) == 1u);
        xz_jd_commit(&jd, &tx);
        xz_jog_ipc_pop_art(0u, side_out.art_seq);
    }

    /* FIFO drained -> next frame emits info/wave packet (0x21 then 0x2c). */
    make_native_frame(1u, 200u, native_pkt, native_frame);
    assert(xz_jog_ipc_consume_side(0u, 2000u, &side_out) == 1 && !side_out.have_art_packet);
    assert(xz_jd_prepare_app(&jd, native_frame, &side_out.snapshot, 2000u,
                             &side_out.wave, side_out.wave_revision, NULL, &tx) == XZ_JD_OK);
    uint8_t info_out[64];
    swap64(info_out, tx.frame + 12);
    assert(info_out[1] == 0x21u && (info_out[0] >> 4) == 1u);
    xz_jd_commit(&jd, &tx);

    /* CLEAR drops wave/art/info but keeps active; RELEASE restores stock via NATIVE_CLEAR -> REPLAY -> NATIVE. */
    struct xz_jog_ipc_header chdr = { XZ_JOG_IPC_MAGIC, XZ_JOG_IPC_VERSION, XZ_JOG_IPC_CLEAR, 1u, 100u, 0u };
    assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &chdr, NULL) == 0);
    assert(xz_jog_ipc_active(0) == 1);
    assert(xz_jog_ipc_consume_side(0u, 2010u, &side_out) == 1 && !side_out.have_snapshot && !side_out.have_wave && !side_out.have_art_packet);

    struct xz_jog_ipc_header rhdr = { XZ_JOG_IPC_MAGIC, XZ_JOG_IPC_VERSION, XZ_JOG_IPC_RELEASE, 0u, 101u, 0u };
    assert(xz_jog_ipc_handle_message_for_test(4242, 4242, &rhdr, NULL) == 0);
    assert(xz_jog_ipc_active(0) == 0 && xz_jog_ipc_active(1) == 0);

    /* Stock prepare restores: 5 NATIVE_CLEAR frames, 6 REPLAY frames -> returns to NATIVE. */
    for (unsigned i = 0; i < 12u && jd.phase != XZ_JD_NATIVE; i++) {
        make_native_frame(1u, (uint16_t)(210u + i), native_pkt, native_frame);
        assert(xz_jd_prepare(&jd, native_frame, 1u, NULL, 2020u + i * 10u, NULL, 0u, &tx) == XZ_JD_OK);
        xz_jd_commit(&jd, &tx);
    }
    assert(jd.phase == XZ_JD_NATIVE);

    /* Clear fg pid cleans up cleanly. */
    xz_jog_ipc_set_foreground_pid(0, 0);
    puts("PASS jog app IPC protocol, auth, FIFO, prepare_app, and native restore");
}

#if defined(XZ_JOG_IPC_LIVE_SOCKET) && !defined(_WIN32)
static int send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

static void run_child_client(const char *sock_path, const struct xz_jog_ipc_info *info) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) _exit(2);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, sock_path, strlen(sock_path) + 1u);
    if (connect(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0) { close(fd); _exit(3); }
    struct xz_jog_ipc_header hdr = { XZ_JOG_IPC_MAGIC, XZ_JOG_IPC_VERSION, XZ_JOG_IPC_SET_INFO, 2u, 1u, (uint32_t)sizeof(*info) };
    if (send_all(fd, &hdr, sizeof(hdr)) != 0 || send_all(fd, info, sizeof(*info)) != 0) { close(fd); _exit(4); }
    usleep(50000);
    close(fd);
    _exit(0);
}

static void test_live_socket(void) {
    char sock_path[128];
    snprintf(sock_path, sizeof(sock_path), "/tmp/xz-jog-ipc-test-%ld.sock", (long)getpid());
    unlink(sock_path);
    assert(xz_jog_ipc_start(sock_path) == 0);
    struct stat st;
    assert(lstat(sock_path, &st) == 0 && S_ISSOCK(st.st_mode) && (st.st_mode & 0777) == 0600);

    struct xz_jog_ipc_info info;
    memset(&info, 0, sizeof(info));
    info.length_ms = 240000u;
    info.position_ms = 12000u;
    info.bpm_x100 = 13200u;
    info.tempo_range = 6u;
    info.status_known = 1u;

    /* Unauthorized child must be rejected by SO_PEERCRED. */
    uint32_t rej_before = xz_jog_ipc_rejected_peers();
    pid_t unauth = fork();
    assert(unauth >= 0);
    if (unauth == 0) run_child_client(sock_path, &info);
    int wstatus = 0;
    assert(waitpid(unauth, &wstatus, 0) == unauth);
    assert(xz_jog_ipc_rejected_peers() == rej_before + 1u);
    assert(xz_jog_ipc_active(1u) == 0);

    /* Authorized child PID via shared AF_UNIX socket. */
    int pfd[2];
    assert(pipe(pfd) == 0);
    pid_t auth = fork();
    assert(auth >= 0);
    if (auth == 0) {
        close(pfd[1]);
        uint8_t b;
        while (read(pfd[0], &b, 1u) < 0 && errno == EINTR) {}
        close(pfd[0]);
        run_child_client(sock_path, &info);
    }
    close(pfd[0]);
    xz_jog_ipc_set_foreground_pid((int32_t)auth, 0);
    uint8_t go = 1u;
    assert(write(pfd[1], &go, 1u) == 1);
    close(pfd[1]);

    int active_seen = 0;
    for (int tries = 0; tries < 100; tries++) {
        if (xz_jog_ipc_active(1u)) { active_seen = 1; break; }
        usleep(5000);
    }
    assert(active_seen == 1);
    struct xz_jog_ipc_side_out out;
    assert(xz_jog_ipc_consume_side(1u, 5000u, &out) == 1);
    assert(out.have_snapshot && out.snapshot.bpm_x100 == 13200u && out.snapshot.logical_deck == 4u);

    assert(waitpid(auth, &wstatus, 0) == auth && WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0);
    /* Foreground exit clears override and restores stock ownership. */
    xz_jog_ipc_set_foreground_pid(0, 0);
    assert(xz_jog_ipc_active(1u) == 0);

    xz_jog_ipc_stop();
    assert(lstat(sock_path, &st) != 0);
    puts("PASS live AF_UNIX SO_PEERCRED socket test");
}
#endif

int main(void) {
    test_auth_and_protocol();
#if defined(XZ_JOG_IPC_LIVE_SOCKET) && !defined(_WIN32)
    test_live_socket();
#endif
    return 0;
}
