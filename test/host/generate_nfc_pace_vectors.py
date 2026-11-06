#!/usr/bin/env python3
"""Build a synthetic PACE transcript with affine curve arithmetic and OpenSSL."""
import hashlib
import os
from pathlib import Path
import subprocess

P = int("A9FB57DBA1EEA9BC3E660A909D838D726E3BF623D52620282013481D1F6E5377", 16)
A = int("7D5A0975FC2C3057EEF67530417AFFE7FB8055C126DC5C6CE94A4B44F330B5D9", 16)
G = (int("8BD2AEB9CB7E57CB2C4B482FFC81B7AFB9DE27E1E3BD23C23A4453BD9ACE3262", 16),
     int("547EF835C3DAC4FD97F8461A14611DC9C27745132DED8E545C1D54C72F046997", 16))
OID = bytes.fromhex("04007f00070202040202")
OPENSSL = os.environ.get("OPENSSL", "openssl")


def add(a, b):
    if a is None:
        return b
    if b is None:
        return a
    x, y = a
    u, v = b
    if x == u:
        if y != v or not y:
            return None
        m = (3*x*x+A)*pow(2*y, -1, P) % P
    else:
        m = (v-y)*pow(u-x, -1, P) % P
    w = (m*m-x-u) % P
    return w, (m*(x-w)-y) % P


def mul(n, point):
    result = None
    while n:
        if n & 1:
            result = add(result, point)
        point = add(point, point)
        n >>= 1
    return result


def wire(point):
    return b"\x04" + b"".join(v.to_bytes(32, "big") for v in point)


def aes(key, data, iv=bytes(16)):
    return subprocess.check_output([OPENSSL, "enc", "-aes-128-cbc", "-nopad",
                                    "-K", key.hex(), "-iv", iv.hex()], input=data)


def cmac(key, data):
    output = subprocess.check_output([OPENSSL, "mac", "-macopt", "cipher:aes-128-cbc",
                                     "-macopt", "hexkey:"+key.hex(), "CMAC"], input=data)
    return bytes.fromhex(output.decode())[:8]


def kdf(secret, counter):
    return hashlib.sha1(secret+counter.to_bytes(4, "big")).digest()[:16]


def pad(data):
    data += b"\x80"
    return data+bytes((-len(data)) % 16)


steps = []


def step(tx, rx):
    steps.append((tx.hex(), (rx+b"\x90\x00").hex()))


def ga(send_tag, sent, recv_tag, reply, last=False):
    body = bytes([send_tag, len(sent)])+sent if sent else b""
    tx = bytes([0 if last else 0x10, 0x86, 0, 0, len(body)+2, 0x7c, len(body)])+body+b"\0"
    step(tx, bytes([0x7c, len(reply)+2, recv_tag, len(reply)])+reply)


nonce = bytes(range(16, 32))
scalar = int.from_bytes(bytes([1])*32, "big")
peer_a = 37
peer_b = 73
mapped = add(mul(int.from_bytes(nonce, "big"), G), mul(scalar*peer_a, G))
local = wire(mul(scalar, mapped))
peer = wire(mul(peer_b, mapped))
secret = mul(scalar*peer_b, mapped)[0].to_bytes(32, "big")
enc, mac = kdf(secret, 1), kdf(secret, 2)
step(bytes.fromhex("00a4020c02011c"), b"")
access = bytes.fromhex("31143012060a") + OID + bytes.fromhex("02010202010d")
step(bytes.fromhex("00b0000004"), access[:4])
step(bytes.fromhex("00b0000412"), access[4:])
step(bytes.fromhex("0022c1a412800a")+OID+bytes.fromhex("83010284010d"), b"")
ga(0, b"", 0x80, aes(kdf(b"123456", 3), nonce))
ga(0x81, wire(mul(scalar, G)), 0x82, wire(mul(peer_a, G)))
ga(0x83, local, 0x84, peer)
prefix = bytes.fromhex("7f494f060a")+OID+bytes.fromhex("8641")
ga(0x85, cmac(mac, prefix+peer), 0x86, cmac(mac, prefix+local), last=True)
ssc = 0


