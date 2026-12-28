#!/usr/bin/env python3
"""The other end of test_appload_web.c: an HTTP/1.1 server over http.server, and
a WebSocket endpoint written from RFC 6455, each in the clear and over TLS.

usage: web_server.py <certificate> <key> <file for the ports>
       web_server.py - - <file for the ports>        without TLS

The HTTP side is Python's own, so what it accepts is not our reading of the
standard. A path says what to answer; /ws/<what> says how the WebSocket behaves.
"""
import base64
import hashlib
import json
import os
import socket
import ssl
import struct
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

BIG = bytes(i * 7 % 251 for i in range(300_000))
ports = {}


def frame(op, data=b'', fin=True, rsv=0, length=None):
    head = bytes([(0x80 if fin else 0) | rsv | op])
    n = len(data)
    if length == 8 or n > 0xffff:
        head += b'\x7f' + struct.pack('>Q', n)
    elif length == 2 or n > 125:
        head += b'\x7e' + struct.pack('>H', n)
    else:
        head += bytes([n])
    return head + data


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    count = 0  # requests on this connection
    dies = False  # the next one gets no answer

    def log_message(self, *args):
        pass

    def answer(self, status, body=b'', headers=()):
        self.send_response(status)
        for name, value in headers:
            self.send_header(name, value)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(body)

    def raw(self, data):
        self.wfile.write(data)
        self.wfile.flush()

    def echo(self):
        """What came, as JSON: the method, the target, the headers, the body."""
        n = int(self.headers.get('Content-Length') or 0)
        body = self.rfile.read(n)
        self.answer(200, json.dumps({
            'method': self.command, 'target': self.path, 'headers': [[k, v] for k, v in self.headers.items()],
            'sha256': hashlib.sha256(body).hexdigest(), 'length': n, 'nth': self.count}).encode(),
            [('Content-Type', 'application/json')])

    def do(self):
        self.count += 1
        if self.dies:
            self.close_connection = True
            return
        url = urlsplit(self.path)
        path = url.path
        ask = {k: v[0] for k, v in parse_qs(url.query).items()}
        if path.startswith('/echo'):
            self.echo()
        elif path == '/big':
            self.answer(200, BIG)
        elif path == '/chunked':
            self.send_response(200)
            self.send_header('Transfer-Encoding', 'chunked')
            self.end_headers()
            at = 0
            for i in range(1, 4000):
                piece = BIG[at:at + i]
                at += i
                if piece:
                    self.raw(b'%x;note=1\r\n%s\r\n' % (len(piece), piece))
            self.raw(b'0\r\nX-Trailer: late\r\n\r\n')
        elif path == '/until-close':
            self.raw(b'HTTP/1.0 200 OK\r\n\r\n' + BIG)
            self.close_connection = True
        elif path == '/heads':
            self.raw(b'HTTP/1.1 200 Fine\r\nSet-Cookie: a=1\r\nX-Empty:\r\nset-cookie:  b=2 \r\nX-Last: z\r\n'
                     b'Content-Length: 0\r\n\r\n')
        elif path == '/slowly':  # one byte at a time, headers included
            for b in b'HTTP/1.1 200 OK\r\nX-Slow: yes\r\nContent-Length: 5\r\n\r\nhello':
                self.raw(bytes([b]))
                time.sleep(0.002)
        elif path == '/wait':  # informational answers first
            self.raw(b'HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\nX-Early: 1\r\n\r\n')
            self.answer(200, b'after', [('X-Late', '1')])
        elif path == '/silent':
            time.sleep(4)
            self.close_connection = True
        elif path == '/short':
            self.raw(b'HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nhalf')
            self.close_connection = True
        elif path == '/nonsense':
            self.raw(b'220 smtp.example ESMTP\r\n')
            self.close_connection = True
        elif path == '/many-heads':
            self.raw(b'HTTP/1.1 200 OK\r\n' + b'X-Filler: ' + b'a' * 1000 + b'\r\n')
            for _ in range(20):
                self.raw(b'X-Filler: ' + b'a' * 1000 + b'\r\n')
            self.raw(b'Content-Length: 0\r\n\r\n')
            self.close_connection = True
        elif path == '/status':
            n = int(ask['is'])
            if n in (204, 304):
                self.send_response(n)
                self.end_headers()
            else:
                self.answer(n, b'page of %d' % n, [('Retry-After', '900')])
        elif path == '/to':  # a redirect
            n = int(self.headers.get('Content-Length') or 0)
            self.rfile.read(n)
            self.answer(int(ask['is']), b'moved', [('Location', ask['at'].replace('PLAIN', str(ports['http']))
                                                     .replace('SECURE', str(ports['https'])))])
        elif path == '/refuse':  # it answers without reading what is sent
            self.raw(b'HTTP/1.1 413 Too Large\r\nContent-Length: 3\r\nConnection: close\r\n\r\nno!')
            time.sleep(0.5)
            self.close_connection = True
        elif path == '/hang-up-after':  # and the client may think the connection lives on
            self.answer(200, b'bye')
            self.close_connection = True
        elif path == '/dies-after':
            self.dies = True
            self.answer(200, b'one')
        elif path.startswith('/ws/'):
            self.close_connection = True
            WebSocket(self, path[4:]).serve()
        else:
            self.answer(404, b'nothing here')

    do_GET = do_POST = do_PUT = do_PATCH = do_DELETE = do_HEAD = do_OPTIONS = do_PROPFIND = do


