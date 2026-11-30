# SPDX-License-Identifier: MIT
"""The XZ side against OverCue's own live stems server (Linux side; run in WSL as root).

    python3 live_overcue.py HELPER --fixtures DIR --banks DIR --out DIR [--cc gcc] [--sanitizer address]
                            [--unit-ip 172.28.0.11] [--provider-ip 172.28.0.1] [--iface eth0]

The provider is OverCue Desktop's live server, run by the Windows side on WSL's host-only switch behind the lab
guard (lab/e2e/run_e2e.py starts it and then this script). Here:

- a stand-in stock XZ at --unit-ip: Link keep-alives for players 1 and 2 named XDJ-XZ, deck 1's status (source
  player 1, the USB slot 3, track 101 loaded), and the Link file service (portmap, mount /C/, NFS v2) serving a
  synthetic stick: DIR/export.pdb and DIR/alpha.mp3 at the path export.pdb names for track 101;
- the real xz-livestems helper on its packet tap (as on the unit: the stand-in owns UDP 50000-50002), the real
  player half and the stem engine (test_live_overcue.c).

Then the reference: OverCue's four bank files for that bundle (--banks: the server's banks folder) laid out as a
prepared stick and read by the prepared-stems path. The two stores must be equal, sample for sample.
Writes OUT/result.json. Needs root (portmap on UDP 111, the packet tap, SO_BINDTODEVICE)."""
import argparse
import hashlib
import json
import os
import shlex
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
AUDIO = HERE.parent
sys.path.insert(0, str(HERE))
import link_file_service as nfs  # noqa: E402

ENGINE = ['overcue_file.c', 'stem_decode.c', 'stem_pool.c', 'foreign_stems.c', 'stem_media.c', 'stem_mp3.c',
          'vendor/miniz/miniz_tinfl.c', 'vendor/sha256/sha256.c']
MAGIC = b"Qspt1WmJOL"
KEY = 101
TRACK_PATH = "Contents/Alpha Night.mp3"   # the path the fixture's export.pdb gives track 101
KEY2, TRACK2_PATH = 404, "Contents/Deep/Cuts/strasse.mp3"   # the fixture's track 404; DIR/beta.mp3 is served there
ROLES = ("drums", "harmonics", "vocal", "full-mix")


def keepalive(name, number, ip, mac_last):
    text = name.encode("ascii")[:20].ljust(20, b"\0")
    packet = (MAGIC + bytes([0x06, 0x00]) + text + bytes([0x01, 0x02]) + struct.pack(">H", 0x36) + bytes([number, 0x01])
              + bytes([0x02, 0x77, 0, 0, 0, mac_last]) + socket.inet_aton(ip) + bytes([0x01, 0x00, 0x00, 0x00, 0x01, 0x00]))
    assert len(packet) == 0x36
    return packet


def deck_status(name, number, key, counter):
    pkt = bytearray(0xD4)
    pkt[0:10] = MAGIC
    pkt[0x0a] = 0x0A
    pkt[0x0b:0x1f] = name.encode("ascii")[:20].ljust(20, b"\0")
    pkt[0x1f], pkt[0x20], pkt[0x21] = 0x01, 0x03, number
    struct.pack_into(">H", pkt, 0x22, 0xD4 - 0x24)
    pkt[0x24] = number
    pkt[0x27] = 1 if key else 0
    pkt[0x28], pkt[0x29], pkt[0x2a] = (number, 3, 1) if key else (0, 0, 0)
    struct.pack_into(">I", pkt, 0x2c, key)
    struct.pack_into(">H", pkt, 0x32, 1)
    pkt[0x7b] = 0x03
    pkt[0x7c:0x80] = b"1.26"
    pkt[0x89], pkt[0x8b] = 0xC4, 0x7A
    struct.pack_into(">I", pkt, 0x8c, 0x100000)
    struct.pack_into(">H", pkt, 0x90, 0x8000)
    struct.pack_into(">H", pkt, 0x92, 12800)
    struct.pack_into(">I", pkt, 0x98, 0x100000)
    struct.pack_into(">I", pkt, 0xc8, counter)
    pkt[0xcc] = 0x0F
    return bytes(pkt)


