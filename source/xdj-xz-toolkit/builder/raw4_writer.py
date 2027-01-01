# SPDX-License-Identifier: MIT
"""Publish raw four-stem sets on a USB (mods/audio/RAW4.md): XZ_STEMS/index.json and one folder per set.

Stdlib only. Writes nothing outside <usb>/XZ_STEMS, so an OverCue library in CDJMODS stays as it is, whoever made it.
The set is complete and read back before the index names it. mods/audio/overcue_file.c is the acceptance reader.
"""
from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import tempfile

from . import cache, overcue_writer as writer
from .jobs import exclusive_lock

FOLDER = 'XZ_STEMS'
INDEX_SCHEMA = 'xz-raw4-index/1'
MANIFEST_SCHEMA = 'xz-raw4-stems/1'
MANIFEST = 'xz-raw4.json'
STEMS = ('vocal', 'drums', 'bass', 'inst')
# The index calls inst "instrumental", as an OverCue entry calls the mix without vocals; here drums and bass are out too.
INDEX_KEYS = {'vocal': 'vocal', 'drums': 'drums', 'bass': 'bass', 'inst': 'instrumental'}
RATE = 44100
PAGE_CODEC = 'flac-44k1'
STAGING = '.xz-mods-staging-'
SHA256 = re.compile(r'[0-9a-f]{64}')


def stem_file(stem):
    return f'stem-{stem}.s16le.pgz'


def bundle_name(pcm, tables):
    """First 16 hex of SHA-256('xz-raw4/1:' + PCM digests + ':' + page-table digests), both in STEMS order."""
    return hashlib.sha256(('xz-raw4/1:' + ':'.join(pcm[stem] for stem in STEMS) + ':' +
                           ':'.join(tables[stem] for stem in STEMS)).encode()).hexdigest()[:16]


def read_index(folder):
    path = cache._safe_path(Path(folder) / 'index.json')
    if not path.exists():
        return {'schema': INDEX_SCHEMA, 'keyed_by': 'export.pdb', 'tracks': {}, 'tracks_onelibrary': {}}, None
    raw = writer._read_bytes(path, f'{FOLDER}/index.json', writer.MAX_INDEX_JSON)
    index = writer._parse_json(raw, f'{FOLDER}/index.json')
    if index.get('schema') != INDEX_SCHEMA:
        raise ValueError(f'{FOLDER}/index.json uses an unknown schema. XZ Mods left it unchanged.')
    for name in ('tracks', 'tracks_onelibrary'):
        table = index.get(name, {})
        if not isinstance(table, dict) or not all(isinstance(entry, dict) for entry in table.values()):
            raise ValueError(f'{FOLDER}/index.json has an invalid track map. XZ Mods left it unchanged.')
    return index, raw


def entries(index):
    return [entry for name in ('tracks', 'tracks_onelibrary') for entry in index.get(name, {}).values()]


def find(usb_root, file_path):
    """The index entry of a track's set, or None."""
    index = read_index(cache._safe_path(Path(usb_root) / FOLDER))[0]
    return next((entry for entry in entries(index) if entry.get('file_path') == file_path), None)


