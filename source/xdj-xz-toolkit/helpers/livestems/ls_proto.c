/* SPDX-License-Identifier: MIT */
#include "ls_proto.h"
#include <stdlib.h>
#include <string.h>

#define JSMN_PARENT_LINKS
#define JSMN_STATIC
#include "../../mods/audio/vendor/jsmn/jsmn.h"

static const uint8_t magic[10] = {'Q', 's', 'p', 't', '1', 'W', 'm', 'J', 'O', 'L'};

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)(v >> 32)); put32(p + 4, (uint32_t)v); }

/* ---- control packets ------------------------------------------------------------------------------ */

int ls_parse(unsigned dst_port, const uint8_t *payload, size_t len, struct ls_packet *out)
{
 memset(out, 0, sizeof *out);
 if (!payload || len < 12 || memcmp(payload, magic, 10)) return 0;
 if (dst_port == LS_PORT_ANNOUNCE) {
  if (payload[0x0a] != 0x06 || len < 0x30) return 0;
  out->kind = LS_PKT_KEEPALIVE;
  memcpy(out->name, payload + 0x0c, 20);
  out->name[20] = 0;
  for (int i = 19; i >= 0 && (out->name[i] == ' ' || out->name[i] == 0); i--) out->name[i] = 0;
  out->device = payload[0x24];
  memcpy(out->ip, payload + 0x2c, 4);
  return 1;
 }
 if (dst_port != LS_PORT_CONTROL || payload[0x0a] != 0xf1) return 0;
 switch (payload[0x0b]) {
 case LS_SUB_ANNOUNCE:
  /* Queue status: 28 bytes and 12 per entry (count at 0x0c, up to 8), as OverCue's server sends it; or 32
     with the XZ Mods extension: the provider's portmap port and two zero bytes. */
  if (len < LS_ANNOUNCE_BYTES || memcmp(payload + 0x14, "OVRC", 4)) return 0;
  /* The XZ Mods extension: 32 bytes with the count byte 0 (OverCue's own then has exactly 28), optionally followed
     by the server's queue status, 12 bytes per entry, the count from the length (proto.announce_queue). */
  if (!payload[0x0c] && len >= LS_ANNOUNCE_EXT_BYTES) {
   unsigned n = (unsigned)((len - LS_ANNOUNCE_EXT_BYTES) / LS_ANNOUNCE_ENTRY);
   if ((len - LS_ANNOUNCE_EXT_BYTES) % LS_ANNOUNCE_ENTRY || n > LS_ANNOUNCE_MAX_ENTRIES) return 0;
   out->portmap_port = (uint16_t)(payload[0x1c] << 8 | payload[0x1d]);
   if (!out->portmap_port || payload[0x1e] || payload[0x1f]) return 0;
   out->entries = (uint8_t)n;
   out->queue_status = n > 0;
   for (unsigned i = 0; i < n; i++) {
    const uint8_t *e = payload + LS_ANNOUNCE_EXT_BYTES + i * LS_ANNOUNCE_ENTRY;
    out->entry[i].receiver = e[0];
    out->entry[i].source = e[1];
    out->entry[i].slot = e[2];
    out->entry[i].state = e[3];
    out->entry[i].key = be32(e + 4);
    out->entry[i].published = (uint16_t)(e[8] << 8 | e[9]);
    out->entry[i].total = (uint16_t)(e[10] << 8 | e[11]);
   }
  } else {
   unsigned n = payload[0x0c];
   if (n > LS_ANNOUNCE_MAX_ENTRIES || len != LS_ANNOUNCE_BYTES + n * LS_ANNOUNCE_ENTRY) return 0;
   out->entries = (uint8_t)n;
   for (unsigned i = 0; i < n; i++) {
    const uint8_t *e = payload + LS_ANNOUNCE_BYTES + i * LS_ANNOUNCE_ENTRY;
    out->entry[i].receiver = e[0];
    out->entry[i].source = e[1];
    out->entry[i].slot = e[2];
    out->entry[i].state = e[3];
    out->entry[i].key = be32(e + 4);
    out->entry[i].published = (uint16_t)(e[8] << 8 | e[9]);
    out->entry[i].total = (uint16_t)(e[10] << 8 | e[11]);
   }
  }
  out->kind = LS_PKT_ANNOUNCE;
  memcpy(out->ip, payload + 0x18, 4);
  return 1;
 case LS_SUB_PROBE:
  if (len != LS_PROBE_BYTES || memcmp(payload + 0x14, "OVRD", 4)) return 0;
  out->kind = LS_PKT_PROBE;
  out->deck = payload[0x0c];
  memcpy(out->ip, payload + 0x18, 4);
  memcpy(out->nonce, payload + 0x20, 8);
  return 1;
 case LS_SUB_SERVED:
  if (len != 32 || memcmp(payload + 0x0e, "SW", 2) || memcmp(payload + 0x14, "OVRC", 4)) return 0;
  out->kind = LS_PKT_SERVED;
  out->source = payload[0x0c];
  out->slot = payload[0x0d];
  out->key = be32(payload + 0x10);
  memcpy(out->ip, payload + 0x18, 4);
  return 1;
 default:
  return 0;
 }
}

