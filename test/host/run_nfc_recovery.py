#!/usr/bin/env python3
from pathlib import Path
import os,subprocess,tempfile
ROOT=Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix='aether-nfc-recovery-') as d:
    binary=Path(d)/'test'
    subprocess.run([os.environ.get('CC','cc'),'-std=gnu11','-Wall','-Wextra','-Werror','-O3',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'components/flipper_nfc/include'),
        str(ROOT/'test/host/test_nfc_recovery.c'),str(ROOT/'components/flipper_nfc/flipper_nested_solver.c'),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True,timeout=180)
