/* SPDX-License-Identifier: MIT */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "xz_jog_ipc.h"
#include "../xz_mutex.h"
#include "../xz_thread.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>
#endif

_Static_assert(sizeof(struct xz_jog_ipc_header) == 24u, "xz_jog_ipc_header must be 24 bytes");
_Static_assert(sizeof(struct xz_jog_ipc_info) == 36u, "xz_jog_ipc_info must be 36 bytes");
_Static_assert(sizeof(struct xz_jog_ipc_wave) == 1804u, "xz_jog_ipc_wave must be 1804 bytes");

enum {
    XZ_JOG_IPC_MAX_CLIENTS = 4,
    XZ_JOG_IPC_MAX_PAYLOAD = 2048u
};

struct ipc_art_entry {
    uint32_t seq;
    uint8_t packet[XZ_JD_PACKET];
};

struct ipc_side_state {
    int active;
    int have_snapshot;
    uint64_t generation;
    struct xz_jd_snapshot snapshot;
    int have_wave;
    uint32_t wave_revision;
    struct xz_jd_wave wave;
    struct ipc_art_entry art_ring[XZ_JOG_IPC_ART_FIFO_CAP];
    uint32_t art_head;
    uint32_t art_count;
    uint32_t art_seq;
};

#ifndef _WIN32
struct ipc_client {
    int fd;
    size_t used;
    uint8_t buf[sizeof(struct xz_jog_ipc_header) + XZ_JOG_IPC_MAX_PAYLOAD];
};
#endif

static struct {
    pthread_mutex_t lock;
    int started;
    int thread_created;
    atomic_int stopping;
    atomic_uint active_mask;
    atomic_uint rejected_peers;
    pthread_t worker;
    int32_t fg_pid;
    int32_t fg_pgid;
    uint64_t generation_clock;
    struct ipc_side_state side[2];
#ifndef _WIN32
    char socket_path[256];
    int listen_fd;
    int wake_pipe[2];
    struct ipc_client clients[XZ_JOG_IPC_MAX_CLIENTS];
#endif
} g_ipc = {
    .lock = XZ_MUTEX_INITIALIZER,
    .generation_clock = 1u,
#ifndef _WIN32
    .listen_fd = -1,
    .wake_pipe = { -1, -1 }
#endif
};

static void sync_active_mask_locked(void) {
    unsigned mask = 0;
    if (g_ipc.fg_pid > 0) {
        if (g_ipc.side[0].active) mask |= 1u;
        if (g_ipc.side[1].active) mask |= 2u;
    }
    atomic_store_explicit(&g_ipc.active_mask, mask, memory_order_release);
}

static void clear_side_locked(unsigned side_idx, int keep_active) {
    if (side_idx >= 2u) return;
    struct ipc_side_state *s = &g_ipc.side[side_idx];
    uint64_t gen = s->generation;
    uint32_t wrev = s->wave_revision;
    uint32_t aseq = s->art_seq;
    memset(s, 0, sizeof(*s));
    s->generation = gen;
    s->wave_revision = wrev;
    s->art_seq = aseq;
    s->active = keep_active ? 1 : 0;
}

static uint64_t next_generation_locked(void) {
    uint64_t g = ++g_ipc.generation_clock;
    if (!g) g = ++g_ipc.generation_clock;
    return 0x8000000000000000ull | g;
}

static int valid_tempo_range(uint8_t r) {
    return r == 0u || r == 6u || r == 10u || r == 16u || r == 100u;
}

