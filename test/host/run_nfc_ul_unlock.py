#!/usr/bin/env python3
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
IDF = Path(os.environ.get('IDF_PATH', Path.home() / '.espressif/v5.5.5/esp-idf'))
mbed = IDF / 'components/mbedtls/mbedtls'
with tempfile.TemporaryDirectory(prefix='aether-ul-unlock-') as folder:
    binary = Path(folder) / 'test'
    subprocess.run([
        os.environ.get('CC', 'cc'), '-std=gnu11', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined',
        '-I', 'sim/shims', '-I', 'components/board/include',
        '-I', 'components/flipper_nfc/include', '-I', str(mbed / 'include'),
        '-I', str(mbed / 'library'),
        'test/host/test_nfc_ul_unlock.c', 'components/flipper_nfc/flipper_nfc_ul_unlock.c',
        str(mbed / 'library/sha1.c'), str(mbed / 'library/platform_util.c'),
        '-o', str(binary),
    ], cwd=root, check=True)
    subprocess.run([str(binary)], check=True)
