"""Compiler, flags and include directories for building an app.

From a firmware build (its compile_commands.json, the entry for
os_appload.c, which sees LVGL and FreeRTOS), or from an SDK made by
make-sdk.py (its sdk.json). Shared by build-app.py and make-sdk.py.
"""
import json
import shlex
import shutil
import sys
from pathlib import Path

# Kept out of an app's flags: build-tree paths, debug info, warnings-as-errors.
DROP_PREFIX = ('-ggdb', '-gdwarf', '-Werror', '-MD', '-fmacro-prefix-map', '-fdiagnostics-color')


def firmware_flags(build):
    """(gcc, flags, include dirs, cwd) of a configured P4 build."""
    cc = json.loads((Path(build) / 'compile_commands.json').read_text())
    ref = next(e for e in cc if e['file'].endswith('components/os_appload/os_appload.c'))
    argv = shlex.split(ref['command'])
    flags, includes, skip = [], [], False
    for a in argv[1:]:
        if skip:
            skip = False
            continue
        if a in ('-o', '-c', '-MF', '-MT'):
            skip = True
        elif a.startswith('@'):
            flags += Path(a[1:]).read_text().split()
        elif a.startswith('-I'):
            includes.append(str((Path(ref['directory']) / a[2:]).resolve()))
        elif not a.startswith(DROP_PREFIX) and not a.endswith('.c'):
            flags.append(a)
    return argv[0], flags, includes, ref['directory']


def sdk_flags(sdk):
    """(gcc, flags, include dirs, cwd) of an SDK directory."""
    sdk = Path(sdk).resolve()
    meta = json.loads((sdk / 'sdk.json').read_text())
    gcc = shutil.which(meta['compiler'])
    if not gcc:
        sys.exit(f'{meta["compiler"]} is not on PATH: install the ESP-IDF toolchain (docs/apps/EXTERNAL-APPS.md §5)')
    return gcc, meta['cflags'], [str(sdk / d) for d in meta['include']], str(sdk)


def flags_for(path):
    """Either kind, by what the directory holds."""
    p = Path(path)
    return sdk_flags(p) if (p / 'sdk.json').is_file() else firmware_flags(p)
