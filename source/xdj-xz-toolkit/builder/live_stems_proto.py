# SPDX-License-Identifier: MIT
"""Live stems wire formats: the control packets on the Link status port, ONC RPC messages for the
portmap, mount and NFS version 2 services, and the paged stem file. Pure functions and small classes,
no sockets. The layouts are the ones written down in live-stems/PROTOCOL.md."""
from __future__ import annotations

import hashlib
import socket
import struct
import zlib
from dataclasses import dataclass, field

MAGIC = b"Qspt1WmJOL"
PORT_ANNOUNCE = 50000
PORT_CONTROL = 50002
PORT_PORTMAP = 111
PORT_MOUNT = 20048
PORT_NFS = 2049

SUB_SERVED = 0x04
SUB_ANNOUNCE = 0x05
SUB_REQUEST = 0x06
SUB_PROBE = 0x08
SUB_CONFIRM = 0x09

ACTION_ASK = 1
ACTION_PAGE = 2
ACTION_CANCEL = 3

FLAG_LOADED = 1
FLAG_BOUND = 2
FLAG_ALL_RESIDENT = 0x20

PAGE_BYTES = 131072
MAX_PAGES = 4096
ROLES = ("drums", "harmonics", "vocal", "full-mix")
ROLE_FILES = tuple(f"stems-sidecar-{role}.s16le.pgz" for role in ROLES)

PROG_PORTMAP, PROG_MOUNT, PROG_NFS = 100000, 100005, 100003
NFS_OK, NFSERR_NOENT, NFSERR_IO, NFSERR_NOTDIR, NFSERR_STALE = 0, 2, 5, 20, 70
NFREG, NFDIR = 1, 2


# ---- control packets ---------------------------------------------------------------------------


def keepalive(name: str, device: int, mac: bytes, ip: bytes) -> bytes:
    """A Link keep-alive (type 06, 54 bytes) for a device that is not a player."""
    text = name.encode("ascii")[:20].ljust(20, b"\0")
    packet = (MAGIC + bytes([0x06, 0x00]) + text + bytes([0x01, 0x02]) + struct.pack(">H", 0x36)
              + bytes([device, 0x02]) + mac[:6].ljust(6, b"\0") + ip + bytes([0x01, 0x00, 0x00, 0x00, 0x02, 0x00]))
    assert len(packet) == 0x36
    return packet


def announce(ip: bytes, portmap_port: int = 0) -> bytes:
    """The provider's announcement. 28 bytes as OverCue's server sends it; with a portmap port, the XZ Mods
    extension: that port and two zero bytes, for a provider that does not own port 111 on its PC."""
    packet = MAGIC + bytes([0xF1, SUB_ANNOUNCE, 0x00, 0x07]) + b"SW" + struct.pack(">I", 1) + b"OVRC" + ip
    return packet + struct.pack(">HH", portmap_port, 0) if portmap_port else packet


QUEUE_PROCESSING, QUEUE_QUEUED, QUEUE_READY, QUEUE_FAILED, QUEUE_READING = 1, 2, 4, 5, 6
QUEUE_MAX = 8


def announce_queue(ip: bytes, portmap_port: int, entries) -> bytes:
    """The XZ Mods extension's queue status: the 32-byte announcement with the portmap port, then 12 bytes per job as
    OverCue's queue status carries them (receiver, source, slot, state, key, published and total pages). States as
    OverCue's (1 processing, 2 queued, 4 ready) plus 5 failed and 6 reading the track. Sent beside the plain 32-byte
    announcement, never in its place: a helper from before this packet drops it by its length and keeps hearing the
    server."""
    entries = list(entries)[:QUEUE_MAX]
    packet = announce(ip, portmap_port)
    for receiver, source, slot, state, key, published, total in entries:
        packet += struct.pack(">BBBBIHH", receiver, source, slot, state, key, min(published, 0xFFFF), min(total, 0xFFFF))
    return packet


def probe(deck: int, ip: bytes, nonce: bytes) -> bytes:
    packet = bytearray(40)
    packet[0:10] = MAGIC
    packet[0x0A] = 0xF1
    packet[0x0B] = SUB_PROBE
    packet[0x0C] = deck
    packet[0x14:0x18] = b"OVRD"
    packet[0x18:0x1C] = ip
    packet[0x20:0x28] = nonce
    return bytes(packet)


def served(source: int, slot: int, key: int, ip: bytes) -> bytes:
    return (MAGIC + bytes([0xF1, SUB_SERVED, source, slot]) + b"SW" + struct.pack(">I", key) + b"OVRC" + ip
            + bytes(4))


@dataclass
class Request:
    source: int
    slot: int
    key: int
    deck: int
    action: int
    page: int


