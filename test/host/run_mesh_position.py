#!/usr/bin/env python3
"""Exercise channel consent, time-source priority and six-language position UI."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import runpy

ROOT=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--shots',type=Path)
parser.add_argument('--panel',choices=['tft','amoled','both'],default='both')
parser.add_argument('--service-only',action='store_true')
parser.add_argument('--ui-only',action='store_true')
args=parser.parse_args()
panels=['tft','amoled'] if args.panel=='both' else [args.panel]
for panel in panels:
    suites=[('position','AETHER_TEST_MESH_POSITION_ONLY','--test-meshtastic'),('time','AETHER_TEST_MESH_TIME_ONLY','--test-meshtastic')]
    if args.ui_only:suites=[]
    if not args.service_only:suites.append(('ui','AETHER_MESH_UI_POSITION_ONLY','--test-mesh-ui'))
    for suite,flag,argument in suites:
        with tempfile.TemporaryDirectory(prefix='aether-mesh-position-') as directory:
            work=Path(directory);(work/'store').mkdir();(work/'sdcard').mkdir()
            shutil.copy2(ROOT/'test/ui/maps-nvs.txt',work/'sim_nvs.txt')
            env=dict(os.environ,SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy',AETHER_PANEL=panel,
                AETHER_SIM_STORE=str(work/'store'),AETHER_SIM_SD=str(work/'sdcard'),AETHER_SCAN_FEED='/nonexistent',**{flag:'1'})
            if args.shots:
                shots=args.shots.resolve()/panel;shots.mkdir(parents=True,exist_ok=True)
                env['AETHER_MESH_UI_SHOTS']=str(shots)
            result=subprocess.run([str(ROOT/'sim/build/aether_sim'),argument],cwd=work,env=env,stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,text=True,timeout=600)
            if args.shots:(shots/(suite+'.log')).write_text(result.stdout)
            print(panel+' '+suite+': '+result.stdout.splitlines()[-1],flush=True)
            if result.returncode:
                print(result.stdout);raise SystemExit(result.returncode)

if not args.ui_only:
    with tempfile.TemporaryDirectory(prefix='aether-clock-origin-') as directory:
        work=Path(directory);(work/'store').mkdir();(work/'sdcard').mkdir()
        shutil.copy2(ROOT/'test/ui/maps-nvs.txt',work/'sim_nvs.txt')
        for phase in ['seed','weak-restart','strong-seed','strong-restart']:
            env=dict(os.environ,SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy',AETHER_PANEL='tft',
                AETHER_SIM_STORE=str(work/'store'),AETHER_SIM_SD=str(work/'sdcard'),AETHER_SCAN_FEED='/nonexistent',
                AETHER_RTC_VALID='0',AETHER_TEST_CLOCK_ORIGIN=phase)
            result=subprocess.run([str(ROOT/'sim/build/aether_sim'),'--test-meshtastic'],cwd=work,env=env,
                stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=120)
            print('clock '+phase+': '+result.stdout.splitlines()[-1],flush=True)
            if result.returncode:
                print(result.stdout);raise SystemExit(result.returncode)
            if phase=='seed':
                fixture=runpy.run_path(str(ROOT/'test/host/fixtures/mesh_history_vectors.py'))['fixture']
                (work/'store/mesh-history.bin').write_bytes(fixture())
