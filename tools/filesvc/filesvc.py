#!/usr/bin/env python3
"""The microSD of an Aether device, over its USB serial port (docs/FILE-SERVICE.md).

usage: filesvc.py [--port <dev>] [--baud auto|<rate>] <command> [args]

  hello                     what the device is; no access needed
  ls [path]                 list a directory ("" is the card's root)
  get <path> <local>        copy a file off the card, checked by SHA-256
  put <local> <path>        copy a file onto the card, checked by SHA-256
  rm <path>                 delete a file or an empty directory
  mkdir <path>              make a directory (and its parents)
  mv <from> <to>            rename
  install <app.aeapp>       put a package in apps/ under its own name
  install <dir>             put an unsigned app directory (manifest.json, app.elf or
                            the simulator's app.so, icon.png) in apps/<its manifest's
                            id>/, in one connection

  firmware <image.bin>      install a system image (aether.bin): the device asks, writes
                            it into its other slot and restarts into it
  notice                    show the "about to be installed" notice, as the web page does
                            before the ROM loader writes the chip

Paths are relative to the card, '/'-separated. The first command that needs
access asks for it on the device's screen; answer there. Without --port, the
only USB serial port present is used.

Opening the port leaves DTR and RTS released: on V1 the bridge's RTS holds the
P4 in reset, so a port opened with them asserted keeps the board off. Opening
it still restarts V1 once (the bridge pulses RTS as the port opens); the
client waits for the device to answer before it asks for anything.

Every link starts at 115200. With --baud auto (the default) the client then
asks for the fastest rate the device offers that answers (BAUD), changes the
open port's speed in place, and goes back to 115200 before closing; a rate that
does not answer costs a few seconds and the next one is tried. --baud 115200
stays at the start rate.
"""
import hashlib
import json
import os
import struct
import sys
import time
import zlib
from pathlib import Path

PROTO = 1
DATA_MAX = 4096
WINDOW = 3  # requests in flight while writing; the device buffers 16 KB

HELLO, ACCESS = 0x01, 0x02
LIST, STAT, READ, PUT_BEGIN, PUT_DATA, PUT_END, DELETE, MKDIR, RENAME, HASH, BAUD = range(0x10, 0x1B)
INSTALL_BEGIN, INSTALL_DATA, INSTALL_END, NOTICE = range(0x20, 0x24)
IMAGE_HEAD = 416  # what INSTALL_BEGIN carries of the image (fw_image.h)
BASE_BAUD = 115200
FAST = (3000000, 1500000, 921600, 460800)  # tried in turn by --baud auto
UNLOCK_WAIT_S = 300  # how long access() waits for the device to be unlocked
UNLOCK_POLL_S = 2
LOCKED = 10  # STATUS index
CONFIRM_S = 5  # the device goes back to BASE_BAUD when a new rate is not heard in this
NEXT_START = 0x01
RESPONSE = 0x80
STATUS = ['ok', 'access not granted', 'not found', 'already exists', 'I/O error', 'bad request', 'no card',
          'hash mismatch', 'directory not empty', 'out of order', 'the device is locked',
          'refused on the device', 'unknown request', 'not an image for this device, or damaged',
          'the image does not fit', 'battery too low', 'busy with another install']


class FileSvcError(Exception):
    def __init__(self, status, what=''):
        self.status = status
        name = STATUS[status] if status < len(STATUS) else f'status {status}'
        super().__init__(f'{what}: {name}' if what else name)


def cobs_encode(data):
    out = bytearray([0])
    code_at, code = 0, 1
    for i, b in enumerate(data):
        if b == 0:
            out[code_at] = code
            code_at, code = len(out), 1
            out.append(0)
            continue
        out.append(b)
        code += 1
        if code == 0xFF:
            out[code_at] = code
            code = 1
            if i + 1 == len(data):
                return bytes(out)
            code_at = len(out)
            out.append(0)
    out[code_at] = code
    return bytes(out)


def cobs_decode(data):
    out = bytearray()
    i = 0
    while i < len(data):
        code = data[i]
        i += 1
        if code == 0 or i + code - 1 > len(data):
            raise ValueError('bad COBS')
        out += data[i:i + code - 1]
        i += code - 1
        if code != 0xFF and i < len(data):
            out.append(0)
    return bytes(out)


