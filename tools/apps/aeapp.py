#!/usr/bin/env python3
"""Make, sign and check .aeapp packages (components/aeapp/include/aeapp.h).

usage:
  aeapp.py keygen <key.secret>                 write a new 32-byte Ed25519 seed (hex)
  aeapp.py pubkey <key.secret>                 print its public key (hex)
  aeapp.py pack <app_dir> <out.aeapp> --key <key.secret>
                                               manifest.json, the code and icon.png from
                                               <app_dir>, signed
  aeapp.py verify <pkg.aeapp> [--trust <hex>]...
  aeapp.py list <pkg.aeapp>

The key may also come from the environment, AETHER_APP_KEY (the hex seed), so
CI can sign without writing it to disk. <app_dir> holds manifest.json and
app.elf (the device) or app.so (the simulator), and optionally icon.png.

Ed25519 here is RFC 8032 section 6's reference code: slow, and fine for one
signature. test/host/test_aeapp.py checks it against the RFC's vectors.
"""
import hashlib
import json
import os
import struct
import sys
from pathlib import Path

MAGIC = b'AEAPP\x1a'
SIG_MAGIC = b'AESIG\x1a'
FORMAT = 1
DOMAIN = b'AEAPP-SIG-v1'
TRAILER = 104
FILES = ('manifest.json', 'app.elf', 'app.so', 'icon.png')

# --- RFC 8032, section 6 ------------------------------------------------------

p = 2**255 - 19
q = 2**252 + 27742317777372353535851937790883648493


def sha512(s):
    return hashlib.sha512(s).digest()


def modp_inv(x):
    return pow(x, p - 2, p)


d = -121665 * modp_inv(121666) % p


def point_add(P, Q):
    A, B = (P[1] - P[0]) * (Q[1] - Q[0]) % p, (P[1] + P[0]) * (Q[1] + Q[0]) % p
    C, D = 2 * P[3] * Q[3] * d % p, 2 * P[2] * Q[2] % p
    E, F, G, H = B - A, D - C, D + C, B + A
    return (E * F, G * H, F * G, E * H)


def point_mul(s, P):
    Q = (0, 1, 1, 0)
    while s > 0:
        if s & 1:
            Q = point_add(Q, P)
        P = point_add(P, P)
        s >>= 1
    return Q


def point_equal(P, Q):
    if (P[0] * Q[2] - Q[0] * P[2]) % p != 0:
        return False
    return (P[1] * Q[2] - Q[1] * P[2]) % p == 0


