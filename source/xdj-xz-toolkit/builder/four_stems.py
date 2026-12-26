# SPDX-License-Identifier: MIT
"""Four-stem sets: drums, other, vocals and bass as separate files, so the XDJ-XZ can mute the bass alone.

One folder per track under <usb>/STEMS holds source.json, which names the audio file by fingerprint and size, and
four Ogg Vorbis files made by four_stem_pack.py. mods/audio/foreign_stems.c is the acceptance reader. It ignores
names that start with a dot, refuses a file that two sets match, and is asked only when the track has no OverCue
entry. So a set is published before XZ Mods drops its own three stems for the track, and the player never finds a
moment without stems. Stdlib only. Another app's set or bundle is never replaced.
"""
from __future__ import annotations
import json
import math
import os
from pathlib import Path
import re
import shutil
import tempfile
from typing import NamedTuple
from . import cache, usb, overcue_writer as writer
from .host import executable
from .jobs import exclusive_lock

FORMAT = "four-stems/1"
FOLDER = "STEMS"
CARD = "source.json"
ROLES = ("drums", "other", "vocals", "bass")
FILES = {role: f"{role}.ogg" for role in ROLES}
SAMPLE_RATE = 44100
COUNTS = (3, 4)
PARTS = ("vocals", "harmonics", "bass")  # What the separation is asked for; drums are what is left of the track.
NAME = re.compile(r"[0-9a-f]{16}")
STAGING = ".xz-mods-staging-"
REPLACED = ".xz-mods-replaced-"
BUSY = "Another XZ Mods window is writing stems to this USB"
REFUSAL = "Another app already prepared four stems for this track. XZ Mods left them unchanged."


def requested_count(request):
    """A request's ``stem_count``: 3 (default, OverCue bundles) or 4 (a set with its own bass, XDJ-XZ only)."""
    count = request.get("stem_count") if isinstance(request, dict) else None
    count = 3 if count is None else count
    if type(count) is not int or count not in COUNTS:
        raise ValueError("Stem count must be 3 or 4")
    if count == 4 and writer.requested_rate(request) != SAMPLE_RATE:
        raise ValueError("Four stems play on the XDJ-XZ only. Choose the XDJ-XZ as this USB's player, or make three stems.")
    return count


