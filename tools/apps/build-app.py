#!/usr/bin/env python3
"""Build an Aether app ELF with a firmware build's own compiler and flags.

usage: build-app.py <build_dir> <out.elf> <src.c>... [-D NAME[=VALUE]]...

<build_dir> is a configured P4 build (build_t_display_p4): its
compile_commands.json supplies the compiler, include paths and defines, so the
app sees the same headers the firmware was built with. The result is a
position-independent ELF whose entry point is aether_app_entry.

<build_dir> may instead be the simulator's (sim/build): the result is then a
host shared object, app.so, compiled with the simulator's flags and with the
SDK's redirect header force-included, so the names the device resolves to an
os_appload wrapper (malloc, lv_timer_create, ...) reach the same wrapper.

After linking, every undefined name is checked against sdk/api_symbols.csv:
an import the API does not export fails the build here, not the load on the
device. (The loader refuses it too; this is the earlier, friendlier answer.)
"""
import csv
import json
import os
import shlex
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARCH = ['-march=rv32imafc_zicsr_zifencei_xesppie', '-mabi=ilp32f']


def main():
    args = sys.argv[1:]
    defines = []
    rest = []
    while args:
        a = args.pop(0)
        if a == '-D':
            defines.append('-D' + args.pop(0))
        else:
            rest.append(a)
    if len(rest) < 3:
        sys.exit(__doc__)
    build, out, srcs = Path(rest[0]).resolve(), Path(rest[1]).resolve(), [Path(s).resolve() for s in rest[2:]]
    cc = json.loads((build / 'compile_commands.json').read_text())
    # Any component that sees LVGL and FreeRTOS will do; os_appload sees both.
    ref = next(e for e in cc if e['file'].endswith('components/os_appload/os_appload.c'))
    argv = shlex.split(ref['command'])
    if 'aether_sim' in (build / 'CMakeCache.txt').read_text():
        return host(build, out, srcs, defines, ref, argv)
    gcc = argv[0]
    flags, skip = [], False
    for a in argv[1:]:
        if skip:
            skip = False
            continue
        if a in ('-o', '-c', '-MF', '-MT'):
            skip = True
            continue
        if a.startswith(('-ggdb', '-Werror', '-MD', '-fmacro-prefix-map')) or a.endswith('.c'):
            continue
        flags.append(a)
    out.parent.mkdir(parents=True, exist_ok=True)
    objs = []
    for src in srcs:
        obj = out.parent / (src.stem + '.o')
        cmd = [gcc, *flags, *ARCH, '-fPIC', '-fvisibility=hidden', '-ffunction-sections', '-fdata-sections',
               '-I', str(ROOT / 'sdk/include'), '-I', str(src.parent), *defines, '-c', str(src), '-o', str(obj)]
        r = subprocess.run(cmd, cwd=ref['directory'])
        if r.returncode:
            sys.exit(r.returncode)
        objs.append(str(obj))
    link = [gcc, *ARCH, '-nostartfiles', '-nostdlib', '-shared', '-fPIC', '-e', 'aether_app_entry',
            '-Wl,--gc-sections', '-o', str(out), *objs]
    subprocess.run(link, check=True)

    api = api_names()
    nm = subprocess.run([gcc.replace('-gcc', '-nm'), '-u', str(out)], capture_output=True, text=True, check=True)
    imports = sorted({line.split()[-1] for line in nm.stdout.splitlines() if line.strip()})
    outside = [n for n in imports if n not in api]
    if outside:
        print(f'{out}: imports names outside the app API: {" ".join(outside)}', file=sys.stderr)
        if not os.environ.get('AETHER_APP_ALLOW_OUTSIDE'):
            sys.exit(1)
    # elf_loader reads the section symbol table, not the dynamic one, and has
    # no use for .dynamic: drop it with the rest of what is not loaded.
    strip = gcc.replace('-gcc', '-strip')
    subprocess.run([strip, '--strip-unneeded', '--remove-section=.comment', '--remove-section=.dynamic',
                    '--remove-section=.riscv.attributes', str(out)], check=True)
    print(f'{out}: {out.stat().st_size} bytes, {len(imports)} imports')


def api_names():
    with (ROOT / 'sdk/api_symbols.csv').open() as f:
        return {r['name'] for r in csv.DictReader(l for l in f if l.strip() and not l.startswith('#'))}


def host(build, out, srcs, defines, ref, argv):
    """The simulator's build: a shared object for dlopen()."""
    redirect = build / 'appload_redirect.h'
    subprocess.run([sys.executable, str(ROOT / 'tools/apps/gen-api-table.py'), str(ROOT / 'sdk/api_symbols.csv'),
                    str(ROOT / 'sdk/include/aether/app.h'), '--redirect', str(redirect)], check=True)
    flags, skip = [], False
    for a in argv[1:]:
        if skip:
            skip = False
            continue
        if a in ('-o', '-c'):
            skip = True
            continue
        if a.endswith('.c'):
            continue
        flags.append(a)
    out.parent.mkdir(parents=True, exist_ok=True)
    darwin = sys.platform == 'darwin'
    cmd = [argv[0], *flags, '-fPIC', '-shared', '-fvisibility=hidden', '-include', str(redirect),
           '-I', str(ROOT / 'sdk/include'), *[f'-I{s.parent}' for s in srcs], *defines, *map(str, srcs),
           *(['-undefined', 'dynamic_lookup'] if darwin else []), '-o', str(out)]
    subprocess.run(cmd, cwd=ref['directory'], check=True)
    nm = subprocess.run(['nm', '-u', str(out)] if darwin else ['nm', '-u', '-D', str(out)],
                        capture_output=True, text=True, check=True)
    imports = sorted({l.split()[-1].split('@')[0].removeprefix('_' if darwin else '')
                      for l in nm.stdout.splitlines() if l.strip()})
    # The redirect turns API names into their wrappers; count those as the API.
    api = api_names() | {l.split()[2] for l in redirect.read_text().splitlines() if l.startswith('#define ')}
    outside = [n for n in imports if n not in api and not n.startswith('__') and n != 'dyld_stub_binder']
    if outside:
        print(f'{out}: imports names outside the app API: {" ".join(outside)}', file=sys.stderr)
        if not os.environ.get('AETHER_APP_ALLOW_OUTSIDE'):
            sys.exit(1)
    print(f'{out}: {out.stat().st_size} bytes, {len(imports)} imports')


if __name__ == '__main__':
    main()
