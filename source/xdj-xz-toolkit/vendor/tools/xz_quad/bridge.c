#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "sha256.h"
#include "contract.h"
#include "port_layout.h"

/* Firmware libc predates the C99 scanf symbol added in glibc 2.7. */
extern int legacy_sscanf(const char *, const char *, ...) __asm__("sscanf");
#define sscanf legacy_sscanf

#define RUN "/dev/shm/xz-four-deck"
#define NODE RUN "/usb-audio"
#define USB "/sys/bus/usb/devices/"
#define MODULE "/sys/module/xz_hub_depth/"
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MUSIC_PARTITIONS 16 /* a stick has up to two or three; several share the hub ports */

static volatile sig_atomic_t stopping;
static void stop_signal(int sig) { (void)sig; stopping = 1; }

static int text_file(const char *path, char *out, size_t capacity)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, out, capacity - 1);
    close(fd);
    if (n < 0 || (size_t)n == capacity - 1) return -1;
    out[n] = 0;
    while (n && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = 0;
    return (int)n;
}

static int equals(const char *path, const char *value)
{
    char actual[256];
    return text_file(path, actual, sizeof(actual)) >= 0 && !strcmp(actual, value);
}

static int attribute(const char *device, const char *key, const char *value)
{
    char path[512];
    int n = snprintf(path, sizeof(path), USB "%s/%s", device, key);
    return n > 0 && n < (int)sizeof(path) && equals(path, value);
}

static int decimal(const char *text, unsigned long *value)
{
    if (!*text) return 0;
    for (const char *p = text; *p; p++) if (!isdigit((unsigned char)*p)) return 0;
    errno = 0;
    *value = strtoul(text, NULL, 10);
    return !errno;
}

static int number_file(const char *path, unsigned long *value)
{
    char text[40];
    return text_file(path, text, sizeof(text)) >= 0 && decimal(text, value);
}

static int read_at(int fd, uint64_t address, void *out, size_t bytes)
{
    return pread(fd, out, bytes, (off_t)address) == (ssize_t)bytes;
}

static int hash_file(const char *path, const char *expected, int nofollow, struct stat *identity)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | (nofollow ? O_NOFOLLOW : 0));
    if (fd < 0) return 0;
    struct stat before, after;
    int ok = fstat(fd, &before) == 0 && S_ISREG(before.st_mode);
    SHA256_CTX ctx;
    sha256_init(&ctx);
    unsigned char block[16384], digest[32];
    ssize_t n = 0;
    while (ok && (n = read(fd, block, sizeof(block))) > 0) sha256_update(&ctx, block, (size_t)n);
    ok = ok && n == 0 && fstat(fd, &after) == 0 && before.st_ino == after.st_ino &&
        before.st_dev == after.st_dev && before.st_size == after.st_size && before.st_mtime == after.st_mtime;
    close(fd);
    sha256_final(&ctx, digest);
    char hex[65];
    for (size_t i = 0; i < sizeof(digest); i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    if (identity) *identity = before;
    return ok && !strcmp(hex, expected);
}

static int ram_path(const char *path)
{
    struct statfs fs;
    char resolved[PATH_MAX];
    return realpath(path, resolved) && !strcmp(path, resolved) &&
        !strncmp(path, "/dev/shm/", 9) && statfs(path, &fs) == 0 && fs.f_type == 0x01021994;
}

/* One numeric field of /proc/PID/stat, counted as in proc(5); 0 when the process has gone. */
static unsigned long long stat_field(pid_t pid, int wanted)
{
    char path[64], data[2048];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    if (text_file(path, data, sizeof(data)) < 0) return 0;
    char *p = strrchr(data, ')');
    if (!p || p[1] != ' ') return 0;
    p += 2;
    for (int field = 3; field < wanted; field++) {
        p = strchr(p, ' ');
        if (!p) return 0;
        p++;
    }
    return strtoull(p, NULL, 10);
}

static unsigned long long start_time(pid_t pid)
{
    return stat_field(pid, 22);
}

static int process_set(pid_t pid)
{
    DIR *dir = opendir("/proc");
    if (!dir) return 0;
    struct dirent *entry;
    int ok = 1;
    while ((entry = readdir(dir))) {
        unsigned long other;
        char path[80], comm[128];
        if (!decimal(entry->d_name, &other)) continue;
        snprintf(path, sizeof(path), "/proc/%lu/comm", other);
        if (text_file(path, comm, sizeof(comm)) < 0) continue;
        if (!strcmp(comm, "app")) ok = 0;
        if (strcmp(comm, "rbp") || other == (unsigned long)pid) continue;
        /* The player starts programs, and each carries its name until it runs one: with a full memory and a busy
         * drive for longer than any wait here. A child of the player is never a second player. */
        unsigned long long parent = stat_field((pid_t)other, 4);
        if (parent && parent != (unsigned long long)pid) ok = 0;
    }
    closedir(dir);
    return ok; /* whether the player itself runs is native_alive's question: its main thread may change its name */
}

/* A set that is wrong for one read is read again; only one that stays wrong for over half a second counts. */
static int debounce_wait(int milliseconds);
static int process_set_settled(pid_t pid)
{
    for (unsigned i = 0; i < 3; i++) {
        if (process_set(pid)) return 1;
        if (i < 2 && !debounce_wait(300)) return 0;
    }
    return 0;
}

/* A check that ends the route for good must not hang on one read that went wrong. */
#define SETTLED(check) ((check) || (debounce_wait(300) && ((check) || (debounce_wait(300) && (check)))))

static int64_t monotonic_ms(void)
{
    struct timespec now;
    if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &now)) return 0;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* Process-local, immutable boot/media ownership; never persisted or caller supplied. */
enum binding_state { BINDING_NEW, BINDING_ACTIVE, BINDING_RETIRED };
enum admission_result { ADMIT_WAIT, ADMIT_READY, ADMIT_UNSUPPORTED, ADMIT_RACE, ADMIT_FATAL };
struct file_identity { uint64_t device, inode, rdev; };
struct observation {
    char boot[40], mac[32], vendor[8], product[8], serial[132];
    char source[32], mount[64], kind[16], mount_line[1024], ancestry[PATH_MAX];
    unsigned long devnum, busnum;
    unsigned music_port, mount_count;
    int serial_length; /* Zero records absence; no synthesized identity. */
    struct file_identity usb, partition, block, volume;
    unsigned char sector_sha[32];
};
/* Which mounted partitions a scan takes: the only one there may be, every one, or every one but the unsupported
 * partitions of a guest stick (behind a hub, shared_hub mode): those are left alone and logged once. */
enum music_scope { MUSIC_ONE, MUSIC_ALL, MUSIC_ALL_GUESTS };
struct binding {
    enum binding_state state;
    struct observation identity;
    int volume_fd, block_fd;
    unsigned media_index;
    enum music_scope scope;
    const char *reason;
};

static struct file_identity file_identity(const struct stat *s)
{
    return (struct file_identity){s->st_dev, s->st_ino, s->st_rdev};
}

static int same_file(int fd, const char *path, struct file_identity *identity, mode_t type)
{
    struct stat descriptor, current;
    if (fstat(fd, &descriptor) || lstat(path, &current) ||
        (descriptor.st_mode & S_IFMT) != type || (current.st_mode & S_IFMT) != type) return 0;
    *identity = file_identity(&descriptor);
    struct file_identity other = file_identity(&current);
    return !memcmp(identity, &other, sizeof(other));
}

static int hex_text(const char *p, size_t length)
{
    if (strlen(p) != length) return 0;
    for (size_t i = 0; i < length; i++)
        if (!isdigit((unsigned char)p[i]) && !(p[i] >= 'a' && p[i] <= 'f')) return 0;
    return 1;
}

static int unit_identity(struct observation *o)
{
    if (text_file("/proc/sys/kernel/random/boot_id", o->boot, sizeof(o->boot)) != 36 ||
        text_file("/sys/class/net/eth0/address", o->mac, sizeof(o->mac)) != 17) return 0;
    unsigned nonzero = 0;
    for (unsigned i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (o->boot[i] != '-') return 0; }
        else if (!isxdigit((unsigned char)o->boot[i])) return 0;
    }
    for (unsigned i = 0; i < 17; i++) {
        if (i % 3 == 2) { if (o->mac[i] != ':') return 0; }
        else { if (!isxdigit((unsigned char)o->mac[i])) return 0; nonzero |= o->mac[i] != '0'; }
    }
    /* A valid unicast MAC is observed, never used to infer firmware/model eligibility. */
    return nonzero && !(strtoul(o->mac, NULL, 16) & 1);
}

static int device_numbers(const char *text, unsigned *a, unsigned *b)
{
    char copy[40];
    if (strlen(text) >= sizeof(copy)) return 0;
    strcpy(copy, text);
    char *colon = strchr(copy, ':');
    if (!colon) return 0;
    *colon++ = 0;
    unsigned long first, second;
    if (!decimal(copy, &first) || !decimal(colon, &second) || first > 4095 || second > 1048575) return 0;
    *a = (unsigned)first; *b = (unsigned)second;
    return 1;
}

static int music_endpoint(const char *ancestry, const struct xz_quad_port *port, char endpoint[32]);
static void log_line(const char *message);

/* A partition of a stick one level behind a hub in this top port. Anything deeper or elsewhere is no guest. */
static int guest_partition(const char *block, const struct xz_quad_port *port)
{
    char path[128], ancestry[PATH_MAX], endpoint[32];
    if (strncmp(block, "/dev/sd", 7) || strlen(block) > 40) return 0;
    for (const char *p = block + 7; *p; p++) if (!isalnum((unsigned char)*p)) return 0;
    snprintf(path, sizeof(path), "/sys/class/block/%s", block + 5);
    return realpath(path, ancestry) && music_endpoint(ancestry, port, endpoint) && strcmp(endpoint, port->usb);
}

/* One log line per partition and reason; the name was checked by guest_partition. */
static void guest_skipped(const char *block, const char *reason)
{
    static char said[MUSIC_PARTITIONS][128];
    static unsigned next;
    char line[128];
    snprintf(line, sizeof(line), "SKIPPED_GUEST_PARTITION %.40s %.40s", block + 5, reason);
    for (unsigned i = 0; i < COUNT(said); i++) if (!strcmp(said[i], line)) return;
    strcpy(said[next], line);
    next = (next + 1) % COUNT(said);
    log_line(line);
}

static int sd_block_name(const char *block)
{
    if (strncmp(block, "/dev/sd", 7) || !islower((unsigned char)block[7]) || strlen(block) > 40) return 0;
    for (const char *p = block + 7; *p; p++) if (!isalnum((unsigned char)*p)) return 0;
    return 1;
}

static int block_attached(const char *block)
{
    char path[128];
    struct stat st;
    if (!sd_block_name(block)) return 0;
    snprintf(path, sizeof(path), "/sys/class/block/%s", block + 5);
    if (stat(path, &st) == 0) return 1;
    return errno != ENOENT;
}

/* fields[dash] is "-". Ordinary sd partitions, including later partitions, mounted where the stock udev rule puts
 * them; sysfs corroborates below. */