def frame(kind, seq, payload=b''):
    body = b'AF' + bytes([kind, seq]) + payload
    body += struct.pack('<I', zlib.crc32(body))
    return b'\0' + cobs_encode(body) + b'\0'


def unframe(raw):
    """(type, seq, payload) of one COBS block, or None if it is not a frame."""
    try:
        body = cobs_decode(raw)
    except ValueError:
        return None
    if len(body) < 8 or body[:2] != b'AF' or struct.unpack('<I', body[-4:])[0] != zlib.crc32(body[:-4]):
        return None
    return body[2], body[3], body[4:-4]


def path_bytes(p):
    b = p.encode()
    if len(b) > 200:
        raise ValueError(f'{p}: path too long')
    return bytes([len(b)]) + b


class Device:
    def __init__(self, port, log=None):
        import serial  # pyserial
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = port, BASE_BAUD, 0.1
        self.s.rts = self.s.dtr = False
        self.s.open()
        try:
            self.s.rts = self.s.dtr = False
        except OSError:
            pass  # a pseudo-terminal (the simulator) has no modem lines
        self.rate = BASE_BAUD
        self.buf = bytearray()
        self.seq = 0
        self.log = log  # called with each line of console text between frames

    def _set_rate(self, rate):
        self.rate = rate
        try:
            self.s.baudrate = rate
        except OSError:
            pass  # a pseudo-terminal (the simulator) has no line rate: bytes pass at any

    def close(self):
        if self.rate != BASE_BAUD:
            # Leave the line where the next client starts.
            try:
                self.call(BAUD, struct.pack('<IB', BASE_BAUD, 0), timeout=1)
            except (FileSvcError, TimeoutError, OSError):
                pass  # the device falls back by itself once the line is quiet
        self.s.close()

    def speed_up(self, rates=FAST):
        """Moves the link to the first of `rates` the device offers that
        works, changing the open port in place; returns the rate in use."""
        offered = self.hello(wait=30).get('bauds', [])
        for rate in rates:
            if rate not in offered:
                continue
            try:
                self.call(BAUD, struct.pack('<IB', rate, 0), timeout=2, what=f'{rate} baud')
            except (FileSvcError, TimeoutError):
                continue
            self._set_rate(rate)
            self.buf.clear()
            try:
                self.hello(wait=1.5)  # the device keeps the rate only once it hears it
                return rate
            except TimeoutError:
                self._set_rate(BASE_BAUD)
                time.sleep(CONFIRM_S + 0.5)  # until the device has fallen back too
                self.buf.clear()
                self.hello(wait=5)
        return self.rate

    def _frames(self, timeout):
        """Received frames, until `timeout` seconds pass without one."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            # Frames already received come first: a reply may have arrived
            # with the one before it.
            while b'\0' in self.buf:
                i = self.buf.index(b'\0')
                block, self.buf = bytes(self.buf[:i]), self.buf[i + 1:]
                f = unframe(block) if block else None
                if f:
                    end = time.monotonic() + timeout
                    yield f
                elif block and self.log:
                    for line in block.decode('utf-8', 'replace').splitlines():
                        if line.strip():
                            self.log(line)
            self.buf += self.s.read(self.s.in_waiting or 1)

    def send(self, kind, payload=b''):
        self.seq = (self.seq + 1) & 0xFF
        self.s.write(frame(kind, self.seq, payload))
        return self.seq

    def wait(self, seqs, kind, timeout=10):
        """The answers to `seqs`, in order, as payloads."""
        want = list(seqs)
        got = {}
        for t, seq, payload in self._frames(timeout):
            if t == kind | RESPONSE and seq in want and seq not in got:
                got[seq] = payload
                if len(got) == len(want):
                    return [got[s] for s in want]
        raise TimeoutError(f'no answer to request 0x{kind:02x}')

    def call(self, kind, payload=b'', timeout=10, what=''):
        r = self.wait([self.send(kind, payload)], kind, timeout)[0]
        if r[0] != 0:
            raise FileSvcError(r[0], what)
        return r[1:]

    # --- requests ---------------------------------------------------------------

    def hello(self, wait=0):
        """Device facts. With `wait`, keeps asking that long (a V1 restarts
        when its port opens)."""
        end = time.monotonic() + wait
        while True:
            try:
                r = self.call(HELLO, timeout=1)
                proto, data_max, access = struct.unpack('<HHB', r[:5])
                info = json.loads(r[5:].decode() or '{}')
                return dict(info, proto=proto, data_max=data_max, access=access)
            except TimeoutError:
                if time.monotonic() >= end:
                    raise

    def access(self, unlock_wait=UNLOCK_WAIT_S):
        """Asks for access. A locked device refuses at once, and on V1 opening
        the port restarts the board, which comes up locked when a lock is set:
        so a lock is waited out, for `unlock_wait` seconds, and then asked."""
        if self.hello(wait=30)['access'] == 2:
            return
        end = time.monotonic() + unlock_wait
        said = False
        asked = False
        while True:
            try:
                if not asked:
                    print('Allow access on the device...', file=sys.stderr)
                    asked = True
                self.call(ACCESS, timeout=70, what='access')
                return
            except FileSvcError as e:
                if e.status != LOCKED or time.monotonic() >= end:
                    raise
            if not said:
                print('The device is locked: unlock it...', file=sys.stderr)
                said = True
            time.sleep(UNLOCK_POLL_S)

    def ls(self, path=''):
        entries, start = [], 0
        while True:
            r = self.call(LIST, path_bytes(path) + struct.pack('<I', start), what=path or '/')
            more, count = r[0], struct.unpack('<H', r[1:3])[0]
            i = 3
            for _ in range(count):
                flags, size, mtime, nlen = struct.unpack('<BIIB', r[i:i + 10])
                entries.append({'name': r[i + 10:i + 10 + nlen].decode(), 'dir': bool(flags & 1),
                                'size': size, 'mtime': mtime})
                i += 10 + nlen
            start += count
            if not more:
                return entries

    def stat(self, path):
        try:
            flags, size, mtime = struct.unpack('<BII', self.call(STAT, path_bytes(path), what=path))
        except FileSvcError as e:
            if e.status == 2:
                return None
            raise
        return {'dir': bool(flags & 1), 'size': size, 'mtime': mtime}

    def read(self, path, progress=None):
        st = self.stat(path)
        if st is None or st['dir']:
            raise FileSvcError(2, path)
        data = bytearray()
        while len(data) < st['size']:
            want = min(DATA_MAX, st['size'] - len(data))
            data += self.call(READ, path_bytes(path) + struct.pack('<IH', len(data), want), what=path)
            if progress:
                progress(len(data), st['size'])
        digest = self.call(HASH, path_bytes(path), timeout=60, what=path)
        if digest != hashlib.sha256(data).digest():
            raise FileSvcError(7, path)
        return bytes(data)

    def write(self, path, data, progress=None):
        self.call(PUT_BEGIN, path_bytes(path) + struct.pack('<I', len(data)), what=path)
        self._stream(PUT_DATA, data, path, progress)
        self.call(PUT_END, hashlib.sha256(data).digest(), timeout=30, what=path)

    def _stream(self, kind, data, what, progress, timeout=10):
        pending, off = [], 0
        while off < len(data) or pending:
            while off < len(data) and len(pending) < WINDOW:
                chunk = data[off:off + DATA_MAX]
                pending.append(self.send(kind, struct.pack('<I', off) + chunk))
                off += len(chunk)
            r = self.wait(pending[:1], kind, timeout)[0]
            pending.pop(0)
            if r[0] != 0:
                raise FileSvcError(r[0], what)
            if progress:
                progress(min(off, len(data)), len(data))

    def firmware(self, data, progress=None):
        """Installs a system image. Returns the seconds the transfer took and
        the seconds the final check took."""
        print('Accept the install on the device...', file=sys.stderr)
        self.call(INSTALL_BEGIN, struct.pack('<I', len(data)) + data[:IMAGE_HEAD], timeout=75, what='firmware')
        t0 = time.monotonic()
        self._stream(INSTALL_DATA, data, 'firmware', progress, 20)
        t1 = time.monotonic()
        self.call(INSTALL_END, timeout=60, what='firmware')
        return t1 - t0, time.monotonic() - t1

    def restarted(self):
        """After firmware(): what the device is once it has restarted. The port
        stays open: opening it again would reset a V1 before the new system is
        confirmed. The device keeps the line rate for that start."""
        time.sleep(3)
        self.buf.clear()
        return self.hello(wait=90)

    def delete(self, path):
        self.call(DELETE, path_bytes(path), what=path)

    def mkdir(self, path):
        parts = path.split('/')
        for i in range(1, len(parts) + 1):
            self.call(MKDIR, path_bytes('/'.join(parts[:i])), what=path)

    def rename(self, a, b):
        self.call(RENAME, path_bytes(a) + path_bytes(b), what=a)


def install_dir(dev, src, bar):
    """An app while it is being written: its directory, unsigned, under its
    manifest's id. The device reads apps/ again after each file, so the
    manifest goes last, when the code is already there to be read."""
    manifest = src / 'manifest.json'
    code = next((n for n in ('app.elf', 'app.so') if (src / n).is_file()), None)  # app.so: the simulator's
    if not manifest.is_file() or not code:
        sys.exit(f'install: {src} needs manifest.json and app.elf')
    app = json.loads(manifest.read_text()).get('id')
    if not app:
        sys.exit(f'install: {manifest} has no "id"')
    dev.mkdir(f'apps/{app}')
    for name in (code, 'icon.png', 'manifest.json'):
        if (src / name).is_file():
            data = (src / name).read_bytes()
            dev.write(f'apps/{app}/{name}', data, bar)
            print(f'\napps/{app}/{name}: {len(data)} bytes, SHA-256 checked', file=sys.stderr)


def find_port():
    from serial.tools import list_ports
    ports = [p.device for p in list_ports.comports() if p.vid]
    if len(ports) != 1:
        sys.exit(f'--port: {len(ports)} USB serial ports here ({", ".join(ports) or "none"})')
    return ports[0]


def main():
    a = sys.argv[1:]
    port, baud = None, 'auto'
    while a and a[0].startswith('--'):
        k = a.pop(0)
        if k == '--port':
            port = a.pop(0)
        elif k == '--baud':
            baud = a.pop(0)
        else:
            sys.exit(__doc__)
    if not a:
        sys.exit(__doc__)
    cmd, args = a[0], a[1:]
    dev = Device(port or find_port())
    bar = lambda n, total: print(f'\r{n}/{total} bytes', end='', file=sys.stderr)  # noqa: E731
    try:
        if cmd == 'hello':
            print(json.dumps(dev.hello(wait=30), indent=2))
            return
        if baud != str(BASE_BAUD):
            rate = dev.speed_up(FAST if baud == 'auto' else (int(baud),))
            print(f'{rate} baud', file=sys.stderr)
        if cmd == 'firmware' and len(args) == 1:
            data = Path(args[0]).read_bytes()
            sent, checked = dev.firmware(data, bar)
            print(f'\n{len(data)} bytes in {sent:.1f} s, checked in {checked:.1f} s; restarting...', file=sys.stderr)
            print(json.dumps(dev.restarted(), indent=2))
            return
        if cmd == 'notice' and not args:
            dev.call(NOTICE, what='notice')
            return
        dev.access()
        if cmd == 'ls':
            for e in dev.ls(args[0] if args else ''):
                print(f'{"d" if e["dir"] else "-"} {e["size"]:>10}  {e["name"]}')
        elif cmd == 'get' and len(args) == 2:
            t = time.monotonic()
            data = dev.read(args[0], bar)
            Path(args[1]).write_bytes(data)
            print(f'\n{len(data)} bytes in {time.monotonic() - t:.1f} s, SHA-256 checked', file=sys.stderr)
        elif cmd == 'install' and len(args) == 1 and Path(args[0]).is_dir():
            install_dir(dev, Path(args[0]), bar)
        elif cmd in ('put', 'install') and len(args) == (2 if cmd == 'put' else 1):
            data = Path(args[0]).read_bytes()
            dest = args[1] if cmd == 'put' else f'apps/{Path(args[0]).name}'
            if cmd == 'install':
                dev.mkdir('apps')
            t = time.monotonic()
            dev.write(dest, data, bar)
            print(f'\n{dest}: {len(data)} bytes in {time.monotonic() - t:.1f} s, SHA-256 checked', file=sys.stderr)
        elif cmd == 'rm' and len(args) == 1:
            dev.delete(args[0])
        elif cmd == 'mkdir' and len(args) == 1:
            dev.mkdir(args[0])
        elif cmd == 'mv' and len(args) == 2:
            dev.rename(*args)
        else:
            sys.exit(__doc__)
    except (FileSvcError, TimeoutError) as e:
        sys.exit(f'{cmd}: {e}')
    finally:
        dev.close()


if __name__ == '__main__':
    os.environ.setdefault('PYTHONUNBUFFERED', '1')
    main()