static int apply_message_locked(unsigned side_idx, uint32_t cmd, const uint8_t *payload, uint32_t payload_len) {
    struct ipc_side_state *s = &g_ipc.side[side_idx];
    switch (cmd) {
    case XZ_JOG_IPC_SET_INFO: {
        if (payload_len != sizeof(struct xz_jog_ipc_info)) return -1;
        struct xz_jog_ipc_info in;
        memcpy(&in, payload, sizeof(in));
        if (in.length_ms >= 128u * 60000u || in.position_ms > in.length_ms) return -1;
        if (!valid_tempo_range(in.tempo_range) || in.sync_mode > XZ_JD_SYNC_BLINK) return -1;
        if (in.loop_active && in.loop_out_ms <= in.loop_in_ms) return -1;
        if (!s->active || !s->have_snapshot || !s->generation) {
            s->generation = next_generation_locked();
        }
        struct xz_jd_snapshot snap;
        memset(&snap, 0, sizeof(snap));
        snap.generation = s->generation;
        snap.logical_deck = (uint8_t)(side_idx + 1u + 2u);
        snap.position_ms = in.position_ms;
        snap.length_ms = in.length_ms;
        snap.loop_in_ms = in.loop_in_ms;
        snap.loop_out_ms = in.loop_out_ms;
        snap.tempo_rate = in.tempo_rate;
        snap.bpm_x100 = in.bpm_x100;
        snap.track_bpm_x100 = in.track_bpm_x100;
        snap.tempo_range = in.tempo_range;
        snap.key_code = in.key_code;
        snap.sync_mode = in.sync_mode;
        snap.paused = in.paused ? 1u : 0u;
        snap.cued = in.cued ? 1u : 0u;
        snap.master = in.master ? 1u : 0u;
        snap.vinyl_mode = in.vinyl_mode ? 1u : 0u;
        snap.master_tempo = in.master_tempo ? 1u : 0u;
        snap.remain = in.remain ? 1u : 0u;
        snap.slip = in.slip ? 1u : 0u;
        snap.loop_active = in.loop_active ? 1u : 0u;
        snap.status_known = in.status_known ? 1u : 0u;
        snap.tempo_known = 1u;
        s->snapshot = snap;
        s->have_snapshot = 1;
        s->active = 1;
        sync_active_mask_locked();
        return 0;
    }
    case XZ_JOG_IPC_SET_WAVE: {
        if (payload_len != sizeof(struct xz_jog_ipc_wave)) return -1;
        struct xz_jog_ipc_wave w;
        memcpy(&w, payload, sizeof(w));
        xz_jd_wave_encode_rgb(w.rgb_cells, w.header_flag, &s->wave);
        s->wave_revision++;
        if (!s->wave_revision) s->wave_revision = 1u;
        s->have_wave = 1;
        if (!s->active) {
            if (!s->generation) s->generation = next_generation_locked();
            s->active = 1;
            sync_active_mask_locked();
        }
        return 0;
    }
    case XZ_JOG_IPC_SET_ARTWORK_PACKET: {
        if (payload_len != XZ_JD_PACKET || !payload) return -1;
        if (payload[1] != 0x33u) return -1;
        if (s->art_count >= XZ_JOG_IPC_ART_FIFO_CAP) {
            s->art_head = (s->art_head + 1u) % XZ_JOG_IPC_ART_FIFO_CAP;
            s->art_count--;
        }
        uint32_t tail = (s->art_head + s->art_count) % XZ_JOG_IPC_ART_FIFO_CAP;
        s->art_seq++;
        if (!s->art_seq) s->art_seq = 1u;
        s->art_ring[tail].seq = s->art_seq;
        memcpy(s->art_ring[tail].packet, payload, XZ_JD_PACKET);
        s->art_ring[tail].packet[0] = (uint8_t)((payload[0] & 0x0fu) | ((side_idx + 1u) << 4));
        s->art_count++;
        if (!s->active) {
            if (!s->generation) s->generation = next_generation_locked();
            s->active = 1;
            sync_active_mask_locked();
        }
        return 0;
    }
    case XZ_JOG_IPC_CLEAR:
        if (payload_len != 0u) return -1;
        s->generation = next_generation_locked();
        clear_side_locked(side_idx, s->active);
        sync_active_mask_locked();
        return 0;
    case XZ_JOG_IPC_RELEASE:
        if (payload_len != 0u) return -1;
        clear_side_locked(side_idx, 0);
        sync_active_mask_locked();
        return 0;
    default:
        return -1;
    }
}

