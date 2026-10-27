# Remote ID: decoding, the aircraft table and the map

> **Design, not status.** What is built and verified lives in
> [ROADMAP.md](../ROADMAP.md) (Phase 5). The co-processor side — capture, the link,
> the radio turns — is [COPROCESSOR.md](../COPROCESSOR.md) and
> [SCANNERS.md](../SCANNERS.md).

Remote ID receives aircraft broadcasting ASTM F3411 / EU Remote ID on all four
technologies: Bluetooth 4 legacy advertising, Bluetooth 5 Long Range (Coded PHY),
Wi-Fi Beacon and Wi-Fi NAN. Capture of all four is verified on V1 against a
transmitter rotating through them every two minutes.

---

## 1. One decode path, on the P4

The radio side recognises only the **container** and forwards bytes; the P4
decodes **once** and feeds every consumer. This follows an ESP32-P4 + C6 Remote
ID reference implementation (on a Waveshare P4 DEV Kit), whose split, link
framing and track ring Aether shares. Aether goes one step further: the
co-processor forwards raw BLE advertisements rather than extracted containers,
because the same advertisement also feeds the Bluetooth scanner
([SCANNERS §8.1b](../SCANNERS.md)); Wi-Fi Beacon and NAN containers arrive
extracted.

A BLE 4 advertisement carrying Remote ID looks like this:

```
1e 16 faff 0d 84 12205a3c008b36dee23abf73b64808480848084b03a4130100
      └──┘ └┘ └┘ └──────────── 25 bytes of ODID message ──────────┘
   0xFFFA  │  counter
    ASTM   ASTM application code
```

`odid` vendors the upstream `libopendroneid` (host-compilable: it includes only
`opendroneid.h`, `math.h` and `stdio.h`) plus the container unwrappers. Decoding
that capture gives status **Airborne**, −48.875352, −123.392839, barometric
altitude **60 m**, horizontal speed **15.00 m/s** and accuracies of < 3 m
horizontal and < 10 m vertical — the values the transmitter's own app showed.

### What the simulator can and cannot hear

The simulator feeds the same decoder from this Mac's Bluetooth through
CoreBluetooth. Of the four technologies, it reaches one:

| | reachable from macOS? |
|---|---|
| **BLE 4.x legacy** | **yes** — CoreBluetooth surfaces service data 0xFFFA |
| BLE 5 Long Range (Coded PHY) | **no** — CoreBluetooth does not expose Coded PHY scanning |
| Wi-Fi Beacon (vendor IE) | **no** — needs promiscuous capture, which macOS denies apps |
| Wi-Fi NAN | **no** — same |

Against a transmitter rotating every two minutes, that is a **~2-minute window
every 8 minutes**. The decoder, the table and the whole UI are verifiable on the
host; four-technology detection is verified on the board.

---

## 2. The pieces

```
app_remoteid
├── list          aircraft, sortable, with the alert state
└── detail        the six groups of §4, scrolled; "View on map" hands over to Maps

svc_scan          one consumer of rid_link; fans out to rid_table and scan_table
rid_table         aircraft: dedup, ageing, track, keyed by UAS ID (§3)
odid              vendored libopendroneid + container unwrappers, host-tested
rid_link          the framing (COBS + CRC-16/CCITT), shared with the co-processor
```

The source is the CoreBluetooth bridge in the simulator and the SDIO link on the
board ([COPROCESSOR §2](../COPROCESSOR.md)); the table cannot tell which.
`rid_table` holds aircraft **in RAM only**, by decision: persisting sightings
would rewrite flash continuously under a flight path.

---

## 3. Aircraft are keyed by UAS ID

**Key by UAS ID (the serial number in the Basic ID message), falling back to the
address until one arrives.** That is the identity the regulation is about, and it
is stable across a rotating BLE address. Keying by transmitter MAC cannot work in
the simulator — macOS never discloses a BD_ADDR — and is fragile on the board,
where a BLE address may rotate mid-flight while the aircraft does not change. The
address stays on screen as a detail, not as the key.

---

## 4. Every field, and where it comes from

45 fields across six groups:

| group | fields | ODID message |
|---|---|---|
| **Identification** | UAS ID, ID type, UA type, technology, RSSI, channel, address, first/last seen, message count | Basic ID + link metadata |
| **Classification** | classification type (EU), category (Open/Specific/Certified), class (0–6) | System |
| **Position & movement** | status, latitude, longitude, alt baro, alt geo, height, height reference, speed horizontal, speed vertical, direction | Location |
| **Accuracy** | horizontal, vertical, barometric, speed, timestamp | Location |
| **Self ID** | description type, description text | Self ID |
| **Operator** | operator ID, location type, lat, lon, altitude, area count/radius/ceiling/floor, system timestamp | Operator ID + System |

Every one is an enum or a scaled integer that needs rendering, in six languages
("Helicóptero/Multirotor", "Above take-off", "Airborne"). An absent field reads
as absent, not zero.

---

## 5. Aircraft on the map

`app_remoteid`'s detail hands over to `app_maps` through `app_maps_focus()`
rather than carrying a map of its own, so an aircraft inherits Maps' tile pool,
Web Mercator projection, pan and zoom.

The overlay is one transparent object with a draw callback, not an `lv_line`
per aircraft: a track is up to 128 points that move every second, and a polyline
object would be rebuilt on every one of them anyway. It draws the track, the
marker, a stub in the direction of travel — a heading is the one thing a still
marker cannot show, and it is in every Location message — and the UAS ID.

**Verified against the real transmitter:** the marker, its white border and the
heading stub draw at the map centre after the hand-off, with the stub pointing
north, which is what the Location message decoded at that moment said.

**The track polyline is not verified on a real aircraft.** It needs two distinct
positions, and the ring skips a repeated fix; with a two-minute window every
eight minutes, a moving aircraft has not yet been caught in two received
Location messages.

### Who runs the receiver

The radio preferences do, not the apps: `os_core` starts and stops `svc_scan`
from `os_svc`'s flags ([COPROCESSOR §12](../COPROCESSOR.md)), and `app_maps` and
`app_remoteid` only read the table. Aircraft keep updating on the map with Remote
ID closed, and opening Maps never switches a radio on.
