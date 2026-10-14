#!/usr/bin/env python3
"""Run the real IR UI/service with isolated cards on both shipping panels."""
from pathlib import Path
import argparse
import os
import subprocess
import tempfile

root=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser()
parser.add_argument('--shots',type=Path)
args=parser.parse_args()
subprocess.run(['cmake','-S','sim','-B','sim/build','-DCMAKE_BUILD_TYPE=Debug'],cwd=root,check=True)
subprocess.run(['cmake','--build','sim/build','-j','4'],cwd=root,check=True)
for panel,spanish in (('tft',True),('amoled',True),('tft',False)):
    with tempfile.TemporaryDirectory(prefix='aether-ir-ui-') as temporary:
        folder=Path(temporary)
        card=folder/'sd'; card.mkdir()
        (folder/'sim_nvs.txt').write_text('setup\tdone\ti\t1\n')
        env=dict(os.environ,SDL_VIDEODRIVER='dummy',AETHER_SIM_BOARD='air',AETHER_SIM_SD=str(card),AETHER_SIM_STORE=str(folder/'store'))
        env.pop('AETHER_KEYBOARD',None)
        if spanish: env['AETHER_INFRARED_SPANISH']='1'
        else: env.pop('AETHER_INFRARED_SPANISH',None)
        if args.shots:
            shots=args.shots.resolve()/(panel+('-es' if spanish else '-en')); shots.mkdir(parents=True,exist_ok=True)
            env['AETHER_INFRARED_SHOTS']=str(shots)
        subprocess.run([str(root/'sim/build/aether_sim'),'--test-infrared','--panel',panel],cwd=folder,env=env,check=True)