def sm(header, selected=b"", length=0, reply=b""):
    global ssc
    ssc += 1
    count = ssc.to_bytes(16, "big")
    header = bytes.fromhex(header)
    odd = header[1] & 1
    body = b""
    if selected:
        encrypted = aes(enc, pad(selected), aes(enc, count))
        body = (bytes([0x85, len(encrypted)]) if odd else bytes([0x87, 1+len(encrypted), 1]))+encrypted
    if length:
        body += bytes.fromhex("9701")+bytes([length])
    body += b"\x8e\x08"+cmac(mac, pad(count+pad(header)+body))
    tx = header+bytes([len(body)])+body+b"\0"
    ssc += 1
    count = ssc.to_bytes(16, "big")
    body = b""
    if reply:
        encrypted = aes(enc, pad(reply), aes(enc, count))
        body = (bytes([0x85, len(encrypted)]) if odd else bytes([0x87, 1+len(encrypted), 1]))+encrypted
    body += bytes.fromhex("99029000")
    step(tx, body+b"\x8e\x08"+cmac(mac, pad(count+body)))


directory = bytes.fromhex("60145F0104303130365F36063034303030305C026175")
sm("0ca4040c", bytes.fromhex("a0000002471001"))
sm("0ca4020c", bytes.fromhex("011e"))
sm("0cb00000", length=4, reply=directory[:4])
sm("0cb00004", length=18, reply=directory[4:])
base_count = len(steps)


def tlv(tag, value):
    assert len(value) < 128
    return bytes.fromhex(tag) + bytes([len(value)]) + value


def read_file(fid, value):
    sm("0ca4020c", bytes.fromhex(fid))
    sm("0cb00000", length=4, reply=value[:4])
    sm("0cb00004", length=len(value)-4, reply=value[4:])


# ICAO Doc 9303 part 10, Appendix A.2, TD3 DG1 example.
mrz = b"P<UTOERIKSSON<<ANNA<MARIA<<<<<<<<<<<<<<<<<<<L898902C<3UTO6908061F9406236ZE184226B<<<<<14"
assert len(mrz) == 88
read_file("0101", tlv("61", tlv("5f1f", mrz)))
# Minimal JPEG header for exercising extraction from an ISO 19794-5 record.
jpeg = bytes.fromhex("ffd8ffc0000b0800b4009001011100")
face = bytearray(32)
face[:4] = (len(face) + len(jpeg)).to_bytes(4, "big")
face[22:26] = bytes.fromhex("009000b4")
fac = b"FAC\0" + b"010\0" + (14 + len(face) + len(jpeg)).to_bytes(4, "big") + b"\0\x01"
read_file("0102", tlv("75", tlv("7f61", tlv("02", b"\x01") +
                              tlv("7f60", tlv("5f2e", fac + face + jpeg)))))
holder_end = len(steps)
ssc = 0
sm("0cb10000", selected=bytes.fromhex("54028000"), length=6, reply=bytes.fromhex("5304deadbeef"))
mrz_password = hashlib.sha1(b"L898902C<369080619406236").digest()
mrz_mse = steps[3][0].replace("83010284", "83010184")
mrz_nonce = "7c128010" + aes(kdf(mrz_password, 3), nonce).hex() + "9000"
Path("test/host/fixtures/nfc-pace-ecdh.h").write_text(
    "/* Synthetic BSI TR-03110 PACE transcript from independent affine math and OpenSSL. */\n"
    "static const Step pace_trace[]={\n"
    + "".join(f'    {{"{tx}","{rx}"}},\n' for tx, rx in steps[:base_count]) + "};\n"
    + "static const Step pace_holder_trace[]={\n"
    + "".join(f'    {{"{tx}","{rx}"}},\n' for tx, rx in steps[base_count:holder_end]) + "};\n"
    + f'static const Step pace_extended_offset={{"{steps[-1][0]}","{steps[-1][1]}"}};\n'
    + f'static const char pace_session_enc[]="{enc.hex()}",pace_session_mac[]="{mac.hex()}";\n'
    + f'static const Step pace_mrz_mse={{"{mrz_mse}","9000"}};\n'
    + f'static const Step pace_mrz_nonce={{"{steps[4][0]}","{mrz_nonce}"}};\n')
