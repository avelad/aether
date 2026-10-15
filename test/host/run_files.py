#!/usr/bin/env python3
"""Exercise Files' actual UI/workers against isolated known card contents."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import wave
from PIL import Image
ROOT=Path(__file__).resolve().parents[2]
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--shots',type=Path)
p.add_argument('--binary',type=Path,default=ROOT/'sim/build/aether_sim')
p.add_argument('--panel',choices=('tft','amoled','both'),default='both')
a=p.parse_args()
for panel in (('tft','amoled') if a.panel=='both' else (a.panel,)):
 with tempfile.TemporaryDirectory(prefix='aether-files-test-') as directory:
  work=Path(directory);card=work/'sdcard';card.mkdir();(work/'store').mkdir()
  for folder in ('00 Ops portrait','01 Ops landscape'):
   ops=card/folder;ops.mkdir();(ops/'Destination').mkdir()
   for name,text in [('a.txt','Independent alpha bytes\n'),('b.txt','Independent beta bytes\n'),('move-me.txt','Independent moved bytes\n'),('sample-a.txt','First selection\n'),('sample-b.txt','Second selection\n')]:
    (ops/name).write_text(text)
   (ops/'long.txt').write_text('Long preview\n'+'Independent expected paragraph.\n'*1000)
  music=card/'Music';music.mkdir()
  for name in ('01-first.wav','02-chosen.wav'):
   with wave.open(str(music/name),'wb') as audio:
    audio.setnchannels(2);audio.setsampwidth(2);audio.setframerate(8000);audio.writeframes(bytes(8000*4*90))
  photos=card/'DCIM';photos.mkdir();Image.new('RGB',(640,400),(30,140,75)).save(photos/'photo.png')
  large=card/'Large';large.mkdir()
  for i in range(5000):(large/f'entry-{i:04d}.txt').write_text(f'Independent entry {i}\n')
  long_name='Long folder '+('x'*218)
  long_dir=card/'Long paths'/long_name;long_dir.mkdir(parents=True)
  target='chosen-document-with-a-long-name.txt'
  (long_dir/target).write_text('EXPECTED LONG DOCUMENT\n')
  logical='/sdcard/Long paths/'+long_name+'/'+target
  wrong=logical[:255].rsplit('/',1)[-1]
  if wrong and wrong not in ('Long paths',long_name): (long_dir/wrong).write_text('WRONG TRUNCATED FILE\n')
  shutil.copy2(ROOT/'test/ui/maps-nvs.txt',work/'sim_nvs.txt')
  env=dict(os.environ,SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy',AETHER_PANEL=panel,AETHER_SIM_SD=str(card),AETHER_SIM_STORE=str(work/'store'),AETHER_SCAN_FEED='/nonexistent',AETHER_FILES_LONG_NAME=long_name)
  env.pop('AETHER_KEYBOARD',None)
  if a.shots:
   a.shots.resolve().mkdir(parents=True,exist_ok=True);env['AETHER_FILES_SHOTS']=str(a.shots.resolve())
  print(f'{panel}:',flush=True)
  r=subprocess.run([str(a.binary.resolve()),'--test-files'],cwd=work,env=env,stdout=sys.stdout,stderr=subprocess.STDOUT,text=True,timeout=180)
  if r.returncode:raise SystemExit(r.returncode)
