"""Selected USB tracks, serial preparation, and bounded per-track results."""
from __future__ import annotations

from pathlib import Path
from collections import deque
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from .host import executable
import re
import shutil
import threading
import time
from . import cache, engines, managed_usb, onelibrary, overcue_writer, rekordbox_pdb, stem_library, stick_library
from .jobs import Cancelled

FORMAT = 'xz-stem-batch/1'
MAX_TRACKS = 100


def _short(value, budget):
    # The Windows host drops JSON lines over 64 KiB, including escaped Unicode.
    text = str(value)
    if len(json.dumps(text).encode('ascii')) <= budget:
        return text
    size = 0
    for index, char in enumerate(text):
        size += len(json.dumps(char)) - 2
        if size > budget - 5:
            return text[:index] + '...'
    return text


def _library_fingerprint(root):
    """SHA-256 over the exported library files so an unchanged library is parsed once per batch."""
    root = Path(root)
    files = (
        root.joinpath(*rekordbox_pdb.EXPORT_PDB),
        root.joinpath(*onelibrary.EXPORT_LIBRARY),
        root.joinpath(*onelibrary.EXPORT_LIBRARY[:-1], onelibrary.EXPORT_LIBRARY[-1] + '-wal'),
    )
    digest = hashlib.sha256()
    for candidate in files:
        path = cache._safe_path(candidate)
        if path.is_file():
            digest.update(path.name.encode('utf-8'))
            digest.update(b'\x00')
            with path.open('rb') as handle:
                digest.update(hashlib.file_digest(handle, 'sha256').digest())
        else:
            digest.update(b'\xff')
    return digest.digest()


def _selected(request, root):
    ids = request.get('track_ids')
    if not isinstance(ids, list) or not 0 < len(ids) <= MAX_TRACKS:
        raise ValueError('Select between 1 and 100 tracks for a batch')
    normalized = []
    for value in ids:
        if not isinstance(value, (str, int)) or isinstance(value, bool) or not re.fullmatch(r'[1-9][0-9]{0,9}', str(value)):
            raise ValueError('Each selected track must have a track ID in the exported library')
        number = int(value)
        if number > 0xffffffff or number in normalized:
            raise ValueError('Selected track IDs must be unique unsigned 32-bit IDs')
        normalized.append(number)
    fingerprint = _library_fingerprint(root)
    tracks = stick_library.tracks(root)
    by_id = {track['id']: track for track in tracks}
    if any(number not in by_id for number in normalized):
        raise ValueError('A selected track is no longer in this USB library. Refresh and select it again.')
    return [by_id[number] for number in normalized], tracks, fingerprint


def _report(items, *, cancelled=False, error=None, error_code=None, eta=None):
    counts = {state: sum(item['state'] == state for item in items) for state in ('prepared', 'reused', 'failed')}
    report = {'format': FORMAT, 'total': len(items), 'completed': sum(counts.values()),
              **counts, 'cancelled': cancelled, 'aborted': error is not None,
              'items': [dict(item) for item in items]}
    if error is not None:
        report['error'] = _short(error, 300)
    if error_code:
        report['error_code'] = error_code
    if eta is not None:
        report['eta_seconds'] = eta
    return report


def _error_code(exc):
    text = str(exc)
    return 'usb_full' if text.startswith('Not enough USB space') else None


class BatchClock:
    """Time left for the batch from this machine's learned rates and each running track's overall progress."""

    def __init__(self, preset, items, frames_by_id, rate=overcue_writer.DEFAULT_SAMPLE_RATE):
        self.preset, self.items, self.frames_by_id, self.rate = preset, items, frames_by_id, rate
        self.device = None

    def seconds(self):
        total, loaded = 0.0, any(item['state'] in ('prepared', 'reused') for item in self.items)
        for item in self.items:
            if item['state'] not in ('queued', 'running'):
                continue
            frames = self.frames_by_id.get(item['id'], 0)
            try:
                estimate = engines.estimate_track_seconds(self.preset, frames, self.device, include_load=not loaded, rate=self.rate)
            except ValueError:
                return None
            loaded = True
            if item['state'] == 'running':
                estimate *= 1 - min(100.0, float(item.get('overall') or 0)) / 100
            total += estimate
        return round(total)


