#!/usr/bin/env python3
"""Independent ANFC wire fixtures and NTAG/Classic policy vectors, under ASan/UBSan."""
from pathlib import Path
import os
import struct
import subprocess
import tempfile
import zlib
ROOT = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix='aether-nfc-data-') as folder:
    work = Path(folder)
    binary = work / 'test'
    subprocess.run([os.environ.get('CC','cc'), '-std=gnu11','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-I'+str(ROOT/'sim/shims'),
                    '-I'+str(ROOT/'components/board/include'),
                    '-I'+str(ROOT/'components/app_nfc'),
                    '-I'+str(ROOT/'components/flipper_nfc/include'),
                    str(ROOT/'test/host/test_nfc_data.c'),
                    str(ROOT/'components/app_nfc/nfc_file.c'),
                    str(ROOT/'components/flipper_nfc/flipper_mfc_restore.c'),
                    '-o',str(binary)],check=True)
    payload = bytes(range(256))*3 + bytes(range(156))
    header = struct.pack('<4sBBBB10sHBBI',b'ANFC',2,1,1,7,bytes.fromhex('04a22b5c318000000000'),0x44,0,0,len(payload))
    metadata = bytes.fromhex('0004040201001303') + struct.pack('<HBBQHH',231,4,0,0,0,0)
    prefix = header+metadata
    wire = prefix+struct.pack('<I',zlib.crc32(prefix+payload))+payload
    v1=bytearray(header+payload);v1[4]=1
    fixtures = [('ntag216',wire,True),('v1',v1,True)]
    for offset,value in [(4,9),(5,255),(6,255),(7,255),(7,3),(22,255),(37,1),(60,255)]:
        bad=bytearray(wire);bad[offset]=value
        fixtures.append((f'bad-{offset}-{value}',bad,False))
    for size in [0,25,26,53,len(wire)-1]: fixtures.append((f'truncated-{size}',wire[:size],False))
    fixtures.append(('extra',wire+b'x',False))
    # Valid CRC does not make an invalid identity or impossible geometry valid.
    for offset,value in [(7,255),(36,0),(35,255)]:
        bad=bytearray(wire);bad[offset]=value
        bad[50:54]=struct.pack('<I',zlib.crc32(bad[:50]+bad[54:]))
        fixtures.append((f'resigned-{offset}',bad,False))
    for sectors,blocks in [(5,20),(16,64),(40,256)]:
        body=bytes(range(256))*(blocks//16)+bytes(range((blocks%16)*16))
        h=bytearray(header);h[4]=3;h[6]=2;h[20]=9 if sectors==5 else 8 if sectors==16 else 0x18
        h[22:26]=struct.pack('<I',len(body))
        meta=bytes(8)+struct.pack('<HBB',blocks,16,0)+((1<<blocks)-1).to_bytes(32,'little')
        meta+=struct.pack('<QQ',(1<<sectors)-1,(1<<sectors)-1)
        prefix3=h+meta
        full=prefix3+struct.pack('<I',zlib.crc32(prefix3+body))+body
        fixtures.append((f'classic-{sectors}',full,True))
        bad=bytearray(full);bad[70:78]=struct.pack('<Q',1<<sectors)
        bad[86:90]=struct.pack('<I',zlib.crc32(bad[:86]+bad[90:]))
        fixtures.append((f'classic-invalid-keys-{sectors}',bad,False))
    for name,content,valid in fixtures:
        path=work/name;path.write_bytes(content)
        out=work/'saved'
        subprocess.run([str(binary),str(path),str(int(valid)),str(out)],check=True,stdout=subprocess.DEVNULL)
        if valid:
            saved=out.read_bytes()
            assert saved[:4]==b'ANFC' and saved[4]==3
            assert struct.unpack_from('<I',saved,86)[0]==zlib.crc32(saved[:86]+saved[90:])
            assert saved[90:]==content[{1:26,2:54,3:90}[content[4]]:]
            if name=='ntag216': assert saved[26:38]==wire[26:38]
            # Repeated replacement and recovery after interrupted FAT publication.
            assert not (work/'saved.bak').exists()
            out.rename(work/'saved.bak')
            subprocess.run([str(binary),str(out),'1',str(work/'recovered')],check=True,stdout=subprocess.DEVNULL)
            assert out.read_bytes()==saved and not (work/'saved.bak').exists()
    print(f'NFC data: {len(fixtures)} independent file vectors; NTAG and Mini/1K/4K restore/error cases passed')
