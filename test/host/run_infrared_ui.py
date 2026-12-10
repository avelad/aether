#!/usr/bin/env python3
"""Run the real IR UI/service with isolated cards on both shipping panels."""
from pathlib import Path
import argparse
import http.server
import os
import subprocess
import tempfile
import threading
import time

root=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser()
parser.add_argument('--shots',type=Path)
args=parser.parse_args()
assets=root/'libraries/flipper-infrared/assets'

class Library(http.server.BaseHTTPRequestHandler):
    """good/: the vendored files. bad/: tv.ir with one bit flipped, same size.
    slow/: the vendored files at about 100 KB/s, to see and cancel a download."""
    def do_GET(self):
        parts=self.path.strip('/').split('/')
        if len(parts)!=2 or parts[0] not in ('good','bad','slow') or not (assets/parts[1]).is_file():
            self.send_error(404); return
        data=bytearray((assets/parts[1]).read_bytes())
        if parts[0]=='bad' and parts[1]=='tv.ir': data[100]^=1
        self.send_response(200)
        self.send_header('Content-Length',str(len(data)))
        self.end_headers()
        step=2048 if parts[0]=='slow' else len(data)
        try:
            for i in range(0,len(data),step):
                self.wfile.write(data[i:i+step])
                if parts[0]=='slow': self.wfile.flush(); time.sleep(0.02)
        except (BrokenPipeError,ConnectionResetError):
            pass
    def log_message(self,*args):
        pass

server=http.server.ThreadingHTTPServer(('127.0.0.1',0),Library)
threading.Thread(target=server.serve_forever,daemon=True).start()
subprocess.run(['cmake','-S','sim','-B','sim/build','-DCMAKE_BUILD_TYPE=Debug'],cwd=root,check=True)
subprocess.run(['cmake','--build','sim/build','-j','4'],cwd=root,check=True)
for panel,spanish in (('tft',True),('amoled',True),('tft',False)):
    with tempfile.TemporaryDirectory(prefix='aether-ir-ui-') as temporary:
        folder=Path(temporary)
        card=folder/'sd'; card.mkdir()
        (folder/'sim_nvs.txt').write_text('setup\tdone\ti\t1\n')
        env=dict(os.environ,SDL_VIDEODRIVER='dummy',AETHER_SIM_BOARD='air',AETHER_SIM_SD=str(card),AETHER_SIM_STORE=str(folder/'store'),
                 AETHER_IR_SERVER=f'http://127.0.0.1:{server.server_address[1]}',AETHER_IR_ASSETS=str(assets))
        env.pop('AETHER_KEYBOARD',None)
        if spanish: env['AETHER_INFRARED_SPANISH']='1'
        else: env.pop('AETHER_INFRARED_SPANISH',None)
        if args.shots:
            shots=args.shots.resolve()/(panel+('-es' if spanish else '-en')); shots.mkdir(parents=True,exist_ok=True)
            env['AETHER_INFRARED_SHOTS']=str(shots)
        subprocess.run([str(root/'sim/build/aether_sim'),'--test-infrared','--panel',panel],cwd=folder,env=env,check=True)
