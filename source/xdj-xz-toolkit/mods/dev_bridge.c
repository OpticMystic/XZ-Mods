/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
/* The developer bridge's gate, port and commands (dev_bridge.h). What touches the player is in dev_bridge_runtime.c. */
#include "dev_bridge.h"
#include "clock_compat.h"
#include "network/ports.h"
#include "runtime.h"
#include "sdk/xz_sdk_sha256.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "dev_bridge_reload.h"

#define CHUNK 65536u
#define PATH_BYTES 512u
/* A mounted partition is another file system than the folder above it. The tests have no mounts: a folder counts there. */
#ifdef XZ_DEV_BRIDGE_TEST
#define XZ_DEV_IS_MOUNT(st, above) ((st).st_ino != (above).st_ino)
#else
#define XZ_DEV_IS_MOUNT(st, above) ((st).st_dev != (above).st_dev)
#endif
#define HEADER_MS 3000u      /* a request header, from its first byte */
#define IDLE_MS 15000u       /* between two requests of one connection */
#define STALL_MS 10000u      /* no byte of a payload moved */
#define OP_MS 1500u
#define SUPERVISOR_MS 3000u  /* from its start to its first line: the "pending" file with its pid */
#ifdef XZ_DEV_BRIDGE_TEST
#define TOKEN_LOOK_MS 200u
#else
#define TOKEN_LOOK_MS 2000u
#endif

struct staged { int valid; uint64_t bytes; unsigned char sha[32]; };
static struct {
    struct xz_dev_env env;
    char stick[128];
    unsigned char token[XZ_DEV_TOKEN_MAX];
    pthread_t thread;
    int started;
    unsigned stop;            /* atomic */
    unsigned char *buffer;    /* CHUNK + 1, the thread's */
    struct staged staged[3];
    unsigned refused;         /* wrong tokens in a row */
    uint32_t request_id;      /* bench requests */
    pid_t reload;             /* the supervisor, this player's child, while it runs */
    int probing;              /* a reload waits for this player to prove itself */
    uint32_t probe_at;
} bridge;

static uint32_t now_ms(void) {
    struct timespec t;
    if (xz_clock_gettime_compat(CLOCK_MONOTONIC, &t)) return 0;
    return (uint32_t)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static int stopping(void) { return __atomic_load_n(&bridge.stop, __ATOMIC_ACQUIRE) != 0; }
static void put32(unsigned char *out, uint32_t v) { for (unsigned i = 0; i < 4; i++) out[i] = (unsigned char)(v >> (8 * i)); }
static void put16(unsigned char *out, unsigned v) { out[0] = (unsigned char)v; out[1] = (unsigned char)(v >> 8); }
static uint32_t get32(const unsigned char *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static unsigned get16(const unsigned char *b) { return b[0] | (unsigned)b[1] << 8; }
static uint64_t get64(const unsigned char *b) { return get32(b) | (uint64_t)get32(b + 4) << 32; }

/* ---- The gate ---- */

int xz_dev_stick_valid(const char *stick) {
    static const char prefix[] = "/media/usb";
    if (!stick || strncmp(stick, prefix, sizeof prefix - 1) || (stick[10] != '1' && stick[10] != '2')) return 0;
    if (!stick[11]) return 1;
    if (stick[11] != '/' || !stick[12] || strlen(stick) >= 64) return 0;
    for (const char *c = stick + 12; *c; c++) if (!isalnum((unsigned char)*c) && *c != '-' && *c != '_') return 0;
    return 1;
}
size_t xz_dev_token_read(const char *stick, unsigned char token[XZ_DEV_TOKEN_MAX]) {
    char path[PATH_BYTES];
    unsigned char raw[XZ_DEV_TOKEN_MAX + 32];
    struct stat st;
    memset(token, 0, XZ_DEV_TOKEN_MAX);
    if (!xz_dev_stick_valid(stick)) return 0;
    if (snprintf(path, sizeof path, "%s%s/VJTOOLS/dev-bridge.token", XZ_DEV_ROOT, stick) >= (int)sizeof path) return 0;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n = -1;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode)) do n = read(fd, raw, sizeof raw); while (n < 0 && errno == EINTR);
    close(fd);
    if (n <= 0 || n == (ssize_t)sizeof raw) return 0;
    while (n && (raw[n - 1] == '\n' || raw[n - 1] == '\r' || raw[n - 1] == ' ' || raw[n - 1] == '\t')) n--;
    if (n < (ssize_t)XZ_DEV_TOKEN_MIN || n > (ssize_t)XZ_DEV_TOKEN_MAX) return 0;
    for (ssize_t i = 0; i < n; i++) if (raw[i] < 0x21 || raw[i] > 0x7e) return 0;
    memcpy(token, raw, (size_t)n);
    return (size_t)n;
}
int xz_dev_token_equal(const unsigned char *a, const unsigned char *b) {
    const volatile unsigned char *x = a, *y = b;
    unsigned char different = 0;
    for (unsigned i = 0; i < XZ_DEV_TOKEN_MAX; i++) different = (unsigned char)(different | (x[i] ^ y[i]));
    return ((unsigned)different - 1u) >> 31;
}
/* The same token is still there. A token that was changed ends the bridge too: the old one must stop working. */
static int token_present(void) {
    unsigned char now[XZ_DEV_TOKEN_MAX];
    if (bridge.env.mounted && !bridge.env.mounted(bridge.env.ctx, bridge.stick)) return 0;
    return xz_dev_token_read(bridge.stick, now) && xz_dev_token_equal(now, bridge.token);
}

/* ---- Socket ---- */

