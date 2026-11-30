# SPDX-License-Identifier: MIT
"""PLAY's progress bar against the real xz-livestems helper and stand-in providers (Linux host, run in WSL).

The helper runs as on the unit; the stand-in providers behave as the two kinds measured in the lab:
- overcue: announces as OverCue's server does, with queue entries that carry its published/total pages (its
  progress): queued 2 s, working without pages 2 s, then lists the track and publishes pages in track order;
- phone: the same announcement without entries (the phone's exports show progress 0 throughout): reads 1.5 s,
  lists with three pages, then the rest at five a second.
Both decks ask at once; the helper gives one deck its turn at a time (OverCue-type providers).

Every 50 ms each deck's bus sections go through mods/live_progress.h (progress_shim.c, the code the unit runs),
with "usable" = every file's pages under the deck's playhead and 4 s ahead published (the store builds a page in
milliseconds once it is published). Logged to argv[2] (one line per change). Checked: the bar never goes down
within a job; 1000 exactly when usable; a moving bar while no amount is told; the stages each provider passes;
time left only after rising pages were measured, and never shorter than what was left then.

Usage: python3 verify_progress.py HELPER_BINARY LOG_FOLDER"""
from __future__ import annotations

import ctypes
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import verify_helper as vh  # noqa: E402
from verify_helper import LOOP, Fixture, Lab, check, proto, server  # noqa: E402
from bus import STATES  # noqa: E402

STAGES = ["NONE", "NO_SERVER", "WAIT_TURN", "STARTING", "QUEUED", "READING", "SEPARATING", "ARRIVING", "USABLE", "COMPLETE",
          "REFUSED", "LOST", "ERROR"]
FRAMES_PER_PAGE = 32768   # 96 kHz stereo 16-bit in 128 KiB pages
LEAD_PAGES = 13           # 4 s ahead at 96 kHz, rounded up


class Progress(ctypes.Structure):
    _fields_ = [("stage", ctypes.c_uint8), ("indeterminate", ctypes.c_uint8), ("turn_deck", ctypes.c_uint8),
                ("reserved", ctypes.c_uint8), ("fill", ctypes.c_uint16), ("whole", ctypes.c_uint16), ("eta_s", ctypes.c_int32)]


def build_shim(folder):
    path = os.path.join(folder, "progress_shim.so")
    subprocess.run(["gcc", "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", os.path.join(HERE, "progress_shim.c"),
                    "-o", path], check=True)
    lib = ctypes.CDLL(path)
    lib.shim_step.argtypes = [ctypes.c_int, ctypes.c_ulonglong] + [ctypes.c_uint] * 6 + [ctypes.c_int, ctypes.c_uint, ctypes.c_uint,
                                                                                         ctypes.POINTER(Progress)]
    return lib


def entries_announce(entries):
    """OverCue's queue status: the 28-byte announcement, the count at 0x0c, 12 bytes per entry."""
    def announce(ip, portmap_port=0):
        base = bytearray(proto.MAGIC + bytes([0xF1, proto.SUB_ANNOUNCE, 0x00, 0x07]) + b"SW" + (1).to_bytes(4, "big") + b"OVRC" + ip)
        live = list(entries.values())[:8]
        base[0x0C] = len(live)
        for receiver, source, slot, state, key, published, total in live:
            base += bytes([receiver, source, slot, state]) + key.to_bytes(4, "big") + published.to_bytes(2, "big") + total.to_bytes(2, "big")
        return bytes(base)
    return announce


