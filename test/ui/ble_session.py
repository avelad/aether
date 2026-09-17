#!/usr/bin/env python3
"""Check production BLE navigation with acquired radio records and no cache."""
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
capture = root / 'test/ui/fixtures/ble/lpc0654'
scenarios = [
    ('read', True, [], (4, 1, 0, 5, 29)),
    ('back', True, ['--tap', '90,1116'], (0, 2, 0, 0, 0)),
    ('home', True, ['--tap', '267,1116'], (0, 2, 0, 0, 0)),
    ('reentry', True, ['--tap', '90,1116', '--tap', '120,220'], (1, 3, 1, 0, 0)),
    ('rotate-complete', True, ['--rotate-after'], (4, 1, 0, 5, 29)),
    ('rotate-active', False, ['--rotate-after'], (1, 1, 1, 0, 0)),
    ('back-active', False, ['--tap', '90,1116'], (0, 2, 0, 0, 0)),
    ('home-active', False, ['--tap', '267,1116'], (0, 2, 0, 0, 0)),
    ('fresh-process-one', True, [], (1, None, 1, 0, 0)),
    ('fresh-process-two', True, [], (1, None, 1, 0, 0)),
]
process_sequences = []
for name, answered, actions, expected in scenarios:
    with tempfile.TemporaryDirectory(prefix='aether-ble-session-') as temporary:
        work = Path(temporary)
        (work / 'sim/store').mkdir(parents=True)
        shutil.copy(root / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        shutil.copy(capture / 'capture.txt', work / 'capture.txt')
        if answered:
            shutil.copy(capture / 'capture.txt.gatt', work / 'capture.txt.gatt')
        env = dict(os.environ, AETHER_GATT_SEQUENCE_BASE="0", SDL_VIDEODRIVER='dummy', AETHER_PANEL='tft',
                   AETHER_SCAN_FEED=str(work / 'capture.txt'))
        env.pop('AETHER_BLE_SCROLL_EXPORT', None)
        if name.startswith('fresh-process'):
            env.pop('AETHER_GATT_SEQUENCE_BASE', None)
        result = subprocess.run([str(root / 'sim/build/aether_sim'), '--shot',
                                 'ble', str(work / 'screen.bmp'), '--tap',
                                 '120,220', *actions], cwd=work, env=env,
                                capture_output=True, text=True, timeout=45)
        log = result.stdout + result.stderr
        assert result.returncode == 0, log
        match = re.search(r'I ble-session: state (\d+), sequence (\d+), busy (\d+), services (\d+), characteristics (\d+)', log)
        assert match, log
        actual = tuple(map(int, match.groups()))
        assert all(wanted is None or got == wanted for got, wanted in zip(actual, expected)), log
        if name.startswith('fresh-process'):
            assert actual[1] != 1, log
            process_sequences.append(actual[1])
        if name.startswith('rotate'):
            rotation = re.search(r'I ble-rotation: sequence before (\d+), after (\d+)', log)
            assert rotation and rotation[1] == rotation[2], log
        if name.startswith('home'):
            assert 'showing launcher)' in log, log
        print(name + ': pass', flush=True)

assert len(set(process_sequences)) == 2, "restarted processes must use distinct requests"
