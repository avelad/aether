#!/usr/bin/env bash
# Vendor lr2021-sdr's raw I/Q library, verbatim, into libraries/lr2021-iq/.
#
# The LR2021's ROM 1.24 routes its baseband samples to the RX FIFO, and takes
# I/Q to transmit from the TX FIFO, on undocumented commands; lr2021-sdr (MIT)
# found them and wraps them in a small portable C library behind board hooks.
# We take that library UNTOUCHED -- the hooks, the SPI path and everything else
# specific to this board live in components/board/board_lora_iq.cpp. The
# capture/stream (lr2021_iq), the receive configuration and RF-switch helpers
# (lr2021_iq_dev), the I/Q transmit (lr2021_iq_tx) and the chip simulator the
# host tests drive (lr2021_sim). See docs/apps/SUBGHZ.md §8. Re-run to update.
#
# Usage: tools/vendor-lr2021-iq.sh [git-ref]
set -euo pipefail
REF="${1:-main}"
REPO="https://github.com/SAMS0N1TE/lr2021-sdr.git"
DEST="$(cd "$(dirname "$0")/.." && pwd)/libraries/lr2021-iq"

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
git clone -q --depth 1 --branch "$REF" "$REPO" "$TMP/src"
COMMIT="$(git -C "$TMP/src" rev-parse HEAD)"

rm -rf "$DEST"
mkdir -p "$DEST/src" "$DEST/include"
for f in lr2021_iq lr2021_iq_dev lr2021_iq_tx lr2021_sim; do
    cp "$TMP/src/src/$f.c" "$DEST/src/"
    cp "$TMP/src/include/$f.h" "$DEST/include/"
done
cp "$TMP/src/LICENSE" "$DEST/"
cat > "$DEST/VENDORED.md" <<MD
# lr2021-iq (vendored)

\`lr2021_iq\`, \`lr2021_iq_dev\`, \`lr2021_iq_tx\` and \`lr2021_sim\` (\`src/*.c\`,
\`include/*.h\`) from [lr2021-sdr](https://github.com/SAMS0N1TE/lr2021-sdr) at
commit \`$COMMIT\`, unmodified. MIT (\`LICENSE\`), copyright SAMS0N1TE; the
notice stays with these files. \`lr2021_sim\` is built into the host tests only.
Re-sync with \`tools/vendor-lr2021-iq.sh\`.
MD
echo "lr2021-iq at $COMMIT"
