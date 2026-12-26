"""End-to-end four-stem check on synthetic music, with every native part real but the separation model.

A stand-in engine hands over known stems, so no model is downloaded. Everything after it is the app's own code: decoding
and resampling of the USB track, four_stem_pack.py, the USB writer and xz-overcue-check. The finished USB is then opened
by the player's reader (mods/audio/foreign_stems.c through tests/test_foreign_stems.c): every sample of every stem is
compared with the audio it was made from, and the playback worker plays all sixteen mute combinations.

Run with an interpreter that has NumPy, SciPy and soundfile. The player's reader builds for Linux and Windows. On a Mac,
or to check an ARM build with the player's C library version, name a --target and a --runner that starts its programs:
``--target arm-linux-gnueabi.2.13 --runner "qemu-arm -L /usr/arm-linux-gnueabi"``.
"""
import argparse
import importlib.util
import json
import math
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
from unittest.mock import patch
import wave

import numpy as np

TOOLKIT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(TOOLKIT), str(TOOLKIT / 'builder/tests')]
from builder import engines, four_stems, managed_usb, overcue_writer, service, stem_import, stem_library  # noqa: E402
from builder.jobs import Job  # noqa: E402
from pdb_fixture import write_export  # noqa: E402

AUDIO = TOOLKIT / 'mods/audio'
READER = ['foreign_stems.c', 'stem_media.c', 'stem_mp3.c', 'stem_decode.c', 'overcue_file.c', 'overcue_stream.c', 'stem_pool.c',
          'vendor/miniz/miniz_tinfl.c', 'vendor/sha256/sha256.c', 'tests/test_foreign_stems.c']


def music(frames, rate, seed):
    """Four stems at ``rate`` whose sum stays below full scale, in the player's order."""
    t = np.arange(frames) / rate
    rng = np.random.default_rng(seed)
    beat = (np.arange(frames) * 2 / rate) % 1
    drums = np.exp(-beat * 5)[:, None] * rng.normal(0, 0.09, (frames, 2))
    other = np.stack([np.sin(2 * math.pi * 523.25 * t) * (0.6 + 0.4 * np.sin(2 * math.pi * 0.31 * t)), np.sin(2 * math.pi * 659.25 * t + 1)], 1) * 0.12
    vocals = np.stack([np.sin(2 * math.pi * 311 * t + 3 * np.sin(2 * math.pi * 5 * t))] * 2, 1) * 0.15
    bass = np.stack([np.sin(2 * math.pi * 55 * t) + 0.3 * np.sin(2 * math.pi * 110 * t)] * 2, 1) * 0.18
    return np.stack([drums, other, vocals, bass])


def write_wav(path, samples, rate):
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), 'wb') as out:
        out.setnchannels(samples.shape[1]); out.setsampwidth(2); out.setframerate(rate)
        out.writeframes(np.clip(np.rint(samples * 32768), -32768, 32767).astype('<i2').tobytes())


def read_wav(path):
    with wave.open(str(path), 'rb') as source:
        assert (source.getnchannels(), source.getsampwidth(), source.getframerate()) == (2, 2, 44100)
        return np.frombuffer(source.readframes(source.getnframes()), '<i2').reshape(-1, 2) / 32768


class StandInEngine:
    """Engine.separate's contract without a model: its estimates are the known stems, encoded by inference.py."""
    state = {'device': 'cpu', 'python': sys.executable}

    def __init__(self):
        spec = importlib.util.spec_from_file_location('xz_builder_inference', TOOLKIT / 'builder/inference.py')
        self.inference = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.inference)
        self.stems = None  # drums, other, vocals, bass at 44.1 kHz
        self.requests = []

    def separate(self, source, output, parts):
        self.requests.append(tuple(parts))
        mix = read_wav(source)
        # Drums are noise, which resampling does not map onto fresh noise: take them as what is left of the decoded track.
        estimates = {'drums': mix - self.stems[1:].sum(axis=0), 'vocals': self.stems[2]}
        if 'bass' in parts:
            estimates['bass'] = self.stems[3]
        encoded = self.inference.encode_parts(mix, estimates, parts)
        return self.inference.write_output(Path(output), encoded, len(mix), 'fast', self.inference.manifest(), {}, 'stand-in', 'cpu')