class TargetChanged(Exception):
    pass


def upgrade_rate(state, rate):
    """True when present stems should be prepared again rather than reused for this batch's rate.

    96 kHz stems play on the XDJ-XZ and on CDJ-3000s, so a 44.1 kHz batch reuses them. 44.1 kHz stems do
    not serve a CDJ-3000, so a 96 kHz batch prepares XZ Mods' own 44.1 kHz stems again. Stems another
    writer made are never replaced here.
    """
    return (rate == 96000 and state.get('stem_sample_rate') == 44100 and state.get('producer') == 'xz-mods'
            and bool(state.get('can_generate')))


class TrackJob:
    _CHECK_INTERVAL = 2.0

    def __init__(self, parent, root, identity, items, item, clock=None, lock=None):
        self.parent, self.root, self.identity = parent, root, identity
        self.items, self.item, self.clock = items, item, clock
        self.lock = lock or threading.Lock()
        self._verified = None

    def check(self):
        self.parent.check()
        try:
            st = self.root.stat()
            ident_sig = tuple(sorted((str(k), repr(v)) for k, v in self.identity.items())) if isinstance(self.identity, dict) else repr(self.identity)
            now = time.monotonic()
            cached = self._verified
            if cached is not None and cached[1] == (st.st_dev, st.st_ino, ident_sig) and now - cached[0] < self._CHECK_INTERVAL:
                return
            managed_usb.check_target(self.root, self.identity, media=True)
            self._verified = (now, (st.st_dev, st.st_ino, ident_sig))
        except (ValueError, OSError) as exc:
            self._verified = None
            raise TargetChanged(str(exc)) from exc

    def progress(self, stage, message, **details):
        self.check()
        with self.lock:
            self.item.update(stage=_short(stage, 32), message=_short(message, 120))
            if 'pct' in details:
                self.item['pct'] = details['pct']
            if 'overall' in details:
                self.item['overall'] = details['overall']
            eta = self.clock.seconds() if self.clock else None
            snapshot = _report(self.items, eta=eta)
            # The whole batch's time left replaces a stage's own: the write to the USB reports eta_seconds per track.
            self.parent.progress(stage, message, **{**details, 'eta_seconds': eta, 'batch': snapshot})

    def run(self, argv, **kwargs):
        self.check()
        result = self.parent.run(argv, **kwargs)
        self.check()
        return result


class _PrefetchJob:
    """Silent background job for decode/resample prefetch of Track i+1 while Track i runs on GPU."""
    _CHECK_INTERVAL = 2.0

    def __init__(self, parent, root, identity):
        self.parent, self.root, self.identity = parent, root, identity
        self._verified = None

    def check(self):
        self.parent.check()
        try:
            st = self.root.stat()
            ident_sig = tuple(sorted((str(k), repr(v)) for k, v in self.identity.items())) if isinstance(self.identity, dict) else repr(self.identity)
            now = time.monotonic()
            cached = self._verified
            if cached is not None and cached[1] == (st.st_dev, st.st_ino, ident_sig) and now - cached[0] < self._CHECK_INTERVAL:
                return
            managed_usb.check_target(self.root, self.identity, media=True)
            self._verified = (now, (st.st_dev, st.st_ino, ident_sig))
        except (ValueError, OSError) as exc:
            self._verified = None
            raise TargetChanged(str(exc)) from exc

    def progress(self, stage, message, **details):
        self.check()

    def run(self, argv, **kwargs):
        self.check()
        result = self.parent.run(argv, **kwargs)
        self.check()
        return result


