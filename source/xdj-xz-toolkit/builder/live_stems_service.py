# SPDX-License-Identifier: MIT
"""The XZ Mods live stems server: a deck asks for stems of the track it has loaded, this computer fetches the
track from the unit, separates it with the app's own engine while the deck plays, and serves the stems back as
files that fill in playing order. The wire side is live_stems_server.Provider (live-stems/PROTOCOL.md).

One request of the backend runs the server until it is cancelled (`serve`). It reports through the job's
progress events: stage "live" with a `status` object, a full snapshot each time, about once a second and on
every change.

What runs where:
  this process      the provider's sockets, the track fetch (NFS client, one thread per track), bookkeeping
  xz-audio-helper   decoding the fetched file to a 44.1 kHz WAV
  engine python     live_stems_worker.py: the separators, in playing order, and the page files

Nothing here needs a fixed port: the provider takes whatever ports are free and tells the unit where it is
(PROTOCOL.md, "What the XZ Mods implementation adds"). Every packet goes to a unit's own address. The optional
automatic search listens on the Link's port 50000 and sends nothing.

The cache is the page files themselves: <data>/live-stems/banks/<bundle>/, kept when a track was separated to
its end and removed oldest first above the size limit. A bundle is named by the track's place and size on its
medium, the preset and the page format, so a track asked for again is served whole at once, without a fetch.
"""
from __future__ import annotations

import hashlib
import json
import os
import queue
import shutil
import socket
import struct
import subprocess
import threading
import time
from pathlib import Path

from . import cache, live_stems_nfs as nfs, live_stems_proto as proto, live_stems_server as server, onelibrary, rekordbox_pdb, stick_library
from .host import executable
from .jobs import Cancelled, _spawn, _terminate

PAGE_FRAMES = proto.PAGE_BYTES // 4
FORMAT = "flac-44k1"            # OVPGZ004, as the app's prepared stems for the XZ
MAX_SOURCE_BYTES = 512 << 20    # one audio file
DEFAULT_CACHE_BYTES = 5 << 30
DEFAULT_PACE = 4 << 20          # bytes a second read from the unit's medium while its decks play
IDLE_WORKER_S = 600.0           # the separators leave the GPU (and give up the engine) this long after the last track
GONE_S = 6.0                    # a deck that shows another track for this long gives up its listing
SILENT_S = 60.0                 # so does a deck that has not answered a probe for this long
RETRY_S = 20.0                  # a failed track is tried again by an ask that comes this long after the failure
STATUS_S = 1.0
DECKS = (1, 2)                  # the XZ's two stock decks, as Link players


def folder():
    from .engines import data_root
    path = cache._safe_path(data_root() / "live-stems")
    path.mkdir(parents=True, exist_ok=True)
    return path


