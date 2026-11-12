#!/usr/bin/env python3
"""Exercise Gallery's real UI/workers on an isolated card, on both panels."""
import argparse
import io
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib
import wave

from PIL import Image

ROOT=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--shots',type=Path)
parser.add_argument('--sim',type=Path,default=ROOT/'sim/build/aether_sim')
parser.add_argument('--suite',choices=('all','gallery','images'),default='all')
args=parser.parse_args()

def png_chunk(kind,payload):
    return struct.pack('>I',len(payload))+kind+payload+struct.pack('>I',zlib.crc32(kind+payload))

def known_png(header,rows,extra=b''):
    compressed=zlib.compress(rows)
    # Split IDAT even inside the zlib header: chunks do not delimit rows.
    return b'\x89PNG\r\n\x1a\n'+png_chunk(b'IHDR',header)+extra+png_chunk(b'IDAT',compressed[:1])+png_chunk(b'IDAT',compressed[1:])+png_chunk(b'IEND',b'')

def fixture_card(card):
    dcim=card/'DCIM'
    dcim.mkdir(parents=True)
    (dcim/'Empty').mkdir()
    (card/'Delete').mkdir()
    catalog=dcim/'Catalog'
    catalog.mkdir()
    vectors=card/'vectors'
    vectors.mkdir()
    rgba=Image.new('RGBA',(2,2))
    rgba.putdata([(255,0,0,255),(0,255,0,255),(0,0,255,255),(0,0,0,0)])
    rgba.save(vectors/'rgba.png')
    rgba.save(card/'Delete/me.png')
    # PNG specification section 9, independent hand-calculated filter vectors.
    filter_rows=[
        ('ff0000ff00ff00ff','0000ffff00000000'),
        ('ff0000ff01ff0000','0000ffff00000101'),
        ('ff0000ff00ff00ff','0100ff0000010001'),
        ('ff0000ff81ff0080','8100ff8000818101'),
        ('ff0000ff01ff0000','0100ff0000010101'),
    ]
    header=struct.pack('>IIBBBBB',2,2,8,6,0,0,0)
    for index,(top,bottom) in enumerate(filter_rows):
        encoded=known_png(header,bytes([index])+bytes.fromhex(top)+bytes([index])+bytes.fromhex(bottom))
        # Pillow is an independent decoder, not the Gallery implementation.
        check=Image.open(io.BytesIO(encoded)).convert('RGBA')
        assert list(check.getdata())==list(rgba.getdata())
        (vectors/f'filter-{index}.png').write_bytes(encoded)
    gray_header=struct.pack('>IIBBBBB',3,2,1,0,0,0,0)
    (vectors/'gray1.png').write_bytes(known_png(gray_header,bytes.fromhex('00a00040')))
    rgb16_header=struct.pack('>IIBBBBB',2,2,16,2,0,0,0)
    rgb16=known_png(rgb16_header,bytes.fromhex('00ffff000000000000ffff0000')+
        bytes.fromhex('0000000000ffff000000000000'),png_chunk(b'tRNS',bytes(6)))
    assert list(Image.open(io.BytesIO(rgb16)).convert('RGBA').getdata())==list(rgba.getdata())
    (vectors/'rgb16.png').write_bytes(rgb16)
    adam_header=struct.pack('>IIBBBBB',2,2,8,6,0,0,1)
    (vectors/'adam7.png').write_bytes(known_png(adam_header,
        bytes.fromhex('00ff0000ff0000ff00ff000000ffff00000000')))
    Image.new('RGB',(256,8000),(0,0,0)).save(vectors/'panorama.png')
    (vectors/'bad-filter.png').write_bytes(known_png(header,bytes([5])+bytes(8)+bytes(9)))
    (vectors/'too-many-rows.png').write_bytes(known_png(header,bytes(27)))
    damaged=bytearray((vectors/'filter-0.png').read_bytes());damaged[45]^=1
    (vectors/'bad-crc.png').write_bytes(damaged)
    palette=Image.new('P',(2,2))
    palette.putpalette([255,0,0,0,255,0,0,0,255,0,0,0]+[0]*756)
    palette.putdata([0,1,2,3])
    palette.info['transparency']=bytes([255,255,255,0])
    palette.save(vectors/'palette.png')
    tiny=(vectors/'rgba.png').read_bytes()
    for index in range(5000):
        (catalog/f'image-{index:04d}.png').write_bytes(tiny)
    (vectors/'truncated.jpg').write_bytes(bytes.fromhex('ffd8ffe00001ffd9'))
    header=struct.pack('>IIBBBBB',100000,100000,8,6,0,0,0)
    chunk=b'IHDR'+header
    (vectors/'oversized.png').write_bytes(b'\x89PNG\r\n\x1a\n'+struct.pack('>I',len(header))+chunk+struct.pack('>I',zlib.crc32(chunk)))
    source=Image.open(ROOT/'sim/sdcard/DCIM/sample_landscape.jpg').resize((1280,720))
    source.save(dcim/'bench.jpg',quality=90)
    Image.open(ROOT/'sim/sdcard/DCIM/sample_portrait.png').convert('RGBA').resize((1480,1480)).save(dcim/'bench.png')
    qr=Image.open(ROOT/'test/codes/corpus/num_e0_clean.pgm').convert('RGBA')
    qr.putdata([(0,0,0,255) if r<128 else (0,0,0,0) for r,g,b,a in qr.getdata()])
    qr.save(dcim/'bench-qr.png')
    previews=card/'Images';previews.mkdir()
    shutil.copyfile(dcim/'bench.png',previews/'large.png')
    shutil.copyfile(dcim/'bench.jpg',previews/'photo.jpg')
    album=card/'Music/Album';album.mkdir(parents=True)
    with wave.open(str(album/'tone.wav'),'wb') as audio:
        audio.setnchannels(2);audio.setsampwidth(2);audio.setframerate(8000)
        audio.writeframes(bytes(8000*4*60))
    cover=rgba.resize((128,128),Image.Resampling.NEAREST)
    cover.save(album/'cover.png')
    # A known ID3v2.3 APIC envelope around real MPEG frames, independently
    # assembled from the documented wire layout rather than our tag parser.
    audio=(ROOT/'sim/sdcard/Music/05 - Untagged.mp3').read_bytes()
    if audio[:3]==b'ID3':
        size=sum((audio[6+i]&127)<<(21-7*i) for i in range(4))
        audio=audio[10+size:]
    if audio[-128:-125]==b'TAG': audio=audio[:-128]
    apic=b'\0image/png\0\x03\0'+(album/'cover.png').read_bytes()
    title=b'\x03Embedded PNG'
    frames=b'TIT2'+struct.pack('>I',len(title))+bytes(2)+title+b'APIC'+struct.pack('>I',len(apic))+bytes(2)+apic
    size=len(frames)
    id3=b'ID3\x03\0\0'+bytes([(size>>shift)&127 for shift in (21,14,7,0)])+frames
    (album/'embedded.mp3').write_bytes(id3+audio*8)
    for x in range(8188,8197):
        tiles=card/f'maps/osm/14/{x}';tiles.mkdir(parents=True)
        for y in range(8188,8197):
            Image.new('RGB',(256,256),(255,0,255)).save(tiles/f'{y}.png')
    # Full viewports around (0,0), with independent solid-color expectations.
    for zoom,color in ((15,(0,255,0)),(16,(0,255,255))):
        center=1<<(zoom-1)
        for x in range(center-4,center+5):
            tiles=card/f'maps/osm/{zoom}/{x}';tiles.mkdir(parents=True)
            for y in range(center-4,center+5):
                if zoom==15:
                    Image.new('RGB',(256,256),color).save(tiles/f'{y}.jpg',quality=100,subsampling=0)
                else:
                    (tiles/f'{y}.jpg').write_bytes(b'invalid JPEG')
                    Image.new('RGB',(256,256),color).save(tiles/f'{y}.png')
    for zoom in (17,18):
        center=1<<(zoom-1)
        for dx in range(-5,6):
            tiles=card/f'maps/osm/{zoom}/{center+dx}';tiles.mkdir(parents=True)
            for dy in range(-5,6):
                Image.new('RGB',(256,256),((dx+5)*16,(zoom-16)*64,(dy+5)*16)).save(
                    tiles/f'{center+dy}.jpg',quality=100,subsampling=0)

for panel in ('tft','amoled'):
    with tempfile.TemporaryDirectory(prefix=f'aether-gallery-{panel}-') as directory:
        work=Path(directory)
        fixture_card(work/'sdcard')
        (work/'store').mkdir()
        shutil.copyfile(ROOT/'test/ui/maps-nvs.txt',work/'sim_nvs.txt')
        environment=dict(os.environ,SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy',AETHER_PANEL=panel,
            AETHER_SIM_SD=str(work/'sdcard'),AETHER_SIM_STORE=str(work/'store'),
            AETHER_SCAN_FEED='/nonexistent-gallery-test')
        environment.pop('AETHER_KEYBOARD',None)
        if args.shots:
            args.shots.resolve().mkdir(parents=True,exist_ok=True)
            environment['AETHER_GALLERY_SHOTS']=str(args.shots.resolve())
        suites=('gallery','images') if args.suite=='all' else (args.suite,)
        for suite in suites:
            result=subprocess.run([str(args.sim.resolve()),f'--test-{suite}'],cwd=work,
                env=environment,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=120)
            print(f'{panel} / {suite}:\n{result.stdout}',flush=True)
            if result.returncode: raise SystemExit(result.returncode)
