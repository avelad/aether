# Air traffic

**Included with Aether**

**Needs:** Nothing

**Optional:** LR2021 · GPS · Internet

**Can pause:** [Meshtastic](MESHTASTIC.md) · Wi-Fi

Everything around you that flies and broadcasts where it is, in one list, on a
radar and on the map.

![Air traffic in portrait](../images/apps/traffic-portrait.png)
![Air traffic in landscape](../images/apps/traffic-landscape.png)

## What it does

- Receives drones' **Remote ID** over Bluetooth and Wi-Fi, on every board, and
  notifies you of a new one with the app closed.
- With the LoRa radio, also receives planes, gliders and paragliders.
- Shows the registration, model and airline, from a database you download in
  **Settings › Network › Aircraft**.
- Shows a radar around you, from 1 to 400 km, and passes any aircraft to
  [Maps](MAPS.md).
- Has a **Monitor** with what the receivers hear, for trying antennas.

## What each radio receives

V1 carries an SX1262 or an LR2021, depending on the model. V2 and the AIR carry
an LR2021.

| | ESP32-C6 or C5, on every board | LR2021 | SX1262 |
|---|:-:|:-:|:-:|
| **Remote ID**: drones | ✅ | — | — |
| **ADS-B**: planes and helicopters | — | ✅ | Very little |
| **FLARM and ADS-L**: gliders and light aircraft | — | ✅ | — |
| **FANET**: paragliders and hang gliders | — | ✅ | — |
| **At the same time** | Always | One of the three | |
| **What pauses** | Wi-Fi | Meshtastic | Meshtastic |

The SX1262 is made for frequencies below 960 MHz and ADS-B is at 1090 MHz: it
reads a few messages a minute at best, where an LR2021 reads hundreds.

## Good to know

- An empty list does not mean an empty sky: only what broadcasts nearby is
  heard, and indoors very little.
- What the LoRa radio listens to goes back to Nothing after every restart.
- A FLARM shows only its address and signal: its position is encrypted.
- No FLARM, ADS-L or FANET signal has been received on the air yet.

## How it works

> **Reasoning, not status.** What is built and verified lives in
> [ROADMAP.md](../ROADMAP.md). The app's entry and its on-screen limits are in
> [README.md](TRAFFIC.md). The co-processor side of Remote ID --
> capture, the link, the radio turns -- is [COPROCESSOR.md](../COPROCESSOR.md)
> and [SCANNERS.md](../SCANNERS.md).

One app for everything that flies and says where it is. It is the same app on
every board: what it can hear depends on the radios fitted, and it never
offers what the board cannot receive.

