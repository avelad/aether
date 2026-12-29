#!/usr/bin/env python3
"""Run os_appload in the simulator against apps built from test/apps/probe.

A scratch card gets development directories -- probe (leaks a timer, a task,
a block, a file and a top-layer object, and checks its data file and NVS),
missing (imports a name outside the API), newer (asks for API 2.9), older,
crasher, 2048 (played by swipes), the cheat sheets, Walkie (its NVS settings
moved to the card), wM-Bus (the simulated meters, on the LR2021), FM radio (a
made-up band) and Sky (its clock set by the test), built
from apps/, points (test/apps/points: the position, points on Maps, which the
second run finds after the restart, and LoRa), fetch (test/apps/fetch: a text
from the internet) and nofetch, the same code with a manifest that does not
name "internet" -- and three packages: signed (by a key the simulator is told
to trust), tampered (one byte of its code changed after signing) and stranger
(signed by a key it does not trust). A second run leaves the "opening" mark for
crasher with a panic reset reason, as a crash while opening it would, and
checks safe mode. Every https:// request of the run goes to a server of this
script, never to the network. Both panels; --shots writes the screens,
--points, --aprs, --sky, --fm and --fetch run only that app's steps."""
from pathlib import Path
import argparse
from concurrent.futures import ThreadPoolExecutor
import atexit
import http.server
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/apps'))
import aeapp  # noqa: E402

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser()
parser.add_argument('--shots', type=Path)
parser.add_argument('--points', action='store_true', help='only the position, Maps and LoRa steps')
parser.add_argument('--aprs', action='store_true', help='only the APRS app')
parser.add_argument('--sky', action='store_true', help='only the Sky app, in the first run')
parser.add_argument('--fm', action='store_true', help='only the FM radio, in the first run')
parser.add_argument('--net', action='store_true', help='only the sockets, TLS, ping, request, WebSocket, server and MQTT steps')
parser.add_argument('--fetch', action='store_true', help='only the download steps')
args = parser.parse_args()


class Internet(http.server.BaseHTTPRequestHandler):
    """What answers https://<host>/<path>, rewritten to
    http://<this>/<panel>/<host>/<path> (sim/http_sim.c). example.org is
    Fetch's and celestrak.org Sky's; anything else is not there."""
    TEXTS = {'orbits.csv': b'0123456789' * 1000, 'full': b'A' * 16384, 'big': b'A' * 16385, 'slow': b'late'}
    # Invented orbits, in CelesTrak's columns: nobody's real ones.
    COLUMNS = ('OBJECT_NAME,OBJECT_ID,EPOCH,MEAN_MOTION,ECCENTRICITY,INCLINATION,RA_OF_ASC_NODE,ARG_OF_PERICENTER,'
               'MEAN_ANOMALY,EPHEMERIS_TYPE,CLASSIFICATION_TYPE,NORAD_CAT_ID,ELEMENT_SET_NO,REV_AT_EPOCH,BSTAR,'
               'MEAN_MOTION_DOT,MEAN_MOTION_DDOT')
    ISS = 'ISS (ZARYA),1998-067A,2026-08-10T06:00:00.000000,15.5,.001,51.6,210,0,240,0,U,25544,1,1,.0001,0,0'
    METEOR = 'METEOR-M2 3,2023-091A,2026-08-10T05:00:00.000000,14.2,.001,98.6,100,0,0,0,U,57166,1,1,.0001,0,0'
    ORBITS = {'visual': ISS, 'weather': METEOR, 'amateur': ISS}
    asked = {}  # what CelesTrak was asked, by panel; the first is refused

    def orbits(self, panel, path):
        asked = self.asked.setdefault(panel, [])
        asked.append(path)
        group = path.partition('GROUP=')[2].partition('&')[0]
        if len(asked) == 1 or group not in self.ORBITS:
            return 503, b'no'
        return 200, f'{self.COLUMNS}\r\n{self.ORBITS[group]}\r\n'.encode()

    def do_GET(self):
        panel, host, path = self.path.lstrip('/').split('/', 2)
        text = self.TEXTS.get(path) if host == 'example.org' else None
        status = int(path) if host == 'example.org' and path.isdigit() else 200 if text else 404
        if path == 'slow':
            time.sleep(2)
        text = text or b'no'
        if host == 'celestrak.org':
            status, text = self.orbits(panel, path)
        try:
            self.send_response(status)
            self.send_header('Content-Length', str(len(text)))
            self.end_headers()
            self.wfile.write(text)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def log_message(self, *args):
        pass


internet = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Internet)
threading.Thread(target=internet.serve_forever, daemon=True).start()

# The web app's server, by plain sockets: web_server.py, without TLS.
web_folder = tempfile.TemporaryDirectory(prefix='aether-web-')
web_ports = Path(web_folder.name) / 'ports'
web_server = subprocess.Popen([sys.executable, str(root / 'test/host/web_server.py'), '-', '-', str(web_ports)])
atexit.register(web_server.kill)