def parse_request(data: bytes) -> Request | None:
    if (len(data) != 32 or data[:10] != MAGIC or data[0x0A] != 0xF1 or data[0x0B] != SUB_REQUEST
            or data[0x0E:0x10] != b"SW" or data[0x14:0x18] != b"OVRC"):
        return None
    deck, action = data[0x18], data[0x19]
    if not 1 <= deck <= 6 or not 1 <= action <= 3:
        return None
    return Request(data[0x0C], data[0x0D], struct.unpack_from(">I", data, 0x10)[0], deck, action,
                   struct.unpack_from(">H", data, 0x1A)[0])


def parse_ovpc(data: bytes, sender: str) -> dict | None:
    """OVPC version 1 under the rules OverCue's reference parser applies (overcue-stems-format 3bd06254)."""
    if len(data) != 48 or data[:12] != MAGIC + bytes([0xF1, 0x01]) or data[20:24] != b"OVPC":
        return None
    number, library, slot, flags = data[12:16]
    session, profile = struct.unpack_from(">QI", data, 24)
    if not 1 <= number <= 6 or library not in (0, 1) or slot != (3 if library else 0) or flags & ~1:
        return None
    if data[16:20] != socket.inet_aton(sender) or data[16:20] == bytes(4):
        return None
    if not session or profile != 1 or data[36:] != bytes(12):
        return None
    return {"number": number, "library": library, "slot": slot, "direct_aac": bool(flags & 1), "session": session}


def build_request(source: int, slot: int, key: int, deck: int, action: int = ACTION_ASK, page: int = 0) -> bytes:
    packet = bytearray(32)
    packet[0:10] = MAGIC
    packet[0x0A] = 0xF1
    packet[0x0B] = SUB_REQUEST
    packet[0x0C] = source
    packet[0x0D] = slot
    packet[0x0E:0x10] = b"SW"
    struct.pack_into(">I", packet, 0x10, key)
    packet[0x14:0x18] = b"OVRC"
    packet[0x18] = deck
    packet[0x19] = action
    struct.pack_into(">H", packet, 0x1A, page)
    return bytes(packet)


@dataclass
class Confirmation:
    deck: int
    source: int
    key: int
    flags: int
    nonce: bytes
    run: int
    load: int
    bind: int
    sequence: int
    valid_ms: int
    total: int
    required: int
    resident: int
    bundle: str


def parse_confirmation(data: bytes) -> Confirmation | None:
    """The checks a provider applies to a confirmation (PROTOCOL.md), minus the nonce and time."""
    if (len(data) != 128 or data[:10] != MAGIC or data[0x0A] != 0xF1 or data[0x0B] != SUB_CONFIRM
            or data[0x14:0x18] != b"OVRD"):
        return None
    deck, source = data[0x0C], data[0x0D]
    key, = struct.unpack_from(">I", data, 0x10)
    flags, = struct.unpack_from(">I", data, 0x1C)
    run, load, bind, sequence = struct.unpack_from(">QQQQ", data, 0x28)
    valid_ms, = struct.unpack_from(">H", data, 0x50)
    total, required, resident = struct.unpack_from(">III", data, 0x54)
    raw_bundle = data[0x68:0x78]
    bundle = "" if raw_bundle == bytes(16) else raw_bundle.decode("ascii", "replace")
    if not 1 <= deck <= 6 or source > 6 or flags > 0x7F or not run or not sequence or not 1 <= valid_ms <= 1500:
        return None
    if bundle and not is_bundle(bundle):
        return None
    if flags & FLAG_LOADED:
        if not source or not key or not load:
            return None
    elif flags & ~0x41:
        return None
    if flags & FLAG_BOUND:
        if not bind or not bundle or not total:
            return None
    elif flags & 0x3C:
        return None
    if resident > required:
        return None
    if flags & FLAG_ALL_RESIDENT and (not required or resident != required):
        return None
    return Confirmation(deck, source, key, flags, bytes(data[0x20:0x28]), run, load, bind, sequence, valid_ms,
                        total, required, resident, bundle)


