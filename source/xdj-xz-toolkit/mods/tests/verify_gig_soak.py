#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A virtual four-hour gig, compressed: the real mods code in one process, under ASan+UBSan+LSan or TSan.

Real: the shell runtime with its worker, library openers, lists, search, artwork and picker (shell_runtime.c), USB STOP,
pulls and EJECT (usb_release.c, usb_stock.c), decks 3/4 with their workers, RAM copies, stems, cue store and connector
(extra_decks.c, extra_player.c, ram/extra.c, extra_stems.c), the stems of decks 1/2 (audio/runtime.c), the recorder's
readers and the tracklist. Simulated (tests/gig_soak/): the stock player, the sticks and their mounts, the loopback
cable. Not in it: ui_runtime.c's own CLASSIC screen, runtime.c's key hooks, the RAM copies of decks 1/2, DJ Link.

The clock is real; what is compressed is the plan: the tracks, pulls and recordings of --hours in --seconds, and
MASTER REC's audio, which runs hours/seconds times faster so that its three-hour file change comes up.

    python3 tests/verify_gig_soak.py [--sanitizer address,undefined|thread|none] [--seconds 360] [--seed 1]
                                     [--sticks DIR] [--out DIR]

--sticks keeps the generated sticks (13,000 tracks on two of them) and uses them again; one run at a time may use a
folder. Linux only, as root or with a writable /media: the mods know sticks by /media/usb1 and /media/usb2. Exit 77
(skipped) when /media cannot be used or already holds sticks. GIG_LOG=1 prints the mods' log.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
MODS = Path(__file__).resolve().parents[1]
HERE = MODS / 'tests/gig_soak'
sys.path.insert(0, str(MODS / 'shell'))
from shell_sources import SHELL_SOURCES  # noqa: E402

PARTS = ['tests/gig_soak/' + name for name in ('soak.c', 'kernel.c', 'stock.c', 'shell_part.c', 'usb_part.c', 'rec_part.c')]
SOURCES = [
    'shell_runtime_core.c', 'shell_model.c', 'shell_library.c', 'usb_folders.c', 'usb_file_info.c', 'shell_playlists.c',
    'shell_mysettings.c', 'my_settings.c', 'shell_analysis.c', 'shell_utility.c', 'shell_artwork.c', 'pdb/pdb.c',
    'onelib/onelib.c', 'onelib/onelib_crypto.c', *('shell/' + name for name in SHELL_SOURCES),
    'extra_decks.c', 'extra_player.c', 'extra_stems.c', 'extra_cue_store.c', 'deck_select.c', 'anlz_extra.c', 'usb_stock.c',
    'ram/budget.c', 'ram/cache.c', 'ram/file.c', 'ram/extra.c', 'key/keyshift.c', 'key/control.c',
    'ui/layered_wave_source.c', 'ui/layered_wave.c',
    'audio/runtime.c', 'audio/native_reader.c', 'audio/trace.c', 'audio/stem_cache.c', 'audio/stem_mix.c', 'audio/stem_decode.c',
    'audio/overcue_file.c', 'audio/foreign_stems.c', 'audio/stem_media.c', 'audio/stem_mp3.c', 'audio/overcue_stream.c',
    'audio/stem_wave.c', 'audio/stem_pool.c', 'audio/vendor/miniz/miniz_tinfl.c', 'audio/vendor/sha256/sha256.c',
    'tracklist.c', 'tracklist_file.c', 'tracklist_runtime.c', 'recorder_state.c', 'recorder_poll.c', 'xz_thread.c', 'xz_md5.c']
# What one unit needs of its own: a function another part of the gig stands in for, a node the test may stat.
UNIT = {'usb_stock.c': ['-Dxz_usb_stock_port=player_usb_stock_port'],
        'extra_decks.c': ['-DUSB_MAJOR=1', '-DXZ_EXTRA_SHM_DIR="/nonexistent"', '-DPOLL_DOWN_MS=200']}
WRAPPED = ['read', 'pread', 'pread64', 'write', 'fread', 'fwrite', 'fsync', 'fdatasync', 'sync', 'pthread_attr_setaffinity_np']
# Known and harmless, in code decks 1 and 2 share: see tests/verify_extra_stems.py.
# xz_tracklist_status_json reads the sampler's and the writer's plain counters (tracklist_runtime.h xz_tracklist_proof).
# xz_late_recent copies another thread's diagnostic ring and takes the copy only when its counter did not move (late_trail.h).
# doubles_step, roll_second and xz_shell_runtime_screen: an int the shell writes under its lock and one other thread looks
# at without it, to decide whether to take the lock (doubles) or to show a counter.
# artwork_ready_cb sets the shell's int repaint flag without the shell's lock; the frame also compares the artwork's revision.
SUPPRESSED = ('race:xz_oc_stream_diag\nrace:drflac__init_cpu_caps\nrace:xz_tracklist_status_json\n'
              'race:xz_late_recent\nrace:artwork_ready_cb\nrace:doubles_step\nrace:roll_second\n'
              'race:xz_shell_runtime_screen\n')


