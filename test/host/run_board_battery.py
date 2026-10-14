#!/usr/bin/env python3
"""Exercise the production AXP517 reader/worker for V2 and AIR, without I2C."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix='aether-battery-test-') as folder:
    for variant, defines in (
        ('v2', ['-DCONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4=1',
                '-DCONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2=1']),
        ('air', ['-DCONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR=1']),
    ):
        binary = str(Path(folder) / variant)
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall',
                        '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-I', str(ROOT / 'test/host/battery_stubs'),
                        '-I', str(ROOT / 'sim/shims'),
                        '-I', str(ROOT / 'components/board'),
                        '-I', str(ROOT / 'components/board/include'), *defines,
                        str(ROOT / 'components/board/board_battery_axp517.cpp'),
                        str(ROOT / 'test/host/test_board_battery.cpp'),
                        '-o', binary], check=True)
        for scenario in ('normal', 'missing', 'init', 'task'):
            print(f'{variant}/{scenario}:', flush=True)
            subprocess.run([binary, scenario], check=True)
