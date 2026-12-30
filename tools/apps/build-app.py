#!/usr/bin/env python3
"""Build an Aether app ELF with a firmware build's own compiler and flags.

usage: build-app.py <sdk_or_build_dir> <out.elf> <src.c>... [-D NAME[=VALUE]]... [--i18n <dir>] [--lib NAME]... [--api M.m]

--api is the API the app is built for, its manifest's "api". Its major must be
the SDK's and its minor no newer; the descriptor's AETHER_API carries it, and
every import must be a name that API already had (the table's `since`), so the
app opens on every system of that major from that minor on. Without --api the
SDK's own version is the target.

--i18n turns <dir>/<PREFIX>/<lang>.json into <app>_i18n_<PREFIX>.inc beside the
output, where <app> is the name of <dir>'s parent, as tools/gen-i18n.py does
for a firmware component; the sources include it by that name.

--lib compiles a library of the SDK's (lib/NAME: "mqtt") into the app, whose
sources include its header by name.

The first argument is an SDK (make-sdk.py's output: sdk.json, the headers and
the flags) or a configured P4 build (build_t_display_p4), whose
compile_commands.json gives the same. Either way the app sees the headers the
firmware was built with. The result is a position-independent ELF whose entry
point is aether_app_entry.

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
import re
import shlex
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from build_flags import flags_for  # noqa: E402

# In an SDK, beside sdk.json; in the repository, tools/apps/ two levels down.
# The SDK is asked first: one unpacked inside a checkout must use its own table.
ROOT = HERE if (HERE / 'sdk.json').is_file() else HERE.parents[1]
API_CSV = ROOT / 'sdk/api_symbols.csv' if ROOT != HERE else HERE / 'api_symbols.csv'
# The host's spelling of an API name: the simulator's FreeRTOS shim has
# functions for what the device's semphr.h writes as macros over the queue
# calls, and Apple's compiler turns memset loops into its own helpers.
HOST_SPELLING = {
    'xSemaphoreCreateBinary': 'xQueueGenericCreate',
    'xSemaphoreCreateMutex': 'xQueueCreateMutex',
    'xSemaphoreCreateCounting': 'xQueueCreateCountingSemaphore',
    'xSemaphoreGive': 'xQueueGenericSend',
    'xSemaphoreTake': 'xQueueSemaphoreTake',
    'vSemaphoreDelete': 'vQueueDelete',
    'bzero': 'memset',
    'memset_pattern16': 'memset',
    'inet_ntop': 'lwip_inet_ntop',
    'inet_pton': 'lwip_inet_pton',
    'inet_addr': 'ipaddr_addr',
}
LIBS = ROOT / 'sdk/lib' if ROOT != HERE else HERE / 'lib'
GEN_I18N = ROOT / 'tools/gen-i18n.py' if ROOT != HERE else HERE / 'gen-i18n.py'


def gen_i18n(i18n, out_dir):
    """The string tables of every <i18n>/<PREFIX>/, into out_dir."""
    out_dir.mkdir(parents=True, exist_ok=True)
    app = i18n.resolve().parent.name
    for d in sorted(p for p in i18n.iterdir() if p.is_dir()):
        subprocess.run([sys.executable, str(GEN_I18N), str(d), d.name, str(out_dir / f'{app}_i18n_{d.name}.inc')],
                       check=True)


def main():
    args = sys.argv[1:]
    defines = []
    rest = []
    i18n = None
    target = None
    libs = []
    while args:
        a = args.pop(0)
        if a == '-D':
            defines.append('-D' + args.pop(0))
        elif a == '--i18n':
            i18n = Path(args.pop(0))
        elif a == '--lib':
            libs.append(args.pop(0))
        elif a == '--api':
            target = parse_api(args.pop(0))
        else:
            rest.append(a)
    if len(rest) < 3:
        sys.exit(__doc__)
    build, out, srcs = Path(rest[0]).resolve(), Path(rest[1]).resolve(), [Path(s).resolve() for s in rest[2:]]
    for lib in libs:
        if not (LIBS / lib / f'{lib}.h').is_file():
            sys.exit(f'{out}: the SDK has no library {lib!r}; it has: {", ".join(sorted(d.name for d in LIBS.iterdir()))}')
        srcs += sorted((LIBS / lib).glob('*.c'))
        defines.append(f'-I{LIBS / lib}')
    sdk_api = sdk_version(build)
    if target is None:
        target = sdk_api
    if target[0] != sdk_api[0] or target[1] > sdk_api[1]:
        sys.exit(f'{out}: built for API {fmt_api(target)}, but this SDK is API {fmt_api(sdk_api)}: the major '
                 'must be the same and the minor no newer (docs/sdk/versions.md)')
    defines += [f'-DAETHER_APP_API_MAJOR={target[0]}', f'-DAETHER_APP_API_MINOR={target[1]}']
    if i18n:
        gen_i18n(i18n, out.parent / 'i18n')
        defines.append(f'-I{out.parent / "i18n"}')
    if (build / 'CMakeCache.txt').is_file() and 'aether_sim' in (build / 'CMakeCache.txt').read_text():
        cc = json.loads((build / 'compile_commands.json').read_text())
        ref = next(e for e in cc if e['file'].endswith('components/os_appload/os_appload.c'))
        return host(build, out, srcs, defines, ref, shlex.split(ref['command']), target)
    gcc, flags, includes, cwd = flags_for(build)
    arch = [f for f in flags if f.startswith(('-march=', '-mabi='))]
    out.parent.mkdir(parents=True, exist_ok=True)
    objs = []
    for src in srcs:
        # A library's file may have the name of one of the app's.
        obj = out.parent / (f'lib-{src.stem}.o' if LIBS in src.parents else f'{src.stem}.o')
        # The app's own directory first: its headers win over the firmware's
        # of the same name (an app may carry its own furi.h, say).
        cmd = [gcc, *flags, '-I', str(src.parent), *[f'-I{d}' for d in includes], '-fPIC', '-fvisibility=hidden',
               '-ffunction-sections', '-fdata-sections', *defines, '-c', str(src), '-o', str(obj)]
        r = subprocess.run(cmd, cwd=cwd)
        if r.returncode:
            sys.exit(r.returncode)
        objs.append(str(obj))
    link = [gcc, *arch, '-nostartfiles', '-nostdlib', '-shared', '-fPIC', '-e', 'aether_app_entry',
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
    check_since(out, [n for n in imports if n in api], api, target)
    # elf_loader reads the section symbol table, not the dynamic one, and has
    # no use for .dynamic: drop it with the rest of what is not loaded.
    strip = gcc.replace('-gcc', '-strip')
    subprocess.run([strip, '--strip-unneeded', '--remove-section=.comment', '--remove-section=.dynamic',
                    '--remove-section=.riscv.attributes', str(out)], check=True)
    print(f'{out}: {out.stat().st_size} bytes, {len(imports)} imports')


def api_names():
    """Every name of the table, with the API version that added it."""
    with API_CSV.open() as f:
        return {r['name']: parse_api(r['since'])
                for r in csv.DictReader(l for l in f if l.strip() and not l.startswith('#'))}


def parse_api(text):
    try:
        major, minor = (int(x) for x in text.split('.'))
    except ValueError:
        sys.exit(f'API version {text!r} is not "major.minor"')
    return major, minor


def fmt_api(v):
    return f'{v[0]}.{v[1]}'


def sdk_version(build):
    """The API an SDK was made for (sdk.json), or the repository's app.h."""
    if (build / 'sdk.json').is_file():
        return parse_api(json.loads((build / 'sdk.json').read_text())['api'])
    text = (ROOT / 'sdk/include/aether/app.h').read_text()
    return tuple(int(re.search(rf'#define AETHER_API_{k} (\d+)', text).group(1)) for k in ('MAJOR', 'MINOR'))


