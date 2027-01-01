/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "file.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/statvfs.h>
#include <unistd.h>
static int keep(void *context, uint32_t offset, const void *bytes, uint32_t count) {
    const struct xz_ram_file *f = context;
    for (uint32_t done = 0; done < count;) {
        ssize_t n;
        do { n = pwrite(f->fd, (const char *)bytes + done, count - done, (off_t)offset + done); } while (n < 0 && errno == EINTR);
        if (n <= 0) return -1;
        done += (uint32_t)n;
    }
    return 0;
}
/* The stems hold the memory this copy did not get: they give some back when they see it (budget.h). */
static enum xz_ram_reason no_room(enum xz_ram_reason reason) { xz_ram_track_refused(); return reason; }
enum xz_ram_reason xz_ram_file_prepare(struct xz_ram_file *f, int source,
    const struct xz_media_identity *identity, const struct xz_ram_copy *copy) {
    struct xz_media_identity before, after;
    if (!xz_media_identify(source, &before) || !xz_media_same(&before, identity)) return XZ_RAM_SOURCE_CHANGED;
    enum xz_ram_admission a = xz_ram_reserve(&f->ticket, XZ_RAM_ORIGINAL, before.bytes);
    if (a != XZ_RAM_ADMITTED) return a == XZ_RAM_BAD_SIZE ? XZ_RAM_TOO_LARGE :
        a == XZ_RAM_FULL ? XZ_RAM_BUDGET_FULL : XZ_RAM_FREE_LOW;
    f->bytes = (uint32_t)before.bytes;
    if (copy->cancelled(copy->context)) return XZ_RAM_INTERRUPTED;
    /* Keep 32 MiB spare on /dev/shm so RAM track copies never starve stem stores or tmpfs (ram/pin.c). */
    struct statvfs disk;
    if (!statvfs("/dev/shm", &disk) && (uint64_t)disk.f_bavail * disk.f_frsize < (uint64_t)f->bytes + (32u << 20))
        return no_room(XZ_RAM_FREE_LOW);
    char name[] = "/dev/shm/xz-ram-track-XXXXXX";
    f->fd = mkstemp(name);
    if (f->fd < 0) return XZ_RAM_PIN_FAILED;
    unlink(name);
    if (fcntl(f->fd, F_SETFD, FD_CLOEXEC) || posix_fallocate(f->fd, 0, f->bytes)) return no_room(XZ_RAM_PIN_FAILED);
    /* Filled through the descriptor, as the deck reads it: no mapping. A mapping took one unbroken stretch of the
     * address zone (lowzone.h), up to 64 MiB, and with the stems of four decks in the zone there often was none: the
     * copy was refused until the stems had left the right neighbours. The unit has no swap, so the pages of a RAM-disk
     * file stay in RAM without a lock. */
    unsigned char *buffer = malloc(XZ_RAM_COPY_PIECE);
    if (!buffer) return XZ_RAM_PIN_FAILED;
    int failed = xz_ram_copy_keep(f->bytes, copy, buffer, keep, f);
    free(buffer);
    if (failed || copy->cancelled(copy->context)) return XZ_RAM_INTERRUPTED;
    if (!xz_media_identify(source, &after) || !xz_media_same(&before, &after)) return XZ_RAM_SOURCE_CHANGED;
    if (!xz_media_identify(f->fd, &f->identity)) return XZ_RAM_PIN_FAILED;
    return XZ_RAM_OK;
}
void xz_ram_file_dispose(struct xz_ram_file *f) {
    /* Emptied before it is closed, a complete copy too: on the unit a deleted /dev/shm file can outlive its last
       descriptor (ram/pin.c), and up to 64 MiB a track stayed in RAM with it. The caller's reader is closed, or back on
       the stick, by now (ram/extra.c). */
    if (f->fd >= 0) {
        if (ftruncate(f->fd, 0)) {}
        close(f->fd);
    }
    xz_ram_return(&f->ticket);
    *f = (struct xz_ram_file)XZ_RAM_FILE_INIT;
}
