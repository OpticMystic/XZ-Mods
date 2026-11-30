# SPDX-License-Identifier: MIT
"""The live stems server end to end on loopback: a stand-in unit (file services over a synthetic stick), a
stand-in helper (the XZ's side of the protocol), the real server and the real worker with its stand-in
separator. Nothing leaves 127.0.0.1 and no fixed port is used."""
import hashlib
import io
import json
import os
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest import mock

try:
    import numpy as np
    import soundfile
except ImportError:
    np = None

from builder import live_stems_nfs as nfs
from builder import live_stems_proto as proto
from builder import live_stems_server as provider_module
from builder import live_stems_service as service
from builder.jobs import Cancelled

if np is not None:
    from builder.tests.live_stems_standins import LOOP, StandInHelper, StandInUnit, make_stick
    from builder.tests.test_live_stems_worker import noise

WORKER = Path(service.__file__).with_name("live_stems_worker.py")


class RecordingJob:
    def __init__(self):
        self.statuses, self.cancel = [], threading.Event()

    def check(self):
        if self.cancel.is_set():
            raise Cancelled("Cancelled")

    def progress(self, stage, message, **details):
        if stage == "live":
            self.statuses.append(details["status"])

    def run(self, argv, **_options):
        raise AssertionError(f"no helper process is expected in these tests: {argv}")


def wait_for(predicate, timeout=20.0, step=0.03):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(step)
    return predicate()