static int dispatch_message_locked(const struct xz_jog_ipc_header *hdr, const uint8_t *payload) {
    if (!hdr || hdr->magic != XZ_JOG_IPC_MAGIC || hdr->version != XZ_JOG_IPC_VERSION) return -1;
    if (hdr->payload_len > XZ_JOG_IPC_MAX_PAYLOAD) return -1;
    if (g_ipc.fg_pid <= 0) return -1;
    if (hdr->cmd == XZ_JOG_IPC_CLEAR || hdr->cmd == XZ_JOG_IPC_RELEASE) {
        if (hdr->side == 0u) {
            if (apply_message_locked(0u, hdr->cmd, payload, hdr->payload_len) != 0) return -1;
            return apply_message_locked(1u, hdr->cmd, payload, hdr->payload_len);
        }
        if (hdr->side != 1u && hdr->side != 2u) return -1;
        return apply_message_locked(hdr->side - 1u, hdr->cmd, payload, hdr->payload_len);
    }
    if (hdr->side != 1u && hdr->side != 2u) return -1;
    return apply_message_locked(hdr->side - 1u, hdr->cmd, payload, hdr->payload_len);
}

static int peer_authorized_values(int32_t fg_pid, int32_t fg_pgid, int32_t peer_pid, int32_t peer_pgid) {
    if (fg_pid <= 0 || peer_pid <= 0) return 0;
    if (peer_pid == fg_pid) return 1;
    if (fg_pgid > 0 && peer_pgid == fg_pgid) return 1;
    return 0;
}

int xz_jog_ipc_handle_message_for_test(int32_t peer_pid, int32_t peer_pgid,
                                       const struct xz_jog_ipc_header *hdr,
                                       const uint8_t *payload) {
    pthread_mutex_lock(&g_ipc.lock);
    if (!peer_authorized_values(g_ipc.fg_pid, g_ipc.fg_pgid, peer_pid, peer_pgid)) {
        pthread_mutex_unlock(&g_ipc.lock);
        atomic_fetch_add_explicit(&g_ipc.rejected_peers, 1u, memory_order_relaxed);
        return -1;
    }
    int rc = dispatch_message_locked(hdr, payload);
    pthread_mutex_unlock(&g_ipc.lock);
    return rc;
}

uint32_t xz_jog_ipc_rejected_peers(void) {
    return atomic_load_explicit(&g_ipc.rejected_peers, memory_order_relaxed);
}

int xz_jog_ipc_active(unsigned side_idx) {
    if (side_idx >= 2u) return 0;
    return (atomic_load_explicit(&g_ipc.active_mask, memory_order_acquire) & (1u << side_idx)) != 0u;
}

int xz_jog_ipc_consume_side(unsigned side_idx, uint64_t now_ms, struct xz_jog_ipc_side_out *out) {
    if (side_idx >= 2u || !out) return 0;
    memset(out, 0, sizeof(*out));
    if (!xz_jog_ipc_active(side_idx)) return 0;
    if (pthread_mutex_trylock(&g_ipc.lock) != 0) return -1;
    int res = 0;
    if (g_ipc.fg_pid > 0 && g_ipc.side[side_idx].active) {
        const struct ipc_side_state *s = &g_ipc.side[side_idx];
        out->have_snapshot = s->have_snapshot;
        if (s->have_snapshot) {
            out->snapshot = s->snapshot;
            out->snapshot.captured_ms = now_ms;
        }
        out->have_wave = s->have_wave;
        if (s->have_wave) {
            out->wave_revision = s->wave_revision;
            out->wave = s->wave;
        }
        if (s->art_count > 0u) {
            const struct ipc_art_entry *e = &s->art_ring[s->art_head];
            out->have_art_packet = 1;
            out->art_seq = e->seq;
            memcpy(out->art_packet, e->packet, XZ_JD_PACKET);
        }
        res = 1;
    }
    pthread_mutex_unlock(&g_ipc.lock);
    return res;
}

void xz_jog_ipc_pop_art(unsigned side_idx, uint32_t art_seq) {
    if (side_idx >= 2u || !art_seq) return;
    if (pthread_mutex_trylock(&g_ipc.lock) != 0) return;
    struct ipc_side_state *s = &g_ipc.side[side_idx];
    if (s->art_count > 0u && s->art_ring[s->art_head].seq == art_seq) {
        s->art_head = (s->art_head + 1u) % XZ_JOG_IPC_ART_FIFO_CAP;
        s->art_count--;
    }
    pthread_mutex_unlock(&g_ipc.lock);
}

