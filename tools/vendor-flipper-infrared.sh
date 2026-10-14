#!/usr/bin/env bash
# Protocol sources and universal libraries remain verbatim GPL-3.0 upstream.
set -euo pipefail
REF="${1:-dev}"
REPO="https://github.com/flipperdevices/flipperzero-firmware.git"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TEMP_IR="$(mktemp -d)"
trap 'rm -rf "$TEMP_IR"' EXIT
git -C "$TEMP_IR" init -q
git -C "$TEMP_IR" remote add origin "$REPO"
git -C "$TEMP_IR" sparse-checkout init --cone
git -C "$TEMP_IR" sparse-checkout set lib/infrared/encoder_decoder applications/main/infrared/resources/infrared/assets
git -C "$TEMP_IR" fetch -q --depth 1 --filter=blob:none origin "$REF"
git -C "$TEMP_IR" checkout -q --detach FETCH_HEAD
IR_COMMIT="$(git -C "$TEMP_IR" rev-parse HEAD)"
IR_DEST="$ROOT/libraries/flipper-infrared"
mkdir -p "$IR_DEST"
rm -rf "$IR_DEST/encoder_decoder" "$IR_DEST/assets"
cp -R "$TEMP_IR/lib/infrared/encoder_decoder" "$IR_DEST/encoder_decoder"
cp -R "$TEMP_IR/applications/main/infrared/resources/infrared/assets" "$IR_DEST/assets"
cp "$TEMP_IR/LICENSE" "$IR_DEST/LICENSE"
cat > "$IR_DEST/UPSTREAM.md" <<EOF
# Flipper Zero infrared sources

Source: $REPO
Commit: $IR_COMMIT
License: GPL-3.0

The encoder/decoder sources and universal \`.ir\` assets are verbatim.
Adaptation belongs in \`components/infrared\` and \`components/board\`.
Update using \`tools/vendor-flipper-infrared.sh\`.
EOF
