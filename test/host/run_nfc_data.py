#!/usr/bin/env python3
"""Independent native Flipper NFC fixtures and restore-policy vectors."""
from pathlib import Path
import subprocess,tempfile
import sys
sys.dont_write_bytecode=True
from nfc_build import build
ROOT=Path(__file__).resolve().parents[2]
HEADER="Filetype: Flipper NFC device\nVersion: 4\n"
ISO="UID: 04 A2 2B 5C 31 80 00\nATQA: 00 44\nSAK: 00\n"
with tempfile.TemporaryDirectory(prefix='aether-nfc-files-') as d:
    work=Path(d)
    binary=build(work,['test/host/test_nfc_data.c'],['components/app_nfc/nfc_file.c','components/app_nfc/nfc_shadow.c','components/flipper_nfc/flipper_mfc_restore.c'])
    subprocess.run([str(binary),'hybrid',str(work)],check=True)
    payload=bytes(range(256))*3+bytes(range(156))
    ntag=HEADER+'Device type: NTAG216\n'+ISO+'Data format version: 2\nNTAG/Ultralight type: NTAG216\n'
    ntag+='Signature: '+bytes(range(32)).hex(' ').upper()+'\nMifare version: 00 04 04 02 01 00 13 03\n'
    for i in range(3):ntag+=f'Counter {i}: {12+22*i}\nTearing {i}: BD\n'
    ntag+='Pages total: 231\nPages read: 231\n'
    for p in range(231):ntag+=f'Page {p}: '+payload[p*4:p*4+4].hex(' ').upper()+'\n'
    ntag+='Failed authentication attempts: 0\n'
    # Unified Flipper device type is the protocol, the model is a separate field.
    ntag=ntag.replace('Device type: NTAG216','Device type: NTAG/Ultralight')
    fixtures=[('ntag216',ntag,True),('uid',HEADER+'Device type: ISO14443-3A\n'+ISO,True)]
    for sectors,blocks,kind in [(5,20,'MINI'),(16,64,'1K'),(40,256,'4K')]:
        text=HEADER+'Device type: Mifare Classic\n'+ISO.replace('SAK: 00','SAK: 08')
        text+=f'Mifare Classic type: {kind}\nData format version: 2\n'
        for b in range(blocks):text+=f'Block {b}: '+bytes(range(16)).hex(' ').upper()+'\n'
        fixtures.append((f'classic-{sectors}',text,True))
        fixtures.append((f'classic-truncated-{sectors}',text.rsplit('Block ',1)[0],False))
    fixtures += [('classic-short-block',text.replace('Block 0: 00 01','Block 0: 00'),False),
        ('classic-invalid-token',text.replace('Block 0: 00','Block 0: GG'),False),
        ('classic-duplicate-block',text+'Block 0: '+bytes(range(16)).hex(' ').upper()+'\n',False),
        ('classic-wrong-spacing',text.replace('Block 0: 00 01','Block 0: 00\t01'),False)]
    partial=HEADER+'Device type: Mifare Classic\n'+ISO.replace('SAK: 00','SAK: 08')+'Mifare Classic type: 1K\nData format version: 2\n'
    for b in range(64):
        value=bytes(range(16)).hex(' ').upper() if b in (0,1) else 'FF FF FF FF FF FF FF 07 80 69 ?? ?? ?? ?? ?? ??' if b==3 else ' '.join(['??']*16)
        partial+=f'Block {b}: {value}\n'
    fixtures.append(('partial-classic',partial,True))
    vicinity=HEADER+'Device type: ISO15693-3\nUID: E0 04 01 02 03 04 05 06\nLock DSFID: false\nLock AFI: false\n'
    fixtures += [('complete-v',vicinity+'Block Count: 2\nBlock Size: 04\nData Content: 01 02 03 04 05 06 07 08\n',True),('partial-v',vicinity+'Aether block count: 4\nAether block size: 4\nAether raw memory: 01 02 03 04 05 06 07 08\n',True),
        ('unknown-v',vicinity+'Aether block count: 0\nAether block size: 0\nAether raw memory: 01 02 03 04 05 06 07 08\n',True),
        ('oversized-v-raw',vicinity+'Aether block count: 0\nAether block size: 0\nAether raw memory: '+'01 '*8193+'\n',False),
        ('invalid-v',vicinity+'Aether block count: 4\nAether block size: 4\nAether raw memory: 01 02 03\n',False)]
    b=HEADER+'Device type: ISO14443-3B\nUID: 01 02 03 04\nApplication data: 01 02 03 04\nProtocol info: 50 81 00\n'
    f=HEADER+'Device type: FeliCa\nUID: 01 02 03 04 05 06 07 08\nData format version: 2\nManufacture id: 01 02 03 04 05 06 07 08\nManufacture parameter: 00 01 02 03 04 05 06 07\nSystem found: 0\n'
    st=HEADER+'Device type: ST25TB\nUID: D0 02 30 04 05 06 07 08\nST25TB Type: 512AT\n'
    for block in range(16):st+=f'Block {block}: 01 02 03 04\n'
    st+='System OTP Block: 00 00 00 00\n'
    fixtures += [('iso3b',b,True),('felica-identity',f,True),('st25tb',st,True),
        ('bad-felica-count',f+'Public blocks read: 4294967295\n',False),
        ('bad-felica-block',f+'Block 0000: | Service code 000B | Block index 00 | Data: '+'01'*24+' |\n',False)]
    fixtures += [('anfc' ,b'ANFC'+bytes(120),False),('bad-version',ntag.replace('Version: 4','Version: 99'),False),
        ('bad-uid',ntag.replace('UID: 04 A2 2B 5C 31 80 00','UID: 01 02 03'),False),
        ('bad-pages',ntag.replace('Pages total: 231','Pages total: 99999999'),False),
        ('truncated',ntag[:50],False),('bad-byte',ntag.replace('Page 0: 00','Page 0: XX'),False)]
    desfire=(ROOT/'test/host/fixtures/desfire-public.nfc').read_text()
    ndef=(ROOT/'test/host/fixtures/type4-ndef.nfc').read_text()
    long_ndef=ndef.replace('NDEF length: 9','NDEF length: 130')
    long_ndef='\n'.join('NDEF data: '+bytes(range(130)).hex(' ').upper() if line.startswith('NDEF data:') else line for line in long_ndef.splitlines())+'\n'
    fixtures.append(('long-ndef',long_ndef,True))
    fixtures += [('desfire-public',desfire,True),('type4-ndef',ndef,True),
        ('bad-ndef-length',ndef.replace('NDEF length: 9','NDEF length: 999999'),False),
        ('bad-ndef-size',ndef.replace('NDEF length: 9','NDEF length: 8'),False),
        ('bad-desfire-rights',desfire.replace('Access Rights: EE EE','Access Rights: '+'00 '*29),False),
        ('bad-desfire-empty-files',desfire.replace('File IDs: 01 02','File IDs:'),False)]
    iso=(ROOT/'test/host/fixtures/type4b-iso.nfc').read_text()
    authenticated=(ROOT/'test/host/fixtures/desfire-authenticated.nfc').read_text()
    fixtures += [('type4b-iso',iso,True),('desfire-authenticated',authenticated,True),
        ('bad-iso-aid',iso.replace('A0 00 00 00 01','A0 00 00 00'),False),
        ('bad-iso-length',iso.replace('ISO length: 4','ISO length: 3'),False),
        ('bad-type4b-uid',iso.replace('UID: 11 22 33 44','UID: 11 22 33'),False),
        ('bad-checked',authenticated.replace('Aether content checked: true','Aether content checked: invalid'),False),
        ('bad-empty-map',authenticated+'Aether empty files: 01 02 03\n',False),
        ('ambiguous-iso',iso+'NDEF length: 0\nNDEF file ID: E1 04\n',False)]
    for name,content,valid in fixtures:
        path=work/(name+'.nfc');path.write_bytes(content.encode() if isinstance(content,str) else content)
        out=work/'saved.nfc'
        subprocess.run([str(binary),str(path),str(int(valid)),str(out)],check=True,stdout=subprocess.DEVNULL)
        if valid:
            saved=out.read_text();assert saved.startswith(HEADER)
            if name=='ntag216':
                assert 'Page 230: 98 99 9A 9B' in saved and 'Counter 1: 34' in saved
                assert 'Signature: '+bytes(range(32)).hex(' ').upper() in saved and 'Tearing 2: BD' in saved
            assert not (work/'saved.nfc.bak').exists()
            out.rename(work/'saved.nfc.bak')
            subprocess.run([str(binary),str(out),'1',str(work/'recovered.nfc')],check=True,stdout=subprocess.DEVNULL)
            assert out.read_text()==saved
    subprocess.run([str(binary),str(work/'sync.nfc')],check=True)
    print(f'NFC files: {len(fixtures)} independent Flipper NFC fixtures and restore/synchronization vectors passed')
