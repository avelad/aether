#!/usr/bin/env python3
from pathlib import Path
import subprocess,tempfile
import sys
sys.dont_write_bytecode=True
from nfc_build import build
mbed=Path.home()/'.espressif/v5.5.5/esp-idf/components/mbedtls/mbedtls'
with tempfile.TemporaryDirectory(prefix='aether-type4-') as d:
    binary=build(Path(d),['test/host/test_nfc_type4.c','test/host/test_nfc_select.c'],[
        'components/flipper_nfc/flipper_nfc_select.c',
        'components/flipper_nfc/flipper_nfc_type4_data.c','components/flipper_nfc/flipper_nfc_isodep.c',
        'components/flipper_nfc/flipper_desfire.c','components/flipper_nfc/flipper_nfc_bac.c',
        'components/flipper_nfc/flipper_nfc_pace.c','components/flipper_nfc/flipper_nfc_passport.c',
        'components/flipper_nfc/flipper_nfc_passport_auth.c','components/flipper_nfc/flipper_nfc_csca_keys.c',
        'components/flipper_nfc/flipper_nfc_chip_auth.c',
        'components/flipper_nfc/flipper_ndef_target.c','components/flipper_nfc/flipper_desfire_target.c',
        *[str(path) for path in sorted((mbed/'library').glob('*.c'))]],additional_includes=[str(mbed/'library')])
    subprocess.run([str(binary)],check=True)
