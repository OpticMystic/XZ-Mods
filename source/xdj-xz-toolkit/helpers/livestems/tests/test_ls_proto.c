/* SPDX-License-Identifier: MIT */
/* Checks of the live stems wire core against byte strings taken from live-stems/PROTOCOL.md (the packets a real
   provider sent in the lab) and against hand-built answers. */
#include "../ls_bus.h"
#include "../ls_proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks, failures;
#define CHECK(condition) do { checks++; if (!(condition)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); } } while (0)

static size_t unhex(const char *text, uint8_t *out)
{
 size_t n = 0;
 for (; text[0] && text[1]; text += 2) {
  unsigned value;
  sscanf(text, "%2x", &value);
  out[n++] = (uint8_t)value;
 }
 return n;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static void control_packets(void)
{
 uint8_t raw[256];
 struct ls_packet p;
 /* Provider announcement, as sent by the observed provider at 10.77.0.1. */
 size_t n = unhex("5173707431576d4a4f4cf10500075357000000014f5652430a4d0001", raw);
 CHECK(n == 28 && ls_parse(LS_PORT_CONTROL, raw, n, &p) && p.kind == LS_PKT_ANNOUNCE);
 CHECK(p.ip[0] == 10 && p.ip[1] == 77 && p.ip[2] == 0 && p.ip[3] == 1);
 CHECK(!ls_parse(LS_PORT_ANNOUNCE, raw, n, &p));
 CHECK(!ls_parse(LS_PORT_CONTROL, raw, n - 1, &p));
 CHECK(p.portmap_port == 0);
 /* The same with the XZ Mods extension: the provider's portmap port and two zero bytes. */
 n = unhex("5173707431576d4a4f4cf10500075357000000014f5652430a4d00017b2d0000", raw);
 CHECK(n == 32 && ls_parse(LS_PORT_CONTROL, raw, n, &p) && p.kind == LS_PKT_ANNOUNCE && p.portmap_port == 0x7b2d && p.ip[3] == 1);
 raw[0x1e] = 1;
 CHECK(!ls_parse(LS_PORT_CONTROL, raw, n, &p));
 raw[0x1e] = 0; raw[0x1c] = raw[0x1d] = 0;
 CHECK(!ls_parse(LS_PORT_CONTROL, raw, n, &p)); /* an extension that names no port is not one */
 CHECK(!ls_parse(LS_PORT_CONTROL, raw, 30, &p) && !ls_parse(LS_PORT_CONTROL, raw, 36, &p));
 /* Probe for deck 1 with a random number. */
 n = unhex("5173707431576d4a4f4cf10801000000000000004f5652440a4d000100000000c0b44339e0710dc8", raw);
 CHECK(n == 40 && ls_parse(LS_PORT_CONTROL, raw, n, &p) && p.kind == LS_PKT_PROBE && p.deck == 1);
 CHECK(p.nonce[0] == 0xc0 && p.nonce[7] == 0xc8 && p.ip[3] == 1);
 /* The 96-byte job status shares the subtype but carries OVRC: not a probe. */
 raw[0x17] = 'C';
 CHECK(!ls_parse(LS_PORT_CONTROL, raw, n, &p));
 /* "Stems served here" for source 1, slot 3, track 101. */
 n = unhex("5173707431576d4a4f4cf10401035357000000654f5652430a4d000100000000", raw);
 CHECK(n == 32 && ls_parse(LS_PORT_CONTROL, raw, n, &p) && p.kind == LS_PKT_SERVED);
 CHECK(p.source == 1 && p.slot == 3 && p.key == 101 && p.ip[0] == 10);
 /* The provider's keep-alive. */
 n = unhex("5173707431576d4a4f4c06004f766572437565205374656d7300000000000000010200362902024f4353544d0a4d0001010000000200", raw);
 CHECK(n == 54 && ls_parse(LS_PORT_ANNOUNCE, raw, n, &p) && p.kind == LS_PKT_KEEPALIVE && p.device == 41);
 CHECK(!strcmp(p.name, "OverCue Stems") && p.ip[3] == 1);
 CHECK(!ls_parse(LS_PORT_CONTROL, raw, n, &p));
 /* Not Link at all. */
 memset(raw, 0x55, sizeof raw);
 CHECK(!ls_parse(LS_PORT_CONTROL, raw, 64, &p) && !ls_parse(LS_PORT_CONTROL, raw, 4, &p) && !ls_parse(LS_PORT_CONTROL, NULL, 64, &p));

 /* The request the observed provider accepted: source 1, slot 3, key 0x42, deck 1, ask. */
 uint8_t request[LS_REQUEST_BYTES], expected[64];
 CHECK(ls_build_request(request, 1, 3, 0x42, 1, LS_ACTION_ASK, 0) == 32);
 CHECK(unhex("5173707431576d4a4f4cf10601035357000000424f5652430101000000000000", expected) == 32 && !memcmp(request, expected, 32));
 ls_build_request(request, 2, 2, 0x01020304, 2, LS_ACTION_PAGE, 0x0123);
 CHECK(request[0x0c] == 2 && request[0x0d] == 2 && get32(request + 0x10) == 0x01020304 && request[0x18] == 2 &&
       request[0x19] == 2 && request[0x1a] == 0x01 && request[0x1b] == 0x23);
}

/* OverCue's current contract (overcue-stems-format 3bd06254, PROVIDER_PROTOCOL.md; OverCue Desktop 2.2.74). */
static void current_contract(void)
{
 uint8_t raw[256], out[LS_OVPC_BYTES];
 struct ls_packet p;
 /* OVPC v1 for player 1 at 10.77.0.11, library export.pdb, session 0x58a5000012345678: the bytes OverCue's
    reference example (provider_protocol.py announcement()) builds for the same values. */
 const uint8_t ip[4] = {10, 77, 0, 11};
 size_t n = unhex("5173707431576d4a4f4cf101010103000a4d000b4f56504358a500001234567800000001000000000000000000000000", raw);
 CHECK(n == 48 && ls_build_ovpc(out, 1, ip, UINT64_C(0x58a5000012345678)) == 48 && !memcmp(out, raw, 48));
 CHECK(ls_build_ovpc(out, 2, ip, 1) == 48 && out[0x0c] == 2 && out[0x0d] == 1 && out[0x0e] == 3 && out[0x0f] == 0);
 /* What the reference parser rejects is never built. */
 const uint8_t zero[4] = {0, 0, 0, 0};
 CHECK(!ls_build_ovpc(out, 0, ip, 1) && !ls_build_ovpc(out, 7, ip, 1) && !ls_build_ovpc(out, 1, ip, 0) && !ls_build_ovpc(out, 1, zero, 1));
 /* Queue status v5 with one entry, as OverCue Desktop 2.2.74 sent it in the lab: deck 1, source 1, slot 3,
    processing, track 101, nothing published yet. */
 n = unhex("5173707431576d4a4f4cf10501075357000000024f5652430a4d0001010103010000006500000000", raw);
 CHECK(n == 40 && ls_parse(LS_PORT_CONTROL, raw, n, &p) && p.kind == LS_PKT_ANNOUNCE && p.portmap_port == 0);
 CHECK(p.entries == 1 && p.entry[0].receiver == 1 && p.entry[0].source == 1 && p.entry[0].slot == 3 &&
       p.entry[0].state == 1 && p.entry[0].key == 101 && p.entry[0].published == 0 && p.entry[0].total == 0);
 raw[0x24] = 0x00; raw[0x25] = 0x05; raw[0x26] = 0x00; raw[0x27] = 0x47;
 CHECK(ls_parse(LS_PORT_CONTROL, raw, n, &p) && p.entry[0].published == 5 && p.entry[0].total == 71);
 CHECK(!ls_parse(LS_PORT_CONTROL, raw, n - 1, &p)); /* the count says one entry: 40 bytes exactly */
 raw[0x0c] = 9;
 CHECK(!ls_parse(LS_PORT_CONTROL, raw, n, &p)); /* more than 8 entries */
 raw[0x0c] = 0;
 CHECK(!ls_parse(LS_PORT_CONTROL, raw, n, &p) && ls_parse(LS_PORT_CONTROL, raw, 28, &p) && p.entries == 0);
}

/* The rules a provider applies to a confirmation (PROTOCOL.md). */
static int confirmation_acceptable(const uint8_t *c)
{
 uint32_t flags = get32(c + 0x1c), total = get32(c + 0x54), required = get32(c + 0x58), resident = get32(c + 0x5c);
 uint64_t load = (uint64_t)get32(c + 0x30) << 32 | get32(c + 0x34), bind = (uint64_t)get32(c + 0x38) << 32 | get32(c + 0x3c);
 uint64_t run = (uint64_t)get32(c + 0x28) << 32 | get32(c + 0x2c), sequence = (uint64_t)get32(c + 0x40) << 32 | get32(c + 0x44);
 unsigned valid = (unsigned)c[0x50] << 8 | c[0x51];
 int bundle = 0;
 for (unsigned i = 0; i < 16; i++) bundle |= c[0x68 + i];
 if (memcmp(c, "Qspt1WmJOL", 10) || c[0x0a] != 0xf1 || c[0x0b] != 9 || memcmp(c + 0x14, "OVRD", 4)) return 0;
 if (c[0x0c] < 1 || c[0x0c] > 6 || c[0x0d] > 6 || c[0x0f] > 2 || flags > 0x7f || !run || !sequence || valid < 1 || valid > 1500) return 0;
 if (c[0x52] || c[0x53] || c[0x7b] || c[0x7c] || c[0x7d] || c[0x7e] || c[0x7f] || (c[0x78] & 0x80) || (c[0x79] & 0x80)) return 0;
 if (flags & 1) { if (!c[0x0d] || !get32(c + 0x10) || !load) return 0; }
 else if (flags & ~0x41u) return 0;
 if (flags & 2) { if (!bind || !bundle || !total) return 0; }
 else if (flags & 0x3c) return 0;
 if (flags & 4 && !get32(c + 0x18)) return 0;
 if (resident > required) return 0;
 if (flags & 0x20 && (!required || resident != required)) return 0;
 if (c[0x78] & ~c[0x79]) return 0;
 return 1;
}

static void confirmations(void)
{
 uint8_t out[LS_CONFIRM_BYTES];
 struct ls_confirm c;
 memset(&c, 0, sizeof c);
 c.deck = 1;
 c.run = 77;
 c.sequence = 5;
 memcpy(c.nonce, "\x01\x02\x03\x04\x05\x06\x07\x08", 8);
 CHECK(ls_build_confirm(out, &c) == 128 && confirmation_acceptable(out) && get32(out + 0x1c) == 0);
 CHECK(!memcmp(out + 0x20, c.nonce, 8) && out[0x50] == 0x05 && out[0x51] == 0xdc);
 /* Loaded. */
 c.source = 1; c.key = 101; c.load = 9;
 CHECK(ls_build_confirm(out, &c) == 128 && confirmation_acceptable(out) && get32(out + 0x1c) == LS_FLAG_LOADED);
 CHECK(out[0x0d] == 1 && get32(out + 0x10) == 101 && get32(out + 0x34) == 9);
 /* A bundle without a bind counter is not sent as bound. */
 snprintf(c.bundle, sizeof c.bundle, "%s", "1f5473c6d6721cc2"); c.total = 71; c.required = 71; c.resident = 10;
 CHECK(ls_build_confirm(out, &c) == 128 && confirmation_acceptable(out) && get32(out + 0x1c) == LS_FLAG_LOADED);
 c.bind = 9;
 CHECK(ls_build_confirm(out, &c) == 128 && confirmation_acceptable(out) && get32(out + 0x1c) == (LS_FLAG_LOADED | LS_FLAG_BOUND));
 CHECK(!memcmp(out + 0x68, "1f5473c6d6721cc2", 16) && get32(out + 0x54) == 71 && get32(out + 0x58) == 71 && get32(out + 0x5c) == 10);
 /* Everything resident. */
 c.resident = 71;
 CHECK(ls_build_confirm(out, &c) == 128 && confirmation_acceptable(out) &&
       get32(out + 0x1c) == (LS_FLAG_LOADED | LS_FLAG_BOUND | LS_FLAG_ALL_RESIDENT));
 /* More resident than required is clamped, never sent. */
 c.resident = 99;
 CHECK(ls_build_confirm(out, &c) == 128 && confirmation_acceptable(out) && get32(out + 0x5c) == 71);
 /* A malformed bundle name, or no track: not bound. */
 snprintf(c.bundle, sizeof c.bundle, "%s", "1F5473C6D6721CC2");
 CHECK(ls_build_confirm(out, &c) == 128 && confirmation_acceptable(out) && get32(out + 0x1c) == LS_FLAG_LOADED);
 snprintf(c.bundle, sizeof c.bundle, "%s", "1f5473c6d6721cc2"); c.key = 0;
 CHECK(ls_build_confirm(out, &c) == 128 && confirmation_acceptable(out) && get32(out + 0x1c) == 0 && out[0x0d] == 0);
 /* Zero run and sequence are never sent. */
 memset(&c, 0, sizeof c); c.deck = 2;
 CHECK(ls_build_confirm(out, &c) == 128 && confirmation_acceptable(out));
}

static void rpc_messages(void)
{
 uint8_t call[512], reply[512], handle[LS_FH_BYTES], dir[LS_FH_BYTES];
 const uint8_t *body, *data;
 size_t n, body_len;
 uint32_t port = 0, type = 0, size = 0, count = 0;
 /* The call the observed provider itself sends for the mount port, with another xid. */
 n = ls_rpc_getport(call, sizeof call, 0xdc93caa8u, LS_PROG_MOUNT, 1);
 uint8_t expected[128];
 CHECK(n == 56 && unhex("dc93caa80000000000000002000186a0000000020000000300000000000000000000000000000000000186a5000000010000001100000000", expected) == 56 && !memcmp(call, expected, 56));
 CHECK(!ls_rpc_getport(call, 40, 1, LS_PROG_MOUNT, 1));
 /* Mount: the path as UTF-16LE. */
 n = ls_rpc_mount(call, sizeof call, 7, "/C/");
 CHECK(n == 40 + 4 + 8 && get32(call + 40) == 6 && !memcmp(call + 44, "/\0C\0/\0\0\0", 8) && get32(call + 12) == LS_PROG_MOUNT && get32(call + 20) == 1);
 memset(dir, 0xab, sizeof dir);
 n = ls_rpc_lookup(call, sizeof call, 8, dir, "index.json");
 CHECK(n == 40 + 32 + 4 + 20 && !memcmp(call + 40, dir, 32) && get32(call + 72) == 20 && call[76] == 'i' && call[77] == 0 && get32(call + 20) == 4);
 n = ls_rpc_read(call, sizeof call, 9, dir, 0x01020304, 8192);
 CHECK(n == 40 + 32 + 12 && get32(call + 72) == 0x01020304 && get32(call + 76) == 8192 && get32(call + 20) == 6);
 CHECK(!ls_rpc_lookup(call, 80, 8, dir, "index.json"));

 /* Replies. */
 memset(reply, 0, sizeof reply);
 put32(reply, 9); put32(reply + 4, 1); /* accepted, no verifier, success */
 put32(reply + 24, 20048);
 CHECK(ls_rpc_reply(reply, 28, 9, &body, &body_len) == 1 && body_len == 4 && !ls_rpc_port_result(body, body_len, &port) && port == 20048);
 CHECK(ls_rpc_reply(reply, 28, 10, &body, &body_len) == 0);
 put32(reply + 20, 2); /* accept status: program mismatch */
 CHECK(ls_rpc_reply(reply, 28, 9, &body, &body_len) == -1);
 put32(reply + 20, 0); put32(reply + 8, 1); /* denied */
 CHECK(ls_rpc_reply(reply, 28, 9, &body, &body_len) == -1);
 put32(reply + 8, 0); put32(reply + 4, 0); /* a call, not a reply */
 CHECK(ls_rpc_reply(reply, 28, 9, &body, &body_len) == 0);
 CHECK(ls_rpc_reply(reply, 8, 9, &body, &body_len) == 0);
 put32(reply + 24, 0);
 CHECK(ls_rpc_port_result(reply + 24, 4, &port) == 1);

 uint8_t result[256];
 memset(result, 0, sizeof result);
 memset(result + 4, 0x5a, 32);
 CHECK(!ls_rpc_mount_result(result, 36, handle) && handle[0] == 0x5a && handle[31] == 0x5a);
 CHECK(ls_rpc_mount_result(result, 20, handle) == -1);
 put32(result, 2);
 CHECK(ls_rpc_mount_result(result, 36, handle) == 2);
 put32(result, 0);
 put32(result + 36, 1); put32(result + 36 + 20, 190); /* regular file, 190 bytes */
 CHECK(!ls_rpc_lookup_result(result, 4 + 32 + 68, handle, &type, &size) && type == 1 && size == 190);
 CHECK(ls_rpc_lookup_result(result, 4 + 32 + 60, handle, &type, &size) == -1);
 put32(result, 2);
 CHECK(ls_rpc_lookup_result(result, 4, handle, &type, &size) == 2);
 memset(result, 0, sizeof result);
 put32(result + 72, 5); memcpy(result + 76, "hello", 5);
 CHECK(!ls_rpc_read_result(result, 84, &data, &count) && count == 5 && !memcmp(data, "hello", 5));
 put32(result + 72, 500);
 CHECK(ls_rpc_read_result(result, 84, &data, &count) == -1);
 put32(result, 70);
 CHECK(ls_rpc_read_result(result, 84, &data, &count) == 70);
}

static void index_documents(void)
{
 struct ls_index_entry e;
 const char *empty = "{\"schema\":\"overcue-index/1\",\"keyed_by\":\"export.pdb\",\"tracks\":{},\"tracks_onelibrary\":{}}";
 const char *listed = "{\"schema\":\"overcue-index/1\",\"keyed_by\":\"export.pdb\",\"tracks\":{\"101\":{\"bundle\":\"1f5473c6d6721cc2\","
                      "\"frames\":2306405,\"three_part\":2,\"progressive\":1,\"page_bytes\":131072}},\"tracks_onelibrary\":{}}";
 CHECK(ls_index_find(empty, strlen(empty), 101, &e) == 0);
 CHECK(ls_index_find(listed, strlen(listed), 101, &e) == 1 && !strcmp(e.bundle, "1f5473c6d6721cc2") && e.frames == 2306405 &&
       e.page_bytes == 131072 && e.sample_rate == 0 && e.progressive == 1);
 CHECK(ls_index_find(listed, strlen(listed), 10, &e) == 0 && ls_index_find(listed, strlen(listed), 1011, &e) == 0);
 const char *other = "{\"schema\":\"overcue-index/1\",\"tracks\":{},\"tracks_onelibrary\":{\"7\":{\"bundle\":\"00112233445566aa\","
                     "\"frames\":44100,\"page_bytes\":131072,\"sample_rate\":44100}}}";
 CHECK(ls_index_find(other, strlen(other), 7, &e) == 1 && e.sample_rate == 44100 && !e.progressive && e.frames == 44100);
 const char *bad[] = {
  "{\"schema\":\"overcue-index/2\",\"tracks\":{\"101\":{\"bundle\":\"1f5473c6d6721cc2\",\"frames\":1,\"page_bytes\":131072}}}",
  "{\"schema\":\"overcue-index/1\",\"tracks\":{\"101\":{\"bundle\":\"1f5473c6d6721cc\",\"frames\":1,\"page_bytes\":131072}}}",
  "{\"schema\":\"overcue-index/1\",\"tracks\":{\"101\":{\"bundle\":\"../../../etc/pwd\",\"frames\":1,\"page_bytes\":131072}}}",
  "{\"schema\":\"overcue-index/1\",\"tracks\":{\"101\":{\"bundle\":\"1f5473c6d6721cc2\",\"frames\":0,\"page_bytes\":131072}}}",
  "{\"schema\":\"overcue-index/1\",\"tracks\":{\"101\":{\"bundle\":\"1f5473c6d6721cc2\",\"frames\":-5,\"page_bytes\":131072}}}",
  "{\"schema\":\"overcue-index/1\",\"tracks\":{\"101\":{\"bundle\":\"1f5473c6d6721cc2\",\"frames\":1.5,\"page_bytes\":131072}}}",
  "{\"schema\":\"overcue-index/1\",\"tracks\":{\"101\":{\"bundle\":\"1f5473c6d6721cc2\",\"frames\":10,\"page_bytes\":65536}}}",
  "{\"schema\":\"overcue-index/1\",\"tracks\":{\"101\":{\"bundle\":\"1f5473c6d6721cc2\",\"frames\":10,\"page_bytes\":131072,\"sample_rate\":48000}}}",
  "{\"schema\":\"overcue-index/1\",\"tracks\":{\"101\":{\"frames\":10,\"page_bytes\":131072}}}",
  "[1,2,3]", "{\"schema\":\"overcue-index/1\",\"tracks\":", ""};
 for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) CHECK(ls_index_find(bad[i], strlen(bad[i]), 101, &e) == -1);
 CHECK(ls_index_find(NULL, 10, 101, &e) == -1);
 /* Track number 0 and the largest. */
 const char *edge = "{\"schema\":\"overcue-index/1\",\"tracks\":{\"0\":{\"bundle\":\"aaaaaaaaaaaaaaaa\",\"frames\":4,\"page_bytes\":131072},"
                    "\"4294967295\":{\"bundle\":\"bbbbbbbbbbbbbbbb\",\"frames\":8,\"page_bytes\":131072}}}";
 CHECK(ls_index_find(edge, strlen(edge), 0, &e) == 1 && e.frames == 4);
 CHECK(ls_index_find(edge, strlen(edge), 4294967295u, &e) == 1 && e.frames == 8);
}

