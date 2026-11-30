# SPDX-License-Identifier: MIT
"""A live stems provider: the computer's side of live-stems/PROTOCOL.md.

It announces itself to the decks it knows, probes them, takes their stem requests, and serves the stems of
listed tracks as files that fill while they are read (portmap, mount and NFS version 2 over UDP). Where the
stems come from is the caller's business: `on_request` is told about a request and the caller lists a `Bank`
and publishes its pages. The host tests list fixture files; the app lists what its separation engine makes.

The provider speaks under its own Link name and device number. It never uses another product's name.
Nothing is broadcast: every packet goes to a deck's own address."""
from __future__ import annotations

import json
import os
import select
import socket
import struct
import threading
import time
from dataclasses import dataclass, field
from typing import Callable

from . import live_stems_proto as proto

DEFAULT_NAME = "XZ Mods Stems"
DEFAULT_DEVICE = 40
ANNOUNCE_S = 0.265
PROBE_S = 0.53
KEEPALIVE_S = 1.5
DECK_SILENT_S = 30.0
SUPPORTED_NAMES = ("XDJ-XZ",)


@dataclass
class Ports:
    control: int = proto.PORT_CONTROL
    announce: int = proto.PORT_ANNOUNCE
    portmap: int = proto.PORT_PORTMAP
    mount: int = proto.PORT_MOUNT
    nfs: int = proto.PORT_NFS

    @classmethod
    def free(cls) -> "Ports":
        """Whatever ports the operating system has free (a negative number asks for one). No keep-alive
        listener: the Link's port 50000 belongs to whichever Link program runs on this computer."""
        return cls(control=-1, announce=0, portmap=-1, mount=-1, nfs=-1)


@dataclass
class Deck:
    ip: str
    device: int
    name: str = ""
    control_port: int = proto.PORT_CONTROL    # where this deck hears control packets
    announce_port: int = proto.PORT_ANNOUNCE  # where it hears keep-alives; 0: send none
    manual: bool = False
    heard: float = 0.0
    nonce: bytes = b""
    probed: float = 0.0
    confirmed: proto.Confirmation | None = None
    confirmed_at: float = 0.0
    confirmations: int = 0
    rejected: int = 0
    last_run: int = 0
    last_sequence: int = 0


@dataclass
class Listing:
    deck_ip: str
    deck: int
    source: int
    slot: int
    key: int
    bank: proto.Bank
    listed_at: float = field(default_factory=time.monotonic)


def supported_name(name: str) -> bool:
    return name in SUPPORTED_NAMES


