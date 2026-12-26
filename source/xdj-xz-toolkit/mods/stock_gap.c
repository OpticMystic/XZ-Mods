/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include "stock_gap.h"
#include "recorder_state.h"
#include "runtime.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#pragma weak xz_recorder_state

/* Dropouts of decks 1 and 2.
 *
 * Stock sets ALSA's stop threshold to the boundary (ALSADevice::setParameters), so its streams never report an xrun:
 * when the audio thread is late the hardware plays the same two periods again, and nothing says so. ALSA still keeps
 * the most frames that were ever free in a playback buffer, or waiting in a capture buffer, since the last look
 * (avail_max in /proc/asound/card?/pcm??/sub0/status). More than the buffer holds means that many frames were lost. The
 * file is read by a normal-priority thread; the audio thread does nothing for it. */
#ifndef XZ_STOCK_GAP_ROOT
#define XZ_STOCK_GAP_ROOT "/proc/asound"
#endif
#define RATE 44100u
#define STREAMS 8u

static struct { char name[24]; uint32_t buffer; } stream[STREAMS];
static unsigned streams, looks;

static int read_text(const char *name, const char *file, char *text, size_t size)
{
    char path[96];
    int length = snprintf(path, sizeof path, XZ_STOCK_GAP_ROOT "/%s/sub0/%s", name, file);
    if (length < 0 || (size_t)length >= sizeof path) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, text, size - 1);
    close(fd);
    if (n <= 0) return -1;
    text[n] = 0;
    return 0;
}
static int number(const char *text, const char *key, uint32_t *value)
{
    const char *at = strstr(text, key);
    if (!at || !(at = strchr(at, ':'))) return -1;
    *value = (uint32_t)strtoul(at + 1, NULL, 10);
    return 0;
}
uint32_t xz_stock_gap_late(const char *status, uint32_t buffer_frames)
{
    uint32_t most;
    if (!strstr(status, "state: RUNNING") || !buffer_frames || number(status, "avail_max", &most)) return 0;
    return most > buffer_frames ? most - buffer_frames : 0;
}
/* The open streams with a short buffer: stock's own. The numbers of the cards are the unit's (master, headphones, input). */
static void find_streams(void)
{
    char text[512];
    streams = 0;
    for (unsigned card = 0; card < 4; card++) for (unsigned device = 0; device < 4; device++) for (unsigned side = 0; side < 2; side++) {
        uint32_t buffer;
        if (streams == STREAMS) return;
        char *name = stream[streams].name;
        snprintf(name, sizeof stream[0].name, "card%u/pcm%u%c", card, device, side ? 'c' : 'p');
        if (read_text(name, "hw_params", text, sizeof text) || number(text, "buffer_size", &buffer) || !buffer || buffer > 2048u) continue;
        stream[streams++].buffer = buffer;
        (void)read_text(name, "status", text, sizeof text); /* forget what the start of the player left there */
    }
}
void xz_stock_gap_service(void)
{
    static unsigned minute, lines;
    char text[512];
    if (++minute >= 60u) { minute = 0; lines = 0; }
    if (!streams) { if (looks++ % 5u == 0) find_streams(); return; }
    for (unsigned i = 0; i < streams; i++) {
        if (read_text(stream[i].name, "status", text, sizeof text)) { streams = 0; return; }
        uint32_t late = xz_stock_gap_late(text, stream[i].buffer);
        if (!late || lines >= 20u) continue;
        lines++;
        struct xz_recorder_state rec = {0};
        int known = xz_recorder_state && !xz_recorder_state(&rec) && rec.known;
        char line[200];
        uint32_t tenths = (uint32_t)((uint64_t)late * 10000u / RATE); /* of a millisecond */
        int length = snprintf(line, sizeof line, "DECK 1/2 AUDIO GAP: stock's audio thread was %u frames (%u.%u ms) late on %.20s, REC %s",
                              (unsigned)late, (unsigned)(tenths / 10u), (unsigned)(tenths % 10u), stream[i].name,
                              !known ? "unknown" : rec.recording ? "on" : "off");
        if (known && rec.recording && length > 0 && (size_t)length < sizeof line)
            snprintf(line + length, sizeof line - (size_t)length, " for %u.%u s", (unsigned)(rec.elapsed_ms / 1000u), (unsigned)(rec.elapsed_ms % 1000u / 100u));
        xz_log(line);
    }
}
