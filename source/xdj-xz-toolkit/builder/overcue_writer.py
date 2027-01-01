# SPDX-License-Identifier: MIT
"""Publish seven rendered roles as an OverCue stems USB bundle (overcue-index/1, BETA).

Stdlib only. Writes nothing outside <usb>/CDJMODS, publishes indexes after bundles,
and never replaces another writer's entry. mods/audio/overcue_file.c is the
acceptance reader, so the manifest carries every field it requires.
"""
from __future__ import annotations
from concurrent.futures import ThreadPoolExecutor, as_completed
from contextlib import nullcontext
import copy
import hashlib
import json
import math
import os
from pathlib import Path
from .host import executable
from . import mp3_timing
import re
import shutil
import struct
import tempfile
import threading
import time
import zlib
import subprocess
from . import cache, overcue_index_v2
from .jobs import exclusive_lock

ROLES = ("vocal", "instrumental", "drums", "harmonics", "vocals-drums", "vocals-harmonics", "full-mix")
REQUIRED_ROLES = ("vocal", "drums", "harmonics", "full-mix")
PAGE_BYTES = 131072
MAX_PAGES = 4096
MAX_FRAMES = MAX_PAGES * PAGE_BYTES // 4
MAX_COMPRESSED = PAGE_BYTES + 4096  # overcue_file.c's compressed page buffer
MAX_JSON = 4 * 1024 * 1024  # manifests and role results
# index.json may grow to what the XDJ-XZ reads (overcue_file.c XZ_OC_DOCUMENT_MAX, shell_analysis.c INDEX_CAP): about
# 9,000 tracks. OverCue firmware before 0.14.0 on a CDJ-3000 reads 4 MiB; FORMAT.md allows a larger index.
MAX_INDEX_JSON = 16 * 1024 * 1024
INDEX_SCHEMA = "overcue-index/1"
MANIFEST_SCHEMA = "overcue-stems/4"
# Output profiles (FORMAT.md). XDJ-XZ playback is 44.1 kHz, so that is the default; 96 kHz is the CDJ-3000
# profile. 96 kHz entries carry no rate fields: readers take an entry without sample_rate as 96 kHz, and its
# bytes stay exactly as before. Legacy zlib pages (OVPGZ001) exist only at 96 kHz.
PROFILES = {
    44100: {"page_codec": "flac-44k1", "magic": b"OVPGZ004", "manifest_schema": "overcue-stems/5",
            "entry": {"sample_rate": 44100, "preparation_profile": "cdj2000-44k1/1",
                      "source_timing_policy": "decoded-timeline/1"}},
    96000: {"page_codec": "flac-96k", "magic": b"OVPGZ003", "manifest_schema": MANIFEST_SCHEMA, "entry": {}},
}
SAMPLE_RATES = tuple(sorted(PROFILES))
DEFAULT_SAMPLE_RATE = 44100
UNLABELLED_RATE = 96000  # an index entry or manifest without sample_rate
WRITER = "XZ Mods"
AAC_SUFFIXES = ("m4a", "mp4", "aac")
REFUSAL = "OverCue already prepared this track. XZ Mods left it unchanged."
ID_TAKEN = ("Another OverCue entry already uses this track id from the exported library for a different file. "
            "XZ Mods left it unchanged.")
STAGING = ".xz-mods-staging-"
BUNDLE = re.compile(r"[0-9a-f]{16}")
# Per-stem waveforms the runtime reads (mods/ui/layered_wave_source.c, mods/audio/overcue_file.c load_wave).
# Optional in the OverCue format and outside the bundle name. stem_waveforms.py writes them; it runs in the
# import environment, so its column size is repeated here and pinned equal by test_stem_waveforms.py.
WAVEFORM_STEMS = ("drums", "harmonics", "vocal")
WAVEFORM_SECTIONS = {".2EX": (b"PWV7", 3, 8 * 1024 * 1024), ".EXT": (b"PWV3", 1, 4 * 1024 * 1024)}
WAVEFORM_FILES = tuple(f"stems-{stem}-waveform{suffix}" for stem in WAVEFORM_STEMS for suffix in WAVEFORM_SECTIONS)
WAVEFORM_COLUMNS_PER_SECOND = 150
WAVEFORM_COLUMN_FRAMES = 96000 // WAVEFORM_COLUMNS_PER_SECOND  # 640 at 96 kHz; 294 at 44.1 kHz
WAVEFORM_TEMPORARY = ".xz-mods-wave-"
_INDEX_LOCK = threading.RLock()


def requested_rate(request):
    """A request's ``stem_sample_rate``: 44100 (default, the XDJ-XZ's rate) or 96000 (CDJ-3000 profile)."""
    rate = request.get("stem_sample_rate") if isinstance(request, dict) else None
    rate = DEFAULT_SAMPLE_RATE if rate is None else rate
    if type(rate) is not int or rate not in PROFILES:
        raise ValueError("Stem sample rate must be 44100 or 96000 Hz")
    return rate


def waveform_column_frames(rate):
    """Role frames per waveform column: rekordbox draws 150 columns per second at any rate."""
    return rate // WAVEFORM_COLUMNS_PER_SECOND


def role_file(role):
    return f"stems-sidecar-{role}.s16le.pgz"


def bundle_name(pcm_sha256):
    """First 16 hex of SHA-256('three-part/1:' + role digests in ROLES order joined by ':')."""
    return hashlib.sha256(("three-part/1:" + ":".join(pcm_sha256[role] for role in ROLES)).encode()).hexdigest()[:16]


