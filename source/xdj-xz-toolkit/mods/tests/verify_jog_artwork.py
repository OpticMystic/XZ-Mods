#!/usr/bin/env python3
"""JOG DISPLAY MODE and album covers on the jog displays of DECK 3 and 4 (Linux; offline, no device).

Runs side by side: the display model test (ASan/UBSan, with and without the proof build, and the AUTO-prefers-ARTWORK
build), the shell's request test (ASan/UBSan), both under qemu for ARMv7 when the cross compiler is there, the
real-time lock list, and --mutants, which breaks the code one line at a time and wants every break caught.
--tsan adds the thread sanitizer (needs address randomisation control: docker --security-opt seccomp=unconfined).
The file checks on the artwork worker are in verify_shell_artwork.py.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'shell'))
from shell_sources import SHELL_SOURCES  # noqa: E402

ASAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
WARN = ['-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-pthread']
QEMU = ['qemu-arm', '-L', '/usr/arm-linux-gnueabi']
# (file, text, replacement, what it breaks). Each text occurs once.
MUTANTS = [
    ('jog_display_runtime.c', 'slot->key.content==d->jog_content_epoch&&', '', 'cover of an earlier load accepted'),
    ('jog_display_runtime.c', 'slot->key.source==d->source&&', '', 'cover of the other stick accepted'),
    ('jog_display_runtime.c', 'slot->key.media_generation==d->timeline.media_generation', '1', 'cover of a pulled stick accepted'),
    ('jog_display_runtime.c', ' if(art.state==XZ_JD_ART_READY)atomic_flag_clear_explicit(&jd_art_slot[side_idx].busy,memory_order_release);\n', '',
     'slot never released'),
    ('jog_display_runtime.c', 'for(int i=0;i<XZ_EXTRA_DECKS;i++)(void)xz_jog_display_runtime_set_artwork(i,NULL,NULL,0);', '', 'stop keeps the memory'),
    ('jog_display_runtime.c', 'art.state=XZ_JD_ART_BUSY;return art;', 'return art;', 'busy slot taken for no cover'),
    ('jog_display_runtime.c', ' free(old);return 0;', ' return 0;', 'replaced cover leaked'),
    ('jog_display_runtime.c', ' *out=side->selection;return 1;', ' return 0;', 'key press lets the stock deck frame out'),
    ('jog_display_runtime.c', '||now_ms-side->selection_ms>XZ_JD_RUNTIME_FRESH_MS)return 0;', ')return 0;', 'unread selection kept for ever'),
    ('jog_display_runtime.c', 'if(s->selected==s->physical_side+2u)s->software_generation=0;', '(void)s;', 'cover not sent again after a stock frame'),
    ('jog_display.c', 'if(s->art_next&&!bytes&&s->phase==XZ_JD_EXTRA){s->phase=XZ_JD_EXTRA_CLEAR;s->clear_next=1;}', '', 'withdrawn cover stays'),
    ('jog_display.c', 'count&&s->art_next>=count', 'count', 'ARTWORK before the whole cover was sent'),
    ('jog_display.c', 's->wave_next=0;s->art_next=0;', 's->wave_next=0;', 'cover not sent again after a clear'),
    ('jog_display.c', 'if(layout!=XZ_JD_LAYOUT_INFO&&s->cue_known', 'if(s->cue_known', 'INFO packet changed'),
    ('jog_display.c', 'if(app_mode||s->selected==s->physical_side+2u)\n            out[7]', 'out[7]', 'stock deck loses its layout while restored'),
    ('jog_display.c', 'if(layout!=s->layout) { s->layout=layout;s->have_info=0; }', '', 'layout never follows the setting'),
]


def run(command, cwd=ROOT):
    return subprocess.run([str(c) for c in command], cwd=cwd, capture_output=True, text=True, timeout=300)


def must(command, cwd=ROOT):
    result = run(command, cwd)
    if result.returncode:
        raise RuntimeError(' '.join(map(str, command)) + '\n' + result.stdout + result.stderr)
    return result.stdout


def display(out, name, compiler, flags, runner=()):
    binary = out / name
    must([compiler, *WARN, *flags, 'tests/test_jog_artwork.c', 'jog_display.c', 'jog_display_wave.c', '-o', binary])
    return name + ': ' + must([*runner, binary]).strip().splitlines()[-1]


def request(out, name, compiler, objcopy, flags, runner=()):
    obj, binary = out / (name + '.o'), out / name
    common = [compiler, *WARN, '-ffunction-sections', '-fdata-sections', '-Wno-misleading-indentation', '-Wno-format-truncation', *flags]
    must([*common, '-c', 'tests/test_jog_artwork_request.c', '-o', obj])
    must([objcopy, '--remove-section=.init_array', '--remove-section=.fini_array', obj])
    must([*common, '-Wl,--gc-sections', obj, 'shell_runtime_core.c', 'shell_utility.c', *('shell/' + s for s in SHELL_SOURCES),
          '-ldl', '-lm', '-o', binary])
    return name + ': ' + must([*runner, binary]).strip()


def mutant(out, index):
    file, text, replacement, name = MUTANTS[index]
    folder = out / f'mutant{index}'
    (folder / 'tests').mkdir(parents=True)
    for path in ROOT.iterdir():
        if path.suffix in ('.c', '.h', '.inc'):
            shutil.copy(path, folder)
        elif path.is_dir() and path.name != 'tests':
            (folder / path.name).symlink_to(path)
    shutil.copy(ROOT / 'tests/test_jog_artwork.c', folder / 'tests')
    source = (folder / file).read_text()
    if source.count(text) != 1:
        raise RuntimeError(f'mutant "{name}": its text is no longer in {file} exactly once')
    (folder / file).write_text(source.replace(text, replacement))
    must(['gcc', '-std=c11', '-O1', '-w', '-UNDEBUG', '-pthread', *ASAN, 'tests/test_jog_artwork.c', 'jog_display.c',
          'jog_display_wave.c', '-o', 'mutant'], folder)
    if not run(['./mutant'], folder).returncode:
        raise RuntimeError(f'MISSED mutant: {name}')
    return 'caught mutant: ' + name


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--mutants', action='store_true')
    parser.add_argument('--tsan', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xz-jog-art-') as folder, ThreadPoolExecutor(6) as pool:
        out = Path(folder)
        jobs = [pool.submit(display, out, 'display-asan', 'gcc', ASAN),
                pool.submit(display, out, 'display-proof-asan', 'gcc', [*ASAN, '-DXZ_JOG_DISPLAY_PROOF']),
                pool.submit(display, out, 'display-auto-artwork-asan', 'gcc', [*ASAN, '-DXZ_JD_AUTO_PREFERS_ARTWORK=1']),
                pool.submit(request, out, 'request-asan', 'gcc', 'objcopy', [*ASAN, '-fno-pie', '-no-pie']),
                pool.submit(must, [sys.executable, '-B', 'tests/verify_rt_locks.py'])]
        if shutil.which('arm-linux-gnueabi-gcc') and shutil.which('qemu-arm'):
            jobs += [pool.submit(display, out, 'display-arm', 'arm-linux-gnueabi-gcc', ['-march=armv7-a'], QEMU),
                     pool.submit(request, out, 'request-arm', 'arm-linux-gnueabi-gcc', 'arm-linux-gnueabi-objcopy', ['-march=armv7-a'], QEMU)]
        else:
            print('SKIPPED ARM: no arm-linux-gnueabi-gcc or qemu-arm')
        if args.tsan:
            jobs.append(pool.submit(display, out, 'display-tsan', 'gcc', ['-fsanitize=thread']))
        if args.mutants:
            jobs += [pool.submit(mutant, out, i) for i in range(len(MUTANTS))]
        failed = 0
        for job in jobs:
            try:
                print(job.result().strip(), flush=True)
            except (RuntimeError, subprocess.TimeoutExpired) as error:
                failed += 1
                print('FAIL', error, flush=True)
    if failed:
        raise SystemExit(f'{failed} failed')
    print('PASS jog artwork')


if __name__ == '__main__':
    main()
