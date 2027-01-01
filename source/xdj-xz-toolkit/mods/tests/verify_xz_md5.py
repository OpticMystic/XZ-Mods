"""The in-process MD5 (xz_md5.c) and the runtime's check of the running application that uses it: the C test
and a comparison with Python's hashlib on random files, with sanitizers, and again on ARM32 under qemu when a
cross compiler is there. known_application() is compiled as it stands in runtime.c, with readlink and the file
hash replaced."""
from pathlib import Path
import hashlib
import random
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
KNOWN = ('627f39fbabb0b47f2d45f4aeac7e5899', '6a7ccb454e52afa26a73f3380706c9ca')
HARNESS = r'''
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char *link_target, *file_digest;
static unsigned hashed;
static ssize_t test_readlink(const char *path, char *out, size_t size) {
    assert(!strcmp(path, "/proc/self/exe"));
    if (!link_target) return -1;
    size_t length = strlen(link_target);
    if (length > size) length = size;
    memcpy(out, link_target, length);
    return (ssize_t)length;
}
static int test_md5_file(const char *path, char hex[33]) {
    assert(!strcmp(path, "/proc/self/exe"));
    hashed++;
    hex[0] = 0;
    if (!file_digest) return 0;
    strcpy(hex, file_digest);
    return 1;
}
#define readlink test_readlink
#define xz_md5_file test_md5_file
@KNOWN_APPLICATION@
int main(void) {
    link_target = "/root/pdj/rbp";
    file_digest = "@FIRST@"; assert(known_application() == 1);
    file_digest = "@SECOND@"; assert(known_application() == 1);
    /* Any other digest, including one that differs in its last digit only. */
    char close_to[33];
    strcpy(close_to, "@SECOND@"); close_to[31] ^= 1;
    file_digest = close_to; assert(!known_application());
    file_digest = "d41d8cd98f00b204e9800998ecf8427e"; assert(!known_application());
    file_digest = NULL; assert(!known_application());
    assert(hashed == 5);
    /* Another program is refused before its file is read. */
    file_digest = "@FIRST@";
    link_target = "/bin/busybox"; assert(!known_application());
    link_target = "/root/pdj/rbp (deleted)"; assert(!known_application());
    link_target = NULL; assert(!known_application());
    char too_long[400];
    memset(too_long, 'a', sizeof(too_long) - 1); too_long[sizeof(too_long) - 1] = 0;
    link_target = too_long; assert(!known_application());
    assert(hashed == 5);
    puts("PASS known_application: both verified builds accepted, everything else refused");
    return 0;
}
'''


def check(label, compiler, flags, runner, work):
    common = [compiler, '-std=c11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', *flags]
    test = work / f'test-xz-md5-{label}'
    subprocess.run(common + [str(ROOT / 'tests/test_xz_md5.c'), '-o', str(test)], check=True)
    subprocess.run([*runner, str(test)], check=True)

    source = (ROOT / 'runtime.c').read_text(encoding='utf-8')
    function = source[source.index('static int known_application('):source.index('int xz_hook_slot(')]
    assert not re.search(r'\b(popen|system|fork)\s*\(', re.sub(r'/\*.*?\*/', '', source, flags=re.S)), 'runtime.c starts a process through the C library'
    harness = work / f'known-{label}.c'
    harness.write_text(HARNESS.replace('@KNOWN_APPLICATION@', function)
                       .replace('@FIRST@', KNOWN[0]).replace('@SECOND@', KNOWN[1]), encoding='utf-8')
    binary = work / f'known-{label}'
    subprocess.run(common + [str(harness), '-o', str(binary)], check=True)
    subprocess.run([*runner, str(binary)], check=True)

    rng = random.Random(1321)
    sizes = [*range(0, 200), *(rng.randrange(200, 200000) for _ in range(40)), 6 * 1024 * 1024 + 13]
    sample = work / f'sample-{label}'
    for size in sizes:
        data = rng.getrandbits(8 * size).to_bytes(size, 'little') if size else b''
        sample.write_bytes(data)
        got = subprocess.run([*runner, str(test), str(sample)], check=True, capture_output=True, text=True).stdout.strip()
        assert got == hashlib.md5(data).hexdigest(), f'{label}: {size} bytes: {got}'
    print(f'PASS {label}: {len(sizes)} random files agree with hashlib')


with tempfile.TemporaryDirectory(prefix='xz-md5-') as temporary:
    work = Path(temporary)
    check('host', 'gcc', ['-fsanitize=address,undefined', '-fno-sanitize-recover=all'], [], work)
    if shutil.which('arm-linux-gnueabi-gcc') and shutil.which('qemu-arm'):
        check('arm', 'arm-linux-gnueabi-gcc', ['-march=armv7-a'], ['qemu-arm', '-L', '/usr/arm-linux-gnueabi'], work)
    else:
        print('ARM32 pass not run: no arm-linux-gnueabi-gcc with qemu-arm')
