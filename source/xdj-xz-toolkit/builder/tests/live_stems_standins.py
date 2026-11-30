# SPDX-License-Identifier: MIT
"""Stand-ins for the live stems tests, loopback only.

StandInUnit   a unit's file services over a folder: portmap, mount and NFS version 2 (LOOKUP, GETATTR, READ),
              with names and the mount path in UTF-16LE as players send them.
StandInHelper the XZ's side of live-stems/PROTOCOL.md as the unit's helper speaks it, for both decks: it hears
              the provider, answers its probes, asks for a track and reads the stems back.
"""
from __future__ import annotations

import json
import os
import select
import socket
import struct
import threading
import time
import wave
from pathlib import Path

from builder import live_stems_nfs as nfs
from builder import live_stems_proto as proto

LOOP = "127.0.0.1"


class StandInUnit:
    def __init__(self, root: Path, ip: str = LOOP, exports=("/C/",)):
        self.root, self.ip, self.exports = Path(root), ip, tuple(exports)
        self.socks = {}
        for kind in ("portmap", "mount", "nfs"):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.bind((ip, 0))
            s.setblocking(False)
            self.socks[kind] = s
        self.portmap_port = self.socks["portmap"].getsockname()[1]
        self.paths = [self.root]
        self.reads = {}        # path relative to the root -> bytes read
        self.mounts = []
        self.silent = False    # True: no call is answered
        # Faults as the stock file service shows them (network stream, 2026-11-26): every `stale_every_s` of reading,
        # every file handle given out so far goes stale (NFS 70), and for `noent_s` after that a LOOKUP of a file
        # answers NOENT though the file is there. `noent_burst(seconds)` answers NOENT for files at once.
        self.stale_every_s = 0.0
        self.noent_s = 0.0
        self.stale_events = self.noent_answers = self.stale_answers = 0
        self._next_stale = 0.0
        self._noent_until = 0.0
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def close(self) -> None:
        self._stop.set()
        self._thread.join(timeout=3)
        for s in self.socks.values():
            s.close()

    def faults(self, stale_per_minute: float, noent_s: float = 0.0) -> None:
        self.stale_every_s = 60.0 / stale_per_minute if stale_per_minute else 0.0
        self.noent_s = noent_s
        self._next_stale = time.monotonic() + self.stale_every_s / 2

    def noent_burst(self, seconds: float) -> None:
        self._noent_until = time.monotonic() + seconds

    def _stale_now(self) -> None:
        """Every file handle given out so far is stale from now on (its entry dropped, as stock drops file entries);
        a new lookup gives a new handle."""
        for index, path in enumerate(self.paths):
            if path is not None and path.is_file():
                self.paths[index] = None
        self.stale_events += 1
        self._noent_until = max(self._noent_until, time.monotonic() + self.noent_s)

    def read_bytes(self, name: str) -> int:
        return sum(count for path, count in self.reads.items() if path.endswith(name))

    def _handle(self, path: Path) -> bytes:
        if path not in self.paths:
            self.paths.append(path)
        return struct.pack(">4sI", b"UNIT", self.paths.index(path)) + bytes(24)

    def _path(self, handle: bytes):
        if len(handle) != 32 or handle[:4] != b"UNIT":
            return None
        index, = struct.unpack_from(">I", handle, 4)
        return self.paths[index] if index < len(self.paths) else None

    @staticmethod
    def _attributes(path: Path) -> bytes:
        st = path.stat()
        kind = proto.NFDIR if path.is_dir() else proto.NFREG
        mode = 0o040555 if kind == proto.NFDIR else 0o100444
        return struct.pack(">17I", kind, mode, 1, 0, 0, st.st_size & 0xFFFFFFFF, 8192, 0, (st.st_size + 8191) // 8192, 1,
                           abs(hash(str(path))) & 0x7FFFFFFF, 0, 0, int(st.st_mtime), 0, 0, 0)

    def _run(self) -> None:
        socks = list(self.socks.values())
        while not self._stop.is_set():
            ready, _, _ = select.select(socks, [], [], 0.05)
            for s in ready:
                try:
                    data, source = s.recvfrom(65536)
                except (BlockingIOError, ConnectionResetError, OSError):
                    continue
                kind = next(k for k, v in self.socks.items() if v is s)
                call = proto.parse_call(data)
                if not call or self.silent:
                    continue
                try:
                    reply = self._answer(kind, call)
                except (struct.error, OSError, ValueError):
                    reply = proto.rpc_accept(call.xid, accept_status=4)
                s.sendto(reply, source)

    def _answer(self, kind, call) -> bytes:
        a = call.args
        if kind == "portmap":
            program = a.u32()
            port = {proto.PROG_MOUNT: self.socks["mount"].getsockname()[1], proto.PROG_NFS: self.socks["nfs"].getsockname()[1]}.get(program, 0)
            return proto.rpc_accept(call.xid, struct.pack(">I", port))
        if kind == "mount":
            path = a.opaque().decode("utf-16-le", "replace")
            self.mounts.append(path)
            if path not in self.exports:
                return proto.rpc_accept(call.xid, struct.pack(">I", 2))
            return proto.rpc_accept(call.xid, struct.pack(">I", 0) + self._handle(self.root))
        if call.procedure == 4:   # LOOKUP
            directory = self._path(a.fixed(32))
            name = a.opaque().decode("utf-16-le", "replace")
            target = directory / name if directory else None
            if not target or "/" in name or "\\" in name or name in (".", "..") or not target.exists():
                return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFSERR_NOENT))
            if target.is_file() and time.monotonic() < self._noent_until:
                self.noent_answers += 1
                return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFSERR_NOENT))
            return proto.rpc_accept(call.xid, struct.pack(">I", 0) + self._handle(target) + self._attributes(target))
        if call.procedure == 1:   # GETATTR
            path = self._path(a.fixed(32))
            if not path:
                return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFSERR_STALE))
            return proto.rpc_accept(call.xid, struct.pack(">I", 0) + self._attributes(path))
        if call.procedure == 6:   # READ
            if self.stale_every_s and time.monotonic() >= self._next_stale:
                self._next_stale = time.monotonic() + self.stale_every_s
                self._stale_now()
            path = self._path(a.fixed(32))
            offset, count, _total = a.u32(), a.u32(), a.u32()
            if not path or not path.is_file():
                self.stale_answers += 1
                return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFSERR_STALE))
            with open(path, "rb") as file:
                file.seek(offset)
                chunk = file.read(min(count, 8192))
            relative = path.relative_to(self.root).as_posix()
            self.reads[relative] = self.reads.get(relative, 0) + len(chunk)
            return proto.rpc_accept(call.xid, struct.pack(">I", 0) + self._attributes(path) + proto.xdr_opaque(chunk))
        return proto.rpc_accept(call.xid, accept_status=3)