static int music_line(char *const *fields, unsigned n, unsigned dash, const struct xz_quad_port *port)
{
    if (dash + 4 != n || strcmp(fields[3], "/")) return 0;
    const char *kind = fields[dash + 1], *block = fields[dash + 2];
    size_t mount_length = strlen(port->mount);
    if (strcmp(kind, "vfat") && strcmp(kind, "fuseblk") && strcmp(kind, "exfat") && strcmp(kind, "hfsplus")) return 0;
    if (strncmp(block, "/dev/sd", 7) || strlen(block) >= sizeof(((struct observation *)0)->source)) return 0;
    const char *p = block + 7;
    while (*p >= 'a' && *p <= 'z') p++;
    unsigned long partition;
    return p != block + 7 && *p != '0' && decimal(p, &partition) && partition && partition <= 1048575 &&
        fields[4][mount_length] == '/' && !strcmp(fields[4] + mount_length + 1, block + 5) &&
        strlen(fields[4]) < sizeof(((struct observation *)0)->mount);
}

static enum admission_result music_mount(struct observation *o, unsigned *mount_major,
    unsigned *mount_minor, const char **reason, unsigned selected, enum music_scope scope)
{
    *reason = "WAIT_MUSIC_MOUNT";
    FILE *file = fopen("/proc/self/mountinfo", "r");
    if (!file) { *reason = "UNSUPPORTED_MUSIC_INVENTORY"; return ADMIT_UNSUPPORTED; }
    char line[1024];
    unsigned lines = 0, matches = 0;
    int ok = 1;
    while (fgets(line, sizeof(line), file)) {
        if (++lines > 256 || !strchr(line, '\n')) { ok = 0; break; }
        char copy[1024], *fields[32], *save = NULL;
        strcpy(copy, line);
        unsigned n = 0;
        for (char *p = strtok_r(copy, " \n", &save); p; p = strtok_r(NULL, " \n", &save)) {
            if (n == COUNT(fields)) { ok = 0; break; }
            fields[n++] = p;
        }
        if (!ok || n < 10) { ok = 0; break; }
        unsigned long id, parent;
        if (!decimal(fields[0], &id) || !id || !decimal(fields[1], &parent) ||
            !device_numbers(fields[2], mount_major, mount_minor)) { ok = 0; break; }
        const struct xz_quad_port *port = NULL;
        for (unsigned top = 1; top <= 2; top++) {
            const struct xz_quad_port *candidate = xz_quad_port(top);
            size_t length = strlen(candidate->mount);
            if (!strncmp(fields[4], candidate->mount, length) &&
                (!fields[4][length] || fields[4][length] == '/')) port = candidate;
        }
        if (!port) continue;
        unsigned dash = 6;
        while (dash < n && strcmp(fields[dash], "-")) dash++;
        if (!music_line(fields, n, dash, port)) {
            int music_fs = dash + 1 < n && (!strcmp(fields[dash + 1], "vfat") || !strcmp(fields[dash + 1], "fuseblk") ||
                                            !strcmp(fields[dash + 1], "exfat") || !strcmp(fields[dash + 1], "hfsplus"));
            if ((scope == MUSIC_ALL_GUESTS || (scope == MUSIC_ALL && music_fs)) &&
                dash + 4 == n && !strcmp(fields[3], "/") &&
                sd_block_name(fields[dash + 2]) && !block_attached(fields[dash + 2])) {
                guest_skipped(fields[dash + 2], "DETACHED_MUSIC_MOUNT");
                continue;
            }
            if (scope == MUSIC_ALL_GUESTS && dash + 2 < n && guest_partition(fields[dash + 2], port)) {
                guest_skipped(fields[dash + 2], "UNSUPPORTED_MUSIC_MOUNT");
                continue;
            }
            ok = 0; break;
        }
        const char *kind = fields[dash + 1], *block = fields[dash + 2];
        /* A hot-unplugged stick whose FUSE/VFS mount lingered after udev's single umount failed EBUSY has no
         * sysfs block node left; skip the dead mount in inventory scans so it cannot wedge 4-deck admission. */
        if (scope != MUSIC_ONE && !block_attached(block)) {
            guest_skipped(block, "DETACHED_MUSIC_MOUNT");
            continue;
        }
        if (++matches > MUSIC_PARTITIONS || (scope == MUSIC_ONE && matches != 1)) { ok = 0; break; }
        if (matches - 1 != selected) continue;
        strcpy(o->source, block); strcpy(o->mount, fields[4]); strcpy(o->kind, kind);
        o->music_port = port->top;
        strcpy(o->mount_line, line);
    }
    if (ferror(file) || !lines) ok = 0;
    fclose(file);
    if (!ok) { *reason = "UNSUPPORTED_MUSIC_MOUNT"; return ADMIT_UNSUPPORTED; }
    o->mount_count = matches;
    if (!matches || selected >= matches) return ADMIT_WAIT;
    if (sscanf(o->mount_line, "%*u %*u %u:%u", mount_major, mount_minor) != 2) {
        *reason = "UNSUPPORTED_MUSIC_MOUNT"; return ADMIT_UNSUPPORTED;
    }
    return ADMIT_READY;
}

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int volume_identity(int block, const char *kind, unsigned char digest[32])
{
    unsigned char header[512];
    SHA256_CTX ctx;
    sha256_init(&ctx);
    if (!strcmp(kind, "hfsplus")) {
        /* TN1150 / Linux hfsplus_raw.h: direct volume header at byte 1024.
         * Hash signature/version, creation, geometry and Finder volume ID only.
         * Attributes, journal/mount state, dates, counters, allocation, Finder
         * windows and special-file forks change during normal filesystem use. */
        if (!read_at(block, 1024, header, sizeof(header)) ||
            !((header[0] == 'H' && header[1] == '+' && header[2] == 0 && header[3] == 4) ||
              (header[0] == 'H' && header[1] == 'X' && header[2] == 0 && header[3] == 5))) return 0;
        uint32_t size = be32(header + 40), count = be32(header + 44);
        if (size < 512 || size > (1u << 30) || (size & (size - 1)) || !count) return 0;
        sha256_update(&ctx, header, 4);
        sha256_update(&ctx, header + 16, 4);
        sha256_update(&ctx, header + 40, 8);
        sha256_update(&ctx, header + 104, 8);
    } else {
        if (!read_at(block, 0, header, sizeof(header)) || header[510] != 0x55 || header[511] != 0xaa) return 0;
        if (!strcmp(kind, "vfat")) {
            if (!memcmp(header + 54, "FAT16   ", 8)) header[37] = 0;
            else if (!memcmp(header + 82, "FAT32   ", 8)) header[65] = 0;
            else return 0;
        } else {
            if (memcmp(header + 3, "EXFAT   ", 8)) return 0;
            /* exFAT boot-checksum exclusions: flags and percent in use. */
            header[106] = header[107] = header[112] = 0;
        }
        sha256_update(&ctx, header, sizeof(header));
    }
    sha256_final(&ctx, digest);
    return 1;
}

static int music_endpoint(const char *ancestry, const struct xz_quad_port *port, char endpoint[32])
{
    char root[64];
    snprintf(root, sizeof(root), "/usb2/2-1/%s/", port->usb);
    const char *p = strstr(ancestry, root);
    if (!p || strstr(p + 1, root)) return 0;
    p += strlen(root);
    size_t top_length = strlen(port->usb);
    if (!strncmp(p, port->usb, top_length) && !strncmp(p + top_length, ":1.0/", 5)) {
        strcpy(endpoint, port->usb);
        return 1;
    }
    if (strncmp(p, port->usb, top_length) || p[top_length] != '.' ||
        !attribute(port->usb, "bDeviceClass", "09") || !attribute(port->usb, "speed", "480") ||
        (attribute(port->usb, "idVendor", "2b73") && attribute(port->usb, "idProduct", "002e"))) return 0;
    const char *number = p + top_length + 1, *slash = strchr(number, '/');
    if (!slash || slash - number < 1 || slash - number > 2) return 0;
    char child[3] = {0};
    memcpy(child, number, (size_t)(slash - number));
    unsigned long value;
    if (child[0] == '0' || !decimal(child, &value) || value < 1 || value > 31) return 0;
    size_t length = (size_t)(slash - p);
    if (length >= 32) return 0;
    memcpy(endpoint, p, length); endpoint[length] = 0;
    return !strncmp(slash + 1, endpoint, length) && !strncmp(slash + 1 + length, ":1.0/", 5);
}

