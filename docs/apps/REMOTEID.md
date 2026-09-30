# Remote ID: decoding, the aircraft table and the map

> **Reasoning, not status.** What is built and verified lives in
> [ROADMAP.md](../ROADMAP.md) (Phase 5). The co-processor side — capture, the link,
> the radio turns — is [COPROCESSOR.md](../COPROCESSOR.md) and
> [SCANNERS.md](../SCANNERS.md).
>
> Written in July 2026, before the board, when the decode path was proven on a
> Mac against a real transmitter. On the board, capture was later verified for
> all four technologies (BT4, BT5 Long Range, Wi-Fi Beacon, Wi-Fi NAN).



Written after two things changed: a **reference implementation** exists at
`workspace/esp32-p4`, already running on hardware, and a **transmitter is on the
air** rotating through all four broadcast technologies every two minutes.

---

## 1. The finding that sets the scope

**This Mac receives the transmitter, and the host decodes it correctly.** Not a
plan — a capture, pulled out of the live feed:

```
1e 16 faff 0d 84 12205a3c008b36dee23abf73b64808480848084b03a4130100
      └──┘ └┘ └┘ └──────────── 25 bytes of ODID message ──────────┘
   0xFFFA  │  counter
    ASTM   ASTM application code
```

Fed through the reference project's `opendroneid` on the host, unmodified:

| decoded | the screenshots show |
|---|---|
| status 2 (**Airborne**) | Airborne |
| −48.875352, −123.392839 | −48.875791, −123.391251 *(seconds later, still moving)* |
| alt baro **60 m**, geo 60, height 60 | 60 m / 60 m / 60 m |
| speed h **15.00 m/s**, v 0.00 | 15.00 m/s, 0.00 m/s |
| horiz acc 11, vert 4, speed 3, ts 1 | < 3 m, < 10 m, < 1 m/s, < 0.1 s |

So the whole decode path — capture, container, ODID, fields — **can be built and
verified on this machine, against a real transmitter, with no board.** That is a
much better position than Phase 5 has ever been in.

### What the Mac cannot reach

Of the four technologies the transmitter rotates through, **one**:

| | reachable from macOS? |
|---|---|
| **BLE 4.x legacy** | **yes** — CoreBluetooth surfaces service data 0xFFFA |
| BLE 5 Long Range (Coded PHY) | **no** — CoreBluetooth does not expose Coded PHY scanning |
| Wi-Fi Beacon (vendor IE) | **no** — needs promiscuous capture, which macOS denies apps |
| Wi-Fi NAN | **no** — same |

With a two-minute rotation that is a **~2-minute window every 8 minutes**, which
matches what was observed: a decodable advertisement, then 160 seconds of
nothing. So the *decoder*, the *store* and the *whole UI* are verifiable here;
**the four-technology detection is a hardware gate and stays one.**

---

## 2. What the reference already solves

`workspace/esp32-p4` is not a sketch. It runs on hardware and contains, whole:

| | |
|---|---|
| `components/opendroneid` | the upstream `libopendroneid`. **Host-compilable** — it includes only `opendroneid.h`, `math.h`, `stdio.h`. Proven above. |
| `components/rid_link` | the C6↔P4 protocol: **COBS + CRC-16/CCITT** framing, an ODID-frame message, a heartbeat, **and OTA-over-link** — the P4 flashes the C6 across the same wire |
| `firmware-c6` | the sniffer: BLE legacy, BLE-LR, Wi-Fi beacon, Wi-Fi NAN, container extraction, link TX |
| `firmware-p4/aircraft_store` | ODID accumulated per aircraft across message types, plus a 128-point track ring |

**The division of labour is the part worth copying most:** the P4 decodes
**once** and feeds every consumer. Aether goes one step further: the
co-processor forwards raw BLE advertisements rather than extracted containers,
because the same advertisement also feeds the Bluetooth scanner
([SCANNERS §8.1b](../SCANNERS.md)); Wi-Fi Beacon and NAN containers arrive
extracted. The reference's `aircraft_store` became `rid_table`, fed by
`svc_scan` — in RAM only, by decision, because persisting sightings would
rewrite flash continuously under a flight path.

### Two things that do not transfer unchanged

- **The link is UART there and SDIO here** ([COPROCESSOR §2](../COPROCESSOR.md)),
  because the same link also carries Wi-Fi. `rid_link`'s framing is
  transport-agnostic and survived the change.
