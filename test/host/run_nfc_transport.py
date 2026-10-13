#!/usr/bin/env python3
"""Exercise the NFC bridge against ST's known-answer commands on V1/V2/AIR."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
stub = ROOT / 'test/host/nfc_transport_stubs'
core = ROOT / 'components/flipper_core/shim'
vendor = ROOT / 'libraries/flipper-nfc/lib/drivers'

with tempfile.TemporaryDirectory(prefix='aether-nfc-transport-') as folder:
    work = Path(folder)
    includes = ['-I', str(stub), '-I', str(core), '-I', str(vendor)]
    obj = work / 'register.o'
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Wextra',
                    '-Werror', '-fsanitize=address,undefined',
                    *includes, '-c', str(vendor / 'st25r3916_reg.c'),
                    '-o', str(obj)], check=True)
    for variant, defines in (
        ('v1', ['-DCONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4=1']),
        ('v2', ['-DCONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4=1',
                '-DCONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2=1']),
        ('air', ['-DCONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR=1']),
    ):
        binary = work / variant
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall',
                        '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        *includes, *defines,
                        str(ROOT / 'components/flipper_nfc/flipper_hal_spi.cpp'),
                        str(ROOT / 'test/host/test_nfc_transport.cpp'), str(obj),
                        '-o', str(binary)], check=True)
        print(f'{variant}:', flush=True)
        subprocess.run([str(binary)], check=True)