def local_address(unit_ip: str) -> str:
    """The address of this computer on the way to the unit. No packet is sent: a UDP socket is only told where
    it would send."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.connect((unit_ip, proto.PORT_CONTROL))
        return probe.getsockname()[0]


# ---- stem files on disk, as the provider serves them ------------------------------------------------


class DiskFile:
    """A paged stem file the worker is filling: the table as far as it was announced, the data from disk."""

    def __init__(self, path: Path, pages: int, total_bytes: int, codec: int = 4):
        self.pgz = proto.Pgz(codec, pages, total_bytes)
        self.head = bytearray(b"OVPGZ00" + str(codec).encode() + struct.pack(">IIQ", proto.PAGE_BYTES, pages, total_bytes)
                              + bytes(48 * pages))
        self.published = [False] * pages
        self.end = len(self.head)
        self.handle = open(path, "rb", buffering=0)   # the worker is writing this file: no stale buffer

    @property
    def size(self) -> int:
        return self.end

    @property
    def complete(self) -> bool:
        return all(self.published)

    def expanded_bytes(self, page: int) -> int:
        last = self.pgz.page_count - 1
        return proto.PAGE_BYTES if page < last else self.pgz.total_bytes - last * proto.PAGE_BYTES

    def publish(self, page: int) -> None:
        """Takes the page's table entry from the file. The worker wrote the page's data before the entry."""
        if not 0 <= page < self.pgz.page_count or self.published[page]:
            return
        self.handle.seek(24 + 48 * page)
        entry = self.handle.read(48)
        offset, compressed, expanded = struct.unpack_from(">QII", entry)
        if len(entry) != 48 or offset < len(self.head) or not compressed or expanded != self.expanded_bytes(page):
            raise ValueError("the worker's page table entry is not usable")
        self.head[24 + 48 * page:24 + 48 * (page + 1)] = entry
        self.end = max(self.end, offset + compressed)
        self.published[page] = True

    def publish_all(self) -> None:
        for page in range(self.pgz.page_count):
            self.publish(page)

    def read(self, offset: int, count: int) -> bytes:
        count = max(0, min(count, self.end - offset))
        if count <= 0:
            return b""
        head = len(self.head)
        if offset < head:
            chunk = bytes(self.head[offset:offset + count])
            if len(chunk) == count:
                return chunk
            offset, count, first = head, count - len(chunk), chunk
        else:
            first = b""
        self.handle.seek(offset)
        return first + self.handle.read(count)

    def close(self) -> None:
        self.handle.close()


def open_bank(bundle: str, directory: Path, frames: int, pages: int, complete: bool) -> proto.Bank:
    files = [DiskFile(directory / name, pages, frames * 4) for name in proto.ROLE_FILES]
    if complete:
        for file in files:
            file.publish_all()
    return proto.Bank(bundle, frames, 4, files)


# ---- the cache -------------------------------------------------------------------------------------


class Banks:
    def __init__(self, root: Path, limit: int):
        self.root, self.limit = root / "banks", limit
        self.root.mkdir(parents=True, exist_ok=True)

    def directory(self, bundle: str) -> Path:
        if not proto.is_bundle(bundle):
            raise ValueError("not a bundle name")
        return self.root / bundle

    def record(self, bundle: str) -> dict | None:
        """The record of a whole bundle, or None. Anything half made is not a cache entry."""
        try:
            record = json.loads((self.directory(bundle) / "complete.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return None
        ok = (isinstance(record, dict) and type(record.get("frames")) is int and type(record.get("pages")) is int
              and all((self.directory(bundle) / name).is_file() for name in proto.ROLE_FILES))
        return record if ok else None

    def remove(self, bundle: str) -> None:
        shutil.rmtree(self.directory(bundle), ignore_errors=True)

    @staticmethod
    def size(folder: Path) -> int:
        """Bytes of a bundle's stem files and record. The worker's scratch files are not counted, and a file
        that goes while this looks (the worker removes its scratch files, a cancel removes a bundle) is nothing."""
        total = 0
        try:
            for file in folder.iterdir():
                if not file.name.startswith(".work-"):
                    try:
                        total += file.stat().st_size
                    except OSError:
                        pass
        except OSError:
            pass
        return total

    def bundles(self):
        try:
            return [entry for entry in self.root.iterdir() if entry.is_dir() and proto.is_bundle(entry.name)]
        except OSError:
            return []

    def usage(self) -> tuple[int, int]:
        tracks = total = 0
        for entry in self.bundles():
            tracks += (entry / "complete.json").is_file()
            total += self.size(entry)
        return tracks, total

    def trim(self, in_use: set) -> None:
        """Oldest whole bundles go first until the cache is under its limit; bundles being served stay."""
        entries = []
        for entry in self.bundles():
            marker = entry / "complete.json"
            try:
                stamp = marker.stat().st_mtime
            except OSError:
                stamp = 0.0
            entries.append((stamp, self.size(entry), entry.name))
        total = sum(size for _stamp, size, _name in entries)
        for _stamp, size, name in sorted(entries):
            if total <= self.limit:
                break
            if name not in in_use:
                self.remove(name)
                total -= size

    def clear(self, in_use: set = frozenset()) -> int:
        removed = 0
        for entry in self.bundles():
            if entry.name not in in_use:
                shutil.rmtree(entry, ignore_errors=True)
                removed += 1
        return removed


# ---- the engine ------------------------------------------------------------------------------------


def engine_state(preset: str) -> dict:
    """The installed engine for a preset, as engines.setup left it. Nothing is installed from here."""
    from . import engines
    base = engines.data_root()
    if preset not in engines.registry()["presets"]:
        raise ValueError("Unknown separation preset")
    marker = base / f"setup-{preset}.json"
    try:
        state = json.loads(marker.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        state = None
    if not state or not Path(state.get("python", "")).is_file():
        raise ValueError("Set up the separation engine for this preset first (Stems, Set up).")
    return state


class Engine:
    """The worker process: started for the first track, shared by every track, ended when idle."""

    def __init__(self, preset: str, resources: Path, events: "queue.Queue", worker_argv=None):
        self.preset, self.resources, self.events = preset, Path(resources), events
        self.worker_argv = worker_argv  # tests: a complete command line
        self.process = self.lock = None
        self.device = ""
        self.warm_seconds = None
        self.idle_since = time.monotonic()

    @property
    def running(self) -> bool:
        return self.process is not None and self.process.poll() is None

    def start(self) -> None:
        if self.running:
            return
        self.stop()
        from . import engines
        if self.worker_argv:
            argv, env = list(self.worker_argv), os.environ.copy()
        else:
            state = engine_state(self.preset)
            self.lock = engines.engine_lock()
            try:
                self.lock.__enter__()
            except RuntimeError:
                self.lock = None
                raise ValueError("The separation engine is busy with another job in XZ Mods.")
            argv = [state["python"], "-I", self.resources / "inference" / "live_stems_worker.py", "--preset", self.preset,
                    "--model-dir", state["models"], "--code-dir", state["code"], "--device", state["device"],
                    "--vram-bytes", str(state.get("vram_bytes") or 0)]
            env = os.environ.copy()
            threads = engines.cpu_threads()
            env.update({"OPENBLAS_NUM_THREADS": threads, "OMP_NUM_THREADS": threads, "MKL_NUM_THREADS": threads, "PYTHONIOENCODING": "utf-8"})
            if state["device"] == "cpu":
                env["CUDA_VISIBLE_DEVICES"] = "-1"
        try:
            self.process = _spawn(argv, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        except OSError as error:
            self._unlock()
            raise ValueError(f"The separation engine could not be started: {error}") from error
        threading.Thread(target=self._pump, args=(self.process,), daemon=True).start()
        self.idle_since = time.monotonic()

    def _pump(self, process) -> None:
        for raw in process.stdout:
            try:
                event = json.loads(raw)
            except ValueError:
                continue
            if isinstance(event, dict) and "event" in event:
                self.events.put(("worker", event))
        self.events.put(("worker", {"event": "exited", "process": process.pid}))

    def send(self, request: dict) -> None:
        self.process.stdin.write(json.dumps(request).encode() + b"\n")
        self.process.stdin.flush()

    def warm(self) -> None:
        """Starts the worker and has it load the separators, so the first deck that asks does not wait for them."""
        self.start()
        self.send({"op": "warm"})

    def _unlock(self) -> None:
        if self.lock:
            self.lock.__exit__(None, None, None)
            self.lock = None

    def stop(self) -> None:
        process, self.process = self.process, None
        if process:
            if process.poll() is None:
                try:
                    process.stdin.write(b'{"op":"quit"}\n')
                    process.stdin.flush()
                    process.stdin.close()
                    process.wait(timeout=8)
                except (OSError, subprocess.TimeoutExpired):
                    _terminate(process)
            for stream in (process.stdin, process.stdout):
                try:
                    stream.close()
                except OSError:
                    pass
        self._unlock()


# ---- one track -------------------------------------------------------------------------------------


class Track:
    """One deck's request, from the ask to the last page."""

    def __init__(self, number: int, unit: str, deck: int, source: int, slot: int, key: int):
        self.number, self.unit, self.deck, self.source, self.slot, self.key = number, unit, deck, source, slot, key
        self.state = "library"   # library, fetching, decoding, separating, complete, failed
        self.error = ""
        self.bundle = self.name = ""
        self.bank = None
        self.frames = self.pages = self.built = 0
        self.fetched = self.size = 0
        self.recoveries = 0   # passing refusals of the unit's file service got over (stale handles, not found)
        self.speed = 0.0
        self.cached = False
        self.started = self.created = time.monotonic()
        self.number_shared = None   # the leading track's number when this deck is served from another deck's bank
        self.first_stems = None
        self.failed_at = 0.0
        self.cancelled = threading.Event()
        self.shown_elsewhere_since = None

    def view(self) -> dict:
        return {"deck": self.deck, "key": self.key, "state": self.state, "error": self.error, "name": self.name,
                "bundle": self.bundle, "pages": self.pages, "built": self.built, "speed": self.speed, "cached": self.cached,
                "fetched": self.fetched, "size": self.size, "recoveries": self.recoveries,
                "first_stems_s": None if self.first_stems is None else round(self.first_stems, 1),
                "seconds": round(time.monotonic() - self.started, 1)}