def files_current(root, entry):
    """Bounded metadata-only reuse check. Payload corruption is checked by the player when a page is decoded."""
    frames, bundle = entry.get('frames'), entry.get('bundle')
    if (type(frames) is not int or not 0 < frames <= writer.MAX_FRAMES or entry.get('sample_rate') != RATE
            or entry.get('page_bytes') != writer.PAGE_BYTES or not isinstance(bundle, str)
            or not writer.BUNDLE.fullmatch(bundle)):
        return False
    try:
        folder = cache._safe_path(Path(root) / FOLDER / bundle)
        for stem in STEMS:
            expected = entry.get(INDEX_KEYS[stem] + '_page_table_sha256')
            pcm = entry.get(INDEX_KEYS[stem] + '_sha256')
            if (not isinstance(expected, str) or not SHA256.fullmatch(expected)
                    or not isinstance(pcm, str) or not SHA256.fullmatch(pcm)):
                return False
            with cache._regular(folder / stem_file(stem)).open('rb') as source:
                size = source.seek(0, 2); source.seek(0)
                header = source.read(24)
                if len(header) != 24 or header[:8] != b'OVPGZ004':
                    return False
                page_bytes, count, total = struct.unpack('>IIQ', header[8:])
                if (page_bytes != writer.PAGE_BYTES or total != frames * 4 or not 0 < count <= writer.MAX_PAGES
                        or count != -(-total // page_bytes)):
                    return False
                table = source.read(48 * count)
                if len(table) != 48 * count or hashlib.sha256(header + table).hexdigest() != expected:
                    return False
                end = 24 + len(table)
                for page in range(count):
                    offset, stored, expanded = struct.unpack_from('>QII', table, page * 48)
                    if (offset != end or expanded != min(page_bytes, total - page * page_bytes)
                            or not 0 < stored <= expanded + 65536 or stored > size - end):
                        return False
                    end += stored
                if end != size:
                    return False
        return True
    except (OSError, ValueError):
        return False


def _rendered(folder):
    folder = cache._safe_path(folder)
    result = writer._parse_json(writer._read_bytes(folder / 'result.json', 'Stem render result'), 'Stem render result')
    frames, stems = result.get('frames'), result.get('stems')
    if (result.get('format') != 'xz-raw4-render/1' or type(frames) is not int or not 0 < frames <= writer.MAX_FRAMES
            or result.get('sample_rate') != RATE or result.get('sums_to_source') is not True
            or not isinstance(stems, dict) or set(stems) != set(STEMS)
            or any(not SHA256.fullmatch(str(stems[stem].get(key, ''))) for stem in STEMS for key in ('sha256', 'page_table_sha256'))):
        raise ValueError('Stem render result is invalid')
    return result, {stem: cache._regular(folder / stem_file(stem)) for stem in STEMS}


def _verified(folder, pcm, tables, frames):
    """A set on the USB that every page of decodes to this audio."""
    with ThreadPoolExecutor(max_workers=len(STEMS)) as pool:
        found = dict(zip(STEMS, pool.map(lambda stem: writer.verify_role(folder / stem_file(stem), pcm[stem], frames, RATE), STEMS)))
    manifest = writer._parse_json(writer._read_bytes(folder / MANIFEST, 'manifest'), 'manifest')
    # The bundle names the stem audio, not the source wrapper or tags. Several source files can share it;
    # their own hashes belong to their index entries. The manifest keeps the first source's provenance.
    return found == tables and manifest.get('schema') == MANIFEST_SCHEMA and isinstance(manifest.get('source'), dict)


def _sweep(folder):
    """Crash leftovers of this writer, under the USB lock."""
    for leftover in [*folder.glob(STAGING + '*'), *folder.glob('.index.json.*.tmp')]:
        leftover = cache._safe_path(leftover)
        shutil.rmtree(leftover) if leftover.is_dir() else leftover.unlink()


def _publish_index(folder, raw_before, merged, job):
    job.check()
    path = cache._safe_path(folder / 'index.json')
    if (cache._regular(path).read_bytes() if path.exists() else None) != raw_before:
        raise ValueError(f'{FOLDER}/index.json changed while XZ Mods was working. Try again.')
    handle, pending = tempfile.mkstemp(prefix='.index.json.', suffix='.tmp', dir=folder)
    os.close(handle)
    pending = Path(pending)
    try:
        writer._write_json(pending, merged, compact=True, limit=writer.MAX_INDEX_JSON)
        os.replace(pending, path)
    finally:
        if pending.exists():
            pending.unlink()


def _drop_unused(folder, index, bundles):
    """Delete sets no entry names any more."""
    used, removed = {entry.get('bundle') for entry in entries(index)}, []
    for bundle in bundles:
        if bundle in used or not isinstance(bundle, str) or not writer.BUNDLE.fullmatch(bundle):
            continue
        try:
            doomed = cache._safe_path(folder / bundle)
            if doomed.is_dir() and (doomed / MANIFEST).is_file():
                shutil.rmtree(doomed)
                removed.append(bundle)
        except (OSError, ValueError):
            pass  # nothing names it; the next publish for this track does not depend on it
    return removed


def publish(usb_root, file_path, track_id, source_sha256, source_codec, rendered, separation, version, job, source=None, waves=None):
    """``rendered``: raw4_render.py's output folder. ``source``: as overcue_writer.publish. ``waves``: stem_waveforms.py's
    output folder, or None. Returns a receipt with the bytes written."""
    size = (source or {}).get('size')
    if type(size) is not int or size <= 0:
        raise ValueError('Source size is invalid')
    result, files = _rendered(rendered)
    frames = result['frames']
    pcm = {stem: result['stems'][stem]['sha256'] for stem in STEMS}
    tables = {stem: result['stems'][stem]['page_table_sha256'] for stem in STEMS}
    waveforms, waveform_error = writer._generated_waveforms(waves, frames, RATE)
    bundle = bundle_name(pcm, tables)
    root = cache._safe_path(Path(usb_root) / FOLDER)
    root.mkdir(exist_ok=True)
    with exclusive_lock(cache._safe_path(root / '.xz-mods.lock'), 'Another XZ Mods window is writing stems to this USB'):
        _sweep(root)
        index, raw_index = read_index(root)
        folder = cache._safe_path(root / bundle)
        rebuilt = True
        if folder.exists():
            job.progress('verify', 'Checking the four stems already on this USB')
            try:
                rebuilt = not _verified(folder, pcm, tables, frames)
            except (OSError, ValueError, KeyError):
                rebuilt = True
        if rebuilt:
            needed = sum(path.stat().st_size for path in files.values()) + 16 * 1024 * 1024
            if shutil.disk_usage(root).free < needed:
                raise ValueError(f'Not enough USB space for this track: the four stems need {needed / 1e6:.0f} MB.')
            staging = Path(tempfile.mkdtemp(prefix=STAGING, dir=root))
            try:
                writer.copy_with_progress([(files[stem], staging / stem_file(stem)) for stem in STEMS], job)
                job.progress('verify', 'Reading back every stem page')
                with ThreadPoolExecutor(max_workers=len(STEMS)) as pool:
                    found = dict(zip(STEMS, pool.map(
                        lambda stem: writer.verify_role(staging / stem_file(stem), pcm[stem], frames, RATE), STEMS)))
                if found != tables:
                    raise ValueError('A stem file changed while it was copied to the USB')
                if waveforms:
                    try:
                        writer._copy_waveforms(waves, staging, waveforms, frames, RATE)
                    except (OSError, ValueError) as error:
                        for leftover in (*staging.glob(writer.WAVEFORM_TEMPORARY + '*'), *(staging / name for name in writer.WAVEFORM_FILES)):
                            leftover.unlink(missing_ok=True)
                        waveforms, waveform_error = None, f'Stem waveforms were not written: {error}'
                writer._write_json(staging / MANIFEST, {
                    'schema': MANIFEST_SCHEMA, 'writer': {'name': writer.WRITER, 'version': version},
                    'source': writer.source_record(file_path, source_sha256, source_codec, source),
                    'runtime': {'sample_rate': RATE, 'channels': 2, 'format': 's16le', 'frames': frames, 'page_codec': PAGE_CODEC,
                                'flac_level': result.get('flac_level'), 'sums_to_source': True},
                    'separation': separation,
                    'stems': {stem: {'file': stem_file(stem), 'bytes': frames * 4, 'stored_bytes': (staging / stem_file(stem)).stat().st_size,
                                     'sha256': pcm[stem], 'page_table_sha256': tables[stem]} for stem in STEMS},
                    **({'waveforms': waveforms} if waveforms else {})})
                job.check()
                # A missing manifest does not stop the player using the existing audio. Keep that audio
                # until the complete replacement is verified, even if space runs out or the job is cancelled.
                if folder.exists():
                    shutil.rmtree(folder)
                cache._publish_new(staging, folder)
            finally:
                if staging.exists():
                    shutil.rmtree(cache._safe_path(staging))
        entry = {'bundle': bundle, 'file_path': file_path, 'frames': frames, 'stems': 4, 'page_bytes': writer.PAGE_BYTES,
                 'page_codec': PAGE_CODEC, 'sample_rate': RATE}
        for stem in STEMS:
            entry[INDEX_KEYS[stem] + '_sha256'] = pcm[stem]
            entry[INDEX_KEYS[stem] + '_page_table_sha256'] = tables[stem]
        entry.update(source_sha256=source_sha256, source_size=size, separation=separation)
        previous = {index[name][key].get('bundle') for name, key in writer.conflicts(index, track_id, file_path, bundle)} - {bundle}
        merged, replaced = writer.merge(index, track_id, entry, lambda other: True)
        if merged is not None:
            _publish_index(root, raw_index, merged, job)
        published = read_index(root)[0]
        table, key = writer.index_slot(track_id)
        if published.get(table, {}).get(key, {}).get('source_sha256') != source_sha256 or writer.conflicts(published, track_id, file_path, bundle):
            raise ValueError(f'{FOLDER}/index.json did not read back as written')
        removed = _drop_unused(root, published, previous)
        stored = {stem: (folder / stem_file(stem)).stat().st_size for stem in STEMS}
        total = sum(item.stat().st_size for item in folder.iterdir() if item.is_file())
    receipt = {'format': INDEX_SCHEMA, 'bundle': bundle, 'frames': frames, 'sample_rate': RATE, 'verified': True,
               'reused': merged is None and not rebuilt, 'replaced_previous': replaced, 'stem_bytes': stored, 'bytes': total,
               'waveforms': writer.has_waveforms(folder, frames, RATE)}
    if removed:
        receipt['removed_previous'] = removed
    return {**receipt, 'waveform_error': waveform_error} if waveform_error else receipt
