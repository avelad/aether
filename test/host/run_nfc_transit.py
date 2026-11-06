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
    clipper = (fixtures / 'transit-clipper.nfc').read_text()
    partial = Path(folder) / 'clipper-mobile-partial.nfc'
    mobile = clipper.replace('90 11 F2', '91 11 F2').replace('9011f2', '9111f2')
    partial.write_text('\n'.join(line for line in mobile.replace('File 2 Type: 01', 'File 2 Type: 00')
                                 .splitlines() if 'File 14:' not in line) + '\n')
    full = Path(folder) / 'clipper-full-history.nfc'
    prefix, history = clipper.rsplit('File 14: ', 1)
    record = bytes.fromhex(history)[:32].hex(' ').upper()
    prefix = '\n'.join(line if 'File 6: ' not in line else
                       'Application 9011f2 File 6: ' + bytes(range(16)).hex(' ').upper()
                       for line in prefix.split('\n'))
    full.write_text(prefix + 'File 14: ' + ' '.join([record] * 16) + '\n')
    names = ('bip', 'troika', 'opal', 'itso', 'clipper', 'podorozhnik', 'myki', 'tianjin',
             'moscow-social', 'zaragoza', 'lazo', 'zaragoza-personal',
             'renfe-valencia', 'tmobilitat', 'crtm')
    madrid = (fixtures / 'transit-crtm.nfc').read_text()
    wrong_madrid = Path(folder) / 'same-aid.nfc'
    wrong_madrid.write_text(madrid.replace('File 6 Size: 16', 'File 6 Size: 18'))
    incomplete_madrid = Path(folder) / 'missing-file.nfc'
    incomplete_madrid.write_text(madrid.replace(' 09 0A 0B\n', ' 09 0A\n').split('Application 000001 File 11 Type:')[0])
    nol = (fixtures / 'transit-nol.nfc').read_text()
    wrong_nol = Path(folder) / 'nol-without-network.nfc'
    wrong_nol.write_text(nol.replace('Application Count: 2', 'Application Count: 1')
                         .replace('FF FF FF 00 40 78', 'FF FF FF').split('Application 004078')[0])
    subprocess.run([str(binary), *(str(fixtures / f'transit-{name}.nfc')
                                   for name in names[:6]),
                    str(wrong_type), str(unread), str(partial), str(full),
                    *(str(fixtures / f'transit-{name}.nfc') for name in names[6:]),
                    str(wrong_madrid), str(incomplete_madrid),
                    *(str(fixtures / f'transit-{name}.nfc') for name in
                      ('renfe','intertic','nol','tmoney','suica','octopus','navigo','opus','rav-kav')),
                    str(wrong_nol), *(str(fixtures / f'transit-{name}-content.nfc') for name in ('navigo','opus','rav-kav'))],
                   check=True)
