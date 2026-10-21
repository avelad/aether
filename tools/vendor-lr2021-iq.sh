#!/usr/bin/env bash
# Vendor lr2021-sdr's raw I/Q capture library, verbatim, into libraries/lr2021-iq/.
#
# The LR2021's ROM 1.24 routes its baseband samples to the RX FIFO on an
# undocumented command; lr2021-sdr (GPL-3.0, like this project) found it and
# wraps it in a small portable C library behind board hooks. We take that
# library UNTOUCHED -- the hooks, the SPI path and everything else specific to
# this board live in components/board/board_lora_iq.cpp. See
# docs/apps/SUBGHZ.md §8. Re-run to update.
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
cp "$TMP/src/src/lr2021_iq.c" "$DEST/src/"
cp "$TMP/src/include/lr2021_iq.h" "$DEST/include/"
cp "$TMP/src/LICENSE" "$DEST/"
cat > "$DEST/VENDORED.md" <<MD
# lr2021-iq (vendored)

\`src/lr2021_iq.c\` and \`include/lr2021_iq.h\` from
[lr2021-sdr](https://github.com/SAMS0N1TE/lr2021-sdr) at commit \`$COMMIT\`,
unmodified. GPL-3.0 (\`LICENSE\`). Re-sync with \`tools/vendor-lr2021-iq.sh\`.
MD
echo "lr2021-iq at $COMMIT"
