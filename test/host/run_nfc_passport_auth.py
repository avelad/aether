#!/usr/bin/env python3
"""Passive Authentication with ESP-IDF's mbedTLS (default configuration)."""
from pathlib import Path
import os, subprocess, tempfile
ROOT = Path(__file__).resolve().parents[2]
IDF = Path(os.environ.get('IDF_PATH', Path.home() / '.espressif/v5.5.5/esp-idf'))
mbed = IDF / 'components/mbedtls/mbedtls'
cc = os.environ.get('CC', 'cc')
flags = ['-g', '-O1', '-fsanitize=address,undefined', '-I', str(mbed/'include'), '-I', str(mbed/'library'),
         '-I', str(ROOT/'components/board/include'), '-I', str(ROOT/'components/flipper_nfc'), '-I', str(ROOT/'test/host')]
with tempfile.TemporaryDirectory(prefix='aether-pa-') as d:
    objects = []
    sources = sorted((mbed/'library').glob('*.c')) + [ROOT/'components/flipper_nfc/flipper_nfc_passport_auth.c',
               ROOT/'components/flipper_nfc/flipper_nfc_csca_keys.c', ROOT/'test/host/test_nfc_passport_auth.c']
    for i, src in enumerate(sources):
        obj = Path(d)/f'{i}.o'
        own = 'mbedtls' not in src.parts
        subprocess.run([cc, *flags, *(['-Wall', '-Wextra', '-Werror'] if own else ['-w']), '-c', str(src), '-o', str(obj)],
                       check=True)
        objects.append(str(obj))
    binary = Path(d)/'pa-test'
    subprocess.run([cc, '-fsanitize=address,undefined', *objects, '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
