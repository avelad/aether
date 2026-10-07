"""Independent localhost responders exercise the simulator's real transports."""
import http.server
import os
from pathlib import Path
import socket
import struct
import sys
import threading
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'sim'))
from discovery_wire import Wire, netbios, ssdp, description, enumerate_types

WILDCARD = b'\x20CK' + b'A' * 30 + b'\x00'
QUESTION = WILDCARD + b'\x00\x21\x00\x01'
# RFC 1002 independent answer: group precedes the unique workstation.
NAMES = b'WORKGROUP      \x00\x84\x00' + b'LAB-PC         \x00\x04\x00'
RDATA = b'\x02' + NAMES + b'\x00' * 46


class LiveDiscovery(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.wire = Wire()

    def test_netbios_socket_and_cancellation(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
            server.bind(('127.0.0.1', 0)); server.settimeout(2)
            errors = []
            def respond():
                try:
                    query, peer = server.recvfrom(512)
                    self.assertEqual(query[2:], b'\x00\x00\x00\x01' + b'\x00' * 6 + QUESTION)
                    # Ignore an unrelated transaction before accepting the right one.
                    body = WILDCARD + struct.pack('!HHIH', 0x21, 1, 0, len(RDATA)) + RDATA
                    header = b'\x84\x00\x00\x00\x00\x01' + b'\x00' * 4
                    server.sendto(b'\xff\xff' + header + body, peer)
                    server.sendto(query[:2] + header + body, peer)
                except BaseException as error:
                    errors.append(error)
            thread = threading.Thread(target=respond); thread.start()
            got = list(netbios(self.wire, '127.0.0.1', ['127.0.0.1'], threading.Event(), port=server.getsockname()[1]))
            thread.join(); self.assertFalse(errors, errors)
            self.assertEqual(got, [('127.0.0.1', 'LAB-PC')])
            stop = threading.Event(); stop.set()
            self.assertEqual(list(netbios(self.wire, '127.0.0.1', ['127.0.0.1'], stop, port=server.getsockname()[1])), [])

    def test_ssdp_socket_xml_duplicate_and_host_scope(self):
        requests = []
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                requests.append(self.path)
                xml = b'<root><device><friendlyName>Lab &amp; TV</friendlyName><manufacturer>Test Devices</manufacturer><modelName>Known M1</modelName></device></root>'
                self.send_response(200); self.send_header('Content-Length', str(len(xml)))
                self.end_headers(); self.wfile.write(xml)
            def log_message(self, *_args):
                pass
        httpd = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        worker = threading.Thread(target=httpd.serve_forever); worker.start()
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
                server.bind(('127.0.0.1', 0)); server.settimeout(2)
                errors = []
                def respond():
                    try:
                        query, peer = server.recvfrom(512)
                        self.assertIn(b'MAN: "ssdp:discover"\r\n', query)
                        reply = (f'HTTP/1.1 200 OK\r\nLOCATION: http://127.0.0.1:{httpd.server_port}/description.xml\r\n'
                                 'ST: urn:schemas-upnp-org:device:MediaRenderer:1\r\nUSN: uuid:lab::renderer\r\n\r\n').encode()
                        server.sendto(reply, peer); server.sendto(reply, peer)
                    except BaseException as error:
                        errors.append(error)
                thread = threading.Thread(target=respond); thread.start()
                got = list(ssdp(self.wire, '127.0.0.1', {'127.0.0.1'}, threading.Event(), server.getsockname(), 0.15))
                thread.join(); self.assertFalse(errors, errors)
                self.assertEqual(len(got), 1)
                self.assertEqual(got[0][2].friendly, b'Lab & TV')
                self.assertEqual(got[0][2].manufacturer, b'Test Devices')
                self.assertEqual(got[0][2].model, b'Known M1')
                self.assertEqual(requests, ['/description.xml'])
        finally:
            httpd.shutdown(); worker.join(); httpd.server_close()

    def test_mdns_type_enumeration_socket(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
            server.bind(('127.0.0.1', 0)); server.settimeout(2)
            errors = []
            def respond():
                try:
                    query, peer = server.recvfrom(512)
                    owner = b'\x09_services\x07_dns-sd\x04_udp\x05local\x00'
                    self.assertEqual(query[12:], owner + b'\x00\x0c\x00\x01')
                    answers = bytearray()
                    for proto in (b'_tcp', b'_udp', b'_tcp'):
                        target = b'\x08_example\x04' + proto + b'\x05local\x00'
                        answers.extend(b'\xc0\x0c' + struct.pack('!HHIH', 12, 1, 120, len(target)) + target)
                    header = query[:2] + b'\x84\x00' + struct.pack('!HHHH', 1, 3, 0, 0)
                    server.sendto(header + query[12:] + answers, peer)
                except BaseException as error:
                    errors.append(error)
            thread = threading.Thread(target=respond); thread.start()
            got = enumerate_types(self.wire, '127.0.0.1', {'127.0.0.1'}, threading.Event(), server.getsockname(), 0.15)
            thread.join(); self.assertFalse(errors, errors)
            self.assertEqual(got, ['_example._tcp', '_example._udp'])

    def test_xml_entities_and_hostile_urls(self):
        device = self.wire.device(b'<root><device><friendlyName>Sal&#243;n &#x26; TV</friendlyName></device></root>')
        self.assertEqual(device.friendly.decode(), 'Salón & TV')
        cdata = self.wire.device(b'<root><device><friendlyName><![CDATA[TV & Audio]]><!-- note --></friendlyName></device></root>')
        self.assertEqual(cdata.friendly, b'TV & Audio')
        self.assertIsNone(self.wire.device(b'<root><device><friendlyName><b>Wrong</b></friendlyName></device></root>'))
        self.assertIsNone(self.wire.url_port('http://127.0.0.1@elsewhere/a', '127.0.0.1'))
        self.assertIsNone(self.wire.url_port('http://127.0.0.2/a', '127.0.0.1'))


if __name__ == '__main__':
    unittest.main()
