#!/usr/bin/env python3
"""Check control-center composition, storage recovery and second-process restore."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--shots', type=Path)
args = parser.parse_args()
# Known invalid records: duplicate ID, out-of-range ID, unknown version,
# unknown visibility bits, unknown block bits and a truncated record.
invalid = [
    '010000020304050607083f0007', '010001020304050607093f0007',
    '020001020304050607083f0007', '010001020304050607083f8007',
    '010001020304050607083f0087', '010001',
]
for case, (board, panel) in enumerate((b, p) for b in ('v1', 'v2', 'air') for p in ('amoled', 'tft')):
    with tempfile.TemporaryDirectory(prefix='aether-control-') as directory:
        work = Path(directory)
        (work / 'sdcard').mkdir()
        shutil.copyfile(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        with (work / 'sim_nvs.txt').open('a') as stream:
            stream.write(f'control\tlayout\tb\t{invalid[case]}\n')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                   AETHER_PANEL=panel, AETHER_SIM_BOARD=board,
                   AETHER_SIM_SD=str(work / 'sdcard'), AETHER_SCAN_FEED='/nonexistent-control-test',
                   AETHER_CONTROL_LEAVE_CUSTOM='1')
        env.pop('AETHER_KEYBOARD', None)
        env.pop('AETHER_CONTROL_RESTORED', None)
        if args.shots:
            shots = args.shots.resolve() / f'{board}-{panel}'
            shots.mkdir(parents=True, exist_ok=True)
            env['AETHER_CONTROL_SHOTS'] = str(shots)
        for restore in (False, True):
            if restore:
                env['AETHER_CONTROL_RESTORED'] = '1'
            result = subprocess.run([str(ROOT / 'sim/build/aether_sim'), '--test-control'],
                                    cwd=work, env=env, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True, timeout=180)
            print(f'{board}/{panel} {"restore" if restore else "UI"}:\n{result.stdout}', flush=True)
            if result.returncode or 'E font:' in result.stdout:
                raise SystemExit(result.returncode or 1)
