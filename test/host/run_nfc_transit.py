#!/usr/bin/env python3
"""Test decoded transport fields against independently authored native records."""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from nfc_build import ROOT, build

with tempfile.TemporaryDirectory(prefix='aether-transit-') as folder:
    binary = build(Path(folder), ['test/host/test_nfc_transit.c'], [
        'components/app_nfc/nfc_file.c',
        'components/app_nfc/nfc_transit.c',
        'components/cal_dates/cal_dates.c',
    ], ['components/cal_dates/include'])
    fixtures = ROOT / 'test/host/fixtures'
    opal = (fixtures / 'transit-opal.nfc').read_text()
    wrong_type = Path(folder) / 'backup.nfc'
    wrong_type.write_text(opal.replace('File 7 Type: 00', 'File 7 Type: 01'))
    unread = Path(folder) / 'unread.nfc'
    unread.write_text('\n'.join(line for line in opal.splitlines() if 'File 7:' not in line) + '\n')
    subprocess.run([str(binary), *(str(fixtures / f'transit-{name}.nfc')
                                   for name in ('bip', 'troika', 'opal', 'itso')),
                    str(wrong_type), str(unread)], check=True)
