#!/usr/bin/env python3
"""Build the vendor lookup files the scanners read from `storage`.

    tools/fetch-vendor-db.py sim/store        # for the simulator
    tools/fetch-vendor-db.py /tmp/vdb         # then onto the device, see below

WHERE THEY GO ON A DEVICE: /store, the LittleFS partition in internal flash --
not the microSD. There is no way to mount that partition from a host, so an
assembled device is filled by rewriting it: read it back with

    esptool.py -p PORT read_flash 0xA30000 0x5D0000 storage.bin

add the two files to the image with littlefs-python (block size 4096, read and
prog size 128), and write it back. READ FIRST, ALWAYS -- that partition also
holds alarms, contacts and the mesh config, and the copy is the only way back.

THE REPOSITORY DOES NOT SHIP THIS DATA, on purpose. IEEE's OUI registry and the
Bluetooth SIG's assigned numbers are published, but published is not the same as
redistributable under GPL-3.0, and a megabyte of somebody else's table is not
something to vendor on an assumption. This fetches it; you decide to run it.

The output is the format vendor_db.c reads: a header, a fixed-width index sorted
by key, and a blob of names. Fixed width so a lookup is a binary search over
file offsets rather than a parse — 35,000 entries do not belong in RAM on a
device that is also holding decoded map tiles.
"""
import csv, io, os, struct, sys, urllib.request

OUI_URL = "https://standards-oui.ieee.org/oui/oui.csv"
SIG_URL = ("https://bitbucket.org/bluetooth-SIG/public/raw/HEAD/"
           "assigned_numbers/company_identifiers/company_identifiers.yaml")

MAGIC = 0x44564541          # "AEVD"
VERSION = 1


def write_vdb(path, kind, entries):
    """entries: {key:int -> name:str}. Sorted, deduplicated, NUL-joined."""
    keys = sorted(entries)
    names, offsets, blob = [], {}, bytearray()
    for k in keys:
        n = entries[k]
        if n not in offsets:
            offsets[n] = len(blob)
            blob += n.encode("utf-8") + b"\0"
    hdr_size = 4 + 2 + 2 + 4 + 4
    index_size = len(keys) * 8
    with open(path, "wb") as f:
        f.write(struct.pack("<IHHII", MAGIC, VERSION, kind, len(keys),
                            hdr_size + index_size))
        for k in keys:
            f.write(struct.pack("<II", k, offsets[entries[k]]))
        f.write(blob)
    print("  %-22s %6d entries, %.0f KB"
          % (os.path.basename(path), len(keys), os.path.getsize(path) / 1024))


def fetch(url):
    """IEEE answers urllib's default User-Agent with 418, so say who we are."""
    print("  fetching %s" % url)
    req = urllib.request.Request(url, headers={
        "User-Agent": "aether-fetch-vendor-db/1.0 (+https://github.com/)"})
    with urllib.request.urlopen(req, timeout=120) as r:
        return r.read()


def build_oui(dest):
    raw = fetch(OUI_URL).decode("utf-8", errors="replace")
    out = {}
    for row in csv.DictReader(io.StringIO(raw)):
        a = (row.get("Assignment") or "").strip()
        org = (row.get("Organization Name") or "").strip()
        if len(a) != 6 or not org:
            continue
        try:
            out[int(a, 16)] = org[:63]
        except ValueError:
            continue
    write_vdb(os.path.join(dest, "oui.vdb"), 0, out)


def build_company(dest):
    """The SIG publishes YAML; parsed by hand rather than adding a dependency
    for two fields."""
    raw = fetch(SIG_URL).decode("utf-8", errors="replace")
    out, value = {}, None
    for line in raw.splitlines():
        line = line.strip()
        if line.startswith("- value:"):
            v = line.split(":", 1)[1].strip()
            value = int(v, 16) if v.lower().startswith("0x") else int(v)
        elif line.startswith("name:") and value is not None:
            name = line.split(":", 1)[1].strip().strip('"\'')
            if name:
                out[value] = name[:63]
            value = None
    if not out:
        sys.exit("  no company identifiers parsed — the upstream format moved")
    write_vdb(os.path.join(dest, "company.vdb"), 1, out)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    dest = sys.argv[1]
    os.makedirs(dest, exist_ok=True)
    build_oui(dest)
    build_company(dest)
    print("  done — the scanners will name a vendor next time they run")


if __name__ == "__main__":
    main()
