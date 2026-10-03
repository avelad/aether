#!/usr/bin/env python3
"""Host LAN discovery; stdout is a bounded, tab-separated snapshot stream.

macOS ping triggers neighbour discovery, then arp supplies the actual MACs.
Bonjour supplies common service announcements. No privileged raw-ARP socket or
Wi-Fi/BLE bridge changes are needed. Discovery is limited to the current /24.
"""
import argparse
import concurrent.futures
import ipaddress
import re
import signal
import subprocess
import sys
import threading
import time

STOP = threading.Event()
CHILDREN = set()
OUTPUT_LOCK = threading.Lock()
CHILD_LOCK = threading.RLock()
TYPES = ['_http._tcp', '_https._tcp', '_ssh._tcp', '_ipp._tcp',
         '_printer._tcp', '_smb._tcp', '_airplay._tcp', '_workstation._tcp']


def shutdown(*_):
    STOP.set()
    with CHILD_LOCK:
        for child in list(CHILDREN):
            try:
                child.terminate()
            except ProcessLookupError:
                pass


def command(args, timeout):
    if STOP.is_set():
        return ''
    with CHILD_LOCK:
        if STOP.is_set():
            return ''
        child = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        CHILDREN.add(child)
    try:
        try:
            out = child.communicate(timeout=timeout)[0]
        except subprocess.TimeoutExpired:
            child.kill()
            out = child.communicate()[0]
        return out.decode('utf-8', errors='replace')
    finally:
        with CHILD_LOCK:
            CHILDREN.discard(child)


def emit(*fields):
    if not STOP.is_set():
        with OUTPUT_LOCK:
            print('\t'.join(str(f).replace('\t', ' ').replace('\n', ' ') for f in fields), flush=True)


def scan_addresses(ip, mask):
    network = ipaddress.IPv4Network(f'{ip}/{mask}', strict=False)
    if network.num_addresses > 256:
        network = ipaddress.IPv4Network(f'{ip}/24', strict=False)
    return [str(ipaddress.IPv4Address(addr)) for addr in range(
        int(network.network_address) + 1, int(network.broadcast_address))]


def neighbours(text, iface, addresses):
    rows = {}
    for line in text.splitlines():
        match = re.search(r'\(([0-9.]+)\) at ([0-9a-f:]+) on (\S+)', line, re.I)
        if match and match[3] == iface and match[1] in addresses:
            parts = match[2].split(':')
            if len(parts) == 6 and all(re.fullmatch(r'[0-9a-f]{1,2}', part, re.I) for part in parts):
                rows[match[1]] = ':'.join(f'{int(part, 16):02x}' for part in parts)
    return rows


def dns_name(ip, source, servers):
    for server in dict.fromkeys(servers):
        if not server or server == '0.0.0.0' or STOP.is_set():
            continue
        out = command(['dig', '-b', source, '@' + server, '-x', ip,
                       '+short', '+time=1', '+tries=1'], 0.45)
        for line in out.splitlines():
            name = line.rstrip('.')
            if len(name.encode()) < 64 and re.fullmatch(r'[A-Za-z0-9_.-]+', name):
                return name
    return ''


def browse(kind):
    text = command(['dns-sd', '-B', kind, 'local.'], 2.5)
    names = set()
    for line in text.splitlines():
        fields = line.split(None, 6)
        if len(fields) == 7 and fields[1] == 'Add' and fields[3] != '1':
            names.add(fields[6])
    return [(name, kind) for name in names]


