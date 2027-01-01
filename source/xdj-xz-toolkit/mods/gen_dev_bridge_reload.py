#!/usr/bin/env python3
"""Writes dev_bridge_reload.h: dev_bridge_reload.sh.in as a C string, with the loader's own functions for the stick
notices and the Pro DJ Link registry taken from vendor/tools/xz_runtime/orchestrator.sh.

Usage: python gen_dev_bridge_reload.py [--check]   (--check: exit 1 when the header is not what this would write)
"""
import pathlib
import re
import sys

MODS = pathlib.Path(__file__).resolve().parent
LOADER = MODS.parent / 'vendor/tools/xz_runtime/orchestrator.sh'
BLOCKS = ('USB_COLDPLUG', 'EDB_REGISTRY')


def script():
    loader = LOADER.read_text(encoding='utf-8').replace('\r\n', '\n')
    blocks = []
    for name in BLOCKS:
        found = re.findall(rf'^# {name}_BEGIN\n(.*?)^# {name}_END\n', loader, re.M | re.S)
        if len(found) != 1:
            raise SystemExit(f'the loader has {len(found)} {name} blocks, not one')
        blocks.append(found[0])
    text = (MODS / 'dev_bridge_reload.sh.in').read_text(encoding='utf-8').replace('\r\n', '\n')
    text = text.replace('@LOADER_FUNCTIONS@\n', ''.join(blocks))
    # Whole comment lines only: the reasons stay in the sources, the player's library stays small.
    return ''.join(line + '\n' for line in text.split('\n') if line.strip() and not re.match(r'\s*#', line))


def header():
    lines = ['/* SPDX-License-Identifier: MIT */', '/* Written by gen_dev_bridge_reload.py from dev_bridge_reload.sh.in and the loader. Do not edit. */',
             'static const char xz_dev_reload_script[] =']
    for line in script().splitlines():
        if not line.isascii():
            raise SystemExit('not ASCII: ' + line)
        lines.append('    "' + line.replace('\\', '\\\\').replace('"', '\\"').replace('?', '\\?') + '\\n"')
    return '\n'.join(lines) + ';\n'


if __name__ == '__main__':
    target = MODS / 'dev_bridge_reload.h'
    if '--check' in sys.argv:
        if not target.is_file() or target.read_text(encoding='utf-8') != header():
            sys.exit('dev_bridge_reload.h is stale: run python gen_dev_bridge_reload.py')
    else:
        target.write_text(header(), encoding='utf-8', newline='\n')