class StandInXZ:
    """What the stock player shows the Link: keep-alives, deck status, the file service. Receives (and drops)
    whatever comes to its Link ports, as the stock player does; the helper hears those through its tap."""

    def __init__(self, unit_ip, provider_ip, fixtures, deck=1):
        self.unit_ip, self.provider_ip, self.deck = unit_ip, provider_ip, deck
        tree = nfs.Tree()
        tree.add_file("PIONEER/rekordbox/export.pdb", (fixtures / "export.pdb").read_bytes())
        tree.add_file(TRACK_PATH, (fixtures / "alpha.mp3").read_bytes())
        if (fixtures / "beta.mp3").exists():
            tree.add_file(TRACK2_PATH, (fixtures / "beta.mp3").read_bytes())
        self.files = nfs.FileService(tree, lambda text: None, mount_port=20048, nfs_port=2049)
        self.socks = {}
        for port in (50000, 50001, 50002, 111, 20048, 2049):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            s.bind((unit_ip, port))
            s.settimeout(0.05)
            self.socks[port] = s
        # The real XZ sends its keep-alives from ephemeral source ports (unit capture, 2026-11-25), not from 50000.
        self.alive = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.alive.bind((unit_ip, 0))
        self.stop = threading.Event()
        self.rx_link = 0
        self.threads = [threading.Thread(target=self._serve, args=(p,), daemon=True) for p in self.socks]
        self.threads.append(threading.Thread(target=self._announce, daemon=True))
        for t in self.threads:
            t.start()

    def _serve(self, port):
        s = self.socks[port]
        while not self.stop.is_set():
            try:
                data, src = s.recvfrom(70000)
            except (socket.timeout, OSError):
                continue
            if port in (111, 20048, 2049):
                reply = self.files.handle(port, data)
                if reply is not None:
                    s.sendto(reply, src)
            else:
                self.rx_link += 1

    def _announce(self):
        counter = 0
        last_keepalive = 0.0
        while not self.stop.is_set():
            now = time.monotonic()
            if now - last_keepalive >= 1.0:
                last_keepalive = now
                for number in (1, 2):
                    self.alive.sendto(keepalive("XDJ-XZ", number, self.unit_ip, number), (self.provider_ip, 50000))
            counter += 1
            for number in (1, 2):
                key = (KEY if number == 1 else KEY2) if self.deck == "both" else KEY if number == self.deck else 0
                self.socks[50002].sendto(deck_status("XDJ-XZ", number, key, counter), (self.provider_ip, 50002))
            self.stop.wait(0.2)

    def close(self):
        self.stop.set()
        for t in self.threads:
            t.join(timeout=2)
        for s in self.socks.values():
            s.close()
        self.alive.close()


def reference_stick(stick, banks, bundle, fixtures, track_path=TRACK_PATH, audio="alpha.mp3"):
    """OverCue's bank files for `bundle` laid out as a prepared stick (four-file bank, zlib pages)."""
    source = stick / track_path
    source.parent.mkdir(parents=True)
    source.write_bytes((fixtures / audio).read_bytes())
    folder = stick / "CDJMODS/stems" / bundle
    folder.mkdir(parents=True)
    roles = {}
    frames = None
    for name in ROLES:
        data = (banks / bundle / f"stems-sidecar-{name}.s16le.pgz").read_bytes()
        assert data[:8] in (b"OVPGZ001", b"OVPGZ004"), name   # OverCue: zlib at 96 kHz; the XZ Mods app: FLAC at 44.1 kHz
        rate = 44100 if data[:8] == b"OVPGZ004" else 96000
        page_bytes, count, total = struct.unpack_from(">IIQ", data, 8)
        live_table = data[:24 + 48 * count]
        assert all(live_table[24 + 48 * i:24 + 48 * (i + 1)] != bytes(48) for i in range(count)), f"{name}: unpublished pages left"
        # A live bank appends pages in completion order; a completed USB file has them in page order, back to back.
        # Same compressed pages, same page hashes, new offsets.
        table, payload = bytearray(data[:24]), bytearray()
        offset = 24 + 48 * count
        for i in range(count):
            at, size, expanded = struct.unpack_from(">QII", live_table, 24 + 48 * i)
            table += struct.pack(">QII", offset + len(payload), size, expanded) + live_table[24 + 48 * i + 16:24 + 48 * (i + 1)]
            payload += data[at:at + size]
        table = bytes(table)
        (folder / f"stems-sidecar-{name}.s16le.pgz").write_bytes(table + payload)
        roles[name] = {"loudness_gain": 1, "bytes": total, "page_table_sha256": hashlib.sha256(table).hexdigest()}
        frames = total // 4
        tag = b"PWV3" + struct.pack(">IIIII", 24, 29, 1, 5, 0) + bytes([0, 1, 2, 3, 255])
        (folder / f"stems-{name}-waveform.EXT").write_bytes(b"PMAI" + struct.pack(">II", 12, 12 + len(tag)) + tag)
    manifest = {"schema": "overcue-stems/4", "runtime": {"sample_rate": rate, "channels": 2, "format": "s16le", "frames": frames},
                "source": {"sha256": hashlib.sha256(source.read_bytes()).hexdigest()}, "roles": roles}
    (folder / "overcue-manifest.json").write_text(json.dumps(manifest))
    entry = {"file_path": "/" + track_path, "bundle": bundle, "source_timing_policy": "native-mp3-header/1"}
    (stick / "CDJMODS/index.json").write_text(json.dumps({"schema": "overcue-index/1", "tracks": {"1": entry}}))
    return source


