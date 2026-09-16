#!/usr/bin/env bash
# Vendor Flipper Zero's NFC stack, verbatim, into libraries/flipper-nfc/.
#
# We run Flipper's own ST25R3916 code (same chip as ours) rather than our RFAL
# port -- see the memory note nfc-flipper-vendored. To keep upstream sync cheap,
# this pulls their tree UNTOUCHED; the ESP-IDF adaptation lives OUTSIDE this
# folder, in components/flipper_nfc (the Furi/HAL shim). Re-run to update.
#
# Usage: tools/vendor-flipper-nfc.sh [git-ref]
set -euo pipefail
REF="${1:-dev}"
REPO="https://github.com/flipperdevices/flipperzero-firmware.git"
DEST="$(cd "$(dirname "$0")/.." && pwd)/libraries/flipper-nfc"

# Subtrees we take verbatim. The poller/scanner framework, the protocols, the
# chip driver, the bit toolbox, and the emulation signal generator (kept for
# later even though its STM32 DMA timing is not ours to build yet).
PATHS=(
  lib/nfc
  lib/drivers/st25r3916.c lib/drivers/st25r3916.h
  lib/drivers/st25r3916_reg.c lib/drivers/st25r3916_reg.h
  lib/toolbox/bit_buffer.c lib/toolbox/bit_buffer.h
  lib/toolbox/simple_array.c lib/toolbox/simple_array.h
  lib/bit_lib/bit_lib.c lib/bit_lib/bit_lib.h
  lib/digital_signal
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

# Drop the test/mock files -- they pull in Flipper's unit-test harness.
find "$DEST" -name '*_test.c' -o -name '*mock*' | xargs rm -f 2>/dev/null || true

# Flipper's MIFARE Classic key dictionary. It lives under applications/, not
# lib/, so it is outside the sparse checkout; fetch the single file at $HASH.
# components/flipper_nfc embeds it in flash and streams it to the poller.
DICT_SRC="applications/main/nfc/resources/nfc/assets/mf_classic_dict.nfc"
mkdir -p "$DEST/assets"
echo "Fetching $DICT_SRC…"
curl -fsSL \
  "https://raw.githubusercontent.com/flipperdevices/flipperzero-firmware/$HASH/$DICT_SRC" \
  -o "$DEST/assets/mf_classic_dict.nfc"

# Apply our local patches (real upstream-bug fixes we carry until they land
# upstream). Paths inside each patch are DEST-relative (a/lib/... b/lib/...), so
# strip one level and apply from DEST. Keeping the tree "verbatim + patches"
# means sync is still just re-running this script.
PATCHDIR="$(cd "$(dirname "$0")" && pwd)/flipper-nfc-patches"
APPLIED=()
if [ -d "$PATCHDIR" ]; then
  for patch in "$PATCHDIR"/*.patch; do
    [ -e "$patch" ] || continue
    echo "Applying $(basename "$patch")…"
    patch -p1 -d "$DEST" < "$patch"
    APPLIED+=("$(basename "$patch")")
  done
fi

cat > "$DEST/UPSTREAM.md" <<EOF
# Vendored from Flipper Zero — DO NOT EDIT BY HAND

Source: $REPO
Ref:    $REF
Commit: $HASH
Vendored by: tools/vendor-flipper-nfc.sh

These files are verbatim upstream, then the patches in
tools/flipper-nfc-patches/ are applied (real upstream-bug fixes we carry). All
ESP-IDF adaptation lives OUTSIDE this folder, in components/flipper_nfc.
To update: re-run \`tools/vendor-flipper-nfc.sh\` (it re-applies the patches).

Patches applied: ${APPLIED[*]:-(none)}
EOF
echo "Vendored to $DEST at $HASH"
find "$DEST" -name '*.c' | wc -l | xargs echo "  .c files:"