#ifndef _WIN32
static void wake_worker(void) {
    if (g_ipc.wake_pipe[1] >= 0) {
        uint8_t byte = 1u;
        while (write(g_ipc.wake_pipe[1], &byte, 1u) < 0 && errno == EINTR) {}
    }
}

static void close_client(struct ipc_client *c) {
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    c->used = 0;
}

static void close_all_clients_locked(void) {
    for (int i = 0; i < XZ_JOG_IPC_MAX_CLIENTS; i++) close_client(&g_ipc.clients[i]);
}

static int peer_is_authorized_fd(int fd, int32_t fg_pid, int32_t fg_pgid) {
    struct ucred cred;
    socklen_t len = (socklen_t)sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0 || len != sizeof(cred)) return 0;
    pid_t p = (pid_t)cred.pid;
    if (p <= 0) return 0;
    int32_t pgid = (int32_t)getpgid(p);
    return peer_authorized_values(fg_pid, fg_pgid, (int32_t)p, pgid);
}

static void accept_client_locked(void) {
    for (;;) {
        int cfd = accept(g_ipc.listen_fd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            return;
        }
        (void)fcntl(cfd, F_SETFD, FD_CLOEXEC);
        if (!peer_is_authorized_fd(cfd, g_ipc.fg_pid, g_ipc.fg_pgid)) {
            close(cfd);
            atomic_fetch_add_explicit(&g_ipc.rejected_peers, 1u, memory_order_relaxed);
            continue;
        }
        int flags = fcntl(cfd, F_GETFL, 0);
        if (flags >= 0) (void)fcntl(cfd, F_SETFL, flags | O_NONBLOCK);
        int slot = -1;
        for (int i = 0; i < XZ_JOG_IPC_MAX_CLIENTS; i++) {
            if (g_ipc.clients[i].fd < 0) { slot = i; break; }
        }
        if (slot < 0) {
            close(cfd);
            continue;
        }
        g_ipc.clients[slot].fd = cfd;
        g_ipc.clients[slot].used = 0;
    }
}

static void service_client_locked(struct ipc_client *c) {
    for (;;) {
        if (c->used >= sizeof(c->buf)) { close_client(c); return; }
        ssize_t n = recv(c->fd, c->buf + c->used, sizeof(c->buf) - c->used, 0);
        if (n > 0) {
            c->used += (size_t)n;
            while (c->used >= sizeof(struct xz_jog_ipc_header)) {
                struct xz_jog_ipc_header hdr;
                memcpy(&hdr, c->buf, sizeof(hdr));
                if (hdr.magic != XZ_JOG_IPC_MAGIC || hdr.version != XZ_JOG_IPC_VERSION ||
                    hdr.payload_len > XZ_JOG_IPC_MAX_PAYLOAD) {
                    close_client(c);
                    return;
                }
                size_t total = sizeof(hdr) + hdr.payload_len;
                if (c->used < total) break;
                const uint8_t *payload = hdr.payload_len ? c->buf + sizeof(hdr) : NULL;
                if (dispatch_message_locked(&hdr, payload) != 0) {
                    close_client(c);
                    return;
                }
                if (c->used > total) memmove(c->buf, c->buf + total, c->used - total);
                c->used -= total;
            }
            continue;
        }
        if (n == 0) { close_client(c); return; }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;
        close_client(c);
        return;
    }
}

