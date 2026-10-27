#!/usr/bin/env bash
# Build the vendor lookup files for the SIMULATOR.
#
#     tools/build-vendor-db.sh sim/sdcard/vendors
#
# A DEVICE DOES NOT NEED THIS. Settings › Manufacturers downloads and builds
# them on the device itself, which is the whole reason the Python version of
# this script is gone: it was a second implementation of a format, and two
# parsers that have to agree about IEEE's quoting rules is a bug waiting to be
# written. What runs below is components/vendor_db/vendor_build.c -- the same
# file the firmware runs -- so the two cannot disagree.
#
# The simulator has the scanners and the screens and no network stack, so it
# gets its tables this way.
#
# THE REPOSITORY DOES NOT SHIP THIS DATA, on purpose. IEEE's OUI registry and
# the Bluetooth SIG's assigned numbers are published, but published is not the
# same as redistributable under GPL-3.0, and a megabyte of somebody else's table
# is not something to vendor on an assumption. This fetches it; you decide to
# run it.
set -e
cd "$(dirname "$0")/.."

dest="${1:?usage: tools/build-vendor-db.sh <destination directory>}"
mkdir -p "$dest"

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# IEEE answers curl's default agent with 418, so say who we are. Same string
# svc_vendor.c sends, and for the same reason.
UA="aether-fetch-vendor-db/1.0 (+https://github.com/)"

echo "  fetching the IEEE OUI registry"
curl -fsS -A "$UA" -o "$tmp/oui.csv" \
     "https://standards-oui.ieee.org/oui/oui.csv"
echo "  fetching the Bluetooth SIG company identifiers"
curl -fsS -o "$tmp/company.yaml" \
     "https://bitbucket.org/bluetooth-SIG/public/raw/HEAD/assigned_numbers/company_identifiers/company_identifiers.yaml"

cc -std=c11 -O2 -I components/vendor_db/include \
   tools/vendor_db_host.c components/vendor_db/vendor_build.c -o "$tmp/build"

"$tmp/build" oui     "$tmp/oui.csv"      "$dest/oui.vdb"
"$tmp/build" company "$tmp/company.yaml" "$dest/company.vdb"
echo "  done — the scanners will name a vendor next time they run"
