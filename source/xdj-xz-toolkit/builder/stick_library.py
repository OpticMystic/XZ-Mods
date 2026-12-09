# SPDX-License-Identifier: MIT
"""A USB's tracks from both rekordbox libraries: the Device Library (export.pdb) and Device Library Plus
(exportLibrary.db, read by builder/onelibrary.py). A stick can carry both, listing different tracks.

One entry per file, as the XDJ-XZ's MODERN lists them (mods/shell_library.h): a track both libraries list keeps its
export.pdb id and fields; a track only in Device Library Plus gets id PLUS_BASE + its content id and
library "device_library_plus". The same file = the same path after NFC normalisation and casefolding (FAT and exFAT
names ignore case; file pickers and exporters may compose accents differently), as rekordbox_pdb.find_track matches.
A Plus file that does not read leaves the Device Library's tracks as they are."""
from __future__ import annotations

import os
from pathlib import Path
import unicodedata

from . import cache, onelibrary, rekordbox_pdb

PLUS_BASE = 0x40000000


def is_plus_id(track_id: int) -> bool:
    return int(track_id) >= PLUS_BASE


def content_id(track_id: int) -> int:
    """The Device Library Plus content id of a Plus-only id."""
    return int(track_id) - PLUS_BASE


def _folded(path: str) -> str:
    return unicodedata.normalize("NFC", path.replace("\\", "/")).casefold()


def has_library(root: str | os.PathLike) -> bool:
    """The USB carries either rekordbox library."""
    return Path(root).joinpath(*rekordbox_pdb.EXPORT_PDB).is_file() or onelibrary.present(root)


def tracks(root: str | os.PathLike) -> list[dict]:
    """Every track of the USB once (see the module text). Raises ValueError when neither library reads."""
    root = Path(root)
    pdb = root.joinpath(*rekordbox_pdb.EXPORT_PDB)
    found = []
    if pdb.is_file():
        found = [{**t, "library": "device_library"} for t in rekordbox_pdb.library_tracks(cache._regular(pdb))]
    if not onelibrary.present(root):
        if not pdb.is_file():
            raise ValueError(rekordbox_pdb.NO_EXPORT)
        return found
    try:
        plus = onelibrary.library_tracks(root)
    except (onelibrary.OneLibraryError, OSError):
        if not pdb.is_file():
            raise
        return found
    have = {_folded(t["file_path"]) for t in found}
    for t in plus:
        if _folded(t["file_path"]) not in have and t["id"] < PLUS_BASE:
            have.add(_folded(t["file_path"]))
            found.append({**t, "id": PLUS_BASE + t["id"], "library": "device_library_plus"})
    return found


def find_track(usb_root: str | os.PathLike, file_path: str) -> tuple[int, str]:
    """(track id, stored path) for a /Contents/... path: the Device Library's first (rekordbox_pdb.find_track), else
    Device Library Plus's (id PLUS_BASE + content id)."""
    root = Path(usb_root)
    pdb_error = None
    if root.joinpath(*rekordbox_pdb.EXPORT_PDB).is_file():
        try:
            return rekordbox_pdb.find_track(root, file_path)
        except ValueError as exc:
            if str(exc) != rekordbox_pdb.NOT_EXPORTED:
                raise
            pdb_error = exc
    if not onelibrary.present(root):
        raise pdb_error or ValueError(rekordbox_pdb.NO_EXPORT)
    wanted = _folded(file_path)
    rows = [(t["id"], t["file_path"]) for t in onelibrary.library_tracks(root)]
    matches = [row for row in rows if row[1] == file_path] or [row for row in rows if _folded(row[1]) == wanted]
    if not matches:
        raise ValueError(rekordbox_pdb.NOT_EXPORTED)
    if len(matches) > 1:
        raise ValueError(rekordbox_pdb.AMBIGUOUS)
    return PLUS_BASE + matches[0][0], matches[0][1]
