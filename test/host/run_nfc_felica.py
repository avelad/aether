#!/usr/bin/env python3
from pathlib import Path
import subprocess,sys,tempfile
sys.dont_write_bytecode=True
from nfc_build import build,ROOT
mbed=Path.home()/'.espressif/v5.5.5/esp-idf/components/mbedtls/mbedtls'
with tempfile.TemporaryDirectory(prefix='aether-felica-') as folder:
    binary=build(Path(folder),['test/host/test_nfc_felica.c'],
        ['components/app_nfc/nfc_file.c',str(mbed/'library/des.c'),str(mbed/'library/platform_util.c')],
        [str(mbed/'library')])
    fixture=ROOT/'test/host/fixtures/felica-lite-s.nfc'
    lines=fixture.read_text().splitlines()
    truncated=Path(folder)/'truncated.nfc'
    truncated.write_text('\n'.join(line for line in lines if not line.startswith('Block 27:'))+'\n')
    wrong_id=Path(folder)/'wrong-id.nfc'
    wrong_id.write_text(fixture.read_text().replace('UID: 01 ','UID: 02 ',1))
    subprocess.run([str(binary),str(fixture),str(truncated),str(wrong_id)],check=True)