static void *ipc_worker(void *arg) {
    (void)arg;
    while (!atomic_load_explicit(&g_ipc.stopping, memory_order_acquire)) {
        struct pollfd pfds[2 + XZ_JOG_IPC_MAX_CLIENTS];
        int pfd_map[2 + XZ_JOG_IPC_MAX_CLIENTS];
        int nfds = 0;

        pthread_mutex_lock(&g_ipc.lock);
        if (g_ipc.wake_pipe[0] >= 0) {
            pfds[nfds++] = (struct pollfd){ .fd = g_ipc.wake_pipe[0], .events = POLLIN };
        }
        int wake_count = nfds;
        int listen_idx = -1;
        if (g_ipc.listen_fd >= 0) {
            listen_idx = nfds;
            pfds[nfds++] = (struct pollfd){ .fd = g_ipc.listen_fd, .events = POLLIN };
        }
        for (int i = 0; i < XZ_JOG_IPC_MAX_CLIENTS; i++) {
            if (g_ipc.clients[i].fd >= 0) {
                pfd_map[nfds] = i;
                pfds[nfds++] = (struct pollfd){ .fd = g_ipc.clients[i].fd, .events = POLLIN };
            }
        }
        pthread_mutex_unlock(&g_ipc.lock);

        int pr = poll(pfds, (nfds_t)nfds, 100);
        if (pr <= 0) continue;

        if (wake_count > 0 && (pfds[0].revents & POLLIN)) {
            uint8_t drain[32];
            while (read(g_ipc.wake_pipe[0], drain, sizeof(drain)) > 0) {}
        }
        if (atomic_load_explicit(&g_ipc.stopping, memory_order_acquire)) break;

        pthread_mutex_lock(&g_ipc.lock);
        if (listen_idx >= 0 && (pfds[listen_idx].revents & POLLIN) && g_ipc.listen_fd >= 0) {
            accept_client_locked();
        }
        int start_clients = (listen_idx >= 0) ? listen_idx + 1 : wake_count;
        for (int p = start_clients; p < nfds; p++) {
            if (!pfds[p].revents) continue;
            int cidx = pfd_map[p];
            if (g_ipc.clients[cidx].fd >= 0) service_client_locked(&g_ipc.clients[cidx]);
        }
        pthread_mutex_unlock(&g_ipc.lock);
    }
    return NULL;
}
#endif

void xz_jog_ipc_set_foreground_pid(int32_t pid, int32_t pgid) {
    pthread_mutex_lock(&g_ipc.lock);
    if (g_ipc.fg_pid != pid || g_ipc.fg_pgid != pgid) {
        g_ipc.fg_pid = pid;
        g_ipc.fg_pgid = pgid;
        clear_side_locked(0u, 0);
        clear_side_locked(1u, 0);
        sync_active_mask_locked();
#ifndef _WIN32
        close_all_clients_locked();
        wake_worker();
#endif
    }
    pthread_mutex_unlock(&g_ipc.lock);
}