size_t ls_build_ovpc(uint8_t out[LS_OVPC_BYTES], uint8_t number, const uint8_t ip[4], uint64_t session)
{
 memset(out, 0, LS_OVPC_BYTES);
 if (number < 1 || number > 6 || !session || !ip || !(ip[0] | ip[1] | ip[2] | ip[3])) return 0;
 memcpy(out, magic, 10);
 out[0x0a] = 0xf1;
 out[0x0b] = LS_SUB_OVPC;
 out[0x0c] = number;
 out[0x0d] = LS_LIBRARY_PDB;
 out[0x0e] = 3; /* the library's slot */
 out[0x0f] = 0; /* no direct AAC source */
 memcpy(out + 0x10, ip, 4);
 memcpy(out + 0x14, "OVPC", 4);
 put64(out + 0x18, session);
 put32(out + 0x20, LS_OVPC_PROFILE);
 return LS_OVPC_BYTES;
}

size_t ls_build_request(uint8_t out[LS_REQUEST_BYTES], uint8_t source, uint8_t slot, uint32_t key, uint8_t deck,
                        uint8_t action, uint16_t page)
{
 memset(out, 0, LS_REQUEST_BYTES);
 memcpy(out, magic, 10);
 out[0x0a] = 0xf1;
 out[0x0b] = LS_SUB_REQUEST;
 out[0x0c] = source;
 out[0x0d] = slot;
 out[0x0e] = 'S';
 out[0x0f] = 'W';
 put32(out + 0x10, key);
 memcpy(out + 0x14, "OVRC", 4);
 out[0x18] = deck;
 out[0x19] = action;
 out[0x1a] = (uint8_t)(page >> 8);
 out[0x1b] = (uint8_t)page;
 return LS_REQUEST_BYTES;
}

static int bundle_ok(const char *b)
{
 if (strlen(b) != 16) return 0;
 for (unsigned i = 0; i < 16; i++)
  if (!((b[i] >= '0' && b[i] <= '9') || (b[i] >= 'a' && b[i] <= 'f'))) return 0;
 return 1;
}

size_t ls_build_confirm(uint8_t out[LS_CONFIRM_BYTES], const struct ls_confirm *c)
{
 memset(out, 0, LS_CONFIRM_BYTES);
 memcpy(out, magic, 10);
 out[0x0a] = 0xf1;
 out[0x0b] = LS_SUB_CONFIRM;
 out[0x0c] = c->deck;
 memcpy(out + 0x14, "OVRD", 4);
 memcpy(out + 0x20, c->nonce, 8);
 put64(out + 0x28, c->run ? c->run : 1);
 put64(out + 0x40, c->sequence ? c->sequence : 1);
 out[0x50] = 0x05; /* valid for 1500 ms */
 out[0x51] = 0xdc;
 put64(out + 0x48, c->clock_ms);
 put32(out + 0x60, 0xffffffffu); /* playhead page unknown */
 uint32_t flags = 0;
 int loaded = c->source && c->source <= 6 && c->key && c->load;
 if (loaded) {
  flags |= LS_FLAG_LOADED;
  out[0x0d] = c->source;
  out[0x0e] = c->slot;
  out[0x0f] = c->library <= 2 ? c->library : 0;
  put32(out + 0x10, c->key);
  put64(out + 0x30, c->load);
  put32(out + 0x60, c->playhead_page);
 }
 if (loaded && c->bind && c->total && bundle_ok(c->bundle)) {
  uint32_t required = c->required, resident = c->resident > required ? required : c->resident;
  flags |= LS_FLAG_BOUND;
  put64(out + 0x38, c->bind);
  put32(out + 0x54, c->total);
  put32(out + 0x58, required);
  put32(out + 0x5c, resident);
  memcpy(out + 0x68, c->bundle, 16);
  if (required && resident == required) flags |= LS_FLAG_ALL_RESIDENT;
  if (c->waves) flags |= LS_FLAG_WAVEFORMS;
 }
 put32(out + 0x1c, flags);
 return LS_CONFIRM_BYTES;
}

