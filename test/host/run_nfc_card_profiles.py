#!/usr/bin/env python3
"""Verify card fingerprints, captured fields and known Classic key vectors."""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from nfc_build import build

mbed = Path.home() / '.espressif/v5.5.5/esp-idf/components/mbedtls/mbedtls/library'
with tempfile.TemporaryDirectory(prefix='aether-nfc-profiles-') as folder:
    binary = build(Path(folder), ['test/host/test_nfc_card_profiles.c'], [
        'components/app_nfc/nfc_card_profile.c',
        'components/cal_dates/cal_dates.c',
        'components/flipper_nfc/flipper_nfc_profile_keys.c',
        str(mbed / 'sha1.c'), str(mbed / 'platform_util.c'),
    ], ['components/cal_dates/include', str(mbed)])
    subprocess.run([str(binary)], check=True)
