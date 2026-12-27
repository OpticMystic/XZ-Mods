/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef XZ_STOCK_GAP_H
#define XZ_STOCK_GAP_H
#include <stddef.h>
#include <stdint.h>
/* Private diagnostic: logs when stock's audio thread, which plays decks 1 and 2, came too late. See stock_gap.c.
 * Call about once a second from one normal-priority thread (network/service.c does). */
void xz_stock_gap_service(void);
/* Frames by which a stream overran its buffer, from the text of its ALSA status file; 0 when it did not. */
uint32_t xz_stock_gap_late(const char *status, uint32_t buffer_frames);
#endif
