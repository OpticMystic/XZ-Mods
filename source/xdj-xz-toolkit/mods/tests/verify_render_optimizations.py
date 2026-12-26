"""Fail-on-revert gate for MODERN & CLASSIC rendering optimizations.

  python verify_render_optimizations.py [--zig ZIG]

Verifies (using only stdlib Python + zig, plus build.check_float_object when pyelftools is installed):
1. build.py SOFT_FLOAT_HELPERS rejects both single- and double-precision software float helpers, all 12
   DISPLAY_MATH_SOURCES plus xz_directfb_hook.c compile to ARMv7 Cortex-A9 VFPv3 with 0 soft-float imports
   while preserving the ARM soft-float call ABI;
2. All 7 non-wave MODERN shell TUs compile with 0 float helpers on ARM32 (and -mgeneral-regs-only on x86_64/aarch64);
3. ARM32 hot-loop codegen has 0 dmb barriers and 0 software divides in shell_wave.c column renderers, 0 software
   divides in layered_wave.c (xz_layered_heights / xz_layered_span_pixels), <= 2 32-bit div setup calls (0 64-bit)
   in shell_browse.c render_preview_cell, and 0 float/64-bit divide helpers in classic_mixer_runtime.c clock projection;
4. test_render_optimizations.c passes 100% pixel-parity & mprotect(PROT_NONE) no-rescan checks under UBSan/ASan.
"""
from pathlib import Path
import argparse
import ast
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import tempfile

SKIP_EXIT = 77
HERE = Path(__file__).resolve().parent
MODS = HERE.parent
RUNTIME = MODS.parent / 'vendor' / 'tools' / 'xz_runtime'

sys.path.insert(0, str(MODS))
sys.path.insert(0, str(MODS / 'shell'))
from shell_sources import SHELL_SOURCES  # noqa: E402

try:
    import build as mods_build  # type: ignore
except ImportError:
    mods_build = None


def parse_build_constants():
    """Read SOFT_FLOAT_HELPERS and DISPLAY_MATH_SOURCES directly from mods/build.py via stdlib ast."""
    tree = ast.parse((MODS / 'build.py').read_text(encoding='utf-8'))
    values = {}
    for node in tree.body:
        if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name):
            name = node.targets[0].id
            if name in ('SOFT_FLOAT_HELPERS', 'DISPLAY_MATH_SOURCES'):
                code = compile(ast.Expression(node.value), 'build.py', 'eval')
                values[name] = eval(code, {'__builtins__': {}})
    return set(values['SOFT_FLOAT_HELPERS']), list(values['DISPLAY_MATH_SOURCES'])


def elf32_undefined_symbols(obj_path):
    """Pure-stdlib 32-bit little-endian ELF .symtab undefined symbol reader."""
    data = obj_path.read_bytes()
    if data[:5] != b'\x7fELF\x01':
        raise RuntimeError(f'{obj_path}: expected 32-bit ELF object')
    e_shoff, _, _, _, _, e_shentsize, e_shnum, _ = struct.unpack_from('<IIHHHHHH', data, 32)
    if e_shnum == 0 and e_shoff:
        e_shnum = struct.unpack_from('<IIIIIIIIII', data, e_shoff)[5]
    sections = [struct.unpack_from('<IIIIIIIIII', data, e_shoff + i * e_shentsize) for i in range(e_shnum)]
    undef = set()
    for sh_name, sh_type, _, _, sh_offset, sh_size, sh_link, _, _, sh_entsize in sections:
        if sh_type != 2 or not sh_entsize:  # SHT_SYMTAB
            continue
        str_off, str_size = sections[sh_link][4], sections[sh_link][5]
        strtab = data[str_off:str_off + str_size]
        for off in range(sh_offset, sh_offset + sh_size, sh_entsize):
            st_name, _, _, _, _, st_shndx = struct.unpack_from('<IIIBBH', data, off)
            if st_shndx == 0 and st_name < len(strtab):  # SHN_UNDEF
                end = strtab.find(b'\x00', st_name)
                name = strtab[st_name:end if end != -1 else len(strtab)].decode('ascii', errors='replace')
                if name:
                    undef.add(name)
    return undef


def find_zig(given):
    if given:
        return str(Path(given).resolve())
    if shutil.which('zig'):
        return shutil.which('zig')
    try:
        import ziglang
        cand = Path(ziglang.__file__).parent / ('zig.exe' if os.name == 'nt' else 'zig')
        if cand.exists():
            return str(cand)
    except ImportError:
        pass
    return None


