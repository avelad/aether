#!/usr/bin/env python3
from pathlib import Path
import subprocess,tempfile,sys
sys.dont_write_bytecode=True
from nfc_build import build,ROOT
lib='libraries/flipper-nfc/lib/nfc/protocols/mf_ultralight/'
mbed=Path.home()/'.espressif/v5.5.5/esp-idf/components/mbedtls/mbedtls'
with tempfile.TemporaryDirectory(prefix='aether-ultralight-',dir='/tmp') as d:
    binary=build(Path(d),['test/host/test_nfc_ultralight.c'],[
        'components/app_nfc/nfc_file.c','components/flipper_nfc/flipper_nfc_ultralight_i2c.c',
        lib+'mf_ultralight_poller.c',lib+'mf_ultralight_poller_i.c',
        lib+'mf_ultralight_listener.c',lib+'mf_ultralight_listener_i.c',
        str(mbed/'library/des.c'),str(mbed/'library/platform_util.c')],
        ['components/flipper_nfc',str(mbed/'library')],{
        'mf_ultralight_listener.c':['-include',str(ROOT/'components/flipper_nfc/flipper_nfc_ultralight_listener.h')],
        'mf_ultralight_listener_i.c':['-Dmf_ultralight_i2c_provide_page_by_requested=flipper_ultralight_upstream_i2c_page'],
        'mf_ultralight_poller_i.c':['-Dmf_ultralight_poller_read_page_from_sector=flipper_ultralight_upstream_sector_read']})
    subprocess.run([str(binary)],check=True)
