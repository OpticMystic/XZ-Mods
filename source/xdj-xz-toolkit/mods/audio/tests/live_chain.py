# SPDX-License-Identifier: MIT
"""The provider's side of test_live_chain.c: builder/live_stems_server.Provider on loopback, serving a fixture's
own stem files page by page when the test asks for them through marker files.

Linux only (the helper and the player half are Linux programs); everything stays on 127.0.0.1."""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOOLKIT = HERE.parents[2]
sys.path.insert(0, str(TOOLKIT))
from builder import live_stems_proto as proto  # noqa: E402
from builder import live_stems_server as server  # noqa: E402

LOOP = '127.0.0.1'
FIRST_PAGES = 14          # as in test_live_chain.c
BUNDLE = 'c4a1c4a1c4a1c4a1'
KEY, KEY_REFUSED, KEY_AUTO = 4242, 777, 4243


def bank_of(bundle_folder: Path):
    """An empty bank shaped like the fixture's four stem files, and their pages to publish into it."""
    pages = []
    described = None
    for name in proto.ROLE_FILES:
        pgz, file_pages = proto.split_pgz((bundle_folder / name).read_bytes())
        assert described in (None, (pgz.codec, pgz.page_count, pgz.total_bytes)), 'the four files must agree'
        described = (pgz.codec, pgz.page_count, pgz.total_bytes)
        pages.append(file_pages)
    codec, _count, total = described
    return proto.Bank.empty(BUNDLE, total // 4, codec), pages


def compare_wave(wave_out: Path, bundle_folder: Path, label: str, frames: int, rate: int) -> None:
    """The live stem waveform the chain drew from its store against the app's prepared waveform of the same stems
    (builder/stem_waveforms.py on the bundle's own role files, at their own rate). Needs numpy and scipy."""
    try:
        import tempfile
        import numpy as np
        from builder import stem_waveforms as sw
        sys.path.insert(0, str(HERE))
    except ImportError:
        print(f'SKIP live stem waveform against the prepared one ({label}): no numpy/scipy here')
        return
    live = np.fromfile(wave_out, np.uint8).reshape(-1, 3).astype(int)
    heights = []
    with tempfile.TemporaryDirectory() as tmp:
        for stem in sw.STEMS:
            raw = Path(tmp) / f'{stem}.raw'
            sw._expand_role(bundle_folder / f'stems-sidecar-{stem}.s16le.pgz', frames, raw, rate)
            detail, _ = sw.analyse(np.fromfile(raw, '<i2').reshape(-1, 2), 1 / 65536, rate)
            heights.append(np.minimum(255, detail.astype(int).sum(axis=1)))
    prepared = np.stack(heights, axis=1)
    # As the screen draws them (normalized, shell_runtime_core.c), within the tolerance of verify_stem_wave.py
    # (REPORT section 9): the unit's analysis is cheaper than the app's, so heights may differ a little; columns not.
    import verify_stem_wave as vsw
    lag, d = vsw.lined_up(vsw.drawn(prepared), vsw.drawn(live))
    p99 = float(np.percentile(d, 99))
    print(f'live stem waveform against the prepared one ({label}): {len(live)} and {len(prepared)} columns; best at a shift of '
          f'{lag} columns ({lag * 1000 / 150:.1f} ms, the store alignment); drawn heights mean diff {d.mean():.2f}, 99th percentile '
          f'{p99:.0f}, max {int(d.max())} of 255 (tolerance mean {vsw.TOLERANCE_MEAN}, p99 {vsw.TOLERANCE_P99})')
    assert abs(len(live) - len(prepared)) <= 1 + abs(lag), 'same track length'
    assert lag == 0, 'the live waveform sits on the columns of the prepared one'
    assert p99 <= vsw.TOLERANCE_P99 and d.mean() <= vsw.TOLERANCE_MEAN, 'the live waveform looks as the prepared one'


def run(helper: Path, compiler: list, checks: list, engine: list, live_stems_c: Path, source: Path, bundle_folder: Path,
        root: Path, environment: dict, label: str):
    live_dir = Path(f'/dev/shm/xz-livestems-chain-{os.getpid()}-{label}')
    shutil.rmtree(live_dir, ignore_errors=True)
    binary = root / f'live_chain_{label}.exe'
    subprocess.run(compiler + checks + ['-DMINIZ_NO_ARCHIVE_APIS', '-DMINIZ_NO_DEFLATE_APIS', f'-DXZ_LIVE_DIR="{live_dir}"',
                                        '-DXZ_LIVE_STALE_HEARTBEAT_US=2500000u', '-DXZ_LIVE_RESTART_US=3000000u']
                   + engine + [str(HERE.parent / 'stem_wave.c'), str(live_stems_c), str(HERE / 'test_live_chain.c'), '-pthread', '-lm', '-o', str(binary)], check=True)

    base = 30000 + (os.getpid() * 7 + sum(label.encode())) % 2000
    ports = server.Ports(control=base, announce=0, portmap=base + 1, mount=base + 2, nfs=base + 3)
    helper_control = base + 4
    bank, pages = bank_of(bundle_folder)
    count = bank.page_count
    assert count > FIRST_PAGES
    requests, events = [], []
    provider = server.Provider(LOOP, ports, log=lambda event, fields: events.append((event, fields)))
    decks = {device: provider.add_deck(LOOP, device, control_port=helper_control, announce_port=helper_control) for device in (1, 2)}

    def on_request(deck, request):
        requests.append((deck.device, request))
        if request.action == proto.ACTION_ASK and request.key in (KEY, KEY_AUTO):
            listing = provider.listing_for(deck.ip, deck.device)
            if not listing or listing.key != request.key:
                provider.list_track(deck, request.source, request.slot, request.key, bank)
        elif request.action == proto.ACTION_CANCEL:
            provider.unlist(deck.ip, deck.device)

    provider.on_request = on_request
    provider.start()
    stop = threading.Event()
    failed = []

    def publish(role, page):
        with provider.lock:
            bank.files[role].publish(page, *pages[role][page])

    def until(predicate):
        while not stop.is_set():
            if predicate():
                return True
            time.sleep(0.02)
        return False

    def feeder():
        try:
            if not until((live_dir / 'go-mix').exists):
                return
            for page in range(count):
                publish(3, page)
            if not until((live_dir / 'go-first').exists):
                return
            for page in range(FIRST_PAGES):
                publish(0, page)
                publish(1, page)
            for page in reversed(range(FIRST_PAGES)):
                publish(2, page)
                time.sleep(0.02)
            if not until((live_dir / 'go-rest').exists):
                return
            for page in reversed(range(FIRST_PAGES, count)):
                for role in range(3):
                    publish(role, page)
                if page % 4 == 0:
                    time.sleep(0.02)
            whole = proto.FLAG_LOADED | proto.FLAG_BOUND | proto.FLAG_ALL_RESIDENT
            if not until(lambda: decks[1].confirmed and decks[1].confirmed.flags == whole and decks[1].confirmed.bundle == BUNDLE
                         and decks[1].confirmed.key == KEY and (decks[1].confirmed.total, decks[1].confirmed.required,
                                                                decks[1].confirmed.resident) == (count, count, count)):
                return
            (live_dir / 'seen-resident').touch()
            if not until(lambda: any(d == 1 and r.action == proto.ACTION_CANCEL and r.key == KEY for d, r in list(requests))):
                return
            (live_dir / 'seen-cancel').touch()
        except Exception as error:  # reported by the caller
            failed.append(repr(error))

    thread = threading.Thread(target=feeder, daemon=True)
    thread.start()
    wave_out = root / f'live_wave_{label}.bin'
    child_environment = dict(environment, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1', UBSAN_OPTIONS='print_stacktrace=1',
                             XZ_LIVE_WAVE_OUT=str(wave_out))
    try:
        subprocess.run([str(binary), 'chain', str(source), str(helper), str(helper_control), BUNDLE],
                       check=True, timeout=420, env=child_environment)
        compare_wave(wave_out, bundle_folder, label, bank.frames, 44100 if bank.codec == 4 else 96000)
    except BaseException:
        log = live_dir / 'log'
        if log.exists():
            print('helper log (tail):\n' + '\n'.join(log.read_text(errors='replace').splitlines()[-25:]))
        print('provider events (tail):', events[-12:])
        raise
    finally:
        stop.set()
        thread.join(timeout=3)
        provider.close()
        shutil.rmtree(live_dir, ignore_errors=True)

    def of(action, device, key):
        return [r for d, r in requests if d == device and r.action == action and r.key == key]

    problems = list(failed)
    asks = of(proto.ACTION_ASK, 1, KEY)
    if not asks or any((r.source, r.slot, r.deck) != (1, 3, 1) for r in asks):
        problems.append(f'asks for the track: {asks}')
    refused = of(proto.ACTION_ASK, 2, KEY_REFUSED)
    if not refused or any((r.source, r.slot, r.deck) != (2, 2, 2) for r in refused):
        problems.append(f'asks from the other deck: {refused}')
    if not of(proto.ACTION_CANCEL, 2, KEY_REFUSED):
        problems.append('the other deck\'s cancel never arrived')
    if not of(proto.ACTION_CANCEL, 1, KEY):
        problems.append('the track change did not cancel')
    if not of(proto.ACTION_ASK, 1, KEY_AUTO):
        problems.append('the automatic mode did not ask')
    if of(proto.ACTION_ASK, 1, 5000):
        problems.append('a track with prepared stems was asked for')
    if decks[1].rejected or decks[2].rejected or provider.stats['refused']:
        problems.append(f'confirmations rejected {decks[1].rejected}/{decks[2].rejected}, requests refused {provider.stats["refused"]}')
    if not decks[1].confirmations or not decks[2].confirmations:
        problems.append('a deck never confirmed a probe')
    if problems:
        raise SystemExit('FAIL live stems chain (' + label + '): ' + '; '.join(problems))
    print(f'PASS live stems chain, provider side ({label}): {len(requests)} requests, {provider.stats["nfs_reads"]} file reads, '
          f'{decks[1].confirmations + decks[2].confirmations} confirmations, none rejected')
