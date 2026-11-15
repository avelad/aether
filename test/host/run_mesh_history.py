#!/usr/bin/env python3
"""Restart the production simulator against actual independent store directories."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix='aether-mesh-history-') as directory:
    root=Path(directory)
    baseline=root/'seed'; baseline.mkdir()
    (baseline/'store').mkdir(); (baseline/'sdcard').mkdir()
    shutil.copy2(ROOT/'test/ui/maps-nvs.txt',baseline/'sim_nvs.txt')
    def run(work,mode,clock):
        env=dict(os.environ,SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy',AETHER_PANEL='tft',
                 AETHER_TEST_MESH_HISTORY=mode,AETHER_MESH_HISTORY_CLOCK=str(clock),
                 AETHER_SIM_STORE=str(work/'store'),AETHER_SIM_SD=str(work/'sdcard'),AETHER_SCAN_FEED='/nonexistent')
        result=subprocess.run([str(ROOT/'sim/build/aether_sim'),'--test-meshtastic'],cwd=work,env=env,
                              stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=180)
        (root/(mode+'.log')).write_text(result.stdout)
        print(mode+': '+result.stdout.splitlines()[-1],flush=True)
        if result.returncode:
            print(result.stdout)
            raise SystemExit(result.returncode)
    run(baseline,'seed',1704067300)
    checkpoint=baseline/'store/mesh-history.bin'
    raw=checkpoint.read_bytes()
    assert len(raw)>34 and hashlib.sha256(raw[:-32]).digest()==raw[-32:]
    # Raw identity material must never be serialized in the checkpoint.
    assert bytes([0xa5])*32 not in raw
    for mode,clock in [('restore',1704067400),('nogps',1704067400),('moved',1704067400),
                       ('expired',1704069300),('stale',1704114200),('unknown',0),('delayed',0),
                       ('delayed-live',0),('context',1704067400),('corrupt',1704067400),('write-failure',1704067400)]:
        work=root/mode; shutil.copytree(baseline,work)
        if mode=='corrupt':
            broken=bytearray(raw); broken[20]^=1
            (work/'store/mesh-history.bin').write_bytes(broken)
        run(work,mode,clock)
    print('Mesh history: restart, RF revalidation, mobility, clock, context, corruption and failed-write recovery passed.')
