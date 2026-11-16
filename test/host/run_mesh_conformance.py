#!/usr/bin/env python3
"""Check 2.8 receive/send conformance and six-language composer states on both panels."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--shots', type=Path)
parser.add_argument('--suite', choices=('all', 'service', 'ui'), default='all')
args = parser.parse_args()
for panel in ('tft', 'amoled'):
    for suite, flag, argument in (
            ('service', 'AETHER_TEST_MESH_CONFORMANCE_ONLY', '--test-meshtastic'),
            ('ui', 'AETHER_MESH_UI_CONFORMANCE_ONLY', '--test-mesh-ui'),):
        if args.suite != 'all' and args.suite != suite:
            continue
        with tempfile.TemporaryDirectory(prefix='aether-mesh-conformance-') as directory:
            work = Path(directory)
            (work / 'sdcard').mkdir()
            (work / 'store').mkdir()
            shutil.copy2(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
            env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                       AETHER_PANEL=panel, AETHER_SIM_SD=str(work / 'sdcard'),
                       AETHER_SIM_STORE=str(work / 'store'), AETHER_SCAN_FEED='/nonexistent',
                       **{flag: '1'})
            if args.shots:
                shots = args.shots.resolve() / panel
                shots.mkdir(parents=True, exist_ok=True)
                env['AETHER_MESH_UI_SHOTS'] = str(shots)
            result = subprocess.run([str(ROOT / 'sim/build/aether_sim'), argument], cwd=work,
                                    env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    text=True, timeout=600)
            if args.shots:
                (shots / f'conformance-{suite}.log').write_text(result.stdout)
            print(f'{panel} {suite}: {result.stdout.splitlines()[-1]}', flush=True)
            if result.returncode:
                print(result.stdout)
                raise SystemExit(result.returncode)
