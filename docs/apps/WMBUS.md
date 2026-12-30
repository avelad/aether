# wM-Bus

**From the Store** · [Install wM-Bus](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD

**Optional:** Keyboard accessory

**Can pause:** [Meshtastic](MESHTASTIC.md)

The water, heat, gas and electricity meters around you, as they transmit on
868.95 MHz.

![wM-Bus in portrait](../images/apps/wmbus-portrait.png)
![wM-Bus in landscape](../images/apps/wmbus-landscape.png)

## What it does

- Lists every meter: what it measures, who made it, its number and whether it
  can be read.
- Shows its readings and warnings, from the models of nine makers and every
  driver of wmbusmeters.
- Opens the encrypted meters whose key you have.
- Listens with the LoRa radio, the keyboard accessory's, or both at once.

## What each radio receives

Meters send in one of two modes, T1 or C1.

V1 carries an SX1262 or an LR2021, depending on the model. V2 and the AIR carry
an LR2021.

| | CC1101 (keyboard accessory) | LR2021 | SX1262 |
|---|:-:|:-:|:-:|
| **T1 and C1** | Both at once | One, or both in turns of 30 s | Both at once |
| **What pauses** | Nothing | Meshtastic | Meshtastic |

## Good to know

- Keys are written in a file on the card, not on the device.
- Readings are kept only while it is open.
- It only listens.

## How it works

The water, heat, gas and electricity meters around the device, as they send
on 868.95 MHz (wireless M-Bus, EN 13757-4, modes T1 and C1). An external app:
it lives on the microSD, is released apart from Aether (`app-wmbus-v<version>`)
and listens through the app radio API, `os_rf.h` ([RADIO.md](../RADIO.md),
[SDK](../sdk/README.md)). Its sources are `apps/wmbus/`. It only
listens: nothing is ever sent.

## 1. Screens

**Meters.** One row per meter, up to 200: a bar in
the colour of what it measures, what it is and who made it, its number, the
mode of its last frame, how long ago, the signal in dBm and its state:

| State | Meaning |
|---|---|
| Readable | Plain frame, laid out by this app |
| Encrypted | AES, and no key for it in `keys.txt` |
| Key OK | Decrypted with the key from `keys.txt` |
| Wrong key | A key is there for it, and the frame's check fails with it |
| Unknown | Plain, in a layout this app does not read, or a compact frame waiting for its full one |
| Damaged | Every frame so far had a block whose CRC failed: who sent it is known, its readings are not |

Above the list, the radios listening, their modes and the count of meters
("6 of 59 meters" with a filter on), and two chips, on the tabs' row sideways:

- **Filter** opens a sheet with the kinds of meter heard so far, each with how
  many, and the state: all, with readings (Readable or Key OK) or encrypted
  (Encrypted or Wrong key). The two add up. The chip says what is shown
  ("Heat", or "Heat +1" with a state too). It is off each time the app opens:
  it is about the meters around now. With no meter passing, the list says so
  and offers *Show all*.
- **Sort**: as first heard, strongest signal, last heard, kind and maker, or
  number. It is kept in the settings. As first heard, a new meter only adds a
  row at the end; any other order is worked out again every 5 s and not with
  every frame, so that rows do not move under the finger. The rows are filled
  again in place, which keeps the list where it was scrolled to, and a press
  opens the meter that was in the row when the finger came down. Coming back
  from a meter returns to its row.

**A meter.** Its readings (a Techem layout's this period in large type with
what else it sends, §4, or every value with its unit and what it is: the last
period's, a past month's, an OMS record's storage number, its maximum or
minimum), the meter's own status flags where its layout has them, or what is in the way of reading them; then the message
counter of its encryption layer, the last signal and LQI, how many frames and
how many with a bad CRC, the interval between frames, when it was last heard,
the layers the frame carries (ELL, AFL with its MAC, TPL with its CI) and the
whole last frame in hexadecimal. A meter behind a radio converter is named by
its own address, with the converter's beside it. Back returns to the list.

A frame whose first block fails its CRC is noise: its address cannot be
trusted, so it shows under Frames and lists no meter. A frame with a later
block bad names its meter, and keeps the meter's last good reading. Copies of
one transmission that two radios hear, or that arrive within a second, count
as one frame, with the strongest copy's signal; it counts as bad only if no
copy passed every CRC.

**Frames.** The last 40 frames, newest first: mode, manufacturer and number,
length, signal, whether every block passed its CRC, and the first 40 bytes.

**Keys.** Which radios listen and their options (§2), the keys read from the
card and how to add one.

## 2. Radios

| Board | Listens with | Mode |
|---|---|---|
| Keyboard attached (V1, V2) | The CC1101 | T1 and C1 together; Meshtastic carries on |
| Keyboard attached, *Also listen with* on | The CC1101 and the LoRa chip, at once | The LoRa chip pauses Meshtastic |
| V1 with an SX1262 | The SX1262 | T1 and C1 together; Meshtastic pauses |
| V1 with an LR2021, V2, AIR | The LR2021's modem | C1, T1, or both in turns of 30 s |

The LR2021's wM-Bus modem hears one mode at a time, and on the SX1262 and
the CC1101 the firmware decodes both from one packet receiver
([RADIO.md](../RADIO.md)). A meter heard on two radios is one row. While a
session is open the app holds its chip (`os_chip_claim`), which is what pauses
Meshtastic on the LoRa chip and lets it go on close. Pulling the keyboard
stops the CC1101's session; the app plans its radios again two seconds later,
and again when the keyboard comes back.

## 3. Measured

On V1, with the meters of a block of flats 20 to 30 m away through walls, ten
minutes on both boards at once:

| Board | Radios | What it heard |
|---|---|---|
| SX1262 + keyboard | CC1101 and SX1262 at once, T1 and C1 | 77 meters. Techem Compact V heat meters and Sappel Izar water meters (T1) Readable; Hydrometer water and hot-water meters behind Techem radio converters (C1, mode 7, ELL + AFL with its MAC + TPL) Encrypted |
| LR2021, TFT panel | The LR2021's modem, C1 and T1 in turns | 76 meters: the same Compact V and Izar meters Readable. Frames at -93 to -105 dBm often have a bad block, and a meter shows as Damaged until a clean one comes |

All 1028 clean frames of the two readable kinds, from 16 Compact V and 63
Izar meters, give the values of a decoder written apart from this one after
wmbusmeters' `compact5` and `izar`. For the Compact V those are the values
the board worked out; the Izar frames the board received were taken apart
again by the same code on a computer. The values have not been compared with
a meter's own display.

## 4. What it reads

The frame from its C field, as `os_rf` hands it over: link layer (manufacturer
and number), the extended link layer (CI 8C–8F, with its AES-CTR), the
authentication and fragmentation layer (CI 90: message counter and CMAC) and
the transport layer (CI 72 long, 7A short, 78 none, and 73, 7B, 79 for the
same of a compact frame).

- **AES mode 5** (CBC, IV from the address and access number) and **mode 7**
  (CBC with a zero IV, keys derived by CMAC from the message counter, KDF 1,
  and the frame's CMAC checked) open with a key; the ELL's AES-CTR is checked
  by its payload CRC. A key is right when the data opens to `2F 2F` and, in
  mode 7, the MAC matches.
- **OMS records** (EN 13757-3), read by `apps/wmbus/src/wm_records.c`:
  energy, volume, mass, power, flow, the four temperatures, pressure, heat
  cost allocator units, dates and date-times, voltage, current, frequency,
  humidity, reactive and apparent energy and power, power factor, counters
  and durations. What a record's codes say of its value goes in its name:
  maximum or minimum, exported or reverse flow, net, average, cooling,
  resettable or partial, base conditions, the phase, the tariff and the
  subunit. An earlier value shows with the date the frame gives for its
  storage number, or with that number when it gives none. Compact profiles
  (annex F) are laid out one value a line, each under its own date. A record walk
  that runs off the end of the data, meets an impossible length or a
  request's "no data" field is a manufacturer's own layout, and then no value
  is shown rather than numbers that only look like readings; a meter known by
  its model keeps the values before that point.
- **Compact frames** (CI 73, 79, 7B; Kamstrup's, Engelmann's and others'),
  which carry the values without the headers that say what each is, only the
  headers' signature. The app puts the headers back
  (`apps/wmbus/src/wm_compact.c`): from the 20 sets wmbusmeters' drivers list
  (`wm_formats.inc`, generated with the tables below), or from the full
  frames heard since the app was started, the last 32 kinds. The full frame's
  CRC, which the compact one carries, has to match, so a wrong set shows
  nothing. Until its full frame comes, a meter says it waits for one; a meter
  with a reading keeps it.
- **The meters wmbusmeters knows that send OMS records**: 110 of its drivers.
  `tools/gen-wmbus-drivers.py` writes `apps/wmbus/src/wm_drivers.inc` from
  their sources: which manufacturer, version and type each model has, the
  names of its status flags, and what its non-standard records hold. A meter
  with no driver there shows its standard records and the transport layer's
  standard status.
- **Diehl's scrambled OMS frames** (CI 7A, security mode 16 or more) open with
  the maker's two keys, which the app carries, or the meter's in `keys.txt`;
  a sum over the data tells whether the key was right. Mode 5 frames of
  Diehl meters are tried with the maker's AES key when `keys.txt` has none.
- **Techem's own layouts** (CI A0–B7), recognised by manufacturer, version
  and type as wmbusmeters' drivers of the same name detect them:

  | Model | wmbusmeters driver | Shows |
  |---|---|---|
  | Compact V heat meter | `compact5` | kWh this period, last period and their total |
  | Vario 4.5.1 heat meter | `vario451` | The same, sent in 1/1000 GJ |
  | FHKV data III heat cost allocator | `fhkvdataiii` | Units this period and last, the last period's end, the current value's date, room and radiator temperature |
  | MK Radio 3 water meter | `mkradio3` | m³ this period, last period and their total, and the two dates |
  | MK Radio 4 water meter | `mkradio4` | m³ this period, last period and their total |
  | MK Radio 3a water meter | `mkradio3a` | The meter's total m³ and its date |
  | TSD2 smoke detector | `tsd2` | No alarm, smoke or defect (any other status byte in hexadecimal), and the last period's end |

  Techem's meters that send OMS records are read like any other and named
  by their model: FHKV data IV, Vario 4.1.1, Vario 4.5.1 MID and the MK
  Radio 4a behind a Techem converter.

- **Other manufacturers' own layouts**, detected and read the same way
  (`apps/wmbus/src/wm_layout.c`):

  | Meter | wmbusmeters driver | Shows besides the current reading |
  |---|---|---|
  | Apator AT-WMBUS-08, AT-WMBUS-17-2 | `apator08`, `apator172` | — |
  | Apator AT-WMBUS-16-2 | `apator162` | The last period and up to twelve months before it, date and time, days in service |
  | Apator E-ITN 30, E-ITN 40 | `apatoreitn`, `apatoreitn40` | The last period, temperatures, the season's start; on the 40, fifteen months and three years |
  | Apator NA-1 | `apatorna1` | The last stored volume, both dates |
  | BFW 240 Radio | `bfw240radio` | The last period and eighteen months |
  | BMETERS Hydroclima | `hydroclimav2`, `hydroclimav34` | Stored units, room and radiator temperature |
  | BMETERS Hydrodigit | `hydrodigit` | Battery voltage, twelve months, reverse flow, leak and tampering dates |
  | BMETERS RFM-TX1 | `rfmtx1` | Date and time |
  | Diehl Izar (Hydrometer, Sappel) | `izarv2` | The last period, battery years, how often it sends |
  | GWF water meters | `gwfwater` | The last period, battery years |
  | Landis+Gyr Qheat 5.5 US | `qheat_55_us` | Its OMS records |
  | Qundis Q caloric, Q heat, Q water | `qcaloric`, `qheatv2`, `qwaterv2` | The last period and the last month, from OMS records or the walk-by data set |
  | Techem FM Radio 4 | `fmradio4` | The last period, both dates |
  | Zenner Minomess, Zenner 0B | `minomess`, `zenner0b` | The last period |

  Status flags show under the names wmbusmeters gives them (`LEAKAGE`,
  `BATTERY_LOW`, …), so a reading here can be compared with one from it, or as
  *No warnings*. The Izar and the NA-1 are scrambled with factory keys the app
  carries; a meter with its own opens with `keys.txt`. A Qundis walk-by data
  set can be AES-encrypted by itself inside a plain frame: without its key
  the meter shows as Encrypted. An AT-WMBUS-16-2 frame with a field the app
  does not know shows no value, since the ones after it cannot be placed.

The crypto, the layers and the readings are host-tested
(`test/host/test_wmbus.c`): AES against FIPS-197 and SP 800-38A, CMAC against
RFC 4493, and the frames against the readings wmbusmeters publishes for its
test telegrams (iPERL, Diehl, EV200, Aerius, Emerlin, every Techem model
above, all 139 radio telegrams of the other layouts' drivers and 288 of the OMS
drivers', 18 of them compact, with their status flags, an Apator in mode 5, a Diehl mode 7 with its CMAC, a Kamstrup under
ELL CTR).

## 5. Keys

A meter's AES key comes from whoever supplies the meter. The app reads them
from `/sdcard/appdata/wmbus/keys.txt`, which the device page's Files tab can
edit ([FILE-SERVICE.md](../FILE-SERVICE.md)): one line per meter, its number
as printed (8 digits), its key as 32 hexadecimal digits and an optional name;
`#` starts a comment.

```
# number   key                              name
12345678   00112233445566778899AABBCCDDEEFF Kitchen water
```

A frame is matched by the meter's own number (the transport layer's, when a
radio converter carries it), then by the link layer's. *Read keys again*
reloads the file and opens every meter's last frame with it.

## 6. What it does not do

- Type a key on the device: the app API has no system keyboard.
- Log readings to the card: the app API has no wall clock to stamp them with.
- Read a Diehl alarm frame (CI 71): it is shown as a frame, with its state.
- Open security modes other than 5 and 7 and Diehl's (the DES modes 2 and 3
  among them).
- Show what wmbusmeters computes from other values (an EM24's apparent
  energy), or settings, firmware versions and serial numbers.
- Show everything a layout carries: MK Radio 3a's twelve months, the monthly
  differences of Q heat and Q water, and the NA-1's frame and historic flags
  are left out.
- Hear S, N or the other wM-Bus modes, or decode format B from a real meter
  (format B is decoded, not yet received from one).
- Send anything, ever.

## 7. Settings and data

`/sdcard/appdata/wmbus/settings`: a version byte, the LR2021's mode, the
*Also listen with* switch and the list's order. `keys.txt` beside it. Nothing
else is written; the meters and frames are kept only while the app is open.
