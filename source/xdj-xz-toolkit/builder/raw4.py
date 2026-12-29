# SPDX-License-Identifier: MIT
"""Raw four-stem sets (vocal, drums, bass, inst) for tracks of a USB: separate, split so the four add up to the track,
store as FLAC level 0 pages (mods/audio/RAW4.md).

    python -m builder.raw4 --usb /Volumes/STICK --playlist "Friday"        # a playlist, or "Folder/Friday"
    python -m builder.raw4 --usb /Volumes/STICK --track 412 --track 97     # library track ids
    python -m builder.raw4 "/Volumes/STICK/Contents/Artist/Track.flac"     # files on the USB
    python -m builder.raw4 --usb /Volumes/STICK --playlists                # what is there
    python -m builder.raw4 TRACK --stems DIR                               # stems made elsewhere: DIR/vocals.*, drums.*, bass.*

Every format the app prepares works: WAV, AIFF, FLAC, MP3 and AAC (M4A). A track that already has its set is left as it
is (--again makes it again). OverCue sets on the USB are not touched; the XDJ-XZ plays the four-stem set of a track
that has both. Run from the toolkit folder. The separation engine and the native helpers are the installed app's
(--resources, or XZ_BUILDER_RESOURCES), its models and Python in the app's data folder (--data, or XZ_BUILDER_DATA).
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager, nullcontext
import os
from pathlib import Path
import shutil
import sys
import tempfile

from . import cache, onelibrary, overcue_writer, raw4_writer, rekordbox_pdb, stick_library, usb
from .host import executable
from .jobs import Cancelled, Job

FORMAT = 'xz-raw4-batch/1'
MAX_TRACKS = 1000
PARTS = ('vocals', 'drums', 'bass')
ESTIMATES = {'vocals': 'vocal', 'drums': 'drums', 'bass': 'bass'}
SCRIPTS = ('inference.py', 'overcue_roles.py', 'overcue_flac_pack.py', 'grouped_stems.py', 'resample_source.py', 'stem_align.py',
           'stem_waveforms.py', 'raw4_render.py', 'models.json', 'models_four_stem.json')
HELPERS = ('uv', 'xz-audio-helper', 'xz-overcue-check')


def playlists(root):
    """Playlists of both libraries of a USB, track ids as stick_library.tracks gives them."""
    root, found = Path(root), []
    pdb = root.joinpath(*rekordbox_pdb.EXPORT_PDB)
    if pdb.is_file():
        found = rekordbox_pdb.playlists(cache._regular(pdb))
    if onelibrary.present(root):
        # A track both libraries list has its export.pdb id; one only in Device Library Plus has PLUS_BASE + its own.
        have = {stick_library._folded(track['file_path']): track['id'] for track in stick_library.tracks(root)}
        paths = {track['id']: track['file_path'] for track in onelibrary.library_tracks(root)}
        known = {playlist['path'].casefold() for playlist in found}
        for playlist in onelibrary.playlists(root):
            if playlist['path'].casefold() not in known:
                ids = [have.get(stick_library._folded(paths[item])) for item in playlist['track_ids'] if item in paths]
                found.append({**playlist, 'track_ids': [item for item in ids if item is not None]})
    return found


def choose_playlist(root, wanted):
    every = playlists(root)
    folded = wanted.casefold()
    matches = [item for item in every if item['path'].casefold() == folded] or [item for item in every if item['name'].casefold() == folded]
    if not matches:
        raise ValueError(f'There is no playlist "{wanted}" on this USB.')
    if len(matches) > 1:
        raise ValueError(f'More than one playlist is called "{wanted}": ' + ', '.join(item['path'] for item in matches) + '. Give its folder too.')
    return matches[0]


def _selection(request):
    """(root, [(track id, stored path)]) of a request: files, track ids or a playlist."""
    if request.get('sources'):
        chosen, root = [], None
        for source in request['sources']:
            parts = cache._regular(source).parts
            at = parts.index('Contents', 1) if 'Contents' in parts[1:-1] else 0
            if not at:
                raise ValueError('Choose a track inside the USB Contents folder that your DJ software exported.')
            here = Path(*parts[:at])
            if root not in (None, here):
                raise ValueError('Choose tracks of one USB at a time.')
            root = here
            chosen.append(stick_library.find_track(root, '/' + '/'.join(parts[at:])))
    else:
        root = cache._safe_path(request['volume'])
        by_id = {track['id']: track['file_path'] for track in stick_library.tracks(root)}
        ids = choose_playlist(root, request['playlist'])['track_ids'] if request.get('playlist') else [int(item) for item in request['track_ids']]
        missing = [item for item in ids if item not in by_id]
        if missing and not request.get('playlist'):
            raise ValueError('Not in this USB library: ' + ', '.join(map(str, missing)))
        chosen = [(item, by_id[item]) for item in ids if item in by_id]
    chosen = list(dict.fromkeys(chosen))  # a playlist may hold a track twice
    if not 0 < len(chosen) <= MAX_TRACKS:
        raise ValueError(f'Choose between 1 and {MAX_TRACKS} tracks')
    return root, chosen


def _made_elsewhere(folder):
    """vocals, drums and bass files of a folder, by the names separation tools give them."""
    names = {'vocals': ('vocals', 'vocal'), 'drums': ('drums',), 'bass': ('bass',)}
    found = {}
    for part, allowed in names.items():
        files = [path for path in sorted(Path(folder).iterdir())
                 if path.stem.casefold() in allowed and path.suffix.lower() in cache.SUPPORTED_SUFFIXES]
        if len(files) != 1:
            raise ValueError(f'{folder} needs one {allowed[0]} file (WAV, AIFF or FLAC)')
        found[part] = cache._regular(files[0])
    return found


def is_current(root, file_path, source):
    """The track has a set made from this very file, by path, size and SHA-256."""
    entry = raw4_writer.find(root, file_path)
    return bool(entry and entry.get('source_size') == source.stat().st_size and entry.get('source_sha256') == usb.sha(source)
                and (root / raw4_writer.FOLDER / str(entry.get('bundle')) / raw4_writer.MANIFEST).is_file()
                and raw4_writer.files_current(root, entry))


def _one(track, preset, engine, stems, job, python):
    """Separate (or take) one track's parts, split them, publish the set."""
    from .engines import data_root, require_scratch
    from .service import VERSION, _as_wav, resources
    require_scratch(track.frames)
    with tempfile.TemporaryDirectory(prefix='xz-raw4-', dir=data_root()) as folder:
        work = Path(folder)
        info = {'sample_rate': track.source_rate, 'frames': track.frames, 'source_bits': track.source_bits, 'source_channels': track.source_channels}
        mix = _as_wav(track.source, work / 'mix.wav', job, info=info)
        if stems:
            parts, separation = {}, 'imported'
            for part, path in stems.items():
                part_info = cache.inspect_audio(path)
                if part_info['frames'] != track.frames:
                    raise ValueError(f'{path.name} is not as long as the track ({part_info["frames"]} against {track.frames} frames at 44.1 kHz)')
                parts[part] = _as_wav(path, work / (part + '.wav'), job, info=part_info), 'pcm'
        else:
            result = engine.separate(mix, work / 'separated', PARTS)
            separation = cache.validate_model_id(result['model_id'])
            parts = {item['name']: (work / 'separated' / item['file'], repr(cache._gain(item['gain']))) for item in result['stems']}
        job.progress('render', 'Splitting the track into four stems that add up to it, as lossless FLAC')
        rendered, scripts = work / 'rendered', resources() / 'inference'
        job.run([python, '-I', scripts / 'raw4_render.py', '--mix', mix, '--output', rendered,
                 *(item for part, (path, gain) in parts.items() for item in ('--' + ESTIMATES[part], path, f'--{ESTIMATES[part]}-gain', gain))])
        waves, wave_error = overcue_writer.render_waveforms(python, ['--roles', rendered], work / 'waveforms', job)
        if usb.sha(track.source) != track.sha256:
            raise ValueError('The track changed while stems were being prepared')
        receipt = raw4_writer.publish(track.usb_root, track.file_path, track.track_id, track.sha256, track.source.suffix.lower()[1:],
                                      rendered, separation, VERSION, job, waves=waves,
                                      source={'sample_rate': track.source_rate, 'mp3': track.mp3, 'size': track.size})
        return {**receipt, 'waveform_error': wave_error} if wave_error else receipt


