#!/usr/bin/env python3
"""Verify reset UI, cancellation and actual erasure with isolated simulator data."""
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
binary = str(args.sim.resolve())
for panel in ('amoled', 'tft'):
    with tempfile.TemporaryDirectory(prefix='aether-reset-') as directory:
        work = Path(directory)
        card = work / 'sdcard'
        store = work / 'store'
        card.mkdir()
        store.mkdir()
        (card / 'keep.txt').write_bytes(b'card contents must survive\n')
        (store / 'keep.txt').write_bytes(b'internal contents must survive\n')
        # NVS values are independent fixtures, not serialized by the reset code.
        fixture = 'setup\tdone\ti\t1\ni18n\tlang\ti\t0\nreset_test\tkeep\ti\t731\n'
        nvs = work / 'sim_nvs.txt'
        nvs.write_text(fixture)
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                   AETHER_PANEL=panel, AETHER_SIM_SD=str(card),
                   AETHER_SIM_STORE=str(store), AETHER_SCAN_FEED='/nonexistent')
        shots = args.shots.resolve() / panel if args.shots else work / 'shots'
        shots.mkdir(parents=True, exist_ok=True)
        env['AETHER_RESET_SHOTS'] = str(shots)
        result = subprocess.run([binary, '--test-settings'], cwd=work, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, timeout=240)
        (shots / 'test.log').write_text(result.stdout)
        if result.returncode:
            print(result.stdout)
            raise SystemExit(result.returncode)
        print(f'{panel}: {result.stdout.splitlines()[-1]}', flush=True)
        for wide in (False, True):
            nvs.write_text(fixture)
            command = [binary, '--shot', 'settings', str(work / 'unused.bmp')]
            if wide:
                command.append('--landscape')
            command += ['--click', 'Factory reset', '--click', 'Reset settings', '--click', 'Reset']
            result = subprocess.run(command, cwd=work, env=env, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True, timeout=60)
            assert result.returncode == 0 and 'esp_restart()' in result.stdout, result.stdout
            assert not nvs.exists(), 'Reset must erase saved settings before restarting'
            assert (card / 'keep.txt').read_bytes() == b'card contents must survive\n'
            assert (store / 'keep.txt').read_bytes() == b'internal contents must survive\n'
            print(f'{panel}/{"landscape" if wide else "portrait"}: reset erases NVS, '
                  'restarts and preserves internal/card files', flush=True)
