#!/usr/bin/env python3
"""A small MQTT 3.1.1 broker for test_mqtt.c, written from the OASIS standard:
strict with what a client sends, and able to misbehave when the client's id
asks for it. What breaks the standard goes to <folder>/broker.err.

usage: mqtt_broker.py <folder>       writes <folder>/broker.port
"""
import socket
import struct
import sys
import threading
import time
from pathlib import Path

folder = Path(sys.argv[1])
lock = threading.RLock()
sessions, retained, online, dials = {}, {}, {}, {}


def text(s):
    b = s if isinstance(s, bytes) else s.encode()
    return struct.pack('>H', len(b)) + b


def packet(first, body=b''):
    n, head = len(body), bytes([first])
    while True:
        n, d = divmod(n, 128)
        head += bytes([d | (128 if n else 0)])
        if not n:
            return head + body


def matches(f, t):
    if t.startswith('$') and not f.startswith('$'):
        return False
    f, t = f.split('/'), t.split('/')
    for i, part in enumerate(f):
        if part == '#':
            return True
        if i >= len(t) or part not in ('+', t[i]):
            return False
    return len(f) == len(t)


class Session:
    def __init__(self):
        self.subs, self.flight, self.last, self.got = {}, {}, 0, set()


class Client(threading.Thread):
    def __init__(self, s):
        super().__init__(daemon=True)
        self.s, self.f, self.name_, self.will, self.ka, self.held = s, s.makefile('rb'), '', None, 0, False

    def want(self, ok, what):
        if not ok:
            with lock, open(folder / 'broker.err', 'a') as f:
                f.write(f'{self.name_}: {what}\n')
            raise EOFError(what)

    def send(self, data):
        with lock:
            try:
                self.s.sendall(data)
            except OSError:
                pass

    def take(self, n):
        b = self.f.read(n)
        if len(b) < n:
            raise EOFError
        return b

    def packet(self):
        first, n, shift = self.take(1)[0], 0, 0
        while True:
            d = self.take(1)[0]
            n |= (d & 127) << shift
            shift += 7
            if not d & 128:
                break
            self.want(shift < 28, 'a length of five bytes')
        return first, self.take(n)

    def text(self):
        n, = struct.unpack('>H', self.b[:2])
        self.want(len(self.b) >= 2 + n, 'a text longer than its packet')
        t, self.b = self.b[2:2 + n], self.b[2 + n:]
        return t

    def id(self):
        i, = struct.unpack('>H', self.b[:2])
        self.want(i != 0, 'packet id 0')
        self.b = self.b[2:]
        return i

    def connect(self):
        first, self.b = self.packet()
        self.want(first == 0x10 and self.text() == b'MQTT' and self.b[0] == 4, 'not a CONNECT of 3.1.1')
        flags, self.ka = self.b[1], struct.unpack('>H', self.b[2:4])[0]
        self.b = self.b[4:]
        self.want(not flags & 1, 'the reserved flag')
        self.name_ = self.text().decode()
        if flags & 4:
            topic = self.text().decode()
            self.will = (topic, self.text(), flags >> 3 & 3, flags >> 5 & 1)
        else:
            self.want(not flags & 0x38, 'a will\'s flags without a will')
        user = self.text().decode() if flags & 128 else None
        password = self.text().decode() if flags & 64 else None
        self.want(not self.b, 'something after the CONNECT')
        with lock:
            dials[self.name_] = dials.get(self.name_, 0) + 1
            self.nth = dials[self.name_]
        if self.name_ == 'locked' and (user, password) != ('me', 'pásame'):
            self.send(packet(0x20, bytes([0, 4])))
            return False
        if self.name_ == 'busy' and self.nth == 1:
            self.send(packet(0x20, bytes([0, 3])))
            return False
        if self.name_ == 'garbage' and self.nth == 1:
            self.send(b'HTTP/1.1 400 Bad Request\r\n\r\n')
            return False
        with lock:
            kept = not flags & 2 and self.name_ in sessions
            self.session = sessions[self.name_] if kept else Session()
            if not flags & 2:
                sessions[self.name_] = self.session
            else:
                sessions.pop(self.name_, None)
            self.clean = bool(flags & 2)
            old = online.get(self.name_)
            online[self.name_] = self
            if old:
                old.s.shutdown(socket.SHUT_RDWR)
            self.send(packet(0x20, bytes([int(kept), 0])))
            for i, (stage, data) in list(self.session.flight.items()):
                self.send(packet(0x62, struct.pack('>H', i)) if stage == 'rel' else bytes([data[0] | 8]) + data[1:])
        return True

    def deliver(self, session, topic, data, qos, kept):
        body = text(topic)
        if qos:
            session.last = session.last % 65535 + 1
            body += struct.pack('>H', session.last)
        p = packet(0x30 | qos << 1 | kept, body + data)
        if qos:
            session.flight[session.last] = ('pub', p)
        return p

    def publish(self, topic, data, qos, retain):
        with lock:
            if retain:
                retained.pop(topic, None) if not data else retained.update({topic: (data, qos)})
            live = {id(c.session): c for c in online.values()}
            every = {id(s): s for s in [*sessions.values(), *(c.session for c in online.values())]}
            for k, s in every.items():
                q = [min(qos, g) for f, g in s.subs.items() if matches(f, topic)]
                if q and (k in live or max(q)):
                    p = self.deliver(s, topic, data, max(q), 0)
                    if k in live:
                        live[k].send(p)

    def on_publish(self, first):
        qos, topic = first >> 1 & 3, self.text().decode()
        self.want(qos < 3 and topic and not set('+#') & set(topic), 'a bad topic or QoS')
        i = self.id() if qos else 0
        self.want(qos or not first & 8, 'DUP with QoS 0')
        # Lost in both directions: what came was not noticed, or its answer went astray.
        key = (self.name_, topic)
        if self.name_ == 'lossy' and qos and key not in dials:
            dials[key] = 1
            if topic.endswith('late'):
                self.publish(topic, self.b, qos, first & 1)
                self.session.got.add(i) if qos == 2 else None
            raise EOFError
        self.want(self.name_ != 'lossy' or not qos or first & 8, 'sent again without DUP')
        if qos < 2 or i not in self.session.got:
            self.publish(topic, self.b, qos, first & 1)
        if qos == 2:
            self.session.got.add(i)
        if qos:
            self.send(packet(0x40 if qos == 1 else 0x50, struct.pack('>H', i)))

    def on_subscribe(self):
        i, codes, asked = self.id(), b'', []
        while self.b:
            f, q = self.text().decode(), self.b[0]
            self.want(q < 3, 'QoS 3')
            self.b = self.b[1:]
            codes += bytes([128 if f.startswith('no/') else q])
            if not f.startswith('no/'):
                self.session.subs[f] = q
                asked.append((f, q))
        self.want(codes, 'a SUBSCRIBE to nothing')
        with lock:
            self.send(packet(0x90, struct.pack('>H', i) + codes))
            for f, q in asked:
                for t, (data, rq) in retained.items():
                    if matches(f, t):
                        self.send(self.deliver(self.session, t, data, min(q, rq), 1))

    def one(self):
        first, self.b = self.packet()
        t, flags = first >> 4, first & 15
        self.want(t == 3 or flags == (2 if t in (6, 8, 10) else 0), f'flags {flags} in packet {t}')
        s = self.session
        if t == 3:
            self.on_publish(first)
        elif t == 4 or t == 7:
            with lock:
                s.flight.pop(self.id(), None)
        elif t == 5:
            i = self.id()
            if self.name_ == 'lossy2' and self.nth == 1:
                raise EOFError
            with lock:
                s.flight[i] = ('rel', b'')
            self.send(packet(0x62, struct.pack('>H', i)))
        elif t == 6:
            i = self.id()
            if self.name_ == 'lossy' and 'rel' not in dials:
                dials['rel'] = 1
                raise EOFError
            s.got.discard(i)
            self.send(packet(0x70, struct.pack('>H', i)))
        elif t == 8:
            self.on_subscribe()
        elif t == 10:
            i = self.id()
            s.subs.pop(self.text().decode(), None)
            self.send(packet(0xB0, struct.pack('>H', i)))
        elif t == 12:
            if self.name_ != 'mute' or self.nth > 1:
                self.send(packet(0xD0))
        elif t == 14:
            self.will = None
            raise EOFError
        else:
            self.want(False, f'packet {t}')

    def run(self):
        try:
            self.s.settimeout(10)
            if self.connect():
                self.s.settimeout(None if self.name_ == 'mute' else self.ka * 1.5 or None)
                while True:
                    self.one()
        except (EOFError, OSError):
            pass
        with lock:
            if online.get(self.name_) is self:
                del online[self.name_]
        if self.will:
            self.publish(*self.will)
        try:
            self.s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.s.close()


door = socket.create_server(('127.0.0.1', 0), backlog=20)
(folder / 'broker.tmp').write_text(str(door.getsockname()[1]))
(folder / 'broker.tmp').rename(folder / 'broker.port')
while True:
    Client(door.accept()[0]).start()
