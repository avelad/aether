#!/usr/bin/env bash
# The screenshots of the pages in docs/apps/: every app, portrait and landscape,
# from the simulator, in English, on synthetic data only.
#
#   tools/docs/shoot-apps.sh            all of them
#   tools/docs/shoot-apps.sh maps sky   some of them; Home is "launcher"
#
# Needs the simulator built (sim/run.sh, or cmake --build sim/build) and
# Python with Pillow, which halves and palettes them.
#
# NOTHING REAL GETS IN. Each shot runs in its own scratch directory with a
# fresh NVS and copies of sim/sdcard and sim/store, and the scanner apps read
# the synthetic feeds in test/ui/feeds -- never the radio bridge, which
# carries this machine's real neighbours (Wi-Fi networks, Bluetooth MACs).
# The Network app reads the documentation-range LAN fixture; the camera
# looks at a drawn picture (AETHER_SIM_CAMERA).
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SIM=$ROOT/sim/build/aether_sim
OUT=$ROOT/docs/images/apps
FEEDS=$ROOT/test/ui/feeds
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
only=" $* "

[ -x "$SIM" ] || { echo "Build the simulator first: cmake --build sim/build"; exit 1; }
mkdir -p "$OUT"

# The external apps (apps/), built for the simulator and put on every card as
# development directories (docs/apps/EXTERNAL-APPS.md §1).
for dir in "$ROOT"/apps/*/; do
  [ -f "$dir/manifest.json" ] || continue
  id=$(basename "$dir")
  mkdir -p "$TMP/apps/$id"
  i18n=()
  [ -d "$dir/i18n" ] && i18n=(--i18n "$dir/i18n")
  python3 "$ROOT/tools/apps/build-app.py" "$ROOT/sim/build" "$TMP/build/$id/app.so" "$dir"/src/*.c "${i18n[@]}" >/dev/null
  cp "$TMP/build/$id/app.so" "$TMP/apps/$id/"
  cp "$dir/manifest.json" "$TMP/apps/$id/"
  [ -f "$dir/icon.png" ] && cp "$dir/icon.png" "$TMP/apps/$id/"
done

# English, set up, a calibrated compass (an identity calibration: offset 0,
# gain 1), radios off airplane mode.
printf '%s\n' \
  $'setup\tdone\ti\t1' $'lock\ten\ti\t0' $'i18n\tlang\ti\t0' $'time\th24\ti\t1' \
  $'time\tdatefmt\ti\t0' $'time\ttz\ts\tUTC0' $'time\ttzlabel\ts\tUTC' \
  $'display\trot\ti\t-1' $'gnss\ten\ti\t1' $'svc\tairplane\ti\t0' $'tiles\ten\ti\t0' \
  $'compass\tcal\tb\t000080400000000000000000000000000000803f0000803f0000803f' \
  > "$TMP/nvs.txt"

# app | environment | controls to press first, split by ; | orientations
APPS=(
  "launcher|||p"
  "maps|||p l"
  "compass|||p l"
  "level|||p l"
  "gpsinfo|||p l"
  "camera|AETHER_SIM_CAMERA=$ROOT/test/ui/fixtures/camera-still.jpg||l"
  "gallery|||p l"
  "notes|||p l"
  "contacts|||p l"
  "meshtastic|||p l"
  "calendar|||p l"
  "calculator|||p l"
  "stopwatch|||p l"
  "timer|||p l"
  "alarms|||p l"
  "music|||p l"
  "recorder|||p l"
  "files|||p l"
  "traffic|AETHER_SCAN_FEED=$FEEDS/story.txt AETHER_SIM_LORA=lr2021 AETHER_SIM_AIR868=demo AETHER_SIM_AIR_LR=fsk||p l"
  "ble|AETHER_SCAN_FEED=$FEEDS/beacons.txt||p l"
  "wifi|AETHER_SCAN_FEED=$FEEDS/wifi_auth.txt||p l"
  "net|AETHER_LAN_FIXTURE=$ROOT/test/host/fixtures/net-discovery.json|Explore LAN|p l"
  "nfc|AETHER_KEYBOARD=1||p l"
  "infrared|AETHER_SIM_BOARD=air||p l"
  "subghz|AETHER_KEYBOARD=1||p l"
  "espectro|AETHER_KEYBOARD=1 AETHER_SCAN_FEED=$FEEDS/espectro.txt||p l"
  "2048|||p l"
  "cheatsheets|||p l"
  "wmbus|AETHER_SIM_LORA=lr2021||p l"
  "sensors|AETHER_SIM_LORA=lr2021||p l"
  "cells|AETHER_SIM_LORA=lr2021||p l"
  "lorawan|AETHER_SIM_LORA=lr2021||p l"
  "drones|AETHER_SIM_LORA=lr2021||p l"
  "aprs|AETHER_SIM_LORA=lr2021||p l"
  "sky|||p l"
  "fm|AETHER_SIM_LORA=lr2021|Got it|p l"
  "dect|AETHER_SIM_LORA=lr2021||p l"
  "walkie|AETHER_SIM_LORA=lr2021|I understand|p l"
  "updates|||p l"
  "settings|||p l"
  "power|||p l"
)

for row in "${APPS[@]}"; do
  IFS='|' read -r app env click orients <<<"$row"
  [ $# -gt 0 ] && [[ "$only" != *" $app "* ]] && continue
  for o in $orients; do
    W=$TMP/$app-$o
    mkdir -p "$W"
    cp "$TMP/nvs.txt" "$W/sim_nvs.txt"
    cp -R "$ROOT/sim/sdcard" "$W/sdcard"
    [ -d "$TMP/apps" ] && mkdir -p "$W/sdcard/apps" && cp -R "$TMP/apps/." "$W/sdcard/apps/"
    cp -R "$ROOT/sim/store" "$W/store"
    cp "$ROOT/sim/sdcard/contacts.vcf" "$W/store/contacts.vcf"
    # Sky asks where it is the first time: Greenwich, typed in by hand.
    mkdir -p "$W/sdcard/appdata/sky"
    python3 -c 'import struct,sys; sys.stdout.buffer.write(struct.pack("<4B2f12x", 1, 7, 0, 0, 51.4779, -0.0015))' \
      > "$W/sdcard/appdata/sky/settings"
    args=(--shot "$app" "$W/shot.bmp")
    [ "$o" = l ] && args+=(--landscape)
    # The accessory holds landscape; this lets go of it for the upright shot.
    [ "$o" = p ] && [[ "$env" == *AETHER_KEYBOARD* ]] && args+=(--keyboard-portrait)
    if [ -n "$click" ]; then
      IFS=';' read -ra clicks <<<"$click"
      for one in "${clicks[@]}"; do args+=(--click "$one" --settle-ms 4000); done
    fi
    # shellcheck disable=SC2086  # $env is a list of assignments
    ( cd "$W" && env AETHER_SIM_SD="$W/sdcard" AETHER_SCAN_FEED=/nonexistent-feed $env \
        "$SIM" "${args[@]}" >"$W/log.txt" 2>&1 ) || { cat "$W/log.txt"; exit 1; }
    name=$([ "$o" = p ] && echo portrait || echo landscape)
    python3 - "$W/shot.bmp" "$OUT/$app-$name.png" <<'EOF'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB")
im = im.resize((im.width // 2, im.height // 2), Image.LANCZOS)
im.quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).save(sys.argv[2], optimize=True)
EOF
    echo "$app-$name.png"
  done
done
