#!/usr/bin/env python3
"""The other end of test_appload_server.c, and its judge: Python's HTTP client,
curl where it is installed, bytes by hand for what a good client never sends,
and a WebSocket client written from RFC 6455.

usage: server_client.py <folder> <port>
"""
import base64
import hashlib
import http.client
import os
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path
from urllib.parse import quote

folder, port = Path(sys.argv[1]), int(sys.argv[2])
failed = 0


def check(what, ok, seen=''):
    global failed
    print(f'{"ok  " if ok else "FAIL"} client: {what}{"" if ok else f"  <- {seen!r}"}', flush=True)
    failed += not ok


def wait_for(name):
    end = time.time() + 30
    while not (folder / name).exists():
        if time.time() > end:
            sys.exit(f'FAIL client: no {name}')
        time.sleep(0.01)


def ask(method, path, body=None, headers=None, to=None, conn=None):
    c = conn or http.client.HTTPConnection('127.0.0.1', to or port, timeout=20)
    c.request(method, path, body, headers or {})
    r = c.getresponse()
    data = r.read()
    if not conn:
        c.close()
    return r, data


def raw(data, half=False, wait=5):
    """The whole answer to these bytes."""
    s = socket.create_connection(('127.0.0.1', port), timeout=wait)
    s.sendall(data)
    if half:
        s.shutdown(socket.SHUT_WR)
    out = b''
    try:
        while True:
            got = s.recv(65536)
            if not got:
                break
            out += got
    except (socket.timeout, ConnectionResetError):
        out += b'<timeout or reset>'
    s.close()
    return out


def summed(data):
    s = 0
    for b in data:
        s = (s * 31 + b) & 0xffffffffffffffff
    return s & 0xffffffff


def requests():
    r, d = ask('GET', '/echo?a+b=1%262&c=3', headers={'X-Test': 'yes'})
    check('a GET', r.status == 200 and d == b'GET|/echo|127.0.0.1|yes|-|3:1&2|0:', d)
    check('headers of the app, repeated', r.getheader('X-Two') == '1, 2' and r.getheader('Content-Type') == 'text/plain')
    r, d = ask('GET', '/echo/' + quote('año €/x y') + '?')
    check('a path in UTF-8', d.split(b'|')[1].decode() == '/echo/año €/x y', d)
    r, d = ask('POST', '/echo', 'x=1&a%20b=h%C3%A9', {'Content-Type': 'application/x-www-form-urlencoded'})
    check('a form', b'|3:h\xc3\xa9|17:x=1' in d, d)
    r, d = ask('PATCH', '/echo', b'{"a":1}', {'Content-Type': 'application/json'})
    check('any method, and a body', d.startswith(b'PATCH|') and d.endswith(b'7:{"a":1}'), d)
    r, d = ask('HEAD', '/big')
    check('HEAD says how long and sends nothing', r.getheader('Content-Length') == '300000' and d == b'')
    r, d = ask('GET', '/big')
    check('300 KB from memory', d == bytes(i * 7 % 251 for i in range(300000)))
    r, d = ask('GET', '/none')
    check('204 has no body and no length', r.status == 204 and d == b'' and r.getheader('Content-Length') is None)
    r, d = ask('GET', '/bad-headers')
    check('a header with a line end never goes out', r.status == 500 and r.getheader('Y') is None)
    r, d = ask('GET', '/pieces')
    check('in pieces', d == b'one,two' and r.getheader('Transfer-Encoding') == 'chunked', d)
    out = raw(b'GET /pieces HTTP/1.0\r\n\r\n')
    check('in pieces to HTTP/1.0: until the end', out.endswith(b'\r\n\r\none,two') and b'chunked' not in out, out)
    r, d = ask('GET', '/events')
    check('events', d == b''.join(b'data: %d\n\n' % i for i in range(5)), d)
    r, d = ask('GET', '/silence')
    check('an app that does not answer: 503', r.status == 503, r.status)
    try:
        r, d = ask('GET', '/ends-only')
        check('end() without an answer cuts', False, r.status)
    except (http.client.BadStatusLine, ConnectionError):
        check('end() without an answer cuts', True)


