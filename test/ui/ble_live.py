#!/usr/bin/env python3
"""Check a Bluetooth value live: it connects, goes back to what was read, and tries again.

A stand-in answers for the bridge, with the lines of sim/bridge/README.md.

ble_live.py --picture <png> takes the guide's picture instead: most of a minute of it."""
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

root = Path(__file__).resolve().parents[2]
CONNECTING, DONE, LIVE, FAILED = 1, 4, 5, 6
TREE = [('180D', '2A37', 'N'), ('180F', '2A19', 'RN')]
OPEN = ['--click', 'Polar H10', '--settle-ms', '900', '--click-wait', 'See it live', '--settle-ms', '2500']
# name, packets before the link drops (None: never), actions, then the state, services,
# characteristics and depth of the view it must end in
scenarios = [
    ('live', None, [], LIVE, 2, 2, 3),
    ('rotate', None, ['--rotate-after'], LIVE, 2, 2, 3),
    ('back-to-what-was-read', None, ['--tap', '90,1116'], DONE, 2, 2, 2),
    ('lost', 3, [], FAILED, 2, 2, 3),
    ('lost-and-back', 3, ['--tap', '90,1116'], DONE, 2, 2, 2),
    ('try-again', 3, ['--click-wait', 'Try again', '--settle-ms', '600'], LIVE, 2, 2, 3),
]


def bridge(feed, packets, stop, pace=0.15):
    """Answers each request once; the second live link never drops."""
    last, live, sent, links = None, None, 0, 0
    lines = []

    def put():
        temporary = Path(str(feed) + '.gatt.tmp')
        temporary.write_text(''.join(line + '\n' for line in lines))
        temporary.replace(str(feed) + '.gatt')

    while not stop.wait(0.05):
        command = Path(str(feed) + '.cmd')
        match = re.match(r'REQ\t(\d+)\t(\w+)(?:\t(\S+))?', command.read_text()) if command.exists() else None
        if match and match.groups() != last:
            last = match.groups()
            live = None
            if last[1] == 'connect':
                lines = [f'G\t{last[0]}\tsvc\t{s}' for s, _, _ in TREE]
                lines += [f'G\t{last[0]}\tchr\t{s}\t{c}\t{p}' for s, c, p in TREE]
                lines += [f'G\t{last[0]}\tstate\tdone']
                put()
            elif last[1] == 'live':
                live, sent = last[0], 0
                links += 1
                lines = [f'G\t{live}\tstate\tlive']
        if live:
            if packets is not None and links == 1 and sent >= packets:
                lines += [f'G\t{live}\terr\tdropped\tlost', f'G\t{live}\tstate\tfailed']
                live = None
            else:
                lines += [f'G\t{last[0]}\tval\t{last[2]}\t-\t00{round(84 + 16 * math.sin(sent / 9) + 3 * math.sin(sent / 2)):02x}']
                sent += 1
            put()
            time.sleep(pace)


def check(scenario):
    name, packets, actions, *expected = scenario
    with tempfile.TemporaryDirectory(prefix='aether-ble-live-') as temporary:
        work = Path(temporary)
        (work / 'sim/store').mkdir(parents=True)
        shutil.copy(root / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        feed = work / 'feed.txt'
        shutil.copy(root / 'test/ui/feeds/beacons.txt', feed)
        stop = threading.Event()
        answering = threading.Thread(target=bridge, args=(feed, packets, stop))
        answering.start()
        try:
            result = subprocess.run([str(root / 'sim/build/aether_sim'), '--shot', 'ble',
                                     str(work / 'screen.bmp'), *OPEN, *actions], cwd=work,
                                    env=dict(os.environ, SDL_VIDEODRIVER='dummy', AETHER_PANEL='tft',
                                             AETHER_SCAN_FEED=str(feed)),
                                    capture_output=True, text=True, timeout=45)
        finally:
            stop.set()
            answering.join()
        log = result.stdout + result.stderr
        assert result.returncode == 0, name + '\n' + log
        session = re.search(r'I ble-session: state (\d+), sequence \d+, busy \d+, services (\d+), characteristics (\d+)', log)
        depth = re.search(r'view depth (\d+)', log)
        assert session and depth, name + '\n' + log
        actual = [*map(int, session.groups()), int(depth[1])]
        assert actual == expected, f'{name}: {actual}, expected {expected}'
        return name


def picture(out):
    from PIL import Image
    with tempfile.TemporaryDirectory(prefix='aether-ble-live-') as temporary:
        work = Path(temporary)
        (work / 'sim/store').mkdir(parents=True)
        shutil.copy(root / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        feed = work / 'feed.txt'
        shutil.copy(root / 'test/ui/feeds/beacons.txt', feed)
        stop = threading.Event()
        threading.Thread(target=bridge, args=(feed, None, stop, 0.9), daemon=True).start()
        subprocess.run([str(root / 'sim/build/aether_sim'), '--shot', 'ble', str(work / 'screen.bmp'),
                        *OPEN[:-1], '50000'], cwd=work, check=True, capture_output=True,
                       env=dict(os.environ, SDL_VIDEODRIVER='dummy', AETHER_SCAN_FEED=str(feed)))
        stop.set()
        im = Image.open(work / 'screen.bmp').convert('RGB')
        im = im.resize((im.width // 2, im.height // 2), Image.LANCZOS)
        im.quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).save(out, optimize=True)


if sys.argv[1:2] == ['--picture']:
    picture(sys.argv[2])
    sys.exit()

with ThreadPoolExecutor(3) as pool:
    for done in pool.map(check, scenarios):
        print(done + ': pass', flush=True)