static void stem_files(void)
{
 uint8_t header[LS_PGZ_HEADER], entry[LS_PGZ_ENTRY];
 struct ls_pgz file;
 struct ls_page_entry page;
 /* The header of the lab's 24 s track: 71 pages, 9,225,620 bytes. */
 CHECK(unhex("4f5650475a303031000200000000004700000000008cc594", header) == 24);
 CHECK(!ls_pgz_header(header, 2306405, &file) && file.codec == 1 && file.sample_rate == 96000 && file.page_count == 71 && file.bytes == 9225620);
 CHECK(ls_pgz_header(header, 2306404, &file) == -1);
 header[7] = '2';
 CHECK(ls_pgz_header(header, 2306405, &file) == -1);
 header[7] = '4';
 CHECK(!ls_pgz_header(header, 2306405, &file) && file.codec == 4 && file.sample_rate == 44100);
 header[7] = '1'; header[9] = 1; /* another page size */
 CHECK(ls_pgz_header(header, 2306405, &file) == -1);
 header[9] = 2; header[15] = 0x46; /* one page too few */
 CHECK(ls_pgz_header(header, 2306405, &file) == -1);
 header[15] = 0x47;
 CHECK(!ls_pgz_header(header, 2306405, &file));
 /* Its first entry: offset 3432, 97,521 compressed bytes, a full page. */
 memset(entry, 0, sizeof entry);
 CHECK(ls_pgz_entry(entry, &file, 0, &page) == 0);
 put32(entry + 4, 3432); put32(entry + 8, 97521); put32(entry + 12, 131072); memset(entry + 16, 0x11, 32);
 CHECK(ls_pgz_entry(entry, &file, 0, &page) == 1 && page.offset == 3432 && page.compressed == 97521 && page.bytes == 131072 && page.sha[31] == 0x11);
 /* The last page is shorter: 9,225,620 - 70 * 131,072 = 50,580 bytes. */
 CHECK(ls_pgz_entry(entry, &file, 70, &page) == -1);
 put32(entry + 12, 50580);
 CHECK(ls_pgz_entry(entry, &file, 70, &page) == 1 && ls_pgz_entry(entry, &file, 0, &page) == -1 && ls_pgz_entry(entry, &file, 71, &page) == -1);
 put32(entry + 12, 131072);
 put32(entry + 4, 3431); /* inside the table */
 CHECK(ls_pgz_entry(entry, &file, 0, &page) == -1);
 put32(entry + 4, 3432); put32(entry + 8, 0);
 CHECK(ls_pgz_entry(entry, &file, 0, &page) == -1);
 put32(entry + 8, 262145);
 CHECK(ls_pgz_entry(entry, &file, 0, &page) == -1);
 put32(entry + 8, 262144);
 CHECK(ls_pgz_entry(entry, &file, 0, &page) == 1);
 file.codec = 3; /* FLAC pages: at most the page plus 65,536 */
 CHECK(ls_pgz_entry(entry, &file, 0, &page) == -1);
 put32(entry + 8, 196608);
 CHECK(ls_pgz_entry(entry, &file, 0, &page) == 1);
 put32(entry, 1); /* beyond what a 32-bit offset can read */
 CHECK(ls_pgz_entry(entry, &file, 0, &page) == -1);
}

