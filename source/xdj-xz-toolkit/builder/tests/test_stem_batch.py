import copy
import json
import os
from pathlib import Path
import tempfile
import types
import unittest
from unittest.mock import patch
import wave

from builder import managed_usb, rekordbox_pdb, stem_batch, stem_library, service
from builder.jobs import Cancelled, Job
from builder.tests.pdb_fixture import write_export


class RecordingJob:
    def __init__(self):
        self.events = []
        self.cancelled = False
        self.commands = []
        self.verified = {'format': 'overcue-stems/4', 'verified_mixes': 7,
                         'all_pages_verified': True, 'source_identity_verified': True}

    def check(self):
        if self.cancelled:
            raise Cancelled()

    def progress(self, stage, message, **details):
        self.check()
        self.events.append(copy.deepcopy({'event': 'progress', 'stage': stage, 'message': message, **details}))

    def run(self, argv, **kwargs):
        self.commands.append(argv)
        return json.dumps(self.verified)


class FakeEngine:
    opened = []

    def __init__(self, preset, job, resources):
        self.preset, self.job, self.resources = preset, job, resources
        self.state = {'device': 'cpu', 'python': 'python'}

    def __enter__(self):
        FakeEngine.opened.append(self)
        return self

    def __exit__(self, *error):
        self.closed = True


class BatchTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name).resolve()
        env = patch.dict(os.environ, {'XZ_BUILDER_DATA': str(self.root / 'data')})
        env.start()
        self.addCleanup(env.stop)
        self.mapping = {i: f'/Contents/Artist/Track {i}.wav' for i in range(1, 4)}
        write_export(self.root.joinpath(*rekordbox_pdb.EXPORT_PDB), self.mapping)
        for path in self.mapping.values():
            file = self.root / path.lstrip('/')
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(b'original audio fixture')
        self.identity = managed_usb.identity(self.root, media=True)
        self.request = {'volume': str(self.root), 'expected_identity': self.identity,
                        'track_ids': ['1', '2', '3'], 'preset': 'umxhq'}
        self.job = RecordingJob()
        self.resources = self.root / 'resources'

    def generate(self, effect):
        with patch.object(stem_batch.engines, 'Engine', FakeEngine),                 patch.object(stem_batch.engines, 'separate', side_effect=lambda request, job, resources, engine=None: effect(request, job, resources)):
            return stem_batch.generate(self.request, self.job, self.resources)

    def test_continues_after_track_failure_and_preserves_sources(self):
        originals = {p: p.read_bytes() for p in self.root.rglob('*') if p.is_file()}
        calls = []
        def prepare(request, job, resources):
            calls.append(request['source'])
            job.progress('separate', 'Preparing audio')
            if request['source'].endswith('Track 2.wav'):
                raise RuntimeError('Inference failed')
            return {'reused': False}
        result = self.generate(prepare)
        self.assertEqual((result['prepared'], result['failed'], result['completed']), (2, 1, 3))
        self.assertEqual([i['state'] for i in result['items']], ['prepared', 'failed', 'prepared'])
        self.assertEqual(len(calls), 3)
        self.assertEqual(result['items'][1]['error'], 'Inference failed')
        self.assertEqual(originals, {p: p.read_bytes() for p in self.root.rglob('*') if p.is_file()})
        self.assertTrue(any(e['stage'] == 'separate' and e['batch']['items'][0]['state'] == 'running' for e in self.job.events))

    def test_stage_eta_seconds_does_not_clash_with_batch_eta(self):
        # The write to the USB reports its own eta_seconds per track (overcue_writer.WriteProgress); the batch
        # reports the whole batch's. Passing both by keyword stopped every batch at its first write.
        def prepare(request, job, resources):
            job.progress('pack', 'Packing', pct=50.0, eta_seconds=7)
            return {'reused': False}
        result = self.generate(prepare)
        self.assertEqual((result['prepared'], result['failed']), (3, 0))
        pack = [e for e in self.job.events if e['stage'] == 'pack']
        self.assertEqual(len(pack), 3)
        self.assertTrue(all(e['eta_seconds'] == e['batch'].get('eta_seconds') for e in pack))

    def test_write_progress_reports_through_a_batch_track(self):
        # The real reporter, not a stand-in: it sends eta_seconds from its first report on.
        from builder import overcue_writer
        def prepare(request, job, resources):
            progress = overcue_writer.WriteProgress(job, 8 * 1024 * 1024)
            progress.add(8 * 1024 * 1024)
            return {'reused': False}
        result = self.generate(prepare)
        self.assertEqual((result['prepared'], result['failed']), (3, 0))
        pack = [e for e in self.job.events if e['stage'] == 'pack']
        self.assertEqual([e['pct'] for e in pack], [0.0, 100.0] * 3)

    def test_cancel_mid_track_retains_prepared_and_unstarted_rows(self):
        def prepare(request, job, resources):
            if request['source'].endswith('Track 2.wav'):
                self.job.cancelled = True
                job.check()
            return {'reused': False}
        result = self.generate(prepare)
        self.assertTrue(result['cancelled'])
        self.assertEqual(result['prepared'], 1)
        self.assertEqual([i['state'] for i in result['items']], ['prepared', 'cancelled', 'queued'])

    def test_cancel_after_publication_keeps_completed_status(self):
        def prepare(request, job, resources):
            self.job.cancelled = True
            return {'reused': False}
        result = self.generate(prepare)
        self.assertTrue(result['cancelled'])
        self.assertEqual([i['state'] for i in result['items']], ['prepared', 'queued', 'queued'])

    def test_cancel_before_start_preserves_entire_queue(self):
        self.job.cancelled = True
        result = self.generate(lambda *args: self.fail('Preparation started after cancellation'))
        self.assertTrue(result['cancelled'])
        self.assertTrue(all(i['state'] == 'queued' for i in result['items']))

    def test_usb_identity_change_aborts_before_next_track(self):
        def prepare(request, job, resources):
            self.identity['directory'] = 'changed'
            return {'reused': False}
        result = self.generate(prepare)
        self.assertTrue(result['aborted'])
        self.assertEqual(result['prepared'], 1)
        self.assertEqual([i['state'] for i in result['items']], ['prepared', 'queued', 'queued'])
        self.assertIn('USB changed', result['error'])

    def test_identity_guard_is_used_at_publication_check(self):
        def prepare(request, job, resources):
            self.identity['directory'] = 'changed'
            job.check()
            self.fail('Publication continued on changed media')
        result = self.generate(prepare)
        self.assertTrue(result['aborted'])
        self.assertEqual([i['state'] for i in result['items']], ['failed', 'queued', 'queued'])

    def test_existing_stems_are_verified_without_inference(self):
        present = {'stem_status': 'present', 'can_generate': True, 'can_verify': True}
        with patch.object(stem_library, 'stem_status', return_value=present):
            result = self.generate(lambda *args: self.fail('Prepared track regenerated'))
        self.assertEqual(result['reused'], 3)
        self.assertEqual(result['prepared'], 0)
        self.assertEqual(len(self.job.commands), 3)
        self.assertEqual(self.job.commands[0][1], self.root / self.mapping[1].lstrip('/'))

    def test_cdj3000_batch_prepares_own_44k1_stems_again_and_reuses_the_rest(self):
        states = {
            # XZ Mods' own 44.1 kHz stems: CDJ-3000s cannot play them, so a 96 kHz batch prepares them again.
            1: {'stem_status': 'present', 'can_generate': True, 'producer': 'xz-mods', 'stem_sample_rate': 44100},
            # 96 kHz stems already serve both players.
            2: {'stem_status': 'present', 'can_generate': True, 'producer': 'xz-mods', 'stem_sample_rate': 96000},
            # Stems another writer made are never replaced by a batch.
            3: {'stem_status': 'present', 'can_generate': False, 'producer': 'OverCue', 'stem_sample_rate': 44100},
        }
        sent = []
        def separate(request, job, resources):
            sent.append(request)
            return {'reused': False}
        self.request['stem_sample_rate'] = 96000
        with patch.object(stem_library, 'stem_status', side_effect=lambda root, track, index, error: states[track['id']]):
            result = self.generate(separate)
        self.assertEqual((result['prepared'], result['reused'], result['failed']), (1, 2, 0))
        self.assertEqual([(request['source'], request['stem_sample_rate']) for request in sent],
                         [(str(self.root / self.mapping[1].lstrip('/')), 96000)])
        self.assertEqual(len(self.job.commands), 2)

    def test_xz_batch_reuses_present_stems_at_either_rate(self):
        for rate in (44100, 96000):
            with self.subTest(rate=rate):
                present = {'stem_status': 'present', 'can_generate': True, 'producer': 'xz-mods', 'stem_sample_rate': rate}
                self.request['stem_sample_rate'] = 44100
                with patch.object(stem_library, 'stem_status', return_value=present):
                    result = self.generate(lambda *args: self.fail('Present stems prepared again'))
                self.assertEqual(result['reused'], 3)

    def test_unknown_stem_sample_rate_is_refused_before_the_engine_starts(self):
        for rate in (48000, '44100', 44100.0, True):
            with self.subTest(rate=rate):
                self.request['stem_sample_rate'] = rate
                FakeEngine.opened.clear()
                with self.assertRaisesRegex(ValueError, 'Stem sample rate'):
                    self.generate(lambda *args: self.fail('Invalid rate ran'))
                self.assertEqual(FakeEngine.opened, [])

    def test_failed_verification_leaves_prepared_stems_alone(self):
        self.job.verified['all_pages_verified'] = False
        with patch.object(stem_library, 'stem_status', return_value={'stem_status': 'present'}):
            result = self.generate(lambda *args: self.fail('Corrupt existing track overwritten'))
        self.assertEqual(result['failed'], 3)
        self.assertEqual(result['reused'], 0)

    def test_four_to_seven_verified_mixes_are_reused(self):
        for count in (4,5,6,7,3,8,None,'4',True):
            with self.subTest(count=count):
                self.job.verified.update(verified_mixes=count,layout='four-file' if count==4 else 'seven-file')
                with patch.object(stem_library,'stem_status',return_value={'stem_status':'present'}):
                    result=self.generate(lambda *args:self.fail('Existing track regenerated'))
                self.assertEqual(result['reused'],3 if type(count) is int and 4<=count<=7 else 0)

    def test_request_validation_before_engine_execution(self):
        for ids in ([], ['1', '1'], [True], ['../1'], ['4294967296'], ['0'], [1] * 101, ['999']):
            with self.subTest(ids=str(ids)[:80]):
                self.request['track_ids'] = ids
                with self.assertRaises(ValueError):
                    self.generate(lambda *args: self.fail('Invalid request ran'))
        self.request['track_ids'] = ['1']
        self.request['preset'] = 'unknown'
        with self.assertRaisesRegex(ValueError, 'preset'):
            self.generate(lambda *args: self.fail('Invalid preset ran'))

    def test_path_rebinding_in_export_is_refused_then_queue_continues(self):
        def prepare(request, job, resources):
            write_export(self.root.joinpath(*rekordbox_pdb.EXPORT_PDB), {**self.mapping, 2: '/Contents/Other.wav'})
            return {'reused': False}
        result = self.generate(prepare)
        self.assertEqual([i['state'] for i in result['items']], ['prepared', 'failed', 'prepared'])
        self.assertIn('identity changed', result['items'][1]['error'])

    def test_error_and_unicode_reports_fit_native_json_line_limit(self):
        items = [{'id': str(n), 'title': stem_batch._short('\U0001f3b5' * 500, 80),
                  'artist': stem_batch._short('\U0001f3b5' * 500, 40), 'state': 'failed',
                  'stage': stem_batch._short('\U0001f3b5' * 500, 32),
                  'error': stem_batch._short('\U0001f3b5' * 500, 160),
                  'message': stem_batch._short('\U0001f3b5' * 500, 120)} for n in range(100)]
        event = {'event': 'progress', 'stage': 'batch', 'message': 'Preparing audio', 'batch': stem_batch._report(items)}
        self.assertLess(len(json.dumps(event).encode('ascii')), 64000)

    def test_service_dispatch_exposes_batch(self):
        with patch.object(service, 'resources', return_value=self.resources), patch.object(stem_batch, 'generate', return_value={'format': stem_batch.FORMAT}) as generate:
            self.assertEqual(service.dispatch({**self.request, 'method': 'generate_library_stem_batch'}, self.job)['format'], stem_batch.FORMAT)
            generate.assert_called_once()

    def test_unchanged_export_pdb_is_only_parsed_once_per_batch(self):
        original_tracks = stem_batch.stick_library.tracks
        with patch.object(stem_batch.stick_library, 'tracks', wraps=original_tracks) as parse_tracks:
            result = self.generate(lambda req, job, res: {'reused': False})
        self.assertEqual(result['prepared'], 3)
        self.assertEqual(parse_tracks.call_count, 1)

    def test_pipelined_publish_overlaps_with_next_track_separation(self):
        import threading
        pub_started = threading.Event()
        sep2_entered = threading.Event()
        sep_order, pub_order = [], []

        def fake_prepare(req, **kwargs):
            return types.SimpleNamespace(source=Path(req['source']), usb_root=self.root, frames=44100), 44100

        def fake_sep(track_info, req, job, engine, rate=None):
            name = track_info.source.name
            sep_order.append(name)
            if name == 'Track 2.wav':
                sep2_entered.set()
                pub_started.wait(timeout=2)
            return (self.root / ('tmp-' + name), track_info.source, self.root, {'model_id': 'm'}, rate)

        def fake_pub(track_info, req, job, engine, *work):
            name = track_info.source.name
            pub_order.append(name)
            if name == 'Track 1.wav':
                pub_started.set()
                # Confirm Track 2 starts GPU separation before Track 1 finishes publishing.
                self.assertTrue(sep2_entered.wait(timeout=2), 'Track 2 did not overlap with Track 1 publish')
            if name == 'Track 2.wav':
                raise RuntimeError('Publish failed on track 2')
            return {'reused': False}

        with patch.object(stem_batch.engines, 'Engine', FakeEngine), \
             patch.object(stem_batch.engines, 'prepare_track_for_separation', side_effect=fake_prepare), \
             patch.object(stem_batch.engines, 'require_scratch'), \
             patch.object(stem_batch.engines, 'separate_to_work', side_effect=fake_sep), \
             patch.object(stem_batch.engines, 'publish_from_work', side_effect=fake_pub):
            result = stem_batch.generate(self.request, self.job, self.resources)
        self.assertEqual((result['prepared'], result['failed'], result['completed']), (2, 1, 3))
        self.assertEqual([i['state'] for i in result['items']], ['prepared', 'failed', 'prepared'])
        self.assertEqual(sep_order, ['Track 1.wav', 'Track 2.wav', 'Track 3.wav'])
        self.assertEqual(pub_order, ['Track 1.wav', 'Track 2.wav', 'Track 3.wav'])
        self.assertEqual(result['items'][1]['error'], 'Publish failed on track 2')

    def test_pipelined_cancel_and_usb_disconnect_clean_up_scratch_without_crashing(self):
        def fake_prepare(req, **kwargs):
            return types.SimpleNamespace(source=Path(req['source']), usb_root=self.root, frames=44100), 44100

        # 1. Cancel during Track 2 separation after Track 1 publish finished: returns report cleanly, keeping Track 1 prepared.
        def sep_cancel_on_2(track_info, req, job, engine, rate=None):
            work_dir = self.root / ('work-' + track_info.source.name)
            work_dir.mkdir(exist_ok=True)
            if track_info.source.name == 'Track 2.wav':
                self.job.cancelled = True
                try:
                    job.check()
                except BaseException:
                    work_dir.rmdir()
                    raise
            return (work_dir, track_info.source, work_dir, {'model_id': 'm'}, rate)

        def pub_ok(track_info, req, job, engine, *work):
            if work[0].exists():
                work[0].rmdir()
            return {'reused': False}

        with patch.object(stem_batch.engines, 'Engine', FakeEngine), \
             patch.object(stem_batch.engines, 'prepare_track_for_separation', side_effect=fake_prepare), \
             patch.object(stem_batch.engines, 'require_scratch'), \
             patch.object(stem_batch.engines, 'separate_to_work', side_effect=sep_cancel_on_2), \
             patch.object(stem_batch.engines, 'publish_from_work', side_effect=pub_ok):
            cancelled = stem_batch.generate(self.request, self.job, self.resources)
        self.assertTrue(cancelled['cancelled'])
        self.assertEqual([i['state'] for i in cancelled['items']], ['prepared', 'cancelled', 'queued'])
        self.assertEqual(list(self.root.glob('work-*')), [])

        # 2. USB disconnect raised in Track 1 publish is observed at drain_pending() AFTER Track 2 created its work dir:
        # Track 2's unsubmitted scratch directory must be deleted immediately.
        self.job.cancelled = False
        created_dirs = []

        def sep_creates_dir(track_info, req, job, engine, rate=None):
            work_dir = self.root / ('scratch-' + track_info.source.name)
            work_dir.mkdir()
            (work_dir / 'vocals.wav').write_bytes(b'pcm')
            created_dirs.append(work_dir)
            return (work_dir, track_info.source, work_dir, {'model_id': 'm'}, rate)

        def pub_usb_disconnect(track_info, req, job, engine, *work):
            import shutil
            shutil.rmtree(work[0], ignore_errors=True)
            raise stem_batch.TargetChanged('The selected USB changed or was reconnected.')

        with patch.object(stem_batch.engines, 'Engine', FakeEngine), \
             patch.object(stem_batch.engines, 'prepare_track_for_separation', side_effect=fake_prepare), \
             patch.object(stem_batch.engines, 'require_scratch'), \
             patch.object(stem_batch.engines, 'separate_to_work', side_effect=sep_creates_dir), \
             patch.object(stem_batch.engines, 'publish_from_work', side_effect=pub_usb_disconnect):
            aborted = stem_batch.generate(self.request, self.job, self.resources)
        self.assertTrue(aborted['aborted'])
        self.assertEqual(aborted['error_code'], 'usb_changed')
        self.assertEqual(len(created_dirs), 2)
        self.assertTrue(all(not d.exists() for d in created_dirs))

    def test_locate_track_rejects_forged_or_mismatched_known_track(self):
        wav_path = self.root / 'Contents/Artist/Track 1.wav'
        with wave.open(str(wav_path), 'wb') as handle:
            handle.setnchannels(2)
            handle.setsampwidth(2)
            handle.setframerate(44100)
            handle.writeframes(b'\x00\x00\x00\x00' * 100)
        # External JSON request key 'known_track' is ignored by prepare_track_for_separation.
        track, rate = stem_batch.engines.prepare_track_for_separation(
            {'source': str(wav_path), 'known_track': (999, '/Contents/Artist/Other.wav')})
        self.assertEqual((track.track_id, track.file_path, rate), (1, '/Contents/Artist/Track 1.wav', 44100))
        with self.assertRaisesRegex(ValueError, 'Track identity'):
            service.locate_track(wav_path, known_track=(1, '/Contents/Artist/Track 2.wav'))
        with self.assertRaisesRegex(ValueError, 'Track identity'):
            service.locate_track(wav_path, known_track=('1', '/Contents/Artist/Track 1.wav'))


if __name__ == '__main__':
    unittest.main()