class Lab:
    """A stick in a stand-in unit, its helper, and a running server."""

    def __init__(self, tracks, delay=0.0, cache_bytes=None, extra=None, worker=True):
        self.folder = tempfile.TemporaryDirectory(prefix="xz-live-test-")
        root = Path(self.folder.name)
        self.stick, self.data = root / "stick", root / "data"
        self.stick.mkdir()
        make_stick(self.stick, tracks)
        self.environment = mock.patch.dict(os.environ, {"XZ_BUILDER_DATA": str(self.data)})
        self.environment.start()
        self.unit = StandInUnit(self.stick)
        self.helper = StandInHelper()
        self.job = RecordingJob()
        request = {"units": [LOOP], "preset": "fast", "unit_portmap_port": self.unit.portmap_port,
                   "unit_control_port": self.helper.port, **({"cache_bytes": cache_bytes} if cache_bytes else {}), **(extra or {})}
        argv = [sys.executable, str(WORKER), "--fake", "--fake-delay", str(delay)] if worker else None
        self.server = service.Server(request, self.job, root / "no-resources", worker_argv=argv, bind=LOOP)
        self.error = []
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        try:
            self.server.run()
        except Cancelled:
            pass
        except Exception as error:   # shown by close()
            self.error.append(error)

    def close(self):
        self.job.cancel.set()
        self.thread.join(timeout=15)
        self.helper.close()
        self.unit.close()
        self.environment.stop()
        try:
            self.folder.cleanup()
        except OSError:
            pass
        if self.error:
            raise self.error[0]

    def status(self):
        return self.job.statuses[-1] if self.job.statuses else {}

    def deck(self, number):
        for unit in self.status().get("units", []):
            for deck in unit["decks"]:
                if deck["deck"] == number:
                    return deck
        return {}

    def track(self, number):
        return self.deck(number).get("track") or {}

    def read_stems(self, key, timeout=30.0, on_tables=None):
        """Reads a listed track to its end the way the helper does. Returns (index entry, [pcm per file])."""
        with self.helper.media() as media:
            root = media.mount("/C/")
            entry = wait_for(lambda: self.helper.index(media, root)["tracks"].get(str(key)), timeout)
            assert entry, "the track was never listed"
            pages = -(-entry["frames"] * 4 // proto.PAGE_BYTES)
            handles = [media.walk(root, ("CDJMODS", "stems", entry["bundle"], name))[0] for name in proto.ROLE_FILES]
            pcm = [[None] * pages for _ in handles]
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline and any(page is None for file in pcm for page in file):
                for role, handle in enumerate(handles):
                    table = self.helper.table(media, handle, pages)
                    if on_tables:
                        on_tables(role, table)
                    for index, row in enumerate(table):
                        if row and pcm[role][index] is None:
                            samples, rate = soundfile.read(io.BytesIO(self.helper.page(media, handle, row)), dtype="int16", always_2d=True)
                            raw = samples.astype("<i2").tobytes()
                            assert rate == 44100 and len(raw) == row[2] and hashlib.sha256(raw).digest() == row[3]
                            pcm[role][index] = raw
                time.sleep(0.02)
            assert all(page is not None for file in pcm for page in file), "the stems never came to their end"
            return entry, [b"".join(file) for file in pcm]


@unittest.skipIf(np is None, "numpy and soundfile are needed")
class Served(unittest.TestCase):
    def setUp(self):
        self.labs = []

    def tearDown(self):
        for lab in self.labs:
            lab.close()

    def lab(self, *args, **options):
        lab = Lab(*args, **options)
        self.labs.append(lab)
        return lab

    def test_a_track_is_fetched_separated_served_and_cached(self):
        samples = noise(300_000, seed=5)
        lab = self.lab({101: ("Contents/Artist/Album/first.wav", samples), 102: ("Contents/other.wav", noise(50_000, seed=6))})
        helper = lab.helper
        self.assertTrue(wait_for(lambda: helper.provider and helper.probes >= 2), "the provider finds the unit it was given")
        self.assertTrue(wait_for(lambda: helper.provider_name == provider_module.DEFAULT_NAME))
        self.assertEqual((helper.provider_name, helper.provider_device), ("XZ Mods Stems", 40), "it appears under its own name")
        provider = next(iter(lab.server.providers.values()))
        ports = provider.ports
        self.assertEqual(helper.provider[1], ports.control)
        self.assertEqual(helper.portmap_port, ports.portmap, "the announcement says where its file service is")
        for port in (ports.control, ports.portmap, ports.mount, ports.nfs):
            self.assertNotIn(port, (50000, 50001, 50002, 111, 2049, 20048), "no Link or well-known port is taken")
        self.assertEqual(ports.announce, 0)
        self.assertTrue(wait_for(lambda: lab.deck(1).get("answering") and lab.deck(2).get("answering")), "both decks answer probes")
        self.assertFalse(lab.deck(1)["loaded"])
        # A loaded track is seen; nothing is fetched until the deck asks.
        helper.load(1, 1, 3, 101)
        self.assertTrue(wait_for(lambda: lab.deck(1).get("loaded") and lab.deck(1)["key"] == 101))
        time.sleep(0.5)
        self.assertEqual(lab.unit.reads, {}, "nothing is read from the unit before a deck asks")
        self.assertFalse(lab.track(1))
        helper.request(1)
        entry, pcm = lab.read_stems(101)
        self.assertEqual((entry["frames"], entry["sample_rate"], entry["three_part"], entry["progressive"], entry["page_bytes"]),
                         (300_000, 44100, 2, 1, 131072))
        raw = samples.tobytes()
        self.assertEqual(pcm[3], raw, "the full mix is the track")
        total = sum(np.frombuffer(file, dtype="<i2").astype(np.int32) for file in pcm[:3])
        self.assertTrue(np.array_equal(total, samples.astype(np.int32).reshape(-1)), "the singles add up to the track")
        self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "complete"))
        track = lab.track(1)
        self.assertEqual((track["pages"], track["built"], track["cached"], track["name"]), (10, 10, False, "first.wav"))
        self.assertIsNotNone(track["first_stems_s"])
        self.assertEqual(lab.unit.read_bytes("first.wav"), 300_000 * 4 + 44, "the track was read from the unit once")
        self.assertEqual(lab.unit.read_bytes("other.wav"), 0)
        self.assertEqual(lab.unit.mounts, ["/C/"], "slot 3 is mounted by its Link name")
        states = [deck["track"]["state"] for status in lab.job.statuses for unit in status["units"] for deck in unit["decks"]
                  if deck["deck"] == 1 and deck["track"]]
        self.assertIn("separating", states)
        # The deck binds the stream and holds it whole: the server sees it.
        helper.bind(1, entry["bundle"], 10, 10)
        self.assertTrue(wait_for(lambda: lab.deck(1).get("bound") and lab.deck(1)["in_ram"] == 10))
        self.assertTrue(wait_for(lambda: lab.status()["cache"]["tracks"] == 1 and lab.status()["cache"]["bytes"] > 0))
        self.assertIn(101, helper.served, "the provider says where the track is served")
        # Another track on the deck: the first gives up its listing, and its files stay in the cache.
        library = lab.unit.read_bytes("export.pdb")
        helper.request(1, proto.ACTION_CANCEL)
        self.assertTrue(wait_for(lambda: not lab.track(1)))
        with helper.media() as media:
            self.assertEqual(helper.index(media, media.mount("/C/"))["tracks"], {})
        # Asked again: whole at once, and not one byte of it is read from the unit.
        helper.load(1, 1, 3, 101)
        helper.request(1)
        self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "complete" and lab.track(1)["cached"]))
        again, cached = lab.read_stems(101)
        self.assertEqual((again["bundle"], cached), (entry["bundle"], pcm))
        self.assertEqual(lab.unit.read_bytes("first.wav"), 300_000 * 4 + 44)
        self.assertEqual(lab.unit.read_bytes("export.pdb"), library, "the library is kept while the stick is the same")
        self.assertEqual(lab.status()["cache"]["tracks"], 1)

    def test_two_decks_and_the_same_file_on_both(self):
        first, second = noise(250_000, seed=1), noise(200_000, seed=2)
        lab = self.lab({7: ("Contents/a.wav", first), 8: ("Contents/b.wav", second)}, delay=0.03)
        helper = lab.helper
        self.assertTrue(wait_for(lambda: helper.provider))
        helper.load(1, 1, 3, 7)
        helper.load(2, 1, 3, 8)
        helper.request(1)
        helper.request(2)
        results = {}
        readers = [threading.Thread(target=lambda key=key: results.__setitem__(key, lab.read_stems(key))) for key in (7, 8)]
        for reader in readers:
            reader.start()
        for reader in readers:
            reader.join(timeout=60)
        self.assertEqual(results[7][1][3], first.tobytes())
        self.assertEqual(results[8][1][3], second.tobytes())
        self.assertNotEqual(results[7][0]["bundle"], results[8][0]["bundle"])
        self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "complete" and lab.track(2).get("state") == "complete"))
        # Now the same file on both decks, cached nowhere: one separation serves both, and goes on when the deck
        # that asked first lets go.
        lab2 = self.lab({9: ("Contents/c.wav", first)}, delay=0.05)
        helper = lab2.helper
        self.assertTrue(wait_for(lambda: helper.provider))
        helper.load(1, 1, 3, 9)
        helper.load(2, 2, 3, 9)
        helper.request(1)
        self.assertTrue(wait_for(lambda: lab2.track(1).get("state") == "separating" and lab2.track(1)["built"] >= 1))
        helper.request(2)
        self.assertTrue(wait_for(lambda: lab2.track(2).get("state") == "separating"))
        self.assertEqual(lab2.track(2)["bundle"], lab2.track(1)["bundle"])
        helper.request(1, proto.ACTION_CANCEL)
        self.assertTrue(wait_for(lambda: not lab2.track(1)))
        _entry, pcm = lab2.read_stems(9, timeout=60)
        self.assertEqual(pcm[3], first.tobytes())
        self.assertTrue(wait_for(lambda: lab2.track(2).get("state") == "complete"))
        self.assertEqual(lab2.unit.read_bytes("c.wav"), 250_000 * 4 + 44, "the file was fetched once for both decks")

    def test_a_jump_is_served_first_and_a_cancel_leaves_nothing(self):
        samples = noise(1_300_000, seed=3)   # 40 pages
        lab = self.lab({5: ("Contents/long.wav", samples)}, delay=0.05)
        helper = lab.helper
        self.assertTrue(wait_for(lambda: helper.provider))
        helper.load(1, 1, 3, 5)
        helper.request(1)
        self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "separating" and lab.track(1)["built"] >= 1))
        helper.request(1, proto.ACTION_PAGE, 30)
        with helper.media() as media:
            root = media.mount("/C/")
            bundle = helper.index(media, root)["tracks"]["5"]["bundle"]
            drums = media.walk(root, ("CDJMODS", "stems", bundle, proto.ROLE_FILES[0]))[0]
            table = wait_for(lambda: (lambda rows: rows if rows[30] else None)(helper.table(media, drums, 40)))
            self.assertTrue(table, "the page the deck jumped to is published")
            self.assertTrue(any(row is None for row in table[8:30]), "before the pages it jumped over")
            # Cancelled in the middle: unlisted, and nothing of the bundle stays on disk.
            helper.request(1, proto.ACTION_CANCEL)
            self.assertTrue(wait_for(lambda: not lab.track(1)))
            self.assertEqual(helper.index(media, root)["tracks"], {})
        banks = lab.data / "live-stems" / "banks"
        self.assertTrue(wait_for(lambda: not (banks / bundle).exists()), "a bundle that is not whole is no cache entry")
        self.assertEqual(lab.status()["cache"]["tracks"], 0)

    def test_a_deck_that_moves_on_gives_up_its_listing(self):
        lab = self.lab({1: ("Contents/a.wav", noise(100_000)), 2: ("Contents/b.wav", noise(100_000, seed=9))})
        helper = lab.helper
        with mock.patch.object(service, "GONE_S", 0.6):
            self.assertTrue(wait_for(lambda: helper.provider))
            helper.load(1, 1, 3, 1)
            helper.request(1)
            self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "complete"))
            time.sleep(1.2)
            self.assertEqual(lab.track(1).get("state"), "complete", "a deck that still shows the track keeps it")
            helper.load(1, 1, 3, 2)   # another track, and no cancel was heard
            self.assertTrue(wait_for(lambda: not lab.track(1), timeout=8))

    def test_what_goes_wrong_is_said(self):
        lab = self.lab({1: ("Contents/a.wav", noise(60_000)), 3: ("Contents/c.m4a", noise(1000))})
        helper = lab.helper
        self.assertTrue(wait_for(lambda: helper.provider))
        helper.load(1, 1, 3, 2)      # not in the library
        helper.request(1)
        self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "failed"))
        self.assertIn("not in the library your DJ software exported", lab.track(1)["error"])
        # The helper repeats its ask every second: a track that just failed is not fetched again for each one.
        mounts = len(lab.unit.mounts)
        for _ in range(3):
            helper.request(1)
            time.sleep(0.2)
        self.assertEqual((len(lab.unit.mounts), lab.track(1)["state"]), (mounts, "failed"))
        helper.load(2, 2, 3, 3)      # a format the engine does not read
        helper.request(2)
        self.assertTrue(wait_for(lambda: lab.track(2).get("state") == "failed"))
        self.assertIn("M4A", lab.track(2)["error"])
        with helper.media() as media:
            self.assertEqual(helper.index(media, media.mount("/C/"))["tracks"], {}, "a failed track is not listed")
        # Asking again for a track that failed tries again; a good one then works.
        helper.load(1, 1, 3, 1)
        helper.request(1)
        self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "complete"))

    def test_a_unit_that_does_not_answer_and_an_engine_that_is_not_set_up(self):
        lab = self.lab({1: ("Contents/a.wav", noise(60_000))})
        helper = lab.helper
        self.assertTrue(wait_for(lambda: helper.provider))
        lab.unit.silent = True
        helper.load(1, 1, 3, 1)
        helper.request(1)
        self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "failed", timeout=15))
        self.assertIn("no answer", lab.track(1)["error"])
        unready = self.lab({1: ("Contents/a.wav", noise(60_000))}, worker=False)
        helper = unready.helper
        self.assertTrue(wait_for(lambda: helper.provider))
        helper.load(1, 1, 3, 1)
        helper.request(1)
        self.assertTrue(wait_for(lambda: unready.track(1).get("state") == "failed"))
        self.assertIn("Set up the separation engine", unready.track(1)["error"])

    def test_the_cache_keeps_to_its_limit_and_can_be_cleared(self):
        tracks = {number: (f"Contents/{number}.wav", noise(140_000, seed=number)) for number in (1, 2, 3)}
        lab = self.lab(tracks, cache_bytes=5_000_000)   # room for two of the three (noise does not compress)
        helper = lab.helper
        self.assertTrue(wait_for(lambda: helper.provider))
        bundles = []
        for number in (1, 2, 3):
            helper.load(1, 1, 3, number)
            helper.request(1)
            self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "complete" and lab.track(1)["key"] == number))
            bundles.append(lab.track(1)["bundle"])
            time.sleep(0.05)
        banks = lab.data / "live-stems" / "banks"
        self.assertTrue(wait_for(lambda: not (banks / bundles[0]).exists()), "the oldest bundle went")
        self.assertTrue((banks / bundles[1] / "complete.json").is_file() and (banks / bundles[2] / "complete.json").is_file())
        self.assertTrue(wait_for(lambda: 0 < lab.status()["cache"]["bytes"] <= 5_000_000))
        plan = service.plan({}, lab.job, None)
        self.assertEqual((plan["cache"]["tracks"], plan["name"], plan["device"], plan["page_format"]), (2, "XZ Mods Stems", 40, "flac-44k1"))
        self.assertEqual({preset["id"] for preset in plan["presets"]}, {"balanced", "fast", "umxhq"})
        self.assertTrue(all(not preset["installed"] and preset["speed"] > 0 for preset in plan["presets"]))
        lab.close()
        self.labs.remove(lab)


