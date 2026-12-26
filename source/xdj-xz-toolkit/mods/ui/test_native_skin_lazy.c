/* SPDX-License-Identifier: MIT */
/* Lazy Classic skin pack verification through the real native_skin_runtime worker thread:
 * - Starting in MODERN (theme 0): imagedata.dat is never read, 0 bytes allocated (saves ~35.3 MiB).
 * - Switching MODERN -> Classic themed (e.g. theme 7): imagedata.dat loaded lazily once, themed pack rendered.
 * - Switching Classic themed -> Classic themed (theme 21): reuses original_pack without re-reading disk.
 * - Switching Classic -> MODERN (theme 0): retires & frees themed pack AND frees original_pack (reclaims all ~35.3 MiB).
 * - Switching MODERN -> Classic again: lazily reloads cleanly. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef NDEBUG
#error Lazy native skin acceptance requires active assertions
#endif

static char fixture_pack_path[512];
static unsigned pack_fopen_calls;
static FILE *spy_fopen(const char *path, const char *mode) {
    if (path && !strcmp(path, fixture_pack_path)) __atomic_fetch_add(&pack_fopen_calls, 1, __ATOMIC_RELAXED);
    return fopen(path, mode);
}
#define XZ_NATIVE_SKIN_PACK_PATH fixture_pack_path
#define fopen spy_fopen
#include "native_skin_runtime.c"
#undef fopen

int xz_hook_arm(uint32_t a, const unsigned char b[8], void *c, void **d) { (void)a; (void)b; (void)c; (void)d; abort(); }
int xz_hook_slot(uint32_t a, uint32_t b, void *c, void **d) { (void)a; (void)b; (void)c; (void)d; abort(); }
void xz_log(const char *s) { (void)s; }
void xz_native_raw_skin_repaint(void) {}
int xz_native_window_keys_start(void) { return 0; }
int xz_native_window_key(uintptr_t surface, uint16_t *key) { (void)surface; (void)key; return 0; }

static unsigned char *mock_live_pack;
static size_t mock_live_size;
static const uint32_t MOCK_BASE = 0x10000000u;

int xz_read_memory(uint32_t address, void *out, size_t bytes) {
    if (address == 0x3eabea0u && bytes == 4) {
        memcpy(out, &MOCK_BASE, 4);
        return 0;
    }
    if (address >= MOCK_BASE && address + bytes <= MOCK_BASE + mock_live_size) {
        memcpy(out, mock_live_pack + (address - MOCK_BASE), bytes);
        return 0;
    }
    if (address >= 0x1b81898u && address <= 0x1b81898u + 4 * 40 + 0xd4 && bytes == 4) {
        uint32_t zero = 0;
        memcpy(out, &zero, 4);
        return 0;
    }
    return -1;
}

static unsigned repaints;
static void repaint_spy(void) { repaints++; }

static void nap_ms(unsigned ms) {
    struct timespec t = {0, (long)ms * 1000000L};
    nanosleep(&t, NULL);
}

static void wait_for_ready_epoch(int expected_theme) {
    for (unsigned i = 0; i < 400; i++) {
        owner_epoch(repaint_spy);
        if (atomic_load(&active_theme) == expected_theme &&
            strcmp(xz_native_skin_status(), "Native theme ready") == 0)
            return;
        nap_ms(5);
    }
    fprintf(stderr, "timed out waiting for theme %d (active=%d status=%s)\n",
            expected_theme, atomic_load(&active_theme), xz_native_skin_status());
    assert(0);
}

static void wait_for_pack_unloaded(void) {
    for (unsigned i = 0; i < 400; i++) {
        if (__atomic_load_n(&xz_mods_native_skin_v1.pack_bytes, __ATOMIC_RELAXED) == 0) {
            pthread_mutex_lock(&cache_mutex);
            int gone = (original_pack == NULL && retired == NULL);
            pthread_mutex_unlock(&cache_mutex);
            if (gone) return;
        }
        nap_ms(5);
    }
    fprintf(stderr, "timed out waiting for original_pack unload (pack_bytes=%u)\n",
            xz_mods_native_skin_v1.pack_bytes);
    assert(0);
}

int main(void) {
    /* Build a valid 1,582-entry synthetic imagedata.dat in /tmp. */
    char tmpl[] = "/tmp/xz-skin-pack-XXXXXX";
    int fd = mkstemp(tmpl);
    assert(fd >= 0);
    snprintf(fixture_pack_path, sizeof fixture_pack_path, "%s", tmpl);
    mock_live_size = PACK_COUNT * 44u + PACK_COUNT * 2u;
    mock_live_pack = calloc(1, mock_live_size);
    assert(mock_live_pack);
    for (unsigned i = 0; i < PACK_COUNT; i++) {
        unsigned char *e = mock_live_pack + i * 44u;
        e[4] = 1; e[6] = 1;
        xz_asset_put32(e + 24, 2);
        xz_asset_put32(e + 28, i * 44u);
        xz_asset_put32(e + 32, PACK_COUNT * 44u + i * 2u);
        xz_asset_put32(e + 36, (uint32_t)mock_live_size);
        mock_live_pack[PACK_COUNT * 44u + i * 2u] = (unsigned char)i;
    }
    assert(write(fd, mock_live_pack, mock_live_size) == (ssize_t)mock_live_size);
    close(fd);

    /* Start worker in MODERN mode (skin theme 0). */
    owner_thread = pthread_self();
    atomic_store(&owner_ready, 1);
    started = 1;
    atomic_store(&running, 1);
    atomic_store(&status_code, 1);
    xz_native_skin_request(0);
    assert(pthread_create(&worker_thread, NULL, worker, NULL) == 0);
    worker_started = 1;

    wait_for_ready_epoch(0);
    assert(__atomic_load_n(&pack_fopen_calls, __ATOMIC_RELAXED) == 0);
    assert(xz_mods_native_skin_v1.pack_bytes == 0);
    assert(original_pack == NULL && active_snapshot && active_snapshot->pack == NULL && active_snapshot->lut == NULL);
    assert(repaints == 0); /* initial_stock does not trigger redundant repaint */

    /* Repeated theme 0 (e.g. Classic ORIGINAL) and band_colors updates in MODERN load nothing and fire 0 repaints. */
    uint32_t epochs_before = xz_mods_native_skin_v1.epochs;
    const uint32_t band1[3] = {0x112233u, 0x445566u, 0x778899u};
    xz_native_skin_band_colors(band1);
    nap_ms(20);
    owner_epoch(repaint_spy);
    assert(xz_mods_native_skin_v1.epochs == epochs_before && repaints == 0);
    xz_native_skin_request(0);
    wait_for_ready_epoch(0);
    assert(__atomic_load_n(&pack_fopen_calls, __ATOMIC_RELAXED) == 0);
    assert(original_pack == NULL && xz_mods_native_skin_v1.pack_bytes == 0);
    assert(repaints == 0); /* theme 0 -> theme 0 is a visual no-op on DirectFB */

    /* Switch MODERN -> Classic theme 7 (Game Boy): lazily loads imagedata.dat ONCE and renders pack. */
    xz_native_skin_request(7);
    wait_for_ready_epoch(7);
    assert(__atomic_load_n(&pack_fopen_calls, __ATOMIC_RELAXED) == 1);
    assert(original_pack != NULL && xz_mods_native_skin_v1.pack_bytes == mock_live_size);
    assert(active_snapshot && active_snapshot->pack != NULL && active_snapshot->lut != NULL);
    assert(repaints == 1);

    /* Switch Classic theme 7 -> Classic theme 21 (LCARS): reuses original_pack without re-reading disk. */
    xz_native_skin_request(21);
    wait_for_ready_epoch(21);
    assert(__atomic_load_n(&pack_fopen_calls, __ATOMIC_RELAXED) == 1);
    assert(original_pack != NULL && active_snapshot->pack != NULL && active_snapshot->wave_lut != NULL);
    assert(repaints == 2);

    /* Switch Classic theme 21 -> MODERN (theme 0): repaints stock widgets, frees themed pack AND releases original_pack! */
    xz_native_skin_request(0);
    wait_for_ready_epoch(0);
    wait_for_pack_unloaded();
    assert(active_snapshot && active_snapshot->pack == NULL && active_snapshot->lut == NULL);
    assert(original_pack == NULL && xz_mods_native_skin_v1.pack_bytes == 0);
    assert(repaints == 3);

    /* Transient missing pack error recovery: MODERN -> broken Classic -> MODERN recovers -> restored Classic loads. */
    char moved_path[528];
    snprintf(moved_path, sizeof moved_path, "%s.gone", fixture_pack_path);
    assert(rename(fixture_pack_path, moved_path) == 0);
    xz_native_skin_request(7);
    for (unsigned i = 0; i < 400; i++) {
        if (strcmp(xz_native_skin_status(), "Native theme unavailable") == 0) break;
        nap_ms(5);
    }
    assert(strcmp(xz_native_skin_status(), "Native theme unavailable") == 0);
    xz_native_skin_request(0);
    wait_for_ready_epoch(0);
    assert(rename(moved_path, fixture_pack_path) == 0);

    /* Switch MODERN -> Classic theme 10 (and XZ_THEME_FLAGSHIP fallback band update): lazily reloads cleanly! */
    xz_native_skin_request(10);
    wait_for_ready_epoch(10);
    assert(__atomic_load_n(&pack_fopen_calls, __ATOMIC_RELAXED) == 3); /* 1 initial + 1 failed probe + 1 reload */
    assert(original_pack != NULL && active_snapshot->pack != NULL);
    xz_native_skin_request(XZ_THEME_FLAGSHIP);
    wait_for_ready_epoch(XZ_THEME_FLAGSHIP);
    assert(active_snapshot->wave_lut != NULL);
    uint32_t flagship_epochs = xz_mods_native_skin_v1.epochs;
    const uint32_t band2[3] = {0xaabbccu, 0xddeeffu, 0x123456u};
    xz_native_skin_band_colors(band2);
    for (unsigned i = 0; i < 400; i++) {
        owner_epoch(repaint_spy);
        if (xz_mods_native_skin_v1.epochs > flagship_epochs && strcmp(xz_native_skin_status(), "Native theme ready") == 0) break;
        nap_ms(5);
    }
    assert(xz_mods_native_skin_v1.epochs > flagship_epochs);

    /* Shutdown cleanly and verify zero leaks under ASan. */
    xz_native_skin_request(0);
    wait_for_ready_epoch(0);
    wait_for_pack_unloaded();
    atomic_store(&running, 0);
    pthread_mutex_lock(&cache_mutex); xz_wake_set(&changed); pthread_mutex_unlock(&cache_mutex);
    pthread_join(worker_thread, NULL);
    worker_started = 0;
    release_retired(take_retired());
    free_snapshot(pending_snapshot); pending_snapshot = NULL;
    free_snapshot(active_snapshot); active_snapshot = NULL;
    free(original_pack); original_pack = NULL;
    free(mock_live_pack);
    unlink(fixture_pack_path);
    puts("PASS lazy Classic skin pack: 0 bytes in MODERN, lazy load on MODERN->Classic, reuse across Classic themes, full reclaim on Classic->MODERN, clean reload");
    return 0;
}
