"""Safe paths, compatible WAV/FLAC inspection, and upstream stemd cache identity.

The builder only reads stemd caches (to import their stems); it writes OverCue bundles.
"""
from __future__ import annotations

import ctypes
import errno
import hashlib
import math
import json
import os
from pathlib import Path
import re
import shutil
import stat
import struct
import sys
import subprocess
import wave

FNV_OFFSET = 1469598103934665603
FNV_PRIME = 1099511628211
WINDOW = 65536


def _safe_path(value: str | os.PathLike) -> Path:
    path = Path(value).absolute()
    if ".." in path.parts:
        raise ValueError("Parent traversal is not allowed")
    if sys.platform == "darwin" and len(path.parts) > 1 and path.parts[1] in ("var", "tmp", "etc"):
        alias = Path('/') / path.parts[1]
        canonical = Path('/private') / path.parts[1]
        if alias.is_symlink():
            if alias.resolve() != canonical:
                raise ValueError("Unexpected macOS system directory alias")
            path = canonical.joinpath(*path.parts[2:])
    if any(":" in part for part in path.parts[1:]):
        raise ValueError("Alternate data streams are not allowed")
    for component in reversed((path, *path.parents)):
        if component.is_symlink() or (hasattr(component, "is_junction") and component.is_junction()):
            raise ValueError(f"Links and junctions are not allowed: {component}")
    return path


def _regular(value: str | os.PathLike) -> Path:
    path = _safe_path(value)
    if not stat.S_ISREG(path.stat().st_mode):
        raise ValueError(f"Expected a regular file: {path}")
    return path


# File name suffix -> the "format" the native helper reports for it.
SUPPORTED_FORMATS = {".wav": "wav", ".aif": "aiff", ".aiff": "aiff", ".flac": "flac", ".mp3": "mp3",
                     ".m4a": "aac", ".mp4": "aac", ".aac": "aac"}
SUPPORTED_SUFFIXES = tuple(SUPPORTED_FORMATS)
MIN_RATE, MAX_RATE = 8000, 192000
READABLE = "WAV, AIFF, FLAC, MP3 and AAC (M4A)"

# The native helper prints "code: detail" on failure. Each code gets one plain-language reason.
HELPER_PROBLEMS = {
    "open": "{name} could not be opened. Check that the file is still there and that no other program has it open.",
    "format": "{name} is not WAV, AIFF, FLAC, MP3 or AAC audio, although its name ends in {suffix}. "
              "Export it again from your DJ software or audio editor.",
    "damaged": "{name} could not be read ({detail}). The file looks damaged. Export or copy it again.",
    "encoding": "{name} holds compressed audio ({detail}). XZ Mods reads uncompressed WAV and AIFF. "
                "Export it again as 16-bit or 24-bit PCM.",
    "alac": "{name} holds Apple Lossless audio (ALAC). XZ Mods reads normal AAC in M4A files. "
            "Export it as WAV, AIFF or FLAC to keep the full quality.",
    "he-aac": "{name} holds HE-AAC, a low-bitrate AAC. XZ Mods reads normal AAC (AAC-LC). Export it as M4A with normal AAC, or as WAV, AIFF or FLAC.",
    "aac-type": "{name} holds a type of AAC XZ Mods does not read ({detail}). It reads mono and stereo AAC-LC in M4A files, "
                "from 32 kHz, without copy protection. Export it as M4A, WAV, AIFF or FLAC.",
    "rate": "{name} has a sample rate of {detail}. XZ Mods reads 8 kHz to 192 kHz. Export it at 44.1 kHz or 48 kHz.",
    "channels": "{name} has {detail} audio channels. XZ Mods reads mono and stereo. Export a stereo version.",
    "length": "{name} is longer than stems allow (about 23 minutes).",
    "empty": "{name} holds no audio.",
    "truncated": "{name} ends early or is damaged ({detail}). Wait until copying has finished, or export it again.",
}


def helper_problem(path: Path, stderr: str) -> str:
    """The plain-language reason for a native helper failure on ``path``."""
    line = (stderr or "").strip().splitlines()[-1:] or [""]
    code, _, detail = line[0].partition(": ")
    template = HELPER_PROBLEMS.get(code)
    if template is None:
        return f"XZ Mods could not read {path.name}: {line[0][:300] or 'the audio helper stopped without a reason'}"
    return template.format(name=path.name, suffix=path.suffix, detail=detail.strip()[:200])


def unsupported_format(path: Path) -> str:
    kind = path.suffix.lstrip('.').upper() + ' files' if path.suffix else 'files without a type'
    return (f"XZ Mods cannot use {path.name}. It prepares and imports stems for {READABLE} tracks, not {kind}. "
            "Export the track in one of those formats from your DJ software.")


