#!/usr/bin/env python3
"""Build the pure IR seam and upstream protocols against the existing host shim."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix='aether-ir-test-') as temporary:
    binary=Path(temporary)/'infrared_test'
    sources=list((root/'libraries/flipper-infrared/encoder_decoder').rglob('*.c'))
    command=['cc','-std=gnu11','-O1','-g','-Dmalloc=flipper_core_alloc',
             '-include',str(root/'components/infrared/upstream_alloc.h'),
             '-I'+str(root/'test/host/flipper_host'),'-I'+str(root/'components/infrared/shim'),'-I'+str(root/'components/flipper_core/shim'),
             '-I'+str(root/'components/infrared/include'),'-I'+str(root/'libraries/flipper-infrared/encoder_decoder'),
             str(root/'test/host/test_infrared.c'),str(root/'components/infrared/ir_codec.c'),str(root/'components/infrared/ir_file.c'),
             *(str(p) for p in sources),'-o',str(binary),'-lm']
    subprocess.run(command,cwd=root,check=True)
    subprocess.run([str(binary)],cwd=root,check=True)