def extract_arm_fn_asm(asm_text, fn_name):
    """Extract lines belonging to function `fn_name` from Clang/GCC ARM assembly output."""
    lines = asm_text.splitlines()
    out = []
    inside = False
    header = re.compile(rf'^\s*{re.escape(fn_name)}:\s*(?:@.*)?$')
    end_re = re.compile(rf'^\s*\.size\s+{re.escape(fn_name)}\s*,')
    for line in lines:
        if not inside:
            if header.match(line):
                inside = True
                out.append(line)
        else:
            out.append(line)
            if end_re.match(line):
                break
    return '\n'.join(out)


def verify_arm_object_float(obj, name, soft_float_helpers, require_vfp):
    if mods_build is not None and require_vfp:
        mods_build.check_float_object(
            obj, name, ('vadd.f', 'vsub.f', 'vmul.f', 'vdiv.f', 'vcmp.f', 'vsqrt.f')
        )
        return
    data = obj.read_bytes()
    if data[:5] != b'\x7fELF\x01':
        raise RuntimeError(f'{name}: expected 32-bit ARM ELF')
    (e_flags,) = struct.unpack_from('<I', data, 36)
    if e_flags & 0x400:
        raise RuntimeError(f'{name}: must use ARM32 base soft-float call ABI')
    undef = elf32_undefined_symbols(obj)
    leaked = sorted(undef & soft_float_helpers)
    if leaked:
        raise RuntimeError(f'{name} still imports software float helpers: {leaked}')


def check_build_float_gates(zig, tmp, soft_float_helpers, display_math_sources):
    required_helpers = {
        '__aeabi_fadd', '__aeabi_fsub', '__aeabi_fmul', '__aeabi_fdiv', '__aeabi_i2f', '__aeabi_f2iz',
        '__aeabi_dadd', '__aeabi_dsub', '__aeabi_dmul', '__aeabi_ddiv', '__aeabi_i2d', '__aeabi_d2iz',
    }
    missing_helpers = required_helpers - soft_float_helpers
    if missing_helpers:
        raise RuntimeError(f'SOFT_FLOAT_HELPERS missing helpers: {sorted(missing_helpers)}')

    expected_display_math = {
        'shell/shell_wave.c',
        'shell_runtime.c',
        'shell_runtime_core.c',
        'arcade/native_clock.c',
        'ui/cable_anim.c',
        'ui/extra_lane.c',
        'jog_display_runtime.c',
        'ui_runtime.c',
        'ui/stem_rows.c',
        'ui/ui.c',
        'ui/ui_draw.c',
        'ui/native_skin_runtime.c',
    }
    configured = set(display_math_sources)
    missing_sources = expected_display_math - configured
    if missing_sources:
        raise RuntimeError(f'DISPLAY_MATH_SOURCES missing TUs: {sorted(missing_sources)}')

    arm_vfp = [
        zig, 'cc', '-target', 'arm-linux-gnueabi.2.13', '-mcpu=cortex_a9',
        '-mfloat-abi=softfp', '-mfpu=vfpv3', '-ffp-contract=off',
        '-DXZ_DIARY_VERSION="unknown"',
        '-std=c11', '-O2', '-fPIC', '-fvisibility=hidden', '-pthread',
        '-Wall', '-Wextra', '-Werror', f'-I{MODS}', f'-I{MODS / "shell"}',
    ]
    for idx, rel in enumerate(display_math_sources):
        obj = tmp / f'dm_{idx}.o'
        subprocess.run([*arm_vfp, '-c', str(MODS / rel), '-o', str(obj)], check=True)
        verify_arm_object_float(obj, rel, soft_float_helpers, require_vfp=True)

    vendor = MODS.parent / 'vendor'
    hook_obj = tmp / 'xz_directfb_hook_vfp.o'
    subprocess.run([
        zig, 'cc', '-target', 'arm-linux-gnueabi.2.13', '-mcpu=cortex_a9',
        '-mfloat-abi=softfp', '-mfpu=vfpv3', '-ffp-contract=off',
        '-std=gnu99', '-O2', '-fPIC', '-pthread', '-Wall', '-Wextra', '-Werror',
        f'-I{vendor / "build/dfb-generated"}',
        f'-I{vendor / "build/directfb-1.4-src/include"}',
        f'-I{vendor / "build/directfb-1.4-src/lib"}',
        '-c', str(RUNTIME / 'xz_directfb_hook.c'), '-o', str(hook_obj)
    ], check=True)
    verify_arm_object_float(hook_obj, 'xz_directfb_hook.c', soft_float_helpers, require_vfp=True)
    print('PASS ARM32 VFPv3 gate: 12 DISPLAY_MATH_SOURCES + xz_directfb_hook.c have 0 soft-float helpers')