static enum admission_result observe_music(struct observation *o, int *keep_volume,
    int *keep_block, const char **reason, unsigned selected, enum music_scope scope)
{
    memset(o, 0, sizeof(*o));
    unsigned mount_major, mount_minor, block_major, block_minor;
    unsigned long bus, number;
    char path[128], dev[40], by_number[PATH_MAX], disk[32];
    int volume = -1, block = -1;
    enum admission_result result = music_mount(o, &mount_major, &mount_minor, reason, selected, scope);
    if (result != ADMIT_READY) return result;
    const struct xz_quad_port *port = xz_quad_port(o->music_port);
    char endpoint[32];
    result = ADMIT_UNSUPPORTED;
    *reason = "UNSUPPORTED_MUSIC_TOPOLOGY";
    snprintf(path, sizeof(path), "/sys/class/block/%s", o->source + 5);
    if (!realpath(path, o->ancestry) || !music_endpoint(o->ancestry, port, endpoint)) goto done;
    /* Keep the diagnostic IDs understood by existing report/status readers. */
    *reason = "UNSUPPORTED_UNIT_OR_USB2_TOPOLOGY";
    snprintf(path, sizeof(path), USB "%s/devnum", endpoint);
    if (!number_file(path, &number) || number < 1 || number > 127) goto done;
    snprintf(path, sizeof(path), USB "%s/busnum", endpoint);
    if (!number_file(path, &bus) || bus != 2) goto done;
    snprintf(path, sizeof(path), USB "%s/idVendor", endpoint);
    if (text_file(path, o->vendor, sizeof(o->vendor)) != 4 || !hex_text(o->vendor, 4)) goto done;
    snprintf(path, sizeof(path), USB "%s/idProduct", endpoint);
    if (!unit_identity(o) ||
        !attribute("2-1", "idVendor", "0451") || !attribute("2-1", "idProduct", "8027") ||
        text_file(path, o->product, sizeof(o->product)) != 4 || !hex_text(o->product, 4)) goto done;
    *reason = "UNSUPPORTED_MUSIC_SERIAL_LENGTH";
    errno = 0;
    snprintf(path, sizeof(path), USB "%s/serial", endpoint);
    int length = text_file(path, o->serial, sizeof(o->serial));
    if (length < 0) {
        if (!errno) goto done; /* Bounded text_file rejected a long attribute. */
        if (errno != ENOENT) { *reason = "WAIT_MUSIC_SERIAL_READ"; result = ADMIT_WAIT; goto done; }
        memset(o->serial, 0, sizeof(o->serial)); length = 0;
    }
    if (length > 128) goto done;
    o->serial_length = length;
    struct stat usb, partition;
    *reason = "UNSUPPORTED_USB2_BLOCK_ANCESTRY";
    snprintf(path, sizeof(path), USB "%s", endpoint);
    if (stat(path, &usb) || !S_ISDIR(usb.st_mode)) goto done;
    o->usb = file_identity(&usb); o->busnum = bus; o->devnum = number;
    snprintf(path, sizeof(path), "/sys/class/block/%s", o->source + 5);
    if (!realpath(path, o->ancestry) ||
        stat(path, &partition)) goto done;
    o->partition = file_identity(&partition);
    strcpy(disk, o->source + 5);
    char *digits = disk + 2;
    while (*digits >= 'a' && *digits <= 'z') digits++;
    unsigned long expected_partition, actual_partition;
    if (!decimal(digits, &expected_partition)) goto done;
    *digits = 0;
    snprintf(path, sizeof(path), "/sys/class/block/%s/partition", o->source + 5);
    if (!number_file(path, &actual_partition) || actual_partition != expected_partition) goto done;
    snprintf(path, sizeof(path), "/sys/class/block/%s/removable", disk);
    if (!equals(path, "0") && !equals(path, "1")) goto done;
    snprintf(path, sizeof(path), "/sys/class/block/%s/dev", o->source + 5);
    if (text_file(path, dev, sizeof(dev)) < 1 || !device_numbers(dev, &block_major, &block_minor)) goto done;
    snprintf(path, sizeof(path), "/sys/dev/block/%u:%u", block_major, block_minor);
    if (!realpath(path, by_number) || strcmp(by_number, o->ancestry)) goto done;
    *reason = "WAIT_MUSIC_DESCRIPTORS"; result = ADMIT_WAIT;
    volume = open(o->mount, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    block = open(o->source, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (volume < 0 || block < 0) goto done;
    *reason = "RACE_MUSIC_DESCRIPTORS"; result = ADMIT_RACE;
    if (!same_file(volume, o->mount, &o->volume, S_IFDIR) ||
        !same_file(block, o->source, &o->block, S_IFBLK) ||
        o->volume.device != (uint64_t)makedev(mount_major, mount_minor) ||
        o->block.rdev != (uint64_t)makedev(block_major, block_minor)) goto done;
    *reason = "UNSUPPORTED_MUSIC_FILESYSTEM"; result = ADMIT_UNSUPPORTED;
    if (!volume_identity(block, o->kind, o->sector_sha)) goto done;
    struct file_identity checked;
    *reason = "RACE_MUSIC_DESCRIPTORS"; result = ADMIT_RACE;
    if (!same_file(volume, o->mount, &checked, S_IFDIR) || memcmp(&checked, &o->volume, sizeof(checked)) ||
        !same_file(block, o->source, &checked, S_IFBLK) || memcmp(&checked, &o->block, sizeof(checked))) goto done;
    *reason = "MUSIC_READY"; result = ADMIT_READY;
done:
    if (result == ADMIT_READY && keep_volume && keep_block) { *keep_volume = volume; *keep_block = block; }
    else { if (volume >= 0) close(volume); if (block >= 0) close(block); }
    return result;
}

static void binding_close(struct binding *binding)
{
    if (binding->volume_fd >= 0) close(binding->volume_fd);
    if (binding->block_fd >= 0) close(binding->block_fd);
    binding->volume_fd = binding->block_fd = -1;
    binding->state = BINDING_RETIRED;
}

static int binding_check(struct binding *binding)
{
    struct observation now, again;
    struct file_identity volume, block;
    const char *reason;
    if (binding->state == BINDING_ACTIVE &&
        same_file(binding->volume_fd, binding->identity.mount, &volume, S_IFDIR) &&
        !memcmp(&volume, &binding->identity.volume, sizeof(volume)) &&
        same_file(binding->block_fd, binding->identity.source, &block, S_IFBLK) &&
        !memcmp(&block, &binding->identity.block, sizeof(block)) &&
        observe_music(&now, NULL, NULL, &reason, binding->media_index, binding->scope) == ADMIT_READY &&
        observe_music(&again, NULL, NULL, &reason, binding->media_index, binding->scope) == ADMIT_READY &&
        !memcmp(&now, &again, sizeof(now)) && !memcmp(&now, &binding->identity, sizeof(now))) return 1;
    binding_close(binding);
    return 0;
}

struct native {
    pid_t pid;
    int memory;
    unsigned long long start;
    uint32_t engine, begin, count;
};

static int native_engine(const struct native *native, uint32_t *engine, uint32_t *begin, uint32_t *count)
{
    uint32_t range[2];
    if (!read_at(native->memory, 0x10e9688, engine, 4) ||
        *engine < 0x10000 || *engine > UINT32_MAX - 20 || (*engine & 3) ||
        !read_at(native->memory, *engine + 12, range, 8) ||
        range[1] < range[0] || range[1] - range[0] > 8 || (range[1] & 3)) return 0;
    if (!range[0]) {
        if (range[1]) return 0;
    } else if (range[0] < 0x10000 || range[0] > UINT32_MAX - 8 || (range[0] & 3)) return 0;
    *begin = range[0];
    *count = (range[1] - range[0]) / 4;
    return 1;
}

static int native_alive(struct native *native)
{
    uint32_t engine, begin, count, again_engine, again_begin, again_count;
    if (!native->start || start_time(native->pid) != native->start) return 0;
    if (!native->engine) return 1;
    if (!native_engine(native, &engine, &begin, &count) || engine != native->engine ||
        count < native->count || (count == native->count && begin != native->begin) ||
        !native_engine(native, &again_engine, &again_begin, &again_count) ||
        engine != again_engine || begin != again_begin || count != again_count ||
        start_time(native->pid) != native->start) return 0;
    /* Construction may grow/reallocate a short vector. Once full, its storage
       stays pinned; shrinking or replacing it still ends this helper session. */
    native->begin = begin;
    native->count = count;
    return 1;
}

static int native_decks_ready(struct native *native)
{
    if (native->engine) return native_alive(native);
    uint32_t engine, begin, count, again_engine, again_begin, again_count;
    if (!native_alive(native) || !native_engine(native, &engine, &begin, &count) ||
        !native_engine(native, &again_engine, &again_begin, &again_count) ||
        engine != again_engine || begin != again_begin || count != again_count ||
        !native_alive(native)) return 0;
    native->engine = engine;
    native->begin = begin;
    native->count = count;
    return 1;
}

static int native_stopped(struct native *native)
{
    uint32_t engine, begin, count, players[2] = {0}, again[2] = {0};
    if (!native->engine || !native_alive(native) ||
        !native_engine(native, &engine, &begin, &count) || engine != native->engine ||
        begin != native->begin || count != native->count ||
        (count && !read_at(native->memory, begin, players, count * 4))) return 0;
    for (unsigned pass = 0; pass < 2; pass++) {
        for (unsigned i = 0; i < count; i++) {
            if (!players[i]) continue;
            unsigned char playing;
            /* PlayEngine::isPlaying (0x494ec) reads this byte, not +0xe76. */
            if (players[i] < 0x10000 || players[i] > UINT32_MAX - 0xe78 || (players[i] & 3) ||
                !read_at(native->memory, (uint64_t)players[i] + 0xe77, &playing, sizeof(playing)) || playing) return 0;
        }
        uint32_t again_engine, again_begin, again_count;
        if (!native_engine(native, &again_engine, &again_begin, &again_count) ||
            engine != again_engine || begin != again_begin || count != again_count ||
            (count && !read_at(native->memory, begin, again, count * 4)) ||
            memcmp(players, again, sizeof(players))) return 0;
    }
    return native_alive(native) && begin == native->begin && count == native->count;
}

/* Only a fully captured temporary candidate can become ACTIVE. Never revive RETIRED. */
static enum admission_result binding_admit(struct binding *binding, struct native *native)
{
    if (binding->state != BINDING_NEW) { binding->reason = "FATAL_BINDING_NOT_NEW"; return ADMIT_FATAL; }
    struct binding candidate = {.volume_fd = -1, .block_fd = -1,
        .media_index = binding->media_index, .scope = binding->scope};
    struct observation second;
    enum admission_result result = ADMIT_FATAL;
    const char *reason = "FATAL_PROCESS_SET_CHANGE";
    if (native && !process_set_settled(native->pid)) goto done;
    reason = "WAIT_NATIVE_PAUSED"; result = ADMIT_WAIT;
    if (native && !native_stopped(native)) goto done;
    result = observe_music(&candidate.identity, &candidate.volume_fd, &candidate.block_fd, &reason, candidate.media_index, candidate.scope);
    if (result != ADMIT_READY) goto done;
    result = observe_music(&second, NULL, NULL, &reason, candidate.media_index, candidate.scope);
    if (result != ADMIT_READY) goto done;
    reason = "RACE_MUSIC_CAPTURE"; result = ADMIT_RACE;
    if (memcmp(&candidate.identity, &second, sizeof(second))) goto done;
    reason = "FATAL_PROCESS_SET_CHANGE"; result = ADMIT_FATAL;
    if (native && !process_set_settled(native->pid)) goto done;
    reason = "WAIT_NATIVE_PAUSED"; result = ADMIT_WAIT;
    if (native && !native_stopped(native)) goto done;
    candidate.state = BINDING_ACTIVE;
    if (!binding_check(&candidate)) { reason = "RACE_MUSIC_CAPTURE"; result = ADMIT_RACE; goto done; }
    candidate.reason = "MUSIC_READY";
    *binding = candidate;
    return ADMIT_READY;
done:
    binding_close(&candidate);
    binding->reason = reason;
    return result;
}

static int mapped_library(pid_t pid, const char *path, const char *digest)
{
    struct stat identity;
    if (!ram_path(path) || !hash_file(path, digest, 1, &identity)) return 0;
    char filename[80], line[1024];
    snprintf(filename, sizeof(filename), "/proc/%d/maps", pid);
    FILE *file = fopen(filename, "r");
    if (!file) return 0;
    int executable = 0, ok = 1;
    while (fgets(line, sizeof(line), file)) {
        unsigned long long inode;
        unsigned devmajor, devminor;
        char permissions[5], mapped[512];
        if (sscanf(line, "%*s %4s %*s %x:%x %llu %511[^\n]", permissions,
                   &devmajor, &devminor, &inode, mapped) != 5) continue;
        if (strcmp(mapped, path)) continue;
        if (inode != (unsigned long long)identity.st_ino || devmajor != major(identity.st_dev) ||
            devminor != minor(identity.st_dev)) ok = 0;
        if (strchr(permissions, 'x')) executable = 1;
    }
    fclose(file);
    return ok && executable;
}

static int qualify_native(struct native *native, pid_t pid)
{
    char path[80], environment[32768];
    native->pid = pid;
    native->memory = -1;
    native->engine = native->begin = native->count = 0;
    native->start = start_time(pid);
    if (!native->start || !process_set_settled(pid)) return 0;
    snprintf(path, sizeof(path), "/proc/%d/exe", pid);
    if (!hash_file(path, RBP_SHA, 0, NULL)) return 0;
    snprintf(path, sizeof(path), "/proc/%d/environ", pid);
    int n = text_file(path, environment, sizeof(environment));
    if (n <= 0) return 0;
    int readonly = 0;
    char *preload = NULL;
    for (int i = 0; i < n; i += (int)strlen(environment + i) + 1) {
        if (!strcmp(environment + i, "XZ_MODS_SETTINGS_READONLY=1")) readonly = 1;
        if (!strncmp(environment + i, "LD_PRELOAD=", 11)) preload = environment + i + 11;
    }
    if (!readonly || !preload) return 0;
    char *separator = strchr(preload, ':');
    if (!separator || strchr(separator + 1, ':')) return 0;
    *separator = 0;
    if (!mapped_library(pid, preload, RECEIVER_SHA) || !mapped_library(pid, separator + 1, RUNTIME_SHA)) return 0;
    snprintf(path, sizeof(path), "/proc/%d/mem", pid);
    native->memory = open(path, O_RDONLY | O_CLOEXEC);
    const unsigned char signature[8] = {0x0c,0x30,0x90,0xe5,0x10,0x20,0x90,0xe5};
    unsigned char actual[8];
    uint32_t field;
    if (native->memory < 0 || !read_at(native->memory, 0x494ec, actual, 8) || memcmp(actual, signature, 8) ||
        !read_at(native->memory, 0x49508, &field, 4) || field != 0x15d00e77) return 0;
    return native_alive(native);
}

static int qualify_kernel(void)
{
    struct utsname name;
    if (uname(&name) || strcmp(name.release, KERNEL_RELEASE)) return 0;
    FILE *file = fopen("/proc/kallsyms", "r");
    int memory = open("/dev/kmem", O_RDONLY | O_CLOEXEC);
    if (!file || memory < 0) { if (file) fclose(file); if (memory >= 0) close(memory); return 0; }
    unsigned seen[COUNT(kernel_crcs)] = {0};
    char line[512], symbol[256], kind;
    unsigned long long address;
    int ok = 1;
    while (fgets(line, sizeof(line), file)) {
        if (sscanf(line, "%llx %c %255s", &address, &kind, symbol) != 3) continue;
        for (unsigned i = 0; i < COUNT(kernel_crcs); i++) if (!strcmp(symbol, kernel_crcs[i].name)) {
            uint32_t value;
            if (++seen[i] != 1 || !read_at(memory, address, &value, 4) || value != kernel_crcs[i].value) ok = 0;
        }
    }
    for (unsigned i = 0; i < COUNT(kernel_crcs); i++) if (seen[i] != 1) ok = 0;
    const unsigned char expected[8] = {0x2b,0x32,0xd5,0xe5,0x02,0x00,0x53,0xe3};
    unsigned char actual[8];
    ok = ok && read_at(memory, 0x805ffa58, actual, 8) && !memcmp(expected, actual, 8);
    fclose(file);
    close(memory);
    return ok;
}

/* Route selection. 1 or 2: the loopback cable is directly in that top port and the other one takes music.
 * SHARED_HUB: no cable is directly in a top port, but a USB hub is. The kernel hides everything behind a hub it has
 * not bound, so the hub is bound first and the cable is then looked for behind it (or directly in the port without
 * a hub). Music may be in either port. */
#define SHARED_HUB 8u
static int route_port_valid(unsigned port) { return port == SHARED_HUB || xz_quad_port(port); }
static unsigned route_music_port(unsigned port) { return port == SHARED_HUB ? 0 : 3 - port; } /* 0: either */

struct device {
    char hub[16];
    unsigned long hub_number, number;
    ino_t inode, hub_inode;
    int bound;
};

static int loopback_id(const char *device)
{
    return attribute(device, "idVendor", "2b73") && attribute(device, "idProduct", "002e");
}

static int loopback_present(void)
{
    return loopback_id("2-1.1") || loopback_id("2-1.2");
}

/* Next loopback hub one level behind a hub in a top port; *index starts at 0. */
static int loopback_behind_hub(unsigned *index, char name[16])
{
    while (*index < 62) {
        unsigned i = (*index)++;
        snprintf(name, 16, "2-1.%u.%u", i / 31 + 1, i % 31 + 1);
        if (loopback_id(name)) return 1;
    }
    return 0;
}

static int scan_loopback_hub(struct device *device, const char *hub)
{
    char path[256];
    if (*device->hub || !attribute(hub, "bDeviceClass", "09") || !attribute(hub, "speed", "480")) return -1;
    strcpy(device->hub, hub);
    snprintf(path, sizeof(path), USB "%s", hub);
    struct stat hub_identity;
    if (stat(path, &hub_identity)) return -1;
    device->hub_inode = hub_identity.st_ino;
    snprintf(path, sizeof(path), USB "%s/devnum", hub);
    if (!number_file(path, &device->hub_number)) return -1;
    snprintf(path, sizeof(path), USB "%s/%s:1.0/driver", hub, hub);
    char driver[PATH_MAX];
    if (realpath(path, driver)) {
        if (strcmp(driver, "/sys/bus/usb/drivers/hub")) return -1;
        device->bound = 1;
    }
    for (unsigned child = 1; child <= 9; child++) {
        char name[32];
        snprintf(name, sizeof(name), "%s.%u", hub, child);
        if (!attribute(name, "idVendor", "2b73") || !attribute(name, "idProduct", "002d")) continue;
        if (device->number || !attribute(name, "busnum", "2") || !attribute(name, "speed", "480")) return -1;
        snprintf(path, sizeof(path), USB "%s/devnum", name);
        if (!number_file(path, &device->number) || device->number < 1 || device->number > 127) return -1;
        snprintf(path, sizeof(path), USB "%s", name);
        struct stat identity;
        if (stat(path, &identity)) return -1;
        device->inode = identity.st_ino;
    }
    return 0;
}

static int scan_device(struct device *device, unsigned loopback_port)
{
    memset(device, 0, sizeof(*device));
    if (!route_port_valid(loopback_port)) return -1;
    if (!attribute("2-1", "idVendor", "0451") || !attribute("2-1", "idProduct", "8027")) return -1;
    for (unsigned port = 1; port <= 2; port++) {
        char hub[16];
        snprintf(hub, sizeof(hub), "2-1.%u", port);
        if (!loopback_id(hub)) continue;
        if (loopback_port != SHARED_HUB && strcmp(hub, xz_quad_port(loopback_port)->usb)) return -1;
        if (scan_loopback_hub(device, hub)) return -1;
    }
    if (loopback_port == SHARED_HUB) {
        char hub[16];
        for (unsigned index = 0; loopback_behind_hub(&index, hub);)
            if (scan_loopback_hub(device, hub)) return -1;
    }
    return 0;
}

static int admission_loopback_safe(unsigned loopback_port)
{
    if (!route_port_valid(loopback_port)) return 0;
    if (!loopback_present()) return 1;
    struct device device;
    if (scan_device(&device, loopback_port) || device.bound || device.number) return 0;
    char path[256];
    struct stat driver;
    snprintf(path, sizeof(path), USB "%s/%s:1.0/driver", device.hub, device.hub);
    if (lstat(path, &driver) == 0 || errno != ENOENT) return 0;
    DIR *dir = opendir(USB);
    if (!dir) return 0;
    struct dirent *entry;
    int safe = 1;
    errno = 0;
    while ((entry = readdir(dir))) {
        size_t length = strlen(device.hub);
        if (!strncmp(entry->d_name, device.hub, length) && entry->d_name[length] == '.') { safe = 0; break; }
    }
    if (errno) safe = 0;
    if (closedir(dir)) safe = 0;
    return safe;
}

/* The audio route belongs to this boot and top port, not to a removable track source. */
struct route_binding {
    enum binding_state state;
    struct observation unit;
    unsigned loopback_port;
    const char *reason;
};

/* What the partition itself is like, not where it is or that it is changing. */
static int partition_unsupported(const char *reason)
{
    return !strcmp(reason, "UNSUPPORTED_MUSIC_FILESYSTEM") || !strcmp(reason, "UNSUPPORTED_MUSIC_SERIAL_LENGTH");
}

/* Every mounted music partition sits in music_port, directly or behind one hub; 0 accepts either top port, and does not
 * let a guest's odd partition keep decks 3 and 4 from starting. */
static int music_inventory(unsigned music_port, const char **reason)
{
    enum music_scope scope = music_port ? MUSIC_ALL : MUSIC_ALL_GUESTS;
    struct observation probe, again;
    memset(&probe, 0, sizeof(probe)); memset(&again, 0, sizeof(again));
    unsigned major_number, minor_number;
    enum admission_result result = music_mount(&probe, &major_number, &minor_number, reason, 0, scope);
    if (result == ADMIT_WAIT && !probe.mount_count && !strcmp(*reason, "WAIT_MUSIC_MOUNT")) {
        result = music_mount(&again, &major_number, &minor_number, reason, 0, scope);
        if (result == ADMIT_WAIT && !again.mount_count && !strcmp(*reason, "WAIT_MUSIC_MOUNT")) return 1;
        *reason = "RACE_MUSIC_INVENTORY"; return 0;
    }
    if (result != ADMIT_READY) return 0;
    struct binding media[MUSIC_PARTITIONS];
    memset(media, 0, sizeof(media));
    for (unsigned i = 0; i < COUNT(media); i++) media[i].volume_fd = media[i].block_fd = -1;
    int ok = 1;
    for (unsigned i = 0; i < probe.mount_count; i++) {
        media[i].media_index = i; media[i].scope = scope;
        if (binding_admit(media + i, NULL) != ADMIT_READY) {
            struct observation guest;
            memset(&guest, 0, sizeof(guest));
            const char *mounted;
            if (!strcmp(media[i].reason, "UNSUPPORTED_MUSIC_TOPOLOGY") &&
                (music_mount(&guest, &major_number, &minor_number, &mounted, i, scope) != ADMIT_READY ||
                 guest.mount_count != probe.mount_count)) {
                *reason = "RACE_MUSIC_INVENTORY"; ok = 0; break;
            }
            if (scope == MUSIC_ALL_GUESTS && partition_unsupported(media[i].reason) &&
                music_mount(&guest, &major_number, &minor_number, &mounted, i, scope) == ADMIT_READY &&
                guest.mount_count == probe.mount_count && guest_partition(guest.source, xz_quad_port(guest.music_port))) {
                guest_skipped(guest.source, media[i].reason);
                continue;
            }
            *reason = media[i].reason; ok = 0; break;
        }
        if (media[i].identity.mount_count != probe.mount_count) {
            *reason = "RACE_MUSIC_INVENTORY"; ok = 0; break;
        }
        if (music_port && media[i].identity.music_port != music_port) {
            *reason = "UNSUPPORTED_MUSIC_PORT"; ok = 0; break;
        }
        for (unsigned j = 0; j < i; j++)
            if (!strcmp(media[j].identity.mount, media[i].identity.mount) ||
                !strcmp(media[j].identity.source, media[i].identity.source)) {
                *reason = "UNSUPPORTED_MUSIC_INVENTORY"; ok = 0; break;
            }
        if (!ok) break;
    }
    for (unsigned i = 0; ok && i < probe.mount_count; i++)
        if (media[i].state == BINDING_ACTIVE && !binding_check(media + i)) { *reason = "RACE_MUSIC_INVENTORY"; ok = 0; }
    for (unsigned i = 0; i < COUNT(media); i++) binding_close(media + i);
    return ok;
}

struct music_hub {
    char name[16];
    unsigned long number;
    ino_t inode;
    int bound;
};

static int scan_music_hub(struct music_hub *hub, unsigned top)
{
    memset(hub, 0, sizeof(*hub));
    const struct xz_quad_port *port = xz_quad_port(top);
    if (!port || !attribute("2-1", "idVendor", "0451") || !attribute("2-1", "idProduct", "8027")) return 0;
    if (!attribute(port->usb, "bDeviceClass", "09")) return 1;
    char path[256], text[16];
    struct stat identity;
    if (!attribute(port->usb, "speed", "480") || !attribute(port->usb, "busnum", "2") ||
        !attribute(port->usb, "devpath", port->devpath) ||
        !attribute(port->usb, "bNumConfigurations", "1") ||
        (!attribute(port->usb, "bNumInterfaces", " 1") && !attribute(port->usb, "bNumInterfaces", "1"))) return 0;
    for (unsigned i = 0; i < 2; i++) {
        snprintf(path, sizeof(path), USB "%s/%s", port->usb, i ? "idProduct" : "idVendor");
        if (text_file(path, text, sizeof(text)) != 4 || !hex_text(text, 4) || !strcmp(text, "0000")) return 0;
    }
    if (attribute(port->usb, "idVendor", "2b73") && attribute(port->usb, "idProduct", "002e")) return 0;
    snprintf(path, sizeof(path), USB "%s", port->usb);
    if (stat(path, &identity) || !S_ISDIR(identity.st_mode)) return 0;
    hub->inode = identity.st_ino;
    snprintf(path, sizeof(path), USB "%s/devnum", port->usb);
    if (!number_file(path, &hub->number) || hub->number < 1 || hub->number > 127) return 0;
    snprintf(path, sizeof(path), USB "%s/%s:1.0/driver", port->usb, port->usb);
    char driver[PATH_MAX];
    errno = 0;
    if (realpath(path, driver)) {
        if (strcmp(driver, "/sys/bus/usb/drivers/hub")) return 0;
        hub->bound = 1;
    } else if (errno != ENOENT) return 0;
    if (!hub->bound) {
        DIR *dir = opendir(USB);
        if (!dir) return 0;
        struct dirent *entry;
        int children = 0;
        errno = 0;
        while ((entry = readdir(dir))) {
            size_t length = strlen(port->usb);
            if (!strncmp(entry->d_name, port->usb, length) && entry->d_name[length] == '.') children = 1;
        }
        int error = errno;
        if (closedir(dir) || error || children) return 0;
    }
    strcpy(hub->name, port->usb);
    return 1;
}

/* A hub that is not the cable's own, not bound yet, in either top port, with no cable directly in the other one. */
static int shared_hub_waiting(void)
{
    if (loopback_present()) return 0;
    for (unsigned top = 1; top <= 2; top++) {
        struct music_hub hub;
        if (scan_music_hub(&hub, top) && *hub.name && !hub.bound) return 1;
    }
    return 0;
}

/* KOBJ_ADD for an external high-speed hub can precede its configuration sysfs attributes during boot. */
static int shared_hub_settling(void)
{
    if (loopback_present() || !attribute("2-1", "idVendor", "0451") || !attribute("2-1", "idProduct", "8027"))
        return 0;
    for (unsigned top = 1; top <= 2; top++) {
        const struct xz_quad_port *port = xz_quad_port(top);
        if (!port || !attribute(port->usb, "bDeviceClass", "09")) continue;
        if (attribute(port->usb, "idVendor", "2b73") && attribute(port->usb, "idProduct", "002e")) continue;
        char path[256], text[16];
        snprintf(path, sizeof(path), USB "%s/speed", port->usb);
        int n = text_file(path, text, sizeof(text));
        if (n > 0 && strcmp(text, "480")) continue;
        struct stat driver;
        snprintf(path, sizeof(path), USB "%s/%s:1.0/driver", port->usb, port->usb);
        if (lstat(path, &driver) == 0 || errno != ENOENT) continue;
        DIR *dir = opendir(USB);
        if (!dir) continue;
        struct dirent *entry;
        int children = 0;
        errno = 0;
        while ((entry = readdir(dir))) {
            size_t length = strlen(port->usb);
            if (!strncmp(entry->d_name, port->usb, length) && entry->d_name[length] == '.') children = 1;
        }
        int error = errno;
        if (closedir(dir) || error || children) continue;
        return 1;
    }
    return 0;
}

static int route_binding_check(struct route_binding *binding)
{
    struct observation unit;
    struct device device;
    memset(&unit, 0, sizeof(unit));
    if (binding->state == BINDING_ACTIVE && unit_identity(&unit) &&
        !memcmp(&unit, &binding->unit, sizeof(unit)) &&
        (binding->loopback_port != SHARED_HUB || shared_hub_waiting()) &&
        !scan_device(&device, binding->loopback_port)) return 1;
    binding->state = BINDING_RETIRED;
    return 0;
}

/* The unit (boot and network identity) is fixed for the helper's lifetime; the cable's port is not. Once the route
 * is applied, a replug, a slow enumeration or a move to the other top port is handled by the active loop. */
static int same_unit(const struct route_binding *binding)
{
    struct observation unit;
    memset(&unit, 0, sizeof(unit));
    return unit_identity(&unit) && !memcmp(&unit, &binding->unit, sizeof(unit));
}

static int route_unit_check(struct route_binding *binding)
{
    if (binding->state == BINDING_ACTIVE && SETTLED(same_unit(binding))) return 1;
    binding->state = BINDING_RETIRED;
    return 0;
}

/* The loopback hub left the selected top port and sits alone in the other one. */
static int loopback_moved(unsigned loopback_port)
{
    const struct xz_quad_port *selected = xz_quad_port(loopback_port), *other = xz_quad_port(3 - loopback_port);
    return selected && other &&
        !(attribute(selected->usb, "idVendor", "2b73") && attribute(selected->usb, "idProduct", "002e")) &&
        attribute(other->usb, "idVendor", "2b73") && attribute(other->usb, "idProduct", "002e");
}

/* RETRY on the player writes this marker; the helper answers it on its next pass. */
static int retry_requested(void)
{
    return unlink(RUN "/retry") == 0;
}

static enum admission_result route_binding_admit(struct route_binding *binding, struct native *native)
{
    if (binding->state != BINDING_NEW) { binding->reason = "FATAL_BINDING_NOT_NEW"; return ADMIT_FATAL; }
    binding->reason = "WAIT_SINGLE_PLAYER";
    if (!process_set_settled(native->pid)) return ADMIT_WAIT;
    binding->reason = "WAIT_NATIVE_PAUSED";
    if (!native_stopped(native)) return ADMIT_WAIT;
    struct route_binding candidate = {0};
    candidate.reason = "WAIT_LOOPBACK";
    for (unsigned top = 1; top <= 2; top++) {
        const struct xz_quad_port *port = xz_quad_port(top);
        if (!attribute(port->usb, "idVendor", "2b73") || !attribute(port->usb, "idProduct", "002e")) continue;
        struct device device;
        if (candidate.loopback_port || scan_device(&device, top)) {
            binding->reason = "WAIT_SAFE_LOOPBACK_DISCONNECT"; return ADMIT_UNSUPPORTED;
        }
        candidate.loopback_port = top;
    }
    if (!candidate.loopback_port && shared_hub_waiting()) candidate.loopback_port = SHARED_HUB;
    if (!candidate.loopback_port) {
        if (shared_hub_settling()) candidate.reason = "WAIT_MUSIC_HUB";
        binding->reason = candidate.reason;
        return ADMIT_WAIT;
    }
    candidate.reason = "UNSUPPORTED_UNIT_OR_USB2_TOPOLOGY";
    if (!unit_identity(&candidate.unit)) { binding->reason = candidate.reason; return ADMIT_UNSUPPORTED; }
    if (!music_inventory(route_music_port(candidate.loopback_port), &candidate.reason)) {
        binding->reason = candidate.reason; return ADMIT_UNSUPPORTED;
    }
    binding->reason = "WAIT_SINGLE_PLAYER";
    if (!process_set_settled(native->pid)) return ADMIT_WAIT;
    binding->reason = "WAIT_NATIVE_PAUSED";
    if (!native_stopped(native)) return ADMIT_WAIT;
    candidate.state = BINDING_ACTIVE;
    if (!route_binding_check(&candidate)) {
        binding->reason = "RACE_MUSIC_INVENTORY"; return ADMIT_RACE;
    }
    candidate.reason = "WAIT_LOOPBACK";
    *binding = candidate;
    return ADMIT_READY;
}

static int module_configuration(unsigned loopback_port)
{
    unsigned long selected;
    int shared = loopback_port == SHARED_HUB;
    return equals(MODULE "parameters/apply", "Y") && equals(MODULE "parameters/music_hubs", "Y") &&
        equals(MODULE "parameters/shared_hub", shared ? "Y" : "N") &&
        number_file(MODULE "parameters/loopback_port", &selected) && selected == (shared ? 0 : loopback_port);
}

static int module_owns_hub(const char *parameter, unsigned long number, unsigned loopback_port)
{
    unsigned long selected, references, loopback, music, shared;
    return module_configuration(loopback_port) &&
        number_file(MODULE "parameters/loopback_hub_devnum", &loopback) &&
        number_file(MODULE "parameters/music_hub_devnum", &music) &&
        number_file(MODULE "parameters/shared_hub_devnum", &shared) &&
        number_file(MODULE "refcnt", &references) && references >= 1 &&
        loopback <= 127 && music <= 127 && shared <= 127 &&
        references == (unsigned long)(!!loopback + !!music + !!shared) &&
        number_file(parameter, &selected) && selected == number && number != 0;
}

static unsigned adopted_module_port(void)
{
    unsigned long selected, references, loopback, music, shared;
    if (!equals(MODULE "parameters/apply", "Y") || !equals(MODULE "parameters/music_hubs", "Y") ||
        !number_file(MODULE "parameters/loopback_port", &selected) ||
        !number_file(MODULE "parameters/loopback_hub_devnum", &loopback) ||
        !number_file(MODULE "parameters/music_hub_devnum", &music) ||
        !number_file(MODULE "parameters/shared_hub_devnum", &shared) ||
        !number_file(MODULE "refcnt", &references) || references < 1 ||
        loopback > 127 || music > 127 || shared > 127 ||
        references != (unsigned long)(!!loopback + !!music + !!shared)) return 0;
    if (equals(MODULE "parameters/shared_hub", "Y")) return selected == 0 ? SHARED_HUB : 0;
    if (equals(MODULE "parameters/shared_hub", "N")) return xz_quad_port((unsigned)selected) ? (unsigned)selected : 0;
    return 0;
}

static int module_idle(void)
{
    unsigned long references;
    return number_file(MODULE "refcnt", &references) && !references;
}

static int write_text(const char *path, const char *text, int flags)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC | O_NOFOLLOW | flags, 0600);
    if (fd < 0) return 0;
    size_t n = strlen(text);
    int ok = write(fd, text, n) == (ssize_t)n;
    close(fd);
    return ok;
}