def keeping():
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=20)
    ask('GET', '/echo', conn=c)
    first = c.sock
    r, d = ask('POST', '/echo', b'z' * 900, conn=c)
    r2, d2 = ask('GET', '/a.txt', conn=c)
    check('one connection serves several', c.sock is first and first is not None and b'900:zzz' in d and d2 == b'hello file', d2)
    c.close()
    out = raw(b'GET /echo/1 HTTP/1.1\r\nHost: x\r\n\r\nGET /echo/2 HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n')
    check('two requests sent together are answered in order', 0 < out.find(b'/echo/1') < out.find(b'/echo/2'), out)
    check('and "close" is obeyed', out.count(b'HTTP/1.1 200') == 2 and b'Connection: close' in out and b'<timeout' not in out)
    slow = socket.create_connection(('127.0.0.1', port))
    text = b'POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello'
    for b in text:
        slow.sendall(bytes([b]))
    out = b''
    while got := slow.recv(4096):
        out += got
    slow.close()
    check('a request a byte at a time', out.endswith(b'5:hello'), out)
    out = raw(b'GET /echo HTTP/1.1\r\nHost: x\r\n\r\n', half=True)
    check('one that says no more after asking is answered', b'200 OK' in out and out.endswith(b'0:'), out)


def bodies():
    data = os.urandom(150000)
    r, d = ask('POST', '/up', data[:1000])
    check('a body in memory', d == b'memory 1000 %d' % summed(data[:1000]), d)
    r, d = ask('POST', '/up', data)
    check('a longer one goes to a file', r.status == 201 and d == b'file 150000 %d' % summed(data), d)
    r, d = ask('POST', '/up', iter([data[:700], data[700:900], data[900:9000]]))
    check('in chunks, from memory to a file', d == b'file 9000 %d' % summed(data[:9000]), d)
    time.sleep(0.1)
    check('the files are gone after the answer', not list((folder / '.spool').iterdir()))
    out = raw(b'POST /up HTTP/1.1\r\nHost: x\r\nContent-Length: 200001\r\n\r\n' + b'x' * 200001)
    check('too long: 413, and it is read whole', b' 413 ' in out and out.endswith(b'413 Content Too Large\n'), out[:200])
    if shutil.which('curl'):
        (folder / '.big').write_bytes(data * 1)
        r = subprocess.run(['curl', '-sS', '-H', 'Expect: 100-continue', '--expect100-timeout', '8', '-T', str(folder / '.big'), '-w',
                            ' %{http_code} %{time_total}', f'http://127.0.0.1:{port}/up'], capture_output=True, text=True)
        got = r.stdout.split()
        check('curl waits for "100 Continue" and gets it',
              got[:4] == ['file', '150000', str(summed(data)), '201'] and float(got[4]) < 5, r.stdout + r.stderr)
    r, d = ask('GET', '/flood-gone')
    s = socket.create_connection(('127.0.0.1', port))
    s.sendall(b'GET /flood HTTP/1.1\r\nHost: x\r\n\r\n')
    n = 0
    while n < 3_000_000:
        n += len(s.recv(65536))
    s.close()
    time.sleep(0.3)
    r, d = ask('GET', '/flood-gone')
    check('one that leaves in the middle is noticed', d == b'gone', d)


def files():
    r, d = ask('GET', '/a.txt')
    check('a file', d == b'hello file' and r.getheader('Content-Type') == 'text/plain; charset=utf-8')
    r, d = ask('GET', '/sub/')
    check('index.html', d == b'<p>index' and r.getheader('Content-Type').startswith('text/html'))
    big = (folder / 'big.bin').read_bytes()
    r, d = ask('GET', '/big.bin')
    check('a megabyte', d == big and r.getheader('Content-Type') == 'application/octet-stream')
    for ask_for, want, says in [('bytes=10-19', big[10:20], f'bytes 10-19/{len(big)}'),
                                ('bytes=-5', big[-5:], f'bytes {len(big) - 5}-{len(big) - 1}/{len(big)}'),
                                ('bytes=1048570-', big[1048570:], f'bytes 1048570-{len(big) - 1}/{len(big)}'),
                                ('bytes=1048570-9999999', big[1048570:], f'bytes 1048570-{len(big) - 1}/{len(big)}')]:
        r, d = ask('GET', '/big.bin', headers={'Range': ask_for})
        check(f'a part: {ask_for}', r.status == 206 and d == want and r.getheader('Content-Range') == says, r.status)
    r, d = ask('GET', '/big.bin', headers={'Range': 'bytes=99999999-'})
    check('a part that is not there', r.status == 416 and r.getheader('Content-Range') == f'bytes */{len(big)}' and d == b'')
    r, d = ask('GET', '/big.bin', headers={'Range': 'bytes=1-2,4-5'})
    check('several parts: all of it', r.status == 200 and d == big)
    r, d = ask('HEAD', '/big.bin')
    check('HEAD of a file', r.getheader('Content-Length') == str(len(big)) and d == b'')
    for path in ['/none.txt', '/sub', '/../secret', '/sub/../../secret', '/%2e%2e/secret', '/..%2fsecret', '/.hidden',
                 '/sub%5c..%5c..%5csecret', '/.spool/']:
        r, d = ask('GET', path)
        check(f'404 for {path}', r.status == 404 and b'secret' not in d, r.status)
    r, d = ask('DELETE', '/a.txt')
    check('a file is only read', r.status == 405 and r.getheader('Allow') == 'GET, HEAD')


