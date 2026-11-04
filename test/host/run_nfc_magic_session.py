#!/usr/bin/env python3
from pathlib import Path
import subprocess,tempfile,sys
sys.dont_write_bytecode=True
from nfc_build import build
with tempfile.TemporaryDirectory(prefix='aether-magic-session-',dir='/tmp') as d:
    binary=build(Path(d),['test/host/test_nfc_magic_session.c'],[
        'components/flipper_nfc/flipper_nfc_magic_data.c',
        'libraries/flipper-nfc/lib/nfc/helpers/iso14443_crc.c'],
        ['test/host/nfc_recovery_stubs','components/flipper_nfc'])
    subprocess.run([str(binary)],check=True)
