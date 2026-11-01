#!/usr/bin/env python3
from pathlib import Path
import subprocess,tempfile
import sys
sys.dont_write_bytecode=True
from nfc_build import build
with tempfile.TemporaryDirectory(prefix='aether-type4-') as d:
    binary=build(Path(d),['test/host/test_nfc_type4.c'],[
        'components/flipper_nfc/flipper_nfc_type4_data.c','components/flipper_nfc/flipper_nfc_isodep.c'])
    subprocess.run([str(binary)],check=True)
