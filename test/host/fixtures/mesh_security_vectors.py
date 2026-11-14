#!/usr/bin/env python3
"""Independent Meshtastic 2.8.2 vectors: RFC 8032 arithmetic + OpenSSL.

Run with a Python providing cryptography; ESP-IDF's environment includes it.
No Aether or Meshtastic crypto library is imported. XEdDSA's normalized scalar
and randomized nonce follow meshtastic/Crypto 1c817c2; every resulting signature
is independently verified by cryptography/OpenSSL's Ed25519 implementation.
"""
import hashlib, hmac, json, struct, zlib
from pathlib import Path
from cryptography.hazmat.primitives.asymmetric import ed25519, x25519
from cryptography.hazmat.primitives.ciphers.aead import AESCCM
P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, -1, P) % P
Y = 4 * pow(5, -1, P) % P
X2 = (Y*Y-1)*pow(D*Y*Y+1,-1,P)%P
X = pow(X2, (P+3)//8, P)
if X*X%P != X2: X = X*pow(2,(P-1)//4,P)%P
if X&1: X = P-X

def add(a,b):
 x,y=a; u,v=b; t=D*x*u*y*v%P
 return ((x*v+y*u)*pow(1+t,-1,P)%P,(y*v+x*u)*pow(1-t,-1,P)%P)
def mul(n):
 q=(0,1); b=(X,Y)
 while n:
  if n&1: q=add(q,b)
  b=add(b,b); n>>=1
 return q
def pack(q):
 x,y=q
 return (y | ((x&1)<<255)).to_bytes(32,'little')
def scalar(k):
 b=bytearray(k); b[0]&=248; b[31]=(b[31]&127)|64
 return int.from_bytes(b,'little')

priv=bytes.fromhex('77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a')
pub=x25519.X25519PrivateKey.from_private_bytes(priv).public_key().public_bytes_raw()
node=zlib.crc32(pub)
header=dict(from_node=node,to=0xffffffff,id=0x12345678)
# All signed envelope fields are nonzero, including has_bitfield and want_response.
payload=b'Signed mesh message'
data=dict(portnum=1,request_id=0x99887766,reply_id=0x44332211,emoji=1,bitfield=3,want_response=True,has_bitfield=True)
message=bytes([1])+struct.pack('<8I',node,header['id'],header['to'],data['portnum'],data['request_id'],data['reply_id'],data['emoji'],data['bitfield'])+b'\x03'+payload
random=bytes(range(32))
a=scalar(priv); A=pack(mul(a))
negated=bool(A[31]&128)
if negated: a=(-a)%L
edpriv=a.to_bytes(32,'little'); A=pack(mul(a))
r=int.from_bytes(hashlib.sha512(hashlib.sha512(edpriv).digest()[32:]+message+random).digest(),'little')%L
R=pack(mul(r)); k=int.from_bytes(hashlib.sha512(R+A+message).digest(),'little')%L
signature=R+((r+k*a)%L).to_bytes(32,'little')
ed25519.Ed25519PublicKey.from_public_bytes(A).verify(signature,message)
# Independently verify normalized Edwards y agrees with the X25519 birational map.
u=int.from_bytes(pub,'little') & ((1<<255)-1)
assert int.from_bytes(A,'little') == (u-1)*pow(u+1,-1,P)%P
key=bytes(range(16)); key256=bytes(range(32)); plain=bytes.fromhex('0801120548656c6c6f')
nonce=struct.pack('<QI',header['id'],node)+b'\0'
aad=struct.pack('<II',node,header['to'])
peerpriv=bytes.fromhex('5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb')
peerpub=x25519.X25519PrivateKey.from_private_bytes(peerpriv).public_key().public_bytes_raw()
shared=hashlib.sha256(x25519.X25519PrivateKey.from_private_bytes(priv).exchange(x25519.X25519PublicKey.from_public_bytes(peerpub))).digest()
ack_from=zlib.crc32(peerpub); request_id=header['id']
# Unknown fixed32 field 5 before ack_proof: a decoder must preserve these bytes.
routing=bytes.fromhex('18002d44332211')
proof=hmac.new(shared,b'ack'+struct.pack('<III',ack_from,node,request_id)+routing,hashlib.sha256).digest()[:8]
out=dict(private=priv.hex(),public=pub.hex(),node=node,ed_public=A.hex(),negated=negated,random=random.hex(),header=header,data=data,payload=payload.hex(),signing_message=message.hex(),signature=signature.hex(),channel_key=key.hex(),channel_key256=key256.hex(),plain=plain.hex(),channel_ccm=AESCCM(key,tag_length=12).encrypt(nonce,plain,aad).hex(),channel_ccm256=AESCCM(key256,tag_length=12).encrypt(nonce,plain,aad).hex(),peer_public=peerpub.hex(),shared=shared.hex(),ack_from=ack_from,routing=routing.hex(),ack_proof=proof.hex(),routing_proven=(routing+b'\x22\x08'+proof).hex())
Path(__file__).with_suffix('.json').write_text(json.dumps(out,indent=2)+'\n')
print('Independent vectors verified by OpenSSL; node =',hex(node),'negated scalar =',negated)
