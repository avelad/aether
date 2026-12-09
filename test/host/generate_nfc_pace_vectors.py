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
mrz_head = tlv("61", tlv("5f1f", mrz))[:4]
read_file("0101", tlv("61", tlv("5f1f", mrz)))
# A malformed EF.SOD: Passive Authentication reports it as unsupported.
read_file("011d", tlv("77", bytes.fromhex("30020500")))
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


def der(tag, value):
    n = len(value)
    size = bytes([n]) if n < 128 else bytes([0x81, n]) if n < 256 else bytes([0x82]) + n.to_bytes(2, "big")
    return bytes([tag]) + size + value


# Chip Authentication (BSI TR-03110 part 3 §3.4.1, ICAO 9303-11 §6.2) with
# a chip key on brainpoolP256r1, its domain given as explicit ECParameters.
chip_key = 0x1D2C3B4A5968778695A4B3C2D1E0F00112233445566778899AABBCCDDEEFF00
chip_point = mul(chip_key, G)
explicit = subprocess.check_output([OPENSSL, "ecparam", "-name", "brainpoolP256r1", "-param_enc", "explicit",
                                    "-outform", "DER"])
CA_OID = bytes.fromhex("04007f0007020203 0202".replace(" ", ""))
PK_OID = bytes.fromhex("04007f00070202010 2".replace(" ", ""))
spki = der(0x30, der(0x30, der(0x06, bytes.fromhex("2a8648ce3d0201")) + explicit) +
           der(0x03, b"\0" + wire(chip_point)))
dg14 = der(0x6e, der(0x31, der(0x30, der(0x06, CA_OID) + der(0x02, b"\x01") + der(0x02, b"\x01")) +
                          der(0x30, der(0x06, PK_OID) + spki + der(0x02, b"\x01"))))


def ca_session(enc_key, mac_key, counter, ca_steps, header, selected=b"", le=None, reply=b"", key=None):
    """One secure-messaging exchange; `key` signs the reply when it differs."""
    counter += 1
    count = counter.to_bytes(16, "big")
    header = bytes.fromhex(header)
    body = b""
    if selected:
        encrypted = aes(enc_key, pad(selected), aes(enc_key, count))
        body = bytes([0x87, 1+len(encrypted), 1])+encrypted
    if le is not None:
        body += bytes([0x97, 1, le])
    body += b"\x8e\x08"+cmac(mac_key, pad(count+pad(header)+body))
    tx = header+bytes([len(body)])+body+b"\0"
    counter += 1
    count = counter.to_bytes(16, "big")
    reply_enc, reply_mac = key or (enc_key, mac_key)
    body = b""
    if reply:
        encrypted = aes(reply_enc, pad(reply), aes(reply_enc, count))
        body = bytes([0x87, 1+len(encrypted), 1])+encrypted
    body += bytes.fromhex("99029000")
    ca_steps.append((tx.hex(), (body+b"\x8e\x08"+cmac(reply_mac, pad(count+body))+b"\x90\x00").hex()))
    return counter


ca_steps = []
counter = 0
counter = ca_session(enc, mac, counter, ca_steps, "0c2241a4", der(0x80, CA_OID) + bytes.fromhex("840101"))
ephemeral = wire(mul(scalar, G))
counter = ca_session(enc, mac, counter, ca_steps, "0c860000", der(0x7c, der(0x80, ephemeral)), le=0,
                     reply=bytes.fromhex("7c00"))
shared = mul(scalar, chip_point)[0].to_bytes(32, "big")
ca_enc, ca_mac = kdf(shared, 1), kdf(shared, 2)
counter = ca_session(ca_enc, ca_mac, 0, ca_steps, "0ca4020c", bytes.fromhex("0101"))
ca_session(ca_enc, ca_mac, counter, ca_steps, "0cb00000", le=4, reply=mrz_head)
# A clone without the private key: same files, keys from another scalar.
clone = mul(chip_key + 1, G)
clone_secret = mul(scalar, clone)[0].to_bytes(32, "big")
clone_steps = ca_steps[:3]
ca_session(ca_enc, ca_mac, counter, clone_steps, "0cb00000", le=4, reply=mrz_head,
           key=(kdf(clone_secret, 1), kdf(clone_secret, 2)))
Path("test/host/fixtures/nfc-chip-auth.h").write_text(
    "/* Synthetic Chip Authentication transcript from independent affine math and OpenSSL. */\n"
    f'static const char ca_dg14[]="{dg14.hex()}";\n'
    + "static const Step ca_trace[]={\n"
    + "".join(f'    {{"{tx}","{rx}"}},\n' for tx, rx in ca_steps) + "};\n"
    + f'static const Step ca_clone_read={{"{clone_steps[-1][0]}","{clone_steps[-1][1]}"}};\n')

