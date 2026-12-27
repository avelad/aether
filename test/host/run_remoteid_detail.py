#!/usr/bin/env python3
"""Run Remote ID's real LVGL regression after building sim/build."""
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
build = root / 'sim/build'
flags = (build / 'CMakeFiles/aether_sim.dir/flags.make').read_text()
variables = {line.split(' = ', 1)[0]: line.split(' = ', 1)[1]
             for line in flags.splitlines() if ' = ' in line}
args = ['cc'] + shlex.split(' '.join(variables[k] for k in
                                   ('C_DEFINES', 'C_INCLUDES', 'C_FLAGS')))
args += ['-Wl,-dead_strip', str(root / 'test/host/test_remoteid_detail.c')]
objects = (build / 'CMakeFiles/aether_sim.dir').rglob('*.o')
args += [str(p) for p in objects if '/lvgl__lvgl/' in str(p)
         or '/components/assets/' in str(p)
         or '/components/os_fmt/' in str(p) or '/components/os_signal/' in str(p) or '/components/rid_table/' in str(p)
         or '/components/odid/' in str(p) or '/components/os_empty/' in str(p)]
# Reuse the simulator's SDL library path (the harness does not open a window).
link = shlex.split((build / 'CMakeFiles/aether_sim.dir/link.txt').read_text())
args += [part for part in link if part.startswith('-L') or 'libSDL2' in part]
args += ['-lm']
with tempfile.TemporaryDirectory(prefix='remoteid-detail-') as temporary:
    executable = str(Path(temporary) / 'test_remoteid_detail')
    subprocess.run(args + ['-o', executable], cwd=build, check=True)
    subprocess.run([executable], check=True)
