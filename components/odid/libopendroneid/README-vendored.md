# libopendroneid, vendored

Upstream: [opendroneid/opendroneid-core-c](https://github.com/opendroneid/opendroneid-core-c),
Apache-2.0, Copyright (C) 2019 Intel Corporation. Full text in
`../LICENSE-opendroneid`. Apache-2.0 is compatible with this project's GPL-3.0 in
that direction, and the notices in the source are kept intact.

**Only `opendroneid.c` / `opendroneid.h` are here.** Upstream also ships `wifi.c`
and `odid_wifi.h`, which build Wi-Fi Beacon and NAN frames; they are omitted
because `wifi.c` includes `<byteswap.h>`, a glibc header that neither macOS nor
newlib provides, so it cannot be host-tested and would not build for the board
either. They belong with the C6 sniffer work, where the Wi-Fi container is
recognised — and by then they need a portable byteswap regardless.

Do not edit these two files. Anything Aether-specific belongs in
`odid_container.c` beside them.
