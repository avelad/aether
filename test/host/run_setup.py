#!/usr/bin/env python3
"""Run the actual first-boot wizard with isolated card/store/NVS fixtures."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--shots', type=Path)
p.add_argument('--full', action='store_true', help='all six languages')
args = p.parse_args()
workspace = Path(tempfile.mkdtemp(prefix='aether-setup-'))
shots = (args.shots or workspace / 'shots').resolve()
failures = []


def run(name, panel='tft', wide=False, lang=1, card=False, stop=None,
        fixture=None, insert=False, no_pin=False, exfat=False):
    folder = fixture or workspace / name
    folder.mkdir(parents=True, exist_ok=True)
    store = folder / 'store'
    store.mkdir(exist_ok=True)
    sd = folder / 'card'
    if card:
        sd.mkdir(exist_ok=True)
    capture = shots / name
    capture.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, SDL_VIDEODRIVER=os.environ.get('SDL_VIDEODRIVER', 'dummy'),
               AETHER_SIM_SD=str(sd), AETHER_SIM_STORE=str(store),
               AETHER_SETUP_SHOTS=str(capture), AETHER_SETUP_LANG=str(lang))
    if stop:
        env['AETHER_SETUP_STOP'] = stop
    if no_pin:
        env['AETHER_SETUP_NO_PIN'] = '1'
    if exfat:
        env['AETHER_SIM_SD_EXFAT'] = '1'
    if insert:
        env['AETHER_SETUP_INSERT'] = '1'
    cmd = [str(ROOT / 'sim/build/aether_sim'), '--test-setup', '--panel', panel]
    if wide:
        cmd.append('--landscape')
    try:
        result = subprocess.run(cmd, cwd=folder, env=env, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                timeout=45)
        output = result.stdout
        good = result.returncode == 0 and not any(x in output for x in
                   ['FAIL:', 'E touch:', 'E font:', 'E theme:'])
    except subprocess.TimeoutExpired as exc:
        output = str(exc)
        good = False
    (folder / (name + '.log')).write_text(output)
    nvs_file = folder / 'sim_nvs.txt'
    records = nvs_file.read_text().splitlines() if nvs_file.exists() else []
    if stop:
        # These values are independent expectations, not read from the UI.
        good &= not any(line.startswith(('setup\tdone\ti\t1',
                                        'setup\tname\t', 'lock\tpin\t',
                                        'time\ttz\t', 'i18n\tlang\t'))
                        for line in records)
    else:
        good &= 'setup\tdone\ti\t1' in records
        good &= 'setup\tname\ts\tAether Test' in records
        good &= ('lock\tpin\ts\t' if no_pin else 'lock\tpin\ts\t123456') in records
        good &= 'time\ttzlabel\ts\tMadrid' in records
        good &= f'display\trot\ti\t{0 if wide else 90}' in records
        boot_env = dict(env, AETHER_SETUP_EXPECT_DONE=str(0 if wide else 90))
        try:
            boot = subprocess.run(cmd, cwd=folder, env=boot_env, text=True,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=30)
            (folder / (name + '-completed-boot.log')).write_text(boot.stdout)
            good &= boot.returncode == 0 and 'FAIL:' not in boot.stdout
        except subprocess.TimeoutExpired:
            good = False
    print(('PASS' if good else 'FAIL'), name, flush=True)
    if not good:
        failures.append((name, folder / (name + '.log')))
    return folder


for panel in ['amoled', 'tft']:
    for wide in [False, True]:
        for lang in range(6) if args.full else [0, 1]:
            run(f'{panel}-{wide}-lang{lang}', panel, wide, lang,
                card=(lang + int(wide)) % 2 == 0)

for checkpoint in ['language', 'language-rotated', 'name-keyboard', 'clock', 'manual-clock',
                   'pin-entry', 'pin-confirm', 'card', 'calibration-running', 'ready']:
    folder = run('interrupt-' + checkpoint, stop=checkpoint)
    # A new process has fresh RAM, as with a reset or a power cycle.
    run('reboot-' + checkpoint, stop='language', fixture=folder)

run('insert-card-during-setup', insert=True)
run('exfat-card-during-setup', exfat=True, insert=True)
run('without-pin', card=True, no_pin=True)
for name, log in failures:
    print(name, log)
print(f'Captures: {shots}\nLogs: {workspace}')
raise SystemExit(bool(failures))
