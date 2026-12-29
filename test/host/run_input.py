#!/usr/bin/env python3
"""Check shared input and sentence casing on both panels and orientations."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--shots', type=Path)
parser.add_argument('--case-only', action='store_true', help='run only the sentence-casing scenarios')
parser.add_argument('--panel', choices=('tft', 'amoled', 'both'), default='both')
args = parser.parse_args()

for panel in ('tft', 'amoled') if args.panel == 'both' else (args.panel,):
    with tempfile.TemporaryDirectory(prefix='aether-input-') as directory:
        work = Path(directory)
        (work / 'sdcard/notes').mkdir(parents=True)
        # Notes has a search field only when there is a note to find.
        (work / 'sdcard/notes/1784600000.txt').write_text('First note\n')
        (work / 'store').mkdir()
        shutil.copyfile(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                   AETHER_PANEL=panel, AETHER_SIM_BOARD='v1',
                   AETHER_SIM_SD=str(work / 'sdcard'), AETHER_SIM_STORE=str(work / 'store'),
                   AETHER_SCAN_FEED='/nonexistent-input-test')
        env.pop('AETHER_KEYBOARD', None)
        if args.case_only:
            env['AETHER_INPUT_CASE_ONLY'] = '1'
        else:
            env.pop('AETHER_INPUT_CASE_ONLY', None)
        if args.shots:
            shots = args.shots.resolve() / panel
            shots.mkdir(parents=True, exist_ok=True)
            env['AETHER_INPUT_SHOTS'] = str(shots)
        result = subprocess.run([str(ROOT / 'sim/build/aether_sim'), '--test-input'],
                                cwd=work, env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=600)
        print(f'{panel}:\n{result.stdout}', flush=True)
        if result.returncode:
            raise SystemExit(result.returncode)
