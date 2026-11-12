#!/usr/bin/env python3
"""Exercise all Settings details with isolated NVS and storage on both panels."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--shots', type=Path, help='Keep simulator captures outside the repository')
parser.add_argument('--forms-only', action='store_true', help='Run form saves, failure recovery and feedback lifetimes only')
args = parser.parse_args()


def run(panel):
    with tempfile.TemporaryDirectory(prefix=f'aether-details-{panel}-') as folder:
        work = Path(folder)
        (work / 'sdcard').mkdir()
        (work / 'store').mkdir()
        (work / 'wifi.txt').write_text('W\t02:00:00:00:00:01\t-50\t6\t0\t3\t1\tAether-layout-test\n')
        shutil.copyfile(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                   AETHER_PANEL=panel, AETHER_SIM_SD=str(work / 'sdcard'),
                   AETHER_SIM_STORE=str(work / 'store'), AETHER_SCAN_FEED=str(work / 'wifi.txt'))
        env['AETHER_SIM_BOARD'] = 'v1'
        env['AETHER_SIM_LORA'] = 'lr2021'
        env.pop('AETHER_KEYBOARD', None)
        env.pop('AETHER_SETTINGS_SHOTS', None)
        env.pop('AETHER_SETTINGS_FORMS_ONLY', None)
        if args.forms_only:
            env['AETHER_SETTINGS_FORMS_ONLY'] = '1'
        if args.shots:
            shots = args.shots.resolve() / panel
            shots.mkdir(parents=True, exist_ok=True)
            env['AETHER_SETTINGS_SHOTS'] = str(shots)
        result = subprocess.run([str(ROOT / 'sim/build/aether_sim'), '--test-settings-details'],
                                cwd=work, env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=600)
        return panel, result.returncode, result.stdout


failed = False
with ThreadPoolExecutor(max_workers=2) as pool:
    for panel, code, output in pool.map(run, ('tft', 'amoled')):
        print(f'{panel}:\n{output}', flush=True)
        if code:
            failed = True
if failed:
    raise SystemExit(1)