def prepare(request, job, resources):
    """{sources | volume + playlist | volume + track_ids, preset, stems?, again?} -> per-track results.

    A track that fails is reported and the rest go on."""
    from . import engines
    from .service import locate_track
    from .stem_import import import_python
    root, chosen = _selection(request)
    if request.get('expected_identity') is not None:
        from . import managed_usb
        managed_usb.check_target(root, request['expected_identity'], media=True)
    stems = _made_elsewhere(request['stems']) if request.get('stems') else None
    if stems and len(chosen) != 1:
        raise ValueError('Stems made elsewhere go with one track')
    preset = request.get('preset') or engines.registry()['default_preset']
    if preset not in engines.four_stem_registry()['four_stem']:
        raise ValueError('Unknown separation preset')
    items = [{'id': track_id, 'file_path': file_path, 'state': 'queued'} for track_id, file_path in chosen]
    todo = []
    for item in items:
        job.check()
        source = cache._safe_path(root.joinpath(*Path(item['file_path']).parts[1:]))
        if not source.is_file():
            item.update(state='failed', error='The audio file is missing')
        elif not request.get('again') and is_current(root, item['file_path'], source):
            item['state'] = 'reused'
        else:
            todo.append((item, source))
    python = import_python(job, resources) if todo else None
    with engines.Engine(preset, job, resources, four_stems=True) if todo and not stems else nullcontext() as engine:
        for number, (item, source) in enumerate(todo, 1):
            job.progress('track', f'Track {number} of {len(todo)}: {Path(item["file_path"]).name}')
            try:
                track = locate_track(source, known_track=(item['id'], item['file_path']), overcue=False)
                item.update(state='prepared', **_one(track, preset, engine, stems, job, python))
            except Cancelled:
                raise
            except (ValueError, OSError, RuntimeError, KeyError) as error:
                item.update(state='failed', error=str(error)[:500])
    count = {state: sum(item['state'] == state for item in items) for state in ('prepared', 'reused', 'failed')}
    return {'format': FORMAT, 'usb_root': str(root), 'total': len(items), **count, 'items': items}