def generate(request, job, resources):
    root = cache._safe_path(request['volume'])
    identity = request['expected_identity']
    managed_usb.check_target(root, identity, media=True)
    preset = request.get('preset')
    if preset not in engines.registry()['presets']:
        raise ValueError('Unknown separation preset')
    rate = overcue_writer.requested_rate(request)
    tracks, cached_tracks, cached_fp = _selected(request, root)
    items = [{'id': str(track['id']), 'title': _short(track['title'], 80),
              'artist': _short(track['artist'], 40), 'state': 'queued', 'stage': 'waiting'} for track in tracks]
    current = None
    batch_lock = threading.Lock()
    usb_commit_lock = threading.Lock()
    clock = BatchClock(preset, items, {str(track['id']): int(track['duration'] * 44100) for track in tracks}, rate)
    pipeline = engines.separate is engines._real_separate and len(tracks) > 1
    unmocked_stages = (
        pipeline
        and engines.prepare_track_for_separation is engines._real_prepare_track_for_separation
        and engines.decode_track_to_work is engines._real_decode_track_to_work
        and engines.separate_to_work is engines._real_separate_to_work
        and engines.publish_from_work is engines._real_publish_from_work
    )
    max_pending = 2 if unmocked_stages else 1
    pending_queue = deque()
    prefetch_state = None  # (track_index, future)

    def emit_batch_done():
        job.check()
        with batch_lock:
            snapshot = _report(items)
            job.progress('batch', f'{snapshot["completed"]} of {len(items)} tracks finished', batch=snapshot)

    def mark_success(target_item, result, *, emit=True):
        with batch_lock:
            target_item.update(state='reused' if result.get('reused') else 'prepared', stage='complete')
            target_item.pop('message', None)
            target_item.pop('pct', None)
        if emit:
            emit_batch_done()

    def mark_failure(target_item, exc, *, emit=True):
        with batch_lock:
            target_item.update(state='failed', stage='failed', error=_short(exc, 160))
            if _error_code(exc):
                target_item['error_code'] = _error_code(exc)
            target_item.pop('message', None)
            target_item.pop('pct', None)
            target_item.pop('overall', None)
        if emit:
            emit_batch_done()

    def _consume_one(entry, abort_mode=None):
        future, prev_item, _, _, _ = entry
        emit = abort_mode is None
        try:
            result = future.result()
        except Cancelled:
            with batch_lock:
                if prev_item['state'] == 'running':
                    prev_item.update(state='cancelled', stage='cancelled')
                    prev_item.pop('message', None)
                    prev_item.pop('pct', None)
                    prev_item.pop('overall', None)
            if abort_mode is None:
                raise
            return
        except TargetChanged as exc:
            with batch_lock:
                if prev_item['state'] == 'running':
                    prev_item.update(state='failed', stage='failed', error=_short(exc, 160))
                    prev_item.pop('message', None)
                    prev_item.pop('pct', None)
                    prev_item.pop('overall', None)
            if abort_mode is None:
                raise
            return
        except Exception as exc:
            mark_failure(prev_item, exc, emit=emit)
            return
        mark_success(prev_item, result, emit=emit)

    def drain_oldest(abort_mode=None):
        if pending_queue:
            _consume_one(pending_queue.popleft(), abort_mode=abort_mode)

    def drain_completed():
        while pending_queue and pending_queue[0][0].done():
            _consume_one(pending_queue.popleft())

    def drain_pending(abort_mode=None):
        while pending_queue:
            _consume_one(pending_queue.popleft(), abort_mode=abort_mode)

    def discard_prefetch():
        nonlocal prefetch_state
        if prefetch_state is None:
            return
        _, fut = prefetch_state
        prefetch_state = None
        try:
            res = fut.result()
        except BaseException:
            return
        if res is not None:
            shutil.rmtree(res[2][0], ignore_errors=True)

    def maybe_start_prefetch(decode_pool, next_idx, active_folded, current_usb, current_scratch, index_snapshot):
        nonlocal prefetch_state
        if not unmocked_stages or prefetch_state is not None or next_idx >= len(tracks):
            return
        next_track = tracks[next_idx]
        next_folded = stick_library._folded(next_track['file_path'])
        if next_folded == active_folded or any(entry[2] == next_folded for entry in pending_queue):
            return
        try:
            next_state = stem_library.stem_status(root, next_track, index_snapshot, None)
            if not next_state.get('can_generate') or (next_state.get('stem_status') == 'present' and not upgrade_rate(next_state, rate)):
                return
            next_source = stem_library.source_path(root, next_track['file_path'])
        except Exception:
            return
        next_req = {'source': str(next_source), 'preset': preset, 'stem_sample_rate': rate}
        next_known = (next_track['id'], next_track['file_path'])
        extra_usb = current_usb + sum(entry[3] for entry in pending_queue)
        extra_scratch = current_scratch + sum(entry[4] for entry in pending_queue)

        def _worker():
            pjob = _PrefetchJob(job, root, identity)
            try:
                t_info, t_rate = engines.prepare_track_for_separation(
                    next_req, known_track=next_known, extra_usb_bytes=extra_usb,
                )
                decoded_work = engines.decode_track_to_work(
                    t_info, next_req, pjob, rate=t_rate, extra_scratch=extra_scratch,
                )
                return t_info, t_rate, decoded_work
            except Exception:
                return None

        prefetch_state = (next_idx, decode_pool.submit(_worker))

    def take_prefetch(target_idx):
        nonlocal prefetch_state
        if prefetch_state is None:
            return None
        p_idx, fut = prefetch_state
        if p_idx != target_idx:
            discard_prefetch()
            return None
        prefetch_state = None
        try:
            return fut.result()
        except Exception:
            return None

    try:
        job.progress('batch', f'{len(items)} tracks queued', eta_seconds=clock.seconds(), batch=_report(items, eta=clock.seconds()))
        with engines.Engine(preset, job, resources) as engine, \
             ThreadPoolExecutor(max_workers=max_pending) as publish_pool, \
             ThreadPoolExecutor(max_workers=1) as decode_pool:
            clock.device = (engine.state or {}).get('device')
            for idx, (track, item) in enumerate(zip(tracks, items)):
                current = item
                child = TrackJob(job, root, identity, items, item, clock, lock=batch_lock)
                child.check()
                with batch_lock:
                    item.update(state='running', stage='inspect')
                child.progress('inspect', f'Checking track {track["id"]}')
                try:
                    # Re-parse the exported library only if its files changed.
                    current_fp = _library_fingerprint(root)
                    if current_fp != cached_fp:
                        cached_tracks = stick_library.tracks(root)
                        cached_fp = current_fp
                    if not any(t['id'] == track['id'] and t['file_path'] == track['file_path'] for t in cached_tracks):
                        discard_prefetch()
                        raise ValueError('Track identity changed in the exported library. Refresh the library.')
                    folded_path = stick_library._folded(track['file_path'])
                    if any(entry[2] == folded_path for entry in pending_queue):
                        drain_pending()
                    index, _ = overcue_writer.read_index(root / 'CDJMODS')
                    state = stem_library.stem_status(root, track, index, None)
                    source = stem_library.source_path(root, track['file_path'])
                    if state['stem_status'] == 'present' and not upgrade_rate(state, rate):
                        discard_prefetch()
                        drain_pending()
                        child.progress('verify', 'Checking existing stems before reusing them')
                        verified = json.loads(child.run([executable(resources,'xz-overcue-check'), source]))
                        if (verified.get('format') != 'overcue-stems/4' or type(verified.get('verified_mixes')) is not int
                                or not 4 <= verified['verified_mixes'] <= 7
                                or verified.get('all_pages_verified') is not True or verified.get('source_identity_verified') is not True):
                            raise ValueError('Existing stems did not pass verification. They were left unchanged.')
                        mark_success(item, {'reused': True})
                    elif state['can_generate']:
                        sep_request = {'source': str(source), 'preset': preset, 'stem_sample_rate': rate}
                        known = (track['id'], track['file_path'])
                        if pipeline:
                            prefetched = take_prefetch(idx)
                            decoded_work = None
                            if prefetched is not None:
                                track_info, track_rate, decoded_work = prefetched
                            else:
                                extra_usb = sum(entry[3] for entry in pending_queue)
                                extra_scratch = sum(entry[4] for entry in pending_queue)
                                try:
                                    track_info, track_rate = engines.prepare_track_for_separation(
                                        sep_request, known_track=known, extra_usb_bytes=extra_usb)
                                    engines.require_scratch(track_info.frames, track_rate, extra_bytes=extra_scratch)
                                except ValueError:
                                    # Releasing in-flight scratch dirs or replaced bundles may free space.
                                    if not pending_queue:
                                        raise
                                    drain_pending()
                                    track_info, track_rate = engines.prepare_track_for_separation(sep_request, known_track=known)
                                    engines.require_scratch(track_info.frames, track_rate)
                            cur_usb = engines.usb_needed_bytes(track_info.frames, track_rate)
                            cur_scratch = engines.scratch_bytes(track_info.frames, track_rate)
                            if unmocked_stages and decoded_work is None:
                                decoded_work = engines.decode_track_to_work(track_info, sep_request, child, rate=track_rate)
                            try:
                                maybe_start_prefetch(decode_pool, idx + 1, folded_path, cur_usb, cur_scratch, index)
                            except BaseException:
                                if decoded_work is not None:
                                    shutil.rmtree(decoded_work[0], ignore_errors=True)
                                raise
                            if decoded_work is not None:
                                work = engines.separate_to_work(track_info, sep_request, child, engine, rate=track_rate, decoded=decoded_work)
                            else:
                                work = engines.separate_to_work(track_info, sep_request, child, engine, rate=track_rate)
                            handed_off = False
                            try:
                                drain_completed()
                                while len(pending_queue) >= max_pending:
                                    drain_oldest()
                                pub_kwargs = {'commit_lock': usb_commit_lock} if unmocked_stages else {}
                                pending_queue.append((
                                    publish_pool.submit(engines.publish_from_work, track_info, sep_request, child, engine, *work, **pub_kwargs),
                                    item,
                                    folded_path,
                                    cur_usb,
                                    cur_scratch,
                                ))
                                handed_off = True
                            finally:
                                if not handed_off:
                                    shutil.rmtree(work[0], ignore_errors=True)
                        elif engines.separate is engines._real_separate:
                            track_info, track_rate = engines.prepare_track_for_separation(sep_request, known_track=known)
                            result = engines._separate(track_info, sep_request, child, engine, rate=track_rate)
                            mark_success(item, result)
                        else:
                            result = engines.separate(sep_request, child, resources, engine=engine)
                            mark_success(item, result)
                    else:
                        discard_prefetch()
                        raise ValueError(state.get('detail') or state['stem_label'])
                except (Cancelled, TargetChanged):
                    raise
                except Exception as exc:
                    mark_failure(item, exc)
            discard_prefetch()
            drain_pending()
    except Cancelled:
        discard_prefetch()
        drain_pending(abort_mode='cancelled')
        with batch_lock:
            if current is not None and current['state'] == 'running':
                current.update(state='cancelled', stage='cancelled')
                current.pop('message', None)
                current.pop('pct', None)
                current.pop('overall', None)
        return _report(items, cancelled=True)
    except TargetChanged as exc:
        discard_prefetch()
        drain_pending(abort_mode='target_changed')
        with batch_lock:
            if current is not None and current['state'] == 'running':
                current.update(state='failed', stage='failed', error=_short(exc, 160))
                current.pop('message', None)
                current.pop('pct', None)
                current.pop('overall', None)
        return _report(items, error=exc, error_code='usb_changed')
    finally:
        discard_prefetch()
    return _report(items)