def write_wav(path: Path, samples) -> None:
    """samples: an int16 numpy array shaped (frames, 2)."""
    with wave.open(str(path), "wb") as file:
        file.setnchannels(2)
        file.setsampwidth(2)
        file.setframerate(44100)
        file.writeframes(samples.astype("<i2").tobytes())


def make_stick(root: Path, tracks: dict) -> None:
    """A stick as rekordbox exports one: tracks is {track number: (path under the stick, int16 samples)}."""
    from builder.tests.pdb_fixture import write_export
    library = root / "PIONEER" / "rekordbox"
    library.mkdir(parents=True, exist_ok=True)
    write_export(library / "export.pdb", {number: "/" + path for number, (path, _samples) in tracks.items()})
    for _number, (path, samples) in tracks.items():
        target = root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        write_wav(target, samples)




class StandInHelper:
    """Both decks of a unit, as its helper behaves: control packets arrive on one UDP socket (the tests give the
    provider that socket's port in place of the unit's 50002 and 50000), answers go to the port the provider's
    packets come from, and the provider's files are read with the same calls."""

    def __init__(self, ip: str = LOOP):
        self.ip = ip
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((ip, 0))
        self.sock.setblocking(False)
        self.port = self.sock.getsockname()[1]
        self.run_id = int.from_bytes(os.urandom(8), "big") | 1
        self.sequence = 0
        self.provider = None          # (ip, control port)
        self.portmap_port = 0
        self.provider_name, self.provider_device = "", 0
        self.loaded = {}              # deck -> (source, slot, key, load number)
        self.bound = {}               # deck -> (bundle, total pages, required, resident)
        self.served = []
        self.queue, self.queue_packets = {}, 0
        self.probes = 0
        self.answering = True
        self.lock = threading.Lock()
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def close(self) -> None:
        self._stop.set()
        self._thread.join(timeout=3)
        self.sock.close()

    def _run(self) -> None:
        while not self._stop.is_set():
            ready, _, _ = select.select([self.sock], [], [], 0.05)
            if not ready:
                continue
            try:
                data, source = self.sock.recvfrom(4096)
            except (BlockingIOError, ConnectionResetError, OSError):
                continue
            if len(data) < 12 or data[:10] != proto.MAGIC:
                continue
            if data[0x0A] == 0x06:
                alive = proto.parse_keepalive(data)
                if alive:
                    self.provider_name, self.provider_device = alive.name, alive.device
                continue
            if data[0x0A] != 0xF1:
                continue
            if data[0x0B] == proto.SUB_ANNOUNCE and len(data) in (28, 32):
                self.provider = source
                self.portmap_port = struct.unpack_from(">H", data, 0x1C)[0] if len(data) == 32 else proto.PORT_PORTMAP
            elif data[0x0B] == proto.SUB_ANNOUNCE and len(data) > 32 and not data[0x0C] and (len(data) - 32) % 12 == 0:
                # the server's own queue status: {key: (state, published, total)}, the last heard
                self.queue = {struct.unpack_from(">I", data, at + 4)[0]: (data[at + 3], *struct.unpack_from(">HH", data, at + 8))
                              for at in range(32, len(data), 12)}
                self.queue_packets += 1
            elif data[0x0B] == proto.SUB_PROBE and len(data) == 40:
                self.provider = source
                self.probes += 1
                if not self.answering:
                    continue
                deck = data[0x0C]
                with self.lock:
                    self.sequence += 1
                    loaded, bound = self.loaded.get(deck), self.bound.get(deck)
                    packet = proto.build_confirmation(
                        deck, data[0x20:0x28], self.run_id, self.sequence,
                        source=loaded[0] if loaded else 0, key=loaded[2] if loaded else 0, load=loaded[3] if loaded else 0,
                        bundle=bound[0] if bound else "", bind=1 if bound else 0, total=bound[1] if bound else 0,
                        required=bound[2] if bound else 0, resident=bound[3] if bound else 0)
                self.sock.sendto(packet, source)
            elif data[0x0B] == proto.SUB_SERVED and len(data) == 32:
                self.served.append(struct.unpack_from(">I", data, 0x10)[0])

    def load(self, deck: int, source: int, slot: int, key: int) -> None:
        with self.lock:
            self.sequence += 1
            self.loaded[deck] = (source, slot, key, self.sequence)
            self.bound.pop(deck, None)

    def unload(self, deck: int) -> None:
        with self.lock:
            self.loaded.pop(deck, None)
            self.bound.pop(deck, None)

    def request(self, deck: int, action: int = proto.ACTION_ASK, page: int = 0) -> None:
        source, slot, key, _load = self.loaded[deck]
        self.sock.sendto(proto.build_request(source, slot, key, deck, action, page), self.provider)

    def bind(self, deck: int, bundle: str, total: int, resident: int) -> None:
        with self.lock:
            self.bound[deck] = (bundle, total, total, resident)

    def media(self) -> nfs.Media:
        """The provider's files, read as the helper reads them."""
        return nfs.Media(self.provider[0], bind_ip=self.ip, portmap_port=self.portmap_port, tries=(0.3, 0.6, 1.2))

    @staticmethod
    def index(media: nfs.Media, root: bytes) -> dict:
        handle, attributes = media.walk(root, ("CDJMODS", "index.json"))
        text = b""
        while len(text) < attributes.size:
            piece = media.read(handle, len(text))
            if not piece:
                break
            text += piece
        return json.loads(text)

    @staticmethod
    def table(media: nfs.Media, handle: bytes, pages: int) -> list:
        """The page table as it stands: [(offset, compressed, expanded, sha) or None]."""
        raw = b""
        while len(raw) < 48 * pages:
            piece = media.read(handle, 24 + len(raw), min(8160, 48 * pages - len(raw)))
            if not piece:
                break
            raw += piece
        entries = []
        for index in range(pages):
            entry = raw[48 * index:48 * index + 48]
            if len(entry) < 48 or entry == bytes(48):
                entries.append(None)
            else:
                offset, compressed, expanded = struct.unpack_from(">QII", entry)
                entries.append((offset, compressed, expanded, entry[16:]))
        return entries

    @staticmethod
    def page(media: nfs.Media, handle: bytes, entry) -> bytes:
        offset, compressed, _expanded, _sha = entry
        data = b""
        while len(data) < compressed:
            piece = media.read(handle, offset + len(data), min(8192, compressed - len(data)))
            if not piece:
                raise AssertionError("a published page could not be read to its end")
            data += piece
        return data
