#!/usr/bin/env python3
"""Compare RMT output to the ISO14443-A PICC Manchester/subcarrier diagram."""
from pathlib import Path
import os,struct,subprocess,tempfile
ROOT=Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix='aether-nfc-signal-') as d:
    binary=Path(d)/'signal'
    subprocess.run([os.environ.get('CC','cc'),'-std=gnu11','-Wall','-Wextra','-Werror',
        '-fsanitize=address,undefined','-I'+str(ROOT/'components/flipper_nfc/include'),
        str(ROOT/'test/host/test_nfc_signal.c'),str(ROOT/'components/flipper_nfc/flipper_nfc_signal.c'),'-o',str(binary)],check=True)
    vectors=[(b'\x0a',b'',4),(b'\x00',b'\x01',8),(b'\x80',b'\x00',8),
        (bytes.fromhex('9a4261fc'),b'\x06',32),
        (bytes.fromhex('a4a8fa1088aabae62de538e8fd0effcb3626'),bytes.fromhex('bc2a02'),144),
        (bytes(64),bytes(8),512),(bytes([255])*64,bytes([255])*8,512)]
    for data,parity,bits in vectors:
        raw=subprocess.check_output([str(binary),data.hex(),parity.hex(),str(bits)])
        words=struct.unpack('<'+'I'*(len(raw)//4),raw)
        edges=[];tick=0;level=0
        for word in words:
            for part in [word&0xffff,word>>16]:
                duration=part&0x7fff
                if not duration:continue
                new=part>>15
                if new!=level:edges.append((tick,new));level=new
                tick+=duration
        stream=[1]
        for i in range(bits):
            stream.append((data[i//8]>>(i%8))&1)
            if bits>=8 and i%8==7:stream.append((parity[i//64]>>((i//8)%8))&1)
        # Independent waveform definition: four fc/16 pulses in the first
        # half of a one, second half of a zero. Each bit occupies 128/fc.
        expected=[];last=0
        for index,value in enumerate(stream):
            for phase in range(0,128,8):
                high=(phase<64 if value else phase>=64) and phase%16==0
                if int(high)!=last:
                    expected.append((round((index*128+phase)*80_000_000/13_560_000),int(high)))
                    last=int(high)
        assert edges==expected,(bits,edges[:10],expected[:10])
        assert abs(tick-len(stream)*128*80_000_000/13_560_000)<=1.5
        assert level==0
    print(f'NFC signal: {len(vectors)} independent Manchester/parity waveforms, short ACK and 512-bit bounds passed')
