#!/usr/bin/env python3
from pathlib import Path
import subprocess,tempfile,sys
sys.dont_write_bytecode=True
from nfc_build import build,ROOT
lib='libraries/flipper-nfc/lib/nfc/'
with tempfile.TemporaryDirectory(prefix='aether-nfcv-',dir='/tmp') as folder:
    binary=build(Path(folder),['test/host/test_nfc_v.c'],[
        'components/app_nfc/nfc_file.c','components/flipper_nfc/flipper_nfc_v_signal.c',
        lib+'helpers/iso13239_crc.c',
        *[lib+f'protocols/{p}/{p}_listener{suffix}.c' for p in ('iso15693_3','slix') for suffix in ('','_i')]],source_options={'slix_listener_i.c':['-include',str(ROOT/'components/flipper_nfc/flipper_nfc_slix_listener.h')]})
    subprocess.run([str(binary),str(ROOT)],check=True,cwd=ROOT)