/* Bind the hub in one top port once the module holds it. attempt remembers one hub per port. */
static int service_port_hub(struct native *native, struct route_binding *binding, unsigned top,
    struct music_hub *attempt, const char **reason)
{
    *reason = NULL;
    unsigned loopback_port = binding->loopback_port, music_port = route_music_port(loopback_port);
    const char *owned = loopback_port == SHARED_HUB && top == 1 ?
        MODULE "parameters/shared_hub_devnum" : MODULE "parameters/music_hub_devnum";
    struct music_hub music, fresh;
    if (!scan_music_hub(&music, top)) {
        /* Optional storage can be between add, configuration and mount events.
         * Refuse new binding until it settles; keep the existing audio route. */
        *reason = "WAIT_MUSIC_HUB"; return 1;
    }
    if (!*music.name) { memset(attempt, 0, sizeof(*attempt)); return 1; }
    if (music.bound || !memcmp(&music, attempt, sizeof(music))) return 1;
    if (!music_inventory(music_port, reason)) return 1;
    if (!native_stopped(native)) { *reason = "WAIT_MUSIC_HUB_PAUSED"; return 1; }
    if (!module_owns_hub(owned, music.number, loopback_port)) {
        *reason = "WAIT_MUSIC_HUB"; return 1;
    }
    if (!scan_music_hub(&fresh, top) || memcmp(&music, &fresh, sizeof(music))) {
        *reason = "WAIT_MUSIC_HUB"; return 1;
    }
    if (!native_alive(native) || !route_unit_check(binding)) { *reason = "TERMINATED_ROUTE_IDENTITY"; return 0; }
    if (!process_set_settled(native->pid)) { *reason = "WAIT_SINGLE_PLAYER"; return 1; }
    struct device loopback;
    if (scan_device(&loopback, loopback_port)) { *reason = "WAIT_MUSIC_HUB"; return 1; }
    if (!native_stopped(native)) { *reason = "WAIT_MUSIC_HUB_PAUSED"; return 1; }
    if (!music_inventory(music_port, reason)) return 1;
    if (!module_owns_hub(owned, fresh.number, loopback_port)) {
        *reason = "WAIT_MUSIC_HUB"; return 1;
    }
    char interface[32];
    snprintf(interface, sizeof(interface), "%s:1.0", fresh.name);
    if (!write_text("/sys/bus/usb/drivers/hub/bind", interface, 0)) *reason = "MUSIC_HUB_BIND_FAILED";
    else { *attempt = fresh; *reason = NULL; } /* Failed writes remain retryable after all guards pass again. */
    return 1;
}