# ---- the server ------------------------------------------------------------------------------------


class Server:
    def __init__(self, request: dict, job, resources, worker_argv=None, ports=None, bind=None):
        self.job, self.resources = job, Path(resources) if resources else None
        self.preset = request.get("preset") or "fast"
        self.units = [str(unit) for unit in request.get("units") or []]
        for unit in self.units:
            socket.inet_aton(unit)
        self.search = bool(request.get("search"))
        self.pace = float(request.get("pace_bytes_per_s") or DEFAULT_PACE)
        # Tests: a stand-in unit on this computer, whose file services and helper have ports of their own.
        self.portmap_port = int(request.get("unit_portmap_port") or proto.PORT_PORTMAP)
        self.unit_control_port = int(request.get("unit_control_port") or 0) or None
        limit = request.get("cache_bytes")
        self.banks = Banks(folder(), int(limit) if type(limit) is int and limit > 0 else DEFAULT_CACHE_BYTES)
        self.work = folder() / "work"
        shutil.rmtree(self.work, ignore_errors=True)
        self.work.mkdir(parents=True, exist_ok=True)
        self.events = queue.Queue()
        self.engine = Engine(self.preset, self.resources, self.events, worker_argv)
        self.ports, self.bind = ports, bind
        self.providers = {}      # local address -> Provider
        self.tracks = {}         # (unit, deck) -> Track
        self.by_number = {}
        self.counter = 0
        self.listener = None
        self.library_lock = threading.Lock()
        # One reader of a unit at a time, for everything (library, lookups, track): the stock player's file service
        # dies under two concurrent readers (unit, 2026-11-25: two readers from this PC killed the player within 9 s,
        # one reader never did, also of the track a playing deck had loaded).
        self.fetch_lock = threading.Lock()
        self.closing = {}        # worker track number -> bundle to remove once the worker has let go of its files
        self.search_note = ""
        self.changed = True
        self.note = ""

    # ---- providers and decks ---------------------------------------------------------------------

    def provider_for(self, unit: str):
        local = self.bind or local_address(unit)
        provider = self.providers.get(local)
        if provider is None:
            provider = server.Provider(local, self.ports or server.Ports.free(),
                                       log=lambda event, fields: self.events.put(("log", (event, fields))))
            provider.on_request = lambda deck, request: self.events.put(("request", (deck, request)))
            provider.start()
            self.providers[local] = provider
        return provider

    def add_unit(self, unit: str, control_port=None, announce_port=None) -> None:
        provider = self.provider_for(unit)
        for deck in DECKS:
            if (unit, deck) not in provider.decks:
                provider.add_deck(unit, deck, control_port=control_port or proto.PORT_CONTROL,
                                  announce_port=announce_port or proto.PORT_ANNOUNCE)
        self.changed = True

    def start_search(self) -> None:
        """Listens for XDJ-XZ keep-alives on the Link's port. Other Link programs on this PC hold that port too;
        when it cannot be shared the search is off and units are added by address."""
        listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            listener.bind(("", proto.PORT_ANNOUNCE))
            listener.setblocking(False)
        except OSError as error:
            listener.close()
            self.search_note = f"port {proto.PORT_ANNOUNCE} is not available ({error.errno})"
            return
        self.listener = listener

    def poll_search(self) -> None:
        if not self.listener:
            return
        for _ in range(32):
            try:
                data, source = self.listener.recvfrom(2048)
            except (BlockingIOError, ConnectionResetError):
                return
            except OSError:
                return
            alive = proto.parse_keepalive(data)
            if alive and server.supported_name(alive.name) and socket.inet_ntoa(alive.ip) == source[0] and source[0] not in self.units:
                self.units.append(source[0])
                try:
                    self.add_unit(source[0])
                except OSError as error:
                    self.note = f"unit {source[0]}: {error}"

    # ---- requests --------------------------------------------------------------------------------

    def on_request(self, deck, request) -> None:
        where = (deck.ip, deck.device)
        current = self.tracks.get(where)
        if request.action == proto.ACTION_CANCEL:
            if current and current.key == request.key:
                self.end_track(current, unlist=True)
            return
        if request.action == proto.ACTION_PAGE:
            if current and current.key == request.key and current.state == "separating" and self.engine.running:
                self.engine.send({"op": "seek", "id": current.number, "frame": request.page * PAGE_FRAMES})
            return
        if request.action != proto.ACTION_ASK:
            return
        if current and (current.key, current.source, current.slot) == (request.key, request.source, request.slot):
            # The deck repeats its ask every second until the track is listed, for 15 s. A track that failed is
            # tried again only by an ask that comes after that.
            if current.state != "failed" or time.monotonic() - current.failed_at < RETRY_S:
                return
            self.end_track(current, unlist=True)
        elif current:
            self.end_track(current, unlist=True)
        self.counter += 1
        track = Track(self.counter, deck.ip, deck.device, request.source, request.slot, request.key)
        self.tracks[where] = track
        self.by_number[track.number] = track
        self.changed = True
        threading.Thread(target=self.prepare, args=(track,), daemon=True).start()

    def plus_path(self, media, track: Track) -> str | None:
        """A Device Library Plus track's file: exportLibrary.db (and its -wal when there is one) fetched once per
        version, decrypted here (builder.onelibrary)."""
        parts = {name: ("PIONEER", "rekordbox", name) for name in ("exportLibrary.db", "exportLibrary.db-wal")}
        stamp = f"{track.unit.replace('.', '-')}-{track.slot}"
        copies = {}
        with self.library_lock:
            for name, where in parts.items():
                try:
                    handle, attributes = media.find(track.slot, where, budget_s=None if name.endswith(".db") else 2.0)
                except nfs.NfsError:
                    if name.endswith(".db"):
                        raise ValueError("The track is not in the library your DJ software exported to the stick.") from None
                    continue
                copy = self.work / f"plus-{stamp}-{name}-{attributes.size}-{attributes.modified}"
                if not copy.is_file():
                    with open(copy.with_suffix(".part"), "wb") as target:
                        media.fetch(handle, attributes.size, target, onelibrary.MAX_DB_BYTES,
                                    refresh=lambda where=where: media.find(track.slot, where)[0])
                    os.replace(copy.with_suffix(".part"), copy)
                copies[name] = copy.read_bytes()
        try:
            return onelibrary.track_path(copies["exportLibrary.db"], copies.get("exportLibrary.db-wal", b""),
                                         stick_library.content_id(track.key))
        except onelibrary.OneLibraryError as exc:
            raise ValueError(str(exc)) from None

    def prepare(self, track: Track) -> None:
        """Track thread: the library, the file, the decode. Posts what the main loop needs to go on."""
        def check():
            if track.cancelled.is_set():
                raise Cancelled("cancelled")
        try:
            with self.fetch_lock, nfs.Media(track.unit, bind_ip=self.bind or local_address(track.unit), portmap_port=self.portmap_port,
                                            check=check, pace_bytes_per_s=self.pace) as media:
                media.mount_slot(track.slot)   # the first contact: a unit that does not answer fails here at once
                # Paths the library names are looked up through the stock file service's passing refusals (stale
                # handles, "not found" for a while after one): nfs.Media.find / recover, bounded by time.
                if stick_library.is_plus_id(track.key):
                    # The XZ lists a track only Device Library Plus names under PLUS_BASE + its content id.
                    path = self.plus_path(media, track)
                else:
                    library, attributes = media.find(track.slot, rekordbox_pdb.EXPORT_PDB)
                    pdb = self.work / f"library-{track.unit.replace('.', '-')}-{track.slot}-{attributes.size}-{attributes.modified}.pdb"
                    with self.library_lock:   # both decks may ask in the same moment: the library is fetched once
                        if not pdb.is_file():
                            with open(pdb.with_suffix(".part"), "wb") as target:
                                media.fetch(library, attributes.size, target, rekordbox_pdb.MAX_PDB_BYTES,
                                            refresh=lambda: media.find(track.slot, rekordbox_pdb.EXPORT_PDB)[0])
                            os.replace(pdb.with_suffix(".part"), pdb)
                    path = rekordbox_pdb.track_paths(pdb).get(track.key)
                if not path:
                    raise ValueError("The track is not in the library your DJ software exported to the stick.")
                parts = [part for part in path.split("/") if part]
                suffix = Path(parts[-1]).suffix.lower()
                if suffix not in cache.SUPPORTED_FORMATS:
                    raise ValueError(f"Live stems read {cache.READABLE} files; this track is {suffix[1:].upper() or 'another format'}.")
                handle, attributes = media.find(track.slot, parts)
                identity = f"{path}|{attributes.size}|{attributes.modified}|{self.preset}|{FORMAT}"
                track.bundle = hashlib.sha256(identity.encode("utf-8")).hexdigest()[:16]
                track.name, track.size = parts[-1], attributes.size
                check()
                if self.banks.record(track.bundle):
                    self.events.put(("cached", track))
                    return
                if self.leader(track):   # the other deck has this very file under way: nothing is fetched twice
                    self.events.put(("shared", track))
                    return
                track.state = "fetching"
                self.events.put(("changed", None))
                folder_ = self.work / f"track-{track.number}"
                folder_.mkdir(parents=True, exist_ok=True)
                source = folder_ / ("source" + suffix)
                with open(source, "wb") as target:
                    check()
                    media.fetch(handle, attributes.size, target, MAX_SOURCE_BYTES, lambda done, _size: setattr(track, "fetched", done),
                                refresh=lambda: media.find(track.slot, parts)[0])
                track.recoveries = media.recoveries
            check()
            track.state = "decoding"
            self.events.put(("changed", None))
            wav = self.decode(source, folder_ / "track.wav")
            check()
            self.events.put(("prepared", (track, wav)))
        except Cancelled:
            self.events.put(("dropped", track))
        except FileNotFoundError as error:
            self.events.put(("failed", (track, f"Not found on the unit's stick: {error}")))
        except (nfs.NfsError, ValueError, OSError, RuntimeError) as error:
            self.events.put(("failed", (track, str(error))))

    def decode(self, source: Path, target: Path) -> Path:
        """A 44.1 kHz 16-bit stereo WAV of the fetched file, as service._as_wav makes one, with the engine's own
        Python for the resampler."""
        info = cache.inspect_audio(source)
        if info["frames"] > proto.MAX_PAGES * PAGE_FRAMES:
            raise ValueError("This track is longer than live stems allow (about 50 minutes).")
        native = info["sample_rate"] == 44100
        if source.suffix.lower() == ".wav" and native and info.get("source_bits", 16) == 16 and info.get("source_channels", 2) == 2:
            return source
        decoded = target if native else target.with_name("source-rate.wav")
        self.job.run([executable(self.resources, "xz-audio-helper"), "convert", source, decoded])
        if native:
            return target
        python = engine_state(self.preset)["python"]
        self.job.run([python, "-I", self.resources / "inference" / "resample_source.py", "--input", decoded, "--output", target,
                      "--frames", str(info["frames"])])
        decoded.unlink()
        return target

    # ---- tracks ----------------------------------------------------------------------------------

    def deck(self, track: Track):
        for provider in self.providers.values():
            deck = provider.decks.get((track.unit, track.deck))
            if deck:
                return provider, deck
        return None, None

    def list(self, track: Track, complete: bool) -> None:
        provider, deck = self.deck(track)
        if not provider:
            raise ValueError("the deck is gone")
        track.bank = open_bank(track.bundle, self.banks.directory(track.bundle), track.frames, track.pages, complete)
        provider.list_track(deck, track.source, track.slot, track.key, track.bank)

    def leader(self, track: Track):
        """Another deck's track for the same file that is under way and owns its fetch and its worker job."""
        for other in list(self.tracks.values()):
            if (other is not track and other.bundle == track.bundle and other.number_shared is None
                    and other.state in ("library", "fetching", "decoding", "separating") and not other.cancelled.is_set()):
                return other
        return None

    def follow(self, track: Track, leader: Track) -> None:
        """Serves `track` from the leader's bank, now or as soon as the leader has one."""
        track.number_shared = leader.number
        track.state, track.frames, track.pages, track.built, track.speed = leader.state, leader.frames, leader.pages, leader.built, leader.speed
        if leader.bank:
            provider, deck = self.deck(track)
            if not provider:
                return self.fail(track, "the deck is gone")
            track.bank = leader.bank
            provider.list_track(deck, track.source, track.slot, track.key, track.bank)
        shutil.rmtree(self.work / f"track-{track.number}", ignore_errors=True)
        self.changed = True

    def fail(self, track: Track, error: str) -> None:
        if self.tracks.get((track.unit, track.deck)) is not track:
            return
        waiting = [other for other in self.followers(track) if not other.bank]
        self.release(track)
        track.state, track.error, track.failed_at = "failed", error[:300], time.monotonic()
        for other in waiting:   # they were waiting for this track's bank
            self.fail(other, error)
        self.changed = True

    def release(self, track: Track) -> None:
        """Takes the track off the provider and the worker; a bundle that is not whole is removed. When the
        other deck is served from the same bank (the same file on both decks), the bank and the worker's job
        pass to that deck and carry on."""
        provider, _deck = self.deck(track)
        if provider and track.bank:
            provider.unlist(track.unit, track.deck)
        shared = [other for other in self.tracks.values() if other is not track and other.bank is track.bank and track.bank]
        leads = self.by_number.get(track.number) is track
        if shared and leads:
            heir = shared[0]
            self.by_number.pop(heir.number, None)
            heir.number, heir.number_shared = track.number, None
            self.by_number[heir.number] = heir
            for other in shared[1:]:
                other.number_shared = heir.number
        elif not shared:
            if track.bank:
                with (provider.lock if provider else threading.Lock()):
                    for file in track.bank.files:
                        file.close()
            partial = bool(track.bundle) and not self.banks.record(track.bundle)
            if track.state == "separating" and self.engine.running:
                # The worker still holds the files: it removes them, and the folder goes when it says "closed".
                if partial:
                    self.closing[track.number] = track.bundle
                try:
                    self.engine.send({"op": "close", "id": track.number})
                except OSError:
                    pass
            elif partial:
                self.banks.remove(track.bundle)
            shutil.rmtree(self.work / f"track-{track.number}", ignore_errors=True)
        track.bank = None

    def end_track(self, track: Track, unlist: bool) -> None:
        track.cancelled.set()
        waiting = [other for other in self.followers(track) if not other.bank]
        self.release(track)
        self.tracks.pop((track.unit, track.deck), None)
        if self.by_number.get(track.number) is track:
            self.by_number.pop(track.number, None)
        for other in waiting:   # the deck they were waiting behind let go before it had a bank: they start over
            other.number_shared, other.state = None, "library"
            threading.Thread(target=self.prepare, args=(other,), daemon=True).start()
        self.changed = True

    def handle(self, kind: str, payload) -> None:
        if kind == "request":
            self.on_request(*payload)
        elif kind == "changed":
            self.changed = True
        elif kind == "failed":
            self.fail(*payload)
        elif kind == "dropped":
            shutil.rmtree(self.work / f"track-{payload.number}", ignore_errors=True)
        elif kind == "cached":
            track = payload
            if self.tracks.get((track.unit, track.deck)) is not track:
                return
            record = self.banks.record(track.bundle)
            try:
                track.frames, track.pages = record["frames"], record["pages"]
                self.list(track, complete=True)
            except (OSError, ValueError, TypeError) as error:
                self.banks.remove(track.bundle)
                return self.fail(track, f"The cached stems were not usable: {error}")
            os.utime(self.banks.directory(track.bundle) / "complete.json")
            track.state, track.built, track.cached, track.first_stems = "complete", track.pages, True, time.monotonic() - track.started
            self.changed = True
        elif kind == "shared":
            track = payload
            if self.tracks.get((track.unit, track.deck)) is not track:
                return
            leader = self.leader(track)
            if leader:
                self.follow(track, leader)
            else:   # it ended in the meantime: this deck does the work itself
                threading.Thread(target=self.prepare, args=(track,), daemon=True).start()
        elif kind == "prepared":
            track, wav = payload
            if self.tracks.get((track.unit, track.deck)) is not track:
                return
            leader = self.leader(track)
            if leader:   # both decks fetched the same file in the same moment: one separation serves both
                return self.follow(track, leader)
            try:
                self.banks.remove(track.bundle)
                self.engine.start()
                self.engine.send({"op": "open", "id": track.number, "input": str(wav), "out": str(self.banks.directory(track.bundle)), "frame": 0})
            except (ValueError, OSError) as error:
                return self.fail(track, str(error))
            track.state = "separating"
            self.changed = True
        elif kind == "worker":
            self.on_worker(payload)

    def followers(self, track: Track):
        return [other for other in self.tracks.values() if other is not track and other.number_shared == track.number]

    def on_worker(self, event: dict) -> None:
        name = event["event"]
        if name in ("ready", "warm"):
            self.engine.device = event.get("device", "")
            if name == "warm":
                self.engine.warm_seconds = event.get("seconds")
            self.changed = True
            return
        if name == "exited":
            if self.engine.process and event.get("process") == self.engine.process.pid:
                for track in list(self.tracks.values()):
                    if track.state == "separating":
                        self.fail(track, "The separation engine stopped.")
                self.engine.stop()
            return
        if name == "closed":
            bundle = self.closing.pop(event.get("id"), None)
            in_use = {one.bundle for one in self.tracks.values() if one.bank}
            if bundle and bundle not in in_use and not self.banks.record(bundle):
                self.banks.remove(bundle)
            self.banks.trim(in_use)
            self.changed = True
            return
        track = self.by_number.get(event.get("id"))
        if name == "failed":
            if track:
                for other in self.followers(track):
                    self.fail(other, event.get("error", "Separation failed."))
                self.fail(track, event.get("error", "Separation failed."))
            elif event.get("id") is None:   # the worker itself could not start
                for one in list(self.tracks.values()):
                    if one.state == "separating":
                        self.fail(one, event.get("error", "The separation engine could not start."))
            return
        if not track or track.state not in ("separating", "complete"):
            return
        if name == "opened":
            track.frames, track.pages = int(event["frames"]), int(event["pages"])
            try:
                self.list(track, complete=False)
            except (OSError, ValueError) as error:
                return self.fail(track, str(error))
            for other in self.followers(track):
                self.follow(other, track)
        elif name == "pages" and track.bank:
            provider, _deck = self.deck(track)
            try:
                with provider.lock:
                    for page in event["pages"]:
                        track.bank.files[int(event["role"])].publish(int(page))
                    track.built = min(sum(file.published) for file in track.bank.files[:3])
            except (OSError, ValueError, struct.error) as error:
                return self.fail(track, str(error))
            if track.built and track.first_stems is None:
                track.first_stems = time.monotonic() - track.started
            for other in self.followers(track):
                other.built = track.built
        elif name == "progress":
            track.speed = float(event.get("speed") or 0)
            for other in self.followers(track):
                other.speed = track.speed
        elif name == "done":
            track.speed = float(event.get("speed") or track.speed)
            (self.banks.directory(track.bundle) / "complete.json").write_text(json.dumps(
                {"frames": track.frames, "pages": track.pages, "preset": self.preset, "format": FORMAT, "device": event.get("device", ""),
                 "seconds": event.get("seconds"), "speed": track.speed, "made": time.time()}, indent=1) + "\n", encoding="utf-8")
            try:
                self.engine.send({"op": "close", "id": track.number})
            except OSError:
                pass
            track.state = "complete"
            for other in self.followers(track):
                other.state, other.speed = "complete", track.speed
            shutil.rmtree(self.work / f"track-{track.number}", ignore_errors=True)
        self.changed = True

    def tick(self, now: float) -> None:
        """Decks that moved on give up their listing; an idle engine leaves the GPU."""
        for track in list(self.tracks.values()):
            _provider, deck = self.deck(track)
            seen = deck.confirmed if deck else None
            fresh = deck is not None and seen is not None and now - deck.confirmed_at < 3.0
            elsewhere = fresh and (not seen.flags & proto.FLAG_LOADED or seen.key != track.key)
            silent = deck is None or now - max(deck.confirmed_at, track.created) > SILENT_S
            if not (elsewhere or silent):
                track.shown_elsewhere_since = None
            elif track.shown_elsewhere_since is None:
                track.shown_elsewhere_since = now
            elif now - track.shown_elsewhere_since > GONE_S:
                self.end_track(track, unlist=True)
        self.publish_queue()
        busy = any(track.state == "separating" for track in self.tracks.values())
        if busy:
            self.engine.idle_since = now
        elif self.engine.running and now - self.engine.idle_since > IDLE_WORKER_S:
            self.engine.stop()
            self.changed = True

    QUEUE_STATES = {"library": proto.QUEUE_READING, "fetching": proto.QUEUE_READING, "decoding": proto.QUEUE_READING,
                    "separating": proto.QUEUE_PROCESSING, "complete": proto.QUEUE_READY, "failed": proto.QUEUE_FAILED}

    def publish_queue(self) -> None:
        """Every deck's job, for the queue status the providers announce (proto.announce_queue): the XZ learns that a
        track is under way (and times out one that is not), and that one failed, instead of waiting in silence."""
        queues = {}
        for track in self.tracks.values():
            state = self.QUEUE_STATES.get(track.state)
            if state is None:
                continue
            published = track.pages if state == proto.QUEUE_READY else track.built if state == proto.QUEUE_PROCESSING else 0
            queues.setdefault(track.unit, []).append((track.deck, track.source, track.slot, state, track.key, published,
                                                      track.pages if state in (proto.QUEUE_PROCESSING, proto.QUEUE_READY) else 0))
        for provider in self.providers.values():
            with provider.lock:
                provider.queue = queues

    # ---- status ----------------------------------------------------------------------------------

    def status(self) -> dict:
        now = time.monotonic()
        units = []
        for unit in self.units:
            decks = []
            for provider in self.providers.values():
                for (ip, number), deck in sorted(provider.decks.items()):
                    if ip != unit:
                        continue
                    seen = deck.confirmed
                    answering = seen is not None and now - deck.confirmed_at < 3.0
                    track = self.tracks.get((ip, number))
                    decks.append({"deck": number, "answering": answering,
                                  "loaded": bool(answering and seen.flags & proto.FLAG_LOADED), "key": seen.key if answering else 0,
                                  "bound": bool(answering and seen.flags & proto.FLAG_BOUND),
                                  "in_ram": seen.resident if answering else 0, "needed": seen.required if answering else 0,
                                  "track": track.view() if track else None})
            units.append({"address": unit, "answering": any(d["answering"] for d in decks), "decks": decks})
        tracks, used = self.banks.usage()
        first = next(iter(self.providers.values()), None)
        return {"running": True, "name": server.DEFAULT_NAME, "device": server.DEFAULT_DEVICE,
                "address": first.bind_ip if first else "", "control_port": first.ports.control if first else 0,
                "search": "on" if self.listener else ("unavailable" if self.search else "off"), "search_note": self.search_note,
                "units": units, "note": self.note,
                "engine": {"preset": self.preset, "running": self.engine.running, "device": self.engine.device,
                           "ready": self.engine.warm_seconds is not None, "load_seconds": self.engine.warm_seconds},
                "cache": {"tracks": tracks, "bytes": used, "limit": self.banks.limit}}

    # ---- life ------------------------------------------------------------------------------------

    def run(self, until=None) -> dict:
        """Serves until the job is cancelled (or `until()` says so, for tests)."""
        try:
            for unit in self.units:
                self.add_unit(unit, self.unit_control_port, self.unit_control_port)
            if self.search:
                self.start_search()
            try:   # the engine is loaded while the server waits for its first request
                self.engine.warm()
            except (ValueError, OSError) as error:
                self.note = str(error)
            last = 0.0
            while not (until and until()):
                self.job.check()
                try:
                    kind, payload = self.events.get(timeout=0.1)
                    self.handle(kind, payload)
                    while True:
                        kind, payload = self.events.get_nowait()
                        self.handle(kind, payload)
                except queue.Empty:
                    pass
                self.poll_search()
                now = time.monotonic()
                self.tick(now)
                if self.changed or now - last >= STATUS_S:
                    self.changed, last = False, now
                    self.job.progress("live", "", status=self.status())
            return {"stopped": True}
        finally:
            self.close()

    def close(self) -> None:
        for track in list(self.tracks.values()):
            track.cancelled.set()
            try:
                self.release(track)
            except OSError:
                pass
        self.tracks.clear()
        self.engine.stop()
        for provider in self.providers.values():
            provider.close()
        self.providers.clear()
        if self.listener:
            self.listener.close()
            self.listener = None
        shutil.rmtree(self.work, ignore_errors=True)


