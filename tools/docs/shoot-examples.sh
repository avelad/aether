#!/usr/bin/env bash
# The pictures of docs/components/: what each example of sim/examples.inc draws,
# on the simulator's TFT panel, in English. Run it after changing an example or a
# component. Needs the simulator built and Python with Pillow.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SIM=$ROOT/sim/build/aether_sim
OUT=$ROOT/docs/components/img
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

[ -x "$SIM" ] || { echo "Build the simulator first: cmake --build sim/build"; exit 1; }
mkdir -p "$OUT" "$TMP/shots"
parts=4
pids=()
for ((k = 0; k < parts; k++)); do
  mkdir -p "$TMP/$k/sdcard"
  printf 'setup\tdone\ti\t1\nlock\ten\ti\t0\ni18n\tlang\ti\t0\n' > "$TMP/$k/sim_nvs.txt"
  ( cd "$TMP/$k" && AETHER_EXAMPLES=$k/$parts AETHER_SIM_SD="$TMP/$k/sdcard" AETHER_PANEL=tft \
      AETHER_SCAN_FEED=/nonexistent-feed "$SIM" --shot examples "$TMP/shots" >"$TMP/$k.log" 2>&1 ) &
  pids+=($!)
done
for k in "${!pids[@]}"; do wait "${pids[$k]}" || { cat "$TMP/$k.log"; exit 1; }; done
cat "$TMP"/*.log > "$TMP/log.txt"

python3 - "$TMP" "$OUT" <<'PY'
import pathlib
import sys

from PIL import Image

tmp, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
drawn = set()
for line in (tmp / "log.txt").read_text(errors="replace").splitlines():
    if not line.startswith("EXAMPLE "):
        continue
    _, name, top, bottom = line.split()
    im = Image.open(tmp / "shots" / f"{name}.bmp").convert("RGB")
    if int(bottom):
        im = im.crop((0, int(top), im.width, min(int(bottom), im.height)))
    else:
        # Over the screen: what is lit under the status bar, and some ground.
        lit = im.crop((0, 100, im.width, im.height)).convert("L").point(lambda v: 255 * (v > 22)).getbbox()
        im = im.crop((0, max(88, lit[1] + 52), im.width, min(im.height, lit[3] + 148)))
    im.quantize(colors=128, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).save(
        out / f"{name}.png", optimize=True)
    drawn.add(name)
for old in out.glob("*.png"):
    if old.stem not in drawn:
        old.unlink()
print(f"{len(drawn)} examples -> {out}")
PY
