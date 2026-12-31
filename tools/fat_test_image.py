"""A FAT32 image for trying mods/stick_first.c on a unit without a drive from a computer. It writes OUT and nothing else.

  python tools/fat_test_image.py OUT [--stretches 1827 3966 23260]

The image has the shape of the drive the fault was found on: FSINFO's hint, then stretches of used clusters of so many
table sectors, one free cluster after each, and after the last one room for more than three hours of MASTER REC. Its
root folder holds an empty autoexec.bin, which makes it a stick of ours to stick_first.c. Only the part up to the root
folder is written (17 MiB with the default stretches); the data after it is a hole, made on the unit.

On the unit, as root, with the file in memory (/dev/shm), no stick involved; SIZE is printed by this tool:
  dd if=/dev/zero of=/dev/shm/first.img bs=1 count=0 seek=SIZE conv=notrunc
  mkdir -p /media/usb9/loop0 && losetup /dev/loop0 /dev/shm/first.img
  mount -t vfat -o flush,rw,dmask=000,fmask=000,shortname=mixed,utf8,noatime,usefree /dev/loop0 /media/usb9/loop0
Within a second or two the log has the line "STICK loop0 first write: ...": where the room is, how many clusters were
taken, and how many reads of the device the kernel needed for them (few: it searched in its cache; about as many as
the first stretch has sectors: it read the table again). Afterwards: umount /media/usb9/loop0; losetup -d /dev/loop0;
rm /dev/shm/first.img. A second mount of the same file shows the hint where the room is: "nothing to do".
"""
import argparse, struct

SECTOR, PER_CLUSTER, RESERVED = 512, 8, 32
RECORDING = 1905120000  # three hours of MASTER REC, as stick_first.c counts them


def build(stretches, hint=1000):
    """(the bytes up to and with the root folder's cluster, the image's whole size, {what: number})."""
    cluster = SECTOR * PER_CLUSTER
    per_sector = SECTOR // 4
    need = -(-RECORDING // cluster)
    singles, at = [], hint + 1
    for sectors in stretches:
        at += sectors * per_sector
        singles.append(at)
        at += 1
    room = at + 1                      # one used entry, as on that drive, then the room
    clusters = room + need + need // 2 - 2
    fat_sectors = -(-(clusters + 2) * 4 // SECTOR)
    table = bytearray(b'\xff\xff\xff\x0f' * (clusters + 2))
    table[0:8] = struct.pack('<II', 0x0FFFFFF8, 0x0FFFFFFF)
    for c in singles:
        table[c * 4:c * 4 + 4] = bytes(4)
    table[room * 4:] = bytes((clusters + 2 - room) * 4)
    free = len(singles) + clusters + 2 - room
    boot = bytearray(SECTOR)
    boot[0:3] = b'\xeb\x58\x90'
    boot[3:11] = b'XZTEST  '
    struct.pack_into('<HBHB', boot, 11, SECTOR, PER_CLUSTER, RESERVED, 1)
    boot[21] = 0xF8
    struct.pack_into('<I', boot, 32, RESERVED + fat_sectors + clusters * PER_CLUSTER)
    struct.pack_into('<IHHIH', boot, 36, fat_sectors, 0, 0, 2, 1)
    boot[66] = 0x29
    boot[71:82] = b'XZ FIRST   '
    boot[82:90] = b'FAT32   '
    boot[510:512] = b'\x55\xaa'
    info = bytearray(SECTOR)
    struct.pack_into('<I', info, 0, 0x41615252)
    struct.pack_into('<III', info, 484, 0x61417272, free, hint)
    info[510:512] = b'\x55\xaa'
    root = bytearray(cluster)
    root[0:11] = b'AUTOEXECBIN'
    root[11] = 0x20
    root[12] = 0x18                    # base and extension in lower case: autoexec.bin, one entry
    prefix = bytes(boot + info) + bytes((RESERVED - 2) * SECTOR) + bytes(table).ljust(fat_sectors * SECTOR, b'\0') + bytes(root)
    size = (RESERVED + fat_sectors + clusters * PER_CLUSTER) * SECTOR
    return prefix, size, {'clusters': clusters, 'cluster': cluster, 'need': need, 'hint': hint, 'singles': singles, 'room': room, 'free': free,
                          'fat_sectors': fat_sectors}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('out')
    parser.add_argument('--stretches', nargs='+', type=int, default=[1827, 3966, 23260])
    args = parser.parse_args(argv)
    prefix, size, facts = build(args.stretches)
    with open(args.out, 'wb') as f:
        f.write(prefix)
    print('%s: %d bytes written; SIZE=%d' % (args.out, len(prefix), size))
    print('%d clusters of %d KiB; the search begins at %d; single free clusters at %s; room from %d on; expect "begins at %d, %d table sectors ... past %d free clusters ... %d of %d clusters taken"' % (
        facts['clusters'], facts['cluster'] // 1024, facts['hint'] + 1, facts['singles'], facts['room'], facts['singles'][-1],
        facts['singles'][-1] // 128 - (facts['hint'] + 1) // 128 + 1, len(facts['singles']) - 1, len(facts['singles']), len(facts['singles'])))


if __name__ == '__main__':
    main()
