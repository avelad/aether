# APRS

**From the Store** · [Install APRS](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD

**Optional:** GPS

**Pauses:** [Meshtastic](MESHTASTIC.md)

The amateur radio stations, weather stations and voice repeaters that LoRa-APRS
announces around you.

![APRS in portrait](../images/apps/aprs-portrait.png)
![APRS in landscape](../images/apps/aprs-landscape.png)

## What it does

- Lists every station with what it is, its distance, direction and signal.
- Lists the voice repeaters with their frequencies, mode and tone.
- Puts them on [Maps](MAPS.md), and goes from a point to its station and back.
- Keeps what it heard for 30 days, or until you delete it.
- Listens on the channel of Europe, Poland or the United Kingdom.

## Good to know

- It never sends, by radio or to the internet.
- It only knows the repeaters somebody announces, and does not check them.
- It does not listen while closed.
- An external antenna by a window makes the difference.

## How it works

The amateur radio stations, weather stations and voice repeaters that
LoRa-APRS announces around the board: what each one is, how far and in which
direction, and whose signal brought it. An external app: it lives on the
microSD, is released apart from Aether (`app-aprs-v<version>`) and listens
through the app radio API, `os_rf.h` LORA ([RADIO.md](../RADIO.md) §7,
[SDK](../sdk/README.md)). Its sources are `apps/aprs/`. It only
listens: it sends nothing, neither by radio nor to the internet.

## 1. What there is to hear

Stations send a short text, a beacon, with their callsign, their position and
a comment; most do every 10 to 30 minutes, so the first can take a while. Each
country has its channel, and *Settings* chooses it:

| Channel | Frequency | Spreading factor |
|---|---|---|
| Europe (the default) | 433.775 MHz | SF12 |
| Poland | 434.855 MHz | SF9 |
| United Kingdom | 439.9125 MHz | SF12 |

All at 125 kHz, with the private sync word (0x12) and normal polarity.

Three words that the screens keep apart:

- The **author** wrote the beacon.
- A **digipeater** is an APRS station that sends again what it hears, so that
  it goes further. The signal, its strength included, is then the
  digipeater's, not the author's.
- A **repeater** is a voice repeater, for talking with a hand-held. APRS only
  announces it: its frequency and how to use it.

## 2. Screens

**Stations.** One row per station or object: what it is, how far and in which
direction, how long ago, its signal, and either *Direct* or the digipeater it
came through. Four chips, on the tabs' row sideways: *Settings*; a filter
(mobile, fixed, digipeaters, weather, repeaters, objects; and only those heard
directly); the order (last heard, nearest, strongest, most beacons, name); and
*Map*. The order is kept; the filter is off each time the app opens. The order
is worked out again every 5 s, so that rows do not move under the finger.

**Repeaters.** The voice repeaters somebody announces, nearest first: the
frequency, the mode, the distance and the shift. One opened says where to
listen, where to transmit, the mode, the tone and the range announced, and who
announces it. What the announcement does not carry shows as *Not given*. There
is no list of repeaters built in: one nobody announces does not show, and what
is announced is not checked.

**A station.** Its comment and status, an arrow and the distance from here,
coordinates, speed, heading and altitude, weather, **how it arrived** (the
author, the digipeater if there was one, and the signal here), when it was
first heard, how many beacons, the interval between them and its battery.

**Packets.** The last 40 of this session as they were sent, newest first. What
is not APRS says so.

**On Maps.** Everything with a position is a layer of Maps
([EXTERNAL-APPS.md](EXTERNAL-APPS.md) §12), with a symbol by kind. A point's
card leads back to the station here, and Back from there to the point.

Distances and arrows need the board's own position (`"uses": ["gps"]`): with
the location off they are left out and the app says how to turn it on. The
arrow is relative to north, not to how the board is held.

## 3. What a packet says

`aprs_packet.c` reads the text after the LoRa header `<\xFF\x01`: positions in
plain text, compressed and Mic-E, with blurred digits and the extra ones of
`!DAO!`; objects and items; status; weather; and what one station forwards for
another (`}`), which is listed under its own author. Messages, telemetry and
the rest show only in *Packets*.

A **repeater** is a station or an object with a repeater's symbol and a
frequency, or an object that gives a shift or is named after its frequency.
Both ways of writing them are read: the format of
[aprs.org/info/freqspec.txt](http://www.aprs.org/info/freqspec.txt)
(`145.600MHz T088 -060 R40k`) and the free text D-Star gateways send
(`438.20000MHz -7.6000MHz`). A car that says where it listens is not one.

The relay is the last callsign in the path marked as used. Digipeaters that
do not sign what they repeat cannot be told apart, and such a beacon looks
direct.

## 4. What is kept

Up to 400 stations and repeaters stay in `/sdcard/appdata/aprs/stations`: one
opens the app and sees what was around before, with its age. The first one
heard is written at once, the rest every two minutes and on close, so a flat
battery loses two minutes at most. Each write replaces the file whole, and a
damaged one is refused by its CRC.

- What is not heard for 30 days goes, and so does an object announced as gone.
- With the list full, the one heard longest ago gives its place.
- With no clock set, what is heard is dated once it is; what never was says
  *date unknown*.
- Without a card the app still listens, says that nothing is being saved and
  tries again every 5 s.
- *Settings* shows how many there are and deletes them, from Maps too, after
  asking. *Packets* are never written.

The same beacon again within 30 s, straight and through digipeaters, counts
once, and the author's own signal is the one that is kept.

## 5. The radio

The app takes the board's LoRa chip while it is open (`os_chip_claim`), which
pauses Meshtastic, and gives it back on close. If another job holds the chip
it tries again every two seconds.

## 6. Measured

On V1 boards indoors, each with an external antenna, on 433.775 MHz at the
same time:

| What | LR2021 | SX1262 |
|---|---|---|
| Heard in six minutes | 4: a station straight, and a weather station, an object and a D-Star repeater through it | 3 of the same, all but the repeater |
| Signal | −120 to −122 dBm, SNR −13 dB | −125 to −126 dBm, SNR −9 dB |
| Opening Maps on a station | 0.3 s | 0.3 s |
| After restarting the board | the four, with their ages | the three, with their ages |
| Internal heap while open | 0.9 KB less, 0.7 KB after closing with Maps opened too | 0.9 to 1.5 KB less |
| After closing | Meshtastic has the chip back | Meshtastic has the chip back |

With no satellites indoors, the distances were only seen in the simulator.

Saving takes 1 to 3 KB of internal DMA memory for an instant. The radio does
not depend on what is left: its transfers have a reserve of their own
([ENGINEERING-NOTES.md](../ENGINEERING-NOTES.md)).

## 7. Tests

- `test/host/test_aprs.c`: the decoder against the packets and values of the
  tests of Ham::APRS::FAP, the parser behind aprs.fi, and the examples of the
  frequency format; packets cut short and damaged, under the sanitizers; and
  the store: repeats, intervals, order of leaving, dates, expiry, and files
  cut short or changed.
- `test/host/run_appload_ui.py` (`--aprs` runs its steps alone): the app as
  built for the card, on the simulated LR2021 and the packets of
  `sim/radio_sim.c`: every screen, Maps and back, the filters, the card taken
  out while it listens, and what is left after a restart.
- No capture is in the repository: callsigns and positions belong to people.
  Those in the tests and the simulator are made up (`N0CALL`).