@unittest.skipIf(np is None, "numpy and soundfile are needed")
class StockFileServiceFaults(unittest.TestCase):
    """Both decks from a stand-in unit that misbehaves as the XZ's stock file service does (network stream,
    2026-11-26, r135 guard on): stale handles (about 6 per reader-minute on the unit; 60 here for the hard case),
    "not found" for a file the library names for a while after one, and bursts of "not found". Each deck must end
    with its stems complete; a job that cannot finish says so in the queue status the XZ hears."""

    def setUp(self):
        self.labs = []

    def tearDown(self):
        for lab in self.labs:
            lab.close()

    def both_decks(self, stale_per_minute, noent_s, burst_s=0.0):
        first, second = noise(1_500_000, seed=11), noise(1_400_000, seed=12)   # 6.0 and 5.6 MB
        lab = Lab({21: ("Contents/a/first.wav", first), 22: ("Contents/b/second.wav", second)}, delay=0.0,
                  extra={"pace_bytes_per_s": 1_500_000})
        self.labs.append(lab)
        helper = lab.helper
        self.assertTrue(wait_for(lambda: helper.provider))
        lab.unit.faults(stale_per_minute, noent_s)
        if burst_s:
            lab.unit.noent_burst(burst_s)
        started = time.monotonic()
        helper.load(1, 1, 3, 21)
        helper.request(1)
        time.sleep(0.3)
        helper.load(2, 1, 3, 22)
        helper.request(2)
        results = {}
        readers = [threading.Thread(target=lambda key=key: results.__setitem__(key, lab.read_stems(key, timeout=150))) for key in (21, 22)]
        for reader in readers:
            reader.start()
        for reader in readers:
            reader.join(timeout=160)
        self.assertEqual(results[21][1][3], first.tobytes(), "deck 1: the whole track")
        self.assertEqual(results[22][1][3], second.tobytes(), "deck 2: the whole track")
        self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "complete" and lab.track(2).get("state") == "complete", 30))
        took = time.monotonic() - started
        tally = {"stale_events": lab.unit.stale_events, "stale_answers": lab.unit.stale_answers,
                 "noent_answers": lab.unit.noent_answers, "seconds": round(took, 1),
                 "track_bytes": (lab.unit.read_bytes("first.wav"), lab.unit.read_bytes("second.wav")),
                 "queue_packets": helper.queue_packets}
        print(f"\n  faults stale/min={stale_per_minute} noent_s={noent_s} burst_s={burst_s}: {tally}")
        self.assertEqual(tally["track_bytes"], (1_500_000 * 4 + 44, 1_400_000 * 4 + 44), "each byte read once: a copy resumes where it was")
        self.assertGreater(helper.queue_packets, 0, "the server's queue status reached the XZ")
        return tally

    def test_six_stale_handles_a_minute(self):
        tally = self.both_decks(6, noent_s=1.0)
        self.assertGreaterEqual(tally["stale_events"], 1)

    def test_sixty_stale_handles_a_minute_with_not_found_after_each(self):
        tally = self.both_decks(60, noent_s=0.6)
        self.assertGreaterEqual(tally["stale_events"], 5)
        self.assertGreater(tally["stale_answers"], 0)
        self.assertGreater(tally["noent_answers"], 0)

    def test_a_not_found_burst_at_the_start_of_both_jobs(self):
        tally = self.both_decks(6, noent_s=1.0, burst_s=6.0)
        self.assertGreater(tally["noent_answers"], 0, "export.pdb and the tracks answered not found at first")

    def test_what_cannot_be_got_over_fails_and_the_xz_hears_it(self):
        lab = Lab({31: ("Contents/a.wav", noise(1_500_000, seed=13))}, extra={"pace_bytes_per_s": 1_000_000})
        self.labs.append(lab)
        helper = lab.helper
        self.assertTrue(wait_for(lambda: helper.provider))
        with mock.patch.object(nfs, "LOOKUP_S", 2.0), mock.patch.object(nfs, "RECOVER_S", 2.0):
            # "not found" for longer than a look-up may take: failed, and the queue status says so.
            lab.unit.noent_burst(30)
            started = time.monotonic()
            helper.load(1, 1, 3, 31)
            helper.request(1)
            self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "failed", 15))
            self.assertIn("Not found", lab.track(1)["error"])
            self.assertTrue(wait_for(lambda: helper.queue.get(31, (0,))[0] == proto.QUEUE_FAILED, 3),
                            f"the XZ hears that it failed ({helper.queue})")
            print(f"\n  not found for good: failed after {time.monotonic() - started:.1f} s")
            # The unit stops answering in the middle of the copy: failed once the copy made no progress for the budget.
            lab.unit.noent_burst(0)
            with mock.patch.object(service, "RETRY_S", 0.0):
                helper.request(1)
                self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "fetching" and lab.track(1)["fetched"] > 0, 15))
                lab.unit.silent = True
                started = time.monotonic()
                self.assertTrue(wait_for(lambda: lab.track(1).get("state") == "failed", 40))
                stalled = time.monotonic() - started
                self.assertIn("no answer", lab.track(1)["error"])
                self.assertTrue(wait_for(lambda: helper.queue.get(31, (0,))[0] == proto.QUEUE_FAILED, 3))
                print(f"  unit silent mid-copy: failed after {stalled:.1f} s")
                self.assertLess(stalled, 20)


