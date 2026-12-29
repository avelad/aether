"""Compile the chip-free NFC models and the real Flipper text-format library."""
from pathlib import Path
import os, re, subprocess, sys
ROOT = Path(__file__).resolve().parents[2]
# The ESP-IDF checkout whose mbedTLS the firmware compiles: $IDF_PATH (CI's
# container) or the default install.
IDF = Path(os.environ.get('IDF_PATH', Path.home() / '.espressif/v5.5.5/esp-idf'))
LIB = ROOT/'libraries/flipper-nfc/lib'

def build(work, tests, extra=(), additional_includes=(), source_options=None):
    cmake=(ROOT/'components/flipper_nfc/file_sources.cmake').read_text()
    models=re.search(r'foreach\(model ([^)]+)\)',cmake)[1].split()
    sources=[LIB/f'nfc/protocols/{m}/{m}.c' for m in models]
    sources += [LIB/p for p in re.findall(r'"\$\{FLIPPER_NFC_LIB\}/([^"\n]+\.c)"',cmake) if '${' not in p]
    fmt=(ROOT/'components/flipper_core/format_sources.cmake').read_text()
    sources += [ROOT/'libraries/flipper-subghz/lib'/p for p in re.findall(r'"\$\{FLIPPER_LIB\}/([^"\n]+\.c)"',fmt)]
    sources += [ROOT/p for p in ['components/flipper_core/flipper_furi_string.c',
        'components/flipper_core/flipper_storage.c','sim/flipper_host.c',
        'components/flipper_nfc/flipper_nfc_file.c','components/flipper_nfc/flipper_nfc_v.c','components/flipper_nfc/flipper_nfc_felica.c','components/os_storage/os_save.c',*tests,*extra]]
    includes=['test/host/flipper_host','components/os_storage/include','sim/shims','components/board/include',
        'components/app_nfc','components/flipper_nfc/include','components/flipper_nfc/shim',
        'components/flipper_core/shim','libraries/flipper-nfc/lib','libraries/flipper-nfc/lib/nfc','libraries/flipper-nfc',
        'libraries/flipper-subghz/lib','libraries/flipper-subghz']
    flags=['-D_ATTRIBUTE(x)=__attribute__(x)','-std=gnu2x','-g','-O1','-fsanitize=address,undefined','-ffunction-sections','-fdata-sections']
    for p in [*additional_includes,*includes]: flags+=['-I',str(ROOT/p)]
    flags += ['-I',str(IDF/'components/mbedtls/mbedtls/include')]
    objects=[]
    for i,src in enumerate(sources):
        obj=work/f'{i}.o'
        options=['-Wall','-Wextra','-Werror']
        if 'libraries' in src.parts:
            options=['-w','-Dmalloc=flipper_core_alloc','-include','stdlib.h',
                '-include',str(ROOT/'components/flipper_core/shim/furi.h'),'-include','stdio.h']
        options += (source_options or {}).get(src.name,[])
        subprocess.run([os.environ.get('CC','cc'),*flags,*options,'-c',str(src),'-o',str(obj)],check=True)
        objects.append(str(obj))
    binary=work/'nfc-test'
    subprocess.run([os.environ.get('CC','cc'),'-fsanitize=address,undefined',*objects,
        '-Wl,-dead_strip' if sys.platform=='darwin' else '-Wl,--gc-sections','-lm','-o',str(binary)],check=True)
    return binary