static void bus_layout(void)
{
 struct ls_bus *bus = calloc(1, sizeof *bus);
 CHECK(bus && !ls_bus_header_ok(bus));
 bus->header.version = LS_BUS_VERSION; bus->header.size = sizeof *bus; bus->header.magic = LS_BUS_MAGIC;
 CHECK(ls_bus_header_ok(bus));
 struct ls_bus_wish wish = {0}, copy;
 ls_seq_write_begin(&bus->wish[1].seq);
 CHECK(!ls_seq_read(&bus->wish[1], sizeof copy, &copy));
 wish.seq = bus->wish[1].seq; wish.key = 5; bus->wish[1] = wish;
 ls_seq_write_end(&bus->wish[1].seq);
 CHECK(ls_seq_read(&bus->wish[1], sizeof copy, &copy) && copy.key == 5);
 CHECK(!ls_page_published(&bus->pages[0], 0, 33));
 bus->pages[0].bitmap[0][1] = 2;
 CHECK(ls_page_published(&bus->pages[0], 0, 33) && !ls_page_published(&bus->pages[0], 1, 33) && !ls_page_published(&bus->pages[0], 0, 32));
 CHECK(!ls_page_published(&bus->pages[0], 4, 0) && !ls_page_published(&bus->pages[0], 0, 4096));
 free(bus);
}

