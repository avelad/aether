#!/usr/bin/env python3
"""Generate the Music app's test library: sim/sdcard/Music.

Every note in here is synthesised by this script, so the repository ships no
recording it does not own. That is the whole reason the fixtures are generated
rather than downloaded -- a test library of real songs is a licensing problem,
and one nobody can regenerate.

What each file is FOR, because a fixture that exercises nothing is dead weight:

  01 - Sine Sweep.wav        the WAV path: no decoder, no tags, header only.
  02 - Arpeggio.mp3          ID3v2.3, Latin-1 text, and an APIC front cover.
                             This is the one that proves art survives the
                             offset arithmetic in apic_frame().
  03 - Chime.mp3             ID3v1 ONLY. The v2 parser finds nothing and has to
                             fall back to the last 128 bytes of the file.
  04 - Acordeon Anonimo.mp3  ID3v2.4 with UTF-16 text and accented characters,
                             through the syncsafe frame sizes v2.4 uses and the
                             BOM branch of decode_text().
  05 - Untagged.mp3          no tags at all: the name on disc is all there is.

Needs lame on PATH (brew install lame). Run from anywhere:

    python3 tools/gen-music-fixtures.py
"""
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "sim", "sdcard", "Music")
SR = 44100


# --- synthesis ---------------------------------------------------------------

def envelope(i, n, attack=0.01, release=0.25):
    """Fade in and out so a note does not start or end on a click."""
    a, r = int(SR * attack), int(SR * release)
    if i < a:
        return i / a
    if i > n - r:
        return max(0.0, (n - i) / r)
    return 1.0


def note(freq, secs, amp=0.28, harmonics=(1.0, 0.35, 0.14)):
    """One note, a few harmonics deep so it is not a bare sine."""
    n = int(SR * secs)
    out = []
    for i in range(n):
        t = i / SR
        v = sum(h * math.sin(2 * math.pi * freq * k * t)
                for k, h in enumerate(harmonics, start=1))
        out.append(amp * envelope(i, n) * v / sum(harmonics))
    return out


def sweep(f0, f1, secs, amp=0.25):
    n = int(SR * secs)
    out = []
    for i in range(n):
        t = i / SR
        f = f0 * (f1 / f0) ** (t / secs)          # exponential, so it sounds even
        out.append(amp * envelope(i, n) * math.sin(2 * math.pi * f * t))
    return out


def silence(secs):
    return [0.0] * int(SR * secs)


def to_stereo_pcm(mono):
    b = bytearray()
    for v in mono:
        s = max(-1.0, min(1.0, v))
        w = int(s * 32767)
        b += struct.pack("<hh", w, w)
    return bytes(b)


def write_wav(path, mono):
    data = to_stereo_pcm(mono)
    hdr = (b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " +
           struct.pack("<IHHIIHH", 16, 1, 2, SR, SR * 2 * 2, 4, 16) +
           b"data" + struct.pack("<I", len(data)))
    with open(path, "wb") as f:
        f.write(hdr + data)


# --- cover art ---------------------------------------------------------------

def cover_jpeg(size=240, bands=False):
    """A JPEG cover, drawn here and converted with sips so there is no
    image-library dependency. JPEG rather than PNG because the simulator
    decodes JPEG with the same TJPGD the board uses."""
    px = bytearray()
    cx = cy = size / 2
    for y in range(size):
        row = bytearray()
        for x in range(size):
            if bands:
                # Diagonal bands, so a folder cover is never mistaken for the
                # embedded one in a screenshot.
                t = ((x + y) / (size * 2)) * 6
                band = 0.5 + 0.5 * math.sin(t * math.pi * 2)
                r = int(200 - 90 * band)
                g = int(90 + 60 * band)
                b = int(60 + 40 * band)
            else:
                d = math.hypot(x - cx, y - cy) / (size / 2)
                ring = 0.5 + 0.5 * math.sin(d * 18)
                r = int(30 + 90 * (1 - d) + 40 * ring)
                g = int(70 + 120 * (1 - d))
                b = int(140 + 90 * ring)
            row += bytes((min(255, b), min(255, g), min(255, r)))   # BMP is BGR
        row += b"\0" * ((4 - len(row) % 4) % 4)
        px = row + px                                # BMP rows run bottom-up
    off = 54
    bmp = (b"BM" + struct.pack("<IHHI", off + len(px), 0, 0, off) +
           struct.pack("<IiiHHIIiiII", 40, size, size, 1, 24, 0, len(px),
                       2835, 2835, 0, 0) + bytes(px))
    tmp = tempfile.mkdtemp()
    bp, jp = os.path.join(tmp, "c.bmp"), os.path.join(tmp, "c.jpg")
    with open(bp, "wb") as f:
        f.write(bmp)
    subprocess.run(["sips", "-s", "format", "jpeg", "-s", "formatOptions", "70",
                    bp, "--out", jp], check=True, capture_output=True)
    with open(jp, "rb") as f:
        data = f.read()
    shutil.rmtree(tmp, ignore_errors=True)
    return data


# --- ID3 ---------------------------------------------------------------------