/* ---- RPC ---------------------------------------------------------------------------------------------- */

static size_t call_head(uint8_t *out, size_t cap, uint32_t xid, uint32_t program, uint32_t version, uint32_t procedure)
{
 if (cap < 40) return 0;
 put32(out, xid);
 put32(out + 4, 0);  /* call */
 put32(out + 8, 2);  /* RPC version */
 put32(out + 12, program);
 put32(out + 16, version);
 put32(out + 20, procedure);
 memset(out + 24, 0, 16); /* no credentials, no verifier */
 return 40;
}

/* An ASCII name as XDR opaque in UTF-16LE. */
static size_t wide_name(uint8_t *out, size_t cap, const char *name)
{
 size_t n = strlen(name), bytes = n * 2, padded = (bytes + 3u) & ~(size_t)3u;
 if (cap < 4 + padded) return 0;
 put32(out, (uint32_t)bytes);
 memset(out + 4, 0, padded);
 for (size_t i = 0; i < n; i++) out[4 + i * 2] = (uint8_t)name[i];
 return 4 + padded;
}

size_t ls_rpc_getport(uint8_t *out, size_t cap, uint32_t xid, uint32_t program, uint32_t version)
{
 size_t n = call_head(out, cap, xid, LS_PROG_PORTMAP, 2, 3);
 if (!n || cap < n + 16) return 0;
 put32(out + n, program);
 put32(out + n + 4, version);
 put32(out + n + 8, 17); /* UDP */
 put32(out + n + 12, 0);
 return n + 16;
}

size_t ls_rpc_mount(uint8_t *out, size_t cap, uint32_t xid, const char *path)
{
 size_t n = call_head(out, cap, xid, LS_PROG_MOUNT, 1, 1);
 if (!n) return 0;
 size_t name = wide_name(out + n, cap - n, path);
 return name ? n + name : 0;
}

size_t ls_rpc_lookup(uint8_t *out, size_t cap, uint32_t xid, const uint8_t dir[LS_FH_BYTES], const char *name)
{
 size_t n = call_head(out, cap, xid, LS_PROG_NFS, 2, 4);
 if (!n || cap < n + LS_FH_BYTES) return 0;
 memcpy(out + n, dir, LS_FH_BYTES);
 n += LS_FH_BYTES;
 size_t wide = wide_name(out + n, cap - n, name);
 return wide ? n + wide : 0;
}

size_t ls_rpc_read(uint8_t *out, size_t cap, uint32_t xid, const uint8_t file[LS_FH_BYTES], uint32_t offset, uint32_t count)
{
 size_t n = call_head(out, cap, xid, LS_PROG_NFS, 2, 6);
 if (!n || cap < n + LS_FH_BYTES + 12) return 0;
 memcpy(out + n, file, LS_FH_BYTES);
 n += LS_FH_BYTES;
 put32(out + n, offset);
 put32(out + n + 4, count);
 put32(out + n + 8, 0);
 return n + 12;
}

