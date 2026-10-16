#!/usr/bin/env python3
"""Exercise system-card seeks against known times and real WAV/MP3 playback."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import wave

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--shots', type=Path)
args = parser.parse_args()

for panel in ('tft', 'amoled'):
    with tempfile.TemporaryDirectory(prefix='aether-seek-') as directory:
        work = Path(directory)
        music = work / 'sdcard' / 'Music'
        music.mkdir(parents=True)
        with wave.open(str(music / 'seek.wav'), 'wb') as audio:
            audio.setnchannels(2)
            audio.setsampwidth(2)
            audio.setframerate(8000)
            audio.writeframes(bytes(8000 * 4 * 120))
        source = (ROOT / 'sim/sdcard/Music/05 - Untagged.mp3').read_bytes()
        if source[:3] == b'ID3':
            source = source[10 + sum((source[6 + i] & 127) << (21 - 7 * i) for i in range(4)):]
        if source[-128:-125] == b'TAG':
            source = source[:-128]
        (music / 'seek.mp3').write_bytes(source * 12)
        (work / 'store').mkdir()
        shutil.copyfile(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy', AETHER_PANEL=panel,
                   AETHER_SIM_SD=str(work / 'sdcard'), AETHER_SIM_STORE=str(work / 'store'),
                   AETHER_SCAN_FEED='/nonexistent', AETHER_SIM_BOARD='v1')
        env.pop('AETHER_KEYBOARD', None)
        if args.shots:
            args.shots.resolve().mkdir(parents=True, exist_ok=True)
            env['AETHER_GALLERY_SHOTS'] = str(args.shots.resolve())
        result = subprocess.run([str(ROOT / 'sim/build/aether_sim'), '--test-nowplaying-seek'],
                                cwd=work, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, timeout=90)
        print(f'{panel}:\n{result.stdout}', flush=True)
        if result.returncode:
            raise SystemExit(result.returncode)
