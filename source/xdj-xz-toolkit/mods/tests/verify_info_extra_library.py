"""INFO of DECK 3 and 4 shows what the stick's library holds (COMMENT, album, genre, label, file, rating), as DECK 1 and 2's.

Runs the runtime's own fill_extra_info() and extra_library_slot(), taken from shell_runtime.c, over a real export read by
shell_library.c. The player's snapshot has none of those fields: without the library lookup the page says "--". Broken copies
must fail: no lookup, no check that the stick in the slot is still the one the deck was loaded from, and a link that opens
the browsed stick instead.

  python tests/verify_info_extra_library.py [--cc gcc]"""
import argparse, subprocess, sys, tempfile
from pathlib import Path
root = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(root / 'pdb'), str(root / 'shell')]
from make_fixture import make  # noqa: E402
from shell_sources import SHELL_SOURCES  # noqa: E402
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--cc', default='gcc')
args = parser.parse_args()
source = (root / 'shell_runtime.c').read_text(encoding='utf-8')


def function(name):
    at = source.index('\nstatic ' + name) + 1
    return source[at:source.index('\n}\n', at) + 3]


CODE = ''.join(map(function, ('int extra_library_slot(int i) {', 'void fill_extra_info(void) {', 'int info_library_slot(int deck) {')))
TEST = r'''
#include "shell_runtime.h"
#include "shell_library.h"
#include "shell_media.h"
#include "shell/shell_info.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct xz_shell_info_model info_model;
static struct xz_shell_model model;
static struct xz_extra_decks extra;
static struct { struct xz_shlib *lib; uint64_t generation; } usb[XZ_SHMEDIA_SLOTS];
static int slot_physical(int slot) { return slot == 1; }
static int browse_source;
static struct loaded { int id; } loaded[2];
static int deck_library_slot(int deck, const struct loaded *l) { return l == &loaded[deck] ? 4 + deck : -9; }
CODE
#define KNOWN(f) (t->known & XZ_SHELL_KNOWN(XZ_SHELL_I_##f))
int main(int argc, char **argv) {
 assert(argc == 2);
 struct xz_shlib *lib = NULL;
 assert(!xz_shlib_open(argv[1], 1u << 20, &lib) && lib);
 model.deck_count = XZ_SHELL_DECKS; model.capabilities = XZ_SHELL_CAP_BROWSE; extra.route_up = 1;
 usb[1].lib = lib; usb[1].generation = 7;
 for (int i = 0; i < XZ_EXTRA_DECKS; i++) {
  struct xz_shell_deck *d = &model.deck[XZ_SHELL_NATIVE_DECKS + i];
  d->loaded = 1; d->title = "as the player says"; d->known = XZ_SHELL_KNOWN(XZ_SHELL_F_LOADED) | XZ_SHELL_KNOWN(XZ_SHELL_F_TITLE);
  extra.deck[i].loaded = 1; extra.deck[i].source = 2; extra.deck[i].track_id = 101; extra.deck[i].timeline.media_generation = 7;
 }
 fill_extra_info();
 for (int i = 0; i < XZ_EXTRA_DECKS; i++) {
  const struct xz_shell_info_track *t = &info_model.deck[XZ_SHELL_NATIVE_DECKS + i];
  assert(t->loaded && KNOWN(COMMENT) && !strcmp(t->comment, "Warm up, no vocals"));
  assert(KNOWN(ALBUM) && !strcmp(t->album, "First Album") && KNOWN(ARTIST) && !strcmp(t->artist, "Night Artist"));
  assert(KNOWN(RATING) && !t->rating_writable && t->source == XZ_SHELL_SRC_USB2 && t->links);
  assert(!strcmp(t->title, "as the player says"));
 }
 /* A link opens the stick of its deck's track, whichever one BROWSE shows. */
 assert(info_library_slot(2) == 1 && info_library_slot(3) == 1 && info_library_slot(-1) == 0 && info_library_slot(0) == 4 && info_library_slot(1) == 5);
 usb[1].generation = 8; assert(info_library_slot(2) == -1); usb[1].generation = 7;
 /* Another stick in the slot, no list to open, an unknown track, an empty deck, the route gone. */
 struct xz_shell_info_track *t = &info_model.deck[2];
 usb[1].generation = 8; fill_extra_info(); assert(t->loaded && !KNOWN(COMMENT) && !t->comment && !t->links); usb[1].generation = 7;
 model.capabilities = 0; fill_extra_info(); assert(KNOWN(COMMENT) && !t->links); model.capabilities = XZ_SHELL_CAP_BROWSE;
 extra.deck[0].track_id = 9999; fill_extra_info(); assert(t->loaded && !KNOWN(COMMENT)); extra.deck[0].track_id = 101;
 extra.deck[0].source = 0; fill_extra_info(); assert(!KNOWN(COMMENT)); extra.deck[0].source = 2;
 model.deck[2].loaded = 0; extra.deck[0].loaded = 0; fill_extra_info(); assert(!t->loaded && !KNOWN(COMMENT) && !KNOWN(TITLE));
 model.deck_count = 2; fill_extra_info(); assert(!info_model.deck[3].known);
 xz_shlib_free(lib);
 puts("PASS INFO of DECK 3/4: COMMENT and the other library fields, only from the stick the deck was loaded from");
 return 0;
}
'''
UNITS = ['shell_library.c', 'usb_folders.c', 'usb_file_info.c', 'shell_playlists.c', 'pdb/pdb.c', 'onelib/onelib.c', 'onelib/onelib_crypto.c',
         *('shell/' + name for name in SHELL_SOURCES)]
with tempfile.TemporaryDirectory(prefix='xz-info-extra-') as folder:
    folder = Path(folder)
    (folder / 'export.pdb').write_bytes(make())
    flags = [args.cc, '-std=gnu11', '-O1', '-g', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-Wno-format-truncation',
             '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I' + str(root)]
    jobs = [subprocess.Popen(flags + ['-c', str(root / u), '-o', str(folder / f'{i}.o')]) for i, u in enumerate(UNITS)]
    assert not any([job.wait() for job in jobs])

    def run(name, code):
        (folder / (name + '.c')).write_text(TEST.replace('CODE\n', code, 1))
        subprocess.run(flags + [str(folder / (name + '.c')), *(str(folder / f'{i}.o') for i in range(len(UNITS))), '-lm', '-pthread', '-o',
                                str(folder / name)], check=True)
        return subprocess.run([str(folder / name), str(folder / 'export.pdb')], capture_output=True, text=True)

    good = run('good', CODE)
    print(good.stdout.strip())
    if good.returncode:
        raise SystemExit(good.stderr)
    for name, old, new in (('no-lookup', '  xz_shell_info_library(t,&row);', '  (void)row;'),
                           ('other-stick', 'extra.deck[i].timeline.media_generation==usb[slot].generation', '1'),
                           ('browsed-stick', ':extra_library_slot(deck-XZ_SHELL_NATIVE_DECKS)', ':browse_source')):
        assert CODE.count(old) == 1, name
        if run(name, CODE.replace(old, new)).returncode == 0:
            raise SystemExit('the broken copy "' + name + '" passed')
    print('PASS all three broken copies fail')