static int service_music_hub(struct native *native, struct route_binding *binding,
    struct music_hub attempt[2], const char **reason)
{
    if (binding->loopback_port != SHARED_HUB)
        return service_port_hub(native, binding, 3 - binding->loopback_port, attempt, reason);
    const char *first = NULL;
    for (unsigned top = 1; top <= 2; top++) {
        if (loopback_id(xz_quad_port(top)->usb)) continue; /* the cable itself, bound by the route */
        if (!service_port_hub(native, binding, top, attempt + top - 1, reason)) return 0;
        if (!first) first = *reason;
    }
    *reason = first;
    return 1;
}

/* The module was loaded for a cable directly in a top port, but the cable now has to be reached through a hub: a hub
 * took its port, or it shows up behind the music hub. */
static int cable_needs_hub(unsigned loopback_port)
{
    if (loopback_port == SHARED_HUB || loopback_present()) return 0;
    struct music_hub hub;
    char name[16];
    unsigned index = 0;
    return (scan_music_hub(&hub, loopback_port) && *hub.name) || loopback_behind_hub(&index, name);
}

static int command(const char *program, const char *arg, const char *option, const char *extra, const char *selection, const char *music)
{
    pid_t child = fork();
    if (child < 0) return 0;
    if (!child) {
        unsetenv("LD_PRELOAD");
        execl(program, program, arg, option, extra, selection, music, (char *)NULL);
        _exit(127);
    }
    int status;
    while (waitpid(child, &status, 0) < 0) if (errno != EINTR) return 0;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static int event_socket(void)
{
    int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
    struct sockaddr_nl addr;
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_pid = (unsigned)getpid();
    addr.nl_groups = 1;
    if (fd >= 0 && bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) return fd;
    if (fd >= 0) close(fd);
    return -1;
}

static int usb_event(const char *data, size_t size, unsigned sender)
{
    if (sender || !size || data[size - 1]) return 0;
    for (size_t i = 0; i < size;) {
        const char *end = memchr(data + i, 0, size - i);
        if (!end) return 0;
        if (!strcmp(data + i, "SUBSYSTEM=usb")) return 1;
        i = (size_t)(end - data) + 1;
    }
    return 0;
}

static void event_wait(int fd, int milliseconds)
{
    struct pollfd p = {.fd = fd, .events = POLLIN};
    if (poll(&p, 1, milliseconds) <= 0) return;
    for (unsigned i = 0; i < 64; i++) {
        char data[8192];
        struct sockaddr_nl sender;
        socklen_t length = sizeof(sender);
        ssize_t n = recvfrom(fd, data, sizeof(data), MSG_DONTWAIT, (struct sockaddr *)&sender, &length);
        if (n <= 0) break;
        if (length == sizeof(sender) && usb_event(data, (size_t)n, sender.nl_pid)) break;
    }
}

/* Use the existing Linux clock syscall to retain the firmware libc closure.
 * A debounce is a minimum monotonic delay, not a netlink event wait.
 * Polling no descriptors prevents queued USB traffic from shortening the delay.
 * Check cancellation every 50 ms, including a stop marker without a signal. */
static int debounce_wait(int milliseconds)
{
    struct timespec now;
    if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &now)) return 0;
    int64_t deadline = (int64_t)now.tv_sec * 1000000000 + now.tv_nsec + (int64_t)milliseconds * 1000000;
    for (;;) {
        if (stopping || access(RUN "/stop", F_OK) == 0 || access(RUN "/handoff", F_OK) == 0) return 0;
        if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &now)) return 0;
        int64_t remaining = deadline - ((int64_t)now.tv_sec * 1000000000 + now.tv_nsec);
        if (remaining <= 0) return 1;
        int slice = remaining > 50000000 ? 50 : (int)((remaining + 999999) / 1000000);
        if (poll(NULL, 0, slice) < 0 && errno != EINTR) return 0;
    }
}

