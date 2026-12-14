#!/usr/bin/env bash
# ADS-B on V1's SX1262: the vendored decoder against antirez's recordings and
# their RTL-SDR reference words (upstream's check.sh, unchanged), then our
# seam -- each of those words, written as LR2021 chips, back through
# adsb_from_chips().
set -eu
cd "$(dirname "$0")/../.."
SX=libraries/sx1262-adsb
BUILD="$(mktemp -d)"
trap 'rm -rf "$BUILD"' EXIT
cmake -S test/host/sx1262_adsb -B "$BUILD" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD" >/dev/null
sh "$SX/host/check.sh" "$BUILD/replay"

cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/adsb/include \
   -I components/board test/host/test_sx1262_adsb_chips.c components/adsb/adsb.c -lm \
   -o "$BUILD/chips"
{
    for f in "$SX"/host/fixtures/*.tsv.gz; do
        gzip -dc "$f" | awk -F '\t' 'NF >= 6 && $6 != "-" { print $6 }'
    done
    echo 8d4840d6202cc371c32ce0576098
} | "$BUILD/chips"
