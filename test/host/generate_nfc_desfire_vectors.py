#!/usr/bin/env python3
"""Regenerate fixed DESFire transcripts using an independent OpenSSL oracle.

Run from the repository root. Does not import or execute Aether cryptography.
Protocol semantics: pinned libfreefare references in fixtures/nfc-desfire-vectors.md.
"""
from pathlib import Path
import subprocess,os

OPENSSL=os.environ.get('OPENSSL','openssl')
PROVIDERS=['-provider','default','-provider','legacy'] if subprocess.check_output([OPENSSL,'version']).startswith(b'OpenSSL 3.') else []

def block(kind,key,data,encrypt=True):
    algo=['des-ecb','des-ede','des-ede3','aes-128-ecb'][kind]
    return subprocess.check_output([OPENSSL,'enc',*PROVIDERS,'-'+algo,'-nopad','-K',key.hex(),'-e' if encrypt else '-d'],input=data,stderr=subprocess.DEVNULL)
def cbc(kind,key,data,iv,send=True,encrypt=True):
    b=len(iv);out=b''
    for p in range(0,len(data),b):
        part=data[p:p+b]
        if send:
            part=block(kind,key,bytes(a^b for a,b in zip(part,iv)),encrypt);iv=part
        else:
            saved=part;part=bytes(a^b for a,b in zip(block(kind,key,part,encrypt),iv));iv=saved
        out+=part
    return out,iv
def cmac(kind,key,data,iv):
    b=len(iv)
    def shift(s):
        high=s[0]&128
        x=(int.from_bytes(s,'big')<<1)&((1<<(b*8))-1)
        if high:x^=0x87 if b==16 else 0x1b
        return x.to_bytes(b,'big')
    k1=shift(block(kind,key,bytes(b)))
    if data and len(data)%b==0:
        data=data[:-b]+bytes(a^b for a,b in zip(data[-b:],k1))
    else:
        k2=shift(k1);data+=b'\x80';data+=bytes((-len(data))%b)
        data=data[:-b]+bytes(a^b for a,b in zip(data[-b:],k2))
    return cbc(kind,key,data,iv)[1]
def crc16(data):
    crc=0x6363
    for byte in data:
        byte^=crc&255;byte^=(byte<<4)&255
        crc=((crc>>8)^(byte<<8)^(byte<<3)^(byte>>4))&65535
    return crc.to_bytes(2,'little')
def crc32(data):
    crc=0xffffffff
    for byte in data:
        crc^=byte
        for _ in range(8):crc=(crc>>1)^(0xedb88320 if crc&1 else 0)
    return crc.to_bytes(4,'little')

def auth_vectors(kinds):
    for kind,opcode in kinds:
        key=bytes(range([8,16,24,16][kind]))
        bsize=16 if kind==3 else 8
        n=8 if kind<2 else 16
        d40=opcode==0x0a
        a=bytes(range(n));b=bytes(range(16,16+n));zero=bytes(bsize)
        eb,iv=cbc(kind,key,b,zero)
        token,iv=cbc(kind,key,a+b[1:]+b[:1],zero if d40 else iv,encrypt=not d40)
        # The PICC's last token is a standard CBC encryption in all schemes.
        ea,_=cbc(kind,key,a[1:]+a[:1],zero if d40 else iv)
        session=a[:4]+b[:4]
        if kind==1:session+=a[4:8]+b[4:8]
        if kind==2:session+=a[6:10]+b[6:10]+a[12:16]+b[12:16]
        if kind==3:session+=a[12:16]+b[12:16]
        command=bytes.fromhex('bd01000000040000');plain=bytes.fromhex('deadbeef')
        for mode in [0,1,3]:
            iv=zero if d40 else cmac(kind,session,command,zero)
            if mode==3:
                body=plain+(crc16(plain) if d40 else crc32(plain+b'\0'))
                body+=bytes((-len(body))%bsize);reply=cbc(kind,session,body,iv)[0]
            elif not d40:reply=plain+cmac(kind,session,plain+b'\0',iv)[:8]
            elif mode==1:
                body=plain+bytes((-len(plain))%bsize);reply=plain+cbc(kind,session,body,zero)[0][-8:-4]
            else:reply=plain
            values=[key.hex(),bytes([opcode,0]).hex(),
                    'af'+eb.hex(),'af'+token.hex(),'00'+ea.hex(),session.hex(),'00'+reply.hex()]
            yield '    {'+str(kind)+','+str(mode)+','+','.join('"'+v+'"' for v in values)+'},'