/* Moves count bytes; gives up when none moved for stall ms, or at the deadline (0 none), or at the player's stop. */
static int move(int fd, void *bytes, size_t count, int writing, uint32_t stall, uint32_t deadline) {
    unsigned char *p = bytes;
    uint32_t last = now_ms();
    while (count) {
        struct pollfd wait = {fd, (short)(writing ? POLLOUT : POLLIN), 0};
        uint32_t now = now_ms();
        if (stopping() || now - last >= stall || (deadline && (int32_t)(now - deadline) >= 0)) return -1;
        int ready = poll(&wait, 1, 100);
        if (ready < 0 && errno != EINTR) return -1;
        if (ready <= 0) continue;
        ssize_t n = writing ? send(fd, p, count, MSG_NOSIGNAL | MSG_DONTWAIT) : recv(fd, p, count, MSG_DONTWAIT);
        if (n > 0) { p += n; count -= (size_t)n; last = now_ms(); }
        else if (!n || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) return -1;
    }
    return 0;
}
static int reply_header(int fd, unsigned command, uint32_t id, int status, uint64_t length) {
    unsigned char out[XZ_DEV_REPLY_BYTES] = {'X', 'Z', 'D', 'R'};
    put16(out + 4, XZ_DEV_VERSION); put16(out + 6, command); put32(out + 8, id); put32(out + 12, (uint32_t)status);
    put32(out + 16, (uint32_t)length); put32(out + 20, (uint32_t)(length >> 32));
    return move(fd, out, sizeof out, 1, STALL_MS, 0);
}
static void sha_of(const void *data, size_t length, unsigned char out[32]) {
    struct xz_sha256_context c;
    xz_sha256_init(&c); xz_sha256_update(&c, data, length); xz_sha256_final(&c, out);
}
static int reply(int fd, unsigned command, uint32_t id, int status, const void *data, size_t length) {
    unsigned char sha[32];
    if (reply_header(fd, command, id, status, length)) return -1;
    if (!length) return 0;
    sha_of(data, length, sha);
    return move(fd, (void *)(uintptr_t)data, length, 1, STALL_MS, 0) || move(fd, sha, sizeof sha, 1, STALL_MS, 0) ? -1 : 0;
}
static int refuse(int fd, unsigned command, uint32_t id, int status, const char *why) {
    return reply(fd, command, id, status, why, strlen(why));
}
/* The peer is in eth0's own subnet. */
static int on_link(int fd, const struct sockaddr_in *peer) {
    struct ifreq address, mask;
    memset(&address, 0, sizeof address);
    snprintf(address.ifr_name, IFNAMSIZ, "%s", XZ_DEV_INTERFACE);
    mask = address;
    if (peer->sin_family != AF_INET || ioctl(fd, SIOCGIFADDR, &address) || ioctl(fd, SIOCGIFNETMASK, &mask)) return 0;
    struct sockaddr_in own, net;
    memcpy(&own, &address.ifr_addr, sizeof own); memcpy(&net, &mask.ifr_addr, sizeof net);
    return net.sin_addr.s_addr && !((own.sin_addr.s_addr ^ peer->sin_addr.s_addr) & net.sin_addr.s_addr);
}
static int listen_on_lan(void) {
    struct sockaddr_in at;
    int one = 1, port = XZ_PORT_DEV_BRIDGE;
    char interface[IFNAMSIZ] = {0};
#ifdef XZ_DEV_BRIDGE_TEST
    port = atoi(xz_dev_test("XZDEV_TEST_PORT", "46711"));
#endif
    snprintf(interface, sizeof interface, "%s", XZ_DEV_INTERFACE);
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -errno;
    memset(&at, 0, sizeof at);
    at.sin_family = AF_INET; at.sin_addr.s_addr = htonl(INADDR_ANY); at.sin_port = htons((uint16_t)port);
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    /* The player gets eth0's address late and may change it, so the socket is tied to the interface, not to an
     * address. Without that tie there is no port at all. */
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, interface, sizeof interface) || bind(fd, (struct sockaddr *)&at, sizeof at) ||
        listen(fd, 2)) {
        int error = errno;
        close(fd);
        return -error;
    }
    return fd;
}

/* ---- Files ---- */

static int hash_file(const char *path, uint64_t *bytes, unsigned char sha[32]) {
    struct xz_sha256_context c;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -errno;
    (void)posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED); /* what is on the stick, not what was written to memory */
    xz_sha256_init(&c); *bytes = 0;
    for (;;) {
        ssize_t n = stopping() ? -1 : read(fd, bridge.buffer, CHUNK);
        if (n < 0) { int error = stopping() ? ECANCELED : errno; if (error == EINTR) continue; close(fd); return -error; }
        if (!n) break;
        xz_sha256_update(&c, bridge.buffer, (size_t)n); *bytes += (uint64_t)n;
    }
    close(fd);
    xz_sha256_final(&c, sha);
    return 0;
}
/* RECnnn.WAV, or the RECnnn.xztel a runtime may write beside it; and RECOVEREDnn.WAV, an unfinished recording that was kept
   (rec_rescue.c). */
static int recording_name(const char *name) {
    size_t digits = 0;
    if (!strncasecmp(name, "RECOVERED", 9)) return isdigit((unsigned char)name[9]) && isdigit((unsigned char)name[10]) && !strcasecmp(name + 11, ".WAV");
    if (strncasecmp(name, "REC", 3)) return 0;
    while (isdigit((unsigned char)name[3 + digits])) digits++;
    return digits && digits <= 9 && (!strcasecmp(name + 3 + digits, ".WAV") || !strcasecmp(name + 3 + digits, ".xztel"));
}
static const char *const recording_folders[] = {"PIONEER REC", "PIONEER/REC"};
static int partition_name(const char *name) {
    size_t n = strlen(name);
    if (!n || n > 32) return 0;
    for (const char *c = name; *c; c++) if (!isalnum((unsigned char)*c) && *c != '-' && *c != '_') return 0;
    return 1;
}
static int mounted(const char *mount) { return !bridge.env.mounted || bridge.env.mounted(bridge.env.ctx, mount); }

/* "rec:usb1/sda1/REC001.WAV" or a fixed name -> path; mount is the stick it lies on, "" for a RAM file. */
static int file_path(const char *name, char path[PATH_BYTES], char mount[64]) {
    static const struct { const char *name, *path; } fixed[] = {
        {"mods-log", "/dev/shm/xz-mods.log"}, {"mods-log-1", "/dev/shm/xz-mods.log.1"}, {"crash-log", "/dev/shm/xz-crash.log"},
        {"player-log", "/tmp/xz_rbp.log"}, {"reload-log", XZ_DEV_FOLDER "/reload.log"}};
    mount[0] = 0;
    for (unsigned i = 0; i < sizeof fixed / sizeof fixed[0]; i++)
        if (!strcmp(name, fixed[i].name)) { snprintf(path, PATH_BYTES, "%s%s", XZ_DEV_ROOT, fixed[i].path); return 0; }
    if (!strcmp(name, "session")) {
        snprintf(mount, 64, "%.63s", bridge.stick);
        snprintf(path, PATH_BYTES, "%s%s/XZ_RUNTIME/session.txt", XZ_DEV_ROOT, bridge.stick);
        return 0;
    }
    if (strncmp(name, "rec:usb", 7) || (name[7] != '1' && name[7] != '2') || name[8] != '/') return -EINVAL;
    char partition[33];
    const char *slash = strchr(name + 9, '/');
    if (!slash || slash - (name + 9) > 32) return -EINVAL;
    memcpy(partition, name + 9, (size_t)(slash - (name + 9))); partition[slash - (name + 9)] = 0;
    if (!partition_name(partition) || !recording_name(slash + 1)) return -EINVAL;
    snprintf(mount, 64, "/media/usb%c/%s", name[7], partition);
    for (unsigned i = 0; i < 2; i++) {
        snprintf(path, PATH_BYTES, "%s%s/%s/%s", XZ_DEV_ROOT, mount, recording_folders[i], slash + 1);
        if (!access(path, R_OK)) return 0;
    }
    return -ENOENT;
}
static int command_get(int client, uint32_t id, const char *name) {
    char path[PATH_BYTES], mount[64];
    struct stat st;
    int rc = file_path(name, path, mount);
    if (rc) return refuse(client, XZ_DEV_GET, id, rc, rc == -EINVAL ? "unknown file name" : "no such file");
    if (mount[0] && !mounted(mount)) return refuse(client, XZ_DEV_GET, id, -ENODEV, "that USB stick is being removed");
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return refuse(client, XZ_DEV_GET, id, -errno, "cannot open the file");
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) { close(fd); return refuse(client, XZ_DEV_GET, id, -EINVAL, "not a regular file"); }
    /* The size of now: a log that goes on growing is sent up to here. */
    uint64_t left = (uint64_t)st.st_size, done = 0;
    struct xz_sha256_context c;
    unsigned char sha[32];
    xz_sha256_init(&c);
    rc = reply_header(client, XZ_DEV_GET, id, 0, left);
    int hashed = left != 0;
    while (!rc && left) {
        /* An open file keeps a stick from unmounting: let go as soon as someone wants it back. */
        if (mount[0] && !(done & ((1u << 20) - 1)) && !mounted(mount)) { rc = -1; break; }
        ssize_t n = read(fd, bridge.buffer, left < CHUNK ? (size_t)left : CHUNK);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { rc = -1; break; }              /* shorter than announced: the client sees a cut connection */
        xz_sha256_update(&c, bridge.buffer, (size_t)n);
        rc = move(client, bridge.buffer, (size_t)n, 1, STALL_MS, 0);
        if (mount[0]) (void)posix_fadvise(fd, (off_t)done, (off_t)n, POSIX_FADV_DONTNEED);
        done += (uint64_t)n; left -= (uint64_t)n;
    }
    close(fd);
    if (rc || !hashed) return rc;
    xz_sha256_final(&c, sha);
    return move(client, sha, sizeof sha, 1, STALL_MS, 0);
}

