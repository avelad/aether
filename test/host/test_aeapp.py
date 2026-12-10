#!/usr/bin/env python3
"""The .aeapp format, both ends.

tools/apps/aeapp.py's Ed25519 against RFC 8032 section 7.1 and, where the
local OpenSSL has Ed25519, against OpenSSL's signature of a package; then
components/aeapp (C, on the vendored Ed25519) against packages written here:
good, tampered, signed by another key and six malformed ones."""
import hashlib
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / 'tools/apps'))
import aeapp  # noqa: E402

RFC = [  # secret, public, message, signature
    ('9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60',
     'd75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a', '',
     'e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b'),
    ('4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb',
     '3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c', '72',
     '92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00'),
    ('c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7',
     'fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025', 'af82',
     '6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a'),
]
fail = 0


def check(what, ok):
    global fail
    print(f'  {"ok  " if ok else "FAIL"} {what}')
    fail += not ok


for i, (sk, pk, m, sig) in enumerate(RFC, 1):
    sk, pk, m, sig = map(bytes.fromhex, (sk, pk, m, sig))
    check(f'RFC 8032 TEST {i}: public key', aeapp.secret_to_public(sk) == pk)
    check(f'RFC 8032 TEST {i}: signature', aeapp.sign(sk, m) == sig)

secret = bytes.fromhex(RFC[1][0])
public = bytes.fromhex(RFC[1][1])
manifest = b'{"id": "good", "api": "1.0", "name": "Good"}'
code = bytes(range(250)) * 4
good = aeapp.build([('manifest.json', manifest), ('app.elf', code)], secret)
entries, key, sig, content = aeapp.parse(good)
check('parse returns the entries', entries == [('manifest.json', manifest), ('app.elf', code)] and key == public)

with tempfile.TemporaryDirectory(prefix='aether-aeapp-') as t:
    d = Path(t)
    (d / 'good.aeapp').write_bytes(good)
    # OpenSSL, independently: the trailer's signature over DOMAIN + SHA-512.
    if shutil.which('openssl'):
        (d / 'pub.der').write_bytes(bytes.fromhex('302a300506032b6570032100') + public)
        (d / 'msg').write_bytes(aeapp.DOMAIN + hashlib.sha512(content).digest())
        (d / 'sig').write_bytes(sig)
        r = subprocess.run(['openssl', 'pkeyutl', '-verify', '-pubin', '-keyform', 'DER', '-inkey', str(d / 'pub.der'),
                            '-rawin', '-in', str(d / 'msg'), '-sigfile', str(d / 'sig')], capture_output=True)
        check('OpenSSL verifies the package signature', r.returncode == 0)
    t1 = bytearray(good)
    t1[16 + 2 + 13 + 4 + len(manifest) + 2 + 7 + 4 + 500] ^= 1  # a byte of app.elf
    (d / 'tampered.aeapp').write_bytes(t1)
    (d / 'foreign.aeapp').write_bytes(aeapp.build([('manifest.json', manifest), ('app.elf', code)],
                                                  bytes.fromhex(RFC[2][0])))
    (d / 'truncated.aeapp').write_bytes(good[:len(good) - 105] + good[-104:])
    (d / 'duplicate.aeapp').write_bytes(aeapp.build([('app.elf', b'a'), ('app.elf', b'b')], secret))
    (d / 'badname.aeapp').write_bytes(aeapp.build([('../app.elf', b'a')], secret))
    newer = bytearray(good)
    newer[6:8] = struct.pack('<H', 2)
    (d / 'newer.aeapp').write_bytes(newer)
    (d / 'short.aeapp').write_bytes(good[:100])
    over = bytearray(aeapp.build([('app.elf', b'abcd')], secret))
    over[16 + 2 + 7:16 + 2 + 7 + 4] = struct.pack('<I', 0xFFFFFF00)  # size past the end
    (d / 'overrun.aeapp').write_bytes(over)

    exe = d / 'test_aeapp'
    crypto = root / 'libraries/meshtastic-crypto'
    objs = []
    units = [crypto / f'{u}.cpp' for u in ('Ed25519', 'Curve25519', 'SHA512', 'Hash', 'Crypto', 'BigNumberUtil')]
    for src in units + [root / 'test/host/aeapp_stubs/rng_stub.cpp']:
        o = d / f'{src.stem}.o'
        # -w for the vendored units only: they are upstream's, verbatim.
        warn = ['-w'] if src.parent == crypto else ['-Wall', '-Wextra', '-Werror']
        subprocess.run(['c++', '-std=c++17', '-O1', *warn, '-I', str(crypto), '-c', str(src), '-o', str(o)], check=True)
        objs.append(str(o))
    subprocess.run(['c++', '-std=c++17', '-O1', '-Wall', '-Wextra', '-Werror', '-I', str(crypto),
                    '-I', str(root / 'components/aeapp/include'), '-c', str(root / 'components/aeapp/aeapp_sig.cpp'),
                    '-o', str(d / 'aeapp_sig.o')], check=True)
    subprocess.run(['cc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-I', str(root / 'components/aeapp/include'),
                    str(root / 'test/host/test_aeapp.c'), str(root / 'components/aeapp/aeapp.c'),
                    str(d / 'aeapp_sig.o'), *objs, '-lc++' if sys.platform == 'darwin' else '-lstdc++',
                    '-o', str(exe)], check=True)
    r = subprocess.run([str(exe), str(d), public.hex()])
    fail += r.returncode != 0

print('aeapp (python): all passed' if not fail else f'aeapp: {fail} FAILED')
sys.exit(1 if fail else 0)
