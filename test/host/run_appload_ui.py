#!/usr/bin/env python3
"""Run os_appload in the simulator against apps built from test/apps/probe.

A scratch card gets four apps: probe (leaks a timer, a task, a block, a file
and a top-layer object), missing (imports a name outside the API), newer
(asks for API 1.9) and crasher. A second run leaves the "opening" mark for
crasher with a panic reset reason, as a crash while opening it would, and
checks safe mode. Both panels; --shots writes the screens."""
from pathlib import Path
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser()
parser.add_argument('--shots', type=Path)
args = parser.parse_args()

subprocess.run(['cmake', '-S', 'sim', '-B', 'sim/build', '-DCMAKE_BUILD_TYPE=Debug'], cwd=root, check=True)
subprocess.run(['cmake', '--build', 'sim/build', '-j', '4'], cwd=root, check=True)
probe = root / 'test/apps/probe'
manifest = json.loads((probe / 'manifest.json').read_text())
apps = {'probe': ([], 'Probe', '1.0'), 'missing': (['-D', 'PROBE_MISSING'], 'Missing', '1.0'),
        'newer': ([], 'Newer', '1.9'), 'crasher': ([], 'Crasher', '1.0')}

for panel in ('tft', 'amoled'):
    with tempfile.TemporaryDirectory(prefix='aether-appload-') as temporary:
        folder = Path(temporary)
        card = folder / 'sd'
        for app, (defines, name, api) in apps.items():
            d = card / 'apps' / app
            d.mkdir(parents=True)
            env = dict(os.environ, AETHER_APP_ALLOW_OUTSIDE='1') if app == 'missing' else None
            subprocess.run([sys.executable, str(root / 'tools/apps/build-app.py'), 'sim/build', str(d / 'app.so'),
                            str(probe / 'probe.c'), *defines], cwd=root, env=env, check=True)
            m = dict(manifest, id=app, api=api, name={'en': name, 'es': 'Sonda' if app == 'probe' else name})
            (d / 'manifest.json').write_text(json.dumps(m))
            shutil.copy(probe / 'icon.png', d / 'icon.png')
        for safe in (False, True):
            nvs = 'setup\tdone\ti\t1\n' + ('appload\topening\ts\tcrasher\n' if safe else '')
            (folder / 'sim_nvs.txt').write_text(nvs)
            env = dict(os.environ, SDL_VIDEODRIVER='dummy', AETHER_SIM_SD=str(card),
                       AETHER_SIM_STORE=str(folder / 'store'))
            env.pop('AETHER_SIM_RESET_REASON', None)
            if safe:
                env['AETHER_SIM_RESET_REASON'] = 'panic'
            if args.shots:
                shots = args.shots.resolve() / panel
                shots.mkdir(parents=True, exist_ok=True)
                env['AETHER_APPLOAD_SHOTS'] = str(shots)
            subprocess.run([str(root / 'sim/build/aether_sim'), '--test-appload', '--panel', panel],
                           cwd=folder, env=env, check=True)
