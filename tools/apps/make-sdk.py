#!/usr/bin/env python3
"""Make the app SDK from a firmware build: the headers an app sees and the
flags it is compiled with, so an app builds without the firmware's tree.

usage: make-sdk.py <build_dir> <out_dir> [--tar <out.tar.gz | dir/>]

--tar also archives it; given a directory (ending in /), the archive is
aether-sdk-<api>.tar.gz in it.

<build_dir> is a configured and built P4 build (build_t_display_p4). The
headers are the ones sdk/headers.txt names plus everything they include, as
the compiler reports them (-M), copied under include/NN/ for each directory of
the firmware's -I list that holds them, in its order; the C library's come with
the toolchain and are left out.
sdk.json records the compiler flags, the include directories and the API
version. tools/apps/build-app.py builds against it (--sdk) to the same bytes
as against the build itself.
"""
import json
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/apps'))
from build_flags import firmware_flags  # noqa: E402


def main():
    args = sys.argv[1:]
    tar = None
    if '--tar' in args:
        i = args.index('--tar')
        tar = Path(args[i + 1])
        if args[i + 1].endswith('/'):
            tar.mkdir(parents=True, exist_ok=True)
        del args[i:i + 2]
    if len(args) != 2:
        sys.exit(__doc__)
    build, out = Path(args[0]).resolve(), Path(args[1]).resolve()
    # The output is replaced whole, so it must not hold the sources: `sdk`
    # given as the output would delete sdk/include/aether/app.h itself.
    if out == ROOT / 'sdk' or out in (ROOT / 'sdk').parents or ROOT / 'sdk' in out.parents:
        sys.exit(f'{out}: holds the SDK\'s sources; make it elsewhere (build_sdk, for one)')
    gcc, flags, includes, cwd = firmware_flags(build)
    headers = [l.strip() for l in (ROOT / 'sdk/headers.txt').read_text().splitlines()
               if l.strip() and not l.startswith('#')]
    with tempfile.TemporaryDirectory() as t:
        src = Path(t) / 'sdk.c'
        src.write_text(''.join(f'#include "{h}"\n' for h in headers))
        dep = subprocess.run([gcc, *flags, *[f'-I{d}' for d in includes], '-M', str(src)], cwd=cwd,
                             capture_output=True, text=True)
        if dep.returncode:
            sys.exit(dep.stderr)
    files = [Path(f).resolve() for f in shlex.split(dep.stdout.replace('\\\n', ' '))[2:]]
    if out.exists():
        shutil.rmtree(out)
    dirs = [Path(d).resolve() for d in includes]
    used = {}
    for f in files:
        # Under every -I that contains it: the name it was included by is its
        # path below one of them, and the copy keeps that path below the same
        # directory. A copy under another directory has another path there,
        # so it cannot change what any name resolves to.
        for i, d in enumerate(dirs):
            if d in f.parents:
                dst = out / 'include' / f'{i:02d}' / f.relative_to(d)
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(f, dst)
                used[i] = True
    text = (ROOT / 'sdk/include/aether/app.h').read_text()
    api = '.'.join(re.search(rf'#define AETHER_API_{k} (\d+)', text).group(1) for k in ('MAJOR', 'MINOR'))
    meta = {
        'api': api,
        'compiler': Path(gcc).name,
        'cflags': flags,
        'include': [f'include/{i:02d}' for i in sorted(used)],
    }
    (out / 'sdk.json').write_text(json.dumps(meta, indent=2) + '\n')
    shutil.copy2(ROOT / 'sdk/api_symbols.csv', out / 'api_symbols.csv')
    shutil.copy2(ROOT / 'sdk/categories.txt', out / 'categories.txt')
    for tool in ('build-app.py', 'build_flags.py', 'aeapp.py'):
        shutil.copy2(ROOT / 'tools/apps' / tool, out / tool)
    shutil.copy2(ROOT / 'tools/gen-i18n.py', out / 'gen-i18n.py')
    shutil.copytree(ROOT / 'sdk/lib', out / 'lib')
    n = sum(1 for _ in out.rglob('*.h'))
    print(f'{out}: API {api}, {n} headers in {len(used)} directories')
    if tar:
        if tar.is_dir():
            tar = tar / f'aether-sdk-{api}.tar.gz'
        with tarfile.open(tar, 'w:gz') as z:
            z.add(out, arcname=f'aether-sdk-{api}')
        print(f'{tar}: {tar.stat().st_size} bytes')


if __name__ == '__main__':
    main()
