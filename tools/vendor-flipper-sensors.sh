#!/usr/bin/env bash
# Vendor the decoders of the Sensors app (docs/apps/SENSORS.md), verbatim:
#
# - Flipper's Weather Station (flipperdevices/flipperzero-good-faps,
#   weather_station/protocols): 26 protocols of 433 MHz weather sensors on
#   Flipper's lib/subghz blocks, which libraries/flipper-subghz already holds;
# - the TPMS Reader (@wosk and contributors, kept in xMasterX/all-the-plugins,
#   apps_source_code/tpms_receiver/protocols): an engine that groups runs into
#   chips and ~38 tyre sensors' decoders on it, in plain C.
#
# Both are GPL-3, like this repository. Their trees come across UNTOUCHED; the
# app's seam (apps/sensors/src) compiles the files it needs by including them.
#
# Usage: tools/vendor-flipper-sensors.sh [ws-ref] [tpms-ref]
set -euo pipefail
WS_REF="${1:-6b838dc6ac03a6675048957063a35a7ed4f41f20}"
TPMS_REF="${2:-66d41b432a9d5ebe10a4a25575a4a7bd374dcdf4}"
WS_REPO="https://github.com/flipperdevices/flipperzero-good-faps.git"
TPMS_REPO="https://github.com/xMasterX/all-the-plugins.git"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

fetch() { # repo ref dir path...
  local repo="$1" ref="$2" dir="$3"
  shift 3
  git init --quiet "$TMP/$dir"
  git -C "$TMP/$dir" remote add origin "$repo"
  git -C "$TMP/$dir" config core.sparseCheckout true
  git -C "$TMP/$dir" sparse-checkout set --no-cone "$@" >/dev/null
  git -C "$TMP/$dir" fetch --quiet --depth 1 --filter=blob:none origin "$ref"
  git -C "$TMP/$dir" checkout --quiet FETCH_HEAD
}

echo "Fetching Weather Station @ ${WS_REF:0:8}…"
fetch "$WS_REPO" "$WS_REF" ws /weather_station/protocols/ /weather_station/helpers/weather_station_types.h /LICENSE
echo "Fetching TPMS Reader @ ${TPMS_REF:0:8}…"
fetch "$TPMS_REPO" "$TPMS_REF" tpms /apps_source_code/tpms_receiver/protocols/ \
  /apps_source_code/tpms_receiver/helpers/tpms_types.h /apps_source_code/tpms_receiver/Readme.md /LICENSE

DEST="$ROOT/libraries/flipper-weather-station"
rm -rf "$DEST"
mkdir -p "$DEST/helpers"
cp -R "$TMP/ws/weather_station/protocols" "$DEST/"
cp "$TMP/ws/weather_station/helpers/weather_station_types.h" "$DEST/helpers/"
cp "$TMP/ws/LICENSE" "$DEST/LICENSE"
cat > "$DEST/UPSTREAM.md" <<EOF
# Vendored from Flipper Zero's good-faps — DO NOT EDIT BY HAND

Source: $WS_REPO, weather_station/ at $WS_REF
Re-sync with tools/vendor-flipper-sensors.sh. The seam is apps/sensors/src.
EOF

DEST="$ROOT/libraries/flipper-tpms"
rm -rf "$DEST"
mkdir -p "$DEST/helpers"
cp -R "$TMP/tpms/apps_source_code/tpms_receiver/protocols" "$DEST/"
cp "$TMP/tpms/apps_source_code/tpms_receiver/helpers/tpms_types.h" "$DEST/helpers/"
cp "$TMP/tpms/apps_source_code/tpms_receiver/Readme.md" "$DEST/Readme.md"
cp "$TMP/tpms/LICENSE" "$DEST/LICENSE"
cat > "$DEST/UPSTREAM.md" <<EOF
# Vendored from the TPMS Reader (@wosk and contributors) — DO NOT EDIT BY HAND

Source: $TPMS_REPO, apps_source_code/tpms_receiver/ at $TPMS_REF
Upstream of that copy: https://github.com/wosk/flipperzero-tpms
Re-sync with tools/vendor-flipper-sensors.sh. The seam is apps/sensors/src.
EOF
echo "Done: libraries/flipper-weather-station, libraries/flipper-tpms"