enum action { WAIT, CLEAR, BIND, PUBLISH };
struct route {
    struct device bound, published;
    int bind_attempted;
};

static int same_hub(const struct device *a, const struct device *b)
{
    return !strcmp(a->hub, b->hub) && a->hub_number == b->hub_number && a->hub_inode == b->hub_inode;
}

static enum action next_action(struct route *route, const struct device *device, int permitted)
{
    if (route->published.number && (!permitted || !same_hub(&route->published, device) ||
        !device->bound || device->number != route->published.number || device->inode != route->published.inode)) return CLEAR;
    if (!same_hub(&route->bound, device)) {
        memset(&route->bound, 0, sizeof(route->bound));
        route->bind_attempted = 0;
    }
    if (!permitted || !*device->hub) return WAIT;
    if (!device->bound && !route->bind_attempted) return BIND;
    if (device->bound && *route->bound.hub && same_hub(&route->bound, device) &&
        device->number && !route->published.number) return PUBLISH;
    return WAIT;
}

static int remove_node(struct route *route)
{
    struct stat node;
    if (lstat(NODE, &node) == 0) {
        if (!route->published.number || !S_ISCHR(node.st_mode) || major(node.st_rdev) != 189 ||
            minor(node.st_rdev) != 127 + route->published.number || unlink(NODE)) return 0;
    } else if (errno != ENOENT) return 0;
    memset(&route->published, 0, sizeof(route->published));
    return 1;
}

static unsigned status_attempt;
static int status_route_ready;
static char status_terminal[160];