def syncsafe(n):
    return bytes(((n >> 21) & 0x7F, (n >> 14) & 0x7F, (n >> 7) & 0x7F, n & 0x7F))


def text_frame(fid, text, ver=3, encoding=0):
    if encoding == 0:
        body = b"\x00" + text.encode("latin-1", "replace")
    elif encoding == 1:
        body = b"\x01\xff\xfe" + text.encode("utf-16-le")
    else:
        body = b"\x03" + text.encode("utf-8")
    size = syncsafe(len(body)) if ver >= 4 else struct.pack(">I", len(body))
    return fid.encode() + size + b"\x00\x00" + body


def apic_frame(jpeg, ver=3, desc="Front cover"):
    body = (b"\x00" + b"image/jpeg\x00" + b"\x03" +
            desc.encode("latin-1") + b"\x00" + jpeg)
    size = syncsafe(len(body)) if ver >= 4 else struct.pack(">I", len(body))
    return b"APIC" + size + b"\x00\x00" + body


def id3v2(frames, ver=3, pad=64):
    body = b"".join(frames) + b"\x00" * pad
    return b"ID3" + bytes((ver, 0)) + b"\x00" + syncsafe(len(body)) + body


def id3v1(title, artist, album, year="2026", comment="Aether test fixture"):
    def f(s, n):
        return s.encode("latin-1", "replace")[:n].ljust(n, b"\x00")
    return (b"TAG" + f(title, 30) + f(artist, 30) + f(album, 30) +
            f(year, 4) + f(comment, 30) + b"\x00")


# --- assembly ----------------------------------------------------------------

def encode_mp3(mono, bitrate=128):
    with tempfile.TemporaryDirectory() as tmp:
        wav = os.path.join(tmp, "in.wav")
        mp3 = os.path.join(tmp, "out.mp3")
        write_wav(wav, mono)
        subprocess.run(["lame", "--quiet", "-b", str(bitrate), wav, mp3], check=True)
        with open(mp3, "rb") as f:
            return f.read()


def main():
    if not shutil.which("lame"):
        sys.exit("lame not found on PATH -- brew install lame")
    os.makedirs(OUT, exist_ok=True)

    # A minor arpeggio, then the triad together. Written here, owed to nobody.
    A3, C4, E4, A4 = 220.00, 261.63, 329.63, 440.00
    arp = []
    for f in (A3, C4, E4, A4, E4, C4):
        arp += note(f, 0.32)
    chord = [sum(v) / 3 for v in zip(note(A3, 1.2), note(C4, 1.2), note(E4, 1.2))]
    arp += chord

    # 01 WAV, no tags: the path that never needed a decoder.
    write_wav(os.path.join(OUT, "01 - Sine Sweep.wav"),
              sweep(220, 1760, 2.5) + silence(0.2))

    art = cover_jpeg()

    # 02 MP3, ID3v2.3 + cover art.
    tags = id3v2([text_frame("TIT2", "Arpeggio in A Minor"),
                  text_frame("TPE1", "Aether Test Signals"),
                  text_frame("TALB", "Fixtures, Volume One"),
                  apic_frame(art)], ver=3)
    with open(os.path.join(OUT, "02 - Arpeggio.mp3"), "wb") as f:
        f.write(tags + encode_mp3(arp))

    # 03 MP3, ID3v1 only -- the fallback at the end of the file.
    chime = note(880, 0.5) + silence(0.1) + note(1174.66, 0.5) + silence(0.1) + \
        note(1318.51, 0.9)
    with open(os.path.join(OUT, "03 - Chime.mp3"), "wb") as f:
        f.write(encode_mp3(chime) +
                id3v1("Three Bells", "Aether Test Signals", "Fixtures, Volume One"))

    # 04 MP3, ID3v2.4 with UTF-16 text and accents.
    waltz = []
    for f_ in (293.66, 349.23, 440.00, 349.23, 293.66, 246.94):
        waltz += note(f_, 0.36)
    tags4 = id3v2([text_frame("TIT2", "Acordeón anónimo", ver=4, encoding=1),
                   text_frame("TPE1", "Señales de prueba", ver=4, encoding=1),
                   text_frame("TALB", "Müsterdatei — Ñ", ver=4, encoding=1)], ver=4)
    with open(os.path.join(OUT, "04 - Acordeon Anonimo.mp3"), "wb") as f:
        f.write(tags4 + encode_mp3(waltz))

    # 05 MP3, nothing at all: the filename is the only thing to show.
    with open(os.path.join(OUT, "05 - Untagged.mp3"), "wb") as f:
        f.write(encode_mp3(note(523.25, 1.0) + note(659.25, 1.0)))

    # A sleeve in the folder, for the tracks that carry no APIC. Ripped
    # libraries are full of these, and without one the fallback path in
    # load_art() would never be exercised by anything.
    with open(os.path.join(OUT, "cover.jpg"), "wb") as f:
        f.write(cover_jpeg(300, bands=True))

    for n in sorted(os.listdir(OUT)):
        print(f"  {n}  {os.path.getsize(os.path.join(OUT, n)):>8} bytes")


if __name__ == "__main__":
    main()
