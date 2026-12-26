/* SPDX-License-Identifier: MIT */
#ifndef XZ_ATTACH_BOOTSTRAP_H
#define XZ_ATTACH_BOOTSTRAP_H
#include <stddef.h>
#include <stdint.h>
/* The words bootstrap.S and xz_attach.c share inside the player. Pointers are the player's, so 32-bit words. */
enum xz_boot_state {
    XZ_BOOT_IDLE = 0,       /* written, no thread sent there yet */
    XZ_BOOT_ENTERED = 1,
    XZ_BOOT_WORKER = 2,     /* opening the display receiver */
    XZ_BOOT_RECEIVER = 3,   /* opening the runtime */
    XZ_BOOT_MODS = 4,
    XZ_BOOT_CALLED = 5,     /* inside xz_mods_attach_v1 */
    XZ_BOOT_ANSWERED = 6,   /* answer: enum xz_attach_answer */
    XZ_BOOT_SENT = 50,      /* a thread is on its way (xz_attach.c) */
    XZ_BOOT_NO_THREAD = 100,/* answer: the error of pthread_create */
    XZ_BOOT_NO_LIBRARY = 101/* said: the text of dlerror */
};
struct xz_boot {
    uint32_t magic, state, answer, unused1;
    uint32_t pthread_create, attr_init, attr_stack, attr_detach, attr_inherit, dlopen, dlsym, dlerror;
    uint32_t worker, receiver, mods, symbol, config, thread, cores, unused2;
    uint32_t attr[16];      /* pthread_attr_t: 36 bytes in glibc 2.13 */
    char said[176];         /* dlerror's text: its own copy goes away with the thread */
    char text[512];         /* the four strings */
};
#define XZ_BOOT_MAGIC 0x315a5841u /* "AXZ1" */
_Static_assert(offsetof(struct xz_boot, state) == 4 && offsetof(struct xz_boot, pthread_create) == 16 &&
               offsetof(struct xz_boot, dlopen) == 36 && offsetof(struct xz_boot, worker) == 48 &&
               offsetof(struct xz_boot, config) == 64 && offsetof(struct xz_boot, cores) == 72 &&
               offsetof(struct xz_boot, attr) == 80 && offsetof(struct xz_boot, said) == 144, "offsets in bootstrap.S");
#endif