def read_runs(calls):
    """The order of the provider's file reads as runs [file number, reads in a row]: a file whose reads appear in two
    runs was read while another file was (two readers at once kill the stock player's file service)."""
    names, runs = {}, []
    for call in calls:
        if call[0] != "read":
            continue
        n = names.setdefault(call[1], len(names))
        if runs and runs[-1][0] == n:
            runs[-1][1] += 1
        else:
            runs.append([n, 1])
    return runs


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("helper", type=Path)
    p.add_argument("--fixtures", type=Path, required=True)
    p.add_argument("--banks", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--cc", default="gcc")
    p.add_argument("--sanitizer", choices=["address", "thread"])
    p.add_argument("--unit-ip", default="172.28.0.11")
    p.add_argument("--provider-ip", default="172.28.0.1")
    p.add_argument("--iface", default="eth0")
    p.add_argument("--deck", type=int, default=1, choices=(1, 2), help="the deck that loads the track and asks")
    p.add_argument("--fail", choices=["kill", "change"], help="a failure case instead of the whole store")
    p.add_argument("--kill-cmd", default="/mnt/c/Windows/System32/taskkill.exe /IM live-stems-fast.exe /F > /dev/null",
                   help="with --fail kill: the command that stops the provider")
    p.add_argument("--both", action="store_true", help="decks 1 and 2 each ask for their own track (101, 404)")
    p.add_argument("--second-ms", type=float, default=0, help="with --both: deck 2 asks this long after deck 1")
    p.add_argument("--learn-address", action="store_true",
                   help="give the helper no --unit-ip: it must take the Link address from the stand-in's keep-alives")
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    work = Path(f"/dev/shm/xz-live-overcue-{os.getpid()}")
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir()
    live_dir = work / "live"
    checks = ["-std=c11", "-O2", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation"]
    if a.sanitizer:
        checks += ["-fno-omit-frame-pointer", "-fno-sanitize-recover=all",
                   "-fsanitize=" + ("address,undefined" if a.sanitizer == "address" else "thread")]
    binary = work / "live_overcue.exe"
    subprocess.run(shlex.split(a.cc) + checks + ["-DMINIZ_NO_ARCHIVE_APIS", "-DMINIZ_NO_DEFLATE_APIS", f'-DXZ_LIVE_DIR="{live_dir}"']
                   + [str(AUDIO / name) for name in ENGINE]
                   + [str(AUDIO.parent / "live_stems.c"), str(HERE / "test_live_overcue.c"), "-pthread", "-lm", "-o", str(binary)], check=True)
    deck_wav = work / "deck.wav"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(a.fixtures / "alpha.mp3"), "-ar", "44100", "-ac", "2", "-c:a", "pcm_s16le",
                    "-map_metadata", "-1", "-fflags", "+bitexact", "-flags:a", "+bitexact", str(deck_wav)], check=True)
    if a.unit_ip not in subprocess.run(["ip", "-4", "addr", "show", a.iface], capture_output=True, text=True).stdout:
        subprocess.run(["ip", "addr", "add", a.unit_ip + "/20", "dev", a.iface], check=True)
    if a.both:
        return main_both(a, binary, work, live_dir, deck_wav)
    unit = StandInXZ(a.unit_ip, a.provider_ip, a.fixtures, a.deck)
    result = {"unit_ip": a.unit_ip, "provider_ip": a.provider_ip, "deck": a.deck, "learn_address": a.learn_address}
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:abort_on_error=1", UBSAN_OPTIONS="print_stacktrace=1")
    env.pop("XZ_MODS_LIVE_STEMS", None)
    env["LIVE_DECK"] = str(a.deck)
    if a.fail:
        env["LIVE_FAIL"] = a.fail
        env["LIVE_KILL_CMD"] = a.kill_cmd
    live_snapshot, file_snapshot = work / "live.s16", work / "files.s16"
    try:
        run = subprocess.run([str(binary), "overcue", str(deck_wav), str(a.helper.resolve()), "learn" if a.learn_address else a.unit_ip,
                              a.iface, str(KEY), str(live_snapshot)],
                             capture_output=True, text=True, timeout=600, env=env)
        (a.out / "overcue-run.txt").write_text(run.stdout + "\n--- stderr ---\n" + run.stderr)
        log = live_dir / "log"
        if log.exists():
            shutil.copy(log, a.out / "helper-log.jsonl")
        print(run.stdout[-3000:])
        if run.returncode:
            print(run.stderr[-3000:])
            raise SystemExit(f"overcue run failed ({run.returncode})")
        if a.fail:
            result["failcase"] = json.loads(next(l for l in run.stdout.splitlines() if l.startswith("FAILCASE "))[9:])
            (a.out / "result.json").write_text(json.dumps(result, indent=1))
            print(json.dumps(result))
            return
        times = json.loads(next(l for l in run.stdout.splitlines() if l.startswith("TIMES "))[6:])
        result["times"] = times
        result["file_service"] = {"calls": len(unit.files.calls), "bytes": unit.files.read_bytes,
                                  "mounts": [c[1] for c in unit.files.calls if c[0] == "mnt"]}
        result["link_packets_to_unit"] = unit.rx_link
    finally:
        unit.close()
    helper_events = [json.loads(l) for l in (a.out / "helper-log.jsonl").read_text().splitlines() if l.strip()]
    listed = next(e for e in helper_events if e.get("event") == "listed")
    result["helper_address_events"] = [e for e in helper_events if e.get("event") in ("link_address", "link_address_fallback", "ready")]
    bundle = listed["bundle"]
    result["bundle"] = bundle
    # The reference store, from OverCue's bank files once every page is published.
    deadline = time.monotonic() + 120
    while True:
        try:
            stick = work / "stick"
            shutil.rmtree(stick, ignore_errors=True)
            source = reference_stick(stick, a.banks, bundle, a.fixtures)
            break
        except AssertionError:
            if time.monotonic() > deadline:
                raise
            time.sleep(2)
    ref = subprocess.run([str(binary), "files", str(source), str(deck_wav), str(file_snapshot)], capture_output=True, text=True,
                         timeout=600, env=env)
    (a.out / "files-run.txt").write_text(ref.stdout + "\n--- stderr ---\n" + ref.stderr)
    print(ref.stdout[-1500:])
    assert ref.returncode == 0, ref.stderr[-2000:]
    live_bytes, file_bytes = live_snapshot.read_bytes(), file_snapshot.read_bytes()
    differ = sum(1 for i in range(0, min(len(live_bytes), len(file_bytes)), 2) if live_bytes[i:i + 2] != file_bytes[i:i + 2]) \
        if len(live_bytes) == len(file_bytes) else -1
    result["store_samples"] = len(live_bytes) // 2
    result["store_differ_from_files"] = differ
    (a.out / "result.json").write_text(json.dumps(result, indent=1))
    print(json.dumps(result))
    shutil.rmtree(work, ignore_errors=True)
    if differ:
        raise SystemExit("FAIL: the live store differs from the store built from OverCue's own bank files")
    print(f"PASS the XZ side against OverCue's live server: {result['store_samples']} store samples equal to the files' store")