def resolve_service(item):
    name, kind, deadline = item
    if time.monotonic() >= deadline:
        return None
    text = command(['dns-sd', '-L', name, kind, 'local.'], 1.5)
    match = re.search(r'can be reached at ([^\s:]+):([0-9]+)', text)
    if not match:
        return None
    host, port = match[1].rstrip('.'), int(match[2])
    if time.monotonic() >= deadline:
        return None
    text = command(['dns-sd', '-G', 'v4', host], 1.5)
    addresses = re.findall(r'\s((?:[0-9]{1,3}\.){3}[0-9]{1,3})\s+[0-9]+\s*$', text, re.M)
    return name, kind, host, port, list(dict.fromkeys(addresses))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--ip', required=True)
    parser.add_argument('--mask', required=True)
    parser.add_argument('--gateway', default='')
    parser.add_argument('--dns', default='')
    parser.add_argument('--interface', required=True)
    parser.add_argument('--services-only', action='store_true')
    args = parser.parse_args()
    for sig in (signal.SIGTERM, signal.SIGINT):
        signal.signal(sig, shutdown)
    addresses = scan_addresses(args.ip, args.mask)
    allowed = set(addresses) | {args.ip}
    rows = {}
    rows_lock = threading.RLock()
    dns = command(['scutil', '--dns'], 2)
    match = re.search(r'nameserver\[0\] : ([0-9.]+)', dns)
    if match:
        args.dns = match[1]

    def row(ip, mac='', rtt=-1, name='', evidence=0, dns_answer=False):
        with rows_lock:
            if ip not in rows and len(rows) >= 128:
                return
            old = rows.setdefault(ip, {'mac': '', 'rtt': -1, 'name': '', 'evidence': 0})
            if mac:
                old['mac'] = mac
            if rtt >= 0:
                old['rtt'] = rtt
            if name and (dns_answer or not old['name']):
                old['name'] = name
            old['evidence'] |= evidence
            emit('H', ip, old['mac'] or '-', old['rtt'], old['name'] or '-', old['evidence'])

    def mdns():
        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            services = list(dict.fromkeys(item for batch in pool.map(browse, TYPES) for item in batch))
            deadline = time.monotonic() + 10
            for result in pool.map(resolve_service, [(name, kind, deadline) for name, kind in services[:128]]):
                if STOP.is_set():
                    return
                if not result:
                    continue
                instance, kind, host, port, ips = result
                if not ips:
                    emit('S', instance, kind, host, port, '-')
                for ip in ips:
                    if ip not in allowed:
                        continue
                    row(ip, name=host, evidence=8)
                    emit('S', instance, kind, host, port, ip)

    if args.services_only:
        emit('P', 0, len(TYPES))
        mdns()
        emit('D')
        return

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as names_pool, \
            concurrent.futures.ThreadPoolExecutor(max_workers=1) as mdns_pool:
        queried = set()

        def name_host(ip):
            name = dns_name(ip, args.ip, [args.gateway, args.dns])
            if name:
                row(ip, name=name, dns_answer=True)

        def schedule(ip):
            with rows_lock:
                if ip not in rows or ip in queried:
                    return
                queried.add(ip)
            names_pool.submit(name_host, ip)

        def collect_neighbours():
            arp = neighbours(command(['arp', '-an'], 2), args.interface, allowed)
            for ip, mac in sorted(arp.items(), key=lambda item: int(ipaddress.IPv4Address(item[0]))):
                row(ip, mac=mac, evidence=1)
                schedule(ip)

        row(args.ip)
        schedule(args.ip)
        mdns_pool.submit(mdns)
        collect_neighbours()
        emit('P', 0, len(addresses))

        def ping(ip):
            if ip == args.ip:
                return ip, -1
            out = command(['ping', '-n', '-c', '1', '-W', '100', '-S', args.ip, ip], 1.5)
            match = re.search(r'time[=<]([0-9.]+)\s*ms', out)
            return ip, min(32767, round(float(match[1]))) if match else -1

        with concurrent.futures.ThreadPoolExecutor(max_workers=16) as pool:
            for progress, (ip, rtt) in enumerate(pool.map(ping, addresses), 1):
                if STOP.is_set():
                    return
                if rtt >= 0:
                    row(ip, rtt=rtt, evidence=2)
                    schedule(ip)
                if progress % 32 == 0:
                    collect_neighbours()
                emit('P', progress, len(addresses))
        collect_neighbours()
    emit('D')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        print(f'LAN bridge: {error}', file=sys.stderr)
        emit('E')
        sys.exit(1)
    finally:
        shutdown()
