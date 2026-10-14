#!/usr/bin/env python3
"""Verify V2 USB states, pointer controls, translations and V1/AIR gating."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--sim', type=Path, default=ROOT / 'sim/build/aether_sim')
parser.add_argument('--shots', type=Path)
args = parser.parse_args()
if args.shots:
    args.shots.mkdir(parents=True, exist_ok=True)
for board, panel in [('v2', 'amoled'), ('v2', 'tft'), ('v1', 'amoled'), ('air', 'tft')]:
    with tempfile.TemporaryDirectory(prefix=f'aether-usb-{board}-{panel}-') as directory:
        work = Path(directory)
        (work / 'sdcard').mkdir()
        (work / 'sim_nvs.txt').write_text('setup\tdone\ti\t1\n')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                   AETHER_SIM_BOARD=board, AETHER_PANEL=panel,
                   AETHER_SIM_SD=str(work / 'sdcard'), AETHER_SIM_STORE=str(work / 'store'),
                   AETHER_SCAN_FEED='/nonexistent-usb-test', AETHER_USB_STATE='starting')
        if args.shots:
            env['AETHER_USB_SHOTS'] = str(args.shots.resolve())
        result = subprocess.run([str(args.sim.resolve()), '--test-usb'], cwd=work,
                                env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, timeout=90)
        print(f'{board}/{panel}:\n{result.stdout}', flush=True)
        if result.returncode:
            raise SystemExit(result.returncode)
