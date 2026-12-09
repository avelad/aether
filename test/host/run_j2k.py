#!/usr/bin/env python3
"""Build img_j2k with OpenJPEG's sources (components/img_j2k/sources.cmake) and run its vectors."""
from pathlib import Path
import os, re, subprocess, sys, tempfile
ROOT = Path(__file__).resolve().parents[2]
cmake = (ROOT/'components/img_j2k/sources.cmake').read_text()
names = re.search(r'foreach\(name ([^)]+)\)', cmake)[1].split()
lib = ROOT/'libraries/openjpeg/src/lib/openjp2'
flags = ['-g', '-O1', '-fsanitize=address,undefined', '-DOPJ_STATIC',
         '-I', str(ROOT/'components/img_j2k/include'), '-I', str(ROOT/'components/img_j2k/config'), '-I', str(lib)]
cc = os.environ.get('CC', 'cc')
with tempfile.TemporaryDirectory(prefix='aether-j2k-') as d:
    objects = []
    for i, src in enumerate([*(lib/f'{n}.c' for n in names), ROOT/'components/img_j2k/img_j2k.c', ROOT/'test/host/test_j2k.c']):
        obj = Path(d)/f'{i}.o'
        own = 'libraries' not in src.parts
        subprocess.run([cc, *flags, *(['-Wall', '-Wextra', '-Werror'] if own else ['-w']),
                        '-I', str(ROOT/'test/host'), '-c', str(src), '-o', str(obj)], check=True)
        objects.append(str(obj))
    binary = Path(d)/'j2k-test'
    subprocess.run([cc, '-fsanitize=address,undefined', *objects, '-lm', '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