def fingerprint(path):
    """(fingerprint, size) as the player computes them: FNV-1a 64 over the decimal size and a line feed, then up to
    64 KiB from the start, from the middle and from the end of the file."""
    with cache._regular(path).open("rb") as stream:
        size = stream.seek(0, 2)
        value = 14695981039346656037
        parts = [b"%d\n" % size]
        for offset in (0, max(0, size // 2 - 32768), max(0, size - 65536)):
            stream.seek(offset)
            parts.append(stream.read(65536))
    for part in parts:
        for byte in part:
            value = (value ^ byte) * 1099511628211 & 0xffffffffffffffff
    return f"fnv1a64:{value:016x}", size


class StemSet(NamedTuple):
    folder: Path
    fingerprint: str
    size: int
    card: dict

    @property
    def ours(self):
        made_by = self.card.get("writer")
        return isinstance(made_by, dict) and made_by.get("name") == writer.WRITER

    @property
    def file_path(self):
        source = self.card.get("source")
        return source.get("file_path") if self.ours and isinstance(source, dict) else None


def read_sets(root):
    """Every set the player would consider, from the cards alone."""
    base = cache._safe_path(Path(root) / FOLDER)
    if not base.is_dir():
        return []
    found = []
    for folder in sorted(base.iterdir()):
        if folder.name.startswith(".") or folder.is_symlink() or not folder.is_dir():
            continue
        try:
            card = json.loads(writer._read_bytes(folder / CARD, "Stem set"))
        except (OSError, ValueError):
            continue
        size = card.get("size") if isinstance(card, dict) else None
        if type(size) is int and isinstance(card.get("fp"), str):
            found.append(StemSet(folder, card["fp"], size, card))
    return found


def matching(sets, source):
    """The sets made for this audio file. The file is read only when a set names its size."""
    size = Path(source).stat().st_size
    candidates = [item for item in sets if item.size == size]
    if not candidates:
        return []
    value = fingerprint(source)[0]
    return [item for item in candidates if item.fingerprint == value]


def playable(sets, source, count):
    """The sets the app reports for a track. With three stems chosen, a track whose only set is another app's stays
    open to preparation, as OverCue stems would come first; with four, that set is the track's stems."""
    found = matching(sets, source)
    return found if count == 4 or any(item.ours for item in found) else []


def check_writable(root, file_path, source, source_sha256):
    """Fail before a long separation if other stems would keep playing, or would make the player refuse both sets."""
    writer.check_removable(root, file_path, source_sha256)
    _require_replaceable(root, read_sets(root), source)


def _require_replaceable(root, sets, source):
    found = matching(sets, source)
    folder = Path(root) / FOLDER / fingerprint(source)[0][8:]
    ours = any(item.ours and item.folder == folder for item in sets)
    # A folder left with nothing but dot files (macOS writes them) is free.
    taken = not ours and folder.exists() and any(not child.name.startswith(".") for child in folder.iterdir())
    if taken or any(not item.ours for item in found):
        raise ValueError(REFUSAL)
    return found


def _sweep(base):
    """Finish or undo what an interrupted run left; only XZ Mods creates these names, and only under the USB lock.
    A run can also stop while it deletes the three stems it replaced, which only this app would ever find."""
    mods = base.parent / "CDJMODS"
    writer._sweep(mods, mods / "stems")
    for leftover in sorted(base.glob(REPLACED + "*")):
        published = base / leftover.name[len(REPLACED):]
        if NAME.fullmatch(published.name) and not published.exists():
            os.rename(cache._safe_path(leftover), published)
        else:
            shutil.rmtree(cache._safe_path(leftover))
    for leftover in base.glob(STAGING + "*"):
        shutil.rmtree(cache._safe_path(leftover))


def _superseded(root, item, found, file_path):
    """An XZ Mods set to delete once this track has new stems: one that matches its audio file, or one made for the
    same path before the file changed. A copy of the older file elsewhere on the USB still plays with the latter."""
    return item.ours and (item in found or item.file_path == file_path and not _plays(root, item))


def _plays(root, item):
    """Whether an audio file on the USB matches this set. Only files of its size are read; doubt keeps the set."""
    def unreadable(error):
        raise error
    try:
        for folder, _, names in os.walk(Path(root) / "Contents", onerror=unreadable):
            for name in names:
                path = Path(folder) / name
                if path.stat().st_size == item.size and fingerprint(path)[0] == item.fingerprint:
                    return True
    except (OSError, ValueError):
        return True
    return False


def _place(staging, target):
    """Give a checked set its final name in one rename. cache._publish_new copies file by file on a USB without
    exclusive rename (FAT32 on macOS), and unplugging it then would leave part of a set under the final name, which
    the next run could not tell from another app's. A rename never replaces a folder that holds files."""
    os.rename(cache._safe_path(staging), cache._safe_path(target))


def _delete(item):
    """Take a set out of the player's sight in one rename, then delete it."""
    doomed = item.folder.parent / f"{STAGING}removed-{item.folder.name}-{os.urandom(4).hex()}"
    os.rename(cache._safe_path(item.folder), doomed)
    shutil.rmtree(doomed, ignore_errors=True)


def _read_packed(folder):
    folder = cache._safe_path(folder)
    result = writer._parse_json(writer._read_bytes(folder / "result.json", "Four-stem result"), "Four-stem result")
    frames, gain, stems = result.get("frames"), result.get("gain"), result.get("stems")
    if (type(frames) is not int or frames <= 0 or result.get("sample_rate") != SAMPLE_RATE or result.get("codec") != "vorbis"
            or not isinstance(gain, (int, float)) or not math.isfinite(gain) or not 0 < gain <= 1
            or not isinstance(stems, dict) or set(stems) != set(ROLES)):
        raise ValueError("Four-stem result is invalid")
    for role in ROLES:
        record = stems[role]
        if record.get("file") != FILES[role] or cache._regular(folder / FILES[role]).stat().st_size != record.get("bytes"):
            raise ValueError(f"{FILES[role]}: encoded stem is invalid")
    return result


def _check_file(path, frames, job, resources):
    """Decode one file completely with the player's own Vorbis decoder; return its frame count."""
    output = job.run([executable(resources, "xz-overcue-check"), "--stem", path])
    result = json.loads(output)
    if result.get("verified") is not True or frames is not None and result.get("frames") != frames:
        raise ValueError(f"{Path(path).name} does not have the track's length")
    return result["frames"]


def publish(root, file_path, source, source_sha256, packed, separation, version, job, resources):
    """Write one set, check it on the USB, make it the track's only stems and return the receipt."""
    result = _read_packed(packed)
    value, size = fingerprint(source)
    frames = result["frames"]
    mods = cache._safe_path(Path(root) / "CDJMODS")
    mods.mkdir(exist_ok=True)
    base = cache._safe_path(Path(root) / FOLDER)
    with exclusive_lock(cache._safe_path(mods / ".xz-mods.lock"), BUSY):
        base.mkdir(exist_ok=True)
        _sweep(base)
        writer.check_removable(root, file_path, source_sha256)
        sets = read_sets(root)
        found = _require_replaceable(root, sets, source)
        stale = [item for item in sets if _superseded(root, item, found, file_path)]
        target = base / value[8:]
        staging = Path(tempfile.mkdtemp(prefix=STAGING, dir=base))
        try:
            job.progress("pack", "Writing four stems to the USB")
            writer.copy_with_progress([(Path(packed) / FILES[role], staging / FILES[role]) for role in ROLES], job)
            for number, role in enumerate(ROLES):
                job.progress("verify", f"Reading back every stem: part {number + 1} of {len(ROLES)}", pct=25.0 * number)
                path = staging / FILES[role]
                with path.open("rb+") as written:
                    os.fsync(written.fileno())
                if usb.sha(path) != result["stems"][role]["sha256"]:
                    raise ValueError(f"{path.name} changed while it was copied to the USB")
                _check_file(path, frames, job, resources)
            writer._write_json(staging / CARD, {
                "fp": value, "size": size, "format": FORMAT, "writer": {"name": writer.WRITER, "version": version},
                "source": {"file_path": file_path, "sha256": source_sha256, "codec": Path(file_path).suffix.lower()[1:]},
                "separation": separation,
                "runtime": {"sample_rate": SAMPLE_RATE, "channels": 2, "frames": frames, "codec": "vorbis",
                            "quality": result.get("quality"), "gain": result["gain"]},
                "stems": {role: {key: result["stems"][role][key] for key in ("file", "bytes", "sha256")} for role in ROLES}})
            job.check()
            aside = None
            if target.exists():
                aside = base / (REPLACED + target.name)
                os.rename(target, aside)
            try:
                _place(staging, target)
            except BaseException:
                if aside is not None:
                    os.rename(aside, target)
                raise
            if aside is not None:
                shutil.rmtree(aside, ignore_errors=True)
        finally:
            if staging.exists():
                shutil.rmtree(cache._safe_path(staging))
        for item in stale:
            if item.folder != target and item.folder.exists():
                _delete(item)
        if [item.folder for item in matching(read_sets(root), source)] != [target]:
            raise ValueError("The four stems did not read back as written")
        removed = writer.remove_entries(mods, file_path, source_sha256, job)
    receipt = {"set": target.name, "frames": frames, "reused": False, "replaced_previous": bool(stale or removed), "verified": True,
               "stem_count": 4, "page_codec": "vorbis", "sample_rate": SAMPLE_RATE, "waveforms": False,
               "stored_bytes": sum(result["stems"][role]["bytes"] for role in ROLES)}
    return {**receipt, "removed_previous": removed} if removed else receipt


def resume(root, file_path, source, source_sha256, job, resources):
    """Finish a run that was cut between the new set and the old stems. None when there is nothing to finish."""
    mods = cache._safe_path(Path(root) / "CDJMODS")
    if not mods.is_dir() or not writer.entries_for(writer.read_index(mods)[0], file_path, source_sha256):
        return None
    found = matching(read_sets(root), source)
    if len(found) != 1 or not found[0].ours:
        return None
    try:
        checked = verify(found[0], job, resources)
    except (OSError, ValueError, RuntimeError):
        return None
    with exclusive_lock(cache._safe_path(mods / ".xz-mods.lock"), BUSY):
        _sweep(found[0].folder.parent)
        removed = writer.remove_entries(mods, file_path, source_sha256, job)
    return {"set": found[0].folder.name, "frames": checked["frames"], "reused": True, "replaced_previous": bool(removed),
            "verified": True, "stem_count": 4, "page_codec": "vorbis", "sample_rate": SAMPLE_RATE, "waveforms": False,
            "stored_bytes": stored_bytes(found[0])}


def remove(root, file_path, source):
    """Delete XZ Mods' own set for a track whose three stems were just published; the player already prefers those."""
    base = cache._safe_path(Path(root) / FOLDER)
    if not base.is_dir():
        return []
    removed = []
    with exclusive_lock(cache._safe_path(Path(root) / "CDJMODS" / ".xz-mods.lock"), BUSY):
        _sweep(base)
        sets = read_sets(root)
        found = matching(sets, source)
        for item in sets:
            if _superseded(root, item, found, file_path):
                _delete(item)
                removed.append(item.folder.name)
    return removed


def drop_superseded(track):
    """After a three-stem publish. A set that cannot be removed now is only wasted space, not an error."""
    try:
        return remove(track.usb_root, track.file_path, track.source)
    except (OSError, ValueError, RuntimeError):
        return []


def stored_bytes(item):
    """Bytes of the set's four files. A missing file, or one whose size is not the recorded one, raises."""
    recorded = item.card.get("stems") if item.ours else None
    total = 0
    for role in ROLES:
        path = item.folder / FILES[role]
        if not path.exists():
            raise ValueError(f"{path.name} is missing from the four stems")
        size = cache._regular(path).stat().st_size
        if not size or isinstance(recorded, dict) and recorded.get(role, {}).get("bytes") != size:
            raise ValueError(f"{path.name} is damaged")
        total += size
    return total


def verify(item, job, resources):
    """Decode a whole set with the player's decoder and, for XZ Mods' own, compare every file with its card."""
    stored_bytes(item)
    runtime = item.card.get("runtime") if item.ours and isinstance(item.card.get("runtime"), dict) else {}
    frames = runtime.get("frames")
    for role in ROLES:
        path = item.folder / FILES[role]
        if item.ours and usb.sha(path) != item.card.get("stems", {}).get(role, {}).get("sha256"):
            raise ValueError(f"{path.name} does not match the stems XZ Mods wrote")
        frames = _check_file(path, frames, job, resources)
    return {"format": FORMAT, "stem_count": 4, "sample_rate": SAMPLE_RATE, "channels": 2, "frames": frames, "verified_stems": len(ROLES),
            "all_audio_verified": True, "source_identity_verified": True, "audio_alignment_verified": False}


def playing(source):
    """The set the player would use for this file, or None when OverCue stems come first or no set matches."""
    source = cache._regular(source)
    parts = source.parts
    if "Contents" not in parts[1:-1]:
        return None
    at = parts.index("Contents", 1)
    root = Path(*parts[:at])
    found = matching(read_sets(root), source)
    if not found:
        return None
    mods = cache._safe_path(root / "CDJMODS")
    if mods.is_dir() and writer.entries_for(writer.read_index(mods)[0], "/" + "/".join(parts[at:]), usb.sha(source)):
        return None
    if len(found) > 1:
        raise ValueError("Two sets of four stems match this track, so the player uses neither. Remove one of them.")
    return found[0]