lines=['/* Fixed OpenSSL ECB/CBC oracle transcripts; see nfc-desfire-vectors.md. */',
       'typedef struct {unsigned cipher,mode;const char *key,*start,*b,*token,*a,*session,*reply;} DfVector;',
       'static const DfVector df_vectors[]={']
lines.extend(auth_vectors(enumerate([0x0a,0x0a,0x1a,0xaa])))
lines.extend(['};','static const DfVector df_iso_short_vectors[]={'])
lines.extend(auth_vectors([(0,0x1a),(1,0x1a)]))
lines.append('};')
Path('test/host/fixtures/nfc-desfire-auth.h').write_text('\n'.join(lines)+'\n')

key=bytes(range(16));a=bytes(range(16));b=bytes(range(16,32));zero=bytes(16)
eb,iv=cbc(3,key,b,zero);token,iv=cbc(3,key,a+b[1:]+b[:1],iv);ea,_=cbc(3,key,a[1:]+a[:1],iv)
session=a[:4]+b[:4]+a[12:]+b[12:]
steps=[('60','af04010101001805'),('af','af04010101001805'),('af','000411223344556601020304050124'),
       ('6e','00341200'),('45','000f01'),('6400','0001'),('6a','00010203'),('5a010203','00'),
       ('aa00','af'+eb.hex()),('af'+token.hex(),'00'+ea.hex())]
iv=zero
for command,plain,encrypted in [
    ('45','0f01',False),('6400','01',False),('6f','0102',False),
    ('f501','00030000040000',False),('bd01000000040000','deadbeef',True),
    ('f502','00000000000000',False)]:
    iv=cmac(3,session,bytes.fromhex(command),iv);data=bytes.fromhex(plain)
    if encrypted:
        data+=crc32(data+b'\0');data+=bytes((-len(data))%16);response,iv=cbc(3,session,data,iv)
    else:
        iv=cmac(3,session,data+b'\0',iv);response=data+iv[:8]
    steps.append((command,'00'+response.hex()))
Path('test/host/fixtures/nfc-desfire-protected.h').write_text('/* Independent OpenSSL transcript, including chained CMAC state after encrypted data. */\nstatic const Step protected_desfire[]={\n'+''.join('    {"'+tx+'","'+rx+'"},\n' for tx,rx in steps)+'};\n')

# NXP MF2DL(H)x0 §9.1 and §11.8. OpenSSL supplies AES; the transcript
# independently constructs authentication, command and response bytes.
ti=bytes.fromhex('11223344')
mix=a[:2]+bytes(x^y for x,y in zip(a[2:8],b))+b[6:]+a[8:]
enc_key=cmac(3,key,bytes.fromhex('a55a00010080')+mix,zero)
mac_key=cmac(3,key,bytes.fromhex('5aa500010080')+mix,zero)
ev2=[
    ('60','af04010101001805'),('af','af04010101001805'),('af','000411223344556601020304050124'),
    ('5a010203','00'),
    ('710000','af'+cbc(3,key,b,zero)[0].hex()),
    ('af'+cbc(3,key,a+b[1:]+b[:1],zero)[0].hex(),
     '00'+cbc(3,key,ti+a[1:]+a[:1]+bytes(12),zero)[0].hex()),
]
def ev2_mac(code,counter,data):
    return cmac(3,mac_key,bytes([code])+counter.to_bytes(2,'little')+ti+data,zero)[1::2]