struct text { char *at; size_t used, size; };
__attribute__((format(printf, 2, 3))) static void add(struct text *t, const char *format, ...) {
    va_list list;
    if (t->used >= t->size) return;
    va_start(list, format);
    int n = vsnprintf(t->at + t->used, t->size - t->used, format, list);
    va_end(list);
    t->used = n < 0 || (size_t)n >= t->size - t->used ? t->size : t->used + (size_t)n;
}
static int command_files(int client, uint32_t id) {
    struct text t = {(char *)bridge.buffer, 0, CHUNK};
    unsigned count = 0;
    add(&t, "{\"recordings\":[");
    for (int slot = 1; slot <= 2; slot++) {
        char base[PATH_BYTES];
        struct dirent *partition, *entry;
        snprintf(base, sizeof base, "%s/media/usb%d", XZ_DEV_ROOT, slot);
        DIR *port = opendir(base);
        while (port && (partition = readdir(port))) {
            char mount[64], folder[PATH_BYTES], path[PATH_BYTES + 300];
            if (!partition_name(partition->d_name)) continue;
            snprintf(mount, sizeof mount, "/media/usb%d/%.32s", slot, partition->d_name);
            if (!mounted(mount)) continue;
            for (unsigned f = 0; f < 2; f++) {
                snprintf(folder, sizeof folder, "%s%s/%s", XZ_DEV_ROOT, mount, recording_folders[f]);
                DIR *recordings = opendir(folder);
                while (recordings && count < 512 && (entry = readdir(recordings))) {
                    struct stat st;
                    if (!recording_name(entry->d_name)) continue;
                    snprintf(path, sizeof path, "%s/%s", folder, entry->d_name);
                    if (lstat(path, &st) || !S_ISREG(st.st_mode)) continue;
                    add(&t, "%s{\"name\":\"rec:usb%d/%s/%s\",\"bytes\":%llu,\"modified\":%lld}", count++ ? "," : "", slot,
                        partition->d_name, entry->d_name, (unsigned long long)st.st_size, (long long)st.st_mtime);
                }
                if (recordings) closedir(recordings);
            }
        }
        if (port) closedir(port);
    }
    add(&t, "],\"sticks\":[");
    count = 0;
    for (int slot = 1; slot <= 2; slot++) {
        char base[PATH_BYTES], path[PATH_BYTES + 40], mount[64];
        struct dirent *partition;
        struct stat port_st, st;
        snprintf(base, sizeof base, "%s/media/usb%d", XZ_DEV_ROOT, slot);
        DIR *port = opendir(base);
        while (port && (partition = readdir(port))) {
            if (!partition_name(partition->d_name)) continue;
            snprintf(path, sizeof path, "%s/%.32s", base, partition->d_name);
            snprintf(mount, sizeof mount, "/media/usb%d/%.32s", slot, partition->d_name);
            if (stat(base, &port_st) || stat(path, &st) || !S_ISDIR(st.st_mode) || !XZ_DEV_IS_MOUNT(st, port_st) || !mounted(mount)) continue;
            add(&t, "%s\"usb%d/%.32s\"", count++ ? "," : "", slot, partition->d_name);
        }
        if (port) closedir(port);
    }
    add(&t, "]}");
    if (t.used >= t.size) return refuse(client, XZ_DEV_FILES, id, -EOVERFLOW, "too many recordings");
    return reply(client, XZ_DEV_FILES, id, 0, t.at, t.used);
}

/* ---- Status ---- */

static size_t small_file(const char *name, char *out, size_t size) {
    char path[PATH_BYTES];
    snprintf(path, sizeof path, "%s" XZ_DEV_FOLDER "/%s", XZ_DEV_ROOT, name);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : read(fd, out, size - 1);
    if (fd >= 0) close(fd);
    if (n < 0) n = 0;
    out[n] = 0;
    return (size_t)n;
}
/* A line in the reload log; the supervisor appends its own. first empties the log: a new reload begins.
 * Also in the mods' log and in session.txt, which outlives a power cycle. */
