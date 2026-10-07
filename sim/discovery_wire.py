"""ctypes binding to the exact bounded packet parsers compiled into P4."""
import ctypes as C
import os
from pathlib import Path
import socket
import sys
import time
import urllib.request


class Type(C.Structure):
    _fields_ = [('service', C.c_char * 24), ('proto', C.c_char * 5)]


class SSDP(C.Structure):
    _fields_ = [('location', C.c_char * 256), ('usn', C.c_char * 192), ('type', C.c_char * 128)]


class Device(C.Structure):
    _fields_ = [('friendly', C.c_char * 64), ('manufacturer', C.c_char * 64), ('model', C.c_char * 64)]


class Wire:
    def __init__(self, path=None):
        suffix = '.dylib' if sys.platform == 'darwin' else '.so'
        self.lib = C.CDLL(str(path or os.environ.get('AETHER_DISCOVERY_WIRE') or
                              Path(__file__).parent / 'build' / ('libaether_discovery_wire' + suffix)))
        for name in ('nbstat_query', 'types_query'):
            fn = getattr(self.lib, 'netdisc_' + name)
            fn.argtypes = [C.c_uint16, C.c_void_p, C.c_size_t]
            fn.restype = C.c_size_t
        self.lib.netdisc_nbstat_answer.argtypes = [C.c_void_p, C.c_size_t, C.c_uint16, C.c_void_p, C.c_size_t]
        self.lib.netdisc_nbstat_answer.restype = C.c_bool
        self.lib.netdisc_types_answer.argtypes = [C.c_void_p, C.c_size_t, C.c_uint16, C.c_void_p, C.c_uint, C.c_uint]
        self.lib.netdisc_types_answer.restype = C.c_uint
        self.lib.netdisc_ssdp_answer.argtypes = [C.c_void_p, C.c_size_t, C.POINTER(SSDP)]
        self.lib.netdisc_ssdp_answer.restype = C.c_bool
        self.lib.netdisc_description_url.argtypes = [C.c_char_p, C.c_char_p, C.POINTER(C.c_uint16)]
        self.lib.netdisc_description_url.restype = C.c_bool
        self.lib.netdisc_device_xml.argtypes = [C.c_void_p, C.c_size_t, C.POINTER(Device)]
        self.lib.netdisc_device_xml.restype = C.c_bool

    def query(self, kind, ident):
        out = C.create_string_buffer(128)
        size = getattr(self.lib, 'netdisc_' + kind + '_query')(ident, out, len(out))
        return out.raw[:size]

    def nbstat(self, packet, ident):
        out = C.create_string_buffer(64)
        return out.value.decode('ascii') if self.lib.netdisc_nbstat_answer(packet, len(packet), ident, out, len(out)) else ''

    def types(self, packet, ident, existing=()):
        out = (Type * 32)()
        for i, kind in enumerate(existing[:32]):
            service, proto = kind.split('.')
            out[i].service = service.encode(); out[i].proto = proto.encode()
        size = self.lib.netdisc_types_answer(packet, len(packet), ident, out, min(len(existing), 32), 32)
        return [item.service.decode() + '.' + item.proto.decode() for item in out[:size]]

    def ssdp(self, packet):
        out = SSDP()
        return out if self.lib.netdisc_ssdp_answer(packet, len(packet), C.byref(out)) else None

    def url_port(self, url, peer):
        port = C.c_uint16()
        return port.value if self.lib.netdisc_description_url(url.encode(), peer.encode(), C.byref(port)) else None

    def device(self, xml):
        out = Device()
        return out if self.lib.netdisc_device_xml(xml, len(xml), C.byref(out)) else None


def udp(source):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((source, 0))
    sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(source))
    sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 255)
    sock.settimeout(0.05)
    return sock


def enumerate_types(wire, source, allowed, stop, destination=('224.0.0.251', 5353), window=1):
    ident = int.from_bytes(os.urandom(2), 'big')
    found = []
    with udp(source) as sock:
        sock.sendto(wire.query('types', ident), destination)
        deadline = time.monotonic() + window
        while not stop.is_set() and time.monotonic() < deadline:
            try:
                packet, (ip, port) = sock.recvfrom(1500)
            except socket.timeout:
                continue
            if port == destination[1] and ip in allowed:
                found = wire.types(packet, ident, found)
    return found


def netbios(wire, source, addresses, stop, timeout=0.35, port=137):
    """At most eight outstanding unicast queries, six seconds overall."""
    deadline = time.monotonic() + 6
    with udp(source) as sock:
        for begin in range(0, len(addresses), 8):
            if stop.is_set() or time.monotonic() >= deadline:
                break
            pending = {ip: int.from_bytes(os.urandom(2), 'big') for ip in addresses[begin:begin + 8]}
            for ip, ident in pending.items():
                sock.sendto(wire.query('nbstat', ident), (ip, port))
            until = min(deadline, time.monotonic() + timeout)
            while not stop.is_set() and time.monotonic() < until:
                try:
                    packet, (ip, peer_port) = sock.recvfrom(1500)
                except socket.timeout:
                    continue
                if ip in pending and peer_port == port:
                    name = wire.nbstat(packet, pending[ip])
                    if name:
                        yield ip, name
                        del pending[ip]
                if not pending:
                    break


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *_args, **_kwargs):
        return None


def description(wire, url, peer, deadline):
    """Same-host bounded HTTP, proxies/redirects disabled, shared XML parser."""
    if wire.url_port(url, peer) is None or time.monotonic() >= deadline:
        return None
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
    try:
        with opener.open(url, timeout=0.5) as reply:
            if reply.status != 200:
                return None
            xml = bytearray()
            while len(xml) <= 16384 and time.monotonic() < deadline:
                block = reply.read1(min(1024, 16385 - len(xml)))
                if not block:
                    return wire.device(bytes(xml))
                xml.extend(block)
    except (OSError, ValueError):
        pass
    return None


def ssdp(wire, source, allowed, stop, destination=('239.255.255.250', 1900), window=1.5):
    query = (b'M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n'
             b'MAN: "ssdp:discover"\r\nMX: 1\r\nST: ssdp:all\r\n\r\n')
    items = {}
    limited = False
    deadline = time.monotonic() + 4
    with udp(source) as sock:
        sock.sendto(query, destination)
        until = time.monotonic() + window
        while not stop.is_set() and time.monotonic() < until:
            try:
                packet, (ip, _port) = sock.recvfrom(2048)
            except socket.timeout:
                continue
            reply = wire.ssdp(packet)
            if ip in allowed and reply and reply.usn not in items:
                if len(items) < 16:
                    items[reply.usn] = (ip, reply)
                else:
                    limited = True
    if limited:
        yield '', None, None
    cached = {}
    for ip, reply in items.values():
        if stop.is_set():
            return
        url = reply.location.decode('ascii', errors='replace')
        if url not in cached and len(cached) < 8:
            cached[url] = description(wire, url, ip, deadline)
        yield ip, reply, cached.get(url)
