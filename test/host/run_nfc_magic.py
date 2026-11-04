#!/usr/bin/env python3
from pathlib import Path
import subprocess,tempfile,sys
sys.dont_write_bytecode=True
from nfc_build import build
with tempfile.TemporaryDirectory(prefix='aether-nfc-magic-',dir='/tmp') as d:
    binary=build(Path(d),['test/host/test_nfc_magic.c'],[
        'components/flipper_nfc/flipper_nfc_magic_data.c','components/flipper_nfc/flipper_nfc_magic_gen2.c'])
    subprocess.run([str(binary)],check=True)
