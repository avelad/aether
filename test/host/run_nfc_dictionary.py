#!/usr/bin/env python3
"""Verify dictionary editing against the real assets and reader file paths."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
port = root / 'components/flipper_nfc'
with tempfile.TemporaryDirectory(prefix='aether-nfc-dictionaries-') as folder:
    work = Path(folder)
    binary = work / 'test'
    subprocess.run([
        os.environ.get('CC', 'cc'), '-std=gnu11', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-pthread', '-DAETHER_SIM',
        f'-DAETHER_NFC_ASSET_DIR="{root / "libraries/flipper-nfc/assets"}"',
        f'-DNFC_DICTIONARY_DIR="{work / "nfc"}"',
        '-I', str(port / 'include'), '-I', str(port / 'shim'),
        str(root / 'test/host/test_nfc_dictionary.c'), str(port / 'flipper_keys_dict.c'),
        '-o', str(binary),
    ], check=True)
    subprocess.run([str(binary)], check=True)