@contextmanager
def tree_resources(configured):
    """The app's helpers beside this source tree's scripts, so the CLI never mixes versions. A temporary folder."""
    configured = Path(configured)
    here = Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory(prefix='xz-raw4-resources-') as folder:
        target = Path(folder).resolve()
        (target / 'inference').mkdir()
        for name in SCRIPTS:
            shutil.copyfile(here / name, target / 'inference' / name)
        for name in HELPERS:
            helper = executable(configured, name)
            if helper.is_file():
                shutil.copy2(helper, target / helper.name)
        yield target


class Console(Job):
    """Progress as one line per stage."""
    last = None

    def progress(self, stage, message, **details):
        self.check()
        pct = details.get('pct')
        step = (stage, None if pct is None else int(pct) // 25)
        if step != self.last:
            self.last = step
            print(f'  {message}' + (f' ({pct:.0f}%)' if pct is not None else ''), file=sys.stderr, flush=True)


def _default_resources():
    places = [os.environ.get('XZ_BUILDER_RESOURCES')]
    if sys.platform == 'darwin':
        places.append('/Applications/XZ Mods.app/Contents/Resources/resources')
    return next((place for place in places if place and Path(place).is_dir()), None)


def _default_data():
    app = Path.home() / 'Library/Application Support/com.opticmystic.xzmods'
    return os.environ.get('XZ_BUILDER_DATA') or (str(app) if sys.platform == 'darwin' and app.is_dir() else None)


def main(argv=None):
    parser = argparse.ArgumentParser(prog='python -m builder.raw4', description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('sources', nargs='*', metavar='TRACK', help="a track file in the USB's Contents folder")
    parser.add_argument('--usb', help='the USB root')
    parser.add_argument('--playlist', help='prepare every track of this playlist')
    parser.add_argument('--track', action='append', type=int, metavar='ID', help='a library track id; may be given again')
    parser.add_argument('--playlists', action='store_true', help='list the playlists of --usb')
    parser.add_argument('--preset', choices=('balanced', 'fast', 'umxhq'), help='separation quality (default balanced)')
    parser.add_argument('--stems', metavar='DIR', help='take vocals, drums and bass from this folder instead of separating')
    parser.add_argument('--again', action='store_true', help='also make sets that are already there and current')
    parser.add_argument('--resources', default=_default_resources(), help="the app's resources folder")
    parser.add_argument('--data', default=_default_data(), help="the app's data folder")
    args = parser.parse_args(argv)
    if sum((bool(args.sources), bool(args.playlist), bool(args.track), args.playlists)) != 1:
        parser.error('give tracks, --playlist, --track or --playlists')
    if not args.sources and not args.usb:
        parser.error('--usb is needed')
    if args.playlists:
        for item in playlists(cache._safe_path(args.usb)):
            print(f'{len(item["track_ids"]):5d}  {item["path"]}')
        return 0
    if not args.resources:
        parser.error('--resources: the installed app was not found')
    request = {'sources': args.sources, 'volume': args.usb, 'playlist': args.playlist, 'track_ids': args.track,
               'preset': args.preset, 'stems': args.stems, 'again': args.again}
    with tree_resources(args.resources) as resources:
        os.environ['XZ_BUILDER_RESOURCES'] = str(resources)
        if args.data:
            os.environ['XZ_BUILDER_DATA'] = args.data
        os.environ.setdefault('XZ_AUDIO_HELPER', str(executable(resources, 'xz-audio-helper')))
        report = prepare(request, Console(), resources)
    for item in report['items']:
        size = f'{item["bytes"] / 1048576:7.1f} MiB' if 'bytes' in item else ' ' * 11
        print(f'{item["state"]:9s}{size}  {item["file_path"]}' + (f'  {item["error"]}' if item.get('error') else ''))
    print(f'{report["prepared"]} prepared, {report["reused"]} already there, {report["failed"]} failed')
    return 1 if report['failed'] else 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, OSError, RuntimeError) as error:
        print(error, file=sys.stderr)
        raise SystemExit(1)
