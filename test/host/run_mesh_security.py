#!/usr/bin/env python3
"""Build the production mesh stack with ASan/UBSan and independent vectors."""
import argparse, json, os, subprocess, tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--all',action='store_true',help='also run all existing mesh host suites')
args=parser.parse_args()
idf=Path(os.environ.get('IDF_PATH',Path.home()/'.espressif/v5.5.5/esp-idf'))
mbed=idf/'components/mbedtls/mbedtls'
units=['aes','aesce','ccm','cipher','cipher_wrap','sha256','ecp','ecp_curves','bignum','bignum_core','platform_util','constant_time']
mesh=['mesh_discovery','mesh_history','mesh_beacon','mesh_telemetry','mesh_access','mesh_air_policy','mesh_identity','mesh_hw_model','mesh_crypto','mesh_crypt','mesh_config','mesh_packet','mesh_proto','mesh_msg','mesh_msg_pkc','mesh_pkc','mesh_security','mesh_msgs','mesh_nodedb','mesh_profiles','mesh_presets','mesh_position','mesh_router','mesh_url','mesh_waypoints','mesh_geofence','mesh_paging']
with tempfile.TemporaryDirectory(prefix='aether-mesh-security-') as directory:
 work=Path(directory); objects=[]
 vec=json.loads((ROOT/'test/host/fixtures/mesh_security_vectors.json').read_text())
 arrays=[]
 for key,value in vec.items():
  if isinstance(value,str):
   try: raw=bytes.fromhex(value)
   except ValueError: continue
   arrays.append('static const unsigned char V_'+key.upper()+'[] = {'+','.join('0x%02x'%b for b in raw)+'};')
  elif isinstance(value,int): arrays.append(f'#define V_{key.upper()} {value}u')
 (work/'mesh_security_vectors.h').write_text('\n'.join(arrays)+'\n')
 common=['-O1','-g','-Wall','-Wextra','-I'+str(ROOT),'-I'+str(work),'-I'+str(ROOT/'components/meshtastic/include'),'-I'+str(ROOT/'components/board/include'),'-I'+str(mbed/'include'),'-I'+str(mbed/'library'),'-DMBEDTLS_CONFIG_FILE="test/host/mbedtls_host_config.h"','-DMBEDTLS_CIPHER_MODE_CTR','-DMESH_CONFIG_NO_STORE','-DMESH_MSGS_NO_STORE','-DMESH_NODEDB_NO_STORE','-DMESH_PROFILES_NO_STORE','-DMESH_WPS_NO_STORE','-DMESH_PKC_HOST_TEST']
 def run(cmd): subprocess.run(cmd,cwd=ROOT,check=True)
 for name in mesh:
  out=work/(name+'.o');run(['cc','-std=c11','-Werror','-fsanitize=address,undefined',*common,'-c',str(ROOT/f'components/meshtastic/{name}.c'),'-o',str(out)]);objects.append(str(out))
 for name in units:
  source=mbed/f'library/{name}.c'
  if not source.exists():continue
  out=work/('mbed_'+name+'.o');run(['cc','-std=c11','-fsanitize=address',*common,'-c',str(source),'-o',str(out)]);objects.append(str(out))
 for name in ['mesh_sign','XEdDSA','Ed25519','Curve25519','SHA512','Hash','Crypto','BigNumberUtil']:
  own=name=='mesh_sign';source=ROOT/(f'components/meshtastic/{name}.cpp' if own else f'libraries/meshtastic-crypto/{name}.cpp')
  out=work/(name+'.o');run(['c++','-std=c++17','-fsanitize=address,undefined' if own else '-fsanitize=address',*(['-Werror'] if own else []),*common,'-I'+str(ROOT/'libraries/meshtastic-crypto'),'-c',str(source),'-o',str(out)]);objects.append(str(out))
 archive=work/'libmesh.a';run(['ar','rcs',str(archive),*objects])
 tests=[ROOT/'test/host/test_mesh_security.c']
 if args.all:
  tests+=sorted(p for p in (ROOT/'test/host').glob('test_mesh*.c') if p not in tests)
 for source in tests:
  obj=work/(source.stem+'_test.o');exe=work/source.stem
  run(['cc','-std=c11','-Werror','-fsanitize=address,undefined',*common,'-c',str(source),'-o',str(obj)])
  run(['c++','-fsanitize=address,undefined',str(obj),str(archive),'-lm','-o',str(exe)])
  run([str(exe)])
 print(f'Mesh security: {len(tests)} suites passed with ASan/UBSan (vendor arithmetic: ASan).')
