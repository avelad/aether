#!/usr/bin/env bash
# Vendor Flipper Zero's sub-GHz stack, verbatim, into libraries/flipper-subghz/.
#
# Same argument as the NFC port (tools/vendor-flipper-nfc.sh): the CC1101 on the
# T-Mix-RF module is the chip Flipper drives, both projects are GPL-3, and
# sub-GHz is not one protocol but ~55 of them. We take their tree UNTOUCHED; the
# ESP-IDF adaptation lives OUTSIDE this folder, in components/flipper_subghz.
# See docs/apps/SUBGHZ.md. Re-run to update.
#
# Usage: tools/vendor-flipper-subghz.sh [git-ref]
set -euo pipefail
REF="${1:-dev}"
REPO="https://github.com/flipperdevices/flipperzero-firmware.git"
DEST="$(cd "$(dirname "$0")/.." && pwd)/libraries/flipper-subghz"

# The whole of lib/subghz comes across even though the component compiles a
# subset: a partial copy is a copy somebody has to curate on every sync, and
# widening the protocol list should be an edit to one CMake list, not another
# trip to this script. The CC1101 register driver is Flipper's own -- the same
# code their presets were written against.
PATHS=(
  lib/subghz
  lib/drivers/cc1101.c lib/drivers/cc1101.h lib/drivers/cc1101_regs.h
  lib/toolbox/level_duration.h
  lib/toolbox/manchester_decoder.c lib/toolbox/manchester_decoder.h
  lib/toolbox/manchester_encoder.c lib/toolbox/manchester_encoder.h
  # Phase 4: the .sub file format itself. Every protocol's serialize/deserialize
  # is written against FlipperFormat and SubGhzTransmitter is constructed from
  # one, so this is not optional once signals have to leave the device. The
  # stream layer under it is small and its only outside dependency is Storage,
  # which components/flipper_core shims onto stdio.
  lib/flipper_format
  lib/toolbox/stream
  lib/toolbox/hex.c lib/toolbox/hex.h
  lib/toolbox/strint.c lib/toolbox/strint.h
)

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
echo "Cloning $REPO@$REF (blobless, sparse)…"
git clone --quiet --filter=blob:none --sparse --depth 1 --branch "$REF" "$REPO" "$TMP/fz"
git -C "$TMP/fz" sparse-checkout set --no-cone lib >/dev/null
HASH="$(git -C "$TMP/fz" rev-parse HEAD)"

rm -rf "$DEST"
for p in "${PATHS[@]}"; do
  if [ -e "$TMP/fz/$p" ]; then
    mkdir -p "$DEST/$(dirname "$p")"
    cp -R "$TMP/fz/$p" "$DEST/$(dirname "$p")/"
  else
    echo "WARN: $p not found upstream" >&2
  fi
done

# Flipper's build files and the plugin-loaded external radio devices: the first
# are SCons, the second need flipper_application (their dynamic loader), and we
# register our device statically.
find "$DEST" -name 'SConscript' -delete
rm -rf "$DEST/lib/subghz/devices/cc1101_ext"

# M*LIB. <m-array.h> reaches every protocol through types.h -> environment.h ->
# subghz_keystore.h, which declares an array of manufacturer keys. In Flipper
# lib/mlib is a git SUBMODULE, so a sparse clone of the firmware leaves the
# directory empty -- fetch the two headers straight from M*LIB at the commit the
# firmware pins. Header-only, so this is the whole dependency.
MLIB_COMMIT="$(git -C "$TMP/fz" ls-tree HEAD lib/mlib | awk '{print $3}')"
mkdir -p "$DEST/lib/mlib"
for h in m-core.h m-array.h LICENSE; do
  echo "Fetching mlib/$h @ ${MLIB_COMMIT:0:8}…"
  curl -fsSL "https://raw.githubusercontent.com/P-p-H-d/mlib/$MLIB_COMMIT/$h" \
    -o "$DEST/lib/mlib/$h"
done

curl -fsSL "https://raw.githubusercontent.com/flipperdevices/flipperzero-firmware/$HASH/LICENSE" \
  -o "$DEST/LICENSE"

cat > "$DEST/UPSTREAM.md" <<EOF
# Vendored from Flipper Zero — DO NOT EDIT BY HAND

Source: $REPO
Ref:    $REF
Commit: $HASH
Vendored by: tools/vendor-flipper-subghz.sh
M*LIB:  https://github.com/P-p-H-d/mlib @ $MLIB_COMMIT (m-core.h, m-array.h)

These files are verbatim. All ESP-IDF adaptation lives in
components/flipper_subghz. To update: re-run the script.
GPL-3.0, Flipper Devices Inc. (\`LICENSE\`); M*LIB is BSD-2-Clause
(\`lib/mlib/LICENSE\`). Both are upstream's own files, same commits.
EOF

echo "Vendored lib/subghz + cc1101 driver at $HASH into $DEST"