def build(folder, sanitizer, jobs):
    flags = ['-std=gnu11', '-U_FORTIFY_SOURCE', '-g', '-O1', '-UNDEBUG', '-pthread', '-fno-omit-frame-pointer', '-DMINIZ_NO_ARCHIVE_APIS',
             '-DMINIZ_NO_DEFLATE_APIS', '-I' + str(MODS), '-I' + str(MODS / 'audio'), '-I' + str(MODS / 'ram')]
    if sanitizer != 'none':
        flags += ['-fsanitize=' + sanitizer, '-fno-sanitize-recover=all']
    ours = ['-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-Wno-unused-function', '-Wno-format-truncation',
            '-Wno-unused-parameter', '-Wno-sign-compare', '-Wno-type-limits', '-Wno-tsan']

    # With --out, what is there is used again when it was made the same way from files that did not change.
    way, same = folder / 'flags', ' '.join([*flags, str(UNIT)])
    if not way.exists() or way.read_text() != same:
        for old in folder.glob('*.o'):
            old.unlink()
        way.write_text(same)

    def current(unit, target):
        made_from = target.with_suffix('.d')
        if not target.exists():
            return False
        if not made_from.exists():
            subprocess.run(['gcc', *flags, *UNIT.get(unit, []), '-MM', '-MF', str(made_from), str(MODS / unit)], check=True)
        names = made_from.read_text().split(':', 1)[1].replace('\\\n', ' ').split()
        return all(Path(n).exists() and Path(n).stat().st_mtime < target.stat().st_mtime for n in names)

    def one(unit):
        target = folder / (unit.replace('/', '_') + '.o')
        extra = ours if unit in PARTS else ['-w']
        if current(unit, target):
            return str(target)
        done = subprocess.run(['gcc', *flags, *extra, *UNIT.get(unit, []), '-MMD', '-c', str(MODS / unit), '-o', str(target)],
                              capture_output=True, text=True)
        if done.returncode:
            raise SystemExit(f'{unit}:\n{done.stderr[:6000]}')
        return str(target)

    with ThreadPoolExecutor(jobs) as pool:
        objects = list(pool.map(one, PARTS + SOURCES))
    binary = folder / 'gig-soak'
    linked = subprocess.run(['gcc', *flags, *objects, '-Wl,' + ','.join('--wrap=' + name for name in WRAPPED), '-ldl', '-lm',
                             '-o', str(binary)], capture_output=True, text=True)
    if linked.returncode:
        raise SystemExit(linked.stderr[:6000])
    return binary


def put_back(sticks):
    """A run that died leaves sticks at their mount points or in dead/: back to the store, known by their marker."""
    if not (sticks / 'sticks.txt').exists():
        return
    names = [line.split()[0] for line in (sticks / 'sticks.txt').read_text().splitlines()]
    away = [*Path('/media/usb1').glob('*'), *Path('/media/usb2').glob('*'), *(sticks / 'dead').glob('*')]
    for name in names:
        for place in away:
            if (place / f'.gig-{name}').exists() and not (sticks / 'store' / name).exists():
                place.rename(sticks / 'store' / name)


def usable_media():
    media = Path('/media')
    try:
        for port in ('usb1', 'usb2'):
            (media / port).mkdir(parents=True, exist_ok=True)
            if any((media / port).iterdir()):
                return f'/media/{port} is not empty'
            probe = media / port / '.gig'
            probe.touch()
            probe.unlink()
    except OSError as error:
        return str(error)
    return None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--sanitizer', default='address,undefined', help='address,undefined (default), thread or none')
    p.add_argument('--seconds', type=int, default=360)
    p.add_argument('--hours', type=float, default=4)
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--tracks', type=int, default=13000)
    p.add_argument('--sticks', type=Path, help='keep the generated sticks here and use them again')
    p.add_argument('--out', type=Path, help='keep the build here')
    p.add_argument('--jobs', type=int, default=min(6, os.cpu_count() or 1))
    p.add_argument('--build-only', action='store_true')
    p.add_argument('--story', help='one short story instead of the gig (soak_main.inc, stories)')
    a = p.parse_args()
    problem = None if sys.platform == 'linux' else 'needs Linux'
    if not problem and a.sticks and not a.build_only:
        put_back(a.sticks.resolve())
    problem = problem or (None if a.build_only else usable_media())
    if problem:
        print('SKIPPED: ' + problem)
        sys.exit(77)
    with tempfile.TemporaryDirectory(prefix='xz-gig-') as temporary:
        folder = a.out.resolve() if a.out else Path(temporary) / 'build'
        folder.mkdir(parents=True, exist_ok=True)
        binary = build(folder, a.sanitizer, a.jobs)
        print('built', binary, flush=True)
        if a.build_only:
            return
        sticks = a.sticks.resolve() if a.sticks else Path(temporary) / 'sticks'
        if not (sticks / 'sticks.txt').exists():
            subprocess.run([sys.executable, str(HERE / 'make_sticks.py'), str(sticks), '--tracks', str(a.tracks)], check=True)
        for made in ('block', 'params', 'dead'):  # of the run before
            shutil.rmtree(sticks / made, ignore_errors=True)
        (folder / 'suppressed').write_text(SUPPRESSED)
        environment = dict(os.environ, TSAN_OPTIONS=f"suppressions={folder / 'suppressed'} halt_on_error=0 second_deadlock_stack=1",
                           ASAN_OPTIONS='detect_leaks=1:quarantine_size_mb=32', UBSAN_OPTIONS='print_stacktrace=1')
        # ThreadSanitizer needs a fixed address space layout on recent kernels.
        fixed = ['setarch', platform.machine(), '-R'] if a.sanitizer == 'thread' else []
        try:
            ran = subprocess.run([*fixed, str(binary), str(sticks), '--seconds', str(a.seconds), '--seed', str(a.seed),
                                  '--hours', str(a.hours), *(['--story', a.story] if a.story else [])], env=environment, timeout=a.seconds * 4 + 900)
        finally:
            put_back(sticks)
        sys.exit(ran.returncode)


if __name__ == '__main__':
    main()