__attribute__((format(printf, 2, 3))) static void reload_note(int first, const char *format, ...) {
    char text[300], line[400], path[PATH_BYTES];
    va_list list;
    va_start(list, format); vsnprintf(text, sizeof text, format, list); va_end(list);
    uint32_t now = now_ms();                         /* not the date: localtime_r takes a lock the player shares */
    snprintf(line, sizeof line, "DEV_BRIDGE reload: %s", text);
    xz_log(line);
    for (int session = 0; session < 2; session++) {
        if (session && !mounted(bridge.stick)) break;
        if (session) snprintf(path, sizeof path, "%s%s/XZ_RUNTIME/session.txt", XZ_DEV_ROOT, bridge.stick);
        else snprintf(path, sizeof path, "%s" XZ_DEV_FOLDER "/reload.log", XZ_DEV_ROOT);
        int n = snprintf(line, sizeof line, "[up %u.%03u s] %s%s\n", now / 1000u, now % 1000u, session ? "DEV_RELOAD: " : "", text);
        int fd = open(path, O_WRONLY | O_APPEND | O_NOFOLLOW | O_CLOEXEC | (session ? 0 : O_CREAT) | (first && !session ? O_TRUNC : 0), 0600);
        if (fd < 0) continue;
        ssize_t written = write(fd, line, (size_t)n);
        (void)written;
        close(fd);
    }
}
/* The end of a reload whose supervisor cannot tell: into the log and into result.json, where the client looks. */
static void reload_failed(uint32_t id, const char *kind, const char *why) {
    char path[PATH_BYTES], next[PATH_BYTES], text[512];
    reload_note(0, "failed: %s", why);
    snprintf(path, sizeof path, "%s" XZ_DEV_FOLDER "/result.json", XZ_DEV_ROOT);
    snprintf(next, sizeof next, "%s" XZ_DEV_FOLDER "/result.next", XZ_DEV_ROOT);
    int n = snprintf(text, sizeof text, "{\"id\":%u,\"kind\":\"%s\",\"state\":\"failed\",\"detail\":\"%s\"}", id, kind, why);
    int fd = open(next, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return;
    int ok = write(fd, text, (size_t)n) == n;
    if (!close(fd) && ok) (void)rename(next, path);
}
static void ending(int status, char out[48]) {
    if (WIFSIGNALED(status)) snprintf(out, 48, "signal %d", WTERMSIG(status));
    else snprintf(out, 48, "exit status %d", WEXITSTATUS(status));
}
/* The supervisor of a reload runs. The file holds its pid, and the supervisor takes it away when it ends. One that is
 * still there without its process was left by a supervisor that was killed: that is written down, once. */
static int reload_running(void) {
    char text[32], last[768], how[48] = "killed", why[160], path[PATH_BYTES];
    int status;
    if (bridge.reload > 0) {
        pid_t gone = waitpid(bridge.reload, &status, WNOHANG);
        if (!gone) return 1;
        if (gone == bridge.reload) ending(status, how);
        bridge.reload = 0;
    }
    if (!small_file("pending", text, sizeof text)) return 0;
    long pid = strtol(text, NULL, 10);
    if (pid > 1 && !kill((pid_t)pid, 0)) return 1;
    snprintf(path, sizeof path, "%s" XZ_DEV_FOLDER "/pending", XZ_DEV_ROOT);
    if (unlink(path)) return 0;                      /* it has just ended by itself */
    small_file("result.json", last, sizeof last);
    if (last[0] && !strstr(last, "\"state\":\"running\"")) return 0;
    const char *number = strstr(last, "\"id\":");
    snprintf(why, sizeof why, "the supervisor was cut off (%s); player PID %ld runs and was not checked", how, (long)getpid());
    reload_failed(number ? (uint32_t)strtoul(number + 5, NULL, 10) : 0, strstr(last, "\"image\"") ? "image" : "library", why);
    return 0;
}
/* Waits for the first line of the supervisor's script. 0, or -errno with the reason in why; then no supervisor is
 * left and the player was not touched. */
static int supervisor_started(char why[160]) {
    char text[32], how[48];
    uint32_t began = now_ms();
    int status;
    for (;;) {
        if (small_file("pending", text, sizeof text) && strtol(text, NULL, 10) == (long)bridge.reload) return 0;
        pid_t gone = waitpid(bridge.reload, &status, WNOHANG);
        /* It ended, and a player that ignores SIGCHLD or waits for any child took the status away. */
        int lost = gone < 0 && errno == ECHILD;
        if (gone == bridge.reload || lost) {
            if (lost) snprintf(how, sizeof how, "exit status unknown"); else ending(status, how);
            snprintf(why, 160, "the supervisor ended before its first line (%s); the player was not touched", how);
            break;
        }
        if (stopping() || now_ms() - began >= SUPERVISOR_MS) {
            /* Its whole group: it may have started something, and it must not wake up later. */
            (void)kill(-bridge.reload, SIGKILL); (void)kill(bridge.reload, SIGKILL);
            (void)waitpid(bridge.reload, NULL, 0);
            snprintf(why, 160, "the supervisor did not begin within %u ms; the player was not touched", SUPERVISOR_MS);
            break;
        }
        usleep(10000);
    }
    bridge.reload = 0;
    return -ECHILD;
}
static int run_op(uint32_t op, uint32_t deck, const int32_t args[4], struct xz_bench_result *result) {
    struct xz_bench_request q = {XZ_BENCH_VERSION, 0, (uint32_t)getpid(), op, deck, {args[0], args[1], args[2], args[3]}};
    if (!++bridge.request_id) bridge.request_id = 1;
    q.request_id = bridge.request_id;
    memset(result, 0, sizeof *result);
    return bridge.env.op ? bridge.env.op(bridge.env.ctx, &q, result, OP_MS) : -EOPNOTSUPP;
}
static int interface_answers(void) {
    static const int32_t none[4];
    struct xz_bench_result r;
    return !run_op(9, 4, none, &r); /* read only: which interface owns the screen */
}
/* Free and whole size of a RAM filesystem in KiB, -1 when it cannot be read. /tmp shares one small filesystem with /etc
   and /var on the unit; /dev/shm holds the log, the tracks in RAM and the stems. */
static void ram_space(const char *where, long kib[2]) {
    char path[PATH_BYTES];
    struct statvfs space;
    snprintf(path, sizeof path, "%s%s", XZ_DEV_ROOT, where);
    kib[0] = kib[1] = -1;
    if (statvfs(path, &space)) return;
    kib[0] = (long)((uint64_t)space.f_bavail * space.f_frsize >> 10);
    kib[1] = (long)((uint64_t)space.f_blocks * space.f_frsize >> 10);
}
static int command_status(int client, uint32_t id) {
    char reload[768], *json = (char *)bridge.buffer + CHUNK / 2;
    struct text t = {(char *)bridge.buffer, 0, CHUNK / 2};
    int busy = bridge.env.busy ? bridge.env.busy(bridge.env.ctx) : -EOPNOTSUPP;
    size_t runtime = bridge.env.runtime_json ? bridge.env.runtime_json(bridge.env.ctx, json, CHUNK / 2) : 0;
    size_t last = small_file("result.json", reload, sizeof reload);
    long tmp[2], shm[2];
    ram_space("/tmp", tmp); ram_space("/dev/shm", shm);
    add(&t, "{\"bridge\":%u,\"pid\":%ld,\"uptime_ms\":%u,\"stick\":\"%s\",\"interface_answers\":%s,\"busy\":%s,"
        "\"ram_kib\":{\"tmp_free\":%ld,\"tmp\":%ld,\"shm_free\":%ld,\"shm\":%ld},"
        "\"reload_running\":%s,\"reload\":%s,\"runtime\":%s}", XZ_DEV_VERSION, (long)getpid(), now_ms(), bridge.stick,
        interface_answers() ? "true" : "false", busy > 0 ? "true" : busy ? "null" : "false", tmp[0], tmp[1], shm[0], shm[1],
        reload_running() ? "true" : "false", last ? reload : "null", runtime ? json : "null");
    if (t.used >= t.size) return refuse(client, XZ_DEV_STATUS, id, -EOVERFLOW, "status too long");
    return reply(client, XZ_DEV_STATUS, id, 0, t.at, t.used);
}

/* ---- Screen and hands ---- */

int xz_dev_screen_copy(unsigned char *out, const unsigned char *map, size_t map_bytes, uint32_t line_bytes,
                       uint32_t x_offset, uint32_t y_offset) {
    if (line_bytes < 1600u || x_offset > (line_bytes - 1600u) / 2u || ((uint64_t)y_offset + 480u) * line_bytes > map_bytes)
        return -EPROTO;
    for (unsigned y = 0; y < 480u; y++)
        memcpy(out + y * 1600u, map + (size_t)(y + y_offset) * line_bytes + x_offset * 2u, 1600u);
    return 0;
}
static int command_screen(int client, uint32_t id) {
    unsigned char *pixels = malloc(XZ_DEV_SCREEN_BYTES);
    int rc = !pixels ? -ENOMEM : bridge.env.capture ? bridge.env.capture(bridge.env.ctx, pixels) : -EOPNOTSUPP;
    rc = rc ? refuse(client, XZ_DEV_SCREEN, id, rc, "the framebuffer could not be read")
            : reply(client, XZ_DEV_SCREEN, id, 0, pixels, XZ_DEV_SCREEN_BYTES);
    free(pixels);
    return rc;
}
static int command_op(int client, uint32_t id, const unsigned char *payload) {
    struct xz_bench_result r;
    unsigned char out[20];
    int32_t args[4];
    for (unsigned i = 0; i < 4; i++) args[i] = (int32_t)get32(payload + 8 + 4 * i);
    int rc = run_op(get32(payload), get32(payload + 4), args, &r);
    if (rc) return refuse(client, XZ_DEV_OP, id, rc, rc == -ETIMEDOUT ? "the interface did not take it in time; nothing was pressed"
                                                   : rc == -EINVAL ? "unknown operation or deck" : "the bench queue is not available");
    put32(out, (uint32_t)r.status);
    for (unsigned i = 0; i < 4; i++) put32(out + 4 + 4 * i, (uint32_t)r.args[i]);
    return reply(client, XZ_DEV_OP, id, 0, out, sizeof out);
}
static int command_tap(int client, uint32_t id, const unsigned char *payload) {
    unsigned x = get16(payload), y = get16(payload + 2), hold = get32(payload + 4);
    if (x >= 800 || y >= 480 || !hold || hold > XZ_DEV_HOLD_MAX_MS)
        return refuse(client, XZ_DEV_TAP, id, -EINVAL, "outside 800 x 480, or a hold outside 1 to 3000 ms");
    int rc = bridge.env.touch ? bridge.env.touch(bridge.env.ctx, 1, x, y) : -EOPNOTSUPP;
    if (rc) return refuse(client, XZ_DEV_TAP, id, rc, rc == -EBUSY ? "a finger is on the screen" : "the touch panel is not available");
    uint32_t down = now_ms();
    while (!stopping() && now_ms() - down < hold) usleep(1000);
    /* The panel reports a release at 0,0. Every press gets one, also while the player stops. */
    rc = bridge.env.touch(bridge.env.ctx, 0, 0, 0);
    return rc ? refuse(client, XZ_DEV_TAP, id, rc, "the release failed") : reply(client, XZ_DEV_TAP, id, 0, NULL, 0);
}

/* ---- Over-the-air reload ---- */

static const char *const kinds[3] = {"", "library", "image"};
static void staged_path(unsigned kind, const char *end, char path[PATH_BYTES]) {
    if (kind == XZ_DEV_OTA_LIBRARY) snprintf(path, PATH_BYTES, "%s" XZ_DEV_FOLDER "/next.so%s", XZ_DEV_ROOT, end);
    else snprintf(path, PATH_BYTES, "%s%s/autoexec.bin.xzdev-new%s", XZ_DEV_ROOT, bridge.stick, end);
}
static int own_folder(void) {
    char path[PATH_BYTES];
    struct stat st;
    snprintf(path, sizeof path, "%s" XZ_DEV_FOLDER, XZ_DEV_ROOT);
    if (mkdir(path, 0700) && errno != EEXIST) return -errno;
    return lstat(path, &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 077) ? -EPERM : 0;
}
/* ELF32, little endian, ARM, shared object. What it needs is only known once it runs: the supervisor watches that. */
static int library_header(const char *path) {
    unsigned char h[20] = {0};
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : read(fd, h, sizeof h);
    if (fd >= 0) close(fd);
#ifdef XZ_DEV_BRIDGE_TEST
    return n == (ssize_t)sizeof h && !memcmp(h, "\177ELF", 4) && h[16] == 3;
#else
    return n == (ssize_t)sizeof h && !memcmp(h, "\177ELF\1\1", 6) && get16(h + 16) == 3 && get16(h + 18) == 40;
#endif
}
/* The file that follows a request into part, a new file, checked against want and read back. 0, or -errno and why; 1 when the
 * connection was lost. After an error part is gone. mount: the stick it goes to, or "". */
static int receive(int client, const char *part, uint64_t bytes, const unsigned char want[32], const char *mount, const char **why,
                   uint64_t *written) {
    unsigned char sha[32], again[32];
    struct xz_sha256_context c;
    int rc = 0, fd = open(part, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    *written = 0;
    if (fd < 0) { *why = "cannot create the file"; return -errno; }
    xz_sha256_init(&c);
    while (!rc && *written < bytes) {
        size_t n = bytes - *written < CHUNK ? (size_t)(bytes - *written) : CHUNK, at = 0;
        /* As in command_get: a stick someone wants back is let go. */
        int leaving = mount[0] && !(*written & ((1u << 20) - 1)) && !mounted(mount);
        if (leaving || move(client, bridge.buffer, n, 0, STALL_MS, 0)) { close(fd); unlink(part); return 1; }
        xz_sha256_update(&c, bridge.buffer, n);
        while (at < n) {
            ssize_t w = write(fd, bridge.buffer + at, n - at);
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) { rc = w ? -errno : -EIO; *why = "the file could not be written"; break; }
            at += (size_t)w;
        }
        *written += n;
    }
    if (!rc && fsync(fd)) { rc = -errno; *why = "the file could not be written"; }
    if (close(fd) && !rc) { rc = -errno; *why = "the file could not be written"; }
    xz_sha256_final(&c, sha);
    if (!rc && memcmp(sha, want, sizeof sha)) { rc = -EBADMSG; *why = "the SHA-256 does not match what arrived"; }
    if (!rc) {
        uint64_t read_back = 0;
        if ((rc = hash_file(part, &read_back, again))) *why = "the file cannot be read back from the stick";
        else if (read_back != bytes || memcmp(again, sha, sizeof sha)) {
            /* Read once more, to say which it is: a stick that wrote wrong data, or one that read right data wrong. */
            int second = hash_file(part, &read_back, again);
            rc = -EIO;
            *why = !second && read_back == bytes && !memcmp(again, sha, sizeof sha) ? "the file read back wrong once and right the second time: check the stick"
                                                                                    : "the file does not read back as it was sent: check the stick";
        }
    }
    if (rc) unlink(part);
    return rc;
}
/* 1 keeps the connection, -1 closes it: after a refusal the file is still on its way. */
static int command_put(int client, uint32_t id, uint64_t length) {
    unsigned char head[40];
    char part[PATH_BYTES], path[PATH_BYTES], old[PATH_BYTES];
    struct statvfs space;
    struct stat current;
    int rc;
    const char *why = NULL;
    if (length < sizeof head || move(client, head, sizeof head, 0, STALL_MS, 0)) return -1;
    uint32_t kind = get32(head);
    uint64_t bytes = length - sizeof head, written = 0;
    if (kind != XZ_DEV_OTA_LIBRARY && kind != XZ_DEV_OTA_IMAGE) { refuse(client, XZ_DEV_OTA_PUT, id, -EINVAL, "unknown kind"); return -1; }
    bridge.staged[kind].valid = 0;
    if (bytes < 4096 || bytes > (kind == XZ_DEV_OTA_LIBRARY ? XZ_DEV_LIBRARY_MAX : XZ_DEV_IMAGE_MAX) ||
        (kind == XZ_DEV_OTA_IMAGE && bytes % 512)) { refuse(client, XZ_DEV_OTA_PUT, id, -EFBIG, "that size is not possible for this kind"); return -1; }
    if (reload_running()) { refuse(client, XZ_DEV_OTA_PUT, id, -EBUSY, "a reload is running"); return -1; }
    if ((rc = own_folder())) { refuse(client, XZ_DEV_OTA_PUT, id, rc, "no folder in RAM"); return -1; }
    staged_path(kind, ".part", part); staged_path(kind, "", path);
    if (kind == XZ_DEV_OTA_LIBRARY) snprintf(old, sizeof old, "%s/dev/shm/libxz-mods.so", XZ_DEV_ROOT);
    else snprintf(old, sizeof old, "%s%s/autoexec.bin", XZ_DEV_ROOT, bridge.stick);
    /* Room for this file, the copy the supervisor keeps of the current one, and 8 MB. */
    char folder[PATH_BYTES];
    snprintf(folder, sizeof folder, "%s%s", XZ_DEV_ROOT, kind == XZ_DEV_OTA_LIBRARY ? XZ_DEV_FOLDER : bridge.stick);
    uint64_t need = bytes + (8u << 20) + (stat(old, &current) ? 0 : (uint64_t)current.st_size);
    if (statvfs(folder, &space) || (uint64_t)space.f_bavail * space.f_frsize < need) { refuse(client, XZ_DEV_OTA_PUT, id, -ENOSPC, "not enough space"); return -1; }
    unlink(part); unlink(path);
    rc = receive(client, part, bytes, head + 8, kind == XZ_DEV_OTA_IMAGE ? bridge.stick : "", &why, &written);
    if (rc > 0) return -1;
    if (!rc && kind == XZ_DEV_OTA_LIBRARY && !library_header(part)) { rc = -ENOEXEC; why = "not an ARM shared library"; }
    if (!rc && rename(part, path)) { rc = -errno; why = "the file could not be put in place"; }
    if (rc) { unlink(part); return refuse(client, XZ_DEV_OTA_PUT, id, rc, why) || written < bytes ? -1 : 1; }
    bridge.staged[kind].valid = 1; bridge.staged[kind].bytes = bytes; memcpy(bridge.staged[kind].sha, head + 8, 32);
    return reply(client, XZ_DEV_OTA_PUT, id, 0, NULL, 0) ? -1 : 1;
}
/* "usb2/sdb1/index.json" or "usb2/sdb1/0c028d37161033f9/stem-drums.s16le.pgz" -> the folder on the stick and the file in it. */
static int stems_path(const char *name, char folder[PATH_BYTES], char path[PATH_BYTES], char mount[64]) {
    char partition[33], set[17] = "";
    if (strncmp(name, "usb", 3) || (name[3] != '1' && name[3] != '2') || name[4] != '/') return -EINVAL;
    const char *slash = strchr(name + 5, '/'), *file;
    if (!slash || slash - (name + 5) > 32) return -EINVAL;
    memcpy(partition, name + 5, (size_t)(slash - (name + 5))); partition[slash - (name + 5)] = 0;
    if (!partition_name(partition)) return -EINVAL;
    file = slash + 1;
    if (strcmp(file, "index.json")) {
        if (strspn(file, "0123456789abcdef") != 16 || file[16] != '/') return -EINVAL;
        memcpy(set, file, 16); set[16] = 0; file += 17;
        size_t n = strlen(file);
        if (!n || n > 40 || file[0] == '.') return -EINVAL;
        for (const char *c = file; *c; c++) if (!isalnum((unsigned char)*c) && !strchr("-_.", *c)) return -EINVAL;
    }
    snprintf(mount, 64, "/media/usb%c/%s", name[3], partition);
    snprintf(folder, PATH_BYTES, "%s%s/XZ_STEMS%s%s", XZ_DEV_ROOT, mount, set[0] ? "/" : "", set);
    return snprintf(path, PATH_BYTES, "%s/%s", folder, file) < (int)PATH_BYTES - 16 ? 0 : -ENAMETOOLONG;
}
/* A stick is there, not only the folder it is mounted on: that one lies in the unit's RAM. */
static int stick_mounted(const char *mount, char path[PATH_BYTES]) {
    struct stat st, port;
    snprintf(path, PATH_BYTES, "%s%.11s", XZ_DEV_ROOT, mount);   /* "/media/usbN" */
    if (stat(path, &port)) return 0;
    snprintf(path, PATH_BYTES, "%s%s", XZ_DEV_ROOT, mount);
    return !stat(path, &st) && S_ISDIR(st.st_mode) && XZ_DEV_IS_MOUNT(st, port) && mounted(mount);
}
static int plain_folder(const char *path) {
    struct stat st;
    if (mkdir(path, 0755) && errno != EEXIST) return -errno;
    return lstat(path, &st) || !S_ISDIR(st.st_mode) ? -ENOTDIR : 0;
}
static int command_stems(int client, uint32_t id, uint64_t length) {
    unsigned char head[XZ_DEV_STEMS_NAME + 32];
    char folder[PATH_BYTES], path[PATH_BYTES], part[PATH_BYTES + 8], up[PATH_BYTES], mount[64];
    struct statvfs space;
    struct stat st;
    uint64_t written = 0;
    const char *why = NULL;
    if (length <= sizeof head || move(client, head, sizeof head, 0, STALL_MS, 0)) return -1;
    uint64_t bytes = length - sizeof head;
    int rc = head[XZ_DEV_STEMS_NAME - 1] ? -EINVAL : stems_path((char *)head, folder, path, mount), busy;
    if (rc) why = "not a file of XZ_STEMS";
    else if ((busy = bridge.env.busy ? bridge.env.busy(bridge.env.ctx) : -EOPNOTSUPP)) {
        rc = -EBUSY; why = busy > 0 ? "a deck plays or MASTER REC records; its stick is needed" : "cannot tell whether a deck plays";
    } else if (!stick_mounted(mount, up)) {
        rc = -ENODEV; why = "no such USB stick";
    } else if (!lstat(path, &st)) { rc = -EEXIST; why = "that file is there already; nothing was changed"; }
    else if (statvfs(up, &space) || (uint64_t)space.f_bavail * space.f_frsize < bytes + (64u << 20)) { rc = -ENOSPC; why = "not enough space"; }
    else {
        snprintf(up, sizeof up, "%s%s/XZ_STEMS", XZ_DEV_ROOT, mount);
        if ((rc = plain_folder(up)) || (rc = plain_folder(folder))) why = "cannot make the folder";
    }
    if (rc) { refuse(client, XZ_DEV_STEMS_PUT, id, rc, why); return -1; }
    snprintf(part, sizeof part, "%s.part", path);
    unlink(part);
    rc = receive(client, part, bytes, head + XZ_DEV_STEMS_NAME, mount, &why, &written);
    if (rc > 0) return -1;
    if (!rc && rename(part, path)) { rc = -errno; why = "the file could not be put in place"; unlink(part); }
    if (rc) return refuse(client, XZ_DEV_STEMS_PUT, id, rc, why) || written < bytes ? -1 : 1;
    return reply(client, XZ_DEV_STEMS_PUT, id, 0, NULL, 0) ? -1 : 1;
}
static int write_script(char path[PATH_BYTES]) {
    char part[PATH_BYTES + 8];
    snprintf(path, PATH_BYTES, "%s" XZ_DEV_FOLDER "/reload.sh", XZ_DEV_ROOT);
    snprintf(part, sizeof part, "%s.part", path);
    unlink(part);
    int fd = open(part, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0700);
    if (fd < 0) return -errno;
    int ok = 1;
#ifdef XZ_DEV_BRIDGE_TEST
    ok = dprintf(fd, "XZ_ROOT='%s'\nHEALTH_S=%s\nIMAGE_S=8\nSETTLE_S=2\n", XZ_DEV_ROOT, xz_dev_test("XZDEV_TEST_HEALTH", "10")) > 0;
#else
    ok = dprintf(fd, "XZ_ROOT=''\nHEALTH_S=60\nIMAGE_S=90\nSETTLE_S=10\n") > 0;
#endif
    size_t at = 0, length = sizeof xz_dev_reload_script - 1;
    while (ok && at < length) {
        ssize_t n = write(fd, xz_dev_reload_script + at, length - at);
        if (n > 0) at += (size_t)n; else if (n && errno == EINTR) continue; else ok = 0;
    }
    if (close(fd)) ok = 0;
    return ok && !rename(part, path) ? 0 : -EIO;
}
static int command_apply(int client, uint32_t id, const unsigned char *payload) {
    uint32_t kind = get32(payload), flags = get32(payload + 4);
    char path[PATH_BYTES], script[PATH_BYTES], old[PATH_BYTES], number[16], out[96], why[160];
    unsigned char sha[32];
    uint64_t bytes;
    int busy, rc;
    if ((kind != XZ_DEV_OTA_LIBRARY && kind != XZ_DEV_OTA_IMAGE) || flags & ~XZ_DEV_OTA_FORCE)
        return refuse(client, XZ_DEV_OTA_APPLY, id, -EINVAL, "unknown kind or flags");
    struct staged *s = &bridge.staged[kind];
    if (!s->valid || memcmp(s->sha, payload + 8, sizeof sha)) return refuse(client, XZ_DEV_OTA_APPLY, id, -ENOENT, "that file was not uploaded");
    if (reload_running()) return refuse(client, XZ_DEV_OTA_APPLY, id, -EBUSY, "a reload is running");
    busy = bridge.env.busy ? bridge.env.busy(bridge.env.ctx) : -EOPNOTSUPP;
    if (busy && !(flags & XZ_DEV_OTA_FORCE))
        return refuse(client, XZ_DEV_OTA_APPLY, id, -EBUSY, busy > 0 ? "a deck plays or MASTER REC records; the restart would cut it off"
                                                                     : "cannot tell whether a deck plays");
    staged_path(kind, "", path);
    s->valid = 0;                                    /* used once */
    if (hash_file(path, &bytes, sha) || bytes != s->bytes || memcmp(sha, s->sha, sizeof sha))
        return refuse(client, XZ_DEV_OTA_APPLY, id, -EIO, "the uploaded file changed");
    if ((rc = own_folder()) || (rc = write_script(script))) return refuse(client, XZ_DEV_OTA_APPLY, id, rc, "cannot write the supervisor");
    snprintf(number, sizeof number, "%u", id);
    static const char *const stale[] = {"result.json", "pending", "healthy"};
    for (unsigned i = 0; i < 3; i++) { snprintf(old, sizeof old, "%s" XZ_DEV_FOLDER "/%s", XZ_DEV_ROOT, stale[i]); unlink(old); }
    reload_note(1, "%u: %s of %llu bytes, SHA-256 %02x%02x%02x%02x%02x%02x%02x%02x..., replaces player PID %ld", id, kinds[kind],
                (unsigned long long)bytes, sha[0], sha[1], sha[2], sha[3], sha[4], sha[5], sha[6], sha[7], (long)getpid());
    rc = bridge.env.reload ? bridge.env.reload(bridge.env.ctx, script, kinds[kind], bridge.stick, number) : -EOPNOTSUPP;
    if (rc < 0) snprintf(why, sizeof why, "cannot start the supervisor (error %d); the player was not touched", -rc);
    else { bridge.reload = rc; rc = supervisor_started(why); }
    if (rc) { reload_failed(id, kinds[kind], why); return refuse(client, XZ_DEV_OTA_APPLY, id, rc, why); }
    rc = bridge.reload;
    snprintf(out, sizeof out, "{\"reload\":%u,\"supervisor\":%d}", id, rc);
    return reply(client, XZ_DEV_OTA_APPLY, id, 0, out, strlen(out));
}

/* ---- One connection, and the thread ---- */

static int payload_fits(unsigned command, uint64_t length) {
    switch (command) {
    case XZ_DEV_STATUS: case XZ_DEV_SCREEN: case XZ_DEV_FILES: return !length;
    case XZ_DEV_OP: return length == 24;
    case XZ_DEV_TAP: return length == 8;
    case XZ_DEV_GET: return length && length < XZ_DEV_SMALL_MAX;
    case XZ_DEV_OTA_APPLY: return length == 40;
    case XZ_DEV_OTA_PUT: return length <= 40ull + XZ_DEV_IMAGE_MAX;
    case XZ_DEV_STEMS_PUT: return length > XZ_DEV_STEMS_NAME + 32ull && length <= XZ_DEV_STEMS_NAME + 32ull + XZ_DEV_STEM_MAX;
    default: return 0;
    }
}
static void probe(void);
/* Ends a connection so that the last answer arrives: closing with unread bytes would reset it, and the reset can
 * overtake the answer. Reads on until the client is done, or has been quiet for 300 ms, or the time is up. */
static void finish(int client, uint32_t limit) {
    uint32_t began = now_ms();
    struct pollfd wait = {client, POLLIN, 0};
    shutdown(client, SHUT_WR);
    while (!stopping() && now_ms() - began < limit && poll(&wait, 1, 300) > 0)
        if (recv(client, bridge.buffer, CHUNK, MSG_DONTWAIT) <= 0) break;
}
/* 1 when the client showed the token. */
static int serve(int client) {
    unsigned char header[XZ_DEV_REQUEST_BYTES], payload[XZ_DEV_SMALL_MAX + 1];
    int one = 1, known = 0;
    (void)setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    for (int first = 1; !stopping(); first = 0) {
        if (!first) {
            uint32_t since = now_ms();
            struct pollfd wait = {client, POLLIN, 0};
            while (!stopping() && now_ms() - since < IDLE_MS && poll(&wait, 1, 100) <= 0) probe();
            if (!token_present()) return known;
        }
        if (move(client, header, sizeof header, 0, HEADER_MS, now_ms() + HEADER_MS)) return known;
        if (memcmp(header, "XZDV", 4) || get16(header + 4) != XZ_DEV_VERSION) return known;
        unsigned command = get16(header + 6);
        uint32_t id = get32(header + 8);
        uint64_t length = get64(header + 16);
        if (!xz_dev_token_equal(header + 24, bridge.token)) {
            char line[96];
            if (bridge.refused < 8) bridge.refused++;
            snprintf(line, sizeof line, "DEV_BRIDGE refused a wrong token (%u in a row)", bridge.refused);
            xz_log(line);
            for (unsigned i = 0; i < bridge.refused && !stopping(); i++) usleep(250000);
            (void)reply_header(client, command, id, -EACCES, 0);
            return known;
        }
        bridge.refused = 0;
        known = 1;
        if (get32(header + 12) || !payload_fits(command, length)) {
            (void)refuse(client, command, id, -EINVAL, "unknown command, flags or payload size");
            return known;
        }
        if (command == XZ_DEV_OTA_PUT) { if (command_put(client, id, length) < 0) return known; continue; }
        if (command == XZ_DEV_STEMS_PUT) { if (command_stems(client, id, length) < 0) return known; continue; }
        if (length && move(client, payload, (size_t)length, 0, STALL_MS, 0)) return known;
        payload[length] = 0;
        int rc = -1;
        switch (command) {
        case XZ_DEV_STATUS: rc = command_status(client, id); break;
        case XZ_DEV_SCREEN: rc = command_screen(client, id); break;
        case XZ_DEV_OP: rc = command_op(client, id, payload); break;
        case XZ_DEV_TAP: rc = command_tap(client, id, payload); break;
        case XZ_DEV_FILES: rc = command_files(client, id); break;
        case XZ_DEV_GET: rc = strlen((char *)payload) == length ? command_get(client, id, (char *)payload)
                              : refuse(client, command, id, -EINVAL, "unknown file name"); break;
        case XZ_DEV_OTA_APPLY: rc = command_apply(client, id, payload); break;
        }
        if (rc) return known;
    }
    return known;
}
/* After a reload: tells the supervisor that this player runs, its port is open and its interface thread answers. */
static void probe(void) {
    char path[PATH_BYTES], part[PATH_BYTES + 8], text[16];
    uint32_t now = now_ms();
    if (!bridge.probing || (int32_t)(now - bridge.probe_at) < 0) return;
    bridge.probe_at = now + 500u;
    if (!interface_answers()) return;
    snprintf(path, sizeof path, "%s" XZ_DEV_FOLDER "/healthy", XZ_DEV_ROOT);
    snprintf(part, sizeof part, "%s.part", path);
    int n = snprintf(text, sizeof text, "%ld\n", (long)getpid());
    int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return;
    int ok = write(fd, text, (size_t)n) == n;
    if (close(fd) || !ok || rename(part, path)) return;
    bridge.probing = 0;
    xz_log("DEV_BRIDGE this player answers; the reload may keep it");
}
static void *bridge_main(void *unused) {
    char line[96];
    int listener = -1, told = 0;
    uint32_t looked = now_ms();
    (void)unused;
    (void)setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10); /* this thread only; the reload undoes it */
    bridge.buffer = malloc(CHUNK + 1u);
    while (bridge.buffer && !stopping()) {
        if (now_ms() - looked >= TOKEN_LOOK_MS || listener < 0) {
            if (!token_present()) { xz_log("DEV_BRIDGE token or stick gone; port closed"); break; }
            looked = now_ms();
            (void)reload_running();                  /* so that a killed supervisor is written down without a client */
        }
        if (listener < 0) {
            listener = listen_on_lan();
            if (listener < 0) {
                if (told != listener) { snprintf(line, sizeof line, "DEV_BRIDGE no port yet: error %d", -listener); xz_log(line); told = listener; }
                usleep(200000);
                continue;
            }
            snprintf(line, sizeof line, "DEV_BRIDGE_LISTENING port=%d interface=%s", XZ_PORT_DEV_BRIDGE, XZ_DEV_INTERFACE);
            xz_log(line);
        }
        probe();
        struct pollfd wait = {listener, POLLIN, 0};
        if (poll(&wait, 1, 200) <= 0) continue;
        struct sockaddr_in peer;
        socklen_t size = sizeof peer;
        int client = accept(listener, (struct sockaddr *)&peer, &size);
        if (client < 0) continue;
        (void)fcntl(client, F_SETFD, FD_CLOEXEC);
        if (on_link(client, &peer) && token_present()) finish(client, serve(client) ? STALL_MS : 1000u);
        close(client);
    }
    if (listener >= 0) close(listener);
    if (bridge.env.closed) bridge.env.closed(bridge.env.ctx);
    free(bridge.buffer); bridge.buffer = NULL;
    memset(bridge.token, 0, sizeof bridge.token);
    return NULL;
}
int xz_dev_bridge_launch(const struct xz_dev_env *env, const char *stick) {
    unsigned char token[XZ_DEV_TOKEN_MAX];
    char path[PATH_BYTES];
    if (bridge.started) return -EALREADY;
    if (!xz_dev_token_read(stick, token)) return 0;
    memset(&bridge, 0, sizeof bridge);
    memcpy(bridge.token, token, sizeof token);
    snprintf(bridge.stick, sizeof bridge.stick, "%s", stick);
    if (env) bridge.env = *env;
    snprintf(path, sizeof path, "%s" XZ_DEV_FOLDER "/pending", XZ_DEV_ROOT);
    bridge.probing = !access(path, F_OK);
    bridge.probe_at = now_ms();
    /* Cores 0 and 2 and a small stack, as tracklist_runtime.c: the player runs out of address space before RAM. */
    pthread_attr_t a;
    if (pthread_attr_init(&a)) return -ENOMEM;
    cpu_set_t cores;
    CPU_ZERO(&cores); CPU_SET(0, &cores); CPU_SET(2, &cores);
    (void)pthread_attr_setaffinity_np(&a, sizeof cores, &cores);
    int error = pthread_attr_setstacksize(&a, 512u << 10);
    if (!error) error = pthread_create(&bridge.thread, &a, bridge_main, NULL);
    pthread_attr_destroy(&a);
    if (error) return -error;
    bridge.started = 1;
    return 1;
}
void xz_dev_bridge_stop(void) {
    if (!bridge.started) return;
    __atomic_store_n(&bridge.stop, 1u, __ATOMIC_RELEASE);
    pthread_join(bridge.thread, NULL);
    bridge.started = 0;
}
