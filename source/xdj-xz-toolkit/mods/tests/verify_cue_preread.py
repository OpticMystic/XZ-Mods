"""DECK 3/4 cue pre-read (cue_preread.h): a jump to a cue point, hot cue, loop or memory point plays from audio the
background loader decoded before, so the deck's real-time thread does not read or decode there. Two tests: the slots
against the deck's own reader in every format the build decodes (M4A too once audio/aac_reader.h is there), and real
players with their own threads over a fake transport. Each rule is also broken in a copy of the source, and the test must
then fail. Source only: no firmware, no device. Needs ffmpeg for the fixtures.

Linux: python tests/verify_cue_preread.py --out <scratch> [--sanitizer address,undefined|thread]
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
import wave

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--sanitizer', default='address,undefined')
args = parser.parse_args()
out = args.out.resolve()
out.mkdir(parents=True, exist_ok=True)


seconds = {}


def run(label, command, check=True):
    if args.sanitizer == 'thread' and command[0].startswith(str(out) + '/'):
        command = ['setarch', '-R', *command]
    started = time.monotonic()
    result = subprocess.run(command, cwd=out, capture_output=True, timeout=300)
    seconds[label] = time.monotonic() - started
    (out / (label + '.log')).write_bytes(result.stdout + result.stderr)
    if check and result.returncode:
        raise SystemExit(label + ' failed:\n' + (result.stdout + result.stderr).decode(errors='replace')[-8000:])
    return result


def sample(track, frame):
    """sample() in test_cue_preread.c."""
    x = (frame * 2654435761 ^ track * 0x9e3779b9) & 0xffffffff
    x ^= x >> 15
    x = x * 0x85ebca6b & 0xffffffff
    x ^= x >> 13
    return (x & 0x3fff) - 0x2000


def track(number):
    with wave.open(str(out / f'track-{number}.wav'), 'wb') as f:
        f.setparams((2, 2, 44100, 0, 'NONE', 'not compressed'))
        f.writeframes(b''.join(struct.pack('<hh', v, -v) for v in (sample(number, n) for n in range(44100 * 46))))


AAC = (ROOT / 'audio/aac_reader.h').exists()
FORMATS = {'pcm16.wav': ['-c:a', 'pcm_s16le'], 'pcm24.wav': ['-c:a', 'pcm_s24le'], 'flac16.flac': ['-c:a', 'flac', '-sample_fmt', 's16'],
           'flac24.flac': ['-c:a', 'flac', '-sample_fmt', 's32', '-bits_per_raw_sample', '24'],
           'pcm16.aiff': ['-c:a', 'pcm_s16be'], 'cbr.mp3': ['-c:a', 'libmp3lame', '-b:a', '320k'],
           'vbr.mp3': ['-c:a', 'libmp3lame', '-q:a', '2']}
if AAC:
    FORMATS['aac.m4a'] = ['-c:a', 'aac', '-b:a', '256k', '-map_metadata', '-1']
SOUND = ("aevalsrc='0.3*sin(2*PI*(173*t+17*sin(0.7*t)))+0.05*(random(0)-0.5)|0.27*sin(2*PI*(281*t+23*sin(0.43*t)))+0.05*(random(1)-0.5)"
         "':s=44100:d=30")


def encode(item):
    name, options = item
    run('encode-' + name, ['ffmpeg', '-y', '-v', 'error', '-f', 'lavfi', '-i', SOUND, *options, str(out / name)])


flags = ['gcc', '-O1', '-g', '-std=c11', '-Wall', '-Wextra', '-Werror', '-UNDEBUG', '-Wno-misleading-indentation', '-pthread',
         '-fno-sanitize-recover=all', '-fsanitize=' + args.sanitizer, '-DXZ_XP_TEST_RENDER_HOOK',
         '-I' + str(ROOT), '-I' + str(ROOT / 'audio')]
if args.sanitizer == 'thread':
    flags += ['-fno-pie', '-no-pie']
MEDIA = ['audio/stem_media.c', 'audio/stem_mp3.c', 'audio/stem_decode.c']
PLAYER = MEDIA + ['extra_player.c', 'xz_thread.c', 'key/keyshift.c', 'key/music.c', 'key/control.c', 'deck_select.c',
                  'anlz_extra.c', 'shell_analysis.c', 'ui/layered_wave_source.c', 'ui/layered_wave.c', 'tests/test_cue_preread.c']
PLAYER_WRAPS = ['-Wl,--wrap=' + name for name in ('xz_stem_media_read', 'xz_stem_media_open_indexed', 'xz_stem_media_close',
                                                  'malloc', 'calloc', 'free')]
# label: file, what it says, what it says broken, what the failing test must report
MUTANTS = {
    'jump-reads-the-file': ('extra_player.c', 'if (slot >= 0) { r->slot = slot; return 0; }', '(void)slot;', b'decoded for the point at'),
    'never-planned': ('extra_player.c', ' preread_plan(d, now);\n', ' (void)preread_plan;\n', b'timeout'),
    'old-track-still-counts': ('cue_preread.h', ' || s->serial != b->track->serial ||\n      from', ' ||\n      from', b'xz_preread_copy(&bank, (int64_t)cue[2], 16, slot) < 0'),
    'no-hold-at-stop': ('extra_player.c', 'if(d->preread.track)atomic_store_explicit(&d->preread.track->hold,1,memory_order_release);\n', '\n',
                        b'atomic_load(&second_opens) == answer[1].opens'),
}


def compiled(name, source=None, tag=''):
    obj = out / (tag + name.replace('/', '_') + '.o')
    # A mutated copy is compiled as if it stood where the original does: its quoted includes are found there.
    run('compile-' + obj.stem, [*flags, '-c', '-iquote', str((ROOT / name).parent), str(source or ROOT / name), '-o', str(obj)])
    return str(obj)


def player(label, replaced, check=True):
    binary = out / ('test-' + label)
    run('link-' + label, flags + [*{**objects, **replaced}.values(), *PLAYER_WRAPS, '-lm', '-o', str(binary)])
    return run(label, [str(binary), str(out)], check)


def media(label='media', include=None, check=True):
    binary = out / ('test-' + label)
    first = ['-I' + str(include)] if include else []
    run('link-' + label, [*flags[:1], *first, *flags[1:], str(ROOT / 'tests/test_cue_preread_media.c'), *(objects[s] for s in MEDIA),
                          '-Wl,--wrap=fread', '-lm', '-o', str(binary)])
    return run(label, [str(binary), *(str(out / name) for name in FORMATS)], check)


def mutant(label):
    name, whole, broken, expected = MUTANTS[label]
    text = (ROOT / name).read_text(encoding='utf-8')
    if text.count(whole) != 1:
        raise SystemExit('mutation target not found exactly once: ' + whole)
    folder = out / ('mutant-' + label)
    folder.mkdir(exist_ok=True)
    copy = folder / name
    copy.write_text(text.replace(whole, broken), encoding='utf-8', newline='')
    if name == 'cue_preread.h':
        result = media(label, folder, check=False)
    else:
        result = player(label, {name: compiled(name, copy, label + '-')}, check=False)
    if result.returncode == 0 or expected not in result.stderr:
        raise SystemExit(label + ' did not fail as it must:\n' + result.stderr.decode(errors='replace')[-4000:])
    return 'PASS broken on purpose and caught: ' + label


# Most of a player run is waiting for audio to play in real time, so the runs share the machine well.
with ThreadPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
    fixtures = [pool.submit(track, 1), pool.submit(track, 2), *(pool.submit(encode, item) for item in FORMATS.items())]
    objects = dict(zip(PLAYER, pool.map(compiled, PLAYER)))
    for fixture in fixtures:
        fixture.result()
    formats, whole_run = pool.submit(media), pool.submit(player, 'player', {})
    broken_runs = [pool.submit(mutant, label) for label in MUTANTS]
    print(formats.result().stdout.decode(), end='')
    print(whole_run.result().stdout.decode(), end='', flush=True)
    for one in broken_runs:
        print(one.result())
if not AAC:
    print('NOT RUN M4A: this tree has no AAC reader (audio/aac_reader.h)')
print('slowest: ' + ', '.join(f'{k} {v:.0f} s' for k, v in sorted(seconds.items(), key=lambda i: -i[1])[:8]))
print('PASS verify_cue_preread', flush=True)