class WebSocket:
    def __init__(self, http, what):
        self.http, self.what = http, what

    def read(self, n):
        data = self.http.rfile.read(n)
        if len(data) < n:
            raise EOFError
        return data

    def receive(self):
        """One frame of the client's: (fin, op, data). It must be masked (§5.1)."""
        a, b = self.read(2)
        n = b & 0x7f
        assert b & 0x80 and not a & 0x70, 'not masked, or a reserved bit'
        if n == 126:
            n, = struct.unpack('>H', self.read(2))
            assert n > 125
        elif n == 127:
            n, = struct.unpack('>Q', self.read(8))
            assert n > 0xffff
        key = self.read(4)
        data = self.read(n)
        mask = (key * (n // 4 + 1))[:n]
        return a & 0x80, a & 0xf, (int.from_bytes(data, 'big') ^ int.from_bytes(mask, 'big')).to_bytes(n, 'big')

    def shake(self):
        h = self.http.headers
        assert h['Upgrade'].lower() == 'websocket' and h['Connection'].lower() == 'upgrade'
        assert h['Sec-WebSocket-Version'] == '13' and len(base64.b64decode(h['Sec-WebSocket-Key'])) == 16
        key = h['Sec-WebSocket-Key'].encode() + b'258EAFA5-E914-47DA-95CA-C5AB0DC85B11'
        accept = base64.b64encode(hashlib.sha1(key).digest()).decode()
        lines = ['HTTP/1.1 101 Switching Protocols', 'Upgrade: WebSocket', 'Connection: keep-alive, Upgrade',
                 'Sec-WebSocket-Accept: ' + ('AAAA' if self.what == 'bad-accept' else accept)]
        if self.what == 'protocol':
            lines.append('Sec-WebSocket-Protocol: chat.v2')
        if self.what == 'other-protocol':
            lines.append('Sec-WebSocket-Protocol: nobody.asked')
        if self.what == 'extension':
            lines.append('Sec-WebSocket-Extensions: permessage-deflate')
        return '\r\n'.join(lines).encode() + b'\r\n\r\n'

    def serve(self):
        http, what = self.http, self.what
        if what == 'refused':
            http.answer(401, b'who are you?')
            return
        first = b''
        if what == 'greets':  # in the same packet as the handshake
            first = frame(1, b'welcome') + frame(9, b'are you there')
        http.raw(self.shake() + first)
        bad = {
            'masked': b'\x81\x81\x00\x00\x00\x00a', 'reserved': frame(1, b'a', rsv=0x40), 'opcode': frame(3, b'a'),
            'long-ping': frame(9, b'a' * 126), 'split-ping': frame(9, b'a', fin=False), 'orphan': frame(0, b'a'),
            'nested': frame(1, b'a', fin=False) + frame(1, b'b'), 'not-utf8': frame(1, b'\xed\xa0\x80'),
            'wasteful': frame(1, b'a', length=2), 'code': frame(8, struct.pack('>H', 1005)), 'half-code': frame(8, b'a'),
            'too-big': frame(2, bytes(70_000))}
        if what in bad:
            http.raw(bad[what])
            fin, op, data = self.receive()
            http.server.closed[what] = struct.unpack('>H', data[:2])[0] if op == 8 else -1
            return
        if what == 'pieces':
            text = 'año €uro 😀'.encode()
            http.raw(frame(1, text[:3], fin=False) + frame(9, b'in between') + frame(0, text[3:7], fin=False) +
                     frame(0, b'', fin=False) + frame(0, text[7:]))
        elif what == 'goodbye':
            http.raw(frame(8, struct.pack('>H', 4001) + 'adiós'.encode()))
        elif what == 'cut':
            time.sleep(0.1)
            return
        elif what == 'deaf':
            time.sleep(6)
            return
        elif what == 'flood':
            for i in range(400):
                http.raw(frame(2, struct.pack('>I', i) + bytes(1000)))
        self.echo()

    def echo(self):
        """Every message comes back; "said" gives what the client closed with."""
        kind, whole = 0, b''
        while True:
            try:
                fin, op, data = self.receive()
            except (EOFError, OSError):
                self.http.server.closed[self.what] = 0
                return
            if op == 8:
                self.http.server.closed[self.what] = struct.unpack('>H', data[:2])[0] if data else 1005
                self.http.raw(frame(8, data))
                return
            if op == 9:
                self.http.raw(frame(10, data))
            elif op == 10:
                self.http.raw(frame(1, b'pong: ' + data))
            else:
                kind, whole = op or kind, whole + data
                if fin:
                    self.http.raw(frame(kind, whole))
                    whole = b''


class Server(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 32
    closed = {}

    def handle_error(self, request, client_address):
        if not isinstance(sys.exc_info()[1], (OSError, EOFError)):
            super().handle_error(request, client_address)


class Said(BaseHTTPRequestHandler):
    """The test asks here how each WebSocket ended, by plain sockets."""
    def do_GET(self):
        code = str(Server.closed.get(self.path[1:], -2)).encode()
        self.send_response(200)
        self.end_headers()
        self.wfile.write(code)

    def log_message(self, *args):
        pass


plain, secure, said = Server(('127.0.0.1', 0), Handler), Server(('127.0.0.1', 0), Handler), Server(('127.0.0.1', 0), Said)
if sys.argv[1] != '-':
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(sys.argv[1], sys.argv[2])
    secure.socket = context.wrap_socket(secure.socket, server_side=True, do_handshake_on_connect=False)
# Listens, and never takes anybody in.
nobody = socket.create_server(('127.0.0.1', 0))
ports.update(http=plain.server_port, https=secure.server_port, said=said.server_port, nobody=nobody.getsockname()[1])
for server in (plain, secure, said):
    threading.Thread(target=server.serve_forever, daemon=True).start()
with open(sys.argv[3] + '.new', 'w') as f:
    f.write(f"{ports['http']} {ports['https']} {ports['said']} {ports['nobody']}\n")
os.replace(sys.argv[3] + '.new', sys.argv[3])  # whole when it appears
threading.Event().wait()