def build_confirmation(deck: int, nonce: bytes, run: int, sequence: int, source: int = 0, key: int = 0, load: int = 0,
                       bundle: str = "", bind: int = 0, total: int = 0, required: int = 0, resident: int = 0,
                       valid_ms: int = 1500) -> bytes:
    """A deck's answer to a probe, with the flags whose rules are known: 1 a track is loaded, 2 a stream is bound
    to the bundle, 0x20 every page it needs is in RAM. (The XZ's helper builds the same packet in C.)"""
    packet = bytearray(128)
    packet[0:10] = MAGIC
    packet[0x0A], packet[0x0B], packet[0x0C] = 0xF1, SUB_CONFIRM, deck
    packet[0x14:0x18] = b"OVRD"
    packet[0x20:0x28] = nonce
    flags = 0
    if source and key and load:
        flags |= FLAG_LOADED
        packet[0x0D] = source
        struct.pack_into(">I", packet, 0x10, key)
        if bundle and bind and total:
            flags |= FLAG_BOUND
            packet[0x68:0x78] = bundle.encode("ascii")
            resident = min(resident, required)
            struct.pack_into(">III", packet, 0x54, total, required, resident)
            if required and resident == required:
                flags |= FLAG_ALL_RESIDENT
    struct.pack_into(">I", packet, 0x1C, flags)
    struct.pack_into(">QQQQ", packet, 0x28, run, load if flags & FLAG_LOADED else 0, bind if flags & FLAG_BOUND else 0, sequence)
    struct.pack_into(">H", packet, 0x50, valid_ms)
    return bytes(packet)


def is_bundle(text: str) -> bool:
    return len(text) == 16 and all(c in "0123456789abcdef" for c in text)


@dataclass
class KeepAlive:
    name: str
    device: int
    ip: bytes


def parse_keepalive(data: bytes) -> KeepAlive | None:
    if len(data) < 0x30 or data[:10] != MAGIC or data[0x0A] != 0x06:
        return None
    return KeepAlive(data[0x0C:0x20].rstrip(b"\0 ").decode("ascii", "replace"), data[0x24], bytes(data[0x2C:0x30]))


# ---- XDR and RPC -------------------------------------------------------------------------------


def xdr_opaque(data: bytes) -> bytes:
    return struct.pack(">I", len(data)) + data + b"\0" * (-len(data) % 4)


class Reader:
    def __init__(self, data: bytes, at: int = 0):
        self.data, self.at = data, at

    def u32(self) -> int:
        value, = struct.unpack_from(">I", self.data, self.at)
        self.at += 4
        return value

    def fixed(self, count: int) -> bytes:
        if self.at + count > len(self.data):
            raise struct.error("short")
        value = self.data[self.at:self.at + count]
        self.at += count + (-count % 4)
        return value

    def opaque(self, limit: int = 4096) -> bytes:
        count = self.u32()
        if count > limit:
            raise struct.error("long")
        return self.fixed(count)

    def rest(self) -> bytes:
        return self.data[self.at:]


def name_text(raw: bytes) -> str:
    """File names on the Link are UTF-16LE; plain bytes are accepted too."""
    if raw and len(raw) % 2 == 0 and all(b == 0 for b in raw[1::2]):
        return raw.decode("utf-16-le", "replace")
    return raw.decode("utf-8", "replace")


def rpc_call(xid: int, program: int, version: int, procedure: int, args: bytes = b"") -> bytes:
    return struct.pack(">IIIIII", xid, 0, 2, program, version, procedure) + bytes(16) + args


def rpc_accept(xid: int, body: bytes = b"", accept_status: int = 0) -> bytes:
    return struct.pack(">IIIIII", xid, 1, 0, 0, 0, accept_status) + body


@dataclass
class Call:
    xid: int
    program: int
    version: int
    procedure: int
    args: Reader


def parse_call(data: bytes) -> Call | None:
    try:
        r = Reader(data)
        xid, kind, rpc_version, program, version, procedure = (r.u32() for _ in range(6))
        if kind != 0 or rpc_version != 2:
            return None
        r.u32()
        r.opaque(400)
        r.u32()
        r.opaque(400)
        return Call(xid, program, version, procedure, r)
    except struct.error:
        return None


def parse_reply(data: bytes, xid: int) -> Reader | None:
    """The results of an accepted reply to xid; None when it is another message; RuntimeError when refused."""
    try:
        r = Reader(data)
        if r.u32() != xid or r.u32() != 1:
            return None
        if r.u32() != 0:
            raise RuntimeError("rpc call denied")
        r.u32()
        r.opaque(400)
        if r.u32() != 0:
            raise RuntimeError("rpc call not accepted")
        return r
    except struct.error:
        return None


def fattr(kind: int, size: int, file_id: int, mode: int | None = None) -> bytes:
    if mode is None:
        mode = 0o040555 if kind == NFDIR else 0o100444
    return struct.pack(">17I", kind, mode, 1, 0, 0, size & 0xFFFFFFFF, 8192, 0, (size + 8191) // 8192, 1, file_id,
                       0, 0, 0, 0, 0, 0)


# ---- paged stem files --------------------------------------------------------------------------