def flac_bundle_name(codec, pcm_sha256, table_sha256):
    """First 16 hex of SHA-256('three-part/2:' + codec + ':' + role PCM digests + ':' + role table digests)."""
    return hashlib.sha256(
        ("three-part/2:" + codec + ":" + ":".join(pcm_sha256[role] for role in ROLES) + ":" +
         ":".join(table_sha256[role] for role in ROLES)).encode()
    ).hexdigest()[:16]


def pack_role(raw, target, check=lambda: None):
    """Stream raw s16le into OVPGZ001: big-endian header and table, independent zlib pages."""
    size = Path(raw).stat().st_size
    if not 0 < size <= MAX_FRAMES * 4 or size % 4:
        raise ValueError("Role PCM must be whole stereo frames within the 4096-page limit")
    count = -(-size // PAGE_BYTES)
    header = b"OVPGZ001" + struct.pack(">IIQ", PAGE_BYTES, count, size)
    table, pcm, offset = bytearray(), hashlib.sha256(), 24 + 48 * count
    with open(raw, "rb") as source, open(target, "xb") as output:
        output.seek(offset)
        for number in range(count):
            check()
            page = source.read(PAGE_BYTES)
            if len(page) != min(PAGE_BYTES, size - number * PAGE_BYTES):
                raise ValueError("Role PCM changed while packing")
            packed = zlib.compress(page, 6)
            if len(packed) > MAX_COMPRESSED:
                raise ValueError("Compressed page exceeds the device reader limit")
            table += struct.pack(">QII", offset, len(packed), len(page)) + hashlib.sha256(page).digest()
            pcm.update(page)
            output.write(packed)
            offset += len(packed)
        if source.read(1):
            raise ValueError("Role PCM changed while packing")
        output.seek(0)
        output.write(header + table)
        output.flush()
        os.fsync(output.fileno())
    return {"sha256": pcm.hexdigest(), "page_table_sha256": hashlib.sha256(header + table).hexdigest()}


def _read_flac_table_sha(path, frames, rate):
    """Check OVPGZ003/004 header and table bounds and return the page-table SHA-256."""
    path = cache._regular(path)
    total = frames * 4
    with path.open("rb") as source:
        header = source.read(24)
        if len(header) != 24 or header[:8] not in (b"OVPGZ003", b"OVPGZ004"):
            raise ValueError(f"{path.name}: invalid FLAC header")
        if header[:8] != PROFILES[rate]["magic"]:
            raise ValueError(f"{path.name}: FLAC pages are not at {rate} Hz")
        page_bytes, count, stored = struct.unpack(">IIQ", header[8:])
        if page_bytes != PAGE_BYTES or stored != total or not 0 < count <= MAX_PAGES or count != -(-total // PAGE_BYTES):
            raise ValueError(f"{path.name}: invalid FLAC page geometry")
        table = source.read(48 * count)
        if len(table) != 48 * count:
            raise ValueError(f"{path.name}: truncated table")
        return hashlib.sha256(header + table).hexdigest()


def verify_role(path, pcm_sha256, frames, rate=UNLABELLED_RATE):
    """Decode every page as the device does; return the page-table SHA-256. The magic must match ``rate``."""
    path = cache._regular(path)
    total = frames * 4
    with path.open("rb") as source:
        size = source.seek(0, 2)
        source.seek(0)
        header = source.read(24)
        if len(header) == 24 and header[:8] in (b"OVPGZ003", b"OVPGZ004"):
            if header[:8] != PROFILES[rate]["magic"]:
                raise ValueError(f"{path.name}: FLAC pages are not at {rate} Hz")
            page_bytes, count, stored = struct.unpack(">IIQ", header[8:])
            if page_bytes != PAGE_BYTES or stored != total or not 0 < count <= MAX_PAGES or count != -(-total // PAGE_BYTES):
                raise ValueError(f"{path.name}: invalid FLAC page geometry")
            table = source.read(48 * count)
            if len(table) != 48 * count:
                raise ValueError(f"{path.name}: truncated table")
            table_sha = hashlib.sha256(header + table).hexdigest()
            checker = cache._regular(executable(os.environ['XZ_BUILDER_RESOURCES'],'xz-overcue-check'))
            result = subprocess.run([str(checker), '--role', str(path), str(frames), pcm_sha256, table_sha],
                                    capture_output=True, text=True, encoding='utf-8', timeout=120,
                                    creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            if result.returncode or json.loads(result.stdout).get('verified') is not True:
                raise ValueError(f"{path.name}: FLAC audio failed native verification")
            return table_sha
        if len(header) != 24 or header[:8] != b"OVPGZ001" or rate != UNLABELLED_RATE:
            raise ValueError(f"{path.name}: invalid header")
        page_bytes, count, stored = struct.unpack(">IIQ", header[8:])
        if page_bytes != PAGE_BYTES or stored != total or not 0 < count <= MAX_PAGES or count != -(-total // PAGE_BYTES):
            raise ValueError(f"{path.name}: invalid size or page count")
        table = source.read(48 * count)
        if len(table) != 48 * count:
            raise ValueError(f"{path.name}: truncated table")
        full, expected_offset = hashlib.sha256(), 24 + 48 * count
        for number in range(count):
            offset, compressed, expanded = struct.unpack_from(">QII", table, number * 48)
            if (offset != expected_offset or not 0 < compressed <= MAX_COMPRESSED or offset + compressed > size
                    or expanded != min(PAGE_BYTES, total - number * PAGE_BYTES)):
                raise ValueError(f"{path.name}: invalid page {number} bounds")
            source.seek(offset)
            decoder = zlib.decompressobj()
            try:
                page = decoder.decompress(source.read(compressed), expanded + 1)
            except zlib.error as error:
                raise ValueError(f"{path.name}: invalid page {number} data") from error
            if (not decoder.eof or decoder.unconsumed_tail or decoder.unused_data or len(page) != expanded
                    or hashlib.sha256(page).digest() != table[number * 48 + 16:number * 48 + 48]):
                raise ValueError(f"{path.name}: page {number} failed verification")
            full.update(page)
            expected_offset += compressed
        if expected_offset != size or full.hexdigest() != pcm_sha256:
            raise ValueError(f"{path.name}: audio does not match the rendered role")
    return hashlib.sha256(header + table).hexdigest()


def _read_bytes(path, what, limit=MAX_JSON):
    path = cache._regular(path)
    if path.stat().st_size > limit:
        raise ValueError(f"{what} exceeds {limit // (1024 * 1024)} MiB")
    return path.read_bytes()


def _parse_json(data, what):
    def unique(pairs):
        keys = [key for key, _ in pairs]
        if len(set(keys)) != len(keys):
            raise ValueError(f"{what} has duplicate keys")
        return dict(pairs)
    value = json.loads(data.decode("utf-8"), object_pairs_hook=unique)
    if not isinstance(value, dict):
        raise ValueError(f"{what} is not a JSON object")
    return value


def read_index(mods):
    with _INDEX_LOCK:
        path = cache._safe_path(mods / "index.json")
        if not path.exists():
            return {"schema": INDEX_SCHEMA, "keyed_by": "export.pdb", "tracks": {}, "tracks_onelibrary": {}}, None
        raw = _read_bytes(path, "CDJMODS/index.json", MAX_INDEX_JSON)
    index = _parse_json(raw, "CDJMODS/index.json")
    if index.get("schema") != INDEX_SCHEMA:
        raise ValueError("CDJMODS/index.json uses an unknown schema. XZ Mods left it unchanged.")
    for name in ("tracks", "tracks_onelibrary"):
        table = index.get(name, {})
        if not isinstance(table, dict) or not all(isinstance(entry, dict) for entry in table.values()):
            raise ValueError("CDJMODS/index.json has an invalid track map. XZ Mods left it unchanged.")
    return index, raw


def owned_by_xz_mods(stems, bundle):
    if not isinstance(bundle, str) or not BUNDLE.fullmatch(bundle):
        return False
    try:
        manifest = _parse_json(_read_bytes(stems / bundle / "overcue-manifest.json", "manifest"), "manifest")
    except (OSError, ValueError):
        return False
    writer = manifest.get("writer")
    return isinstance(writer, dict) and writer.get("name") == WRITER


def replaceable(stems, bundle):
    """An index entry XZ Mods may drop: its bundle is ours, or its folder is gone so nothing is lost."""
    if not isinstance(bundle, str) or not BUNDLE.fullmatch(bundle):
        return False
    try:
        if not cache._safe_path(stems / bundle).exists():
            return True
    except (OSError, ValueError):
        return False
    return owned_by_xz_mods(stems, bundle)


def index_slot(track_id):
    """(map, key) of a track's entry: export.pdb ids in "tracks"; a track only in Device Library Plus (id
    stick_library.PLUS_BASE + content id) in "tracks_onelibrary" under its content id, as OverCue keys them."""
    track_id = int(track_id)
    if track_id >= 0x40000000:
        return "tracks_onelibrary", str(track_id - 0x40000000)
    return "tracks", str(track_id)


def conflicts(index, track_id, file_path, bundle=None):
    """Entries to remove so tracks[track_id] -> (bundle, file_path) is the only entry for this file.

    Readers require every entry for a file_path to agree, so duplicates under other ids are stale too.
    """
    slot, found = index_slot(track_id), []
    for name in ("tracks", "tracks_onelibrary"):
        for entry_key, entry in index.get(name, {}).items():
            current = (name, entry_key) == slot
            if current and (entry.get("bundle"), entry.get("file_path")) == (bundle, file_path):
                continue
            if current or entry.get("file_path") == file_path:
                found.append((name, entry_key))
    return found


def _require_replaceable(index, stale, file_path, replaceable):
    for name, entry_key in stale:
        entry = index[name][entry_key]
        if not replaceable(entry.get("bundle")):
            raise ValueError(REFUSAL if entry.get("file_path") == file_path else ID_TAKEN)


def merge(index, track_id, entry, replaceable):
    """Return (new index or None when already current, replaced_previous). Refuse foreign entries."""
    (table, key), stale = index_slot(track_id), conflicts(index, track_id, entry["file_path"], entry["bundle"])
    if not stale and key in index.get(table, {}):
        # Same bundle and path. The entry is current when it also names this file's fingerprint: a retagged file
        # keeps its audio, path and id but not its SHA-256, and the player refuses stems whose entry names the old
        # one. An entry of an earlier version that lacks the file's size gets it. Only an entry for our own bundle is
        # rewritten; another writer's stays as it is.
        old, size = index[table][key], entry.get("source_size")
        if ((old.get("source_sha256") == entry.get("source_sha256") and size in (None, old.get("source_size")))
                or not replaceable(entry["bundle"])):
            return None, False
    _require_replaceable(index, stale, entry["file_path"], replaceable)
    merged = copy.deepcopy(index)
    for name, entry_key in stale:
        del merged[name][entry_key]
    merged.setdefault(table, {})[key] = entry
    return merged, bool(stale)


_SIZELESS = set()  # entries add_source_sizes could not complete, not looked at again for every track of a batch


def _unchanged_size(usb_root, stems, entry):
    """Size of the file an XZ Mods entry was made from, or None when that is not certain without reading it whole:
    the bundle's manifest names the entry's fingerprint, and the file was not modified after that manifest was written."""
    bundle, file_path = entry.get("bundle"), entry.get("file_path")
    if not isinstance(file_path, str) or not file_path.startswith("/Contents/") or not owned_by_xz_mods(stems, bundle):
        return None
    try:
        path = cache._regular(stems / bundle / "overcue-manifest.json")
        source = _parse_json(_read_bytes(path, "manifest"), "manifest").get("source")
        track = cache._regular(cache._safe_path(Path(usb_root) / file_path.lstrip("/"))).stat()
        if (not isinstance(source, dict) or source.get("sha256") != entry["source_sha256"]
                or track.st_mtime_ns > path.stat().st_mtime_ns):
            return None
        return track.st_size or None
    except (OSError, ValueError):
        return None


def add_source_sizes(usb_root, stems, index, job, skip=None):
    """Give XZ Mods entries written before source_size existed their size; return how many got one.

    One entry without a size is enough to make the player read a whole track (5-30 s) on every load of a track that has
    no stems: any entry could name its content. Entries of other writers are never touched.
    """
    missing = [entry for name in ("tracks", "tracks_onelibrary") for entry in index.get(name, {}).values()
               if entry is not skip and entry.get("source_sha256") and "source_size" not in entry]
    added = 0
    for number, entry in enumerate(missing):
        job.check()
        key = (str(stems), entry.get("bundle"), entry.get("file_path"), entry["source_sha256"])
        if key in _SIZELESS:
            continue
        if number % 100 == 0:
            job.progress("verify", "Adding track sizes to the stem index", pct=round(100 * number / len(missing), 1))
        size = _unchanged_size(usb_root, stems, entry)
        if size is None:
            _SIZELESS.add(key)
        else:
            entry["source_size"] = size
            added += 1
    return added


def check_writable(usb_root, file_path, track_id):
    """Fail before a long separation if another writer already owns this track."""
    mods = cache._safe_path(Path(usb_root) / "CDJMODS")
    if mods.exists():
        index, stems = read_index(mods)[0], cache._safe_path(mods / "stems")
        _require_replaceable(index, conflicts(index, track_id, file_path), file_path,
                             lambda bundle: replaceable(stems, bundle))


def remove_replaced(stems, index, bundles):
    """Delete the folders of bundles this publication replaced; return the names removed.

    Call under the USB lock, after the new bundle passed its check and the new index read back. A folder
    goes only when it is XZ Mods' own (its manifest names this writer) and no entry in ``index`` still
    names it: another track with the same audio shares a bundle. It is renamed to a staging name first,
    so an interrupted delete leaves a leftover that _sweep removes, never a half-deleted bundle the index
    could point at. A folder that cannot be removed stays where it is.
    """
    referenced = {entry.get("bundle") for name in ("tracks", "tracks_onelibrary")
                  for entry in index.get(name, {}).values() if isinstance(entry, dict)}
    removed = []
    for bundle in sorted(b for b in bundles if isinstance(b, str)):
        if not BUNDLE.fullmatch(bundle) or bundle in referenced or not owned_by_xz_mods(stems, bundle):
            continue
        try:
            folder = cache._safe_path(stems / bundle)
            if folder.is_symlink() or not folder.is_dir():
                continue
            doomed = stems / f"{STAGING}replaced-{bundle}-{os.urandom(4).hex()}"
            os.rename(folder, doomed)
        except (OSError, ValueError):
            continue
        removed.append(bundle)
        try:
            shutil.rmtree(cache._safe_path(doomed))
        except (OSError, ValueError):
            pass
    return removed


def _sweep(mods, stems):
    """Remove crash leftovers; only this writer creates these names, and only under the USB lock."""
    for leftover in [*stems.glob(STAGING + "*"), *mods.glob(".index.json.*.tmp")]:
        try:
            cache._safe_path(leftover)
        except ValueError:
            continue
        if leftover.is_dir():
            shutil.rmtree(leftover)
        else:
            leftover.unlink()


def _read_roles(roles_dir):
    roles_dir = cache._safe_path(roles_dir)
    result = _parse_json(_read_bytes(roles_dir / "result.json", "Role render result"), "Role render result")
    frames, gain = result.get("frames"), result.get("headroom_gain")
    if (type(frames) is not int or not 0 < frames <= MAX_FRAMES or result.get("sample_rate") not in PROFILES
            or not isinstance(gain, (int, float)) or not math.isfinite(gain) or not 0 < gain <= 1
            or not isinstance(result.get("roles"), dict) or set(result["roles"]) != set(ROLES)):
        raise ValueError("Role render result is invalid")
    files = {}
    for role in ROLES:
        record = result["roles"][role]
        path = cache._regular(roles_dir / Path(record["file"]).name)
        if path.stat().st_size != frames * 4 or not re.fullmatch(r"[0-9a-f]{64}", record.get("sha256", "")):
            raise ValueError(f"{role}: rendered PCM is invalid")
        files[role] = path
    return result, files


def _existing_bundle(folder, pcm, frames, source_sha256, rate):
    """Reuse only a bundle whose every page decodes to our PCM and whose manifest the device accepts."""
    with ThreadPoolExecutor(max_workers=min(len(ROLES), os.cpu_count() or 1)) as pool:
        tables = dict(zip(ROLES, pool.map(lambda role: verify_role(folder / role_file(role), pcm[role], frames, rate), ROLES)))
    manifest = _parse_json(_read_bytes(folder / "overcue-manifest.json", "manifest"), "Existing bundle manifest")
    runtime, roles = manifest.get("runtime", {}), manifest.get("roles", {})
    valid = (manifest.get("schema") == PROFILES[rate]["manifest_schema"] and isinstance(runtime, dict) and isinstance(roles, dict)
             and (runtime.get("sample_rate"), runtime.get("channels"), runtime.get("format"), runtime.get("frames")) == (rate, 2, "s16le", frames)
             and isinstance(manifest.get("source"), dict) and manifest["source"].get("sha256") == source_sha256
             and all(isinstance(roles.get(role), dict) and roles[role].get("bytes") == frames * 4
                     and roles[role].get("page_table_sha256") == tables[role]
                     and roles[role].get("loudness_gain") == 1
                     for role in ROLES))
    if not valid:
        raise ValueError(f"CDJMODS/stems/{folder.name} already exists with different content. XZ Mods left it unchanged.")
    return tables


def check_waveform(path, frames, rate=UNLABELLED_RATE):
    """Apply the runtime readers' checks to one waveform file and require one column per 1/150 s of role PCM."""
    path = cache._regular(path)
    tag, entry_size, limit = WAVEFORM_SECTIONS[path.suffix]
    if path.stat().st_size > limit:
        raise ValueError(f"{path.name} is too large for the player")
    data = path.read_bytes()
    if len(data) < 12 or data[:4] != b"PMAI":
        raise ValueError(f"{path.name} is not an analysis file")
    header, length = struct.unpack_from(">II", data, 4)
    if not 12 <= header <= length == len(data):
        raise ValueError(f"{path.name} has an inconsistent length")
    at = header
    while at + 12 <= length and data[at:at + 4] != tag:
        head, total = struct.unpack_from(">II", data, at + 4)
        if head < 12 or total < head or total > length - at:
            raise ValueError(f"{path.name} has an inconsistent section")
        at += total
    if at + 24 > length:
        raise ValueError(f"{path.name} has no {tag.decode()} section")
    head, total, size, count = struct.unpack_from(">IIII", data, at + 4)
    columns = -(-frames // waveform_column_frames(rate))
    if (head, size, count) != (24, entry_size, columns) or total != head + size * count or total > length - at:
        raise ValueError(f"{path.name} does not have one {tag.decode()} column per 1/150 s of this track")
    return {"section": tag.decode(), "columns": columns, "sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data)}


def _generated_waveforms(waves, frames, rate):
    """Records for freshly generated waveform files, or (None, reason) when they are missing or invalid."""
    if waves is None:
        return None, None
    try:
        return {name: check_waveform(waves / name, frames, rate) for name in WAVEFORM_FILES}, None
    except (OSError, ValueError) as error:
        return None, f"Stem waveforms were not written: {error}"


def has_waveforms(folder, frames, rate=UNLABELLED_RATE):
    """True when every waveform file in the bundle passes the player's checks for this track length."""
    try:
        for name in WAVEFORM_FILES:
            check_waveform(folder / name, frames, rate)
        return True
    except (OSError, ValueError):
        return False


def waveforms_present(folder, frames, rate=UNLABELLED_RATE):
    """has_waveforms by file size alone, cheap enough for every row of a library page."""
    columns = -(-frames // waveform_column_frames(rate))
    try:
        return all((folder / name).stat().st_size == 52 + WAVEFORM_SECTIONS[name[-4:]][1] * columns
                   for name in WAVEFORM_FILES)
    except OSError:
        return False


def _copy_waveforms(waves, target, records, frames, rate):
    for name in WAVEFORM_FILES:
        pending = target / (WAVEFORM_TEMPORARY + name)
        shutil.copyfile(waves / name, pending)
        with open(pending, "rb+") as output:
            os.fsync(output.fileno())
        if check_waveform(pending, frames, rate) != records[name]:
            raise ValueError(f"{name} changed while it was copied to the USB")
        os.replace(pending, target / name)


def _install_waveforms(folder, waves, records, frames, rate):
    """Add waveforms to a published bundle. The manifest is never rewritten in place: on FAT an unplug
    mid-replace would lose it, and a bundle without a manifest no longer reads as XZ Mods' own."""
    for leftover in folder.glob(WAVEFORM_TEMPORARY + "*"):
        leftover.unlink()
    _copy_waveforms(waves, folder, records, frames, rate)


def _waveform_script():
    return cache._regular(Path(os.environ["XZ_BUILDER_RESOURCES"]) / "inference/stem_waveforms.py")


def render_waveforms(python, source, output, job):
    """Run stem_waveforms.py. The stems play without waveforms, so a failure is reported, not raised."""
    job.progress("waveforms", "Drawing the stem waveforms for the player")
    try:
        job.run([python, "-I", _waveform_script(), *source, "--output", output])
        return output, None
    except (RuntimeError, OSError, ValueError, KeyError) as error:
        return None, f"Stem waveforms were not written: {error}"


def add_waveforms(usb_root, file_path, python, job):
    """Give an XZ Mods bundle its stem waveforms from the PCM it already stores, without separating again."""
    mods = cache._safe_path(Path(usb_root) / "CDJMODS")
    stems = cache._safe_path(mods / "stems")
    with exclusive_lock(cache._safe_path(mods / ".xz-mods.lock"), "Another XZ Mods window is writing stems to this USB"):
        index = read_index(mods)[0]
        bundles = {entry.get("bundle") for name in ("tracks", "tracks_onelibrary")
                   for entry in index.get(name, {}).values() if entry.get("file_path") == file_path}
        if len(bundles) != 1:
            raise ValueError("This track has no stems on this USB")
        bundle = bundles.pop()
        if not owned_by_xz_mods(stems, bundle):
            raise ValueError("OverCue prepared this track. XZ Mods left it unchanged.")
        folder = cache._safe_path(stems / bundle)
        runtime = _parse_json(_read_bytes(folder / "overcue-manifest.json", "manifest"), "manifest").get("runtime", {})
        frames = runtime.get("frames") if isinstance(runtime, dict) else None
        rate = runtime.get("sample_rate", UNLABELLED_RATE) if isinstance(runtime, dict) else None
        if type(frames) is not int or not 0 < frames <= MAX_FRAMES or rate not in PROFILES:
            raise ValueError(f"CDJMODS/stems/{bundle} has an invalid manifest")
        if has_waveforms(folder, frames, rate):
            return {"bundle": bundle, "waveforms": True, "added": False}
        with tempfile.TemporaryDirectory(prefix="xz-stem-waves-", ignore_cleanup_errors=True) as temporary:
            waves, scratch = Path(temporary) / "waveforms", Path(temporary) / "decoded"
            scratch.mkdir()
            job.progress("waveforms", "Drawing the stem waveforms from the stems on this USB")
            job.run([python, "-I", _waveform_script(), "--bundle", folder, "--scratch", scratch, "--output", waves])
            records = {name: check_waveform(waves / name, frames, rate) for name in WAVEFORM_FILES}
            _install_waveforms(folder, waves, records, frames, rate)
    return {"bundle": bundle, "waveforms": True, "added": True}


def source_record(file_path, source_sha256, source_codec, source=None):
    """The manifest's ``source`` object. Every MP3 bundle records its LAME timing so the library can tell
    bundles on the player's timeline from older ones written from a gapless decode."""
    source = source or {}
    record = {"file_path": file_path, "sha256": source_sha256, "codec": source_codec,
              "sample_rate": int(source.get("sample_rate") or 44100)}
    if source_codec in AAC_SUFFIXES:
        # The stems keep the encoder's delay, as all four decks of the player do: nothing is trimmed or padded.
        record.update(codec="aac", aac={"timeline": "player"})
    mp3 = source.get("mp3")
    if source_codec == "mp3" and isinstance(mp3, dict):
        record["mp3"] = {"lame_tag": bool(mp3.get("lame_tag")), "delay_frames": int(mp3.get("delay_frames", 0)),
                         "padding_frames": int(mp3.get("padding_frames", 0)), "timeline": "player"}
    return record


def mp3_timeline(manifest, source_path):
    """'player' when an XZ Mods MP3 bundle keeps every decoded frame, 'gapless' when it was written from a trimmed
    decode of a LAME-tagged file (prepare again), None when the question does not arise."""
    source = manifest.get("source") if isinstance(manifest.get("source"), dict) else {}
    if manifest.get("writer", {}).get("name") != WRITER or Path(source_path).suffix.lower() != ".mp3":
        return None
    if isinstance(source.get("mp3"), dict):
        return "player"
    probe = mp3_timing.probe(source_path)
    return "gapless" if probe and probe["lame_tag"] else "player"


def _write_json(path, value, compact=False, limit=MAX_JSON):
    text = json.dumps(value, ensure_ascii=False, **({"separators": (",", ":")} if compact else {"indent": 1}))
    data = text.encode("utf-8") + b"\n"
    if len(data) > limit:
        raise ValueError(f"{path.name} would exceed {limit // (1024 * 1024)} MiB")
    with open(path, "wb") as output:
        output.write(data)
        output.flush()
        os.fsync(output.fileno())


def _left(seconds):
    if seconds < 60:
        return 'under a minute left'
    minutes = round(seconds / 60)
    return f'about {minutes} min left'


class WriteProgress:
    """Bytes written to the USB, of the total, with time left from the rate so far.

    Reported as stage "pack" with pct, bytes, total and eta_seconds; at most every 4 MiB or half a second."""

    STEP_BYTES, STEP_SECONDS = 4 * 1024 * 1024, 0.5

    def __init__(self, job, total, clock=time.monotonic):
        self.job, self.total, self.clock = job, max(1, total), clock
        self.done, self.started = 0, clock()
        self.reported_bytes, self.reported_at = 0, self.started
        self.report(force=True)

    def add(self, count):
        self.done += count
        self.report(force=self.done >= self.total)

    def report(self, force=False):
        now = self.clock()
        if not force and self.done - self.reported_bytes < self.STEP_BYTES and now - self.reported_at < self.STEP_SECONDS:
            return
        self.reported_bytes, self.reported_at = self.done, now
        elapsed = now - self.started
        eta = (self.total - self.done) * elapsed / self.done if self.done and elapsed > 0 else None
        mb = lambda value: f'{value / 1e6:.0f}' if value >= 1e7 else f'{value / 1e6:.1f}'
        message = f'Writing stems to the USB: {mb(self.done)} of {mb(self.total)} MB'
        if eta is not None and self.done < self.total:
            message += ', ' + _left(eta)
        self.job.progress('pack', message, pct=round(100 * self.done / self.total, 1), bytes=self.done, total=self.total,
                          eta_seconds=None if eta is None else round(eta))


def copy_with_progress(pairs, job, block=1024 * 1024):
    """Copy (source, target) files in blocks, reporting progress and honouring cancellation."""
    progress = WriteProgress(job, sum(Path(source).stat().st_size for source, _ in pairs))
    for source, target in pairs:
        with open(source, 'rb') as reader, open(target, 'xb') as writer:
            while True:
                job.check()
                data = reader.read(block)
                if not data:
                    break
                writer.write(data)
                progress.add(len(data))


def publish(usb_root, file_path, track_id, source_sha256, source_codec, roles_dir, separation, version, job, page_python=None,
            source=None, commit_lock=None):
    """``source`` describes the original file: ``{'sample_rate': int, 'mp3': helper mp3 object or None, 'size': int}``.
    ``size`` is its length in bytes when ``source_sha256`` was taken; without it the index entry has no source_size.

    The roles' result.json sets the profile: 44.1 kHz roles (overcue_roles' default) become an OVPGZ004
    ``cdj2000-44k1/1`` bundle, 96 kHz roles the CDJ-3000 profile. 44.1 kHz needs FLAC pages (``page_python``).
    """
    rate = _read_roles(roles_dir)[0]["sample_rate"]
    guard = commit_lock if commit_lock is not None else nullcontext()
    if page_python is None:
        with guard:
            return _publish(usb_root, file_path, track_id, source_sha256, source_codec, roles_dir, separation, version, job,
                            source=source)
    with tempfile.TemporaryDirectory(prefix='xz-flac-pages-') as temporary:
        packed = Path(temporary) / 'pages'
        script = cache._regular(Path(os.environ['XZ_BUILDER_RESOURCES']) / 'inference/overcue_flac_pack.py')
        job.progress('pack', 'Encoding lossless FLAC stem pages')
        with ThreadPoolExecutor(max_workers=2) as pool:
            pack_future = pool.submit(
                job.run, [page_python, '-I', script, '--roles', roles_dir, '--output', packed, '--rate', str(rate), '--no-verify']
            )
            wave_future = pool.submit(render_waveforms, page_python, ['--roles', roles_dir], Path(temporary) / 'waveforms', job)
            pack_future.result()
            waves, error = wave_future.result()
        with guard:
            receipt = _publish(usb_root, file_path, track_id, source_sha256, source_codec, roles_dir,
                               separation, version, job, packed, waves, source=source)
        return {**receipt, 'waveform_error': error} if error else receipt


def _publish(usb_root, file_path, track_id, source_sha256, source_codec, roles_dir, separation, version, job,
             packed=None, waves=None, source=None):
    """Pack, verify, and index one track. Returns the receipt fields shared by both entry points."""
    explicit_no_size = isinstance(source, dict) and "size" in source and source["size"] is None
    source_size = (source or {}).get("size")
    if source_size is not None and (type(source_size) is not int or source_size <= 0):
        raise ValueError("Source size is invalid")
    source = source_record(file_path, source_sha256, source_codec, source)
    result, files = _read_roles(roles_dir)
    frames, headroom, rate = result["frames"], float(result["headroom_gain"]), result["sample_rate"]
    profile = PROFILES[rate]
    if not packed and rate != UNLABELLED_RATE:
        raise ValueError(f"{rate} Hz stems need FLAC pages")
    waveforms, waveform_error = _generated_waveforms(waves, frames, rate)
    pcm = {role: result["roles"][role]["sha256"] for role in ROLES}
    prepared_tables = {role: _read_flac_table_sha(packed / role_file(role), frames, rate) for role in ROLES} if packed else None
    codec = profile["page_codec"] if packed else 'zlib'
    bundle = flac_bundle_name(codec, pcm, prepared_tables) if packed else bundle_name(pcm)
    mods = cache._safe_path(Path(usb_root) / "CDJMODS")
    mods.mkdir(exist_ok=True)
    stems = cache._safe_path(mods / "stems")
    stems.mkdir(exist_ok=True)
    is_replaceable = lambda other: replaceable(stems, other)
    with exclusive_lock(cache._safe_path(mods / ".xz-mods.lock"), "Another XZ Mods window is writing stems to this USB"):
        _sweep(mods, stems)
        index, raw_index = read_index(mods)
        stale = conflicts(index, track_id, file_path, bundle)
        _require_replaceable(index, stale, file_path, is_replaceable)
        previous = {index[name][key].get("bundle") for name, key in stale} - {bundle}
        folder = cache._safe_path(stems / bundle)
        tables = None
        if folder.exists():
            job.progress("verify", "Checking the stems already on this USB")
            try:
                tables = _existing_bundle(folder, pcm, frames, source_sha256, rate)
            except (OSError, ValueError):
                if not owned_by_xz_mods(stems, bundle):
                    raise ValueError(f"CDJMODS/stems/{bundle} already exists with different content. "
                                     "XZ Mods left it unchanged.") from None
                # Our own damaged or outdated bundle: keep it aside rather than delete, then rebuild.
                os.rename(folder, stems / f".xz-mods-replaced-{bundle}-{os.urandom(4).hex()}")
        if tables is None:
            job.progress("pack", "Writing OverCue stem files to the USB")
            staging = Path(tempfile.mkdtemp(prefix=STAGING, dir=stems))
            try:
                if packed:
                    copy_with_progress([(packed / role_file(role), staging / role_file(role)) for role in ROLES], job)
                else:
                    with ThreadPoolExecutor(max_workers=min(len(ROLES), os.cpu_count() or 1)) as pool:
                        records = dict(zip(ROLES, pool.map(lambda role: pack_role(files[role], staging / role_file(role), job.check), ROLES)))
                    if any(records[role]["sha256"] != pcm[role] for role in ROLES):
                        raise ValueError("Rendered role changed while packing")
                tables = {}
                job.progress("verify", f"Reading back every stem page: part 1 of {len(ROLES)}", pct=0.0)
                with ThreadPoolExecutor(max_workers=min(len(ROLES), os.cpu_count() or 1)) as pool:
                    futures = {pool.submit(verify_role, staging / role_file(role), pcm[role], frames, rate): role for role in ROLES}
                    done_count = 0
                    for future in as_completed(futures):
                        role = futures[future]
                        tables[role] = future.result()
                        done_count += 1
                        shown = min(len(ROLES), done_count + 1) if done_count < len(ROLES) else len(ROLES)
                        job.progress("verify", f"Reading back every stem page: part {shown} of {len(ROLES)}",
                                     pct=round(100 * done_count / len(ROLES), 1))
                if prepared_tables and tables != prepared_tables:
                    raise ValueError("Packed stem table changed while copying")
                if waveforms:
                    try:
                        _copy_waveforms(waves, staging, waveforms, frames, rate)
                    except (OSError, ValueError) as error:
                        for name in WAVEFORM_FILES:
                            for leftover in (staging / name, staging / (WAVEFORM_TEMPORARY + name)):
                                if leftover.exists():
                                    leftover.unlink()
                        waveforms, waveform_error = None, f"Stem waveforms were not written: {error}"
                # loudness_gain stays 1: the device aligns the stored full mix to its own decode, and that
                # scale already undoes the headroom. Dividing by it again would play every stem too loud.
                # Every profile keeps all decoded MP3 frames and inserts none. Under decoded-timeline/1 the
                # 44.1 kHz profile records latency_pad_frames 0 (FORMAT.md); source.mp3 keeps the encoder delay.
                policy = profile["entry"].get("source_timing_policy")
                pad = 0 if policy == "decoded-timeline/1" else mp3_timing.latency_pad_frames(
                    source.get("mp3"), source["sample_rate"], rate)
                runtime = {"sample_rate": rate, "channels": 2, "format": "s16le", "frames": frames,
                           "latency_pad_frames": pad, "headroom_gain": headroom, "page_codec": codec}
                if policy:
                    runtime["source_timing_policy"] = policy
                _write_json(staging / "overcue-manifest.json", {
                    "schema": profile["manifest_schema"],
                    "writer": {"name": WRITER, "version": version, "beta": True},
                    "source": source,
                    "runtime": runtime,
                    "separation": separation,
                    "roles": {role: {"file": role_file(role), "bytes": frames * 4, "sha256": pcm[role],
                                     "page_table_sha256": tables[role], "loudness_gain": 1.0} for role in ROLES},
                    **({"waveforms": waveforms} if waveforms else {})})
                job.check()
                cache._publish_new(staging, folder)
            finally:
                if staging.exists():
                    shutil.rmtree(cache._safe_path(staging))
            rebuilt = True
        else:
            rebuilt = False
            if waveforms and owned_by_xz_mods(stems, bundle) and not has_waveforms(folder, frames, rate):
                job.progress("waveforms", "Adding the stem waveforms to the stems already on this USB")
                try:
                    _install_waveforms(folder, waves, waveforms, frames, rate)
                except (OSError, ValueError) as error:
                    waveform_error = f"Stem waveforms were not written: {error}"
        entry = {"bundle": bundle, "file_path": file_path, "frames": frames, "three_part": 1, "page_bytes": PAGE_BYTES, "page_codec": codec,
                 **profile["entry"]}
        for role in ROLES:
            key = role.replace("-", "_")
            entry[key + "_sha256"] = pcm[role]
            entry[key + "_page_table_sha256"] = tables[role]
        entry["source_sha256"] = source_sha256
        if source_size is not None:
            # The player compares a loaded file's size with these before it hashes the file to find stems by content.
            entry["source_size"] = source_size
        entry["separation"] = separation
        merged, replaced = merge(index, track_id, entry, is_replaceable)
        if merged is not None:
            table, key = index_slot(track_id)
            skip_entry = merged.get(table, {}).get(key) if explicit_no_size else None
            add_source_sizes(usb_root, stems, merged, job, skip=skip_entry)
        v2 = cache._safe_path(mods / "index-v2")
        prepared_v2 = overcue_index_v2.prepare(merged if merged is not None else index) if v2.is_dir() else None
        with _INDEX_LOCK:
            if merged is not None:
                job.check()
                index_path = cache._safe_path(mods / "index.json")
                current = cache._regular(index_path).read_bytes() if index_path.exists() else None
                if current != raw_index:
                    raise ValueError("CDJMODS/index.json changed while XZ Mods was working. Try again.")
                handle, pending = tempfile.mkstemp(prefix=".index.json.", suffix=".tmp", dir=mods)
                os.close(handle)
                pending = Path(pending)
                try:
                    _write_json(pending, merged, compact=True, limit=MAX_INDEX_JSON)
                    if prepared_v2 is not None:
                        overcue_index_v2.mark_pending(mods)
                    os.replace(pending, index_path)
                finally:
                    if pending.exists():
                        pending.unlink()
            published, _ = read_index(mods)
            table, key = index_slot(track_id)
            written = published.get(table, {}).get(key, {})
            if (written.get("bundle") != bundle or conflicts(published, track_id, file_path, bundle)
                    or (merged is not None and written.get("source_sha256") != source_sha256)):
                raise ValueError("CDJMODS/index.json did not read back as written")
            if prepared_v2 is not None:
                overcue_index_v2.mark_pending(mods)
                overcue_index_v2.publish(mods, prepared_v2)
            removed = remove_replaced(stems, published, previous)
    receipt = {"bundle": bundle, "frames": frames, "reused": merged is None and not rebuilt,
               "replaced_previous": replaced, "verified": True, "page_codec": codec, "sample_rate": rate,
               "waveforms": has_waveforms(folder, frames, rate)}
    if removed:
        receipt["removed_previous"] = removed
    return {**receipt, "waveform_error": waveform_error} if waveform_error else receipt