/* Random bytes must never be taken for a packet, an answer or an entry in a way that reads out of bounds
   (the sanitizers watch) and builders must stay inside their buffers. */
static void fuzz(unsigned rounds)
{
 uint32_t state = 0x1234567u;
 uint8_t raw[300];
 for (unsigned round = 0; round < rounds; round++) {
  size_t len = 0;
  for (size_t i = 0; i < sizeof raw; i++) { state = state * 1664525u + 1013904223u; raw[i] = (uint8_t)(state >> 24); }
  state = state * 1664525u + 1013904223u; len = (state >> 16) % sizeof raw;
  if (round & 1) memcpy(raw, "Qspt1WmJOL", 10);
  if (round & 2) raw[10] = 0xf1;
  struct ls_packet p;
  const uint8_t *body, *data;
  size_t body_len;
  uint32_t a, b;
  uint8_t handle[LS_FH_BYTES];
  struct ls_index_entry e;
  struct ls_pgz file;
  struct ls_page_entry page;
  (void)ls_parse(round & 4 ? LS_PORT_CONTROL : LS_PORT_ANNOUNCE, raw, len, &p);
  if (ls_rpc_reply(raw, len, get32(raw), &body, &body_len) == 1) {
   (void)ls_rpc_port_result(body, body_len, &a);
   (void)ls_rpc_mount_result(body, body_len, handle);
   (void)ls_rpc_lookup_result(body, body_len, handle, &a, &b);
   (void)ls_rpc_read_result(body, body_len, &data, &a);
  }
  raw[sizeof raw - 1] = 0;
  (void)ls_index_find((const char *)raw, len, 101, &e);
  if (len >= LS_PGZ_HEADER + LS_PGZ_ENTRY && !ls_pgz_header(raw, get32(raw + 20) / 4u, &file)) (void)ls_pgz_entry(raw + 24, &file, 0, &page);
 }
 checks++;
}

int main(int argc, char **argv)
{
 control_packets();
 current_contract();
 confirmations();
 rpc_messages();
 index_documents();
 stem_files();
 bus_layout();
 fuzz(argc > 1 ? (unsigned)atoi(argv[1]) : 200000u);
 if (failures) { printf("FAIL: %u of %u checks\n", failures, checks); return 1; }
 printf("PASS: %u checks\n", checks);
 return 0;
}
