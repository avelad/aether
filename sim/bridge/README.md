# scan bridge

Feeds the simulator the Wi-Fi and Bluetooth radios of the Mac it runs on, so
`app_ble` and `app_wifi` show the room you are actually sitting in instead of
anything invented. It stands in for the C6 link that does not exist yet: same
tables, same `ble_adv` parser, same app code — only the source of the bytes
differs.

```bash
./build.sh                       # compile + ad-hoc sign the .app
open -a build/AetherScanBridge.app
```

`sim/run.sh` does both for you. The bridge writes `/tmp/aether_scan_feed.txt`
(override with `AETHER_SCAN_FEED`) every two seconds; `svc_scan` reads it.

## Why it is an .app and not a command-line tool

macOS TCC kills any process that touches Bluetooth without an
`NSBluetoothAlwaysUsageDescription`, and **it will not read that key from a
binary launched from a shell** — not with the plist embedded in the Mach-O via
`-sectcreate`, not with the binary signed, not with the binary sitting inside a
bundle. All three were tried and all three died with `SIGABRT` and a `TCC`
termination namespace. Launched through LaunchServices from a real bundle, it
works. Do not "simplify" this back into a CLI tool.

**You will be asked for two permissions the first time**, and both are needed:

- **Bluetooth** — without it there are no devices at all.
- **Location** — macOS still returns Wi-Fi RSSI and channel to an unauthorised
  process, but every SSID and BSSID comes back `nil`. `svc_scan` reports that
  degraded state rather than piling up unkeyed rows.

## GATT

The bridge also walks a device on request, because CoreBluetooth is a full GATT
client. `svc_gatt` writes `<feed>.cmd`, the bridge answers in `<feed>.gatt`:

```
REQ  <seq>  connect  <folded-id>      ->  G <seq> state connecting
REQ  <seq>  live     <chr-uuid>           G <seq> svc <uuid>
REQ  <seq>  cancel                        G <seq> chr <svc> <chr> <RWN>
                                          G <seq> val <chr> <name> <hex>
                                          G <seq> readerr <chr> <text>
                                          G <seq> state done|failed
```

`live` connects again to the last device read and answers with its own states and
`val` lines only; the tree is the walk's.

Every answer carries the sequence of the request it belongs to, and anything
older is ignored — without that a second walk silently inherits the first
device's model number.

**Scanning and GATT are in this one process on purpose.** Two
`CBCentralManager`s in separate processes do not coexist: with the scanner
running, a second one saw *zero* devices; with it stopped, forty. The C6 has the
same shape — one radio serving both — so the constraint is the hardware's, not
the host's.

## What it cannot do, and says so

- **No BD_ADDR.** CoreBluetooth never discloses one; it gives a per-host UUID.
  The six bytes in the feed are folded down from it, and the device detail
  screen labels them a host identifier, not an address.
- **5 GHz is dropped, and counted.** The C6 has one band, so a 5 GHz network
  cannot be drawn on a 1-13 axis and would make the channel rating meaningless.
  The header says how many were left out.
- **HT40 side is inferred** from the primary channel — CoreWLAN reports a width
  but not which side the secondary sits on.
- **No OWE.** `CWSecurity` on this SDK has no case for it, so the bridge cannot
  tell OWE from open. The firmware's own enum does, for when the C6 is feeding.

Two CoreWLAN predicates are traps and are deliberately unused: `.wpa3Transition`
and `.wpaPersonalMixed` both return true for ordinary WPA2 networks. Trusting
them labelled every router in the building WPA2/WPA3.