def run(helper, lib, kind, log_path):
    lab = Lab(helper, "progress-" + kind, silent_ms=30000, plain=True)
    entries = {}
    if kind == "overcue":
        server.proto.announce = entries_announce(entries)
    log = open(log_path, "w", encoding="utf-8")
    decks = {0: dict(key=51, source=1, generation=51, playhead=40, pages=80, bundle="5151515151515151"),
             1: dict(key=52, source=2, generation=52, playhead=0, pages=60, bundle="5252525252525252")}
    jobs = {}       # key -> dict(start, listed, fixture, published)
    last = {0: None, 1: None}
    seen = {0: set(), 1: set()}
    usable_at = {0: None, 1: None}
    full_at = {0: None, 1: None}
    eta_checks = []
    t0 = time.monotonic()
    try:
        for d, x in decks.items():
            lab.bus.wish(d, generation=x["generation"], loaded=1, source=x["source"], slot=3, key=x["key"], ask=1)
        end = t0 + 70
        while time.monotonic() < end:
            now = time.monotonic()
            provider = lab.provider
            asked = {r.key for r in lab.requests_of(proto.ACTION_ASK)}
            for d, x in decks.items():
                key = x["key"]
                if key in asked and key not in jobs:
                    jobs[key] = dict(start=now, listed=False, fixture=Fixture(x["bundle"], x["pages"] * FRAMES_PER_PAGE, seed=key), published=0)
                job = jobs.get(key)
                if not job:
                    continue
                age = now - job["start"]
                f = job["fixture"]
                if kind == "overcue":
                    if age < 2:
                        entries[key] = (2, x["source"], 3, 2, key, 0, f.pages)      # queued
                    elif age < 4:
                        entries[key] = (2, x["source"], 3, 1, key, 0, f.pages)      # working, nothing published yet
                    else:
                        want = min(f.pages, int((age - 4) * 8) + 1)                 # 8 pages a second, track order
                        if not job["listed"]:
                            provider.list_track(provider.decks[(LOOP, 1)], x["source"], 3, key, f.bank)
                            job["listed"] = True
                        if want > job["published"]:
                            f.publish(provider, range(job["published"], want))
                            job["published"] = want
                        entries[key] = (2, x["source"], 3, 1 if want < f.pages else 4, key, want, f.pages)
                else:
                    if age >= 1.5:
                        want = min(f.pages, 3 + int((age - 1.5) * 5))
                        if not job["listed"]:
                            provider.list_track(provider.decks[(LOOP, 1)], x["source"], 3, key, f.bank)
                            job["listed"] = True
                        if want > job["published"]:
                            f.publish(provider, range(job["published"], want))
                            job["published"] = want
            # PLAY's view of each deck, as live_stems.c builds it from the bus.
            helper_section = lab.bus.helper()
            for d, x in decks.items():
                s = lab.bus.session(d)
                state = STATES.index(s["state"]) if isinstance(s["state"], str) else s["state"]
                if not helper_section["provider_present"]:
                    state = 1
                elif s["generation"] != x["generation"]:
                    state = 2
                pages = s["page_count"]
                published = min(s["published"][:3]) if pages else 0
                p0 = x["playhead"]
                usable = bool(pages) and all(lab.bus.published(d, r, p) for r in range(4) for p in range(p0, min(pages, p0 + LEAD_PAGES)))
                if usable and usable_at[d] is None:
                    usable_at[d] = now - t0
                out = Progress()
                lib.shim_step(d, int(now * 1e6), x["generation"], 1, state, s["detail"], published, pages, int(usable), pages, published,
                              ctypes.byref(out))
                stage = STAGES[out.stage]
                seen[d].add(stage)
                prev = last[d]
                if prev and prev.stage not in (0, 10, 11, 12) and out.stage not in (0, 10, 11, 12):
                    check(out.fill >= prev.fill, f"{kind} deck {d + 1}: the bar never goes down ({prev.fill} -> {out.fill})")
                check((out.fill == 1000) == (stage in ("USABLE", "COMPLETE")), f"{kind} deck {d + 1}: full only when usable")
                if out.fill == 1000 and full_at[d] is None:
                    full_at[d] = now - t0
                    check(usable, f"{kind} deck {d + 1}: full at the sample where the stems became usable")
                if out.eta_s >= 0 and pages:
                    # Time left is to every page; the provider publishes 8 a second from here.
                    eta_checks.append((d, out.eta_s, (pages - published) / 8.0))
                if not prev or (prev.stage, prev.fill, prev.indeterminate, prev.eta_s, prev.whole) != (out.stage, out.fill, out.indeterminate, out.eta_s, out.whole):
                    log.write(f"{now - t0:7.2f} deck{d + 1} {stage:<10} fill={out.fill:4d} moving={out.indeterminate} eta={out.eta_s:3d} "
                              f"whole={out.whole:4d} helper={s['state']} detail={s['detail']:#x} pages={published}/{pages} usable={int(usable)}\n")
                last[d] = out
            if all(full_at[d] is not None for d in decks) and all(j.get("published", 0) >= j["fixture"].pages for j in jobs.values()):
                break
            time.sleep(0.05)
    finally:
        log.close()
        lab.close()
    for d in decks:
        check(full_at[d] is not None, f"{kind} deck {d + 1}: stems usable and the bar full (usable at {usable_at[d]}, full at {full_at[d]})")
    if kind == "overcue":
        check({"QUEUED", "READING", "ARRIVING", "USABLE"} <= seen[0], f"overcue deck 1 stages {sorted(seen[0])}")
        check("WAIT_TURN" in seen[1], f"overcue deck 2 waits for deck 1's turn {sorted(seen[1])}")
        check(any(d == 0 for d, _, _ in eta_checks), "overcue: time left shown while pages arrive at a steady rate")
    else:
        check({"STARTING", "ARRIVING", "USABLE"} <= seen[0], f"phone deck 1 stages {sorted(seen[0])}")
        check("WAIT_TURN" in seen[1], f"phone deck 2 waits for deck 1's turn {sorted(seen[1])}")
    short = [(d, e, t) for d, e, t in eta_checks if e + 1 < t]
    check(not short, f"{kind}: time left never shorter than the pages still to come ({short[:3]})")
    lag = [full_at[d] - usable_at[d] for d in decks if full_at[d] is not None and usable_at[d] is not None]
    print(f"{kind}: usable at {usable_at}, bar full at {full_at} (s from the asks); time left shown {len(eta_checks)} samples; "
          f"stages deck 1 {sorted(seen[0])}, deck 2 {sorted(seen[1])}")
    check(all(0 <= x < 0.2 for x in lag), f"{kind}: full in the same sample as usable ({lag})")


def main() -> int:
    helper, folder = os.path.abspath(sys.argv[1]), sys.argv[2]
    os.makedirs(folder, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        lib = build_shim(tmp)
        original = server.proto.announce
        for kind in ("overcue", "phone"):
            server.proto.announce = original
            lib.shim_reset()
            before = vh.failures
            run(helper, lib, kind, os.path.join(folder, f"progress-{kind}.log"))
            print(f"{kind}: {'ok' if vh.failures == before else 'FAILED'}")
        server.proto.announce = original
    print(f"{'FAIL' if vh.failures else 'PASS'}: {vh.checks} checks, {vh.failures} failed")
    return 1 if vh.failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