modp_sqrt_m1 = pow(2, (p - 1) // 4, p)


def recover_x(y, sign):
    if y >= p:
        return None
    x2 = (y * y - 1) * modp_inv(d * y * y + 1)
    if x2 == 0:
        return None if sign else 0
    x = pow(x2, (p + 3) // 8, p)
    if (x * x - x2) % p != 0:
        x = x * modp_sqrt_m1 % p
    if (x * x - x2) % p != 0:
        return None
    if (x & 1) != sign:
        x = p - x
    return x


g_y = 4 * modp_inv(5) % p
g_x = recover_x(g_y, 0)
G = (g_x, g_y, 1, g_x * g_y % p)


def point_compress(P):
    zinv = modp_inv(P[2])
    x, y = P[0] * zinv % p, P[1] * zinv % p
    return int.to_bytes(y | ((x & 1) << 255), 32, 'little')


def point_decompress(s):
    if len(s) != 32:
        raise ValueError('bad point')
    y = int.from_bytes(s, 'little')
    sign = y >> 255
    y &= (1 << 255) - 1
    x = recover_x(y, sign)
    return None if x is None else (x, y, 1, x * y % p)


def secret_expand(secret):
    if len(secret) != 32:
        raise ValueError('bad secret')
    h = sha512(secret)
    a = int.from_bytes(h[:32], 'little')
    a &= (1 << 254) - 8
    a |= (1 << 254)
    return (a, h[32:])


def secret_to_public(secret):
    a, _ = secret_expand(secret)
    return point_compress(point_mul(a, G))


def sign(secret, msg):
    a, prefix = secret_expand(secret)
    A = point_compress(point_mul(a, G))
    r = int.from_bytes(sha512(prefix + msg), 'little') % q
    R = point_compress(point_mul(r, G))
    h = int.from_bytes(sha512(R + A + msg), 'little') % q
    s = (r + h * a) % q
    return R + int.to_bytes(s, 32, 'little')


def verify(public, msg, signature):
    if len(public) != 32 or len(signature) != 64:
        return False
    A = point_decompress(public)
    if not A:
        return False
    R = point_decompress(signature[:32])
    if not R:
        return False
    s = int.from_bytes(signature[32:], 'little')
    if s >= q:
        return False
    h = int.from_bytes(sha512(signature[:32] + public + msg), 'little') % q
    return point_equal(point_mul(s, G), point_add(R, point_mul(h, A)))

# --- the package --------------------------------------------------------------


def signed_message(content):
    return DOMAIN + hashlib.sha512(content).digest()


def build(entries, secret):
    """entries: [(name, bytes)] in order. The whole signed package."""
    out = bytearray(MAGIC + struct.pack('<HII', FORMAT, len(entries), 0))
    for name, data in entries:
        n = name.encode()
        out += struct.pack('<H', len(n)) + n + struct.pack('<I', len(data)) + data
    public = secret_to_public(secret)
    sig = sign(secret, signed_message(bytes(out)))
    return bytes(out) + SIG_MAGIC + struct.pack('<H', FORMAT) + public + sig


def parse(data):
    """(entries [(name, bytes)], public key, signature, content) or ValueError."""
    if len(data) < 16 + TRAILER or data[:6] != MAGIC:
        raise ValueError('not an .aeapp package')
    fmt, count, zero = struct.unpack_from('<HII', data, 6)
    if fmt != FORMAT or zero != 0:
        raise ValueError(f'format {fmt} is not {FORMAT}')
    end = len(data) - TRAILER
    t = data[end:]
    if t[:6] != SIG_MAGIC or struct.unpack_from('<H', t, 6)[0] != FORMAT:
        raise ValueError('no signature trailer')
    off, entries = 16, []
    for _ in range(count):
        (n,) = struct.unpack_from('<H', data, off)
        name = data[off + 2:off + 2 + n].decode()
        (size,) = struct.unpack_from('<I', data, off + 2 + n)
        off += 2 + n + 4
        entries.append((name, data[off:off + size]))
        off += size
    if off != end:
        raise ValueError('entries do not fill the package')
    return entries, t[8:40], t[40:104], data[:end]


def read_secret(path):
    hexed = os.environ.get('AETHER_APP_KEY') if path is None else Path(path).read_text().strip()
    if not hexed:
        sys.exit('no key: --key <file> or AETHER_APP_KEY')
    secret = bytes.fromhex(hexed.strip())
    if len(secret) != 32:
        sys.exit('the key is 32 bytes of hex')
    return secret


def categories():
    """The store's category ids (sdk/categories.txt), beside this file in an
    SDK or under sdk/ in the repository; empty if neither is there."""
    here = Path(__file__).resolve().parent
    for f in (here / 'categories.txt', here.parents[1] / 'sdk' / 'categories.txt'):
        if f.is_file():
            return [l.strip() for l in f.read_text().splitlines() if l.strip() and not l.startswith('#')]
    return []


def check_category(manifest, where):
    """Exits unless the manifest names one of the store's categories."""
    known = categories()
    if known and manifest.get('category') not in known:
        sys.exit(f'{where}: "category" must be one of {", ".join(known)} (sdk/categories.txt)')


def main():
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__)
    cmd = a.pop(0)
    if cmd == 'keygen' and len(a) == 1:
        out = Path(a[0])
        if out.exists():
            sys.exit(f'{out} exists: not overwriting a key')
        fd = os.open(out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, 'w') as f:
            f.write(os.urandom(32).hex() + '\n')
        print(secret_to_public(read_secret(out)).hex())
    elif cmd == 'pubkey' and len(a) == 1:
        print(secret_to_public(read_secret(a[0])).hex())
    elif cmd == 'pack' and len(a) >= 2:
        src, out = Path(a[0]), Path(a[1])
        key = a[a.index('--key') + 1] if '--key' in a else None
        manifest = json.loads((src / 'manifest.json').read_text())
        check_category(manifest, src / 'manifest.json')
        if out.stem != manifest.get('id'):
            sys.exit(f'{out.name}: a package is named after its id, {manifest.get("id")}.aeapp')
        entries = [(f, (src / f).read_bytes()) for f in FILES if (src / f).is_file()]
        if not any(f in ('app.elf', 'app.so') for f, _ in entries):
            sys.exit(f'{src}: no app.elf or app.so')
        out.write_bytes(build(entries, read_secret(key)))
        print(f'{out}: {out.stat().st_size} bytes, {", ".join(f for f, _ in entries)}')
    elif cmd == 'verify' and len(a) >= 1:
        entries, public, sig, content = parse(Path(a[0]).read_bytes())
        trusted = [a[i + 1] for i, x in enumerate(a) if x == '--trust']
        ok = verify(public, signed_message(content), sig)
        print(f'{a[0]}: key {public.hex()}, signature {"good" if ok else "BAD"}')
        if not ok or (trusted and public.hex() not in trusted):
            sys.exit(1)
    elif cmd == 'list' and len(a) == 1:
        entries, public, _, _ = parse(Path(a[0]).read_bytes())
        for name, data in entries:
            print(f'{len(data):>9}  {name}')
        print(f'key {public.hex()}')
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
