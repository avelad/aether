#!/usr/bin/env python3
"""Generate the decoder's test corpus: our own symbols, degraded on purpose.

A reader is only worth what it survives, and what it has to survive is a lens
and a room -- not a clean bitmap. Photographs would be the honest input, but a
folder of them is a licensing problem and nobody could regenerate it. So the
encoder from round C1 draws the symbols and this applies the things a camera
does to them: angle, perspective, blur, noise, poor light, and a small target.

It proves synthetic robustness and NOT real photographs. That distinction is
worth keeping in mind every time this passes: only the board closes it.

    python3 tools/gen-code-corpus.py          writes test/codes/corpus/

Needs PIL. Each image is a PGM (8-bit grey, trivially loadable from C) beside a
.txt holding the exact string it must decode to.
"""
import math
import os
import random
import subprocess
import sys
import tempfile

from PIL import Image, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "test", "codes", "corpus")

# Fixed, so the corpus is the same on every machine and a failure is somebody's
# to reproduce rather than a coin toss.
random.seed(20260804)


def build_encoder(tmp):
    """The same encoder the firmware uses, built for the host."""
    src = os.path.join(tmp, "enc.c")
    with open(src, "w") as f:
        f.write("""
#include "codes.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv)
{
    codes_qr_t q;
    if (!codes_qr_encode(argv[1], (codes_ecc_t)atoi(argv[3]), &q)) return 1;
    FILE *f = fopen(argv[2], "wb");
    fprintf(f, "P2\\n%d %d\\n255\\n", q.size, q.size);
    for (int y = 0; y < q.size; y++) {
        for (int x = 0; x < q.size; x++)
            fprintf(f, "%d ", codes_qr_get(&q, x, y) ? 0 : 255);
        fputc('\\n', f);
    }
    fclose(f);
    return 0;
}
""")
    exe = os.path.join(tmp, "enc")
    subprocess.run(["cc", "-std=c11", "-O1",
                    "-I", os.path.join(ROOT, "components/codes/include"),
                    "-I", os.path.join(ROOT, "components/codes"),
                    "-o", exe, src,
                    os.path.join(ROOT, "components/codes/qr_encode.c"),
                    os.path.join(ROOT, "components/codes/gf256.c")], check=True)
    return exe


def encode(exe, text, ecc, tmp):
    """The bare module grid, one pixel per module."""
    p = os.path.join(tmp, "sym.pgm")
    if subprocess.run([exe, text, p, str(ecc)]).returncode != 0:
        return None
    return Image.open(p).convert("L")


def place(sym, scale, margin, canvas, bg=255):
    """Blow the grid up to `scale` pixels a module and drop it on a background
    with a quiet zone. Nearest neighbour: at this stage the symbol is still
    perfect and any smoothing here would be testing PIL, not us."""
    n = sym.size[0] * scale
    big = sym.resize((n, n), Image.NEAREST)
    img = Image.new("L", (canvas, canvas), bg)
    img.paste(big, (margin, margin))
    return img


def rotate(img, deg, bg=255):
    return img.rotate(deg, resample=Image.BICUBIC, fillcolor=bg, expand=False)


def perspective(img, strength, bg=255):
    """Tilt it, the way a code on a wall is never square to the lens."""
    w, h = img.size
    d = int(w * strength)
    # source quad for PIL's inverse mapping: pull the top edge in
    src = [(0, 0), (w, 0), (w, h), (0, h)]
    dst = [(d, 0), (w - d, 0), (w, h), (0, h)]
    coeffs = _perspective_coeffs(dst, src)
    return img.transform((w, h), Image.PERSPECTIVE, coeffs,
                         Image.BICUBIC, fillcolor=bg)


def _perspective_coeffs(src, dst):
    m = []
    for (sx, sy), (dx, dy) in zip(src, dst):
        m.append([sx, sy, 1, 0, 0, 0, -dx * sx, -dx * sy])
        m.append([0, 0, 0, sx, sy, 1, -dy * sx, -dy * sy])
    a = _solve(m, [c for p in dst for c in p])
    return a