class Provider:
    def __init__(self, bind_ip: str, ports: Ports | None = None, name: str = DEFAULT_NAME,
                 device: int = DEFAULT_DEVICE, exclusive: bool = False, log: Callable[[str, dict], None] | None = None,
                 plain_announce: bool | None = None):
        self.bind_ip = bind_ip
        self.ip = socket.inet_aton(bind_ip)
        self.ports = ports or Ports()
        self.name, self.device = name, device
        self.mac = bytes([0x02, 0x58, 0x5A, 0x4C, 0x53, self.ip[3]])
        self.log = log or (lambda event, fields: None)
        self.lock = threading.RLock()
        self.decks: dict[tuple[str, int], Deck] = {}
        self.listings: list[Listing] = []
        self.index_snapshots: dict[int, bytes] = {}
        self.index_serial = 0
        self.on_request: Callable[[Deck, proto.Request], None] = lambda deck, request: None
        self.stats = {"control_rx": 0, "control_tx": 0, "rpc_calls": 0, "rpc_bytes": 0, "nfs_reads": 0,
                      "table_reads": 0, "requests": 0, "refused": 0, "reads_dropped": 0}
        # Tests: every Nth stem page READ gets no answer (a lost reply), 0 = none.
        self.drop_reads_every = 0
        # Bytes a READ answers at most (NFS version 2: 8 KB; a test may allow more, as a server may).
        self.read_cap = 8192
        self.socks: dict[str, socket.socket] = {}
        self.ovpc: dict[int, dict] = {}  # player number -> its latest OVPC announcement
        # unit address -> its jobs for the queue status (proto.announce_queue), set by the caller
        self.queue: dict[str, list[tuple[int, int, int, int, int, int, int]]] = {}
        self._announce_at = self._probe_at = self._keepalive_at = 0.0
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        try:
            for kind in ("control", "announce", "portmap", "mount", "nfs"):
                port = getattr(self.ports, kind)
                if not port:
                    continue
                s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                if exclusive and hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
                    s.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
                s.bind((bind_ip, max(0, port)))
                s.setblocking(False)
                self.socks[kind] = s
                if port < 0:
                    setattr(self.ports, kind, s.getsockname()[1])
        except OSError:
            self.close()
            raise
        # The announcement carries the XZ Mods extension (the portmap port): besides saying where the file
        # service is, it tells an XZ that this server is set up for it, and the XZ prefers it to a server that
        # announces as OverCue's does. plain_announce=True sends OverCue's 28 bytes, for tests of that case.
        self.plain_announce = bool(plain_announce)

    # ---- lifetime ------------------------------------------------------------------------------

    def start(self) -> None:
        self._thread = threading.Thread(target=self._run, name="live-stems-provider", daemon=True)
        self._thread.start()

    def _run(self) -> None:
        while not self._stop.is_set():
            self.step(0.05)

    def close(self) -> None:
        self._stop.set()
        if self._thread and self._thread is not threading.current_thread():
            self._thread.join(timeout=3)
        for s in self.socks.values():
            s.close()
        self.socks.clear()

    # ---- decks and listings --------------------------------------------------------------------

    def add_deck(self, ip: str, device: int, name: str = "XDJ-XZ", control_port: int = proto.PORT_CONTROL,
                 announce_port: int = proto.PORT_ANNOUNCE) -> Deck:
        with self.lock:
            deck = self.decks.setdefault((ip, device), Deck(ip, device))
            deck.name, deck.control_port, deck.announce_port, deck.manual = name, control_port, announce_port, True
            deck.heard = time.monotonic()
            return deck

    def list_track(self, deck: Deck, source: int, slot: int, key: int, bank: proto.Bank) -> Listing:
        with self.lock:
            self.listings = [l for l in self.listings if not (l.deck_ip == deck.ip and l.deck == deck.device)]
            listing = Listing(deck.ip, deck.device, source, slot, key, bank)
            self.listings.append(listing)
            self.log("listed", {"deck": deck.device, "ip": deck.ip, "key": key, "bundle": bank.bundle,
                                "pages": bank.page_count, "rate": bank.sample_rate})
            return listing

    def unlist(self, deck_ip: str, device: int) -> None:
        with self.lock:
            before = len(self.listings)
            self.listings = [l for l in self.listings if not (l.deck_ip == deck_ip and l.deck == device)]
            if len(self.listings) != before:
                self.log("unlisted", {"deck": device, "ip": deck_ip})

    def listing_for(self, deck_ip: str, device: int) -> Listing | None:
        with self.lock:
            return next((l for l in self.listings if l.deck_ip == deck_ip and l.deck == device), None)

    # ---- one pass ------------------------------------------------------------------------------

    def step(self, timeout: float = 0.05) -> None:
        socks = list(self.socks.values())
        if not socks:
            return
        try:
            ready, _, _ = select.select(socks, [], [], timeout)
        except (OSError, ValueError):
            return
        for s in ready:
            for _ in range(64):
                try:
                    data, src = s.recvfrom(65536)
                except (BlockingIOError, ConnectionResetError):
                    break
                except OSError:
                    break
                kind = next(k for k, v in self.socks.items() if v is s)
                try:
                    self._handle(kind, data, src)
                except (struct.error, ValueError, IndexError):
                    pass
        self._periodic(time.monotonic())

    def _send(self, kind: str, data: bytes, ip: str, port: int) -> None:
        s = self.socks.get(kind)
        if not s or not port:
            return
        try:
            s.sendto(data, (ip, port))
            if kind in ("control", "announce"):
                self.stats["control_tx"] += 1
        except OSError:
            pass

    def _periodic(self, now: float) -> None:
        with self.lock:
            decks = list(self.decks.values())
            listings = list(self.listings)
        if now >= self._announce_at:
            self._announce_at = now + ANNOUNCE_S
            packet = proto.announce(self.ip, 0 if self.plain_announce else self.ports.portmap)
            with self.lock:
                queues = {ip: list(entries) for ip, entries in self.queue.items() if entries}
            sent_queue = set()
            for deck in decks:
                self._send("control", packet, deck.ip, deck.control_port)
                # Each unit hears its own jobs once per announcement: what is under way, and what failed.
                if not self.plain_announce and deck.ip in queues and (deck.ip, deck.control_port) not in sent_queue:
                    sent_queue.add((deck.ip, deck.control_port))
                    self._send("control", proto.announce_queue(self.ip, self.ports.portmap, queues[deck.ip]), deck.ip, deck.control_port)
            for listing in listings:
                deck = self.decks.get((listing.deck_ip, listing.deck))
                if deck:
                    self._send("control", proto.served(listing.source, listing.slot, listing.key, self.ip),
                               deck.ip, deck.control_port)
        if now >= self._probe_at:
            self._probe_at = now + PROBE_S
            for deck in decks:
                deck.nonce = os.urandom(8)
                deck.probed = now
                self._send("control", proto.probe(deck.device, self.ip, deck.nonce), deck.ip, deck.control_port)
        if now >= self._keepalive_at:
            self._keepalive_at = now + KEEPALIVE_S
            packet = proto.keepalive(self.name, self.device, self.mac, self.ip)
            for deck in decks:
                self._send("announce" if "announce" in self.socks else "control", packet, deck.ip, deck.announce_port)
            with self.lock:
                for key, deck in list(self.decks.items()):
                    if not deck.manual and now - deck.heard > DECK_SILENT_S:
                        del self.decks[key]
                        self.unlist(deck.ip, deck.device)
                        self.log("deck_gone", {"deck": deck.device, "ip": deck.ip})

    # ---- incoming ------------------------------------------------------------------------------

    def _handle(self, kind: str, data: bytes, src: tuple[str, int]) -> None:
        if kind == "announce":
            self._keepalive(data, src)
        elif kind == "control":
            self._control(data, src)
        else:
            reply = self._rpc(kind, data, src)
            if reply is not None:
                self.socks[kind].sendto(reply, src)

    def _keepalive(self, data: bytes, src: tuple[str, int]) -> None:
        alive = proto.parse_keepalive(data)
        if not alive or socket.inet_ntoa(alive.ip) != src[0] or not 1 <= alive.device <= 6:
            return
        with self.lock:
            known = self.decks.get((src[0], alive.device))
            if known:
                known.heard = time.monotonic()
                known.name = alive.name or known.name
                return
            if not supported_name(alive.name):
                return
            self.decks[(src[0], alive.device)] = Deck(src[0], alive.device, alive.name, heard=time.monotonic())
        self.log("deck", {"deck": alive.device, "ip": src[0], "name": alive.name})

    def _control(self, data: bytes, src: tuple[str, int]) -> None:
        self.stats["control_rx"] += 1
        if len(data) < 12 or data[:10] != proto.MAGIC:
            return
        if data[0x0A] == 0x06:  # a keep-alive sent to the control port (host tests)
            self._keepalive(data, src)
            return
        if data[0x0A] != 0xF1:
            return
        now = time.monotonic()
        if data[0x0B] == proto.SUB_CONFIRM:
            confirmation = proto.parse_confirmation(data)
            deck = self.decks.get((src[0], confirmation.deck)) if confirmation else None
            if not deck:
                return
            fresh = confirmation.nonce == deck.nonce and now - deck.probed <= min(1.5, confirmation.valid_ms / 1000.0)
            newer = confirmation.run != deck.last_run or confirmation.sequence > deck.last_sequence
            if not fresh or not newer:
                deck.rejected += 1
                return
            deck.confirmed, deck.confirmed_at, deck.heard = confirmation, now, now
            deck.last_run, deck.last_sequence = confirmation.run, confirmation.sequence
            deck.confirmations += 1
            return
        if data[0x0B] == 0x01:
            ovpc = proto.parse_ovpc(data, src[0])
            if ovpc:
                self.stats["ovpc"] = self.stats.get("ovpc", 0) + 1
                self.ovpc[ovpc["number"]] = ovpc
            return
        if data[0x0B] == proto.SUB_REQUEST:
            request = proto.parse_request(data)
            if not request:
                return
            deck = self.decks.get((src[0], request.deck))
            self.stats["requests"] += 1
            if not deck or not supported_name(deck.name):
                self.stats["refused"] += 1
                self.log("request_refused", {"ip": src[0], "deck": request.deck, "why": "unknown or unsupported player"})
                return
            deck.heard = now
            self.on_request(deck, request)

    # ---- file services -------------------------------------------------------------------------

    @staticmethod
    def _handle_bytes(kind: int, role: int = 0, bundle: str = "", serial: int = 0) -> bytes:
        return struct.pack(">4sBBH16sII", b"XZLS", kind, role, 0, bundle.encode("ascii"), serial, 0)

    @staticmethod
    def _handle_parts(handle: bytes) -> tuple[int, int, str, int] | None:
        if len(handle) != 32 or handle[:4] != b"XZLS":
            return None
        _tag, kind, role, _pad, bundle, serial, _zero = struct.unpack(">4sBBH16sII", handle)
        return kind, role, bundle.rstrip(b"\0").decode("ascii", "replace"), serial

    def _index_for(self, client_ip: str) -> bytes:
        tracks = {str(l.key): l.bank.index_entry() for l in self.listings if l.deck_ip == client_ip}
        return json.dumps({"schema": "overcue-index/1", "keyed_by": "export.pdb", "tracks": tracks,
                           "tracks_onelibrary": {}}, separators=(",", ":")).encode("ascii")

    def _bank(self, bundle: str) -> proto.Bank | None:
        return next((l.bank for l in self.listings if l.bank.bundle == bundle), None)

    def _attributes(self, handle: bytes) -> bytes | None:
        parts = self._handle_parts(handle)
        if not parts:
            return None
        kind, role, bundle, serial = parts
        if kind in (1, 2, 3):
            return proto.fattr(proto.NFDIR, 0, kind)
        if kind == 4:
            text = self.index_snapshots.get(serial)
            return None if text is None else proto.fattr(proto.NFREG, len(text), 100 + serial % 1000)
        bank = self._bank(bundle)
        if not bank:
            return None
        if kind == 5:
            return proto.fattr(proto.NFDIR, 0, 5)
        if kind == 6 and role < len(proto.ROLES):
            return proto.fattr(proto.NFREG, bank.files[role].size, 1000 + role)
        return None

    def _lookup(self, directory: bytes, name: str, client_ip: str) -> bytes | None:
        parts = self._handle_parts(directory)
        if not parts:
            return None
        kind, _role, bundle, _serial = parts
        if kind == 1 and name == "CDJMODS":
            return self._handle_bytes(2)
        if kind == 2 and name == "stems":
            return self._handle_bytes(3)
        if kind == 2 and name == "index.json":
            self.index_serial += 1
            self.index_snapshots[self.index_serial] = self._index_for(client_ip)
            for old in [s for s in self.index_snapshots if s <= self.index_serial - 32]:
                del self.index_snapshots[old]
            return self._handle_bytes(4, serial=self.index_serial)
        if kind == 3 and self._bank(name):
            return self._handle_bytes(5, bundle=name)
        if kind == 5 and name in proto.ROLE_FILES and self._bank(bundle):
            return self._handle_bytes(6, role=proto.ROLE_FILES.index(name), bundle=bundle)
        return None

    def _rpc(self, kind: str, data: bytes, src: tuple[str, int]) -> bytes | None:
        call = proto.parse_call(data)
        if not call:
            return None
        self.stats["rpc_calls"] += 1
        a = call.args
        if kind == "portmap" and call.program == proto.PROG_PORTMAP:
            if call.procedure == 0:
                return proto.rpc_accept(call.xid)
            if call.procedure == 3:
                program = a.u32()
                port = {proto.PROG_MOUNT: self.ports.mount, proto.PROG_NFS: self.ports.nfs}.get(program, 0)
                return proto.rpc_accept(call.xid, struct.pack(">I", port))
            return proto.rpc_accept(call.xid, accept_status=3)
        if kind == "mount" and call.program == proto.PROG_MOUNT:
            if call.procedure == 0:
                return proto.rpc_accept(call.xid)
            if call.procedure == 1:
                a.opaque()
                return proto.rpc_accept(call.xid, struct.pack(">I", 0) + self._handle_bytes(1))
            if call.procedure == 3:
                return proto.rpc_accept(call.xid)
            return proto.rpc_accept(call.xid, accept_status=3)
        if kind != "nfs" or call.program != proto.PROG_NFS or call.version != 2:
            return proto.rpc_accept(call.xid, accept_status=1)
        with self.lock:
            if call.procedure == 0:
                return proto.rpc_accept(call.xid)
            if call.procedure == 1:  # GETATTR
                attributes = self._attributes(a.fixed(32))
                if attributes is None:
                    return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFSERR_STALE))
                return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFS_OK) + attributes)
            if call.procedure == 4:  # LOOKUP
                directory = a.fixed(32)
                found = self._lookup(directory, proto.name_text(a.opaque()), src[0])
                attributes = self._attributes(found) if found else None
                if attributes is None:
                    return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFSERR_NOENT))
                return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFS_OK) + found + attributes)
            if call.procedure == 6:  # READ
                handle = a.fixed(32)
                offset, count, _total = a.u32(), a.u32(), a.u32()
                count = min(count, self.read_cap)
                parts = self._handle_parts(handle)
                attributes = self._attributes(handle)
                if not parts or attributes is None or parts[0] not in (4, 6):
                    return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFSERR_STALE))
                if parts[0] == 4:
                    chunk = self.index_snapshots[parts[3]][offset:offset + count]
                else:
                    stem = self._bank(parts[2]).files[parts[1]]
                    chunk = stem.read(offset, count)
                    self.stats["table_reads" if offset < stem.pgz.table_end else "nfs_reads"] += 1
                    if (self.drop_reads_every and offset >= stem.pgz.table_end
                            and self.stats["nfs_reads"] % self.drop_reads_every == 0):
                        self.stats["reads_dropped"] += 1
                        return None
                self.stats["rpc_bytes"] += len(chunk)
                return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFS_OK) + attributes + proto.xdr_opaque(chunk))
            if call.procedure == 16:  # READDIR: names must be known, as with the product observed
                return proto.rpc_accept(call.xid, struct.pack(">I", proto.NFSERR_IO))
            if call.procedure == 17:  # STATFS
                return proto.rpc_accept(call.xid, struct.pack(">IIIIII", proto.NFS_OK, 8192, 8192, 1 << 20, 0, 0))
        return proto.rpc_accept(call.xid, accept_status=3)
