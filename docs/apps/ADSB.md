# ADS-B: 1090 MHz on the LR2021

> **Reasoning, not status.** What is built and verified lives in
> [ROADMAP.md](../ROADMAP.md) (K, "ADS-B on the LR2021"). The app's entry and its
> on-screen limits are in [README.md](README.md#ads-b).

The LR2021 SKU of the T-Display-P4 receives aircraft on 1090 MHz with no SDR
dongle. 1090 MHz is outside both of the chip's datasheet bands, its raw I/Q is
far too slow for Mode S, and it still works, through a part of the chip nobody
pointed at aircraft: the OOK packet engine. This document says how, what was
measured, and why the software is shaped the way it is.

Sources: `components/adsb` (decoder, table, database format, pure C),
`components/board/board_lora_adsb.cpp` (the receiver), `components/svc_adsb`
(the service and the database download), `components/app_adsb` (the app), and
the ADS-B layer in `components/app_maps`.

---

## 1. Why not the I/Q stream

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

## 2. The OOK engine, measured (V1 5C84308131, Madrid)

At 2 Mchip/s a Mode S bit is two OOK chips: "10" is a 1, "01" a 0. The preamble
(pulses at 0, 1, 3.5 and 4.5 µs) is the 16-chip pattern `1010000101000000` =
`0xA140`, which the engine's preamble detector accepts as its pattern. So:

| Setting | Value | Why |
|---|---|---|
| Path, frequency | LF, 1090 MHz | the LF input reaches past 960 MHz (§1) |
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

## 3. The decoder

`adsb.c` is pure C and host-tested (`test/host/test_adsb.c`) against
known-answer vectors from pyModeS's test suite and "The 1090 MHz Riddle", and
against frames and noise the LR2021 received in §2.

- **Accepting a frame.** DF11/17/18 must come out of the CRC as zero (DF11 as an
  interrogator code). DF0/4/5/16/20/21 carry the address in their parity, so any
  56 bits of noise "come from" some aircraft: they are accepted only for an
  address already heard in a self-checking frame, and never create an aircraft.
- **Ambiguous bits.** A bit whose two chips agree ("11", "00") is tried both
  ways, up to two per frame.
- **Positions.** The first fix needs an even and an odd frame within 10 s (the
  global CPR decode) or the receiver's own GNSS position (local decode, valid to
  180 NM). After that each frame decodes against the aircraft's last position.
  A position must be reachable from the previous one at 400 m/s plus 2 km, and a
  global decode more than 333 km from the receiver is refused: a single wrong
  latitude bit moves an aircraft a hundred kilometres and the CRC was not asked
  about it.
- **Not read:** DF18 TIS-B/ADS-R (CF > 1), Comm-B contents (BDS registers in
  DF20/21 beyond the address and altitude), metric altitudes (M bit).

## 4. Why a service, and why session-only

The receiver lives in `svc_adsb`, not in the app, for the reason Remote ID's
does: "View on map" opens Maps, and opening an app closes the previous one. A
receiver owned by the app would stop the moment you asked to see an aircraft.
A once-a-second OS tick folds frames into the table while neither app is open.

The antenna is not chosen here: Settings › Antennas (V1) holds the LoRa
radio's switch for every app that uses it. It borrows the LR2021 from
Meshtastic (`board_lora_lend`), so the mesh is deaf and silent while it runs;
the app says so, and so does the status bar (UI-DESIGN §4). **It is off at
every boot**: a setting that survived a reboot would silence Meshtastic on a
device whose owner had forgotten why. It is switched on from the app's button,
the control centre's ADS-B tile or the switch inside Settings › Connections ›
ADS-B. The Settings list shows whether the receiver is enabled for the session.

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

Where there is no LR2021 none of this exists: the app's tile is absent
(`.present`), Maps offers no ADS-B layer, the service refuses to start and its
tick returns at once.

## 5. The aircraft database

Mode S says who an aircraft is (its address), not what it is. Registration and
type come from tar1090-db's export of the Mictronics database
(`aircraft.csv.gz`, ~8 MB, 623,216 rows when measured, sorted by address).
**Nothing is bundled**: the source states no licence to redistribute it, so the
device downloads it from the public URL when its owner asks, online, from
**Settings › Network › Aircraft** -- beside Manufacturers and built the same
way (state, last update, count, size, progress with rate and time left,
Update/Cancel, Delete with a second tap). The row exists only where
`svc_adsb_available()`, i.e. an LR2021.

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

## 6. On screen

List, radar and detail ([README](README.md#ads-b)); the airline, when the
callsign names one, in the list, the detail and the map card. Altitude in feet -- what
the aircraft reports -- with metres beside it; flight levels from 18,000 ft;
speed in knots and km/h; vertical rate in ft/min and m/s. Three altitude bands
colour the list, the radar and the map alike: below 10,000 ft, 10–30,000 ft,
above. An emergency squawk (7500/7600/7700) or TC28 emergency outlines the
row in red.

The simulator replays the frames of §2 through the same chip path
(`sim/adsb_replay.inc`), so its screenshots show what the air gave. Use
`AETHER_SIM_LORA=lr2021`.
