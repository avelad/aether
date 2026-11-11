#!/usr/bin/env python3
"""Exercise personal Settings with isolated NVS and storage on both panels."""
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
args = parser.parse_args()


def run(panel):
    with tempfile.TemporaryDirectory(prefix=f'aether-personal-{panel}-') as folder:
        work = Path(folder)
        (work / 'sdcard').mkdir()
        (work / 'store').mkdir()
        shutil.copyfile(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                   AETHER_PANEL=panel, AETHER_SIM_SD=str(work / 'sdcard'),
                   AETHER_SIM_STORE=str(work / 'store'), AETHER_SCAN_FEED='/nonexistent')
        env.pop('AETHER_KEYBOARD', None)
        env.pop('AETHER_PERSONAL_SHOTS', None)
        if args.shots:
            shots = args.shots.resolve() / panel
            shots.mkdir(parents=True, exist_ok=True)
            env['AETHER_PERSONAL_SHOTS'] = str(shots)
        result = subprocess.run([str(ROOT / 'sim/build/aether_sim'), '--test-settings-personal'],
                                cwd=work, env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=180)
        return panel, result.returncode, result.stdout


with ThreadPoolExecutor(max_workers=2) as pool:
    for panel, code, output in pool.map(run, ('tft', 'amoled')):
        print(f'{panel}:\n{output}', flush=True)
        if code:
            raise SystemExit(code)