@unittest.skipIf(np is None, "numpy and soundfile are needed")
class Pieces(unittest.TestCase):
    def test_a_page_file_shows_only_what_was_announced(self):
        from builder import live_stems_worker as worker
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "stem.pgz"
            samples = noise(70_000)
            writer = worker.StemFile(path, 70_000 * 4)
            view = service.DiskFile(path, 3, 70_000 * 4)
            self.assertEqual((view.size, view.complete, view.read(0, 8)), (24 + 48 * 3, False, b"OVPGZ004"))
            writer.write(2, samples[65536:])
            writer.flush()
            self.assertEqual(view.size, 24 + 48 * 3, "written but not announced is not there")
            self.assertEqual(view.read(24 + 48 * 2, 48), bytes(48))
            self.assertEqual(view.read(view.size, 100), b"", "a read at the end gives nothing")
            with self.assertRaises(ValueError):
                view.publish(1)   # a page the worker has not written cannot be announced
            view.publish(2)
            view.publish(7)       # no such page: ignored
            offset = int.from_bytes(view.read(24 + 48 * 2, 8), "big")
            self.assertEqual(offset, 24 + 48 * 3, "the first page made lies right after the table")
            self.assertEqual(view.size, path.stat().st_size)
            whole = path.read_bytes()
            self.assertEqual(view.read(100, 400), whole[100:500], "a read across the table's end into the data")
            self.assertEqual(view.read(view.size - 5, 100), whole[-5:])
            writer.write(0, samples[:32768])
            writer.write(1, samples[32768:65536])
            writer.flush()
            self.assertEqual(view.size, len(whole), "what was written since is not shown yet")
            view.publish_all()
            self.assertTrue(view.complete)
            self.assertEqual(view.read(0, 1 << 30), path.read_bytes())
            view.close()
            writer.close()

    def test_unit_addresses_are_checked_and_no_packet_is_needed_to_find_the_way(self):
        with self.assertRaises(OSError):
            service.Server({"units": ["not an address"]}, RecordingJob(), None)
        self.assertEqual(service.local_address("127.0.0.1"), "127.0.0.1")


if __name__ == "__main__":
    unittest.main()
