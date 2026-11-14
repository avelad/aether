#!/usr/bin/env python3
"""Exercise production mesh security and its existing-channel controls."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--binary',type=Path,default=ROOT/'sim/build/aether_sim')
parser.add_argument('--shots',type=Path)
args = parser.parse_args()
for panel in ('tft','amoled'):
    for suite,flag,argument in [('security','AETHER_TEST_MESH_SECURITY_ONLY','--test-meshtastic'),
                                ('channels','AETHER_MESH_UI_REMOVE_ONLY','--test-mesh-ui')]:
        with tempfile.TemporaryDirectory(prefix='aether-mesh-security-ui-') as directory:
            work=Path(directory)
            (work/'sdcard').mkdir(); (work/'store').mkdir()
            shutil.copy2(ROOT/'test/ui/maps-nvs.txt',work/'sim_nvs.txt')
            env=dict(os.environ,SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy',AETHER_PANEL=panel,
                     AETHER_SIM_SD=str(work/'sdcard'),AETHER_SIM_STORE=str(work/'store'),
                     AETHER_SCAN_FEED='/nonexistent',**{flag:'1'})
            if args.shots:
                shots=args.shots.resolve()/panel
                shots.mkdir(parents=True,exist_ok=True)
                env['AETHER_MESH_UI_SHOTS']=str(shots)
            result=subprocess.run([str(args.binary.resolve()),argument],env=env,cwd=work,
                                  stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=300)
            if args.shots:(shots/f'{suite}.log').write_text(result.stdout)
            print(f'{panel} {suite}: {result.stdout.splitlines()[-1]}',flush=True)
            if result.returncode:
                print(result.stdout)
                raise SystemExit(result.returncode)
