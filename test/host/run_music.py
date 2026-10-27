#!/usr/bin/env python3
"""Run Music's actual workers/navigation against an isolated mixed catalog."""
import argparse
import io
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import wave
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--shots', type=Path)
args = parser.parse_args()

def frame(name, payload):
    return name + struct.pack('>I', len(payload)) + bytes(2) + payload

def mp3(path, title, artist, color, audio, image_format='PNG', artwork_size=(128, 128), progressive=False):
    image = Image.new('RGBA', artwork_size, color)
    draw = ImageDraw.Draw(image)
    draw.ellipse((16, 16, 112, 112), outline=(255, 255, 255, 140), width=3)
    draw.line((30, 105, 98, 23), fill=(255, 255, 255, 190), width=6)
    output = io.BytesIO()
    if image_format == 'JPEG':
        image.convert('RGB').save(output, format='JPEG', quality=95, subsampling=0, progressive=progressive)
    else:
        image.save(output, format='PNG')
    frames = frame(b'TIT2', b'\x03' + title.encode()) + frame(b'TPE1', b'\x03' + artist.encode())
    mime = b'image/jpeg' if image_format == 'JPEG' else b'image/png'
    frames += frame(b'APIC', b'\0' + mime + b'\0\x03\0' + output.getvalue())
    size = len(frames)
    tag = b'ID3\x03\0\0' + bytes((size >> n) & 127 for n in (21, 14, 7, 0))
    path.write_bytes(tag + frames + audio * 12)

for panel in ('tft', 'amoled'):
    with tempfile.TemporaryDirectory(prefix='aether-music-') as directory:
        work = Path(directory)
        card = work / 'sdcard'
        music = card / 'Music'
        mix = music / 'Mezcla'
        live = mix / 'Directos'
        live.mkdir(parents=True)
        library = music / '00 Library'
        library.mkdir()
        for i in range(20):
            (music / f'{i+1:02d} Folder').mkdir()
        long_titles = music / 'Long titles'
        long_titles.mkdir()
        advancing = music / 'Auto advance'
        advancing.mkdir()
        # Use enough PCM to keep the first song loaded while opening an
        # overlay; a tiny low-rate WAV fits entirely in the decode buffer.
        for name, seconds in (('01-first.wav', 3), ('02-last.wav', 10)):
            with wave.open(str(advancing / name), 'wb') as audio:
                audio.setnchannels(2); audio.setsampwidth(2); audio.setframerate(48000)
                audio.writeframes(bytes(48000 * 4 * seconds))
        source = (ROOT / 'sim/sdcard/Music/05 - Untagged.mp3').read_bytes()
        if source[:3] == b'ID3':
            source = source[10 + sum((source[6+i] & 127) << (21-7*i) for i in range(4)):]
        if source[-128:-125] == b'TAG':
            source = source[:-128]
        mp3(long_titles / 'long.mp3', 'A very long song title across the northern ocean at midnight',
            'An artist with a very long name and accented voices', (70, 30, 120, 255), source)
        mp3(mix / '01-amber.mp3', 'Amber nights', 'Luna Norte', (170, 70, 20, 255), source)
        mp3(mix / '02-blue.mp3', 'Blue river', 'Marina Sur', (20, 50, 170, 255), source)
        jpeg_covers = music / 'JPEG covers'
        jpeg_covers.mkdir()
        # Store-bought covers are progressive, which only the stb_image path decodes.
        for name, size, progressive in (('01-software.mp3', (500, 435), False),
                                        ('02-hardware.mp3', (512, 512), False),
                                        ('03-progressive.mp3', (800, 800), True)):
            mp3(jpeg_covers / name, name, 'Known JPEG', (240, 30, 10, 255), source, 'JPEG', size, progressive)
        (mix / '03-untagged.mp3').write_bytes(source * 12)
        # A directory-level cover must never become a track's artwork.
        Image.new('RGB', (128, 128), (0, 255, 0)).save(mix / 'cover.png')
        with wave.open(str(mix / '04-no-cover.wav'), 'wb') as audio:
            audio.setnchannels(2); audio.setsampwidth(2); audio.setframerate(8000)
            audio.writeframes(bytes(8000 * 4 * 60))
        small_wav = (mix / '04-no-cover.wav').read_bytes()[:44]
        for i in range(5000):
            (library / f'track-{i:04d}.wav').write_bytes(small_wav)
        (work / 'store').mkdir()
        shutil.copyfile(ROOT / 'test/ui/maps-nvs.txt', work / 'sim_nvs.txt')
        env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy', AETHER_PANEL=panel,
                   AETHER_SIM_SD=str(card), AETHER_SIM_STORE=str(work / 'store'), AETHER_SCAN_FEED='/nonexistent')
        env.pop('AETHER_KEYBOARD', None)
        if args.shots:
            args.shots.resolve().mkdir(parents=True, exist_ok=True)
            env['AETHER_GALLERY_SHOTS'] = str(args.shots.resolve())
        result = subprocess.run([str(ROOT / 'sim/build/aether_sim'), '--test-music'], cwd=work, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=150)
        print(f'{panel}:\n{result.stdout}', flush=True)
        if result.returncode:
            raise SystemExit(result.returncode)
