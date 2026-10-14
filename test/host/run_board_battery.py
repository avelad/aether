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
                        '-Wextra', '-Werror', '-pthread', '-fsanitize=address,undefined',
                        '-I', str(ROOT / 'test/host/battery_stubs'),
                        '-I', str(ROOT / 'sim/shims'),
                        '-I', str(ROOT / 'components/board'),
                        '-I', str(ROOT / 'components/board/include'), *defines,
                        '-I', str(ROOT / 'libraries/cpp_bus_driver/src'),
                        str(ROOT / 'components/board/board_battery_axp517.cpp'),
                        str(ROOT / 'components/board/board_axp517_power.cpp'),
                        str(ROOT / 'libraries/cpp_bus_driver/src/chip/i2c/axp517_sink.cpp'),
                        str(ROOT / 'test/host/battery_test_pmu.cpp'),
                        str(ROOT / 'test/host/test_board_battery.cpp'),
                        '-o', binary], check=True)
        scenarios = ('normal', 'missing', 'init', 'task') + (('pd',) if variant == 'v2' else ())
        for scenario in scenarios:
            print(f'{variant}/{scenario}:', flush=True)
            subprocess.run([binary, scenario], check=True)
    binary = str(Path(folder) / 'power')
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-Wextra',
                    '-Werror', '-fsanitize=address,undefined',
                    '-I', str(ROOT / 'test/host/battery_stubs'),
                    '-I', str(ROOT / 'sim/shims'), '-I', str(ROOT / 'components/board'),
                    '-I', str(ROOT / 'libraries/cpp_bus_driver/src'),
                    str(ROOT / 'components/board/board_axp517_power.cpp'),
                    str(ROOT / 'libraries/cpp_bus_driver/src/chip/i2c/axp517_sink.cpp'),
                    str(ROOT / 'test/host/battery_test_pmu.cpp'),
                    str(ROOT / 'test/host/test_board_axp517_power.cpp'),
                    '-o', binary], check=True)
    subprocess.run([binary], check=True)
