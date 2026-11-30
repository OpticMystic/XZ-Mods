# SPDX-License-Identifier: MIT
"""Reads files from a player's media the way players read each other's: portmap, mount and NFS version 2 over
UDP, without credentials (live-stems/PROTOCOL.md, "How the track reaches the computer").

Read-only: MNT, LOOKUP, GETATTR and READ are the only calls made. Names and the mount path travel as UTF-16LE.
A slot's medium is mounted by its Link name: /B/ for slot 2, /C/ for slot 3."""
from __future__ import annotations

import os
import socket
import struct
import time
from dataclasses import dataclass
from typing import Callable, TypeVar

from . import live_stems_proto as proto

EXPORTS = {2: "/B/", 3: "/C/"}
READ_BYTES = 8192
TRIES = (0.15, 0.3, 0.6, 1.2, 2.4)  # seconds to wait for each try's answer


class NfsError(Exception):
    """The player did not answer, or refused: the message says which call. `status` is the NFS status, if any;
    `unanswered` when no answer came at all."""

    def __init__(self, message: str, status: int = 0, unanswered: bool = False):
        super().__init__(message)
        self.status = status
        self.unanswered = unanswered


NFSERR_STALE = 70
RECOVER_S = 60.0   # how long a copy keeps recovering without a byte read before it gives up
LOOKUP_S = 20.0    # how long a path the library names may answer "not found" (or stale) before that stands
T = TypeVar("T")


def transient(error: Exception) -> bool:
    """What the stock file service does now and then and gets over: a stale handle, a name not found for a while
    after one, no answer while it is busy."""
    return isinstance(error, FileNotFoundError) or (isinstance(error, NfsError) and (error.status == NFSERR_STALE or error.unanswered))


@dataclass
class Attributes:
    kind: int
    size: int
    modified: int