int xz_jog_ipc_start(const char *socket_path) {
    pthread_mutex_lock(&g_ipc.lock);
    if (g_ipc.started) {
        pthread_mutex_unlock(&g_ipc.lock);
        return 0;
    }
    atomic_store_explicit(&g_ipc.stopping, 0, memory_order_release);
    atomic_store_explicit(&g_ipc.active_mask, 0u, memory_order_release);
    atomic_store_explicit(&g_ipc.rejected_peers, 0u, memory_order_release);
    g_ipc.fg_pid = 0;
    g_ipc.fg_pgid = 0;
    clear_side_locked(0u, 0);
    clear_side_locked(1u, 0);

#ifndef _WIN32
    const char *path = (socket_path && socket_path[0]) ? socket_path : XZ_JOG_IPC_SOCKET;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    if (strlen(path) >= sizeof(addr.sun_path) || strlen(path) >= sizeof(g_ipc.socket_path)) {
        pthread_mutex_unlock(&g_ipc.lock);
        return -1;
    }
    for (int i = 0; i < XZ_JOG_IPC_MAX_CLIENTS; i++) g_ipc.clients[i].fd = -1;
    if (pipe(g_ipc.wake_pipe) != 0) {
        g_ipc.wake_pipe[0] = g_ipc.wake_pipe[1] = -1;
        pthread_mutex_unlock(&g_ipc.lock);
        return -1;
    }
    for (int i = 0; i < 2; i++) {
        (void)fcntl(g_ipc.wake_pipe[i], F_SETFD, FD_CLOEXEC);
        int fl = fcntl(g_ipc.wake_pipe[i], F_GETFL, 0);
        if (fl >= 0) (void)fcntl(g_ipc.wake_pipe[i], F_SETFL, fl | O_NONBLOCK);
    }

    struct stat st;
    if (lstat(path, &st) == 0) {
        if (!S_ISSOCK(st.st_mode)) {
            close(g_ipc.wake_pipe[0]); close(g_ipc.wake_pipe[1]);
            g_ipc.wake_pipe[0] = g_ipc.wake_pipe[1] = -1;
            pthread_mutex_unlock(&g_ipc.lock);
            return -1;
        }
        (void)unlink(path);
    }

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        close(g_ipc.wake_pipe[0]); close(g_ipc.wake_pipe[1]);
        g_ipc.wake_pipe[0] = g_ipc.wake_pipe[1] = -1;
        pthread_mutex_unlock(&g_ipc.lock);
        return -1;
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);

    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, path, strlen(path) + 1u);
    if (bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        chmod(path, 0600) != 0 ||
        listen(fd, 4) != 0) {
        close(fd);
        (void)unlink(path);
        close(g_ipc.wake_pipe[0]); close(g_ipc.wake_pipe[1]);
        g_ipc.wake_pipe[0] = g_ipc.wake_pipe[1] = -1;
        pthread_mutex_unlock(&g_ipc.lock);
        return -1;
    }
    memcpy(g_ipc.socket_path, path, strlen(path) + 1u);
    g_ipc.listen_fd = fd;
    if (XZ_WORKER_CREATE(&g_ipc.worker, ipc_worker, NULL) != 0) {
        close(g_ipc.listen_fd);
        g_ipc.listen_fd = -1;
        (void)unlink(g_ipc.socket_path);
        g_ipc.socket_path[0] = '\0';
        close(g_ipc.wake_pipe[0]); close(g_ipc.wake_pipe[1]);
        g_ipc.wake_pipe[0] = g_ipc.wake_pipe[1] = -1;
        pthread_mutex_unlock(&g_ipc.lock);
        return -1;
    }
    g_ipc.thread_created = 1;
#else
    (void)socket_path;
#endif
    g_ipc.started = 1;
    pthread_mutex_unlock(&g_ipc.lock);
    return 0;
}

void xz_jog_ipc_stop(void) {
    pthread_mutex_lock(&g_ipc.lock);
    if (!g_ipc.started && !g_ipc.thread_created) {
        pthread_mutex_unlock(&g_ipc.lock);
        return;
    }
    atomic_store_explicit(&g_ipc.stopping, 1, memory_order_release);
    int join = g_ipc.thread_created;
    pthread_t th = g_ipc.worker;
    g_ipc.started = 0;
    g_ipc.thread_created = 0;
    g_ipc.fg_pid = 0;
    g_ipc.fg_pgid = 0;
    clear_side_locked(0u, 0);
    clear_side_locked(1u, 0);
    sync_active_mask_locked();
#ifndef _WIN32
    wake_worker();
#endif
    pthread_mutex_unlock(&g_ipc.lock);

    if (join) (void)pthread_join(th, NULL);

#ifndef _WIN32
    pthread_mutex_lock(&g_ipc.lock);
    close_all_clients_locked();
    if (g_ipc.listen_fd >= 0) {
        close(g_ipc.listen_fd);
        g_ipc.listen_fd = -1;
    }
    if (g_ipc.socket_path[0]) {
        struct stat st;
        if (lstat(g_ipc.socket_path, &st) == 0 && S_ISSOCK(st.st_mode)) {
            (void)unlink(g_ipc.socket_path);
        }
        g_ipc.socket_path[0] = '\0';
    }
    if (g_ipc.wake_pipe[0] >= 0) { close(g_ipc.wake_pipe[0]); g_ipc.wake_pipe[0] = -1; }
    if (g_ipc.wake_pipe[1] >= 0) { close(g_ipc.wake_pipe[1]); g_ipc.wake_pipe[1] = -1; }
    pthread_mutex_unlock(&g_ipc.lock);
#endif
}
