"""Build original loading artwork only; no manufacturer image pack is shipped.

    python mods/ui/build_branding_assets.py <xdj-xz-toolkit> <output folder>

Writes splash.rgb565 (image 1446, the start-up screen) and logo.rgb565 (image 1487, the stock player's
empty-deck logo), both drawn from the vector mark by build_logo.py, plus apply.sh and MD5SUMS. The
folder is the runtime bundle's branding/ folder; the loader patches the two images into the player's
image pack in RAM at start-up."""
from pathlib import Path
import hashlib
import sys


def build(source: Path, output: Path):
    sys.path.insert(0, str(source / 'mods/ui'))
    from build_logo import banner_image, load, pack_rgb565, splash_image
    output.mkdir(parents=True, exist_ok=True)
    layers = load()
    for name, image in [('splash.rgb565', splash_image(layers)), ('logo.rgb565', banner_image(layers))]:
        (output/name).write_bytes(pack_rgb565(image))
    (output/'apply.sh').write_text('''#!/bin/sh
set -eu
pack="$1"
assets=$(dirname "$0")
tmp="$pack.patch.$$"
trap 'rm -f "$tmp" "$tmp.blk"' 0
size_of() { ls -lndL "$1" | awk 'NR==1{print $5}'; }
[ "$(size_of "$pack")" -eq 17666908 ]
[ "$(dd if="$pack" bs=69608 count=1 2>/dev/null | md5sum | cut -d ' ' -f 1)" = 1160eaec6cbb0e6e13ea22232a4b2edf ]
[ "$(size_of "$assets/splash.rgb565")" -eq 768000 ]
[ "$(size_of "$assets/logo.rgb565")" -eq 103040 ]
patch_at() {
    src="$1"
    len="$2"
    blk="$3"
    rem="$4"
    dd if="$pack" of="$tmp.blk" bs=65536 skip="$blk" count=1 2>/dev/null
    dd if="$tmp.blk" of="$tmp" bs="$rem" count=1 2>/dev/null
    cat "$src" >> "$tmp"
    [ "$(size_of "$tmp")" -eq $((rem + len)) ]
    dd if="$tmp" of="$pack" bs=65536 seek="$blk" conv=notrunc 2>/dev/null
}
# splash.rgb565: offset 12330920 = 188 * 65536 + 10152
patch_at "$assets/splash.rgb565" 768000 188 10152
# logo.rgb565: offset 14233384 = 217 * 65536 + 12072
patch_at "$assets/logo.rgb565" 103040 217 12072
[ "$(size_of "$pack")" -eq 17666908 ]
''',encoding='ascii',newline='\n')
    names=['splash.rgb565','logo.rgb565','apply.sh']
    (output/'MD5SUMS').write_text(''.join(hashlib.md5((output/n).read_bytes()).hexdigest()+'  '+n+'\n' for n in names),encoding='ascii',newline='\n')

if __name__=='__main__':
    build(Path(sys.argv[1]).resolve(),Path(sys.argv[2]).resolve())