def ratio(reference, value):
    error = float(np.sum((reference - value) ** 2))
    return 10 * math.log10(float(np.sum(reference ** 2)) / error) if error else math.inf


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--zig', required=True, type=Path)
    parser.add_argument('--output', type=Path, help='Keep the USB and the binaries here')
    parser.add_argument('--target', help="Zig target of the player's reader; this computer when left out")
    parser.add_argument('--runner', default='', help='Command placed before the reader, such as qemu-arm')
    args = parser.parse_args()
    zig = str(args.zig.resolve())
    if args.output:
        args.output.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix='xz-four-stems-') as temporary:
        root = (args.output or Path(temporary)).resolve()
        resources, usb = root / 'resources', root / 'USB café'
        (resources / 'inference').mkdir(parents=True)
        for name in ('four_stem_pack.py', 'resample_source.py', 'overcue_roles.py', 'overcue_flac_pack.py', 'stem_waveforms.py'):
            shutil.copyfile(TOOLKIT / 'builder' / name, resources / 'inference' / name)
        suffix = '.exe' if os.name == 'nt' else ''
        for script, name in (('build_overcue_check.py', 'xz-overcue-check'), ('build_audio_helper.py', 'xz-audio-helper')):
            subprocess.run([sys.executable, str(TOOLKIT / 'builder' / script), '--zig', zig, '--output', str(resources / (name + suffix))], check=True)
        reader = root / ('xz-foreign-reader' + ('' if args.target else suffix))
        target = ['-target', args.target] if args.target else []
        if (args.target or '').startswith('arm-'):
            target.append('-mcpu=cortex_a9')
        subprocess.run([zig, 'cc', *target, '-std=c11', '-O2', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
                        '-DMINIZ_NO_ARCHIVE_APIS', '-DMINIZ_NO_DEFLATE_APIS', *[str(AUDIO / source) for source in READER],
                        '-pthread', '-lm', '-o', str(reader)], check=True)
        def player(source, *mode, check=True):
            done = subprocess.run([*shlex.split(args.runner), str(reader), str(source), *mode], capture_output=True, check=False)
            assert not check or done.returncode == 0, done.stderr.decode(errors='replace')
            return done

        os.environ.update(XZ_BUILDER_RESOURCES=str(resources), XZ_BUILDER_DATA=str(root / 'data'),
                          XZ_AUDIO_HELPER=str(resources / ('xz-audio-helper' + suffix)))
        # name, source rate, channels, source frames
        cases = [('44k1 音楽', 44100, 2, 44100 * 8 + 321), ('48k', 48000, 2, 48000 * 6 + 77), ('mono', 44100, 1, 44100 * 7 + 5),
                 ('short', 44100, 2, 900), ('one frame', 44100, 2, 1)]
        paths = {number: f'/Contents/Artist/{case[0]}.wav' for number, case in enumerate(cases, 1)}
        write_export(usb / 'PIONEER/rekordbox/export.pdb', paths)
        engine, job = StandInEngine(), Job()
        with patch.object(stem_import, 'import_python', lambda job, resources: Path(sys.executable)):
            for number, (name, rate, channels, frames) in enumerate(cases, 1):
                source = usb / paths[number][1:]
                stems = music(frames, rate, number)
                if channels == 1:
                    stems = np.repeat(stems[:, :, :1], 2, axis=2)
                write_wav(source, stems.sum(axis=0)[:, :channels], rate)
                original = source.read_bytes()
                at_44100 = service.locate_track(source).frames
                engine.stems = stems if rate == 44100 else music(at_44100, 44100, number)
                request = {'source': str(source), 'preset': 'fast', 'stem_count': 4}
                receipt = engines.separate(request, job, resources, engine=engine)
                assert engine.requests == [four_stems.PARTS] * number
                assert (receipt['stem_count'], receipt['verified'], receipt['frames']) == (4, True, at_44100), receipt
                assert source.read_bytes() == original
                checked = service.dispatch({'method': 'inspect_overcue', 'source': str(source)}, job)
                assert (checked['stem_count'], checked['frames'], checked['verified_stems']) == (4, at_44100, 4), checked

                pcm = np.frombuffer(player(source, 'export').stdout, '<f4').reshape(4, at_44100, 2).astype(np.float64)
                gain = json.loads((usb / 'STEMS' / receipt['set'] / 'source.json').read_text(encoding='utf-8'))['runtime']['gain']
                scores = {role: ratio(engine.stems[index] * gain, pcm[index]) for index, role in enumerate(four_stems.ROLES) if index or rate == 44100}
                if rate == 44100:
                    mix = np.repeat(np.frombuffer(original[-frames * channels * 2:], '<i2').reshape(-1, channels) / 32768, 3 - channels, axis=1)
                    scores['sum'] = ratio(mix * gain, pcm.sum(axis=0))
                print(f'{name}: {at_44100} frames,', ', '.join(f'{role} {value:.1f} dB' for role, value in scores.items()))
                if frames >= 900:
                    assert all(value > (12 if role == 'drums' else 20) for role, value in scores.items()), scores
                if rate == 44100 and channels == 2 and frames > 250000:  # The playback test reads the track as stereo.
                    print('  ' + player(source, '4').stdout.decode().strip())

            timings = engines.read_timings()
            assert engines.FOUR_STEM_PUBLISH_KEY in timings and 'publish/44100' not in timings, timings

            # The same track with three stems again: OverCue stems, and no leftover set.
            source = usb / paths[1][1:]
            engine.stems = music(cases[0][3], 44100, 1)
            three = engines.separate({'source': str(source), 'preset': 'fast'}, job, resources, engine=engine)
            assert engine.requests[-1] == ('vocals', 'harmonics') and three['format'] == overcue_writer.INDEX_SCHEMA
            assert not four_stems.matching(four_stems.read_sets(usb), source)
            assert player(source, 'overcue-first').returncode == 0
            assert service.dispatch({'method': 'inspect_overcue', 'source': str(source)}, job)['verified_mixes'] in (4, 7)
            back = engines.separate({'source': str(source), 'preset': 'fast', 'stem_count': 4}, job, resources, engine=engine)
            assert back['removed_previous'] == [three['bundle']]
            assert player(source, '4', 'reader').stdout.startswith(b'PASS')

            # Damage: the reader and the app both refuse, without touching anything.
            folder = usb / 'STEMS' / back['set']
            bass = folder / 'bass.ogg'
            good = bass.read_bytes()
            def refused(label):
                assert player(source, 'reject').returncode == 0, label
                try:
                    service.dispatch({'method': 'inspect_overcue', 'source': str(source)}, job)
                except (ValueError, RuntimeError) as error:
                    print(f'  {label}: refused ({error})')
                else:
                    raise AssertionError(label + ' was accepted')
            bass.unlink(); refused('missing stem')
            bass.write_bytes(good[:len(good) // 2]); refused('truncated stem')
            bass.write_bytes(b'\0' * len(good)); refused('zeroed stem')
            other = usb / 'STEMS' / next(item.folder.name for item in four_stems.read_sets(usb) if item.folder != folder)
            bass.write_bytes((other / 'bass.ogg').read_bytes()); refused("another track's stem")
            bass.write_bytes(good)
            changed = source.read_bytes()
            source.write_bytes(changed[:-2] + b'\1\1')
            assert player(source, 'reject').returncode == 0, 'edited track'
            assert four_stems.playing(source) is None
            source.write_bytes(changed)
            assert player(source, '4', 'reader').returncode == 0

            listed = stem_library.browse({'volume': str(usb), 'stem_count': 4}, job)
            assert {row['stem_count'] for row in listed['tracks']} == {4} and listed['summary']['four_stem_tracks'] == len(cases)
            plan = managed_usb.preview_uninstall_usb(usb, include_stems=True)
            managed_usb.uninstall_usb(usb, managed_usb.identity(usb), plan, job, include_stems=True)
            assert not (usb / 'STEMS').exists() and all((usb / path[1:]).is_file() for path in paths.values())
    print('PASS four stems: 44.1/48 kHz, mono, very short tracks, player reader and playback, three stems and back, damage, removal'
          + (f' (reader: {args.target})' if args.target else ''))


if __name__ == '__main__':
    main()
