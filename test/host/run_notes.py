#!/usr/bin/env python3
"""Notes never loses text: long, unreadable, unsaved and interrupted notes."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--shots', type=Path)
parser.add_argument('--binary', type=Path, default=ROOT / 'sim/build/aether_sim')
parser.add_argument('--panel', choices=('tft', 'amoled', 'both'), default='both')
args = parser.parse_args()
LINE = 'Una línea de texto con acentos\n'
NOTES = {
    'long.txt': 'Long note\n' + LINE * 640 + 'The end\n',
    'big.txt': 'Big note\n' + 'plain words here\n' * 12000,
    'locked.txt': 'Locked note\nkept\n',
    'edit0.txt': 'Edit zero\nbody',
    'edit1.txt': 'Edit one\nbody',
    'cut0.txt.bak': 'Cut zero\nbody\n',
    'cut1.txt.bak': 'Cut one\nbody\n',
}

for panel in ('tft', 'amoled') if args.panel == 'both' else (args.panel,):
    with tempfile.TemporaryDirectory(prefix='aether-notes-') as directory:
        work = Path(directory)
        notes = work / 'sdcard/notes'
        notes.mkdir(parents=True)
        (work / 'store').mkdir()
        for name, text in NOTES.items():
            (notes / name).write_text(text, encoding='utf-8')
            os.utime(notes / name, (1700000000, 1700000000))
        shutil.copyfile(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy', AETHER_PANEL=panel,
                   AETHER_SIM_SD=str(work / 'sdcard'), AETHER_SIM_STORE=str(work / 'store'),
                   AETHER_SCAN_FEED='/nonexistent-notes-test')
        env.pop('AETHER_KEYBOARD', None)
        if args.shots:
            shots = args.shots.resolve() / panel
            shots.mkdir(parents=True, exist_ok=True)
            env['AETHER_NOTES_SHOTS'] = str(shots)
        result = subprocess.run([str(args.binary.resolve()), '--test-notes'], cwd=work, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=180)
        print(f'{panel}:\n{result.stdout}', flush=True)
        if result.returncode:
            raise SystemExit(result.returncode)