def wrong():
    for what, text, status in [
        ('not HTTP', b'hello there\r\n\r\n', 400),
        ('no Host', b'GET / HTTP/1.1\r\n\r\n', 400),
        ('two Hosts', b'GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n', 400),
        ('two lengths', b'POST /echo HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\nab', 400),
        ('length and chunks', b'POST /echo HTTP/1.1\r\nHost: a\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n', 400),
        ('a NUL in the path', b'GET /echo%00 HTTP/1.1\r\nHost: a\r\n\r\n', 400),
        ('half an escape', b'GET /echo%4 HTTP/1.1\r\nHost: a\r\n\r\n', 400),
        ('CONNECT', b'CONNECT a:1 HTTP/1.1\r\nHost: a\r\n\r\n', 501),
        ('HTTP/2', b'PRI * HTTP/2.0\r\nHost: a\r\n\r\nSM\r\n\r\n', None),
        ('a long target', b'GET /' + b'a' * 3000 + b' HTTP/1.1\r\nHost: a\r\n\r\n', 414),
        ('long headers', b'GET / HTTP/1.1\r\nHost: a\r\nX: ' + b'a' * 20000 + b'\r\n\r\n', 431)]:
        out = raw(text)
        ok = out.startswith(b'HTTP/1.1 %d ' % status) if status else out.startswith((b'HTTP/1.1 400', b'HTTP/1.1 505'))
        check(f'refused: {what}', ok and b'<timeout' not in out, out[:120])
    out = raw(b'GET http://elsewhere.test/echo?a%20b=7 HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n')
    check('a whole URL as the target', b'GET|/echo|' in out and b'|1:7|' in out, out)
    mine, other = f'http://127.0.0.1:{port}', 'http://evil.test'
    check('another site cannot order', ask('POST', '/echo', b'x', {'Origin': other})[0].status == 403)
    check('nor one that hides its name', ask('POST', '/echo', b'x', {'Origin': 'null'})[0].status == 403)
    check('it can read', ask('GET', '/echo', headers={'Origin': other})[0].status == 200)
    check('the server\'s own page can order', ask('POST', '/echo', b'x', {'Origin': mine})[0].status == 200)


def secret():
    to = port + 1
    r, d = ask('GET', '/echo', to=to)
    check('no password: 401', r.status == 401 and r.getheader('WWW-Authenticate').startswith('Basic '))
    for user, status in [('me:pásame: esto', 200), ('me:pásame: est', 401), ('me:pásame: esto ', 401), ('', 401)]:
        token = base64.b64encode(user.encode()).decode()
        check(f'password {status}', ask('GET', '/echo', to=to, headers={'Authorization': 'Basic ' + token})[0].status == status)


# --- a WebSocket client -------------------------------------------------------------------

def frame(op, data=b'', fin=True, masked=True, rsv=0):
    head = bytes([(0x80 if fin else 0) | rsv | op])
    m = 0x80 if masked else 0
    n = len(data)
    head += bytes([m | n]) if n < 126 else bytes([m | 126]) + struct.pack('>H', n) if n < 65536 else bytes([m | 127]) + struct.pack('>Q', n)
    if not masked:
        return head + data
    key = os.urandom(4)
    return head + key + bytes(b ^ key[i & 3] for i, b in enumerate(data))