def ev2_encrypt(label,counter,data):
    iv=block(3,enc_key,bytes.fromhex(label)+ti+counter.to_bytes(2,'little')+bytes(8))
    data+=b'\x80'
    return cbc(3,enc_key,data+bytes((-len(data))%16),iv)[0]
for counter,command,payload,response,secure in [
    (0,'f501',b'',bytes.fromhex('00030000080000'),False),
    (1,'ad01020000040000',b'',bytes.fromhex('deadbeef'),True),
    (2,'8d01020000040000',bytes.fromhex('aabbccdd'),b'',True),
    (3,'ad01020000040000',b'',bytes.fromhex('aabbccdd'),True),
]:
    header=bytes.fromhex(command)
    tx=header[1:]+(ev2_encrypt('a55a',counter,payload) if secure and payload else payload)
    rx=ev2_encrypt('5aa5',counter+1,response) if secure and response else response
    ev2.append(((header[:1]+tx+ev2_mac(header[0],counter,tx)).hex(),
                '00'+(rx+ev2_mac(0,counter+1,rx)).hex()))
Path('test/host/fixtures/nfc-desfire-ev2.h').write_text(
    '/* Fixed OpenSSL EV2 authentication and verified write transcript. */\nstatic const Step ev2_write[]={\n'+
    ''.join('    {"'+tx+'","'+rx+'"},\n' for tx,rx in ev2)+'};\n')

def ev2_step(counter,command,payload,response,secure=False):
    header=bytes.fromhex(command)
    tx=header[1:]+(ev2_encrypt('a55a',counter,payload) if secure and payload else payload)
    rx=ev2_encrypt('5aa5',counter+1,response) if secure and response else response
    return ((header[:1]+tx+ev2_mac(header[0],counter,tx)).hex(),
            '00'+(rx+ev2_mac(0,counter+1,rx)).hex())

backup=ev2[:6]+[
    ev2_step(0,'f501',b'',bytes.fromhex('01030000080000')),
    ev2[7],ev2[8],
    ev2_step(3,'c700',b'',b''),
    ev2_step(4,'ad01020000040000',b'',bytes.fromhex('aabbccdd'),True),
]
abort=backup[:9]+[(backup[9][0],'9d')]+ev2[4:6]+[ev2_step(0,'a7',b'',b'')]
large_tx,large_reply=ev2_step(2,'ad02000000460000',b'',bytes(range(70)),True)
large=[(large_tx,'af'+large_reply[2:98]),('af','00'+large_reply[98:])]
second_key=bytes(range(16,32))
second_a=bytes(range(32,48))
nonfirst=[
    ('7701','af'+cbc(3,second_key,b,zero)[0].hex()),
    ('af'+cbc(3,second_key,second_a+b[1:]+b[:1],zero)[0].hex(),
     '00'+cbc(3,second_key,second_a[1:]+second_a[:1],zero)[0].hex()),
]
# NonFirst changes the keys while retaining the previous TI and counter (2).
mix=second_a[:2]+bytes(x^y for x,y in zip(second_a[2:8],b))+b[6:]+second_a[8:]
enc_key=cmac(3,second_key,bytes.fromhex('a55a00010080')+mix,zero)
mac_key=cmac(3,second_key,bytes.fromhex('5aa500010080')+mix,zero)
nonfirst.append(ev2_step(2,'ad03000000040000',b'',bytes.fromhex('12345678'),True))
with Path('test/host/fixtures/nfc-desfire-ev2.h').open('a') as output:
    for name,steps in [('ev2_backup',backup),('ev2_abort',abort),('ev2_target_large',large),
                       ('ev2_nonfirst',nonfirst)]:
        output.write('static const Step '+name+'[]={\n'+
                     ''.join('    {"'+tx+'","'+rx+'"},\n' for tx,rx in steps)+'};\n')
