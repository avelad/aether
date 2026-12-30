# Sensors

**From the Store** · [Install Sensors](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD

**Optional:** Keyboard accessory

**Can pause:** [Meshtastic](MESHTASTIC.md)

The weather stations and tyre pressure sensors around you, in the bands they
use: 315, 433.92, 868.3 and 915 MHz.

![Sensors in portrait](../images/apps/sensors-portrait.png)
![Sensors in landscape](../images/apps/sensors-landscape.png)

## What it does

- Lists every sensor heard with its temperature, humidity or pressure, and a
  low battery.
- Shows the lowest and highest value and a line of every transmission.
- Names a sensor and pins it, so it is there next time.
- Listens with every radio of the board at once, each on its own band.
- Saves a signal it does not know as a Flipper `.sub` file.

## What each radio receives

V1 carries an SX1262 or an LR2021, depending on the model. V2 and the AIR carry
an LR2021.

| | CC1101 (keyboard accessory) | LR2021 | SX1262 |
|---|:-:|:-:|:-:|
| **OOK**: most weather stations, some tyres | ✅ | ✅ | ✅ |
| **FSK**: most tyre sensors | ✅ | ✅ | Not possible |
| **What pauses** | Nothing | Meshtastic | Meshtastic |

This app needs the raw pulses. The SX1262 has no way to give them in FSK: it only hands over
packets whose format is known beforehand, and its signal level is read about
every 83 µs, while a tyre sensor's pulses last about 50.

With the keyboard accessory attached, both radios can listen at once, each on
its own band.

## Good to know

- Values are kept only while it is open.
- It only listens.

## How it works

Weather stations and tyre pressure sensors around the device, as they send on
315, 433.92, 868.3 and 915 MHz. An external app: it lives on the microSD, is
released apart from Aether (`app-sensors-v<version>`) and listens through the
app radio API, `os_rf.h` PULSES ([RADIO.md](../RADIO.md) §6); it needs app API
1.4, for the name field. Its sources are
`apps/sensors/`. It only listens: nothing is ever sent.

## 1. Screens

**Sensors.** One row per sensor: pinned ones first, then in the order they
were first heard, so the list does not move under the finger. A blue bar for a
station, an amber one for a tyre; what it is, its protocol and channel; its
number, the band of its last transmission and how long ago; on the right its
temperature and humidity (a station) or pressure and temperature (a tyre), or
*Low battery*. Above the list, the radios listening and the count of sensors.

**A sensor.** Its main value in large type (a station's temperature; a tyre's
pressure and temperature), the lowest and highest since the app opened with a
line of every transmission, then humidity, battery, a pressed button, the
signal in dBm and when it was last heard; its name, typed on the touch
keyboard or the keyboard accessory; and Pin. A named sensor is listed by its
name, with what it is beneath, and is pinned so the name is there next time.
A pinned sensor is listed the next time the app opens, before it is heard.
Back returns to the list.

**Signals.** Every burst the radios caught, newest first, decoded or not: a
decoded one names its protocol, its bit count and the bits in hexadecimal; one
nothing decoded shows its run count and its two commonest pulse lengths, and
*Save .sub* writes it as a Flipper RAW file, `burst_<kHz>_<s>.sub`, to
`/sdcard/appdata/sensors/`.
The last six undecoded bursts are kept for that.

**Options.** One card per radio of the board that gives level runs: its band
(315, 433.92, 868.3, 915, *Alternate*, or *Off* when the board has more than
one), and on the CC1101 and the LR2021 its modulation (OOK, FSK, *Alternate*). Each radio
listens on its own band at once. *Alternate* spends 10 s on each value:
433.92 and 868.3 MHz for the band, OOK and FSK for the modulation, and a
sensor that sends while the other is heard is missed until it repeats.

## 2. Radios

| Radio | Modulation | Notes |
|---|---|---|
| CC1101 (keyboard) | OOK, FSK | Meshtastic carries on |
| LR2021 | OOK, FSK | In OOK, `pulse_min_us` 100 against its slicer's chatter (RADIO §6). Six tyre sensors read down to −100 dBm in FSK (SUBGHZ §8.6). Pauses Meshtastic |
| SX1262 (V1) | OOK | Runs in steps of about 83 µs. Pauses Meshtastic |

With nothing chosen, the CC1101 listens on 433.92 MHz OOK when the keyboard
is attached and the LoRa chip stays off; without the keyboard the LoRa chip
listens on *Alternate*. A burst ends after 25 ms of quiet, so a frame's
repeats arrive together. FSK sessions ask for a 40 kHz deviation.

## 3. Decoders

Two families of GPL-3 decoders from the Flipper Zero, vendored verbatim and
re-fetched by `tools/vendor-flipper-sensors.sh`:

- **Weather Station** (`libraries/flipper-weather-station`, Flipper's
  good-faps): 26 OOK protocols on Flipper's sub-GHz blocks — Acurite 592TXR,
  5n1, 606TX, 609TXC, 986, Ambient Weather, Auriol AHFL and HG06061,
  BL999, Bresser 3CH, EMOS E601x, GT-WT02, GT-WT03, inFactory-TH, Kedsum-TH,
  LaCrosse TX and TX141THBv2, Nexus-TH, Oregon v1, v2 and v3, Solight TE44,
  ThermoPro TX4, TX8300, Vauno EN8822C and Wendox W6726. Each decodes through
  its own feed and says what it read through its own `serialize()`.
- **TPMS Reader** (`libraries/flipper-tpms`, wosk's, from all-the-plugins):
  an engine that slices runs into chips, finds the sync words and hands the
  bits to 38 protocols, 25 FSK and 13 OOK (Schrader, Toyota/PMV-107J, Ford,
  Renault, Citroen/PSA, Jeep/FCA, Hyundai, Kia, Honda, Nissan, BMW, Mercedes,
  Porsche, Abarth/VDO, GM, Jansite, Steelmate, TyreGuard, SmarTire and
  others).

`apps/sensors/src/sn_decode.c` feeds every run to every Weather Station
decoder (OOK sessions only) and to the TPMS engine, and turns what they read
into one reading: protocol, number, channel, temperature, humidity, pressure,
battery and button. The seam around them (`furi.h`, `furi_hal.h`,
`lib/subghz/…`, `lib/flipper_format/…` under `apps/sensors/src/`) gives them
the names they call; a FlipperFormat is the keys a decoder wrote, in memory.
The `sn_vendor_*.c` files compile the vendored sources as they are, with
Flipper's zeroing `malloc`.

Two things the seam does that the decoders need:

- **The silence after a burst.** Many decoders close a frame only on a quiet
  longer than the gap between its repeats (inFactory: 15 ms), which a burst
  does not hold: `sn_decode_end()` feeds at least 100 ms of it.
- **The Acurite 606TX's battery.** It sends 1 for a good battery; upstream
  reads the bit as *low*. The seam turns it over.

A transmission repeats its frame several times; within 2 s the readings of one
sensor count as one transmission.

## 4. Tested

`test/host/test_sensors.c` feeds real transmissions recorded by the rtl_433
project (`rtl_433_tests`) to `sn_decode` and checks each against the values
rtl_433, an independent decoder, reads from the same recording: temperature,
humidity, pressure, battery and sensor number. 33 vectors, one per model:
`test/host/generate_sensors_vectors.py` picks them from a checkout of
`rtl_433_tests` and writes `test/host/sensors_vectors.inc`.

Over every recording of `rtl_433_tests` for these sensors, models that some
decoder claims and that it reads in none:

| Model | Why |
|---|---|
| Vauno EN8822C | Its gaps are 4100 and 9000 µs; the decoder takes 3880 ± 150 and 7760 ± 150 |
| Steelmate, most Jansite | Not read by the TPMS engine from these recordings |
| LaCrosse TX141 variants, Auriol AFW2A1 / HG02832, Oregon SL109H, WGR800 | No decoder for them |

Readings where two decoders disagree with rtl_433: Jeep/FCA's pressure is
twice rtl_433's Citroen reading of the same frames and Nissan's is about 10 %
lower; rtl_433 has no decoder of its own for either. ThermoPro TX4's battery
bit is read one way by rtl_433's Prologue decoder and the other by its TX2
decoder, so neither settles it.

## 5. Measured

On both V1 boards, with the app installed from the card on firmware with
`pulses`: the keyboard's CC1101 sent, from the Sub-GHz app, the rtl_433
recording of an Auriol LD3091 (Nexus-TH) as a RAW `.sub` at 433.92 MHz, and
the LR2021 board listed it with rtl_433's reading of the same recording,
24.4 °C and 53 %, both with `pulse_min_us` 200 and 100. A name with an accent,
typed on the touch keyboard, was listed and kept when the app opened again.

The LR2021's minimum run in OOK is 100 µs, not RADIO §6's 200, because of the tyres: a
minimum run merges every shorter run into the one before it, and over the
host vectors 200 µs loses the OOK Schrader, Schrader EG53MA4 and SMD3MA4,
GM aftermarket and TyreGuard 400 sensors, 100 µs only TyreGuard 400. The
weather stations decode at either. In FSK there is none: a tyre sensor's half
bit is 50 µs, and with 100 µs none of the six in SUBGHZ §8.6 is read reliably.

## 6. What it does not do

- Log readings over time or across sessions: there is no wall clock in the API.
- Receive FSK on the SX1262, which cannot give raw FSK.
- Send anything.

## 7. Settings and data

In `/sdcard/appdata/sensors/`: `settings` (each radio's band and modulation),
`pinned.txt` (one pinned sensor a line: kind, protocol, number, whether it has
one, channel, name) and `burst_*.sub` (the saved bursts).
