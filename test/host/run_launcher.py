#!/usr/bin/env python3
"""Run production-LVGL home regressions in isolated NVS/SD, on both panels."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--sim', type=Path, default=ROOT / 'sim/build/aether_sim')
parser.add_argument('--shots', type=Path, help='Keep BMP snapshots in this directory')
parser.add_argument('--panel', choices=('tft', 'amoled'), help='Run one panel only')
args = parser.parse_args()
sim = args.sim.resolve()
if not sim.is_file():
    parser.error('Build the simulator first: cmake --build sim/build -j8')
for panel in ((args.panel,) if args.panel else ('tft', 'amoled')):
    with tempfile.TemporaryDirectory(prefix=f'aether-launcher-{panel}-') as folder:
        work = Path(folder)
        (work / 'sdcard').mkdir()
        (work / 'sim/store').mkdir(parents=True)
        shutil.copyfile(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', AETHER_PANEL=panel,
                   AETHER_SIM_SD=str(work / 'sdcard'), AETHER_SCAN_FEED='/nonexistent-home-test')
        env.pop('AETHER_KEYBOARD', None)
        env.pop('AETHER_HOME_SHOTS', None)
        if args.shots:
            shots = args.shots.resolve()
            shots.mkdir(parents=True, exist_ok=True)
            env['AETHER_HOME_SHOTS'] = str(shots)
        result = subprocess.run([str(sim), '--test-launcher'], cwd=work, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, timeout=90)
        print(f'\n=== {panel} ===\n{result.stdout}', flush=True)
        if result.returncode:
            raise SystemExit(result.returncode)