def check_since(out, imports, api, target):
    """An import newer than the target API would leave a system of that API
    without the name: the loader would refuse the app, which says it opens."""
    newer = [f'{n} ({fmt_api(api[n])})' for n in imports if api[n] > target]
    if newer:
        sys.exit(f'{out}: built for API {fmt_api(target)} but imports names added later: {" ".join(newer)}; '
                 'raise the manifest\'s "api"')


def host(build, out, srcs, defines, ref, argv, target):
    """The simulator's build: a shared object for dlopen()."""
    redirect = build / 'appload_redirect.h'
    subprocess.run([sys.executable, str(ROOT / 'tools/apps/gen-api-table.py'), str(API_CSV),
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
    own = list(dict.fromkeys(f'-I{s.parent}' for s in srcs)) + [f'-I{redirect.parent / "appload_include"}']  # before the firmware's, as on the device
    cmd = [argv[0], *own, *flags, '-fPIC', '-shared', '-fvisibility=hidden', '-include', str(redirect),
           '-I', str(ROOT / 'sdk/include'), *defines, *map(str, srcs),
           *(['-undefined', 'dynamic_lookup'] if darwin else []), '-o', str(out)]
    subprocess.run(cmd, cwd=ref['directory'], check=True)
    nm = subprocess.run(['nm', '-u', str(out)] if darwin else ['nm', '-u', '-D', str(out)],
                        capture_output=True, text=True, check=True)
    imports = sorted({l.split()[-1].split('@')[0].removeprefix('_' if darwin else '')
                      for l in nm.stdout.splitlines() if l.strip()})
    headers = [redirect, *(build / 'appload_include').rglob('*.h')]
    # The redirect turns API names into their wrappers; count those as the API.
    table = api_names()
    api = set(table) | {l.split()[2] for f in headers for l in f.read_text().splitlines() if l.startswith('#define ')}
    outside = [n for n in imports if n not in api and HOST_SPELLING.get(n) not in api and not n.startswith('__')
               and n != 'dyld_stub_binder']
    if outside:
        print(f'{out}: imports names outside the app API: {" ".join(outside)}', file=sys.stderr)
        if not os.environ.get('AETHER_APP_ALLOW_OUTSIDE'):
            sys.exit(1)
    check_since(out, [n for n in imports if n in table], table, target)
    print(f'{out}: {out.stat().st_size} bytes, {len(imports)} imports')


if __name__ == '__main__':
    main()