def frames_at_44100(source_frames: int, rate: int) -> int:
    """Decoded length after polyphase resampling to 44.1 kHz: ceil(frames * 44100 / rate)."""
    return -(-int(source_frames) * 44100 // int(rate))


def inspect_audio(path: str | os.PathLike) -> dict:
    """Inspect WAV, AIFF, FLAC, MP3 or AAC audio with XZ_AUDIO_HELPER; plain 44.1 kHz PCM16 WAV needs no helper.

    "frames" is always the 44.1 kHz frame count the pipeline works in;
    "source_frames" and "sample_rate" describe the file itself.
    XZ_AUDIO_HELPER is a trusted application configuration, never a media field.
    It must point to the bundled native executable, not a shell command.
    """
    path = _regular(path)
    before = path.stat()
    suffix = path.suffix.lower()
    if suffix not in SUPPORTED_FORMATS:
        raise ValueError(unsupported_format(path))
    helper = os.environ.get("XZ_AUDIO_HELPER")
    if helper:
        if not Path(helper).is_absolute():
            raise ValueError("XZ_AUDIO_HELPER must be an absolute executable path")
        executable = _regular(helper)
        result = subprocess.run([str(executable), "inspect", str(path)],
                                capture_output=True, text=True, encoding="utf-8", timeout=120,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        if result.returncode:
            raise ValueError(helper_problem(path, result.stderr))
        try:
            info = json.loads(result.stdout)
            source_frames, rate = info["frames"], info["sample_rate"]
            valid = (type(source_frames) is int and source_frames > 0 and type(rate) is int
                     and MIN_RATE <= rate <= MAX_RATE and (info["channels"], info["sample_width"]) == (2, 2)
                     and isinstance(info["format"], str) and info["pcm_bytes"] == source_frames * 4)
        except (ValueError, KeyError, TypeError) as exc:
            raise ValueError("The audio helper returned an answer XZ Mods cannot read. Reinstall XZ Mods.") from exc
        if not valid:
            raise ValueError("The audio helper returned an answer XZ Mods cannot read. Reinstall XZ Mods.")
        if info["format"] != SUPPORTED_FORMATS[suffix]:
            raise ValueError(f"{path.name} holds {info['format'].upper()} audio, although its name ends in {path.suffix}. "
                             "Export it again from your DJ software or audio editor.")
        if _identity(before) != _identity(path.stat()):
            raise ValueError(f"{path.name} changed while XZ Mods was reading it. Wait until copying has finished, then try again.")
        return {**info, "frames": frames_at_44100(source_frames, rate), "source_frames": source_frames,
                "path": str(path), "file_bytes": before.st_size}
    if suffix != ".wav":
        raise ValueError("FLAC, AIFF, MP3 and AAC require the bundled XZ_AUDIO_HELPER executable")
    try:
        with wave.open(str(path), "rb") as audio:
            frames = audio.getnframes()
            if (audio.getnchannels(), audio.getsampwidth(), audio.getframerate(), audio.getcomptype()) != (2, 2, 44100, "NONE"):
                raise ValueError("Audio must be PCM16 stereo WAV at 44100 Hz")
            if frames <= 0:
                raise ValueError("Audio must contain at least one frame")
            remaining = frames * 4
            while remaining:
                block = audio.readframes(min(16384, remaining // 4))
                if not block or len(block) % 4 or len(block) > remaining:
                    raise ValueError("WAV PCM data is truncated or malformed")
                remaining -= len(block)
    except (wave.Error, EOFError) as exc:
        raise ValueError(f"Invalid compatible WAV: {exc}") from exc
    after = path.stat()
    if _identity(before) != _identity(after):
        raise ValueError("Audio changed during inspection")
    return {"path": str(path), "frames": frames, "source_frames": frames, "sample_rate": 44100,
            "channels": 2, "sample_width": 2, "pcm_bytes": frames * 4,
            "source_channels": 2, "source_bits": 16, "file_bytes": after.st_size}


def _identity(info: os.stat_result) -> tuple:
    return info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns


def track_key(path: str | os.PathLike, frames: int | None = None) -> str:
    """Hash original bytes using upstream's nonstandard FNV offset and windows.

    Explicit frames must be the original track's decoded 44100 Hz frame count.
    Omitting it inspects the source WAV/FLAC using the configured decoder.
    """
    path = _regular(path)
    if frames is None:
        frames = inspect_audio(path)["frames"]
    if type(frames) is not int or not 0 < frames < 2**64:
        raise ValueError("Decoded frame count must be a positive uint64")
    before = path.stat()
    length = before.st_size
    if length <= 0:
        raise ValueError("Source track is empty")
    with path.open("rb") as source:
        chunks = [struct.pack("<QQ", length, frames), source.read(min(length, WINDOW))]
        if length > WINDOW:
            source.seek(length - WINDOW)
            chunks.append(source.read(WINDOW))
    if _identity(before) != _identity(path.stat()):
        raise ValueError("Source changed during hashing")
    value = FNV_OFFSET
    for block in chunks:
        for byte in block:
            value = ((value ^ byte) * FNV_PRIME) & 0xffffffffffffffff
    return f"{value:016x}"


def _gain(value: float) -> float:
    try:
        value = struct.unpack("<f", struct.pack("<f", float(value)))[0]
        reciprocal = struct.unpack("<f", struct.pack("<f", 1.0 / value))[0]
    except (OverflowError, ZeroDivisionError, TypeError, ValueError) as exc:
        raise ValueError("Normalization gain must be finite, positive and usable as float32") from exc
    # The native metadata parser rejects strtof underflow, including subnormals.
    if value < 2**-126 or not math.isfinite(value) or not math.isfinite(reciprocal):
        raise ValueError("Normalization gain must be finite, positive and usable as float32")
    return value


def _publish_new(source: Path, target: Path) -> None:
    # POSIX rename can replace an empty directory, so require no-replace semantics.
    if sys.platform == "win32":
        os.rename(source, target)
    elif sys.platform == "darwin":
        libc = ctypes.CDLL(None, use_errno=True)
        rename = libc.renamex_np
        rename.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint]
        rename.restype = ctypes.c_int
        if rename(os.fsencode(source), os.fsencode(target), 0x4):  # RENAME_EXCL
            error = ctypes.get_errno()
            if error == errno.ENOTSUP:
                _publish_fat_new(source, target)
                return
            raise OSError(error, os.strerror(error), str(target))
    elif sys.platform.startswith("linux"):
        libc = ctypes.CDLL(None, use_errno=True)
        rename = getattr(libc, "renameat2", None)
        if rename is None:
            raise OSError("Atomic no-replace directory publication is unavailable")
        rename.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
        rename.restype = ctypes.c_int
        if rename(-100, os.fsencode(source), -100, os.fsencode(target), 1):
            error = ctypes.get_errno()
            raise OSError(error, os.strerror(error), str(target))
    else:
        raise OSError("Atomic no-replace cache publication supports Windows, macOS and Linux")


def _publish_fat_new(source: Path, target: Path) -> None:
    """For a macOS volume without exclusive rename (FAT32 has none; the file system says
    so with ENOTSUP, whatever it is). Create exclusively, verify, then retire staging.

    Stem indexes are published after complete bundles. A new loader's first write
    is not crash-atomic on such a volume; no pre-existing file or directory is replaced.
    """
    created = []

    def remember(path, identity):
        created.append((path, (identity.st_dev, identity.st_ino)))

    def copy_file(original, destination):
        with destination.open('xb') as output:
            remember(destination, os.fstat(output.fileno()))
            with original.open('rb') as input:
                shutil.copyfileobj(input, output, 1024 * 1024)
            output.flush()
            os.fsync(output.fileno())
        with original.open('rb') as input, destination.open('rb') as output:
            if hashlib.file_digest(input, 'sha256').digest() != hashlib.file_digest(output, 'sha256').digest():
                raise OSError('New FAT file failed readback verification')

    try:
        if source.is_dir():
            target.mkdir()
            remember(target, target.stat())
            for item in sorted(source.rglob('*')):
                if item.is_symlink():
                    raise ValueError('Links are not allowed in a prepared bundle')
                destination = target / item.relative_to(source)
                if item.is_dir():
                    destination.mkdir()
                    remember(destination, destination.stat())
                else:
                    copy_file(item, destination)
        else:
            copy_file(source, target)
    except BaseException:
        for path, identity in reversed(created):
            try:
                current = path.stat(follow_symlinks=False)
                if (current.st_dev, current.st_ino) == identity:
                    path.rmdir() if stat.S_ISDIR(current.st_mode) else path.unlink()
            except OSError:
                pass  # Retain foreign additions; never remove a directory recursively.
        raise
    if source.is_dir():
        shutil.rmtree(source)
    else:
        source.unlink()


def validate_model_id(separation_id):
    if (not isinstance(separation_id,str) or not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_.-]{0,95}",separation_id)
            or separation_id.endswith('.') or separation_id.split('.')[0].upper() in
            {'CON','PRN','AUX','NUL',*(f'COM{i}' for i in range(1,10)),*(f'LPT{i}' for i in range(1,10))}):
        raise ValueError('Separation ID must be a safe portable directory name')
    return separation_id