int ls_rpc_reply(const uint8_t *data, size_t len, uint32_t xid, const uint8_t **body, size_t *body_len)
{
 if (!data || len < 12 || be32(data) != xid || be32(data + 4) != 1) return 0;
 if (be32(data + 8) != 0 || len < 24) return -1; /* denied */
 uint32_t verifier = be32(data + 16);
 size_t at = 20 + (((size_t)verifier + 3u) & ~(size_t)3u);
 if (verifier > 400 || len < at + 4 || be32(data + at) != 0) return -1; /* not SUCCESS */
 *body = data + at + 4;
 *body_len = len - at - 4;
 return 1;
}

int ls_rpc_port_result(const uint8_t *body, size_t len, uint32_t *port)
{
 if (len < 4) return -1;
 *port = be32(body);
 return *port && *port < 65536 ? 0 : 1;
}

int ls_rpc_mount_result(const uint8_t *body, size_t len, uint8_t handle[LS_FH_BYTES])
{
 if (len < 4) return -1;
 uint32_t status = be32(body);
 if (status) return (int)(status & 0x7fffffffu);
 if (len < 4 + LS_FH_BYTES) return -1;
 memcpy(handle, body + 4, LS_FH_BYTES);
 return 0;
}

int ls_rpc_lookup_result(const uint8_t *body, size_t len, uint8_t handle[LS_FH_BYTES], uint32_t *type, uint32_t *size)
{
 if (len < 4) return -1;
 uint32_t status = be32(body);
 if (status) return (int)(status & 0x7fffffffu);
 if (len < 4 + LS_FH_BYTES + 68) return -1;
 memcpy(handle, body + 4, LS_FH_BYTES);
 const uint8_t *attributes = body + 4 + LS_FH_BYTES;
 if (type) *type = be32(attributes);
 if (size) *size = be32(attributes + 20);
 return 0;
}

int ls_rpc_read_result(const uint8_t *body, size_t len, const uint8_t **data, uint32_t *count)
{
 if (len < 4) return -1;
 uint32_t status = be32(body);
 if (status) return (int)(status & 0x7fffffffu);
 if (len < 4 + 68 + 4) return -1;
 uint32_t n = be32(body + 72);
 if (n > len - 76) return -1;
 *data = body + 76;
 *count = n;
 return 0;
}

/* ---- index ------------------------------------------------------------------------------------------------ */

struct doc {
 const char *text;
 jsmntok_t *token;
 int count;
};

static int token_is(const struct doc *d, int t, const char *text)
{
 size_t n = strlen(text);
 return t >= 0 && t < d->count && d->token[t].type == JSMN_STRING && (size_t)(d->token[t].end - d->token[t].start) == n &&
        !memcmp(d->text + d->token[t].start, text, n);
}

static int skip(const struct doc *d, int t)
{
 int end = d->token[t].end;
 while (++t < d->count && d->token[t].start < end) {}
 return t;
}

static int member(const struct doc *d, int object, const char *name)
{
 if (object < 0 || object >= d->count || d->token[object].type != JSMN_OBJECT) return -1;
 for (int t = object + 1; t < d->count && d->token[t].start < d->token[object].end;) {
  int value = t + 1;
  if (value >= d->count) return -1;
  if (token_is(d, t, name)) return value;
  t = skip(d, value);
 }
 return -1;
}

/* A whole non-negative number without sign, fraction or exponent. */
static int whole(const struct doc *d, int t, uint64_t *out)
{
 if (t < 0 || t >= d->count || d->token[t].type != JSMN_PRIMITIVE) return 0;
 uint64_t value = 0;
 int n = d->token[t].end - d->token[t].start;
 if (n < 1 || n > 18) return 0;
 for (int i = 0; i < n; i++) {
  char c = d->text[d->token[t].start + i];
  if (c < '0' || c > '9') return 0;
  value = value * 10 + (uint64_t)(c - '0');
 }
 *out = value;
 return 1;
}

