# SPDX-License-Identifier: MIT
"""The player's side of the shared file (ls_bus.h) for host tests, in Python.

Offsets are the ones ls_bus.h pins with its asserts; a layout change there fails the C build first and
then this file's own size check."""
from __future__ import annotations

import mmap
import os
import struct
import time

MAGIC = 0x5354534C
VERSION = 1
DECKS = 2
FILES = 4
PAGE_DATA_MAX = 262144
WISH_AT, WISH_SIZE = 16, 60
HELPER_AT = 136
SESSION_AT, SESSION_SIZE = 232, 152
PAGES_AT, PAGES_SIZE = 536, 8 + FILES * 128 * 4
PAGE_AT, PAGE_SIZE = 4648, 72 + PAGE_DATA_MAX
SIZE = PAGE_AT + DECKS * PAGE_SIZE
NO_PAGE = 0xFFFFFFFF

STATES = ["OFF", "NO_PROVIDER", "IDLE", "UNSUPPORTED", "ASKED", "LISTED", "RECEIVING", "COMPLETE", "REFUSED", "LOST",
          "ERROR"]


class Bus:
    def __init__(self, path: str):
        self.path = path
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as fh:
            fh.truncate(SIZE)
        self.fd = os.open(path, os.O_RDWR)
        self.map = mmap.mmap(self.fd, SIZE)
        self.page_seq = [0] * DECKS
        struct.pack_into("<III", self.map, 4, VERSION, SIZE, 0)
        struct.pack_into("<I", self.map, 0, MAGIC)

    def close(self, remove: bool = True) -> None:
        struct.pack_into("<I", self.map, 0, 0)  # the helper leaves when the magic goes
        self.map.close()
        os.close(self.fd)
        if remove:
            try:
                os.remove(self.path)
            except OSError:
                pass

    # ---- player -> helper ----------------------------------------------------------------------

    def wish(self, deck: int, generation: int = 0, loaded: int = 0, source: int = 0, slot: int = 0, kind: int = 1,
             key: int = 0, ask: int = 0, want_page: int = NO_PAGE, bound: int = 0, required: int = 0,
             resident: int = 0, stick_busy: int = 0) -> None:
        at = WISH_AT + deck * WISH_SIZE
        seq, = struct.unpack_from("<I", self.map, at)
        struct.pack_into("<I", self.map, at, seq + 1)
        struct.pack_into("<IBBBBIIIIIII", self.map, at + 4, generation, loaded, source, slot, kind, key, ask, 0,
                         want_page, bound, required, resident)
        struct.pack_into("<I", self.map, at + 4 + struct.calcsize("<IBBBBIIIIIII"), stick_busy)
        struct.pack_into("<I", self.map, at, seq + 2)

    # ---- helper -> player ----------------------------------------------------------------------

    def _stable(self, at: int, size: int) -> bytes:
        for _ in range(100):
            before, = struct.unpack_from("<I", self.map, at)
            if before & 1:
                continue
            data = bytes(self.map[at:at + size])
            if struct.unpack_from("<I", self.map, at)[0] == before:
                return data
        raise RuntimeError("section never stable")

    def helper(self) -> dict:
        d = self._stable(HELPER_AT, 96)
        pid, heartbeat = struct.unpack_from("<iQ", d, 4)
        counters = struct.unpack_from("<IIIIIIII", d, 56)
        return {"pid": pid, "heartbeat_us": heartbeat, "unit_ip": ".".join(map(str, d[16:20])), "unit_ok": d[20],
                "provider_present": d[21], "provider_device": d[22], "provider_flags": d[23], "provider_ip": ".".join(map(str, d[24:28])),
                "provider_name": d[28:48].rstrip(b"\0").decode("ascii", "replace"),
                "rx_control": counters[0], "tx_control": counters[1], "probes": counters[2],
                "confirmations": counters[3], "rpc_calls": counters[4], "rpc_retries": counters[5],
                "rpc_timeouts": counters[6], "rpc_bytes": struct.unpack_from("<Q", d, 88)[0]}

    def session(self, deck: int) -> dict:
        d = self._stable(SESSION_AT + deck * SESSION_SIZE, SESSION_SIZE)
        generation, state, key = struct.unpack_from("<III", d, 4)
        rate, pages, codec = struct.unpack_from("<III", d, 36)
        frames, = struct.unpack_from("<Q", d, 48)
        return {"generation": generation, "state": STATES[state] if state < len(STATES) else state, "key": key,
                "bundle": d[16:36].rstrip(b"\0").decode("ascii", "replace"), "sample_rate": rate, "page_count": pages,
                "codec": codec, "frames": frames, "published": list(struct.unpack_from("<IIII", d, 56)),
                "asks_sent": struct.unpack_from("<I", d, 72)[0], "table_reads": struct.unpack_from("<I", d, 76)[0],
                "pages_served": struct.unpack_from("<I", d, 80)[0],
                "detail": struct.unpack_from("<I", d, 84)[0],
                "error": d[88:152].split(b"\0")[0].decode("ascii", "replace")}

    def published(self, deck: int, file: int, page: int) -> bool:
        at = PAGES_AT + deck * PAGES_SIZE + 8 + (file * 128 + page // 32) * 4
        return bool(struct.unpack_from("<I", self.map, at)[0] >> (page % 32) & 1)

    def page(self, deck: int, generation: int, file: int, page: int, timeout: float = 3.0) -> tuple[int, dict, bytes]:
        """Asks the helper for one page, as the stream worker does. (status, table entry, bytes)."""
        at = PAGE_AT + deck * PAGE_SIZE
        self.page_seq[deck] += 1
        struct.pack_into("<III", self.map, at + 8, generation, file, page)
        struct.pack_into("<I", self.map, at, self.page_seq[deck])
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if struct.unpack_from("<I", self.map, at + 4)[0] == self.page_seq[deck]:
                status, = struct.unpack_from("<i", self.map, at + 20)
                offset, compressed, expanded = struct.unpack_from("<QII", self.map, at + 24)
                entry = {"offset": offset, "compressed": compressed, "bytes": expanded,
                         "sha": bytes(self.map[at + 40:at + 72])}
                data = bytes(self.map[at + 72:at + 72 + compressed]) if status == 0 else b""
                return status, entry, data
            time.sleep(0.001)
        return 2, {}, b""  # the helper did not answer in time
