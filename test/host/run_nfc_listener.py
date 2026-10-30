#!/usr/bin/env python3
"""Run the actual Flipper Classic listener against independent Crypto1 frames."""
from pathlib import Path
import os,subprocess,tempfile,sys
ROOT=Path(__file__).resolve().parents[2]
lib=ROOT/'libraries/flipper-nfc/lib'
with tempfile.TemporaryDirectory(prefix='aether-classic-listener-') as d:
    work=Path(d)
    includes=[ROOT/'test/host/flipper_host',ROOT/'components/flipper_core/shim',ROOT/'components/flipper_nfc/shim',ROOT/'components/flipper_nfc',lib,lib.parent,lib/'nfc',ROOT/'libraries/flipper-subghz',ROOT/'libraries/flipper-subghz/lib']
    flags=['-include','stdlib.h','-include',str(ROOT/'components/flipper_core/shim/furi.h'),'-std=gnu11','-g','-O1','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined']
    for p in includes:flags+=['-I',str(p)]
    sources=[ROOT/'test/host/test_nfc_listener.c',ROOT/'components/flipper_nfc/flipper_mfc_seed.c',lib/'nfc/protocols/mf_classic/mf_classic_listener.c',lib/'nfc/protocols/mf_classic/mf_classic.c',lib/'nfc/protocols/iso14443_3a/iso14443_3a.c',lib/'nfc/helpers/crypto1.c',lib/'nfc/helpers/nfc_util.c',lib/'nfc/helpers/iso14443_crc.c',lib/'toolbox/bit_buffer.c',lib/'bit_lib/bit_lib.c']
    objects=[]
    for i,src in enumerate(sources):
        obj=work/f'{i}.o';extra=[]
        if src.name in ('mf_classic_listener.c','mf_classic.c'):extra=['-Dmalloc=flipper_core_alloc']
        subprocess.run([os.environ.get('CC','cc'),*flags,*extra,'-c',str(src),'-o',str(obj)],check=True)
        objects.append(str(obj))
    binary=work/'test'
    subprocess.run([os.environ.get('CC','cc'),'-fsanitize=address,undefined',*objects,'-Wl,-dead_strip' if sys.platform=='darwin' else '-Wl,--gc-sections','-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
