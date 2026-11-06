#!/usr/bin/env python3
from pathlib import Path
import subprocess,tempfile,sys
sys.dont_write_bytecode=True
from nfc_build import build
mbed=Path.home()/'.espressif/v5.5.5/esp-idf/components/mbedtls/mbedtls'
with tempfile.TemporaryDirectory(prefix='aether-desfire-',dir='/tmp') as d:
    sources=['components/flipper_nfc/flipper_desfire.c','components/flipper_nfc/flipper_desfire_target.c','components/flipper_nfc/flipper_nfc_isodep.c']
    sources += [str(mbed/'library'/name) for name in ['aes.c','aesce.c','aesni.c','des.c','platform_util.c','constant_time.c']]
    binary=build(Path(d),['test/host/test_nfc_desfire.c'],sources,[str(mbed/'library')])
    fixture=Path(__file__).resolve().parent/'fixtures/desfire-public.nfc'
    subprocess.run([str(binary),str(fixture)],check=True)
