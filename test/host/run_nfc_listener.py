#!/usr/bin/env python3
"""Run the actual Flipper Classic listener against independent Crypto1 frames."""
from pathlib import Path
import subprocess,sys,tempfile
sys.path.insert(0,str(Path(__file__).resolve().parent))
from nfc_build import build
# nfc_build links the protocol models with the real FuriString and
# flipper_format: their load/save functions stay referenced on Linux, where
# ASan registers every global and --gc-sections keeps the tables that name them.
nfc='libraries/flipper-nfc/lib/nfc'
with tempfile.TemporaryDirectory(prefix='aether-classic-listener-') as d:
    binary=build(Path(d),['test/host/test_nfc_listener.c'],[
        'components/flipper_nfc/flipper_mfc_seed.c',
        f'{nfc}/protocols/mf_classic/mf_classic_listener.c',
        f'{nfc}/helpers/crypto1.c',f'{nfc}/helpers/nfc_util.c',f'{nfc}/helpers/iso14443_crc.c'],
        additional_includes=['components/flipper_nfc'])
    subprocess.run([str(binary)],check=True)
