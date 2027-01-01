"""rekordbox phrases (PSSI) on decks 1 to 4: reader, hand-over and the drawn bar.

    python verify_phrases.py --out OUTDIR [--arch host|arm|both] [--ext ANLZ0000.EXT ...]

host builds with ASan, UBSan and LeakSanitizer, then rebuilds with one change at a time taken back or made wrong
(MUTANTS below): each of those must fail. arm runs the same tests as ARM32 soft-float under qemu. --ext also lists the
phrases of files given on the command line, read only. No firmware, device or app is touched.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
mods = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument('--out', type=Path, required=True)
p.add_argument('--arch', choices=['host', 'arm', 'both'], default='both')
p.add_argument('--ext', nargs='*', default=[])
a = p.parse_args()
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=True)
prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if os.name == 'nt' else []
sys.path.insert(0, str(mods / 'shell'))
from shell_sources import SHELL_SOURCES  # noqa: E402


def linux(path):
    s = Path(path).resolve().as_posix()
    return '/mnt/' + s[0].lower() + s[2:] if os.name == 'nt' else s


def run(command, timeout=900):
    return subprocess.run(prefix + command, capture_output=True, text=True, errors='replace', timeout=timeout)


SHELL = ['shell/' + name for name in SHELL_SOURCES]
TESTS = {
    'reader': ['tests/test_phrases.c', 'anlz_extra.c', 'shell_analysis.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c'],
    'decks': ['tests/test_phrases_decks.c', 'shell_runtime_core.c', 'shell_model.c', 'shell_library.c', 'usb_folders.c',
              'usb_file_info.c', 'shell_playlists.c', 'shell_mysettings.c', 'my_settings.c', 'shell_analysis.c', 'shell_utility.c',
              'pdb/pdb.c', 'onelib/onelib.c', 'onelib/onelib_crypto.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c',
              'audio/native_reader.c', *SHELL],
    'bar': ['shell/test_shell_phrase.c', *SHELL],
}
# (test, file, the code as it is, what it becomes): taking any of these back must fail its test.
MUTANTS = [
    ('reader', 'shell_analysis.c', 'if(mood<1||mood>3){p.masked=1;', 'if(mood>20){p.masked=1;'),
    ('reader', 'shell_analysis.c', '+p->count))&255u:v;', '))&255u:v;'),
    ('reader', 'shell_analysis.c', '!p.count||(uint64_t)size*p.count>total-head)', '!p.count)'),
    ('reader', 'shell_analysis.c', "if(!beat||(found&&beat<out[found-1].beat))continue;", ''),
    ('reader', 'shell_analysis.c', 'if(found&&beat==out[found-1].beat)found--;', 'if(found&&beat==out[found-1].beat)continue;'),
    ('reader', 'shell_analysis.c', 'if(found==cap)return (int)found;', ''),
    ('reader', 'shell_analysis.c', '(mood==2?mid:low)[kind]', 'mid[kind]'),
    ('reader', 'shell_analysis.c', 'length<=INT32_MAX&&(uint64_t)at+12<=length){ /* any', 'length<=ANALYSIS_CAP&&(uint64_t)at+12<=length){ /* any'),
    ('reader', 'anlz_extra.c', 'free(a->grid);free(a->phrases);', 'free(a->grid);'),
    ('decks', 'shell_runtime.c', '   phrase_n=xz_shana_phrases(dir,phrases,XZ_PHRASE_CAP);', ''),
    ('decks', 'shell_runtime.c', 'memory_count_cache[d]=-1;phrase_count_cache[d]=0;', 'memory_count_cache[d]=-1;'),
    ('decks', 'shell_runtime.c', 'else if(changed||d->phrase_count!=extra_seen[i].phrase_count){', 'else if(d->phrase_count!=extra_seen[i].phrase_count){'),
    ('decks', 'shell_runtime.c', '||d->phrase_count>XZ_PHRASE_CAP)', ')'),
    ('decks', 'shell_model.c', '    d->phrases=i->phrases;d->phrase_count=i->phrases?i->phrase_count:0;', ''),
    ('decks', 'shell_runtime_core.c', ' if(p->phrases&&p->phrase_n){d->phrases=p->phrases;d->phrase_count=p->phrase_n;}', ''),
    ('bar', 'shell/shell_play.c', ' if(phrase_h)sh_phrase_bar(', ' if(0)sh_phrase_bar('),
    ('bar', 'shell/shell_play.c', '(struct xz_shell_rect){ov.x,ov.y,ov.w,ov.h-phrase_h},1,0', 'ov,1,0'),
    ('bar', 'shell/shell_phrase.h', '#define XZ_PHRASE_PALETTE 0', '#define XZ_PHRASE_PALETTE 1'),
    ('bar', 'shell/shell_phrase.h', '#define SH_PHRASE_H 4', '#define SH_PHRASE_H 5'),
    ('bar', 'shell/shell_phrase.h', 'if(i<=last)return d->grid[i].ms;', 'return d->grid[i<last?i:last].ms;'),
    ('bar', 'shell/shell_phrase.h', 'ms>=d->total_ms?r.x+r.w:', ''),
]
FLAGS = ['-std=c11', '-O1', '-g', '-UNDEBUG', '-ffunction-sections', '-fdata-sections', '-Wall', '-Wextra', '-Werror',
         '-Wno-misleading-indentation', '-Wno-format-truncation']
ASAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie']
ARCH = {'host': ('gcc', ASAN, ['env', 'ASAN_OPTIONS=detect_leaks=1', 'UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1']),
        'arm': ('arm-linux-gnueabi-gcc', ['-march=armv7-a'], ['qemu-arm', '-L', '/usr/arm-linux-gnueabi'])}


def objects(arch, units):
    cc, extra, _ = ARCH[arch]

    def one(unit):
        target = out / f"{arch}-{unit.replace('/', '_').replace('..', '')}.o"
        if not target.exists():
            r = run([cc, *FLAGS, *extra, '-c', linux(mods / unit), '-o', linux(target)])
            if r.returncode:
                raise SystemExit(f'{unit}: {r.stdout}{r.stderr}')
        return target
    with ThreadPoolExecutor(max_workers=3) as pool:
        return list(pool.map(one, units))


def link(arch, files, binary):
    cc, extra, _ = ARCH[arch]
    r = run([cc, *extra, '-Wl,--gc-sections', *map(linux, files), '-pthread', '-lm', '-ldl', '-o', linux(binary)])
    if r.returncode:
        raise SystemExit(f'link {binary.name}: {r.stdout}{r.stderr}')


def start(arch, test, binary):
    scratch = out / 'scratch'
    scratch.mkdir(exist_ok=True)
    return run([*ARCH[arch][2], linux(binary), *([] if test == 'bar' else [linux(scratch)])], 1800)


def mutant(index, test, name, old, new):
    """The test built over a copy of the sources with one change; includes are relative, so the copy is the whole folder."""
    copy = out / f'mutant-{index}'
    if not copy.exists():
        copy.mkdir()
        for entry in mods.iterdir():
            if entry.name in ('shell', 'tests'):
                (copy / entry.name).mkdir()
                for inner in entry.iterdir():
                    (copy / entry.name / inner.name).write_bytes(inner.read_bytes()) if inner.is_file() and inner.suffix in ('.c', '.h') else None
            elif entry.is_dir():
                (copy / entry.name).symlink_to(entry, target_is_directory=True)
            elif entry.suffix in ('.c', '.h', '.inc'):
                (copy / entry.name).write_bytes(entry.read_bytes())
    path = copy / name
    text = path.read_bytes().decode('utf-8')
    if text.count(old) != 1:
        raise SystemExit(f'{name}: {old!r} found {text.count(old)} times')
    path.write_bytes(text.replace(old, new).encode('utf-8'))
    # Rebuild what includes the changed file: its own unit, or the unit that includes it.
    unit = {'shell_runtime.c': 'tests/test_phrases_decks.c', 'shell/shell_phrase.h': 'shell/shell_play.c'}.get(name, name)
    units = TESTS[test]
    built = objects('host', [u for u in units if u != unit])
    changed = out / f'mutant-{index}.o'
    quiet = ['-Wno-unused-parameter', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-but-set-variable', '-Wno-type-limits']
    r = run(['gcc', *FLAGS, *quiet, *ASAN, '-c', linux(copy / unit), '-o', linux(changed)])
    if r.returncode:
        raise SystemExit(f'mutant {index} ({name}) does not build: {r.stderr}')
    binary = out / f'mutant-{index}-bin'
    link('host', [*built, changed], binary)
    r = start('host', test, binary)
    if not r.returncode:
        raise SystemExit(f'RED mutant survived: {name}: {old!r}')
    first = next((line for line in (r.stderr + r.stdout).splitlines() if 'RED' in line or 'Assertion' in line or 'ERROR' in line), 'failed')
    return f'PASS taken back, {name} fails: {first.strip()[:150]}'


for arch in ('host', 'arm') if a.arch == 'both' else (a.arch,):
    for test, units in TESTS.items():
        binary = out / f'{arch}-{test}'
        link(arch, objects(arch, units), binary)
        r = start(arch, test, binary)
        print(r.stdout, end='', flush=True)
        if r.returncode:
            raise SystemExit(f'{arch} {test} exit {r.returncode}\n{r.stderr[-6000:]}')
        print(f'PASS {arch} {test}', flush=True)
    if arch == 'host':
        with ThreadPoolExecutor(max_workers=3) as pool:
            for line in pool.map(lambda item: mutant(item[0], *item[1]), enumerate(MUTANTS)):
                print(line, flush=True)
        if a.ext:
            r = run([*ARCH['host'][2], linux(out / 'host-reader'), linux(out / 'scratch'), *map(linux, a.ext)])
            print(r.stdout, end='')
            if r.returncode:
                raise SystemExit(r.stderr)
