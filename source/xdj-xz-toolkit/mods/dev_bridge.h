/* SPDX-License-Identifier: MIT */
#ifndef XZ_DEV_BRIDGE_H
#define XZ_DEV_BRIDGE_H
/* Developer bridge: hardware-in-the-loop tests of a real unit over Ethernet (docs/DEV-BRIDGE.md, tools/xz_hw_test.py).
 *
 * OFF unless the USB stick the mods were loaded from holds VJTOOLS/dev-bridge.token with a token of 16 to 128
 * printable characters. The file is looked for once, when the player starts. Without it xz_dev_bridge_start returns
 * having opened one path: no thread, no socket, no timer, no allocation, and nothing of it runs again.
 *
 * With it, one normal-priority thread serves one client at a time on TCP XZ_PORT_DEV_BRIDGE, on eth0 only and for
 * addresses of eth0's own subnet only. Every request carries the token; it is compared in constant time before the
 * request is looked at any further. The thread ends, and the port closes, when the token file or its stick is gone.
 *
 * No real-time thread ever waits for the bridge. Keys and jog turns go through the bench queue (xz_bench_control.h),
 * whose reader on the interface thread only ever tries the lock; a touch enters the mods' touch hook as the panel's
 * own does.
 *
 * Wire, all integers little endian. A connection carries any number of requests, one after the other.
 *   request   "XZDV" u16 version=1 u16 command u32 id u32 flags=0 u64 length token[128] (padded with zeros), payload
 *   reply     "XZDR" u16 version=1 u16 command u32 id i32 status u64 length, payload, SHA-256 of the payload
 * status 0 is success, else a negative Linux errno and a payload with the reason in words. The 32 hash bytes follow
 * only when length is not 0. A wrong token is answered with -EACCES and no payload, and the connection is closed. */
#include <stddef.h>
#include <stdint.h>
#include "xz_bench_control.h"

#define XZ_DEV_VERSION 1u
#define XZ_DEV_TOKEN_MIN 16u
#define XZ_DEV_TOKEN_MAX 128u
#define XZ_DEV_REQUEST_BYTES 152u
#define XZ_DEV_REPLY_BYTES 24u
#define XZ_DEV_SCREEN_BYTES 768000u          /* 800 x 480 RGB565, little endian */
#define XZ_DEV_SMALL_MAX 256u                /* payload of every command but OTA_PUT */
#define XZ_DEV_LIBRARY_MAX (48u << 20)
#define XZ_DEV_IMAGE_MAX (512u << 20)
#define XZ_DEV_STEM_MAX (256u << 20)
#define XZ_DEV_STEMS_NAME 96u
#define XZ_DEV_HOLD_MAX_MS 3000u

enum xz_dev_command {
    XZ_DEV_STATUS = 1,      /* JSON */
    XZ_DEV_SCREEN,          /* XZ_DEV_SCREEN_BYTES */
    XZ_DEV_OP,              /* u32 op, u32 deck, i32 args[4] (bench_keys.h, bench_adapter.h) -> i32 status, i32 args[4] */
    XZ_DEV_TAP,             /* u16 x, u16 y, u32 hold in ms */
    XZ_DEV_FILES,           /* JSON: recordings on both USB ports, and the partitions mounted there */
    XZ_DEV_GET,             /* a name: session, mods-log, mods-log-1 (the log before the current one, xz_log_file.h), crash-log, player-log, reload-log, rec:usbN/<partition>/RECnnn.WAV or .xztel */
    XZ_DEV_OTA_PUT,         /* u32 kind, u32 0, sha256[32], then the file */
    XZ_DEV_OTA_APPLY,       /* u32 kind, u32 flags (1 even while playing or recording), sha256[32] -> JSON */
    XZ_DEV_STEMS_PUT,       /* char name[96] (padded with zeros), sha256[32], then the file. The name is
                               usbN/<partition>/index.json or usbN/<partition>/<set>/<file>: a new file of XZ_STEMS, the folder of
                               raw four-stem sets, on that stick. Nothing that exists is replaced (-EEXIST), nothing else is
                               reached, and no deck may play or record. */
};
enum xz_dev_ota_kind { XZ_DEV_OTA_LIBRARY = 1, XZ_DEV_OTA_IMAGE = 2 };
#define XZ_DEV_OTA_FORCE 1u

/* What touches the player, injected so everything else runs on a PC. All of it is called on the bridge's thread. */
struct xz_dev_env {
    void *ctx;
    int (*capture)(void *ctx, unsigned char *out);                     /* XZ_DEV_SCREEN_BYTES; 0 or -errno */
    int (*touch)(void *ctx, int down, unsigned x, unsigned y);         /* 0 or -errno */
    int (*op)(void *ctx, const struct xz_bench_request *, struct xz_bench_result *, unsigned timeout_ms); /* 0 ran */
    size_t (*runtime_json)(void *ctx, char *out, size_t capacity);     /* one JSON object, 0 when busy */
    int (*busy)(void *ctx);                                            /* 1 plays or records, 0 idle, <0 cannot tell */
    int (*mounted)(void *ctx, const char *mount);                      /* 0 while the stick is being taken away */
    /* pid or -errno. A pid is no proof that the script runs: xz_spawn.h. */
    int (*reload)(void *ctx, const char *script, const char *kind, const char *stick, const char *id);
    void (*closed)(void *ctx);                                         /* the port is closed for good */
};

/* 0 off (no token), 1 on, -errno when the token is there and the bridge cannot start. Player start only. */
int xz_dev_bridge_start(void);
/* Closes the port and waits for the thread. Player stop only. */
void xz_dev_bridge_stop(void);

/* ---- The parts, for the adapter and the tests. ---- */

/* Reads <stick>/VJTOOLS/dev-bridge.token into token, padded with zeros. Its length, or 0: no such regular file, too
 * short, too long, or a character that is not printable ASCII. White space at the end is dropped. */
size_t xz_dev_token_read(const char *stick, unsigned char token[XZ_DEV_TOKEN_MAX]);
/* 1 when all XZ_DEV_TOKEN_MAX bytes are equal; the time does not depend on where they differ. */
int xz_dev_token_equal(const unsigned char *a, const unsigned char *b);
/* The stick the mods were loaded from, "/media/usbN/<partition>" or "/media/usbN", else 0. */
int xz_dev_stick_valid(const char *stick);
int xz_dev_bridge_launch(const struct xz_dev_env *env, const char *stick);
/* Visible 800 x 480 pixels of a mapped RGB565 framebuffer. 0, or -EPROTO when they do not lie inside it. */
int xz_dev_screen_copy(unsigned char *out, const unsigned char *map, size_t map_bytes, uint32_t line_bytes,
                       uint32_t x_offset, uint32_t y_offset);

/* Tests build with XZ_DEV_BRIDGE_TEST and move the file system root, the interface and the port. The player's build
 * has no such switch: tests/verify_dev_bridge.py looks for the names in the ARM library. */
#ifdef XZ_DEV_BRIDGE_TEST
const char *xz_dev_test(const char *name, const char *otherwise);
#define XZ_DEV_ROOT xz_dev_test("XZDEV_TEST_ROOT", "")
#define XZ_DEV_INTERFACE xz_dev_test("XZDEV_TEST_INTERFACE", "lo")
#else
#define XZ_DEV_ROOT ""
#define XZ_DEV_INTERFACE "eth0"
#endif
#define XZ_DEV_FOLDER "/dev/shm/xz-dev-bridge"
#endif
