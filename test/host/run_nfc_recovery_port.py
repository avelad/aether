#!/usr/bin/env python3
from pathlib import Path
import subprocess,tempfile,sys
sys.dont_write_bytecode=True
from nfc_build import build
with tempfile.TemporaryDirectory(prefix='aether-recovery-port-',dir='/tmp') as d:
    work=Path(d)
    binary=build(work,['test/host/test_nfc_recovery_port.c'],[
        'components/flipper_nfc/flipper_mfc_recovery.c','components/flipper_nfc/flipper_mfc_prng.c',
        'components/flipper_nfc/flipper_keys_dict.c'],['test/host/nfc_recovery_stubs','components/flipper_nfc'])
    subprocess.run([str(binary),str(work)],check=True)
