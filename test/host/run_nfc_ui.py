#!/usr/bin/env python3
"""Check NFC gating and label taps on each board and both simulator panels."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--sim', type=Path, default=ROOT / 'sim/build/aether_sim')
parser.add_argument('--shots', type=Path)
parser.add_argument('--cancel-only', action='store_true')
parser.add_argument('--classic-only', action='store_true')
parser.add_argument('--languages-only', action='store_true')
parser.add_argument('--scroll-only', action='store_true')
parser.add_argument('--magic-only', action='store_true')
parser.add_argument('--magic-languages', action='store_true')
parser.add_argument('--ultralight-only', action='store_true')
parser.add_argument('--unlock-only', action='store_true')
parser.add_argument('--dictionary-only', action='store_true')
parser.add_argument('--ultralight-languages', action='store_true')
parser.add_argument('--magic-read-only', action='store_true')
parser.add_argument('--magic-read-languages', action='store_true')
parser.add_argument('--profile')
parser.add_argument('--advanced-only', action='store_true')
parser.add_argument('--advanced-languages', action='store_true')
parser.add_argument('--vicinity-only', action='store_true')
parser.add_argument('--felica-only', action='store_true')
parser.add_argument('--transit-only', action='store_true')
parser.add_argument('--profiles-only', action='store_true')
parser.add_argument('--sync-only', action='store_true')
parser.add_argument('--selective-only', action='store_true')
parser.add_argument('--content-only', action='store_true')
parser.add_argument('--desfire-write-only', action='store_true')
parser.add_argument('--content-languages', action='store_true')
args = parser.parse_args()
sim = args.sim.resolve()
for board in ('v1', 'v2', 'air'):
    for panel in ('tft', 'amoled'):
        if args.sync_only and board=='air':
            continue
        if args.profile and args.profile!=f'{board}/{panel}':
            continue
        if board == 'air' and panel == 'amoled':
            continue  # AIR ships the HI8561 TFT only.
        with tempfile.TemporaryDirectory(prefix=f'aether-nfc-{board}-{panel}-') as folder:
            work = Path(folder)
            (work / 'sdcard').mkdir()
            shutil.copyfile(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
            env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                       AETHER_SIM_BOARD=board, AETHER_PANEL=panel,
                       AETHER_SIM_SD=str(work / 'sdcard'),
                       AETHER_SIM_STORE=str(work / 'store'),
                       AETHER_SCAN_FEED='/nonexistent-nfc-test')
            for key in ['AETHER_NFC_READ_MAGIC','AETHER_NFC_READ_MAGIC_UI','AETHER_NFC_READ_MAGIC_LANGUAGES','AETHER_NFC_CLASSIC','AETHER_NFC_COMPLETE','AETHER_NFC_TYPE4_FILE','AETHER_NFC_RECOVERY_EXTERNAL','AETHER_NFC_ADVANCED','AETHER_NFC_ADVANCED_LANGUAGES','AETHER_NFC_UL_UI','AETHER_NFC_UL_LANGUAGES','AETHER_NFC_MAGIC_UI','AETHER_NFC_MAGIC_LANGUAGES','AETHER_NFC_MAGIC_PARTIAL','AETHER_NFC_MAGIC_NO_KEYS','AETHER_NFC_MAGIC_SWAP']:
                env.pop(key,None)
            env['AETHER_NFC_FIXTURES']=str(ROOT/'test/host/fixtures')
            env.pop('AETHER_KEYBOARD', None)
            for key in ['AETHER_NFC_CONTENT_UI','AETHER_NFC_CONTENT_LANGUAGES','AETHER_NFC_CONTENT_EXPECT','AETHER_NFC_TYPE4_B']:
                env.pop(key,None)
            for key in ['AETHER_NFC_UL_DICT_MISS','AETHER_NFC_UL_DICT_PARTIAL',
                        'AETHER_NFC_UL_READER','AETHER_NFC_UL_EXPECT','AETHER_NFC_UL_UNLOCK_UI']:
                env.pop(key,None)
            env.pop('AETHER_NFC_SHOTS', None)
            if args.shots:
                shots = args.shots.resolve()
                shots.mkdir(parents=True, exist_ok=True)
                env['AETHER_NFC_SHOTS'] = str(shots)
            env.pop('AETHER_NFC_CANCEL_ONLY', None)
            runs = [('cancel', dict(env, AETHER_NFC_CANCEL_ONLY='1'))]
            if args.vicinity_only:
                runs=[('vicinity',dict(env,AETHER_NFC_V_UI='1'))]
            elif args.felica_only:
                runs=[('felica',dict(env,AETHER_NFC_F_UI='1'))]
            elif args.unlock_only:
                runs=[('unlock',dict(env,AETHER_NFC_UL_UNLOCK_UI='1'))]
            elif args.dictionary_only:
                runs=[('dictionary',dict(env,AETHER_NFC_DICTIONARY_UI='1'))]
            elif args.sync_only:
                runs=[('sync',dict(env,AETHER_NFC_SYNC_UI='1'))]
            elif args.selective_only:
                runs=[('selective',dict(env,AETHER_NFC_SELECTIVE_UI='1'))]
            elif args.desfire_write_only:
                runs=[('desfire-write',dict(env,AETHER_NFC_DESFIRE_WRITE_UI='1'))]
            elif args.profiles_only:
                runs=[('profiles',dict(env,AETHER_NFC_PROFILES_UI='1'))]
            elif args.transit_only:
                runs=[('transit',dict(env,AETHER_NFC_TRANSIT_UI='1'))]
            elif args.content_only or args.content_languages:
                read_env=dict(env,AETHER_NFC_CONTENT_UI='1')
                if args.content_languages:read_env['AETHER_NFC_CONTENT_LANGUAGES']='1'
                runs=[('content',read_env)]
            elif args.magic_read_only or args.magic_read_languages:
                read_env=dict(env,AETHER_NFC_READ_MAGIC_UI='1')
                if args.magic_read_languages:read_env['AETHER_NFC_READ_MAGIC_LANGUAGES']='1'
                runs=[('magic-reading',read_env)]
            elif args.ultralight_only or args.ultralight_languages:
                ul_env=dict(env,AETHER_NFC_UL_UI='1')
                if args.ultralight_languages:ul_env['AETHER_NFC_UL_LANGUAGES']='1'
                runs=[('ultralight',ul_env)]
            elif args.magic_only or args.magic_languages:
                magic_env=dict(env,AETHER_NFC_MAGIC_UI='1')
                if args.magic_languages:magic_env['AETHER_NFC_MAGIC_LANGUAGES']='1'
                runs=[('magic',magic_env)]
            elif args.advanced_only or args.advanced_languages:
                runs=[('advanced',dict(env,AETHER_NFC_ADVANCED='1',AETHER_NFC_ADVANCED_LANGUAGES='1' if args.advanced_languages else ''))]
            elif args.scroll_only:
                runs = [('scroll',dict(env,AETHER_NFC_SCROLL='1'))]
            elif args.languages_only:
                runs = [('languages',dict(env,AETHER_NFC_LANGUAGES='1'))]
            elif args.classic_only:
                runs = [('classic',dict(env,AETHER_NFC_CLASSIC_CAPACITIES='1'))]
            elif not args.cancel_only:
                runs.insert(0, ('normal', env))
            for case, run_env in runs:
                transit_timeout = 240 if args.transit_only else 90
                result = subprocess.run([str(sim), '--test-nfc'], cwd=work, env=run_env,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                        text=True, timeout=900 if args.content_only or args.content_languages else 900 if args.magic_read_only or args.magic_read_languages else 900 if args.ultralight_only or args.ultralight_languages else 900 if args.magic_languages else 240 if args.magic_only else 900 if args.advanced_languages else 150 if args.advanced_only else 120 if args.classic_only else transit_timeout)
                print(f'{board}/{panel}/{case}:\n{result.stdout}', flush=True)
                if result.returncode:
                    raise SystemExit(result.returncode)