- **The board is different** (Waveshare P4 DEV Kit). Pinout, Ethernet, audio and
  the C6 wiring are all ours to redo.

---

## 3. The one design change worth making: key by UAS ID

The reference keys aircraft by **transmitter MAC**. That cannot work on the
simulator — macOS never discloses a BD_ADDR — and it is fragile anyway, because a
BLE address may rotate mid-flight while the aircraft does not change.

**Key by UAS ID (the serial number in the Basic ID message), falling back to the
address until one arrives.** That is the identity the regulation is about, it is
stable across a rotating address, and it makes the store work identically on the
board and on this Mac. The address stays on screen as a detail, not as the key.

---

## 4. Every field, and where it comes from

45 fields across six groups, taken from the reference's JSON schema and the
screenshots — which agree.

| group | fields | ODID message |
|---|---|---|
| **Identification** | UAS ID, ID type, UA type, technology, RSSI, channel, address, first/last seen, message count | Basic ID + link metadata |
| **Classification** | classification type (EU), category (Open/Specific/Certified), class (0–6) | System |
| **Position & movement** | status, latitude, longitude, alt baro, alt geo, height, height reference, speed horizontal, speed vertical, direction | Location |
| **Accuracy** | horizontal, vertical, barometric, speed, timestamp | Location |
| **Self ID** | description type, description text | Self ID |
| **Operator** | operator ID, location type, lat, lon, altitude, area count/radius/ceiling/floor, system timestamp | Operator ID + System |

Every one is an enum or a scaled integer that needs rendering, and **all of them
need six languages** — "Helicóptero/Multirotor", "Above take-off", "Airborne".
That is roughly 60 new strings, which is why `i18n_check.py` landing first was
convenient.

---

## 5. Shape

```
app_remoteid
├── list          aircraft, sortable, with the alert state
├── detail        the six groups above, scrolled
└── map           position + track, over app_maps' tiles

svc_scan          one consumer of rid_link; fans out to rid_table and scan_table
rid_table         aircraft: dedup, ageing, track, keyed by UAS ID
odid              vendored libopendroneid + container unwrappers, host-tested
rid_link          the framing, shared with the co-processor; SIM backend = the bridge
```

The source is the CoreBluetooth bridge in the simulator and the link on the
board; the table cannot tell which.

**Aircraft belong on the map, not only in a list.** `app_maps` already renders
tiles and a GNSS marker; a track polyline and an aircraft marker are the same
machinery. That is the single most valuable screen here, and the reference agrees
— its own UI is a map first.

---

## 6. Order of work

The decoder, the table and the UI were built and verified on the host first,
against the Mac's BLE reception; the co-processor capture and the link came
second and reused them unchanged.

## 7. Aircraft are drawn on the map that already exists

`app_remoteid`'s detail hands over to `app_maps` through `app_maps_focus()`
rather than carrying a map of its own. The mockup in §5 showed a dedicated map
screen; building it that way would have meant a second copy of the tile pool,
the Web Mercator projection, the pan and the zoom — all of which `app_maps` has
and all of which an aircraft should inherit.

The overlay is one transparent object with a draw callback, not an `lv_line`
per aircraft: a track is up to 128 points that move every second, and a polyline
object would be rebuilt on every one of them anyway. It draws the track, the
marker, a stub in the direction of travel — a heading is the one thing a still
marker cannot show, and it is in every Location message — and the UAS ID.

### Verified against the real transmitter

The marker, its white border and the heading stub all draw at the map centre
after the hand-off, with the stub pointing north — which is what the Location
message being decoded at that moment said (`Rumo 0°`). The map itself is black
because there are no tiles cached for the middle of the Pacific, and it says so.

**The track polyline is not yet verified.** It needs two distinct positions, and
the ring deliberately skips a repeated fix; with a two-minute window every eight
minutes, catching an aircraft that has actually moved between two received
Location messages has not happened yet. The code path is the same one the marker
proved, but that is an argument, not evidence.

### Who starts the receiver

In the first build `svc_scan` was started and stopped by whichever app was
open, so aircraft froze on the map when Remote ID was closed, and opening Maps
would have switched a radio on. It is now governed by the radio preferences:
`os_core` starts and stops the scanner from `os_svc`'s flags
([COPROCESSOR §12](../COPROCESSOR.md)), and `app_maps` only reads the table.
