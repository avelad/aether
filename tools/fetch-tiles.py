#!/usr/bin/env python3
"""Build an offline tile tree for Aether's Maps app.

Writes /maps/<source>/{z}/{x}/{y}.jpg — copy that onto the microSD.

Tiles are transcoded to JPEG because the P4 decodes JPEG in hardware; OSM
serves PNG, which would mean a software decoder and roughly 4x the card space.

Please read a tile server's usage policy before pointing this at it. The OSM
standard layer is NOT for bulk downloading: keep areas small and personal, or
use your own/commercial endpoint via --url. This script is deliberately
serial and rate-limited for that reason.
"""
import argparse, math, os, sys, time, urllib.request

DEF_URL = "https://tile.openstreetmap.org/{z}/{x}/{y}.png"


def deg2num(lat, lon, z):
    n = 2 ** z
    x = int((lon + 180.0) / 360.0 * n)
    r = math.radians(lat)
    y = int((1.0 - math.log(math.tan(r) + 1 / math.cos(r)) / math.pi) / 2.0 * n)
    return x, y


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--bbox", required=True, metavar="S,W,N,E",
                   help="area as south,west,north,east in degrees")
    p.add_argument("--zoom", required=True, help="single level or range, e.g. 12-15")
    p.add_argument("--out", default="maps", help="output directory (default: maps)")
    p.add_argument("--source", default="osm", help="subdirectory name (default: osm)")
    p.add_argument("--url", default=DEF_URL, help="tile URL template")
    p.add_argument("--agent", default="aether-tiles/1.0 (personal offline use)",
                   help="User-Agent; tile policies require an identifying one")
    p.add_argument("--delay", type=float, default=1.0, help="seconds between requests")
    p.add_argument("--quality", type=int, default=80, help="JPEG quality")
    a = p.parse_args()

    try:
        from PIL import Image
    except ImportError:
        sys.exit("Pillow is required: pip install pillow")

    s, w, n, e = (float(v) for v in a.bbox.split(","))
    z0, _, z1 = a.zoom.partition("-")
    zooms = range(int(z0), int(z1 or z0) + 1)

    total = saved = 0
    for z in zooms:
        x0, y0 = deg2num(n, w, z)
        x1, y1 = deg2num(s, e, z)
        for x in range(min(x0, x1), max(x0, x1) + 1):
            for y in range(min(y0, y1), max(y0, y1) + 1):
                total += 1
                dst = os.path.join(a.out, a.source, str(z), str(x), f"{y}.jpg")
                if os.path.exists(dst):
                    continue
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                url = a.url.format(z=z, x=x, y=y)
                req = urllib.request.Request(url, headers={"User-Agent": a.agent})
                try:
                    with urllib.request.urlopen(req, timeout=30) as r:
                        raw = r.read()
                except Exception as err:                     # noqa: BLE001
                    print(f"  skip {z}/{x}/{y}: {err}", file=sys.stderr)
                    continue
                tmp = dst + ".part"
                with open(tmp, "wb") as f:
                    f.write(raw)
                Image.open(tmp).convert("RGB").save(dst, "JPEG",
                                                    quality=a.quality, optimize=True)
                os.remove(tmp)
                saved += 1
                time.sleep(a.delay)
        print(f"z{z}: done")

    print(f"{saved} new tiles, {total} in the area -> {a.out}/{a.source}")
    print("Copy that directory to the card as /sdcard/maps/" + a.source)


if __name__ == "__main__":
    main()
