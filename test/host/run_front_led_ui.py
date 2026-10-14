#!/usr/bin/env python3
"""Check notification LED behavior on each board and shipping panel."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--sim', type=Path, default=ROOT / 'sim/build/aether_sim')
args = parser.parse_args()
for board, panel in [('v1', 'tft'), ('v1', 'amoled'), ('v2', 'tft'),
                     ('v2', 'amoled'), ('air', 'tft')]:
    with tempfile.TemporaryDirectory(prefix=f'aether-led-{board}-{panel}-') as folder:
        work = Path(folder)
        (work / 'sdcard').mkdir()
        shutil.copyfile(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                   AETHER_SIM_BOARD=board, AETHER_PANEL=panel,
                   AETHER_SIM_SD=str(work / 'sdcard'),
                   AETHER_SIM_STORE=str(work / 'store'),
                   AETHER_SCAN_FEED='/nonexistent-front-led-test')
        result = subprocess.run([str(args.sim.resolve()), '--test-front-led'],
                                cwd=work, env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=45)
        print(f'{board}/{panel}:\n{result.stdout}', flush=True)
        if result.returncode:
            raise SystemExit(result.returncode)