# The home app's broker.
mqtt_port = Path(web_folder.name) / 'broker.port'
mqtt_broker = subprocess.Popen([sys.executable, str(root / 'test/host/mqtt_broker.py'), web_folder.name])
atexit.register(mqtt_broker.kill)

subprocess.run(['cmake', '-S', 'sim', '-B', 'sim/build', '-DCMAKE_BUILD_TYPE=Debug'], cwd=root, check=True)
subprocess.run(['cmake', '--build', 'sim/build', '-j', '4'], cwd=root, check=True)
probe = root / 'test/apps/probe'
manifest = json.loads((probe / 'manifest.json').read_text())
apps = {'probe': ([], 'Probe', '2.0'), 'missing': (['-D', 'PROBE_MISSING'], 'Missing', '2.0'),
        'newer': ([], 'Newer', '2.9'), 'older': ([], 'Older', '1.9'), 'crasher': ([], 'Crasher', '2.0')}

printing = threading.Lock()


def net_port(panel):
    """The network app's: the two panels run at once on this machine."""
    return 18080 if panel == 'tft' else 18081


def run(panel):
    with tempfile.TemporaryDirectory(prefix='aether-appload-') as temporary:
        folder = Path(temporary)
        card = folder / 'sd'
        for app, (defines, name, api) in apps.items():
            d = card / 'apps' / app
            d.mkdir(parents=True)
            env = dict(os.environ, AETHER_APP_ALLOW_OUTSIDE='1') if app == 'missing' else None
            subprocess.run([sys.executable, str(root / 'tools/apps/build-app.py'), 'sim/build', str(d / 'app.so'),
                            str(probe / 'probe.c'), *defines], cwd=root, env=env, check=True)
            m = dict(manifest, id=app, api=api, name={'en': name, 'es': 'Sonda' if app == 'probe' else name})
            (d / 'manifest.json').write_text(json.dumps(m))
            shutil.copy(probe / 'icon.png', d / 'icon.png')
        # The test app of position, points on Maps, LoRa.
        points = root / 'test/apps/points'
        d = card / 'apps/points'
        d.mkdir(parents=True)
        subprocess.run([sys.executable, str(root / 'tools/apps/build-app.py'), 'sim/build', str(d / 'app.so'),
                        str(points / 'points.c')], cwd=root, check=True)
        for f in ('manifest.json', 'icon.png'):
            shutil.copy(points / f, d / f)
        # A text from the internet; and the same app not naming it.
        fetch = root / 'test/apps/fetch'
        for app, name, uses in (('fetch', 'Fetch', ['internet']), ('nofetch', 'Nofetch', ['gps'])):
            d = card / 'apps' / app
            d.mkdir(parents=True)
            subprocess.run([sys.executable, str(root / 'tools/apps/build-app.py'), 'sim/build', str(d / 'app.so'),
                            str(fetch / 'fetch.c')], cwd=root, check=True)
            m = dict(json.loads((fetch / 'manifest.json').read_text()), id=app, name={'en': name}, uses=uses)
            (d / 'manifest.json').write_text(json.dumps(m))
            shutil.copy(fetch / 'icon.png', d / 'icon.png')
        # Sockets; and the same app without naming the network's own nor a server.
        net = root / 'test/apps/sockets'
        for app, name, uses in (('sockets', 'Sockets', ['internet', 'lan', 'server']), ('nosockets', 'Nosockets', ['internet'])):
            d = card / 'apps' / app
            d.mkdir(parents=True)
            subprocess.run([sys.executable, str(root / 'tools/apps/build-app.py'), 'sim/build', str(d / 'app.so'),
                            str(net / 'sockets.c'), '-D', f'PORT={net_port(panel)}'], cwd=root, check=True)
            m = dict(json.loads((net / 'manifest.json').read_text()), id=app, name={'en': name}, uses=uses)
            (d / 'manifest.json').write_text(json.dumps(m))
            shutil.copy(net / 'icon.png', d / 'icon.png')
        # HTTP requests and WebSockets.
        web = root / 'test/apps/web'
        d = card / 'apps/web'
        d.mkdir(parents=True)
        at = f'127.0.0.1:{web_ports.read_text().split()[0]}'
        subprocess.run([sys.executable, str(root / 'tools/apps/build-app.py'), 'sim/build', str(d / 'app.so'),
                        str(web / 'web.c'), '-D', f'WEB_URL="http://{at}"', '-D', f'WS_URL="ws://{at}/ws/web"'],
                       cwd=root, check=True)
        for f in ('manifest.json', 'icon.png'):
            shutil.copy(web / f, d / f)
        # A web server, MQTT and the local network.
        home = root / 'test/apps/home'
        d = card / 'apps/home'
        d.mkdir(parents=True)
        subprocess.run([sys.executable, str(root / 'tools/apps/build-app.py'), 'sim/build', str(d / 'app.so'),
                        str(home / 'home.c'), '--lib', 'mqtt', '-D', f'PORT={net_port(panel)}', '-D', 'BROKER="127.0.0.1"',
                        '-D', f'BROKER_PORT={mqtt_port.read_text()}', '-D', 'HOST="127.0.0.1"'], cwd=root, check=True)
        for f in ('manifest.json', 'icon.png'):
            shutil.copy(home / f, d / f)
        # The published apps: their own sources, strings, manifests and APIs.
        for app in ('2048', 'aprs', 'cheatsheets', 'fm', 'lorawan', 'sky', 'walkie', 'wmbus'):
            d = card / 'apps' / app
            d.mkdir(parents=True)
            api = json.loads((root / 'apps' / app / 'manifest.json').read_text())['api']
            subprocess.run([sys.executable, str(root / 'tools/apps/build-app.py'), 'sim/build', str(d / 'app.so'),
                            *sorted(str(p) for p in (root / 'apps' / app / 'src').glob('*.c')),
                            '--i18n', str(root / 'apps' / app / 'i18n'), '--api', api], cwd=root, check=True)
            for f in ('manifest.json', 'icon.png'):
                shutil.copy(root / 'apps' / app / f, d / f)
        trusted, stranger = os.urandom(32), os.urandom(32)
        probe_so = (card / 'apps/probe/app.so').read_bytes()
        icon = (probe / 'icon.png').read_bytes()
        for app, key in (('signed', trusted), ('tampered', trusted), ('stranger', stranger)):
            m = dict(manifest, id=app, name={'en': app.capitalize()})
            data = bytearray(aeapp.build([('manifest.json', json.dumps(m).encode()), ('app.so', probe_so),
                                          ('icon.png', icon)], key))
            if app == 'tampered':
                data[len(data) // 2] ^= 1  # in app.so
            (card / 'apps' / f'{app}.aeapp').write_bytes(bytes(data))
        for safe in (False, True):
            # Settings a Walkie that kept them in NVS left behind.
            walkie = ''.join(f'walkie\t{k}\ti\t{v}\n' for k, v in (('ch', 5), ('ctcss', 12), ('sq', 4), ('pwr', 1),
                                                                     ('tmo', 180), ('roger', 1), ('latch', 1),
                                                                     ('notice', 1)))
            nvs = 'setup\tdone\ti\t1\n' + walkie + ('appload\topening\ts\tcrasher\n' if safe else '')
            (folder / 'sim_nvs.txt').write_text(nvs)
            env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy', AETHER_SIM_SD=str(card), AETHER_SIM_LORA='lr2021',
                       AETHER_SIM_STORE=str(folder / 'store'),
                       AETHER_SIM_HTTP_REWRITE=f'https://=>http://127.0.0.1:{internet.server_address[1]}/{panel}/',
                       AETHER_NET_PORT=str(net_port(panel)),
                       AETHER_SIM_APP_KEYS=aeapp.secret_to_public(trusted).hex())
            env.pop('AETHER_SIM_RESET_REASON', None)
            if args.points:
                env['AETHER_APPLOAD_POINTS'] = '1'
            if args.aprs:
                env['AETHER_APPLOAD_APRS'] = '1'
            if args.sky:
                if safe:
                    continue
                env['AETHER_APPLOAD_SKY'] = '1'
            if args.fm:
                if safe:
                    continue
                env['AETHER_APPLOAD_FM'] = '1'
            if args.net:
                env['AETHER_APPLOAD_NET'] = '1'
            if args.fetch:
                env['AETHER_APPLOAD_FETCH'] = '1'
            if safe:
                env['AETHER_SIM_RESET_REASON'] = 'panic'
            if args.shots:
                shots = args.shots.resolve() / panel
                shots.mkdir(parents=True, exist_ok=True)
                env['AETHER_APPLOAD_SHOTS'] = str(shots)
            ran = subprocess.run([str(root / 'sim/build/aether_sim'), '--test-appload', '--panel', panel],
                                 cwd=folder, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            with printing:
                sys.stdout.buffer.write(ran.stdout)
                sys.stdout.flush()
            ran.check_returncode()
        # Refused once and then each group once: Sky never insists.
        asked = len(Internet.asked.get(panel, []))
        if asked != (0 if args.points or args.aprs or args.fetch or args.net or args.fm else 4):
            raise SystemExit(f'{panel}: CelesTrak was asked {asked} times')


# Each panel has its own card and process, so they run at the same time.
with ThreadPoolExecutor() as pool:
    list(pool.map(run, ('tft', 'amoled')))
