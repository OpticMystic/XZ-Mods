"""tools/fat_test_image.py: the image is FAT32 as a kernel reads it and has the stretches asked for.

  python -m unittest tools/test_fat_test_image.py"""
import os, struct, sys, unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fat_test_image as t


class Image(unittest.TestCase):
    def test_shape(self):
        prefix, size, f = t.build([3, 5, 7], hint=1000)
        sector, per, reserved, fats = struct.unpack_from('<HBHB', prefix, 11)
        self.assertEqual((sector, per, reserved, fats, prefix[510:512]), (512, 8, 32, 1, b'\x55\xaa'))
        total, fat_sectors = struct.unpack_from('<I', prefix, 32)[0], struct.unpack_from('<I', prefix, 36)[0]
        self.assertEqual(struct.unpack_from('<IH', prefix, 44), (2, 1))                      # the root folder's cluster, FSINFO's sector
        clusters = (total - reserved - fat_sectors) // per
        self.assertEqual(clusters, f['clusters'])
        self.assertGreaterEqual(clusters, 65525)                                             # FAT32 to every reader
        self.assertGreaterEqual(fat_sectors * 512 // 4, clusters + 2)
        self.assertEqual(size, total * 512)
        self.assertEqual(len(prefix), (reserved + fat_sectors + per) * 512)                  # up to and with the root folder
        info = prefix[512:1024]
        self.assertEqual(struct.unpack_from('<I', info, 0)[0], 0x41615252)
        self.assertEqual(struct.unpack_from('<III', info, 484), (0x61417272, f['free'], 1000))
        entry = lambda c: struct.unpack_from('<I', prefix, reserved * 512 + c * 4)[0] & 0x0FFFFFFF
        free = [c for c in range(2, clusters + 2) if entry(c) == 0]
        # 3, 5 and 7 table sectors of used clusters after the hint's entry, a free cluster after each, one used, then the room.
        self.assertEqual(f['singles'], [1001 + 3 * 128, 1001 + 3 * 128 + 1 + 5 * 128, 1001 + 3 * 128 + 1 + 5 * 128 + 1 + 7 * 128])
        self.assertEqual(free[:3], f['singles'])
        self.assertEqual(free[3], f['singles'][2] + 2)
        self.assertEqual(free[3:], list(range(f['room'], clusters + 2)))
        self.assertEqual(len(free), f['free'])
        self.assertGreaterEqual(clusters + 2 - f['room'], f['need'])                         # three hours and to spare
        self.assertEqual(f['need'], -(-1905120000 // 4096))
        self.assertEqual(entry(2), 0x0FFFFFFF)                                               # the root folder: one cluster
        root = prefix[(reserved + fat_sectors) * 512:]
        self.assertEqual((root[0:11], root[11], root[12], root[32]), (b'AUTOEXECBIN', 0x20, 0x18, 0))

    def test_default_is_the_drive_it_was_found_on(self):
        prefix, size, f = t.build([1827, 3966, 23260])
        self.assertEqual([(f['singles'][0] - 1001) // 128, (f['singles'][1] - f['singles'][0] - 1) // 128, (f['singles'][2] - f['singles'][1] - 1) // 128], [1827, 3966, 23260])
        self.assertLess(len(prefix), 20 << 20)

    def test_room_at_the_hint(self):
        prefix, size, f = t.build([30000], hint=1000, room_first=623)   # the second fault: two minutes of room, then a long stretch
        entry = lambda c: struct.unpack_from('<I', prefix, 32 * 512 + c * 4)[0] & 0x0FFFFFFF
        self.assertEqual([entry(c) for c in (1000, 1001, 1623, 1624)], [0x0FFFFFFF, 0, 0, 0x0FFFFFFF])
        self.assertEqual(f['singles'], [1001 + 623 + 30000 * 128])
        self.assertEqual(struct.unpack_from('<I', prefix, 512 + 488)[0], f['free'])
        self.assertEqual(f['free'], 623 + 1 + f['clusters'] + 2 - f['room'])


if __name__ == '__main__':
    unittest.main()
