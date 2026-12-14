#!/usr/bin/env bash
# Vendor antirez/sx1262-adsb, verbatim, into libraries/sx1262-adsb/.
#
# It turns an unmodified SX1262 into a 1090 MHz receiver: a program loaded into
# the radio's own CPU samples RSSI every 0.75 us, and a decoder fits Mode S
# bits to the measured shape of the radio's filter. V1's SX1262 runs both
# (docs/apps/TRAFFIC.md §8.7). We take their tree UNTOUCHED; the ESP-IDF seam
# is components/board/board_sx1262_adsb.cpp. Re-run to update.
#
# Usage: tools/vendor-sx1262-adsb.sh [git-ref]
set -euo pipefail
REF="${1:-3c1c6f36d9482191e26dd9fd949fda4327ce9b5a}"
REPO="https://github.com/antirez/sx1262-adsb.git"
DEST="$(cd "$(dirname "$0")/.." && pwd)/libraries/sx1262-adsb"

# The receiver core (radio.c, sampler.c, decoder.c and the demodulator it
# includes), the measured filter responses it fits against, and the host
# replay with its recorded captures -- the last are the regression suite
# test/host runs. Their T3-S3 and T-Echo applications come along with main/;
# nothing here compiles them.
PATHS=(
  LICENSE
  main
  models
  # Their replay tool and recordings, for test/host/run_sx1262_adsb.sh. Not
  # their host/CMakeLists.txt: it builds tools and tests not vendored here.
  host/replay.c host/check.sh host/fixtures
  docs/4baa79-position.tsv docs/1090-block-871.tsv
  firmware/NOTICES.txt
)

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
echo "Cloning $REPO@$REF…"
git clone --quiet "$REPO" "$TMP/src"
git -C "$TMP/src" checkout --quiet "$REF"
HASH="$(git -C "$TMP/src" rev-parse HEAD)"

rm -rf "$DEST"
for p in "${PATHS[@]}"; do
  mkdir -p "$DEST/$(dirname "$p")"
  cp -R "$TMP/src/$p" "$DEST/$(dirname "$p")/"
done

cat > "$DEST/UPSTREAM.md" <<MD
# Vendored from antirez/sx1262-adsb — DO NOT EDIT BY HAND

Source: $REPO
Commit: $HASH
Vendored by: tools/vendor-sx1262-adsb.sh

These files are verbatim. All ESP-IDF adaptation lives in
components/board/board_sx1262_adsb.cpp. To update: re-run the script.
MIT, Salvatore Sanfilippo (\`LICENSE\`). The radio program in
\`main/vendor/sx126x_patch_scan.h\` is Semtech's spectral-scan patch,
BSD-3-Clause (its own header and \`firmware/NOTICES.txt\`).
MD
echo "Vendored $HASH into $DEST"