class Socket:
    def __init__(self, path='/ws', headers='', early=b''):
        key = base64.b64encode(os.urandom(16)).decode()
        self.s = socket.create_connection(('127.0.0.1', port), timeout=10)
        self.s.sendall((f'GET {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\nConnection: keep-alive, Upgrade\r\n'
                        f'Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: {key}\r\n{headers}\r\n').encode() + early)
        self.f = self.s.makefile('rb')
        self.status = int(self.f.readline().split()[1])
        self.headers = {}
        while line := self.f.readline().strip():
            name, value = line.decode().split(': ', 1)
            self.headers[name.lower()] = value
        want = base64.b64encode(hashlib.sha1((key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest()).decode()
        self.agreed = self.status == 101 and self.headers.get('sec-websocket-accept') == want

    def take(self):
        a, b = self.f.read(2)
        n = b & 127
        if n == 126:
            n, = struct.unpack('>H', self.f.read(2))
        elif n == 127:
            n, = struct.unpack('>Q', self.f.read(8))
        return a, b >> 7, self.f.read(n)

    def ends(self, code, ours=False):
        """`ours`: we said goodbye first, and nothing may follow it (RFC 6455 §5.5.1)."""
        a, masked, data = self.take()
        ended = a == 0x88 and not masked and data[:2] == struct.pack('>H', code)
        self.s.sendall(frame(8, data[:2])) if ended and not ours else None
        return ended and self.f.read(1) == b''


def websockets():
    w = Socket(early=frame(1, b'early'))
    check('a WebSocket', w.agreed, w.status)
    check('what came with the request is read', w.take() == (0x81, 0, b'early'))
    for n in (0, 1, 125, 126, 65535, 65536, 99999):
        data = os.urandom(n)
        w.s.sendall(frame(2, data))
        check(f'{n} bytes, back and not masked', w.take() == (0x82, 0, data))
    w.s.sendall(frame(1, 'año '.encode(), fin=False) + frame(9, b'are you there') + frame(0, '€'.encode()))
    check('a ping between two halves', w.take() == (0x8a, 0, b'are you there') and w.take() == (0x81, 0, 'año €'.encode()))
    w.s.sendall(frame(8, struct.pack('>H', 1000)))
    check('it says goodbye back', w.ends(1000, ours=True))
    w = Socket()
    w.s.sendall(frame(1, b'close me'))
    check('the app closes it', w.ends(1000))
    for what, bad, code in [('not masked', frame(1, b'x', masked=False), 1002), ('a reserved bit', frame(1, b'x', rsv=0x40), 1002),
                            ('not UTF-8', frame(1, b'\xff'), 1007), ('too long', frame(2, b'x' * 100001), 1009)]:
        w = Socket()
        w.s.sendall(bad)
        check(f'refused: {what}', w.ends(code))
    w = Socket('/ws-mqtt', 'Sec-WebSocket-Protocol: chat, mqtt\r\n')
    check('a protocol', w.agreed and w.headers.get('sec-websocket-protocol') == 'mqtt')
    w.s.close()
    check('one that is not offered', Socket('/ws-mqtt', 'Sec-WebSocket-Protocol: chat\r\n').status == 426)
    check('another site cannot open one', Socket('/ws', 'Origin: http://evil.test\r\n').status == 403)
    check('an old version', ask('GET', '/ws', headers={'Upgrade': 'websocket', 'Connection': 'Upgrade', 'Sec-WebSocket-Version': '8',
                                                       'Sec-WebSocket-Key': 'dGhlIHNhbXBsZSBub25jZQ=='})[0].status == 426)
    check('no WebSocket at all', ask('GET', '/ws')[0].status == 426)


def crowd():
    """More at once than there are places, and idle ones that hold them."""
    idle = [socket.create_connection(('127.0.0.1', port)) for _ in range(6)]
    time.sleep(0.4)
    start = time.time()
    ok = []

    def one(i):
        try:
            for k in range(40):
                r, d = ask('GET', f'/echo/{i}/{k}')
                ok.append(d.split(b'|')[1] == b'/echo/%d/%d' % (i, k))
        except OSError as e:
            ok.append(e)
    many = [threading.Thread(target=one, args=(i,)) for i in range(7)]
    [t.start() for t in many]
    [t.join() for t in many]
    took = time.time() - start
    check('7 at once behind 6 that say nothing', ok == [True] * 280 and took < 10, (took, [x for x in ok if x is not True][:3]))
    [s.close() for s in idle]


def left():
    """What the app closes with."""
    c = [socket.create_connection(('127.0.0.1', port)) for _ in range(2)]
    c[0].sendall(b'GET /left HTTP/1.1\r\nHost: x\r\n\r\n')
    c[1].sendall(b'GET /half HTTP/1.1\r\nHo')
    c.append(socket.create_connection(('127.0.0.1', port)))
    ends = 0
    for s in c:
        s.settimeout(20)
        try:
            ends += s.recv(100) == b''
        except ConnectionResetError:
            ends += 1
    check('all are let go when it closes', ends == 3, ends)


(folder / 'sub').mkdir()
(folder / 'a.txt').write_text('hello file')
(folder / 'sub/index.html').write_text('<p>index')
(folder / '.hidden').write_text('secret')
(folder.parent / 'secret').write_text('secret')
(folder / 'big.bin').write_bytes(os.urandom(1 << 20))
wait_for('.ready')
for part in (requests, keeping, bodies, files, wrong, secret, websockets, crowd):
    try:
        part()
    except Exception as e:  # the server must be told to end, whatever happened
        check(f'{part.__name__} ran', False, e)
r, d = ask('GET', '/quit')
check('the last answer goes out as the server closes', d == b'bye')
wait_for('.again')
left()
print(f'server_client: {failed} failed' if failed else 'server_client: ok')
sys.exit(failed != 0)
