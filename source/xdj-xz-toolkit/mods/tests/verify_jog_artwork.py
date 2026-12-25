#!/usr/bin/env python3
"""The jog displays of DECK 3 and 4: JOG DISPLAY MODE, album covers and parity with stock (Linux; offline, no device).

Runs side by side: every state recorded from the stock player against the packets and lamps of DECK 3 and 4
(test_jog_stock_parity.c, ASan/UBSan; stock_jog_vectors.py records them), the display model test (ASan/UBSan, with and without the proof build, and the AUTO-prefers-ARTWORK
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
TESTS = ('test_jog_artwork.c', 'test_jog_stock_parity.c')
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
    ('jog_display.c', 's->wave_next=0;s->art_next=0;', 's->wave_next=0;', 'cover not sent again after a clear'),
    ('jog_display.c', 'return (enum xz_jd_layout)(native&3u);', 'return native==2&&!art_shown?XZ_JD_LAYOUT_INFO:(enum xz_jd_layout)(native&3u);',
     'INFO instead of ARTWORK without a cover'),
    ('jog_display.c', 'if(s->cue_known&&s->cue_ms<=s->length_ms)', 'if(0)', 'cue mark missing'),
    ('jog_display.c', 'set24(p+0x19,s->loop_in_ms);set24(p+0x1c,s->loop_out_ms);', '', 'loop marks missing'),
    ('jog_display.c', '(s->loop_active?0u:0x80u)', '0x80u', 'loop never shown as playing'),
    ('jog_display.c', 'p[10]=xz_jd_loop_size(s->loop_out_ms-s->loop_in_ms,s->track_bpm_x100);', '', 'loop beats missing'),
    ('jog_display.c', '    p[2]|=s->slip;\n', '', 'SLIP sign missing'),
    ('jog_display.c', '(on_air?0x02u:0u)|', '', 'ON AIR missing'),
    ('jog_display.c', 'plays(s)?0u:s->cued?', '!s->paused?0u:s->cued?', 'needle stopped while the platter is held'),
    ('jog_display.c', 'uint32_t ms=s->loop_active&&s->loop_edit==1?s->loop_in_ms:', 'uint32_t ms=', 'needle not on the adjusted loop point'),
    ('jog_display.c', 'encode_bpm(p+0x15,s->bpm_x100+5u);', 'encode_bpm(p+0x15,s->bpm_x100);', 'BPM not rounded'),
    ('jog_display.c', 'if(gap&&next_mark(s,snapshot,packet)){', 'if(0){', 'cue marks never sent'),
    ('jog_display.c', '        s->marks_sent=0;\n', '', 'cue marks not sent again after a clear'),
    ('jog_display.c', '!memcmp(to,from,bytes))continue;', '1)continue;', 'changed cue marks not sent'),
    ('jog_display.c', 'mark_command[XZ_JD_MARK_FAMILIES]={0x2d,0x3f,0x30}', 'mark_command[XZ_JD_MARK_FAMILIES]={0x2d,0x30,0x3f}', 'hot cues in the place of stored ones'),
    ('jog_display.c', '|play_led|(cue_led<<1)|', '|cue_led|(play_led<<1)|', 'PLAY and CUE lamps swapped'),
    ('jog_display.c', '((p[4]&~7u)|ring|(vinyl<<1)|(slip<<2))', '((p[4]&~7u)|(vinyl<<1)|(slip<<2))', 'jog ring dark'),
    ('jog_display.c', '(uint8_t)((p[4]&~7u)|1u)', '(uint8_t)(p[4]&~7u)', 'jog ring dark without a track'),
    ('jog_display.c', 'scan_needle(&state->needle,p,s,now);', '', 'needle flickers while SEARCH scans'),
    ('jog_display.c', '        n->shift=(uint8_t)((old+255u-at)%255u);\n', '', 'needle jumps when the scan speed changes'),
    ('jog_display.c', '            else if(s->unavailable&&s->idle.known) {', '            else if(0) {', 'empty deck without VINYL'),
    ('jog_display_runtime.c', 'live&&(uint32_t)now_ms-live<=XZ_JD_ON_AIR_MS', 'live!=0', 'ON AIR never expires'),
    ('jog_display_runtime.c', 'out->ring_flash=(uint8_t)atomic_load_explicit(&jd_ring_indicator,memory_order_relaxed);', '', 'JOG RING INDICATOR not followed'),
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


def display(out, name, compiler, flags, runner=(), test=TESTS[0]):
    binary = out / name
    must([compiler, *WARN, *flags, 'tests/' + test, 'jog_display.c', 'jog_display_wave.c', '-o', binary])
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
    for test in (*TESTS, 'jog_stock_vectors.h'):
        shutil.copy(ROOT / 'tests' / test, folder / 'tests')
    source = (folder / file).read_text()
    if source.count(text) != 1:
        raise RuntimeError(f'mutant "{name}": its text is no longer in {file} exactly once')
    (folder / file).write_text(source.replace(text, replacement))
    for test in reversed(TESTS):  # the quick one first
        must(['gcc', '-std=c11', '-O1', '-w', '-UNDEBUG', '-pthread', *ASAN, 'tests/' + test, 'jog_display.c',
              'jog_display_wave.c', '-o', 'mutant'], folder)
        if run(['./mutant'], folder).returncode:
            return 'caught mutant: ' + name
    raise RuntimeError(f'MISSED mutant: {name}')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--mutants', action='store_true')
    parser.add_argument('--tsan', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='xz-jog-art-') as folder, ThreadPoolExecutor(6) as pool:
        out = Path(folder)
        jobs = [pool.submit(display, out, 'stock-parity-asan', 'gcc', ASAN, (), TESTS[1]),
                pool.submit(display, out, 'stock-parity-auto-artwork-asan', 'gcc', [*ASAN, '-DXZ_JD_AUTO_PREFERS_ARTWORK=1'], (), TESTS[1]),
                pool.submit(display, out, 'display-asan', 'gcc', ASAN),
                pool.submit(display, out, 'display-proof-asan', 'gcc', [*ASAN, '-DXZ_JOG_DISPLAY_PROOF']),
                pool.submit(display, out, 'display-auto-artwork-asan', 'gcc', [*ASAN, '-DXZ_JD_AUTO_PREFERS_ARTWORK=1']),
                pool.submit(request, out, 'request-asan', 'gcc', 'objcopy', [*ASAN, '-fno-pie', '-no-pie']),
                pool.submit(must, [sys.executable, '-B', 'tests/verify_rt_locks.py'])]
        if shutil.which('arm-linux-gnueabi-gcc') and shutil.which('qemu-arm'):
            jobs += [pool.submit(display, out, 'stock-parity-arm', 'arm-linux-gnueabi-gcc', ['-march=armv7-a'], QEMU, TESTS[1]),
                     pool.submit(display, out, 'display-arm', 'arm-linux-gnueabi-gcc', ['-march=armv7-a'], QEMU),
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
