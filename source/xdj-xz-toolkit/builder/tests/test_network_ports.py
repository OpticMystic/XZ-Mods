# SPDX-License-Identifier: MIT
"""XZ Mods keeps its own ports out of the 5000x range Pro DJ Link and rekordbox use (mods/network/ports.h).

The scan fails when a port-shaped 5000x number appears in deck, app or tool code. A line that names the legacy
port on purpose (for a deck on an XZ Mods before 0.6.1) says LEGACY on the same line."""
from __future__ import annotations

import json
from pathlib import Path
import re
import socket
import threading
import unittest
from unittest import mock

from builder import runtime_ota

TOOLKIT = Path(__file__).resolve().parents[2]
REPO = TOOLKIT.parents[1]

PORT = r"500(?:0[3-9]|[1-5]\d)"
PORT_SHAPED = re.compile(
    r"htons\(\s*" + PORT + r"\b"                       # C sockets
    r"|\bport\w*\s*[=:]\s*" + PORT + r"\b"              # port = 50005, port: 50005
    r"|[\w.\]\"'})]:" + PORT + r"\b"                      # 1.2.3.4:50006, http://host:50009
    r"|\(\s*[\w.'\"\[\]()]+?\s*,\s*" + PORT + r"\s*\)"  # (host, 50010), SocketAddr::new(ip(),50005)
    r"|#define\s+\w*PORT\w*\s+" + PORT + r"\b",         # #define VJFS_PORT 50005
    re.IGNORECASE,
)

SCANNED = (
    (TOOLKIT / "mods", ("*.c", "*.h", "*.inc", "*.py", "*.sh")),
    (TOOLKIT / "vendor/tools/xz_runtime", ("*.c", "*.h", "*.sh")),
    (TOOLKIT / "builder", ("*.py",)),
    (REPO / "src-tauri/src", ("*.rs",)),
    (REPO / "ui", ("*.html", "*.js")),
    (REPO / "tools", ("*.py",)),
)
# Frozen on purpose: the pinned v49 receiver bundle offered to other mods, and generated or third-party trees.
SKIPPED = ("mods/integration/", "/vendor/", "/tests/fixtures/", "xz-l10n-data.js", "ui/manual/")


def port_shaped_lines():
    for root, patterns in SCANNED:
        for pattern in patterns:
            for path in sorted(root.rglob(pattern)):
                name = path.as_posix()
                if any(part in name for part in SKIPPED) and "vendor/tools/xz_runtime" not in name:
                    continue
                if path.resolve() == Path(__file__).resolve():
                    continue
                for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
                    if PORT_SHAPED.search(line) and "LEGACY" not in line:
                        yield f"{path.relative_to(REPO).as_posix()}:{number}: {line.strip()[:160]}"


class NetworkPortsTest(unittest.TestCase):
    def test_no_xz_port_in_the_pro_dj_link_range(self):
        found = list(port_shaped_lines())
        self.assertEqual(found, [], "XZ Mods ports belong in mods/network/ports.h, outside 50000-50059:\n"
                         + "\n".join(found))

    def test_scan_catches_each_shape(self):
        for line in ("address.sin_port = htons(50005);", "port = 50010", "'255.255.255.255:50006'",
                     "create_connection((HOST, 50008), timeout=1)", "#define VJFS_PORT 50005",
                     "f'http://{address}:50009'"):
            self.assertTrue(PORT_SHAPED.search(line), line)
        for line in ("nanosleep(50000000)", "{50018,90,18,10,0},", "xz_shrt_handoff_begin(&h,50010);x"):
            self.assertFalse(PORT_SHAPED.search(line), line)

    def test_header_ports(self):
        header = (TOOLKIT / "mods/network/ports.h").read_text(encoding="utf-8")
        ports = {name: int(value) for name, value in re.findall(r"#define (XZ_PORT_\w+)\s+(\d+)", header)}
        self.assertEqual(ports, {"XZ_PORT_RECEIVER": 46705, "XZ_PORT_DISCOVERY": 46706, "XZ_PORT_TRANSFER": 46708,
                                 "XZ_PORT_UPDATE": 46709, "XZ_PORT_SCREEN": 46710, "XZ_PORT_DEV_BRIDGE": 46711})
        for port in ports.values():
            self.assertFalse(50000 <= port <= 50059)
            self.assertLess(port, 49152)
        self.assertEqual(runtime_ota.UPDATE_PORT, ports["XZ_PORT_UPDATE"])


class UpdateDiscoveryTest(unittest.TestCase):
    """serve() answers a deck's XZOTA_DISCOVER_1 on the new port, and on the legacy port only when it is free."""

    def run_serve(self, port, legacy):
        replies = {}
        stop = threading.Event()

        class Job:
            def progress(self, *args, **kwargs):
                replies["url"] = kwargs.get("url")
                ready.set()

            def check(self):
                if stop.is_set():
                    raise SystemExit

        ready = threading.Event()
        root = Path(self.id().replace(".", "_"))
        release = {"sha256": "", "label": "test", "sequence": 1}

        def serve():
            with mock.patch.object(runtime_ota, "UPDATE_PORT", port), \
                    mock.patch.object(runtime_ota, "LEGACY_UPDATE_PORT", legacy), \
                    mock.patch.object(runtime_ota, "readiness", return_value={"ready": True}), \
                    mock.patch.object(runtime_ota, "network_addresses", return_value=["127.0.0.1"]), \
                    mock.patch.object(Path, "read_text", return_value=json.dumps(release)), \
                    mock.patch.object(Path, "read_bytes", return_value=b"\0" * 576), \
                    mock.patch.object(runtime_ota.hashlib, "sha256") as sha:
                sha.return_value.hexdigest.return_value = ""
                try:
                    runtime_ota.serve(root, "127.0.0.1", Job())
                except SystemExit:
                    pass

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        self.assertTrue(ready.wait(5))
        try:
            answers = {}
            for target in (port, legacy):
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as ask:
                    ask.settimeout(1)
                    ask.sendto(b"XZOTA_DISCOVER_1", ("127.0.0.1", target))
                    try:
                        answers[target] = ask.recv(340).decode()
                    except (socket.timeout, ConnectionResetError):
                        answers[target] = None
            return replies["url"], answers
        finally:
            stop.set()
            thread.join(5)

    @staticmethod
    def free_udp_port():
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.bind(("127.0.0.1", 0))
            return probe.getsockname()[1]

    def test_new_and_legacy_discovery_point_at_the_new_port(self):
        port, legacy = self.free_udp_port(), self.free_udp_port()
        url, answers = self.run_serve(port, legacy)
        self.assertEqual(url, f"http://127.0.0.1:{port}")
        self.assertEqual(answers[port], f"XZOTA1 http://127.0.0.1:{port}")
        self.assertEqual(answers[legacy], f"XZOTA1 http://127.0.0.1:{port}")

    def test_a_held_legacy_port_is_left_alone(self):
        port = self.free_udp_port()
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as holder:
            holder.bind(("0.0.0.0", 0))
            legacy = holder.getsockname()[1]
            holder.settimeout(1)
            url, answers = self.run_serve(port, legacy)
            self.assertEqual(answers[port], f"XZOTA1 http://127.0.0.1:{port}")
            self.assertEqual(holder.recvfrom(64)[0], b"XZOTA_DISCOVER_1", "the holder keeps its port")


if __name__ == "__main__":
    unittest.main()
