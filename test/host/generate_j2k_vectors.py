#!/usr/bin/env python3
"""Lossless JPEG 2000 vectors from opj_compress (5/3 wavelet, RCT).

The images are formulas the C test recomputes, so the expected pixels are
the encoder's input, not any decoder's output."""
import os
from pathlib import Path
import subprocess
import tempfile

W, H = 37, 23
OPJ = os.environ.get("OPJ_COMPRESS", "opj_compress")


def rgb(x, y):
    return (x * 7) % 256, (y * 11) % 256, (x * y) % 256


def grey(x, y):
    return (x * 5 + y * 3) % 256


out = ["/* Lossless JPEG 2000 vectors from opj_compress; regenerate with generate_j2k_vectors.py. */"]
with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    (d / "rgb.ppm").write_bytes(b"P6\n%d %d\n255\n" % (W, H) +
                                bytes(v for y in range(H) for x in range(W) for v in rgb(x, y)))
    (d / "grey.pgm").write_bytes(b"P5\n%d %d\n255\n" % (W, H) +
                                 bytes(grey(x, y) for y in range(H) for x in range(W)))
    for name, src, args in (("rgb_j2k", "rgb.ppm", ["-n", "3"]), ("rgb_jp2", "rgb.ppm", ["-n", "3"]),
                            ("grey_j2k", "grey.pgm", ["-n", "3"])):
        ext = name.split("_")[1]
        target = d / f"{name}.{ext}"
        subprocess.run([OPJ, "-i", str(d / src), "-o", str(target), *args], check=True,
                       stdout=subprocess.DEVNULL)
        data = target.read_bytes()
        body = ",".join(f"0x{b:02x}" for b in data)
        out.append(f"static const unsigned char j2k_{name}[] = {{{body}}};")
Path("test/host/fixtures/j2k-vectors.h").write_text("\n".join(out) + "\n")