static void status_json(const char *message)
{
    /* All strings are internal literals. Never serialize an observation or raw ID. */
    if (!strncmp(message, "TERMINATED_", 11) && !*status_terminal)
        snprintf(status_terminal, sizeof(status_terminal), "%s", message);
    const char *state = !strncmp(message, "STOPPED", 7) ? "stopped" :
        !strncmp(message, "TERMINATED_", 11) || !strncmp(message, "CLEANUP_", 8) ? "stopping" :
        !strncmp(message, "STOP_PENDING", 12) ? "stopping" :
        status_route_ready ? "ready" : "waiting";
    int retryable = !*status_terminal && !status_route_ready;
    char json[768];
    int n = snprintf(json, sizeof(json),
        "{\"schema\":\"xz-bridge-status/1\",\"state\":\"%s\",\"reason\":\"%s\","
        "\"terminal_reason\":%s%s%s,\"retryable\":%s,\"attempt\":%u,\"route_ready\":%s}\n",
        state, message, *status_terminal ? "\"" : "", *status_terminal ? status_terminal : "null",
        *status_terminal ? "\"" : "", retryable ? "true" : "false", status_attempt,
        status_route_ready ? "true" : "false");
    if (n < 1 || n >= (int)sizeof(json)) return;
    int fd = open(RUN "/status.json.tmp", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0 && errno == EEXIST) {
        if (unlink(RUN "/status.json.tmp")) return;
        fd = open(RUN "/status.json.tmp", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    }
    if (fd < 0) return;
    int ok = write(fd, json, (size_t)n) == n;
    close(fd);
    if (!ok || rename(RUN "/status.json.tmp", RUN "/status.json")) unlink(RUN "/status.json.tmp");
}

static void log_line(const char *message)
{
    int fd = open(RUN "/bridge.log", O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return;
    struct stat info;
    if (fstat(fd, &info) == 0 && info.st_size > 65536) { if (ftruncate(fd, 0)) { close(fd); return; } }
    char line[256];
    int n = snprintf(line, sizeof(line), "%ld %s\n", (long)time(NULL), message);
    if (n > 0 && n < (int)sizeof(line)) { ssize_t ignored = write(fd, line, (size_t)n); (void)ignored; }
    close(fd);
}

static void state_log(const char *message)
{
    status_json(message);
    static char previous[160];
    if (!strcmp(previous, message)) return;
    snprintf(previous, sizeof(previous), "%s", message);
    log_line(message);
    write_text(RUN "/status", message, O_CREAT | O_TRUNC);
}

/* Ends that came from a check of this unit or a step of the start, not from the player, the user or a foreign module. */
static int worth_another_start(const char *reason)
{
    return !strcmp(reason, "TERMINATED_ROUTE_IDENTITY") || !strcmp(reason, "TERMINATED_MODULE_ADMISSION_FAILURE") ||
        !strcmp(reason, "TERMINATED_NODE_WRITE_FAILURE") || !strcmp(reason, "TERMINATED_BIND_DEBOUNCE_FAILURE");
}

static int run_bridge(struct native *native, const char *module, struct route_binding *binding)
{
    if (mkdir(RUN, 0700) && errno != EEXIST) return 1;
    if (!ram_path(RUN)) return 1;
    struct stat directory;
    if (lstat(RUN, &directory) || !S_ISDIR(directory.st_mode) || directory.st_uid || (directory.st_mode & 077)) return 1;
    int lock = open(RUN "/owner.lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock < 0) return 1;
    if (flock(lock, LOCK_EX | LOCK_NB)) { puts("ALREADY_OWNED; no changes"); close(lock); return 2; }
    stopping = 0;
    status_attempt = 0; status_route_ready = 0; status_terminal[0] = 0;
    int handoff_requested = access(RUN "/handoff", F_OK) == 0;
    unsigned retained_port = handoff_requested && access(MODULE, F_OK) == 0 ? adopted_module_port() : 0;
    const char *refusal = access(MODULE, F_OK) == 0 && !retained_port ? "TERMINATED_FOREIGN_MODULE" :
        access(NODE, F_OK) == 0 ? "TERMINATED_FOREIGN_NODE" :
        access(RUN "/stop", F_OK) == 0 ? "TERMINATED_STOP_MARKER" :
        !process_set_settled(native->pid) ? "TERMINATED_PROCESS_SET_CHANGE" : NULL;
    if (refusal) {
        if (handoff_requested && !strcmp(refusal, "TERMINATED_FOREIGN_MODULE")) (void)unlink(RUN "/handoff");
        state_log(refusal);
        state_log("STOPPED_WITH_ERROR");
        close(lock);
        return 1;
    }
    if (handoff_requested) (void)unlink(RUN "/handoff");
    int events = event_socket();
    if (events < 0) {
        state_log("TERMINATED_EVENT_SOCKET_FAILURE");
        state_log("STOPPED_WITH_ERROR");
        close(lock);
        return 1;
    }
    signal(SIGTERM, stop_signal);
    signal(SIGINT, stop_signal);
    signal(SIGHUP, stop_signal);
    char pid[64];
    snprintf(pid, sizeof(pid), "%d\n", getpid());
    if (!write_text(RUN "/bridge.pid", pid, O_CREAT | O_TRUNC)) {
        state_log("TERMINATED_PID_WRITE_FAILURE");
        state_log("STOPPED_WITH_ERROR");
        close(events); close(lock); return 1;
    }
    int loaded = 0, failed = 0;
    unsigned loopback_port = 0;
    char port_option[32];
    const char *reason = NULL;
    struct route route = {0};
    struct music_hub music_attempt[2];
    struct { int64_t bound_ms; unsigned polls; } hub_settle[2];
    memset(music_attempt, 0, sizeof(music_attempt));
    memset(hub_settle, 0, sizeof(hub_settle));
    int rearm = 0, second_player = 0;
retained:
    if (retained_port) {
        loaded = 1;
        loopback_port = retained_port;
        for (;;) {
            if (stopping) { reason = "TERMINATED_SIGNAL"; goto done; }
            if (access(RUN "/stop", F_OK) == 0) { reason = "TERMINATED_STOP_MARKER"; goto done; }
            if (access(RUN "/handoff", F_OK) == 0 || !SETTLED(native_alive(native))) {
                reason = "TERMINATED_NATIVE_END_OR_IDENTITY_CHANGE"; goto done;
            }
            if (!process_set_settled(native->pid)) { state_log("WAIT_SINGLE_PLAYER"); event_wait(events, 300); continue; }
            (void)retry_requested();
            if (module_idle()) {
                if (!command("/sbin/rmmod", "xz_hub_depth", NULL, NULL, NULL, NULL)) {
                    unsigned long references;
                    if (number_file(MODULE "refcnt", &references) && references) { event_wait(events, 300); continue; }
                    reason = "TERMINATED_REARM_UNLOAD_FAILURE"; failed = 1; goto done;
                }
                loaded = 0; retained_port = 0;
                memset(binding, 0, sizeof(*binding));
                goto admission;
            }
            if (adopted_module_port() != retained_port || access(NODE, F_OK) == 0) {
                loaded = 0;
                reason = access(NODE, F_OK) == 0 ? "TERMINATED_FOREIGN_NODE" : "TERMINATED_FOREIGN_MODULE";
                failed = 1; goto done;
            }
            if (!native_decks_ready(native)) { state_log("WAIT_NATIVE_DECKS"); event_wait(events, 500); continue; }
            if (!native_stopped(native)) { state_log("WAIT_NATIVE_PAUSED"); event_wait(events, 1000); continue; }
            if (status_attempt < UINT_MAX) status_attempt++;
            struct route_binding candidate = {0};
            if (!unit_identity(&candidate.unit)) {
                state_log("UNSUPPORTED_UNIT_OR_USB2_TOPOLOGY"); event_wait(events, 1000); continue;
            }
            if (!music_inventory(route_music_port(retained_port), &candidate.reason)) {
                state_log(candidate.reason); event_wait(events, 1000); continue;
            }
            candidate.loopback_port = retained_port;
            candidate.state = BINDING_ACTIVE;
            if (!route_unit_check(&candidate)) {
                state_log("RACE_MUSIC_INVENTORY"); event_wait(events, 300); continue;
            }
            for (unsigned top = 1; top <= 2; top++) {
                if (retained_port != SHARED_HUB && top == retained_port) continue;
                if (loopback_id(xz_quad_port(top)->usb)) continue;
                struct music_hub hub;
                const char *owned = retained_port == SHARED_HUB && top == 1 ?
                    MODULE "parameters/shared_hub_devnum" : MODULE "parameters/music_hub_devnum";
                if (scan_music_hub(&hub, top) && *hub.name && hub.bound &&
                    !module_owns_hub(owned, hub.number, retained_port)) {
                    loaded = 0;
                    reason = "TERMINATED_FOREIGN_MODULE"; failed = 1; goto done;
                }
            }
            struct device device;
            if (scan_device(&device, retained_port) == 0 && *device.hub && device.bound) {
                if (!module_owns_hub(MODULE "parameters/loopback_hub_devnum", device.hub_number, retained_port)) {
                    loaded = 0;
                    reason = "TERMINATED_FOREIGN_MODULE"; failed = 1; goto done;
                }
                route.bound = device;
                route.bind_attempted = 1;
            }
            *binding = candidate;
            retained_port = 0;
            goto active;
        }
    }
admission:
    for (;;) {
        if (stopping) { reason = "TERMINATED_SIGNAL"; goto done; }
        if (access(RUN "/stop", F_OK) == 0) { reason = "TERMINATED_STOP_MARKER"; goto done; }
        if (access(RUN "/handoff", F_OK) == 0 || !SETTLED(native_alive(native))) {
            reason = "TERMINATED_NATIVE_END_OR_IDENTITY_CHANGE"; goto done;
        }
        if (!process_set_settled(native->pid)) { state_log("WAIT_SINGLE_PLAYER"); event_wait(events, 300); continue; }
        (void)retry_requested(); /* every pass of this loop is already a fresh check */
        if (!native_decks_ready(native)) { state_log("WAIT_NATIVE_DECKS"); event_wait(events, 500); continue; }
        if (binding->state == BINDING_NEW) {
            if (!native_stopped(native)) { state_log("WAIT_NATIVE_PAUSED"); event_wait(events, 1000); continue; }
            if (status_attempt < UINT_MAX) status_attempt++;
            enum admission_result admission = route_binding_admit(binding, native);
            if (admission != ADMIT_READY) {
                if (admission == ADMIT_FATAL) { reason = "TERMINATED_STOPPED_MEDIA_ADMISSION"; failed = 1; goto done; }
                state_log(binding->reason);
                event_wait(events, !strcmp(binding->reason, "WAIT_MUSIC_HUB") ? 300 : 1000);
                continue;
            }
        }
        if (!route_binding_check(binding)) {
            /* The cable moved or is still settling before the route was applied: admit it again from scratch. */
            memset(binding, 0, sizeof(*binding));
            state_log("WAIT_LOOPBACK"); event_wait(events, 300); continue;
        }
        loopback_port = binding->loopback_port;
        if (!music_inventory(route_music_port(loopback_port), &binding->reason)) {
            state_log(binding->reason); event_wait(events, 1000); continue;
        }
        if (access(MODULE, F_OK) == 0 || access(NODE, F_OK) == 0) {
            reason = "TERMINATED_FOREIGN_MODULE_OR_NODE"; failed = 1; goto done;
        }
        if (!native_stopped(native)) state_log("WAIT_NATIVE_PAUSED");
        else if (!admission_loopback_safe(loopback_port)) state_log("WAIT_SAFE_LOOPBACK_DISCONNECT");
        else break;
        event_wait(events, 1000);
    }
    if (loopback_port == SHARED_HUB) strcpy(port_option, "shared_hub=1");
    else snprintf(port_option, sizeof(port_option), "loopback_port=%u", loopback_port);
    if (!command("/sbin/insmod", module, "apply=0", port_option, "music_hubs=1", NULL)) { reason = "TERMINATED_PROBE_LOAD_FAILURE"; failed = 1; goto done; }
    loaded = 1;
    if (!command("/sbin/rmmod", "xz_hub_depth", NULL, NULL, NULL, NULL)) { reason = "TERMINATED_PROBE_UNLOAD_FAILURE"; failed = 1; goto done; }
    loaded = 0;
    if (!debounce_wait(300)) {
        reason = stopping ? "TERMINATED_SIGNAL" :
            access(RUN "/stop", F_OK) == 0 ? "TERMINATED_STOP_MARKER" :
            access(RUN "/handoff", F_OK) == 0 ? "TERMINATED_NATIVE_END_OR_IDENTITY_CHANGE" :
            "TERMINATED_ADMISSION_DEBOUNCE_FAILURE";
        goto done;
    }
    /* Repeat all admission guards before metadata-only existing-hub adoption. */
    if (stopping || access(RUN "/stop", F_OK) == 0 || access(RUN "/handoff", F_OK) == 0 || !native_alive(native) ||
        !native_stopped(native) || !admission_loopback_safe(loopback_port) || !process_set_settled(native->pid) ||
        !route_binding_check(binding) || !music_inventory(route_music_port(loopback_port), &binding->reason) ||
        access(MODULE, F_OK) == 0 || access(NODE, F_OK) == 0) goto admission;
    if (!command("/sbin/insmod", module, "apply=1", "adopt_existing=1", port_option, "music_hubs=1")) { reason = "TERMINATED_APPLY_LOAD_FAILURE"; failed = 1; goto done; }
    loaded = 1;
    state_log(loopback_port == SHARED_HUB ? "WAIT_MUSIC_HUB" : "WAIT_LOOPBACK");
active:
    while (!stopping && access(RUN "/stop", F_OK) != 0 && access(RUN "/handoff", F_OK) != 0 && SETTLED(native_alive(native))) {
        /* The player this route was made for still runs. Another one is no reason to silence decks 3 and 4 in the
         * middle of a mix; it only holds back a route that is not up yet. */
        if (!process_set_settled(native->pid)) {
            if (!route.published.number) { state_log("WAIT_SINGLE_PLAYER"); event_wait(events, 300); continue; }
            if (!second_player) log_line("SECOND_PLAYER_SEEN; route kept");
            second_player = 1;
        } else second_player = 0;
        if (!route_unit_check(binding)) { reason = "TERMINATED_ROUTE_IDENTITY"; failed = 1; break; }
        if (retry_requested()) {
            /* RETRY: try a failed bind again without a replug. Every bind guard below still runs. */
            route.bind_attempted = 0;
            memset(music_attempt, 0, sizeof(music_attempt));
            memset(hub_settle, 0, sizeof(hub_settle));
        }
        struct music_hub prev_attempt[2];
        memcpy(prev_attempt, music_attempt, sizeof(prev_attempt));
        const char *music_reason;
        if (!service_music_hub(native, binding, music_attempt, &music_reason)) {
            reason = music_reason; failed = 1; break;
        }
        for (unsigned t = 0; t < 2; t++) {
            if (!*music_attempt[t].name) memset(&hub_settle[t], 0, sizeof(hub_settle[t]));
            else if (memcmp(&prev_attempt[t], &music_attempt[t], sizeof(music_attempt[t]))) {
                hub_settle[t].bound_ms = monotonic_ms();
                hub_settle[t].polls = 0;
            }
        }
        if (music_reason && !status_route_ready) state_log(music_reason);
        /* Once seen, wait for the module to let go of its hubs even while everything is unplugged. */
        if (loopback_present()) rearm = 0;
        else if (cable_needs_hub(loopback_port)) rearm = 1;
        struct device device;
        if (route.published.number ? !SETTLED(!scan_device(&device, loopback_port)) : scan_device(&device, loopback_port)) {
            /* A replug still enumerating, or the cable moved to the other top port. Neither ends the helper. */
            if (route.published.number) {
                if (!remove_node(&route)) { reason = "TERMINATED_NODE_REMOVE_FAILURE"; failed = 1; break; }
                status_route_ready = 0;
                state_log("ROUTE_DISCONNECTED");
            }
            int moved = loopback_moved(loopback_port);
            if (moved && module_idle()) {
                state_log("LOOPBACK_MOVED");
                goto readmit;
            }
            state_log(moved ? "LOOPBACK_MOVED" : "WAIT_LOOPBACK_SETTLING");
            event_wait(events, 300);
            continue;
        }
        if (rearm && !route.published.number) {
            if (module_idle()) goto readmit;
            state_log("LOOPBACK_BEHIND_MUSIC_HUB");
            event_wait(events, 300);
            continue;
        }
        enum action action = next_action(&route, &device, 1);
        if (action == CLEAR) {
            if (!remove_node(&route)) { reason = "TERMINATED_NODE_REMOVE_FAILURE"; failed = 1; break; }
            status_route_ready = 0;
            state_log("ROUTE_DISCONNECTED");
            continue;
        }
        if (action == BIND) {
            if (!native_stopped(native)) { state_log("WAIT_NATIVE_PAUSED"); event_wait(events, 300); continue; }
            if (!debounce_wait(300)) {
                reason = stopping ? "TERMINATED_SIGNAL" :
                    access(RUN "/stop", F_OK) == 0 ? "TERMINATED_STOP_MARKER" :
                    access(RUN "/handoff", F_OK) == 0 ? "TERMINATED_NATIVE_END_OR_IDENTITY_CHANGE" :
                    "TERMINATED_BIND_DEBOUNCE_FAILURE";
                break;
            }
            struct device fresh;
            if (scan_device(&fresh, loopback_port) || !same_hub(&fresh, &device)) continue;
            if (!native_alive(native)) { reason = "TERMINATED_NATIVE_END_OR_IDENTITY_CHANGE"; failed = 1; break; }
            if (!process_set_settled(native->pid)) { state_log("WAIT_SINGLE_PLAYER"); event_wait(events, 300); continue; }
            if (!native_stopped(native)) { state_log("WAIT_NATIVE_PAUSED"); event_wait(events, 300); continue; }
            if (!route_unit_check(binding)) { reason = "TERMINATED_ROUTE_IDENTITY"; failed = 1; break; }
            if (!music_inventory(route_music_port(loopback_port), &binding->reason)) {
                state_log(binding->reason); event_wait(events, 300); continue;
            }
            if (!module_configuration(loopback_port) || fresh.bound) { reason = "TERMINATED_MODULE_ADMISSION_FAILURE"; failed = 1; break; }
            if (!module_owns_hub(MODULE "parameters/loopback_hub_devnum", fresh.hub_number, loopback_port)) {
                state_log("WAIT_LOOPBACK"); event_wait(events, 300); continue;
            }
            if (stopping || access(RUN "/stop", F_OK) == 0 || access(RUN "/handoff", F_OK) == 0) break;
            char interface[32];
            snprintf(interface, sizeof(interface), "%s:1.0", fresh.hub);
            route.bind_attempted = 1;
            route.bound = fresh;
            if (!write_text("/sys/bus/usb/drivers/hub/bind", interface, 0)) {
                state_log("BIND_FAILED; press RETRY or reconnect loopback");
            } else state_log("WAIT_AUDIO_DEVICE");
        } else if (action == PUBLISH) {
            if (!native_alive(native)) { reason = "TERMINATED_NATIVE_END_OR_IDENTITY_CHANGE"; failed = 1; break; }
            if (!route_unit_check(binding)) { reason = "TERMINATED_ROUTE_IDENTITY"; failed = 1; break; }
            if (mknod(NODE, S_IFCHR | 0600, makedev(189, 127 + device.number))) { reason = "TERMINATED_NODE_WRITE_FAILURE"; failed = 1; break; }
            route.published = device;
            status_route_ready = 1;
            state_log("READY_CH3_CH4");
        } else if (!*device.hub && !status_route_ready) {
            int hub_settling = 0;
            if (loopback_port == SHARED_HUB) {
                int64_t now_ms = monotonic_ms();
                for (unsigned t = 0; t < 2; t++) {
                    if (!*music_attempt[t].name) continue;
                    if (hub_settle[t].polls < 50u &&
                        (!now_ms || !hub_settle[t].bound_ms || now_ms - hub_settle[t].bound_ms < 15000)) {
                        hub_settle[t].polls++;
                        hub_settling = 1;
                    }
                }
            }
            if (!(loopback_port == SHARED_HUB && music_reason))
                state_log(hub_settling ? "WAIT_MUSIC_HUB" : "WAIT_LOOPBACK");
        }
        event_wait(events, !status_route_ready ? 300 : 2000);
        continue;
readmit:
        /* The module holds no hub any more: unload it and admit the cable where it is now from scratch, as a fresh
         * helper would. */
        if (!command("/sbin/rmmod", "xz_hub_depth", NULL, NULL, NULL, NULL)) {
            unsigned long references;
            /* A hub plugged in at this moment was admitted first; look again. */
            if (number_file(MODULE "refcnt", &references) && references) { event_wait(events, 300); continue; }
            reason = "TERMINATED_REARM_UNLOAD_FAILURE"; failed = 1; break;
        }
        loaded = 0; rearm = 0; retained_port = 0;
        memset(&route, 0, sizeof(route));
        memset(music_attempt, 0, sizeof(music_attempt));
        memset(hub_settle, 0, sizeof(hub_settle));
        memset(binding, 0, sizeof(*binding));
        goto admission;
    }
done:
    status_route_ready = 0;
    binding->state = BINDING_RETIRED;
    if (!reason) reason = stopping ? "TERMINATED_SIGNAL" :
        access(RUN "/stop", F_OK) == 0 ? "TERMINATED_STOP_MARKER" :
        access(RUN "/handoff", F_OK) == 0 || !native_alive(native) ? "TERMINATED_NATIVE_END_OR_IDENTITY_CHANGE" :
        "TERMINATED_UNSPECIFIED";
    state_log(reason);
    if (!remove_node(&route)) { state_log("CLEANUP_NODE_REMOVE_FAILURE"); failed = 1; }
    int retained_handoff = 0;
    if (loaded) {
        unsigned long references;
        if (loopback_present() || !number_file(MODULE "refcnt", &references) || references) {
            if (access(RUN "/handoff", F_OK) != 0) {
                state_log("STOP_PENDING_DISCONNECT; module retained, no force unload");
                while ((loopback_present() || !number_file(MODULE "refcnt", &references) || references) &&
                       access(RUN "/handoff", F_OK) != 0) {
                    event_wait(events, 2000);
                    /* The player and its cable are still here: take the module up again, as after a reload, instead
                     * of waiting for somebody to pull the cable. */
                    if (stopping || access(RUN "/stop", F_OK) == 0 || access(RUN "/handoff", F_OK) == 0 ||
                        !worth_another_start(reason) || !native_alive(native) || !(retained_port = adopted_module_port())) continue;
                    failed = 0; reason = NULL; status_terminal[0] = 0; rearm = 0;
                    memset(&route, 0, sizeof(route));
                    memset(music_attempt, 0, sizeof(music_attempt));
                    memset(hub_settle, 0, sizeof(hub_settle));
                    memset(binding, 0, sizeof(*binding));
                    state_log("START_AGAIN");
                    goto retained;
                }
            }
            if ((loopback_present() || !number_file(MODULE "refcnt", &references) || references) &&
                access(RUN "/handoff", F_OK) == 0) {
                log_line("HANDOFF_MODULE_RETAINED");
                retained_handoff = 1;
            }
        }
        if (!retained_handoff &&
            !command("/sbin/rmmod", "xz_hub_depth", NULL, NULL, NULL, NULL)) {
            state_log("CLEANUP_MODULE_UNLOAD_FAILURE");
            failed = 1;
        }
    }
    if (!retained_handoff) (void)unlink(RUN "/handoff");
    state_log(failed ? "STOPPED_WITH_ERROR" : "STOPPED");
    unlink(RUN "/bridge.pid");
    close(events);
    close(lock);
    return failed;
}

static int self_test(void)
{
    unsigned long n;
    assert(decimal("127", &n) && n == 127);
    assert(!decimal("-1", &n) && !decimal("1x", &n) && !decimal("", &n));
    const char usb[] = "add@/devices/test\0SUBSYSTEM=usb\0";
    assert(usb_event(usb, sizeof(usb), 0));
    assert(!usb_event(usb, sizeof(usb), 1));
    assert(!usb_event("SUBSYSTEM=usb", 13, 0));
    const char unrelated[] = "SUBSYSTEM=block\0";
    assert(!usb_event(unrelated, sizeof(unrelated), 0));
    struct route route = {0};
    struct device absent = {0}, hub = {.hub = "2-1.2", .hub_number = 8};
    assert(next_action(&route, &absent, 1) == WAIT);
    assert(next_action(&route, &hub, 0) == WAIT);
    assert(next_action(&route, &hub, 1) == BIND);
    route.bound = hub;
    route.bind_attempted = 1;
    assert(next_action(&route, &hub, 1) == WAIT);
    hub.bound = 1;
    hub.number = 9;
    hub.inode = 100;
    assert(next_action(&route, &hub, 1) == PUBLISH);
    route.published = hub;
    for (int i = 0; i < 100; i++) assert(next_action(&route, &hub, 1) == WAIT);
    assert(next_action(&route, &hub, 0) == CLEAR);
    assert(next_action(&route, &absent, 1) == CLEAR);
    hub.inode++;
    assert(next_action(&route, &hub, 1) == CLEAR);
    memset(&route.published, 0, sizeof(route.published));
    hub.hub_number++;
    assert(next_action(&route, &hub, 1) == WAIT); /* Never adopt an already-bound foreign generation. */
    hub.bound = 0;
    assert(next_action(&route, &hub, 1) == BIND);
    puts("PASS event validation, route lifecycle, duplicate events, ownership, and reconnect policy");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--self-test")) return self_test();
    unsigned long pid;
    if (argc != 3 || (strcmp(argv[1], "--check") && strcmp(argv[1], "--run")) ||
        !decimal(argv[2], &pid) || pid < 1 || pid > 0x7fffffff) {
        fprintf(stderr, "usage: xz-auto-bridge --check|--run NATIVE_PID\n"); return 2;
    }
    if (!strcmp(argv[1], "--check")) alarm(30);
    char executable[512], module[512];
    ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (length < 1 || length == (ssize_t)sizeof(executable) - 1) return 1;
    executable[length] = 0;
    char *slash = strrchr(executable, '/');
    if (!slash) return 1;
    *slash = 0;
    int size = snprintf(module, sizeof(module), "%s/xz_hub_depth.ko", executable);
    if (size < 0 || size >= (int)sizeof(module) || !ram_path(module) || !hash_file(module, MODULE_SHA, 1, NULL)) {
        puts("REFUSED_MODULE_IDENTITY"); return 1;
    }
    struct native native = {.memory = -1};
    if (!qualify_kernel()) { puts("REFUSED_KERNEL_ABI"); return 1; }
    if (!qualify_native(&native, (pid_t)pid)) {
        if (native.memory >= 0) close(native.memory);
        puts("REFUSED_NATIVE_RUNTIME"); return 1;
    }
    struct route_binding binding = {0};
    puts("QUALIFIED_EXACT_RUNTIME_AND_KERNEL");
    int result = 0;
    if (!strcmp(argv[1], "--run")) result = run_bridge(&native, module, &binding);
    else {
        if (!native_decks_ready(&native)) { close(native.memory); puts("WAIT_NATIVE_DECKS"); return 1; }
        if (route_binding_admit(&binding, &native) != ADMIT_READY) { close(native.memory); puts("REFUSED_STOPPED_UNIT_ROUTE_BINDING"); return 1; }
        printf("NATIVE_PAUSED=%d\n", native_stopped(&native));
    }
    binding.state = BINDING_RETIRED;
    close(native.memory);
    return result;
}