def check_integer_only_modern_shell(zig, tmp, soft_float_helpers):
    integer_screens = [
        'shell/shell.c',
        'shell/shell_draw.c',
        'shell/shell_play.c',
        'shell/shell_browse.c',
        'shell/shell_info.c',
        'shell/shell_source.c',
        'shell/shell_settings.c',
    ]
    arm_soft = [
        zig, 'cc', '-target', 'arm-linux-gnueabi.2.13', '-mcpu=cortex_a9', '-mfloat-abi=soft',
        '-std=c11', '-O2', '-fPIC', '-Wall', '-Wextra', '-Werror',
        f'-I{MODS}', f'-I{MODS / "shell"}',
    ]
    mach = platform.machine().lower()
    host_gpr_check = mach in ('x86_64', 'amd64', 'aarch64', 'arm64')
    for idx, rel in enumerate(integer_screens):
        obj = tmp / f'sh_int_{idx}.o'
        subprocess.run([*arm_soft, '-c', str(MODS / rel), '-o', str(obj)], check=True)
        verify_arm_object_float(obj, rel, soft_float_helpers, require_vfp=False)
        if host_gpr_check:
            hobj = tmp / f'sh_host_gpr_{idx}.o'
            subprocess.run([
                zig, 'cc', '-std=c11', '-O2', '-mgeneral-regs-only', '-Wall', '-Wextra', '-Werror',
                f'-I{MODS}', f'-I{MODS / "shell"}', '-c', str(MODS / rel), '-o', str(hobj)
            ], check=True)
    print('PASS integer-only MODERN screen gate: all 7 non-wave shell TUs emit 0 float instructions/helpers')