def _solve(m, b):
    """Gaussian elimination, so the script needs no numpy."""
    n = len(b)
    a = [row[:] + [b[i]] for i, row in enumerate(m)]
    for i in range(n):
        p = max(range(i, n), key=lambda r: abs(a[r][i]))
        a[i], a[p] = a[p], a[i]
        for r in range(n):
            if r == i or a[i][i] == 0:
                continue
            f = a[r][i] / a[i][i]
            for c in range(i, n + 1):
                a[r][c] -= f * a[i][c]
    return [a[i][n] / a[i][i] for i in range(n)]


def noise(img, sigma):
    px = img.load()
    w, h = img.size
    for y in range(h):
        for x in range(w):
            v = px[x, y] + random.gauss(0, sigma)
            px[x, y] = 0 if v < 0 else 255 if v > 255 else int(v)
    return img


def contrast(img, lo, hi):
    """Squash the range, the way a phone screen photographed in daylight goes."""
    return img.point(lambda v: int(lo + (hi - lo) * v / 255))


def gradient(img, drop):
    """One side lit and the other not, which is what kills a global threshold
    and is the whole reason binarisation has to be adaptive."""
    px = img.load()
    w, h = img.size
    for y in range(h):
        for x in range(w):
            f = 1.0 - drop * (x / w)
            px[x, y] = int(px[x, y] * f)
    return img


def main():
    os.makedirs(OUT, exist_ok=True)
    for f in os.listdir(OUT):
        os.remove(os.path.join(OUT, f))

    with tempfile.TemporaryDirectory() as tmp:
        exe = build_encoder(tmp)

        # Payloads worth reading, and one of each mode.
        texts = {
            "wifi":   "WIFI:T:WPA;S:MiFibra-A3F2;P:contraseña;;",
            "geo":    "geo:40.416800,-3.703800",
            "url":    "https://example.org/a/b?c=1",
            "accent": "Señales de prueba — ñ, ü, ç y un guion largo",
            "num":    "86753098675309",
            "long":   "Acta de la reunión del 12 de marzo. "
                      "Asistentes: Ana, Bruno, Carla. Se acuerda revisar "
                      "el presupuesto del segundo trimestre antes del día 30.",
        }

        cases = []
        for name, text in texts.items():
            for ecc in (0, 1, 3):
                sym = encode(exe, text, ecc, tmp)
                if sym is None:
                    continue
                tag = "%s_e%d" % (name, ecc)
                base = place(sym, 8, 40, sym.size[0] * 8 + 80)

                cases.append(("%s_clean" % tag, base.copy(), text))
                cases.append(("%s_rot7" % tag, rotate(base.copy(), 7), text))
                cases.append(("%s_rot90" % tag, rotate(base.copy(), 90), text))
                cases.append(("%s_persp" % tag,
                              perspective(base.copy(), 0.14), text))
                cases.append(("%s_blur" % tag,
                              base.copy().filter(ImageFilter.GaussianBlur(1.6)), text))
                cases.append(("%s_noise" % tag, noise(base.copy(), 26), text))
                cases.append(("%s_dim" % tag, contrast(base.copy(), 70, 165), text))
                cases.append(("%s_grad" % tag, gradient(base.copy(), 0.55), text))
                # Small and slightly of everything: the realistic one.
                small = place(sym, 3, 18, sym.size[0] * 3 + 36)
                small = rotate(small, 4)
                small = small.filter(ImageFilter.GaussianBlur(0.7))
                cases.append(("%s_small" % tag, noise(small, 12), text))

        # And pictures with no code in them at all, because a reader that finds
        # one everywhere is worse than one that finds none.
        for i, mk in enumerate((
            lambda: Image.new("L", (300, 300), 255),
            lambda: noise(Image.new("L", (300, 300), 128), 60),
            lambda: gradient(Image.new("L", (300, 300), 255), 0.9),
        )):
            cases.append(("nocode_%d" % i, mk(), None))

        for name, img, text in cases:
            img.save(os.path.join(OUT, name + ".pgm"))
            with open(os.path.join(OUT, name + ".txt"), "w") as f:
                f.write(text if text is not None else "")

    n = len([f for f in os.listdir(OUT) if f.endswith(".pgm")])
    print("%d images in %s" % (n, os.path.relpath(OUT, ROOT)))


if __name__ == "__main__":
    main()