def pgz_header(codec: int, total_bytes: int) -> bytes:
    pages = (total_bytes + PAGE_BYTES - 1) // PAGE_BYTES
    return b"OVPGZ00" + str(codec).encode() + struct.pack(">IIQ", PAGE_BYTES, pages, total_bytes)


@dataclass
class Pgz:
    codec: int
    page_count: int
    total_bytes: int

    @property
    def sample_rate(self) -> int:
        return 44100 if self.codec == 4 else 96000

    @property
    def table_end(self) -> int:
        return 24 + 48 * self.page_count


def parse_pgz_header(header: bytes) -> Pgz:
    if len(header) < 24 or header[:7] != b"OVPGZ00" or header[7:8] not in (b"1", b"3", b"4"):
        raise ValueError("not a paged stem file")
    page_bytes, pages, total = struct.unpack_from(">IIQ", header, 8)
    if page_bytes != PAGE_BYTES or not pages or pages > MAX_PAGES or pages != (total + PAGE_BYTES - 1) // PAGE_BYTES:
        raise ValueError("paged stem file header is inconsistent")
    return Pgz(int(header[7:8]), pages, total)


def table_entry(offset: int, compressed: int, expanded: int, sha: bytes) -> bytes:
    return struct.pack(">QII", offset, compressed, expanded) + sha


class ProgressiveFile:
    """One stem file that fills while it is being read: header, a table whose entries are zero until
    their page is published, then the published pages in the order they arrived."""

    def __init__(self, codec: int, total_bytes: int):
        self.pgz = parse_pgz_header(pgz_header(codec, total_bytes))
        self.head = bytearray(pgz_header(codec, total_bytes) + bytes(48 * self.pgz.page_count))
        self.payload = bytearray()
        self.published = [False] * self.pgz.page_count

    @property
    def size(self) -> int:
        return len(self.head) + len(self.payload)

    @property
    def complete(self) -> bool:
        return all(self.published)

    def expanded_bytes(self, page: int) -> int:
        last = self.pgz.page_count - 1
        return PAGE_BYTES if page < last else self.pgz.total_bytes - last * PAGE_BYTES

    def publish(self, page: int, compressed: bytes, sha: bytes) -> None:
        """Data first, then the table entry: a reader that sees the entry can read the page."""
        if self.published[page]:
            return
        offset = self.size
        self.payload += compressed
        entry = table_entry(offset, len(compressed), self.expanded_bytes(page), sha)
        self.head[24 + 48 * page:24 + 48 * (page + 1)] = entry
        self.published[page] = True

    def publish_pcm(self, page: int, pcm: bytes) -> None:
        """Publishes a page of 16-bit little-endian stereo samples as a zlib page (codec 1)."""
        if len(pcm) != self.expanded_bytes(page):
            raise ValueError("page has the wrong length")
        self.publish(page, zlib.compress(pcm, 6), hashlib.sha256(pcm).digest())

    def read(self, offset: int, count: int) -> bytes:
        head = len(self.head)
        if offset < head:
            chunk = bytes(self.head[offset:offset + count])
            if len(chunk) < count:
                chunk += bytes(self.payload[:count - len(chunk)])
            return chunk
        return bytes(self.payload[offset - head:offset - head + count])


def split_pgz(data: bytes) -> tuple[Pgz, list[tuple[bytes, bytes]]]:
    """A finished stem file as (header values, [(compressed page, sha256 of its samples)])."""
    pgz = parse_pgz_header(data)
    pages = []
    for index in range(pgz.page_count):
        offset, compressed, _expanded = struct.unpack_from(">QII", data, 24 + 48 * index)
        sha = data[24 + 48 * index + 16:24 + 48 * index + 48]
        pages.append((data[offset:offset + compressed], sha))
    return pgz, pages


@dataclass
class Bank:
    """The four stem files of one track."""
    bundle: str
    frames: int
    codec: int
    files: list[ProgressiveFile] = field(default_factory=list)

    @classmethod
    def empty(cls, bundle: str, frames: int, codec: int) -> "Bank":
        if not is_bundle(bundle):
            raise ValueError("bundle name must be 16 lowercase hex characters")
        return cls(bundle, frames, codec, [ProgressiveFile(codec, frames * 4) for _ in ROLES])

    @property
    def sample_rate(self) -> int:
        return self.files[0].pgz.sample_rate

    @property
    def page_count(self) -> int:
        return self.files[0].pgz.page_count

    @property
    def complete(self) -> bool:
        return all(f.complete for f in self.files)

    def index_entry(self) -> dict:
        entry = {"bundle": self.bundle, "frames": self.frames, "three_part": 2, "progressive": 1,
                 "page_bytes": PAGE_BYTES}
        if self.sample_rate != 96000:
            entry["sample_rate"] = self.sample_rate
        return entry