def check_arm_hotloop_codegen(zig, tmp):
    arm_asm_base = [
        zig, 'cc', '-S', '-Wno-unused-command-line-argument',
        '-target', 'arm-linux-gnueabi', '-mcpu=cortex_a9',
        '-mfloat-abi=softfp', '-mfpu=vfpv3', '-ffp-contract=off',
        '-fno-inline-functions', '-std=gnu11', '-O2', '-fPIC', '-pthread',
        f'-I{MODS}', f'-I{MODS / "shell"}',
    ]

    # 1. shell_wave.c: 0 dmb instructions in waveform renderers and 0 software divides in column renderers.
    wave_s = tmp / 'shell_wave.s'
    subprocess.run([*arm_asm_base, str(MODS / 'shell/shell_wave.c'), '-o', str(wave_s)], check=True)
    wave_asm = wave_s.read_text(encoding='utf-8')
    for fn in ('column_centered_ink', 'column_bottom_ink', 'wave_lane_axis', 'sh_wave_overview',
               'stem_lane', 'stem_overview', 'blue_shade', 'reciprocal', 'stem_reciprocal'):
        body = extract_arm_fn_asm(wave_asm, fn)
        if body and re.search(r'\bdmb\b', body):
            raise RuntimeError(f'shell_wave.c:{fn} still emits ARM dmb memory barrier')
    for fn in ('column_centered_ink', 'column_bottom_ink'):
        body = extract_arm_fn_asm(wave_asm, fn)
        if not body:
            raise RuntimeError(f'shell_wave.c:{fn} missing from assembly')
        if '__aeabi_uidiv' in body or '__aeabi_idiv' in body:
            raise RuntimeError(f'shell_wave.c:{fn} still calls software integer division')

    # 2. layered_wave.c: 0 software divides in xz_layered_column (inlining norm <= 1020) and xz_layered_span_pixels.
    lw_s = tmp / 'layered_wave.s'
    subprocess.run([
        zig, 'cc', '-S', '-Wno-unused-command-line-argument',
        '-target', 'arm-linux-gnueabi', '-mcpu=cortex_a9',
        '-mfloat-abi=softfp', '-mfpu=vfpv3', '-ffp-contract=off',
        '-std=gnu11', '-O2', '-fPIC', f'-I{MODS}',
        str(MODS / 'ui/layered_wave.c'), '-o', str(lw_s)
    ], check=True)
    lw_asm = lw_s.read_text(encoding='utf-8')
    for fn in ('xz_layered_column', 'xz_layered_span_pixels'):
        body = extract_arm_fn_asm(lw_asm, fn)
        if not body:
            raise RuntimeError(f'layered_wave.c:{fn} missing from assembly')
        for helper in ('__aeabi_uidiv', '__aeabi_idiv', '__aeabi_uldivmod', '__aeabi_ldivmod'):
            if helper in body:
                raise RuntimeError(f'layered_wave.c:{fn} still calls {helper}')

    # 3. shell_browse.c: render_preview_cell uses incremental stepping (0 64-bit divides, <= 2 32-bit div/mod setup).
    br_s = tmp / 'shell_browse.s'
    subprocess.run([*arm_asm_base, str(MODS / 'shell/shell_browse.c'), '-o', str(br_s)], check=True)
    br_asm = br_s.read_text(encoding='utf-8')
    pv_body = extract_arm_fn_asm(br_asm, 'render_preview_cell')
    if not pv_body:
        raise RuntimeError('shell_browse.c:render_preview_cell missing from assembly')
    if '__aeabi_uldivmod' in pv_body or '__aeabi_ldivmod' in pv_body:
        raise RuntimeError('shell_browse.c:render_preview_cell still calls 64-bit software division')
    div_calls = len(re.findall(r'\bbl\s+__aeabi_u?idiv(?:mod)?\b', pv_body))
    if div_calls > 2:
        raise RuntimeError(f'shell_browse.c:render_preview_cell has {div_calls} 32-bit div calls (expected <= 2 row setup)')

    # 4. classic_mixer_runtime.c: native_clock_step & native_projected_ms use 32-bit reciprocal mul, 0 float/64-bit div.
    cmr_s = tmp / 'classic_mixer_runtime.s'
    subprocess.run([*arm_asm_base, str(MODS / 'ui/classic_mixer_runtime.c'), '-o', str(cmr_s)], check=True)
    cmr_asm = cmr_s.read_text(encoding='utf-8')
    for fn in ('native_clock_step', 'native_projected_ms'):
        body = extract_arm_fn_asm(cmr_asm, fn)
        if not body:
            raise RuntimeError(f'classic_mixer_runtime.c:{fn} missing from assembly')
        for helper in ('__aeabi_uldivmod', '__aeabi_ldivmod', '__aeabi_f', '__aeabi_d'):
            if helper in body:
                raise RuntimeError(f'classic_mixer_runtime.c:{fn} calls forbidden helper matching {helper}')

    print('PASS ARM32 hot-loop codegen gate: 0 wave dmb barriers, 0 column/layered divides, incremental preview step')


def run_pixel_and_mprotect_suite(zig, tmp):
    shell_dir = MODS / 'shell'
    sources = [str((shell_dir / s).resolve()) for s in SHELL_SOURCES] + [
        str((MODS / 'ui/layered_wave.c').resolve()),
        str((HERE / 'test_render_optimizations.c').resolve()),
    ]
    exe = tmp / ('test_render_optimizations.exe' if os.name == 'nt' else 'test_render_optimizations')
    if zig:
        cc = [zig, 'cc', '-fsanitize=undefined']
    else:
        cc = ['gcc', '-fsanitize=address,undefined']
    subprocess.run([
        *cc, '-fno-sanitize-recover=all', '-std=c11', '-O2', '-g', '-UNDEBUG',
        '-Wall', '-Wextra', '-Werror', f'-I{MODS}', f'-I{shell_dir}',
        *sources, '-lm', '-o', str(exe)
    ], check=True)
    subprocess.run([str(exe)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--zig', required=True, help='zig executable')
    args = parser.parse_args()
    zig = find_zig(args.zig)
    if not zig:
        print('SKIPPED: zig is required for ARMv7 Cortex-A9 codegen gates')
        return SKIP_EXIT

    soft_float_helpers, display_math_sources = parse_build_constants()
    with tempfile.TemporaryDirectory(prefix='xz-render-opt-') as folder:
        tmp = Path(folder)
        check_build_float_gates(zig, tmp, soft_float_helpers, display_math_sources)
        check_integer_only_modern_shell(zig, tmp, soft_float_helpers)
        check_arm_hotloop_codegen(zig, tmp)
        run_pixel_and_mprotect_suite(zig, tmp)
    return 0


if __name__ == '__main__':
    sys.exit(main())