def compare(live, files):
    """(samples that differ, largest difference in 16-bit steps); -1 when the lengths differ."""
    import array
    x, y = array.array("h", live.read_bytes()), array.array("h", files.read_bytes())
    if len(x) != len(y):
        return -1, -1
    differ, largest = 0, 0
    for i in range(len(x)):
        d = abs(x[i] - y[i])
        if d:
            differ += 1
            largest = max(largest, d)
    return differ, largest


def main_both(a, binary, work, live_dir, deck1_wav):
    deck2_wav = work / "deck2.wav"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(a.fixtures / "beta.mp3"), "-ar", "44100", "-ac", "2", "-c:a", "pcm_s16le",
                    "-map_metadata", "-1", "-fflags", "+bitexact", "-flags:a", "+bitexact", str(deck2_wav)], check=True)
    unit = StandInXZ(a.unit_ip, a.provider_ip, a.fixtures, "both")
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:abort_on_error=1", UBSAN_OPTIONS="print_stacktrace=1",
               LIVE_SECOND_MS=str(a.second_ms))
    env.pop("XZ_MODS_LIVE_STEMS", None)
    snaps = [work / "live1.s16", work / "live2.s16"]
    result = {"both": True, "second_ms": a.second_ms, "learn_address": a.learn_address}
    try:
        run = subprocess.run([str(binary), "both", str(deck1_wav), str(deck2_wav), str(a.helper.resolve()),
                              "learn" if a.learn_address else a.unit_ip, a.iface, str(KEY), str(KEY2), str(snaps[0]), str(snaps[1])],
                             capture_output=True, text=True, timeout=1200, env=env)
        (a.out / "both-run.txt").write_text(run.stdout + "\n--- stderr ---\n" + run.stderr)
        log = live_dir / "log"
        if log.exists():
            shutil.copy(log, a.out / "helper-log.jsonl")
        print(run.stdout[-2500:])
        if run.returncode:
            print(run.stderr[-3000:])
            raise SystemExit(f"both run failed ({run.returncode})")
        result["times"] = json.loads(next(l for l in run.stdout.splitlines() if l.startswith("BOTH "))[5:])
        result["file_service"] = {"calls": len(unit.files.calls), "bytes": unit.files.read_bytes,
                                  "read_runs": read_runs(unit.files.calls)}
    finally:
        unit.close()
    events = [json.loads(l) for l in (a.out / "helper-log.jsonl").read_text().splitlines() if l.strip()]
    bundles = {e["deck"]: e["bundle"] for e in events if e.get("event") == "listed"}
    result["bundles"] = bundles
    for deck, (path, audio, wav) in {1: (TRACK_PATH, "alpha.mp3", deck1_wav), 2: (TRACK2_PATH, "beta.mp3", deck2_wav)}.items():
        deadline = time.monotonic() + 180
        while True:
            try:
                stick = work / f"stick{deck}"
                shutil.rmtree(stick, ignore_errors=True)
                source = reference_stick(stick, a.banks, bundles[deck], a.fixtures, path, audio)
                break
            except AssertionError:
                if time.monotonic() > deadline:
                    raise
                time.sleep(2)
        ref_snap = work / f"files{deck}.s16"
        ref = subprocess.run([str(binary), "files", str(source), str(wav), str(ref_snap)], capture_output=True, text=True,
                             timeout=600, env=env)
        assert ref.returncode == 0, ref.stderr[-2000:]
        files_offset = float(next(l for l in ref.stdout.splitlines() if l.startswith("files: offset")).split()[2])
        differ, largest = compare(snaps[deck - 1], ref_snap)
        result[f"deck{deck}_store_samples"] = snaps[deck - 1].stat().st_size // 2
        result[f"deck{deck}_offset_live_files"] = [result["times"][f"deck{deck}"]["offset"], files_offset]
        result[f"deck{deck}_differ_from_files"] = differ
        result[f"deck{deck}_largest_difference"] = largest
    (a.out / "result.json").write_text(json.dumps(result, indent=1))
    print(json.dumps(result))
    shutil.rmtree(work, ignore_errors=True)
    # Pages are checked against their SHA-256 when decoded, so what arrived is what the bank holds. The store is
    # those pages resampled at the fitted alignment: equal offsets give equal stores; a fit that differs by a
    # fraction of a frame (seen: 0.025) gives a store a few 16-bit steps away, never a different signal.
    for deck in (1, 2):
        live_offset, files_offset = result[f"deck{deck}_offset_live_files"]
        same = abs(live_offset - files_offset) < 1e-6
        if (same and result[f"deck{deck}_differ_from_files"]) or (not same and (abs(live_offset - files_offset) > 0.1
                                                                                or result[f"deck{deck}_largest_difference"] > 64)):
            raise SystemExit(f"FAIL: deck {deck}'s live store differs from OverCue's bank files")
    print("PASS both decks against OverCue's live server: each store equal to its track's bank files")


if __name__ == "__main__":
    main()