int ls_index_find(const char *json, size_t len, uint32_t key, struct ls_index_entry *out)
{
 static const char *const maps[] = {"tracks", "tracks_onelibrary"};
 enum { TOKENS = 2048 };
 memset(out, 0, sizeof *out);
 if (!json || len < 2 || len > 1024 * 1024) return -1;
 jsmntok_t *token = malloc(sizeof(jsmntok_t) * TOKENS);
 if (!token) return -1;
 jsmn_parser parser;
 jsmn_init(&parser);
 struct doc d = {json, token, jsmn_parse(&parser, json, len, token, TOKENS)};
 int result = -1;
 if (d.count < 1 || token[0].type != JSMN_OBJECT || !token_is(&d, member(&d, 0, "schema"), "overcue-index/1")) goto done;
 char name[12];
 int digits = 0;
 for (uint32_t k = key; k || !digits; k /= 10) digits++;
 name[digits] = 0;
 for (uint32_t k = key, i = (uint32_t)digits; i--; k /= 10) name[i] = (char)('0' + k % 10);
 result = 0;
 for (unsigned m = 0; m < 2 && !result; m++) {
  int entry = member(&d, member(&d, 0, maps[m]), name);
  if (entry < 0) continue;
  uint64_t frames = 0, page_bytes = 0, rate = 0, progressive = 0;
  int bundle = member(&d, entry, "bundle");
  result = -1;
  if (bundle < 0 || d.token[bundle].type != JSMN_STRING || d.token[bundle].end - d.token[bundle].start != 16) break;
  memcpy(out->bundle, json + d.token[bundle].start, 16);
  out->bundle[16] = 0;
  if (!bundle_ok(out->bundle)) break;
  if (!whole(&d, member(&d, entry, "frames"), &frames) || !frames) break;
  if (!whole(&d, member(&d, entry, "page_bytes"), &page_bytes) || page_bytes != 131072) break;
  int rate_at = member(&d, entry, "sample_rate");
  if (rate_at >= 0 && (!whole(&d, rate_at, &rate) || (rate != 96000 && rate != 44100))) break;
  int progressive_at = member(&d, entry, "progressive");
  if (progressive_at >= 0 && !whole(&d, progressive_at, &progressive)) break;
  out->frames = frames;
  out->page_bytes = (uint32_t)page_bytes;
  out->sample_rate = (uint32_t)rate;
  out->progressive = progressive != 0;
  result = 1;
 }
done:
 free(token);
 return result;
}

/* ---- paged stem file ---------------------------------------------------------------------------------------- */

int ls_pgz_header(const uint8_t raw[LS_PGZ_HEADER], uint64_t frames, struct ls_pgz *out)
{
 memset(out, 0, sizeof *out);
 if (!memcmp(raw, "OVPGZ001", 8)) out->codec = 1;
 else if (!memcmp(raw, "OVPGZ003", 8)) out->codec = 3;
 else if (!memcmp(raw, "OVPGZ004", 8)) out->codec = 4;
 else return -1;
 if (be32(raw + 8) != 131072) return -1;
 out->sample_rate = out->codec == 4 ? 44100u : 96000u;
 out->page_count = be32(raw + 12);
 out->bytes = be64(raw + 16);
 if (!frames || out->bytes != frames * 4 || !out->page_count || out->page_count > 4096 ||
     out->page_count != (out->bytes + 131071u) / 131072u)
  return -1;
 return 0;
}

int ls_pgz_entry(const uint8_t raw[LS_PGZ_ENTRY], const struct ls_pgz *file, uint32_t index, struct ls_page_entry *out)
{
 int empty = 1;
 for (unsigned i = 0; i < LS_PGZ_ENTRY; i++) empty &= !raw[i];
 memset(out, 0, sizeof *out);
 if (empty) return 0;
 if (index >= file->page_count) return -1;
 out->offset = be64(raw);
 out->compressed = be32(raw + 8);
 out->bytes = be32(raw + 12);
 memcpy(out->sha, raw + 16, 32);
 uint64_t table_end = LS_PGZ_HEADER + (uint64_t)file->page_count * LS_PGZ_ENTRY;
 uint32_t expected = index + 1 < file->page_count ? 131072u : (uint32_t)(file->bytes - (uint64_t)index * 131072u);
 uint32_t limit = file->codec >= 3 ? out->bytes + 65536u : 262144u;
 if (out->offset < table_end || out->offset > UINT64_C(0xffffffff) - out->compressed || !out->compressed ||
     out->compressed > limit || out->bytes != expected || out->bytes % 4)
  return -1;
 return 1;
}