class Media:
    """One player's file services. Not thread-safe: one caller at a time."""

    def __init__(self, ip: str, bind_ip: str = "", portmap_port: int = proto.PORT_PORTMAP, tries=TRIES,
                 check: Callable[[], None] = lambda: None, pace_bytes_per_s: float = 0.0):
        self.ip, self.portmap_port, self.tries, self.check = ip, portmap_port, tuple(tries), check
        self.pace = pace_bytes_per_s
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((bind_ip, 0))
        self.xid = int.from_bytes(os.urandom(4), "big") | 1
        self.mount_port = self.nfs_port = 0
        self.calls = self.retries = self.bytes = self.recoveries = 0
        self.roots: dict[int, bytes] = {}   # slot -> the root handle of its last mount

    def close(self) -> None:
        self.sock.close()

    def __enter__(self):
        return self

    def __exit__(self, *error):
        self.close()

    # ---- one call ------------------------------------------------------------------------------

    def call(self, port: int, program: int, version: int, procedure: int, args: bytes = b"", what: str = "call") -> proto.Reader:
        self.xid = (self.xid + 1) & 0xFFFFFFFF
        message = proto.rpc_call(self.xid, program, version, procedure, args)
        self.calls += 1
        for attempt, wait in enumerate(self.tries):
            self.check()
            if attempt:
                self.retries += 1
            try:
                self.sock.sendto(message, (self.ip, port))
            except OSError as error:
                raise NfsError(f"{what}: cannot send to {self.ip}: {error}") from error
            deadline = time.monotonic() + wait
            while True:
                left = deadline - time.monotonic()
                if left <= 0:
                    break
                self.sock.settimeout(left)
                try:
                    data, source = self.sock.recvfrom(65536)
                except socket.timeout:
                    break
                except ConnectionResetError:  # Windows: the port answered "unreachable"
                    time.sleep(min(0.05, max(0.0, deadline - time.monotonic())))
                    continue
                except OSError as error:
                    raise NfsError(f"{what}: {error}") from error
                if source[0] != self.ip:
                    continue
                try:
                    reply = proto.parse_reply(data, self.xid)
                except RuntimeError as error:
                    raise NfsError(f"{what}: the player refused the call") from error
                if reply is not None:
                    return reply
        raise NfsError(f"{what}: no answer from {self.ip}", unanswered=True)

    # ---- services ------------------------------------------------------------------------------

    def ports(self) -> None:
        if self.mount_port and self.nfs_port:
            return
        for program, version, name in ((proto.PROG_MOUNT, 1, "mount"), (proto.PROG_NFS, 2, "nfs")):
            reply = self.call(self.portmap_port, proto.PROG_PORTMAP, 2, 3, struct.pack(">IIII", program, version, 17, 0),
                              what=f"port of the {name} service")
            try:
                port = reply.u32()
            except struct.error as error:
                raise NfsError(f"port of the {name} service: short answer") from error
            if not 0 < port < 65536:
                raise NfsError(f"the player has no {name} service")
            if name == "mount":
                self.mount_port = port
            else:
                self.nfs_port = port

    def mount(self, path: str) -> bytes:
        self.ports()
        reply = self.call(self.mount_port, proto.PROG_MOUNT, 1, 1, proto.xdr_opaque(path.encode("utf-16-le")), what=f"mount of {path}")
        try:
            status = reply.u32()
            if status:
                raise NfsError(f"mount of {path}: the player answered {status}")
            return reply.fixed(32)
        except struct.error as error:
            raise NfsError(f"mount of {path}: short answer") from error

    def mount_slot(self, slot: int) -> bytes:
        """The medium in a Link slot. An unknown slot number, or a refusal, falls back to the other medium name:
        which name a two-USB unit gives each socket has to be seen on that unit."""
        first = EXPORTS.get(slot, "/C/")
        try:
            root = self.mount(first)
        except NfsError:
            other = "/B/" if first == "/C/" else "/C/"
            root = self.mount(other)
        self.roots[slot] = root
        return root

    @staticmethod
    def _attributes(reply: proto.Reader) -> Attributes:
        fields = [reply.u32() for _ in range(17)]
        return Attributes(fields[0], fields[5], fields[13])

    def lookup(self, directory: bytes, name: str) -> tuple[bytes, Attributes]:
        reply = self.call(self.nfs_port, proto.PROG_NFS, 2, 4, directory + proto.xdr_opaque(name.encode("utf-16-le")), what=f"lookup of {name}")
        try:
            status = reply.u32()
            if status == proto.NFSERR_NOENT:
                raise FileNotFoundError(name)
            if status:
                raise NfsError(f"lookup of {name}: the player answered {status}", status)
            return reply.fixed(32), self._attributes(reply)
        except struct.error as error:
            raise NfsError(f"lookup of {name}: short answer") from error

    def walk(self, root: bytes, parts) -> tuple[bytes, Attributes]:
        handle, attributes = root, Attributes(proto.NFDIR, 0, 0)
        for part in parts:
            handle, attributes = self.lookup(handle, part)
        return handle, attributes

    def find(self, slot: int, parts, budget_s: float | None = None) -> tuple[bytes, Attributes]:
        """A path that should be there (the library names it): mounted and looked up from the root again for each
        try, through the service's passing refusals (recover), for at most `budget_s`."""
        tries = []

        def attempt():
            # The first try from the slot's last mount; every later one mounts again (a mount is a request that the
            # stock service could free under its handler without the guard: as few as needed).
            root = self.roots.get(slot) if not tries else None
            tries.append(1)
            return self.walk(root if root is not None else self.mount_slot(slot), parts)
        return self.recover(attempt, LOOKUP_S if budget_s is None else budget_s)

    def read(self, handle: bytes, offset: int, count: int = READ_BYTES) -> bytes:
        reply = self.call(self.nfs_port, proto.PROG_NFS, 2, 6, handle + struct.pack(">III", offset, count, 0), what="read")
        try:
            status = reply.u32()
            if status:
                raise NfsError(f"read: the player answered {status}", status)
            self._attributes(reply)
            data = reply.opaque(65536)
        except struct.error as error:
            raise NfsError("read: short answer") from error
        self.bytes += len(data)
        return data

    def recover(self, attempt: Callable[[], T], budget_s: float | None = None, since: float | None = None) -> T:
        """attempt() until it succeeds, for at most `budget_s` from `since` (default: now). Transient: a stale handle
        (the stock file service drops file entries on its own, about 6 per reader-minute, guard on or off: network
        stream 2026-11-26), "not found" for a file the library names (the service answers NOENT for a while after a
        stale handle: unit 2026-11-25, at 76 % of a copy with the file still there), and no answer. Backoff 0.1 s
        doubling to 2 s. Any other refusal, or the budget spent, lets the last error stand."""
        since = time.monotonic() if since is None else since
        budget_s = RECOVER_S if budget_s is None else budget_s
        wait = 0.1
        while True:
            self.check()
            try:
                return attempt()
            except (FileNotFoundError, NfsError) as error:
                if not transient(error) or time.monotonic() + wait - since > budget_s:
                    raise
                self.recoveries += 1
            time.sleep(wait)
            wait = min(2.0, wait * 2)

    def fetch(self, handle: bytes, size: int, target, limit: int, progress: Callable[[int, int], None] | None = None,
              refresh: Callable[[], bytes] | None = None, budget_s: float | None = None) -> int:
        """Copies a whole file into the open binary file `target`. Returns the bytes copied.

        `refresh` gives a new handle for the same file (it mounts and looks the path up again from the root). The XZ's
        file service declares a handle stale in the middle of a long copy (unit, 2026-11-25: every 5-10 s of a copy,
        also at 93 % of a track); the copy then looks the file up again and goes on at the same offset. There is no
        count of tries: the copy gives up only after `budget_s` without a byte read (recover)."""
        if not 0 < size <= limit:
            raise NfsError(f"the file has {size} bytes; at most {limit} are taken")
        budget_s = RECOVER_S if budget_s is None else budget_s
        started = progressed = time.monotonic()
        done = 0
        while done < size:
            try:
                data = self.read(handle, done, min(READ_BYTES, size - done))
            except NfsError as error:
                if not refresh or not transient(error) or time.monotonic() - progressed > budget_s:
                    raise
                handle = self.recover(refresh, budget_s, since=progressed)
                continue
            progressed = time.monotonic()
            if not data:
                raise NfsError("the file ended early")
            target.write(data)
            done += len(data)
            if progress:
                progress(done, size)
            if self.pace:
                ahead = done / self.pace - (time.monotonic() - started)
                if ahead > 0:
                    self.check()
                    time.sleep(min(ahead, 0.25))
        return done