Sources: `components/app_traffic` (the shell and one detail per source),
`components/svc_air` (the LR2021's choice and the 868 MHz table),
`components/air868` (the FLARM, ADS-L and FANET decoders, pure C),
`components/board/board_lora_air.cpp` (the 868 MHz receiver); Remote ID and
ADS-B keep theirs (`svc_scan`, `rid_table`, `svc_adsb`, `adsb`, and
`board_sx1262_adsb.cpp` for V1's SX1262, §8.7).

---

## 1. Two radios, two kinds of switch

| Radio | Hears | Switch |
|---|---|---|
| Co-processor (C6/C5), every board | Remote ID | `OS_RADIO_RID`, persisted, on by default |
| LR2021, where fitted | ADS-B **or** FLARM and ADS-L **or** FANET | one choice, session only |
| SX1262 (V1) | ADS-B (§8.7) | the same choice, Nothing or ADS-B |

**Remote ID is an independent switch.** It runs on the co-processor beside any
LR2021 choice, as it always has, with the same persisted preference and the
same Wi-Fi rule (one Wi-Fi MAC: with Remote ID on, the station is off).

**The LR2021 does one thing at a time**, so its control is a single choice —
Nothing, ADS-B, FLARM and ADS-L, FANET — not a row of switches that could be
set to a combination the chip cannot receive:

- 1090 MHz and 868 MHz are different bands; the chip is tuned to one.
- **FSK and LoRa are exclusive.** The chip has one packet engine. Measured on
  V1 (LR2021 SKU, external antenna) with a T-Deck beaconing LoRa SF7/BW250 at
  868.2 MHz every 3 s at −48 dBm: held in LoRa, 11–15 packets per 40 s; held
  in FSK, 0–1, the same as with the beacon off. FANET is LoRa and FLARM/ADS-L
  are FSK, so FANET is a choice of its own.
- **FLARM and ADS-L share one FSK receiver** (§3), so they are one choice.

The choice is **session only**, for the reason ADS-B's always was: every
choice but Nothing borrows Meshtastic's radio, and a choice that survived a
reboot would silence the mesh on a device whose owner had forgotten why.
Nothing is written to the card either.

A V1 with an SX1262 hears ADS-B alone (§8.7): the sheet and Settings offer
Nothing and ADS-B under "SX1262 radio", and the Monitor names the SX1262.
Its reception is very low: next to an LR2021 hearing hundreds of messages a
minute, the SX1262 decodes a few a minute at best (§8.7).
V2 and the AIR always carry the LR2021, and their builds compile none of the
SX1262 code. A board with no LoRa radio has no choice at all: the sheet,
Settings and the Monitor show Remote ID alone (`svc_air_lr_available()`).

## 2. Who holds the choice

`svc_air` owns it (`svc_air_set_lr()`), and three places set it, mirroring
each other:

- the app's **What to listen to** sheet, opened from the header chip, which
  names what is listening ("FANET", "RID + ADS-B", or "What to listen to"
  when nothing is);
- **Settings › Air traffic**: the Remote ID switch and the four LR2021 rows;
- the control centre's **Traffic** tile: on while anything listens, amber
  "Paused" while an app holds the LR2021. A tap switches everything off and
  remembers what was on for the session; the next tap restores it (Remote ID
  and the last LR2021 choice, ADS-B before any was made).

ADS-B is delegated to `svc_adsb` unchanged. FLARM/ADS-L and FANET start the
868 MHz receiver. Both claim the LR2021 under the app's id (`"traffic"`) as
background borrowers: they give way to the app on screen and listen again once
it lets go, with one pause notice ("Meshtastic and air traffic paused") naming
the app that has the radio (§8.4).

## 3. The 868 MHz receiver

Both at 868.2 MHz, the band's air-traffic channel.

**FSK, for FLARM and ADS-L:** 100 kchip/s, ±50 kHz deviation, BT 0.5, a
307 kHz filter. Both protocols are Manchester-coded and send 0xF5 before
their own sync word; its Manchester, **0x5599**, is the chip's sync word, so
one detector hears both. The 58 chip bytes after it go to the decoder, which
tells them apart by the next three decoded bytes (`31 FA B6` FLARM,
`72 4B 18` ADS-L). No CRC, whitening or preamble detector on the chip: the
detector matched noise about once in 40 s on V1, far less than the OOK
detector does at 1090 MHz.

**LoRa, for FANET:** SF7, 250 kHz, CR 4/5, sync word 0xF1, preamble 8,
explicit header with CRC. Only packets whose CRC passed are decoded.

The task (`lora_air`, priority 2, core 1) polls the chip over SPI with the
radio lock held and lets go every tick.

## 4. The decoders

`air868` is pure C and host-tested (`test/host/test_air868.c`) against
independent vectors: SoftRF's FLARM and FANET encoders and the EASA ADS-L
SRD860 specification's CRC and scrambling.

- **FLARM:** sync, address and address type, CRC-16/CCITT. **The position is
  encrypted** and is not decoded; the aircraft is listed by its address with
  "Position encrypted", and its signal and message count.
- **ADS-L:** CRC-24 (the Mode S generator), XXTEA descrambling with the
  spec's all-zero key, address, and the Traffic payload's aircraft category,
  position and altitude (linear range only).
- **FANET:** header, vendor and address (`VV:AAAA`), position and altitude of
  a tracking message, and aircraft type from airborne tracking.

Track and speed are derived by `svc_air` from two positions at least two
seconds apart. Aircraft unheard for 60 s are dropped; the table holds 32, in
PSRAM, allocated on the first choice.

## 5. On screen

**List** (nearest first), **Radar** (around the GNSS fix) and **Monitor**.
In landscape, the list and radar sit side by side, with Monitor as the second
tab. With GNSS off, the radar offers an activation button. Activating it
immediately replaces the button with a waiting-for-position message; the radar
appears once a fix is available. The button follows the GNSS preference when
it changes outside the app too.

The radar's stepped slider sets a radius from 1 to 400 km, with 50 km
selected at boot. It affects the radar view only. The radar uses the same
aircraft silhouettes, colours and direction pointers as Maps. Radar labels
appear where they fit without covering markers or other labels. The list
uses two lines in either orientation: identity with an optional silhouette
and altitude, then the source tag, a short description, and the distance
or position status. The identifier takes the icon's space when the type is
unknown. The entire row opens the source's detail. "View on map" hands over
to Maps.

**On the map, one layer: Air traffic.** Maps draws every aircraft with a
position, whichever radio heard it, under one switch, because the app lists
them as one; the switch only changes what is drawn and never touches a
receiver. The marker silhouette represents the reported aircraft type, with a
generic ring for missing or ambiguous categories. A small pointer shows the
reported or derived direction. Remote ID uses red and ADS-B uses altitude
bands. Both show a trail. ADS-L uses turquoise and FANET violet, with one
position per target. FLARM's encrypted position is unavailable to Maps. The
card names the aircraft and shows its altitude, speed, message count and
signal. Its button opens the source's detail in the app, which offers
"Back to map" to the same view
(`app_maps_focus_air()`, `app_maps_set_air_handler()`).

The Monitor shows what the receivers are doing, for field tests: Remote ID
on or off; the LR2021's choice and state, frequency and antenna; the GNSS
fix; per-protocol counts of good and bad packets and their rate, sync matches
that were neither protocol, the signal range, and the last eight packets.
"Reset counters" starts the counts again.

The simulator's 868 MHz receiver is silent unless `AETHER_SIM_AIR868=demo`,
which sends **constructed** packets (an ADS-L glider circling, a FLARM, a
FANET paraglider and a FANET hang glider), built the way the host test builds
its vectors. `AETHER_SIM_AIR_LR=adsb|fsk|fanet` starts with that choice
made, with `AETHER_SIM_LORA=lr2021`.

## 6. What is not established

**No FLARM, ADS-L or FANET packet has been received on air.** The receiver
configuration follows the protocols' specifications and SoftRF, the sync
detector was measured against noise, and the decoders pass independent
vectors, but none of that is a gliding site.

---

## 7. Remote ID

Remote ID receives aircraft broadcasting ASTM F3411 / EU Remote ID on all four
technologies: Bluetooth 4 legacy advertising, Bluetooth 5 Long Range (Coded PHY),
Wi-Fi Beacon and Wi-Fi NAN. Capture of all four is verified on V1 against a
transmitter rotating through them every two minutes.

### 7.1 One decode path, on the P4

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

#### What the simulator can and cannot hear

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

### 7.2 The pieces

```
app_traffic
├── traffic.c     the Air traffic list, radar and monitor; Remote ID rows among the rest
└── traffic_rid.c the detail: the six groups of §7.4, scrolled; "View on map" hands over to Maps

svc_scan          one consumer of rid_link; fans out to rid_table and scan_table
rid_table         aircraft: dedup, ageing, track, keyed by UAS ID (§7.3)
odid              vendored libopendroneid + container unwrappers, host-tested
rid_link          the framing (COBS + CRC-16/CCITT), shared with the co-processor
```

The source is the CoreBluetooth bridge in the simulator and the SDIO link on the
board ([COPROCESSOR §2](../COPROCESSOR.md)); the table cannot tell which.
`rid_table` holds aircraft **in RAM only**, by decision: persisting sightings
would rewrite flash continuously under a flight path.

### 7.3 Aircraft are keyed by UAS ID

**Key by UAS ID (the serial number in the Basic ID message), falling back to the
address until one arrives.** That is the identity the regulation is about, and it
is stable across a rotating BLE address. Keying by transmitter MAC cannot work in
the simulator — macOS never discloses a BD_ADDR — and is fragile on the board,
where a BLE address may rotate mid-flight while the aircraft does not change. The
address stays on screen as a detail, not as the key.

### 7.4 Every field, and where it comes from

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

### 7.5 Aircraft on the map

The Remote ID detail (`traffic_rid.c`) hands over to `app_maps` through `app_maps_focus()`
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

#### Who runs the receiver

The radio preferences do, not the apps: `os_core` starts and stops `svc_scan`
from `os_svc`'s flags ([COPROCESSOR §12](../COPROCESSOR.md)), and `app_maps` and
`app_traffic` only read the table. Aircraft keep updating on the map with Air
traffic closed, and opening Maps never switches a radio on.

---

## 8. ADS-B on 1090 MHz

The LR2021 SKU of the T-Display-P4 receives aircraft on 1090 MHz with no SDR
dongle. 1090 MHz is outside both of the chip's datasheet bands, its raw I/Q is
far too slow for Mode S, and it still works, through a part of the chip nobody
pointed at aircraft: the OOK packet engine. This section says how, what was
measured, and why the software is shaped the way it is.

Sources: `components/adsb` (decoder, table, database format, pure C),
`components/board/board_lora_adsb.cpp` (the receiver), `components/svc_adsb`
(the service and the database download), `components/app_traffic/traffic_adsb.c`
(the rows and the detail in the Air traffic app), and the ADS-B layer in
`components/app_maps`.

### 8.1 Why not the I/Q stream

Mode S is pulse-position modulation at 1 Mbit/s: half-microsecond pulses. A
software decoder (dump1090 and its descendants) samples the magnitude at
2 MS/s or more. The LR2021's raw I/Q (lr2021-sdr, `board_lora_iq`) is limited
by its 16 MHz SPI to 250 kS/s -- an eighth of that -- and its filter is ±40 kHz
at 125 kS/s ([SUBGHZ.md §8](SUBGHZ.md)). lr2021-sdr reaches 800 kS/s (8-bit)
on a register-level SPI at 26.67 MHz, above the datasheet's 16 MHz -- still
short of 2 MS/s. No amount of software recovers a
pulse the samples never saw.

The tuning range is not the problem. lr2021-sdr's retuning test tracked a real
signal from 100 to 2740 MHz, with the LF input working to at least 1480 MHz and
10–25 dB stronger than the HF input between 960 and 1440 MHz.

### 8.2 The OOK engine, measured (V1 5C84308131, Madrid)

At 2 Mchip/s a Mode S bit is two OOK chips: "10" is a 1, "01" a 0. The preamble
(pulses at 0, 1, 3.5 and 4.5 µs) is the 16-chip pattern `1010000101000000` =
`0xA140`, which the engine's preamble detector accepts as its pattern. So:

| Setting | Value | Why |
|---|---|---|
| Path, frequency | LF, 1090 MHz | the LF input reaches past 960 MHz (§8.1) |
| Bitrate | 2,000,000 bit/s, no coding | one OOK bit = one Mode S chip |
| RX filter | 3076 kHz | the widest; a pulse is 0.5 µs |
| Detector | pattern `0xA140`, 16 bits, no SFD, no sync word | the preamble itself |
| Packet | implicit, 30 bytes, CRC off | 240 chips; a long frame is 224 |
| Gain | fixed G13, boost 7 | below |

What the LR2021 receives (V1, measured with a feasibility build):

- **CRC-clean DF17 frames from real aircraft.** 4D0299 sent identification
  (`SVW92NC`), airborne position at 41,000 ft, velocity, operational status and
  target state; AB772D target state and status. Address/parity replies (DF4,
  DF20) followed for the same addresses. The aircraft database later named them:
  LX-JNC, a Bombardier Global 6000 of Global Jet Luxembourg (callsign prefix
  SVW), and N838MH, a Boeing 767-400.
- **Where the frame starts:** 13 chips after the detection, for 77 of 80 frames
  in one run, 137 of 141 in another; a handful at 4–15. The decoder tries 13
  first and every other offset after it.
- **Gain:** chip AGC 5 frames in 20 s; G13 34 in 30 s; G10 none.
- **Line coding:** the chip's own Manchester decoder at 1 Mbit/s (both
  polarities) heard 0–1 frames in 45 s where raw chips heard 80–141.
- **Antenna:** internal path 0 frames in two 45-s runs; external (MMCX) 80 and
  141 in the runs interleaved with them. **Indoors, in a building** -- which
  may be the reason rather than the internal antenna itself. The app does not
  restrict the internal antenna; outdoors is owed (ROADMAP).
- **Outdoors** (same day, by the owner, the app on V1): internal antenna 1
  aircraft at 15 frames/min; external antenna 12 aircraft at 350 frames/min.
  The antenna, not the demodulator, is the first-order limit.
- **Levels:** frames at -64 to -102 dBm, most -83 to -99. One to four aircraft
  per run, where a receiver with a sky view in Madrid hears dozens.
- **Noise:** the detector fires ~600 times a second on noise. Each detection
  holds the receiver for its 30 bytes (120 µs).
- **The app on the board** (same day, its own firmware, driven over the
  console): 90 frames from 3 aircraft in 60 s, then a position from an
  even/odd pair (TVF22DP, FL390, 40 km south, track 214°); 1,250 detections a
  second; nothing lost to the ring. Positions are rare indoors: without a GNSS
  fix only a pair heard within 10 s places an aircraft.
- **RSSI polling is not a detector:** instantaneous RSSI read every ~125 µs at
  1090 MHz showed no clear activity against 1060 and 1120 MHz.

### 8.3 The decoder

`adsb.c` is pure C and host-tested (`test/host/test_adsb.c`) against
known-answer vectors from pyModeS's test suite and "The 1090 MHz Riddle", and
against frames and noise the LR2021 received in §8.2.

- **Accepting a frame.** DF11/17/18 must come out of the CRC as zero (DF11 as an
  interrogator code). DF0/4/5/16/20/21 carry the address in their parity, so any
  56 bits of noise "come from" some aircraft: they are accepted only for an
  address already heard in a self-checking frame, and never create an aircraft.
- **Ambiguous bits.** A bit whose two chips agree ("11", "00") is tried both
  ways, up to two per frame.
- **Positions.** An airborne aircraft first gains a position when an even and
  an odd frame arrive within 10 s and yield a global CPR fix. The pair resolves
  the position at any distance from the receiver.
  An initial surface fix uses the receiver's GNSS as a local reference and
  must fall within 83 km of it. With a recent position, individual frames
  decode against the aircraft's own last position. A position must be
  reachable from the previous one at 400 m/s plus 2 km.
- **Not read:** DF18 TIS-B/ADS-R (CF > 1), Comm-B contents (BDS registers in
  DF20/21 beyond the address and altitude), metric altitudes (M bit).

### 8.4 Why a service, and why session-only

The receiver lives in `svc_adsb`, not in the app, for the reason Remote ID's
does: "View on map" opens Maps, and opening an app closes the previous one. A
receiver owned by the app would stop the moment you asked to see an aircraft.
A once-a-second OS tick folds frames into the table while neither app is open.

The antenna is not chosen here: Settings › Antennas (V1) holds the LoRa
radio's switch for every app that uses it. It borrows the LR2021 from
Meshtastic (`board_lora_lend`), so the mesh is deaf and silent while it runs;
the app says so, and so does the status bar ([Status icons](../SHELL.md#status-icons)). **It is off at
every boot**: a setting that survived a reboot would silence Meshtastic on a
device whose owner had forgotten why. It runs while the LR2021's air-traffic
choice is ADS-B (`svc_air`, §2), set from the app's
What to listen to sheet, the control centre's Traffic tile or Settings › Air
traffic, whose row shows the session's choice.

**It gives way to the app on screen.** The receiver borrows the radio as a
background job (`board_lora_lend_take_background`): when the Walkie, Sub-GHz
or an Espectro LR2021 band takes it, the receiver gives it back within one
50 ms poll and waits (`SVC_ADSB_BUSY`, shown as paused), and it takes it again
1.5 s after the app lets go, so an app switching between receive and transmit
is not overtaken in the gap. The registry claim (`os_chip_claim`) reserves the
radio for as long as the app holds it.

**The LR2021's own CPU judges the packets.** Entry 6 of the Patch RAM program
(`components/board/pram/radio.c`, the filter in `adsb_chip.h`) hooks the ROM's
radio state handler: each 30-byte packet is copied out of the FIFO as it lands
(its length from the ROM's GetRxPktLength, its bytes from the FIFO base, as
lr2021-re's `mesh.c` reads them) and kept only if, at some chip offset, it is
Mode S PPM with at most two ambiguous bits that `adsb_from_chips()` could
accept with every address known. Noise -- 500 to 1900 detections a second --
almost never is: 0 of 200,000 random packets pass
(`test/host/test_adsb_chip.c`, which also checks that every packet the decoder
accepts passes the chip). What passes waits in a 24-packet ring with its RSSI,
and `board_lora_adsb.cpp` reads it every 50 ms, holding the radio's lock for
that read only. The handler's code sits in the top KB of the PRAM, which the
other receivers' vector table copy also uses; the two never run together and
each refuses to start while the other holds it.

Measured on V1, external antenna, alternating 20-30 s windows of this path
and the P4 polling every detection (the fallback below): 483 frames from the
chip, 459 from the P4 -- the same within the traffic's variation, so the
range and the aircraft heard are the receiver's, not the path's. What changes
is the cost: core 1 has 98 % of its time free on this path and 2 % when the
P4 polls, and a poll holds the radio ~0.8 ms in every 50 ms.

If the program does not start three times in a row, the task polls the chip's
status over SPI instead, holding the radio and letting go for a tick every
20 ms: the chip's IRQ reaches the P4 on V1 through the XL9535, at ~1 ms of
I2C an acknowledgement. That task runs at priority 2 on core 1.

V1's SX1262 receives ADS-B another way (§8.7). Where neither radio is fitted
none of this exists: the app offers Remote ID alone, Maps draws no ADS-B
aircraft, the service refuses to start and its tick returns at once.

### 8.5 The aircraft database

Mode S says who an aircraft is (its address), not what it is. Registration and
type come from tar1090-db's export of the Mictronics database
(`aircraft.csv.gz`, ~8 MB, 623,216 rows when measured, sorted by address).
**Nothing is bundled**: the source states no licence to redistribute it, so the
device downloads it from the public URL when its owner asks, online, from
**Settings › Network › Aircraft** -- beside Manufacturers and built the same
way (state, last update, count, size, progress with rate and time left,
Update/Cancel, Delete after a question). The row exists only where
`svc_adsb_available()`: an LR2021, or V1's SX1262.

The download streams: HTTP in 4 KB pieces, a 32 KB inflate window (the chip
ROM's miniz on the device, zlib in the simulator), and `adsb_db`'s builder
writing fixed 48-byte records to a temporary file renamed into place when
complete. 572,397 records (rows with no registration, type or description are
dropped), 27.5 MB on the card. Checked against an independent Python parser of
the same CSV: every record present and 20,000 sampled records identical.
On V1 over Wi-Fi the download took 132 s at 32–86 kB/s of
compressed data and wrote the same 572,397 records and 26,831 KB; which of the
network and the card sets that rate was not measured.

Lookups are a binary search on the card (~20 reads) cached per address.

**Airlines.** The first three letters of an airline callsign are its ICAO
designator (IBE3170 -> IBE). The same Update button then fetches Mictronics'
`operators.json` (readsb-protobuf, GPL-3; 6,310 keys, last changed June 2025)
into `/sdcard/adsb/operators.bin`: fixed 128-byte records (designator,
radiotelephony name, registered name, state) sorted by designator, built by a
streaming JSON parser in `adsb_db.c`. 6,287 airlines; the 23 keys that are not
three letters (special callsigns such as "FIRE LEAD") are skipped. Checked
against Python's JSON parser: every record identical.

Two sources were compared on callsigns actually heard. OpenFlights
(`airlines.dat`) was last changed in 2017 and named HAT "Air Taxi" (France,
inactive) -- HAT3032 was a 737 registered in Malta -- and EVE "Air Evex";
Mictronics has Air Horizont (Malta) and Evelop (Spain). Its registered names
are long ("Compania Operadora De Corto Y Medio Radio Iberia Express"), so the
screen leads with the **radiotelephony name** (IBEREXPRES, SILVER ARROWS)
and shows the registered name and state under it in the detail; 664 airlines
have no radiotelephony name and show the registered one. OpenFlights' shorter
brand names are not mixed in: they are stale.

A callsign is looked up only when it is three letters and a digit: a
registration flown as a callsign ("ECMSS", "N838MH") is not taken for
operator "ECM". tar1090-db's own owner column does not help outside the US:
2,794 of 167,049 non-US rows carry one, none Spanish.

### 8.6 On screen

The icon uses the transmitted emitter category. The list shows model and
registration from the aircraft database when available, with the operator
or registry country as a fallback. It shows
altitude in feet or as a flight level from 18,000 ft. The detail includes
the operator, metric conversions for altitude and speed, and vertical rate
in ft/min and m/s. The map card also shows the operator when known. Three
altitude bands colour the list, radar and map: below 10,000 ft, 10–30,000 ft,
and above 30,000 ft. An emergency squawk (7500/7600/7700) or TC28 emergency
outlines the row in red.

The simulator replays the frames of §8.2 through the same chip path
(`sim/adsb_replay.inc`), so its screenshots show what the air gave. It does
so on its default V1 (an SX1262, which names the radio and offers ADS-B
alone) and with `AETHER_SIM_LORA=lr2021` (all four choices).

### 8.7 On V1's SX1262

The SX1262's datasheet stops at 960 MHz and its GFSK modem cannot follow
Mode S pulses, but the chip has its own CPU, and that CPU reads the RSSI
register far faster than SPI can. [antirez/sx1262-adsb](https://github.com/antirez/sx1262-adsb)
(MIT; Semtech's spectral-scan patch inside it is BSD-3) loads a program into
the radio's RAM that does exactly that. `libraries/sx1262-adsb` vendors it
verbatim (`tools/vendor-sx1262-adsb.sh`). `components/board/board_sx1262_adsb.cpp`
is the seam: their `radio_bus.h` over LILYGO's SX126x HAL on the shared SPI2,
the borrowed radio, and two tasks.

**What the radio does.** Tuned to 1089.8 MHz behind the GFSK path's 1 MHz
filter, the program samples RSSI every 0.75 µs and keeps an 80-sample running
mean. When the mean rises 2.5 dB over the floor it keeps 84 samples before
the crossing and 172 after, and stops. A self-test at every take checks
every byte the program keeps against a writable register instead of RF.

**What the P4 does.** A task on core 1, priority 2 (as the LR2021's receiver),
polls the capture state once a tick. It reads the 256 samples, re-arms, and
queues the capture; it recalibrates the floor every 60 s. Its stack is in
PSRAM: a plain `xTaskCreate` puts it wherever internal memory is free, and
from one boot to the next that was HP RAM or LP RAM. In LP RAM a capture took
1.6 ms to read and 4.8 ms (up to 9 ms) from full to re-armed, leaving the
receiver deaf 22–35 % of the time at 2,700–4,400 captures a minute; in HP RAM
or PSRAM it takes 0.39 ms and 1.06 ms (measured on V1). A decoder task at
the idle priority fits Mode S bits to the filter's measured response
(`models/*.bin`) and accepts a word only through its 24-bit CRC. Past 8
waiting captures only reply-shaped ones are queued, past 16 only long ones:
antirez's admission rule. Each accepted word reaches `svc_adsb` through the
same sink as the LR2021's packets, written as the chips the LR2021 would have
produced (13 chips in, "10" for a 1 and "01" for a 0,
`components/board/sx1262_adsb_chips.h`). `adsb_from_chips()` checks it again,
so one table, one database and one screen serve both radios. The receiver
borrows the radio in the background, gives way to an app exactly as §8.4
says, and on give-back the SX1262 is started again (reset, regulator,
TCXO) before Meshtastic's configuration goes back in, because the program
leaves it in a state the driver did not set.

**Every transfer goes through two DMA buffers of its own** (320 bytes each,
static in internal RAM, cache-line aligned; the DMA-capable heap has too
little left once the shell is up to be asked when the receiver starts). LILYGO's HAL builds each transaction in
arrays on the caller's stack, in PSRAM and not cache-line aligned, so
ESP-IDF would allocate an internal DMA bounce buffer for every transfer. With Traffic open that pool runs dry on V1: the
allocation fails, the self-test fails, and on a read ESP-IDF's error path
panics. Reads are clocked in whole cache lines, which the RX side requires
(the extra bytes only read further registers); writes are sent at their own
length. The receiver logs one line a minute, at each recalibration: the captures,
the filtered ones, how many the P4 decoded and their average and longest
decode time, the valid words and the floor.

**Why the decoder runs at the idle priority.** A capture costs from a few
milliseconds (no preamble) to ~720 ms (several preambles, every model
tried) on the P4, with the 46.5 KB workspace in PSRAM; a minute's average
ranged 11–363 ms. At priority 1 the long ones starved core 1's idle task past
the task watchdog. At the idle priority it only takes cycles nothing else
wants. In quiet minutes it decodes nearly every capture the admission lets
in; in busy ones it falls behind and the admission turns most away. The
decoder is compiled with `-funroll-loops`, which is what antirez's `-O3`
pragma (Xtensa and nRF52 only) adds on a core with no vector unit; `-O3`
itself makes GCC misread their preamble gate as uninitialized. Its static
tables (~17 KB) are linked into PSRAM (`components/board/sx1262_adsb_extram.lf`):
in internal RAM they took from the heap the DMA memory the microSD and the
SPI driver allocate on every transfer, and both failed. The workspace may be
internal only while 64 KB stay free after it, which V1 does not have (39 KB
free with ADS-B on).

**Measured** (V1, AMOLED, external antenna, 1089.8 MHz, indoors at a window,
beside the second V1's LR2021 on the same kind of antenna):

| | SX1262 | LR2021 |
|---|---|---|
| Floor | −94 to −96 dBm | |
| Captures | 500–5,800 a minute | |
| Decoded by the P4 | 160–1,500 a minute, 11–363 ms each on average | |
| Valid words | 0–4 a minute; 7 in 272 s at best, 0 in 3 minutes at worst | 115–466 a minute |

In the feasibility build the long-reply shapes stood a median of 4–6 dB over
the floor (33 of 2,454 at 14 dB or more), while the words the decoder accepts
on antirez's boards sit at a median of 16 dB. The decoder's speed is not
what separates the two radios: in minutes when it decoded nearly every
capture the SX1262 still found 0–2 words. The signal is. The SX1262 is specified to
960 MHz and V1's module is matched and filtered for 868 MHz; at 1090 MHz it
loses the margin the LR2021, which covers the band, keeps. Ordering the
queue by signal strength instead of arrival made it worse (0 words in three
minutes): the strongest captures were not Mode S. **ADS-B on the SX1262 works
but hears very little**; outdoors with a 1090 MHz antenna is unmeasured.

`test/host/run_sx1262_adsb.sh` runs upstream's recordings check against the
vendored decoder (RTL-SDR reference words), then writes each of those words
as LR2021 chips and requires `adsb_from_chips()` to return it at offset 13,
bit for bit.
