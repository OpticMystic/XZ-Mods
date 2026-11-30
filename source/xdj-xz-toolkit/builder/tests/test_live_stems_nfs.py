"""The live stems NFS client's copy: a handle the XZ declares stale in the middle of a copy is looked up again and the
copy goes on where it was (seen on the unit, 2026-11-25: NFS status 70 at 93 % of a track)."""
import io
import time
import unittest

from builder import live_stems_nfs as nfs


class FakeMedia(nfs.Media):
    def __init__(self, data: bytes, stale_at: list[int]):
        # No sockets: only fetch() and its read()/check() are exercised.
        self.data, self.stale_at, self.pace, self.bytes = data, list(stale_at), 0.0, 0
        self.handles, self.reads, self.recoveries = 0, [], 0

    def check(self):
        pass

    def read(self, handle, offset, count=nfs.READ_BYTES):
        self.reads.append((handle, offset))
        if self.stale_at and offset >= self.stale_at[0] and handle == b"h%d" % self.handles:
            self.stale_at.pop(0)
            raise nfs.NfsError("read: the player answered 70", nfs.NFSERR_STALE)
        return self.data[offset:offset + count]

    def renew(self):
        self.handles += 1
        return b"h%d" % self.handles


class FetchTest(unittest.TestCase):
    def test_stale_handle_resumes_at_the_same_offset(self):
        data = bytes(range(256)) * 400   # 102,400 bytes, 13 reads
        media = FakeMedia(data, stale_at=[50000, 90000])
        out = io.BytesIO()
        done = media.fetch(b"h0", len(data), out, 1 << 30, refresh=media.renew)
        self.assertEqual(done, len(data))
        self.assertEqual(out.getvalue(), data)
        self.assertEqual(media.handles, 2)
        offsets = [offset for _handle, offset in media.reads]
        self.assertEqual(sorted(set(offsets)), list(range(0, len(data), nfs.READ_BYTES)))

    def test_many_stale_handles_with_progress_in_between_resume(self):
        data = bytes(range(256)) * 400
        media = FakeMedia(data, stale_at=list(range(8192, len(data), 8192)))   # stale before every read but the first
        out = io.BytesIO()
        self.assertEqual(media.fetch(b"h0", len(data), out, 1 << 30, refresh=media.renew), len(data))
        self.assertEqual(out.getvalue(), data)
        self.assertGreater(media.handles, 3)

    def test_a_lookup_that_fails_after_a_stale_handle_is_tried_again(self):
        data = bytes(range(256)) * 100
        media = FakeMedia(data, stale_at=[8192])
        misses = [2]

        def renew():
            if misses[0]:
                misses[0] -= 1
                raise FileNotFoundError("track")
            return media.renew()
        out = io.BytesIO()
        self.assertEqual(media.fetch(b"h0", len(data), out, 1 << 30, refresh=renew), len(data))
        self.assertEqual(out.getvalue(), data)

    def test_without_refresh_or_after_the_time_budget_the_error_stands(self):
        data = bytes(70000)
        with self.assertRaises(nfs.NfsError):
            FakeMedia(data, stale_at=[8192]).fetch(b"h0", len(data), io.BytesIO(), 1 << 30)
        media = FakeMedia(data, stale_at=[0, 0, 0, 0])
        media.read = lambda handle, offset, count=nfs.READ_BYTES: (_ for _ in ()).throw(nfs.NfsError("stale", nfs.NFSERR_STALE))
        started = time.monotonic()
        with self.assertRaises(nfs.NfsError):
            media.fetch(b"h0", len(data), io.BytesIO(), 1 << 30, refresh=media.renew, budget_s=1.0)
        took = time.monotonic() - started
        self.assertTrue(0.9 <= took <= 2.6, took)
        self.assertGreater(media.handles, 3, "no fixed count of tries: it kept going for its time")

    def test_a_refusal_that_is_not_passing_stands_at_once(self):
        data = bytes(70000)
        media = FakeMedia(data, stale_at=[])
        media.read = lambda handle, offset, count=nfs.READ_BYTES: (_ for _ in ()).throw(nfs.NfsError("io", 5))
        started = time.monotonic()
        with self.assertRaises(nfs.NfsError):
            media.fetch(b"h0", len(data), io.BytesIO(), 1 << 30, refresh=media.renew)
        self.assertLess(time.monotonic() - started, 0.5)
        self.assertEqual(media.handles, 0)

    def test_stale_at_every_read_still_finishes(self):
        data = bytes(range(256)) * 400
        media = FakeMedia(data, stale_at=[o for o in range(0, len(data), 8192) for _ in range(4)])   # four stale per offset
        out = io.BytesIO()
        self.assertEqual(media.fetch(b"h0", len(data), out, 1 << 30, refresh=media.renew), len(data))
        self.assertEqual(out.getvalue(), data)


if __name__ == "__main__":
    unittest.main()
