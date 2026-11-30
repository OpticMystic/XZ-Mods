# SPDX-License-Identifier: MIT
"""The live stems worker without a model: its overlap-add in any order against inference.py's offline one, and
the page files it writes."""
import hashlib
import io
import json
import struct
import tempfile
import threading
import unittest
from pathlib import Path

try:
    import numpy as np
    import soundfile
except ImportError:  # the frozen backend's Python has neither; the worker runs in the engine's Python
    np = None

if np is not None:
    from builder import inference, live_stems_worker as worker
    from builder.tests.live_stems_standins import write_wav


def noise(frames, seed=1):
    rng = np.random.default_rng(seed)
    tone = np.sin(np.arange(frames) * 2 * np.pi * 220 / 44100)[:, None] * 6000
    return np.clip(rng.normal(0, 3000, (frames, 2)) + tone, -32768, 32767).astype("<i2")


def pages_of(path):
    """(codec, [(pcm bytes, table sha, offset)]) of a finished stem file."""
    data = path.read_bytes()
    assert data[:8] == b"OVPGZ004"
    page_bytes, count, total = struct.unpack_from(">IIQ", data, 8)
    assert page_bytes == 131072 and count == -(-total // 131072)
    out = []
    for index in range(count):
        offset, compressed, expanded = struct.unpack_from(">QII", data, 24 + 48 * index)
        sha = data[24 + 48 * index + 16:24 + 48 * index + 48]
        samples, rate = soundfile.read(io.BytesIO(data[offset:offset + compressed]), dtype="int16", always_2d=True)
        assert rate == 44100 and samples.shape[1] == 2 and samples.nbytes == expanded
        out.append((samples.astype("<i2").tobytes(), sha, offset))
    return out


@unittest.skipIf(np is None, "numpy and soundfile are needed")
class OverlapAdd(unittest.TestCase):
    def check(self, frames, chunk, hop, batch, seeks):
        samples = noise(frames, seed=chunk)
        mix = worker.Mix(samples)
        fake = worker.FakeEngine(chunk, hop, batch)
        one = worker.Pass(["vocals", "drums"], chunk, hop, frames, batch, lambda name, shape: np.empty(shape, dtype=np.float32))
        infer = lambda chunks: fake.infer(0, None, chunks)
        expected = inference.overlap_inference(np.asarray(mix[0:frames]), infer, ["vocals", "drums"], chunk, hop, batch=batch)
        steps = 0
        while not one.complete:
            if steps in seeks:
                one.seek(seeks[steps])
            indices = one.next_chunks(batch)
            self.assertTrue(indices)
            # Nothing is called final before every chunk over it is in, and nothing final changes afterwards.
            finals = {(a, b): one.estimate("vocals", a, b).copy() for a, b in ((p * 4096, min(frames, p * 4096 + 4096)) for p in range(-(-frames // 4096)))
                      if one.final(a, b - 1)}
            one.add(indices, mix, infer)
            for (a, b), before in finals.items():
                self.assertTrue(np.array_equal(before, one.estimate("vocals", a, b)))
            steps += 1
        self.assertTrue(one.final(0, frames - 1))
        for name in ("vocals", "drums"):
            self.assertTrue(np.array_equal(one.estimate(name, 0, frames), expected[name]), name)
        return steps

    def test_in_order_equals_offline(self):
        self.check(100_000, 22050, 11025, 3, {})

    def test_after_jumps_equals_offline(self):
        self.check(180_000, 22050, 11025, 2, {0: 150_000, 2: 20_000, 3: 179_999})

    def test_hop_that_does_not_divide_the_chunk(self):
        self.check(90_001, 30000, 11000, 4, {1: 70_000})

    def test_track_shorter_than_a_chunk(self):
        self.assertEqual(self.check(9_000, 22050, 11025, 3, {}), 1)

    def test_seek_starts_with_the_first_chunk_over_the_frame(self):
        one = worker.Pass(["vocals"], 20000, 10000, 100_000, 2, lambda name, shape: np.empty(shape, dtype=np.float32))
        def take(limit):
            indices = one.next_chunks(limit)
            one.done[indices] = True   # as add() marks them
            return indices
        one.seek(45_000)   # chunks 3 (30000..49999) and 4 (40000..59999) cover it
        self.assertEqual(take(2), [3, 4])
        self.assertEqual(take(2), [5, 6])
        one.seek(0)
        self.assertEqual(take(3), [0, 1, 2])
        self.assertEqual(take(8), [7, 8, 9])   # what is left, in playing order
        self.assertTrue(one.complete and take(8) == [])


@unittest.skipIf(np is None, "numpy and soundfile are needed")
class PageFiles(unittest.TestCase):
    def run_worker(self, folder, requests, frames=200_000, delay=0.0, until=("done",)):
        """Sends the requests, keeps the worker's input open until every open track has ended with one of the
        `until` events (end of input is the worker's cue to quit), and returns the track and the events."""
        samples = noise(frames)
        write_wav(folder / "track.wav", samples)
        events, ended = [], threading.Event()
        opened = sum(request.get("op") == "open" for request in requests)

        def emit(event):
            events.append(event)
            if sum(one["event"] in until for one in events) >= opened:
                ended.set()

        def lines():
            for request in requests:
                if request.get("op") == "open":
                    request = {**request, "input": str(folder / "track.wav"), "out": str(folder / request.get("out", "out"))}
                yield json.dumps(request) + "\n"
            self.assertTrue(ended.wait(60), "the worker did not get there")

        worker.serve(worker.FakeEngine(delay=delay), emit, lines())
        return samples, events

    def test_files_are_whole_and_add_up(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            samples, events = self.run_worker(folder, [{"op": "open", "id": 7, "frame": 0}])
            names = [event["event"] for event in events]
            self.assertEqual(names[0], "ready")
            opened = next(event for event in events if event["event"] == "opened")
            pages = -(-len(samples) // 32768)
            self.assertEqual((opened["frames"], opened["pages"], opened["codec"], opened["sample_rate"]), (len(samples), pages, 4, 44100))
            # The full mix is announced whole before any single.
            order = [(event["role"], page) for event in events if event["event"] == "pages" for page in event["pages"]]
            self.assertEqual(order[:pages], [(3, page) for page in range(pages)])
            self.assertEqual(names[-1], "done")
            self.assertEqual(sorted(order[pages:]), sorted((role, page) for role in range(3) for page in range(pages)))
            files = [pages_of(folder / "out" / name) for name in worker.FILES]
            raw = samples.tobytes()
            total = np.zeros_like(samples, dtype=np.int32)
            for role, file in enumerate(files):
                pcm = b"".join(page for page, _sha, _offset in file)
                self.assertEqual(len(pcm), len(raw))
                for index, (page, sha, _offset) in enumerate(file):
                    self.assertEqual(hashlib.sha256(page).digest(), sha, (role, index))
                if role == 3:
                    self.assertEqual(pcm, raw, "the full mix is the track itself")
                else:
                    total += np.frombuffer(pcm, dtype="<i2").reshape(-1, 2)
            self.assertTrue(np.array_equal(total, samples.astype(np.int32)), "the three singles add up to the track, sample for sample")
            # The singles are what the offline overlap-add of the same separator gives.
            fake = worker.FakeEngine()
            offline = inference.overlap_inference(samples.astype(np.float32) / np.float32(32768), lambda chunks: fake.infer(0, None, chunks),
                                                  ["vocals", "drums"], 22050, 11025, batch=3)
            vocal = np.frombuffer(b"".join(page for page, _s, _o in files[2]), dtype="<i2").reshape(-1, 2)
            self.assertTrue(np.array_equal(vocal, np.clip(np.rint(offline["vocals"] * 32768.0), -32768, 32767).astype("<i2")))
            self.assertFalse(list((folder / "out").glob(".work-*")), "work files are gone")

    def test_a_jump_is_served_first(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            frames = 600_000   # 19 pages
            _samples, events = self.run_worker(folder, [{"op": "open", "id": 1, "frame": 450_000}], frames=frames)
            singles = [page for event in events if event["event"] == "pages" and event["role"] == 0 for page in event["pages"]]
            self.assertEqual(sorted(singles), list(range(19)))
            self.assertGreaterEqual(singles[0], 13, "work begins where the deck is")
            self.assertLess(singles.index(13), singles.index(0))
            offsets = [offset for _page, _sha, offset in pages_of(folder / "out" / worker.FILES[0])]
            self.assertLess(offsets[13], offsets[0], "pages lie in the file in the order they were made")

    def test_two_tracks_take_turns_and_a_closed_one_leaves_nothing(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            requests = [{"op": "open", "id": 1, "out": "a", "frame": 0}, {"op": "open", "id": 2, "out": "b", "frame": 0}]
            _samples, events = self.run_worker(folder, requests, frames=400_000)
            done = [event["id"] for event in events if event["event"] == "done"]
            self.assertEqual(sorted(done), [1, 2])
            turns = [event["id"] for event in events if event["event"] == "pages" and event["role"] == 0]
            self.assertIn(2, turns[:turns.index(1) + 3] + turns[:4], "the second track is not kept waiting for the first to end")
            self.assertEqual([page for page, _s, _o in pages_of(folder / "a" / worker.FILES[1])],
                             [page for page, _s, _o in pages_of(folder / "b" / worker.FILES[1])])
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            _samples, events = self.run_worker(folder, [{"op": "open", "id": 1, "frame": 0}, {"op": "close", "id": 1}], frames=400_000,
                                               until=("closed",))
            self.assertIn("closed", [event["event"] for event in events])
            self.assertNotIn("done", [event["event"] for event in events])
            self.assertEqual([path.name for path in (folder / "out").iterdir()], [], "a track closed before its end leaves no file")

    def test_bad_input_is_reported_and_the_worker_goes_on(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            (folder / "broken.wav").write_bytes(b"not a wave file")
            events = []
            lines = [json.dumps({"op": "open", "id": 5, "input": str(folder / "broken.wav"), "out": str(folder / "x")}) + "\n",
                     "this is not json\n", json.dumps({"op": "seek", "id": 99, "frame": 3}) + "\n", json.dumps({"op": "quit"}) + "\n"]
            worker.serve(worker.FakeEngine(), events.append, iter(lines))
            failed = [event for event in events if event["event"] == "failed"]
            self.assertEqual([event["id"] for event in failed], [5, None])


if __name__ == "__main__":
    unittest.main()