# ---- backend methods -------------------------------------------------------------------------------


def serve(request, job, resources):
    Server(request, job, resources).run()
    return {"stopped": True}


def plan(request, job, resources):
    """What the page shows before the server is started: which presets are installed and how fast each runs on
    this computer (from its own timings when it has any), and the cache."""
    from . import engines
    catalog = engines.registry()
    presets = []
    for name, definition in catalog["presets"].items():
        try:
            state = engine_state(name)
        except ValueError:
            state = None
        device = state["device"] if state else engines.planned_device(name)
        seconds = engines.estimate_separation_seconds(name, 44100, device, include_load=False)
        presets.append({"id": name, "name": definition.get("title", name), "installed": state is not None, "device": device,
                        "speed": round(1.0 / seconds, 1) if seconds > 0 else 0.0,
                        "measured": bool(engines.read_timings().get(f"{name}/{device}", {}).get("rates")),
                        "load_seconds": round(engines.estimate_separation_seconds(name, 0, device, include_load=True), 1)})
    tracks, used = Banks(folder(), DEFAULT_CACHE_BYTES).usage()
    return {"presets": presets, "default_preset": "fast", "name": server.DEFAULT_NAME, "device": server.DEFAULT_DEVICE,
            "cache": {"tracks": tracks, "bytes": used, "folder": str(folder() / "banks"), "default_limit": DEFAULT_CACHE_BYTES},
            "formats": sorted(set(cache.SUPPORTED_FORMATS.values())), "page_format": FORMAT}


def clear_cache(request, job, resources):
    return {"removed": Banks(folder(), DEFAULT_CACHE_BYTES).clear()}
