# Espectro

**Included with Aether**

**Optional:** Keyboard accessory

**Can pause:** [Meshtastic](MESHTASTIC.md) · Bluetooth · Remote ID

Shows what is using the air, in bars or as a waterfall.

![Espectro in portrait](../images/apps/espectro-portrait.png)
![Espectro in landscape](../images/apps/espectro-landscape.png)

## What it does

- Shows how busy each 2.4 GHz channel is, with the Wi-Fi networks and Bluetooth
  channels marked over it.
- Measures power in the 315, 433, 868 and 915 MHz bands, and in wide panoramas.
- Zooms in on one signal, on the boards with an LR2021.
- Marks the peak, and lets you choose range, speed and colour scale.

## What each board can measure

The bands offered depend on the radios it finds, and change when you attach or
remove the keyboard accessory.

| Band | V1, SX1262 | V1, LR2021 | V2 and AIR | With the keyboard |
|---|---|---|---|---|
| **315, 433, 868 and 915 MHz** | SX1262 | LR2021 | LR2021 | CC1101 |
| **Panorama** | 100–1100 MHz | 87.5–1500 MHz | 87.5–1500 MHz | Adds 281–962 MHz |
| **1.5–2.74 GHz** | — | LR2021 | LR2021 | No change |
| **1.85–2.7 GHz** | ESP32-C6 | ESP32-C6 | ESP32-C5, from 2.095 GHz | No change |
| **5 GHz**, power | — | — | ESP32-C5 | No change |
| **2.4 GHz**, how busy | — | LR2021 | LR2021 | nRF24 |
| **2.4 GHz**, power | — | LR2021 | LR2021 | No change |
| **Zoom** into one signal | SX1262 | LR2021 | LR2021 | No change |

The 5 GHz view covers the Wi-Fi channels, 5150–5895 MHz, or everything the
receiver hears there, 4720–6200 MHz.

Each of the first four covers its own stretch: 281–320, 433.05–434.78, 863–870
and 902–928 MHz. The keyboard's panorama comes in three pieces, because its radio
does not cover 361–378 or 481–749 MHz.

The AIR takes no keyboard accessory. V2 and the AIR have not been tried on
real hardware yet.

### What each radio measures

| Radio | Where it is | What it shows | What pauses |
|---|---|---|---|
| **SX1262** | V1, by model | Power, in dBm | Meshtastic |
| **LR2021** | V1, by model; V2; AIR | Power, in dBm; at 2.4 GHz also how often each channel is busy | Meshtastic |
| **CC1101** | Keyboard accessory | Power, in dBm | Nothing |
| **nRF24** | Keyboard accessory | How often each channel is busy, not how strong | Nothing |
| **ESP32-C6, ESP32-C5** | V1; V2 and AIR | Relative level, not dBm | Bluetooth and Remote ID. Wi-Fi has to be off |

The SX1262's panorama steps 2.5 MHz and hears about a fifth of it, so a narrow
signal between two steps does not show.

## Good to know

- It shows signals, but does not decode them.
- The screen says which radio is in use.

## How it works

The keyboard accessory carries an nRF24L01+ beside the CC1101 and the ST25R3916.
The nRF24 is a 2.4 GHz transceiver, not a spectrum analyser, and the difference
is the whole design of §1–5. The CC1101 can say how strong a signal is, and §7
is what changes when it can. §8 is the LR2021 — Meshtastic's LoRa chip on the
V1 TFT SKU and on V2 — which can say it too, with no accessory at all, and
which also draws the nRF24's occupancy view from its own readings (§8.5); V1's
SX1262 sweeps 100–1100 MHz and the sub-GHz bands the same way (§8.6). §9 is
the zoom: a ±125 kHz window the LR2021 transforms itself, and the P4 for the SX1262. §10 is the
co-processor's own receiver: bursts of raw baseband from V1's C6 or the C5 of the others, turned into a
1850–2700 MHz sweep on the P4.

---

## 1. One bit is all the hardware has

The nRF24's **RPD** register (`0x09`, bit 0) answers exactly one question about
the channel it is tuned to: *is there more than −64 dBm here?* There is no
magnitude, no floor below the threshold, and no way to ask a second question.

Three consequences, and every screen in the app follows from them:

- **There is no dBm axis, and there never can be.** What the app draws is
  **occupancy**: of the sweeps in the window, how many found something. The
  footnote on the options sheet says so in the user's own language, because a
  spectrum display that is not showing power has to admit it.
- **A single sweep is one bit per channel.** So the waterfall cannot colour a
  row from one sweep — it would be black or white — and rows aggregate.
- **Nothing quiet is visible.** A laptop associated at −70 dBm is below the
  threshold and simply is not there. The app can prove presence, never absence.

## 2. The numbers

Measured on V1: 926 one-second passes, keyboard attached,
ordinary flat:

```
  6.5% |               #
  5.7% |         #######
  4.9% |        #########
  3.2% | ###   ############
  1.6% | ###################     ###        #####      ####
  0.8% |####################  ########  #   ####################
       +--------------------------------------------------------
        0    5   10   15   20   25   30  ...  75   80   85 → 125
```

**The RF path works, and this is the proof.** Three fingerprints no
disconnected antenna can produce: a hump over ch 8–20 where **Wi-Fi channel 1**
lives (2412 MHz is ch 12, 20 MHz wide is ch 2–22); discrete spikes at **ch 2,
26 and 80**, which are exactly the three BLE primary advertising channels
(2402/2426/2480 MHz); and **0.00 % above ch 86**, a hard edge at the top of the
ISM band. The T-Mix-RF module's three-way antenna switch covers 315/434/868-915
for the CC1101 only — the nRF24 reaches an antenna of its own, and this is what
established that.

**A busy Wi-Fi channel measures 6.5 %, not 65 %.** That is arithmetic, not a
fault: a 60 µs dwell inside a ~60 ms sweep listens to each channel about a tenth
of a percent of the time. Colour thresholds of 25 % and 60 % would paint the
entire real world green, so the absolute scale starts at a **100 per-mille** top
and the thresholds sit at 10 and 40.

## 3. The sweep, and why CE is ours

Per channel, in this order and no other:

1. **CE low** — the chip leaves RX, which is what clears the RPD latch.
2. **Write `RF_CH`** over SPI.
3. **CE high** — back into RX.
4. **Wait 130 µs + dwell** — the datasheet's Standby-I→RX settling, then the
   listening window.
5. **Read RPD.**

Read it in any other order and the answer belongs to the previous channel.

`cpp_bus_driver` keeps `SetCe` private and offers `StartReceive`/`StopReceive`,
which are correct and pay the 130 µs settling **twice** per channel — a sweep
measures **16.1 Hz** that way. CE is a real SoC pin (**GPIO 53**), so
`board_nrf_scan.cpp` drives it directly and pays the settling once, exactly as
`flipper_subghz` owns GDO0. `StartReceive()` runs once at the start to put
`PWR_UP` and `PRIM_RX` where they belong; after that the chip never leaves RX and
only CE moves. A `static_assert` ties the pin number to the driver's own.

**RX only, and it is a guarantee rather than an intention:** `EN_AA` is zero. With
auto-acknowledge on, the chip answers a matching packet with an ACK, which is a
transmission. Nothing in this app emits.

### The three cadences

The dwell is the only real knob, and it trades sensitivity against sweep rate.

Measured on V1, app open, keyboard attached:

| | dwell | sweep rate | one channel |
|---|---|---|---|
| Fast | 40 µs | **29.5 Hz** | 269 µs |
| Balanced (default) | 130 µs | **22.1 Hz** | 359 µs |
| Sensitive | 600 µs | **8.9 Hz** | 891 µs |

All three fit one line: **~229 µs of fixed cost per channel, plus the dwell**
(the sensitive row also pays the mid-sweep yields). Of that fixed cost 130 µs is
the datasheet's settling and the remaining **~99 µs is two `cpp_bus_driver` SPI
transactions and the loop** — four times what a 10 MHz two-byte transfer costs
on the wire. That is the headroom left in this file: raw SPI calls would buy
roughly another third of the sweep rate, which is not worth a second driver.

The settling wait is `esp_rom_delay_us`, a **busy-wait**, so the task is pinned
to **core 1** — core 0 belongs to the LVGL task (`os_ui.c`) — and hands a tick
back after every sweep, and every 16 channels in the sensitive cadence. Core 1
also carries GNSS, audio, alarms and the tile fetcher.

## 4. Where the arithmetic lives

`components/rfscan_acc` is pure C with a host test, because a sliding window that
drifts by one is invisible on a graph and obvious in a test
(`test/host/test_rfscan_acc.c` recounts by brute force).

- **The window is exact, not decayed.** A ring of packed sweeps: folding one in
  subtracts the one falling out. An EWMA never quite forgets, so a microwave that
  ran for a minute would leave a shadow indistinguishable from a weak continuous
  emitter.
- **A waterfall row is 64 sweeps.** At 32 sweeps the absolute ceiling of
  100 per-mille is 3.2 hits, so a nine-step ramp compresses into three and a busy
  channel speckles between dark blue, green and white from row to row. At 64 the
  ceiling is 6.4 hits. The cost is time resolution.
- ~48 KB of ring and history, in **PSRAM** — internal `.bss` is what the boot DMA
  pool competes for.

## 5. The screens

**Landscape is the primary orientation**, as with sub-GHz and for the same
reason: the radio arrives with the keyboard, and the keyboard holds landscape.
Portrait works and is checked by `--smoke`, but almost nobody will see it.

- **Bars** answer *what is busy*. Height and colour are occupancy over the
  window; a **white cap** marks the channels that were busy in the **last**
  sweep, which the average cannot say. White is reserved for that cap, so a
  saturated channel and a live one are never the same mark.
- **Waterfall** answers *when* it was busy, which is the only way to tell a
  microwave oven from a router. Newest row at the top. The canvas is **1:1 in Y**
  and stretched only in X by a whole number of pixels per channel: stretching
  rows onto a differently sized plot gives some rows one pixel and their
  neighbours two, which turns a legible band into speckle. Rows nothing has been
  measured into yet are painted in the **card** colour, not the palette's black,
  because "not yet" and "empty" are different claims.
- **The app always opens on Bars.** The band and the options are remembered;
  the view is not.
- **Tap a channel** to pin a cursor; the telemetry box then reads that channel
  instead of the peak. Tap it again to let go.
- **The bar is one row, the same both ways up**: the views share one
  segmented pill (Bars · Waterfall, and Zoom where the LR2021 offers it), then
  Pause and Options as icons on the right. Upright the row is 536 px (508 on
  the TFT) and the words do not fit it: as chips, the views, Pause and Options
  are ~650 px in Spanish, while German's pill — the widest of the six — fits
  with the two icons on both panels (`--test-espectro` checks it). Each
  segment is its own button and keeps a chip's reach; the track and the
  actions group let that margin overflow them, because LVGL looks for a
  child only inside its parent's area. Sideways the bar also carries what the
  landscape sheet has no room for: the band, and 2.4 GHz's `Wi-Fi` layer.
- **Options** (a sheet): window (100/300/1000 sweeps), cadence, colour scale and
  range. Sideways the four groups sit in two columns; stacked, the last one and
  the footnote do not fit a 568 px screen.

### Frequency references

The dBm plots keep frequency ticks and named references in separate rows.
References use the 16 px face's measured text widths and an 8 px minimum
horizontal gap. They fill the first available row in frequency order, adding
space below the plot only when a second row is needed. The frequency marks
stay at their measured columns; text is kept inside the plot's horizontal
bounds. The MHz unit has a dedicated header above plots with named references.
Numeric ticks at the edges also stay inside the plot. Bars and Waterfall share
this layout on both panels and in both orientations.

### Absolute or auto

**Absolute** is the default, with thresholds calibrated on §2's measurement: under
1 % green, 1–4 % yellow, over 4 % red. A number keeps its meaning between
sessions and between rooms.

**Its top steps; its colours do not.** A crowded room, or the LR2021 at −80 dBm
(§8.5), puts a channel at 15–20 %, and a fixed 10 % top would clip every busy
channel into the same full bar. So the top is the first of **10, 20, 50 and
100 %** that holds the window's busiest channel. It climbs at once, and comes
down one step only after the busiest has stayed under 80 % of the step below
for 10 s, so a single burst does not make the picture breathe. A new history
(start, window, threshold) begins at 10 %, and the top does not move until the
window holds 50 sweeps: one hit in the first five reads as 20 %, and on V1 a top
that climbed on the first sweeps sat at 50 % over a band whose busiest channel
was 11–15 % until it had stepped back down (`rfscan_top_*`, host-tested). The gutter prints the top. The
colours stay on 1 % and 4 % at every step, so red still means the same thing
and two screens can be compared by colour. The waterfall shades against the
same top, so a cell above it saturates.

**Auto** divides by the busiest channel in the window. It always looks lively,
and that is its weakness as a default: a silent room paints exactly like a
saturated one. The real percentage is always in the telemetry box either way,
which is what makes the choice safe to offer.

### Channels 86–125

Above 2486 MHz there is nothing in Europe, and the measurement says so to two
decimal places. The **Range** chip narrows the axis to the ISM band; the default
is the full 0–125 so that the first run shows the emptiness rather than hiding
it, which would look like the app was choosing what to tell you.

### The Wi-Fi layer

The question the bars leave open is *whose* hump that is. The networks
`svc_scan` holds answer it, with one rule above all: **they are a second
measurement and must look like one.** Beacons heard by the co-processor,
through another antenna, are not the plot's measurement, so they never share
its axis. The layer is drawn over every 2.4 GHz plot: occupancy, on the nRF24
or the LR2021, and the LR2021's dBm view.

- **Brackets in a lane above the plot**, one per stretch of band, carrying
  *channel · networks · strongest dBm* (or as much of it as fits). Networks are
  folded by their edges (`scan_net_edges_mhz()`: HT40 takes its side from
  `sec`), so twenty networks on channel 6 are one bracket. Two rows, filled left
  to right by position, never by strength -- strength reorders as two networks
  trade a decibel, and the label under a finger would move. A block with no
  room in either row (three-deep overlaps: channels 3, 6 and 6+10) loses only
  its bracket.
- **A faint wash behind the bars**, every block, so overlaps darken; none over
  the waterfall, whose colours are the measurement.
- **The telemetry names who covers the channel being read** -- the peak, or the
  pinned channel -- and keeps its four empty answers apart: no Wi-Fi receiver,
  a receiver on a network and therefore not hearing the others, nothing heard on
  2.4 GHz, nothing over this channel.
- The lane exists only while there is something in it; with no networks the
  plot shows fixed W1/W6/W11 guides instead, its only reference.
- **The switch is the `Wi-Fi` chip on the bar sideways**, and a group in
  Options upright, on both views: a fifth group in the landscape sheet would push the
  footnotes off a 568 px screen, and upright the bar has no room for a fifth
  chip.

**This app never asks for a scan.** The station's survey is *active*
(`esp_wifi_scan_start` with the default scan type: probe requests on every
channel), from a radio centimetres from the receiver, so asking for one would
paint the board's own transmissions across the band being measured. Remote ID's
passive survey fills the table without transmitting.

Read the overlay as a list of suspects. A network over a busy channel is a
candidate, not a proof -- beacons are small and occupancy is traffic -- and a
hump with nothing over it is the interesting case: an oven, a video sender,
Zigbee.

**Checked on V1**, with the co-processor feeding the table: the peak sat on channel 77
(2477 MHz), and the telemetry named a network on Wi-Fi channel 13
(2462–2482 MHz) at −84 dBm, read back from the screen's labels over the console.

## 6. The gate

There is none: every board carries a LoRa chip that sweeps — an LR2021, or
V1's SX1262 (`board_lora_sweep_available()`) — so Espectro is always on Home.

Which bands are offered follows the hardware (§8.2), and the app looks at it
once a second: pulling the keyboard keeps the app open and moves an open
keyboard band to the LoRa chip's equivalent, and plugging it in moves a fine
sub-GHz band back to the CC1101.

The module's power rail (`kTMixRfEn`, XL9555 IO0) is shared with the CC1101 and
is switched off when the expansion sleeps, so the scan stops with the screen.
Sub-GHz behaves the same way.

The chip is never `Deinit`'d: the SPI device belongs to LILYGO's driver object,
and tearing it down under Aether's own driver is the trap
[NFC.md](NFC.md#the-chip-handoff) describes. Stopping means CE low, out of RX, and `PowerDown`.

The nRF24 shares SPI with the CC1101, the ST25R3916 **and the LoRa radio**. At a
few hundred transactions a second it is the bus's busiest user; one
app runs at a time, but `svc_mesh` does not stop when an app opens. Within the
app, **one radio at a time**: picking a sub-GHz band stops the nRF24, and back.

**Band changes checked on V1:** repeated manual 2.4 GHz / panorama
changes in landscape Bars take 36–65 ms in the band-change callback, and a 20 ms
LVGL heartbeat records no gap above 200 ms. The simulator regression makes
pointer-driven return trips in Bars and Waterfall on both panels and
orientations, including pause/resume.

## 7. Sub-GHz on the CC1101

The **band** chip (sideways; a group in Options upright) picks 2.4 GHz or one
of five CC1101 views. The CC1101 gives an RSSI in dBm per step, so these have a
real power axis, and three readings on it, kept by `components/spec_acc` (host
test: `test/host/test_spec_acc.c`, against a brute-force recount):

- **bars**, the last sweep;
- a **white mark**, the maximum held over 1, 3 or 10 s (Options) -- a remote is
  a burst a sweep can miss. Drawn only where it stands 12 dB over the floor:
  over plain noise the held maximum sits a few dB over the last sweep on every
  step, and drawn there it would be a stipple across the band that means nothing;
- a **dashed mark**, the floor each step learns, with the analyser's rules
  (SUBGHZ.md §4.5): a carrier that is always there is the floor of its step.

The waterfall maps −100…−40 dBm onto the thermal ramp: from −110 the clean
floor would be the ramp's third step and the whole picture a flat blue.

### 7.1 The cost of a step

Measured on V1, with the board's own carriers as references:
a clean step at **919 MHz (−91 dBm)** and a steady one at **920 MHz (−61 dBm)**,
hopped between with a growing wait, so a wait too short reads the *previous*
step's level.

- **One calibration per step, once.** On the analyser's path tuning is two
  calibrations a step: it strobes SCAL, and SRX calibrates again because every
  Flipper preset sets `MCSM0.FS_AUTOCAL`. The spectrum calibrates each step
  **once** at start, keeps FSCAL3/2/1, and
  hops by writing frequency and calibration together with autocal off
  (datasheet §28.2). What is left is **~250 µs a step**: four SPI transactions
  on a bus with no hardware CS, and the IDLE→RX settling.
- **The data rate, not the filter, sets the RSSI's pace.** With the preset's
  3.79 kBaud, 920 MHz still read −90 after an 800 µs wait and −61 only at
  1600. Nothing is demodulated here, so the rate is free: from `DRATE_E` 0xA
  up the reading settles at the filter's own pace. 0xA (30 kBaud) reads
  closest to the receive preset: −63 against −61 dBm on that carrier (0xC read
  −67), the same −91 floor.

| Filter (`CHANBW`) | Settled after | 920 MHz carrier reads |
|---|---|---|
| 812 kHz (0x00) | ~200 µs | −63 dBm |
| 203 kHz (0x80) | ~400 µs | −66 dBm |
| 101 kHz (0xC0) | ~600 µs | −67 dBm |
| 58 kHz (0xF0) | ~800 µs | −72 dBm |

A narrower filter reads that carrier lower: it is not a pure tone. A fine sweep
around it (58 kHz filter, 25 kHz steps) put the peak at 919.975–920.000 MHz
with symmetric skirts, so the frequency axis is right to a step.

### 7.2 The bands

Step and filter follow from how wide a band is and how often it should refresh.
The fine-span rates below were measured on V1, the extended
panorama too. RF sensitivity at the panorama's edges is not measured.

| Band | Range | Step | Filter | Steps | Sweeps/s |
|---|---|---|---|---|---|
| 315 | 281–320 MHz | 200 kHz | 203 kHz | 196 | ~7.7 (300–320 swept 13.9) |
| 433 | 433.050–434.775 | 25 kHz | 58 kHz | 70 | 12.9 |
| 868 | 863–870 | 50 kHz | 101 kHz | 141 | 7.8 |
| 915 | 902–928 | 200 kHz | 203 kHz | 131 | 10.7 |
| Panorama | 281–361 · 378–481 · 749–962 | 750 kHz | 812 kHz | 532 | 3.7 |

The panorama uses the extended software limits in
[Momentum](https://github.com/Next-Flip/Momentum-Firmware/blob/dev/targets/f7/furi_hal/furi_hal_subghz.c)
and [Unleashed](https://github.com/DarkFlippers/unleashed-firmware/blob/dev/targets/f7/furi_hal/furi_hal_subghz.c),
not the official Flipper firmware's narrower receive limits. The plan uses a
750 kHz spacing and an 812 kHz filter, with extra samples at upper edges that
fall between regular steps.
Its 532 readings fit a 576-step accumulator; the last band is not truncated.
The spectrum selects the 434 MHz antenna path from 378 MHz onward and the
868/915 MHz path from 749 MHz onward.

**281 MHz is below TI's 300**, and is used on purpose, as the analyser does: the Clemsa / Pujol gate remotes common in Spain sit at 287.8 and 290 MHz.

What each band showed in a quiet room: GSM-900 downlink across 925–960 MHz
(−55 to −80), LTE-800 downlink around 791–821 (−41 held at 803.75), a steady
carrier at 868.55, and steady ones at exactly 312 and 920 MHz -- 312 is
12 × 26 MHz, the CC1101's own crystal, so these are probably the board's
spurs (not proven). They become the floor of their steps, as they should.

### 7.3 The panorama's broken axis

The sweep excludes 361–378 and 481–749 MHz. A linear 281–962 axis
gives much of the plot to the second hole and leaves the 433 band five pixels
wide, so the axis is **broken**: each hole is a hatched strip of fixed width
(64 px sideways, down to 12 upright), the segments keep a common scale, and
the edges and the matched antenna paths (315, 433, 868, 915) are marked under
it. Tapping a hole names it and says that it is outside the extended sweep
bands; this is a software exclusion, not a measured RF limit. LVGL draws no
rotated label, so the strip carries no text of its own.

When there are more frequency steps than display columns, adjacent steps
within each segment share a column. Bars and waterfall rows retain the
strongest reading, and a tap selects the strongest held frequency in that
column. No samples are dropped and gaps never share columns with a band.
The canvas scales by whole pixels. `--test-espectro` checks both orientations,
rotation, all six band edges and single carriers in every interval, including
962 MHz. Both TFT and
AMOLED screenshots were checked; these are UI and logic checks.

### 7.4 Checked with a known signal

A direct message from the T-Deck to the board (SFNarrow, 869.618 MHz) with the
868 band open and a 10 s hold: the peak moved to **869.550 MHz** and the held
maximum to **−23 dBm**, while the last sweep was back on the floor. Two
transmissions were on the air -- the T-Deck's message and the board's own
acknowledgement, centimetres from the CC1101 (−18 dBm measured from it)
-- and this did not separate them. The peak sits 68 kHz from
LoRa's centre, under a step and a half. A remote on 433.92 MHz has not been
swept yet.

**One owner of the chip.** Starting the receiver or the analyser stops the
spectrum, and the spectrum stops them; stopping reloads the receive preset, so
whoever tunes next gets autocalibration back.

## 8. The LR2021

The LR2021 reads an instantaneous RSSI in dBm too
(`lr20xx_radio_common_get_rssi_inst`), so `board_lora_spectrum_*` keeps the
CC1101 spectrum's contract — the same list of frequencies, the same
`spec_acc`, the same snapshot — and `espectro_subghz.c` draws both.

### 8.1 Measured

V1 TFT + LR2021: FSK receive, standby XOSC → frequency →
continuous RX → read.

- **A step costs ~500 µs**: ~290 µs for the three tune commands, ~100 µs for
  the filter to settle at 128 kHz, ~104 µs for the read. The app measures
  444–499 µs per step across its bands.
- **A read before the filter settles answers −255 dBm**, never the previous
  step's level (the CC1101 did, §7.1). Hopping between the board's 880.000 MHz
  spur (−75 dBm) and 879 MHz (−107) read −255 below 80 µs and the right levels
  from 100 µs. So the sweep re-reads an unsettled step every 20 µs, up to
  40 times, instead of trusting a dwell measured for one filter.
- **One front-end calibration per band is enough**: a 300–884 MHz sweep
  calibrated once at 300 MHz matched the same sweep recalibrated every 4 MHz
  within ~1 dB (880 MHz spur −75 against −74). A calibration costs 9.5 ms.
- **Range**: past the datasheet's 150–960 MHz and 1.5–2.5 GHz, as
  lr2021-sdr found (84–2740 MHz, LF input to at least 1480 MHz). On V1 the
  panorama read the airband (117.5 MHz, −65 dBm) and LTE 800 (−44)
  on the LF path; the 1.5–2.74 GHz band read Wi-Fi bursts (−31) and the LTE
  2600 downlink (2632.5 MHz, −63) on the HF path.
- **Below 100 MHz the frequency is written by hand** (`board_lora_low.h`).
  The ROM refuses SetRfFrequency there, so the sweep, the zoom and the I/Q
  path ask it for 100 MHz and write the synthesizer's word (MHz × 2^20, at
  0xF40144) just before SetRx, then read the lock bit (0xF40138, bit 31) while
  receiving. A step that does not lock is a hole, not a level.
- **The lowest frequency depends on the filter**: V1 locks from 84.3 MHz with
  200 kHz, 84.9 with 888, 85.3 with 1111 and 1333, and 86.7 with 2666 kHz, with no
  gap above any of them; lr2021-sdr's two boards lock from 83.7 and 84.7. So
  the panorama starts at 87.5, a step whose filter reaches down to 86.2, and
  the zoom and the I/Q path at 85.
- **Broadcast stations prove the tuning**: FM demodulated on V1 at 97.7 MHz
  carried its RDS name with all 228 blocks of 5 s correct, 92.2 MHz another
  with 113 of 113, and the stereo pilot at 97.7 read 19 kHz − 0.04 Hz. Levels
  there are low (−66 dBm at the strongest, most under −85): the input and the
  antennas are made for 868 MHz.
- **Front-end calibration is refused under 104 MHz**, so a band that starts
  lower calibrates there. The calibration frequency made no difference to the
  levels: at 18 frequencies from 101 to 1490 MHz, none, 104 and 868 MHz agreed
  within ~2 dB. Its effect on image rejection is not measured.
- Floor at 128 kHz: −105 to −125 dBm sub-GHz, −100 to −112 on the HF path.

### 8.2 Bands and who measures them

| Band | Range | Step | Filter | Steps | Sweeps/s (V1) |
|---|---|---|---|---|---|
| 2.4 GHz (dBm) | 2400–2500 MHz | 1 MHz | 1111 kHz | 101 | 20.0 |
| Panorama 87.5–1500 | 87.5–1500 MHz, unbroken (LF path) | 2.5 MHz | 2666 kHz | 566 | 4.0 |
| 1.5–2.74 GHz | 1500–2740 MHz (HF path) | 2.5 MHz | 2666 kHz | 497 | 4.3 |
| 315 MHz | 281–320 MHz | 200 kHz | 222 kHz | 196 | 10.4–10.6 |
| 433 MHz | 433.050–434.775 | 25 kHz | 59 kHz | 70 | 26.5–26.8 |
| 868 MHz | 863–870 MHz | 50 kHz | 111 kHz | 141 | 14.5–14.8 |
| 915 MHz | 902–928 MHz | 200 kHz | 222 kHz | 131 | 15.5–15.9 |

Every band reads 435–497 µs a step on V1, and in the last sweep
of each no step came back without a reading, band edges included. **Under the
59 kHz filter the floor reaches −126 dBm**, below what the accumulator's
`int8_t` holds, so a reading under −127 is clamped to −127, the bottom of the
range, rather than counted as no reading (12 of 70 steps at 433 MHz).

The filters are the chip's own, at or above the CC1101's; the wide ones are as
wide as the step, so nothing between steps goes unheard. A one-segment axis
carries landmarks instead of the step footnote: the antenna bands and ADS-B's
1090 MHz under the LR2021's panorama, W1/W6/W11 under 2.4 GHz, GNSS L1, the
LTE 1800/2100/2600 downlinks (bands 3, 1 and 7) and the ISM band under
1.5–2.74 GHz.

**The keyboard's radios come first** wherever both could measure a band,
because lending the LR2021 stops Meshtastic (§8.3) and the CC1101 and nRF24 do
not. So:

| Hardware | Bands |
|---|---|
| Keyboard only | 2.4 GHz occupancy (nRF24), 315/433/868/915 and the panorama (CC1101) |
| LR2021 only | 2.4 GHz occupancy (§8.5), *2.4 GHz · dBm*, 315/433/868/915, Panorama (87.5–1500) and 1.5–2.74 GHz, all LR2021 |
| Both | the keyboard's, plus *2.4 GHz · dBm*, *87.5–1500 MHz* and 1.5–2.74 GHz on the LR2021 |
| SX1262 only (V1) | 315/433/868/915 and Panorama (100–1100), all SX1262 (§8.6) |
| Keyboard + SX1262 | the keyboard's, plus *100–1100 MHz* on the SX1262 |

*2.4 GHz* is always occupancy, whichever radio measures it, and it is the band
the app opens on where something measures it; *2.4 GHz · dBm* is the LR2021's power view of the same band.
Pulling the keyboard keeps the band and hands it to the LR2021.

### 8.3 Meshtastic's radio is lent

While an LR2021 band is open the chip belongs to the sweep: `board_lora_service`
reports nothing (V1's shared expander INT is still acknowledged),
`board_lora_tx_start` refuses — `mesh_phy_board` refuses first, so a refused
frame is not charged to the duty-cycle budget — and a configure, sleep or stop
asked for meanwhile is only remembered. A transmit in flight finishes before
the radio changes hands. When the band closes the sweep recalibrates the front
end at Meshtastic's carrier (the driver skips a calibration it thinks it
already made) and applies Meshtastic's configuration, or puts the chip back to
sleep if Meshtastic was off.

Espectro claims the chip it sweeps (`os_chip_claim`), so the status bar shows
it and a running ADS-B receiver gives the LR2021 back for as long as the band is
open (TRAFFIC §8.4).

The control centre shows Meshtastic's paused state while its radio is lent.
**Checked on V1**: with
SFNarrow configured, broadcasts queued meanwhile were refused (telemetry,
status); after leaving the app the next telemetry went out (`sent`) and the
receive watchdog never had to re-arm. Frames meant for this node while the band
is open are not heard.

The labels of every band were read back from the screen over the console on V1.
Screens and the hardware transitions are in the simulator (`--test-espectro` with
`AETHER_SIM_LORA=lr2021`), on both panels.

### 8.4 What a frame of the dBm view costs

Measured on V1, timing `lv_timer_handler`, the draw calls, the PPA
rotation and the touch read, with a 20 ms LVGL heartbeat whose longest gap is
the number below (Home: 25–28 ms).

**The sweep runs at priority 2 on core 1.** At priority 5 the worst passes
(73–92 ms, about one a second, with the view open and paused) draw nothing: they
are **touch reads**, as long, and only while the LR2021 sweeps — the sweep keeps
something the touch read needs off that core. At priority 2 the reads take
≤ 14 ms and the sweep rate is the same (26.8 sweeps/s at 433). The CC1101's
sweep busy-waits the same way and runs at the same priority, unmeasured — no
accessory on that board. While the radio is lent, `board_lora_service` does not
read V1's expander over I2C.

**The waterfall draws only new rows.** It writes RGB565 straight into the canvas
buffer, moves the picture down by the rows that arrived and draws only those,
rather than repainting the whole canvas pixel by pixel. **The plot is
invalidated only when a sweep has arrived**, so a paused view or the panorama
between its sweeps redraws nothing.

| View | Longest LVGL gap | LVGL busy |
|---|---|---|
| Bars: 433 / 406-step panorama / 501-step HF | 55 / 65 / 75 ms | 39 / 30 / 31 % |
| Waterfall: 433 / 406-step panorama / 501-step HF | 64 / 71 / 71 ms | 54 / 36 / 32 % |
| Paused | 28 ms | 8 % |

The ~50 ms a frame is drawing: 8–23 ms of rectangles (one to three per column),
~4 ms of labels and 13–14 ms of PPA rotation for the plot's area. A band change
costs one full-screen frame, 110–180 ms, the same as opening an app.

**Not measured**: absolute sensitivity at the band edges (no RF instrument;
the floors at the edges sit within the band's own spread); V2's LR2021 (same
backend, no board).

### 8.5 2.4 GHz occupancy on the LR2021

The nRF24's view (§1–5) needs only a busy bit per channel per sweep, and the
LR2021 can supply one: **a channel is busy in a sweep when its reading is above
a threshold**. `board_lora_occ_*` keeps `board_nrf_*`'s contract — the same
`rfscan_acc` window, snapshot and waterfall rows of 64 sweeps — so the same
bars, waterfall, scale and Wi-Fi layer draw it. The sweep is the dBm one,
126 steps of 1 MHz from 2400 to 2525 MHz under the 1111 kHz filter, and it
borrows Meshtastic's radio as every LR2021 band does (§8.3).

**Measured on V1 TFT + LR2021**, ~2000 sweeps of each threshold, an ordinary
room with Wi-Fi on channels 1–11:

| Threshold | Peak channel occupancy | Notes |
|---|---|---|
| −90 dBm | 52–67 % at 2400 and ~2520 MHz | the board's own spurs; unusable |
| −85 dBm | — | the 2400 MHz spur still reads 5 % |
| −80 dBm | ~11 % | 2400 MHz 0.1 %, nothing above 2486 MHz |
| −64 dBm | 5.4–5.8 % | the nRF24's fixed RPD level; it peaks at ~6.5 % in the same kind of room |

The floor's median is −102 dBm (−106 to −94 across the band). The sweep runs
at **17.2 sweeps/s**, 430 µs a step — below the nRF24's 22.1 balanced cadence,
so a window of the same length covers a little more time.

So Options offers **−64, −72 and −80 dBm** in place of the nRF24's cadence:
−64 reads like the nRF24, −80 (the default) reaches the weaker emitters while
staying above the spurs. A change of threshold or window clears the history,
because sweeps counted against another threshold are another measurement. At
−80 dBm a busy channel passes 10 %, and the absolute scale steps its top to
20 % (§5).

### 8.6 V1's SX1262

The V1 AMOLED SKU carries an SX1262 instead, and `board_lora_spectrum_*`
sweeps it the same way: GFSK receive, standby XOSC → frequency → continuous RX
→ `sx126x_get_rssi_inst`, the radio lent and given back as in §8.3 (giving it
back restarts the chip, which ADS-B's sampler needs, TRAFFIC §8.7). It has no
2.4 GHz and no occupancy; its zoom is §9.5.

**Measured on V1**, with a probe and then in the app, external antenna:

- **A chip already receiving follows the frequency alone**, so only the first
  step enters receive. A step is then ~140 µs and the filter's settling, which
  nothing marks and the sweep waits for: 40 µs and 4 over the filter's width,
  108 µs under 58.6 kHz and 48 under 467. With 60 µs under 58.6 kHz a signal
  showed 25 kHz late; with 100 it did not.
- **The levels are the same** as entering receive at every step and waiting
  300 µs: on average 0.1 to 0.7 dB apart over the five bands, with no more
  steps 3 dB apart than two slow sweeps have between them.
- **The frequency alone does not cross 316 or 632 MHz**, where the synthesizer's
  divider changes (sx1262-re). A step across enters receive again.
- **Entering costs ~290 µs** with no dwell: standby 73, frequency 55, RX 91, the
  read 51 µs. After it the chip reads −128, the bottom of its scale, for ~130 µs
  under 58.6 kHz and for over 1 ms under 4.8 kHz. The sweep reads −128 as "not
  yet" and re-reads, as it does the LR2021's −255. Filters under 50 kHz enter at
  every step, for that mark.
- **The synthesiser locks from 100 to 1300 MHz** (no PLL error at any 20 MHz
  step), past the datasheet's 150–960. It heard FM broadcast (106.5 MHz,
  −77 dBm), the airband (116–133.5 MHz), LTE 800 (−54) and GSM 900 (−53)
  downlinks, and a 868.55 MHz carrier. Multiples of 40 MHz (640–800,
  1000–1080) read as likely board spurs.
- **No image calibration**: one costs 13.3 ms, and sweeps with one per 50 MHz
  matched sweeps with none within the reads' own ~5 dB spread.
- **Floor**: about −107 dBm median under 467 kHz, −111 under 117 kHz,
  −122 under 58.6 kHz. RX boosted gain changed nothing measurable.
- **Its widest filter is 467 kHz**, so steps that touch across 100–1100 MHz
  would be ~2,100 of them, past `BOARD_SPECTRUM_STEPS_MAX`. The panorama takes
  2.5 MHz steps instead and hears a fifth of the band: a carrier between two
  steps is not seen.

| Band | Range | Step | Filter | Steps | Sweeps/s (V1) |
|---|---|---|---|---|---|
| Panorama 100–1100 | 100–1100 MHz | 2.5 MHz | 467 kHz | 401 | 12.4 |
| 315 MHz | 281–320 MHz | 200 kHz | 234 kHz | 196 | 23.4 |
| 433 MHz | 433.050–434.775 | 25 kHz | 58.6 kHz | 70 | 39–44 |
| 868 MHz | 863–870 MHz | 50 kHz | 117 kHz | 141 | 22.6 |
| 915 MHz | 902–928 MHz | 200 kHz | 234 kHz | 131 | 25.1 |

With no keyboard the app opens on the panorama, since nothing here measures
2.4 GHz. With the keyboard the CC1101 keeps the fine bands and its panorama,
and *100–1100 MHz* stands beside them on the SX1262. The simulator covers it
on V1's default chip (`--test-espectro`, both panels).

---

## 9. The zoom: an FFT on the LoRa chip's samples

A sweep reads one power per step, and its finest step is 25 kHz. To see what
is *inside* a channel — a carrier and its sidebands, two transmitters a few
kHz apart, a burst's shape in time — Espectro has a third view, **Zoom**: a
256-bin FFT of a window around one frequency (`board_lora_fft.cpp`). The LR2021
computes it itself (§9.1 to §9.3); with V1's SX1262 the P4 does (§9.5). It is
offered on every sub-GHz band, whichever radio sweeps the band: the wide view finds a signal and the
zoom opens centred on it (the pinned step, else the peak).

### 9.1 A program in the chip's patch RAM

The LR2021's ROM 1.24 has an ARCv2 core and a 4 KB patch RAM. lr2021-re's
`pram.bin` (MIT, Alex Beal; vendored in `libraries/lr2021-iq/pram/` by
`tools/vendor-lr2021-iq.sh`, embedded with `EMBED_FILES`) runs there:

- **Load**: 781 words written with `WriteRegMem32` (0x0105) to 0x801000 —
  a write-only window; reading it stalls the chip — then `ActivatePram`
  (0x012D) and a read-back at 0x101000. Its *hello* command answers `LRC1`.
  About 100 ms. A reset clears it (§9.3 says when the zoom resets).
- **FFT**: sub-command 9 `{9, nseg, overlap}` captures in raw packet mode
  (0x0B) at four times the LoRa bandwidth — 250 kS/s at 62.5 kHz, 125 kS/s at
  31.25 kHz — and leaves 256 half-dB values at 0x807B00, bin 0 at DC. The board
  reorders them so the centre is bin 128.
- **Overlapped.** The zoom asks for one segment with `overlap` set: the
  program starts the next capture as soon as this one's samples are copied
  out, so the capture runs under the FFT, the dB conversion and the readback.
  `{9, 0, 1}` stops the capture it leaves armed, whose RAM bank belongs to the
  capture DMA until then; the board does that before anything else.
- **The task sleeps through the FFT.** It writes the command, sleeps one tick,
  then reads the status directly instead of busy-waiting on BUSY.

**Measured on V1** (LR2021 SKU), 250 kS/s:

| Sub-command 9 | FFTs a second | Chip's time | Readback |
|---|---|---|---|
| four segments, `{9, 4, 0}` | 92.5 | 10.2 ms | 0.56 ms |
| one segment, `{9, 1, 0}` | 290 | 2.83 ms | 0.56 ms |
| one segment overlapped, `{9, 1, 1}` | **409** (419 in the zoom) | 1.83 ms | 0.56 ms |

Overlapped and plain one-segment FFTs agree: same peak bin, level and floor,
and no frame repeated in 1,000. The one-tick sleep keeps the rate. At
125 kS/s the zoom makes 400 a second. One segment reads about 6 dB under four
on the same signal, so levels only compare within one setting.

A waterfall row is the per-bin maximum of four readings, each the mean of
four FFTs, so a burst shorter than a row survives; the trace is the mean of
all sixteen — about 26 rows a second at 250 kS/s. Rows of single FFTs sat
7.7 dB over the trace's floor (the maximum of sixteen noisy readings); means
of four bring that to 2.6 dB.

### 9.2 What the axes can claim

- **dB, not dBm.** The FFT is relative power with no calibration. The trace
  reads in dB, and the peak in **dB over the floor** — the median of the bins
  inside the filter.
- **The span is wider than the filter.** At 250 kS/s the bins reach ±125 kHz
  but only **±50 kHz is inside the chip's filter** (measured on V1); the rest is
  roll-off, where a signal is attenuated and the floor falls away. It is
  hatched and labelled *outside the filter*, and the peak is looked for inside
  only. At 125 kS/s the board scales the same fraction (±25 kHz). On the SX1262
  it is ±100 kHz, and all of the narrow span.
- **‹ and ›** move the window by the filter's half-width, so the next window's
  clean part starts where this one's ended.

### 9.3 Measured on V1

- **Calibration is what wedges the chip.** Front-end calibration (0x0123)
  with the program active never returns: the program stops answering and
  every later command times out until a reset. Every other step of the
  receive configuration is accepted (standby, packet type, frequency, path,
  gain, LoRa modulation and packet parameters, sync word).
- **A move is the frequency alone.** Stopping the overlapped capture leaves
  the radio in FS, and SetRfFrequency (0x0200) from there is the whole retune:
  under a millisecond, and the first row about 42 ms later (one row's worth of
  FFTs). The spectrum matches what a full setup gives at 880.02, 868 and
  433.92 MHz, the last with the calibration made at 880 MHz. 80 moves in a
  row came back with no failed capture.
- **It opens from 85 MHz.** Below 100 MHz a move also writes the
  synthesizer's word (§8.1), and the lock is checked after the first frame,
  with the next capture still receiving. A chip that did not follow is reset
  and tried again, and shows no rows meanwhile.
- **Opening it resets the chip.** The receive filter of the sweep before it
  outlives the configuration: opened after a 2666 kHz sweep without a reset,
  the 880.0088 MHz line stood at +40 bins instead of +10 and the FFTs came at
  219 a second instead of 425.
- **A new span, the other path, or a failure starts from a reset**: reset,
  configure, load and raw mode, ~150 ms, the first row ~192 ms after the tune.
  The span stays on that path because changing the LoRa bandwidth goes
  through standby, and after it the next capture waited out the program's
  poll limit (425 ms) and came back empty, 8 times in 12 from 125 to
  250 kS/s; a capture started from FS never did. A move between the sub-GHz
  and 2.4 GHz paths also needs the rx path (0x0201): the frequency alone gave
  a wrong spectrum at 2.44 GHz.
- **The axis runs the right way.** The board's 880.0088 MHz line sits at
  +9 bins with the window at 880.000 MHz, and at −11.5 with it at 880.020.
- **Passband**: 5 dB down at ±48 kHz at 250 kS/s; about ±25 kHz at 125 kS/s.
- **Narrow lines near 869.5 MHz**, 30 kHz apart (869.4845, 869.515,
  869.545, 869.5755 MHz), 15–20 dB over the floor, absent at 880 MHz. They
  keep their RF frequency when the window moves and when the rate changes, so
  they are not artefacts of a bin: the view shows them as signal, and nothing
  here says where they come from.

### 9.4 Controls and layout

**‹ › stand by the centre they move**, in the readings' card, not on the bar
(§5): upright they flank the centre on its own line, with the peak, the rate
and the chip under it; sideways the column is 210 px, too narrow to flank a
frequency, so they are a pair under it and the chip's dot rides on the
centre's tag line. The span is in Options in both orientations. The waterfall is one pixel a row, whole pixels a bin (three sideways,
two upright, showing the middle bins when the screen is narrower than 256 of
them), and the board keeps 640 rows of history in PSRAM.

**Meshtastic is lent** for as long as the zoom is open, exactly as for a
sweep (§8.3), and given back when it closes.

### 9.5 On V1's SX1262

This chip has no CPU to load and no samples to read over SPI, but it can put the
signs of its I and Q on two pins, a million a second of each
(`sx1262_band.h`). The P4 photographs the pins by DMA, makes 250 kS/s of
baseband from them (`board_sx1262_iq.cpp`) and transforms it (`zoom_fft.c`): 256
samples for ±125 kHz, 512 and the middle half of the bins for ±62.5 kHz.

- **484 FFTs a second at either span**, and so the same rows as the LR2021's.
  One stretch of 256 samples in two is left out.
- **A carrier shows where it is**: one 20 kHz over the centre read +19.5 kHz at
  both spans, and one 70 kHz under it −70.3, in bins of 977 and 488 Hz.
- **One bit has no level.** The total power is constant, so a strong signal
  pushes the floor down instead of rising: the dB over the floor compare two
  signals on screen, and not one window with another. The test carrier stood
  30 dB over the floor, with others made by the limiter 22 to 24 dB under it.
- **Its cost** is 42 % of core 1 for the baseband, and the transform on core 0
  under the screen's priority: the longest pause of the interface was 15 ms.
- **A move takes about 30 ms.** The signs occupy the pins SPI reads with, so the
  chip is set up again at the new frequency.

## 10. The co-processor SDR

V1's ESP32-C6 has a debug path in its receive chain that copies the baseband
its converter produces — complex samples, ten bits a side, and the AGC's gain
index — into one bank of its own SRAM at 80, 40 or 16 MS/s. Espressif does not
document it. The register knowledge is ESPARGOS/esp-sdr's (GPL-3.0-or-later);
the code is ours: `coproc/firmware/main/sdr.c` on the chip, `components/svc_sdr`
and `components/sdr_dsp` on the P4.

**How a sweep is made.** Espectro hands `svc_sdr` the steps of the band, as it
hands them to the other radios. The service borrows the link, puts the
co-processor in `RID_LINK_MODE_SDR`, and hops across the steps in bursts: one
`SDR_CAPTURE` (a tune, 4,092 samples, interrupts off for the length of the
burst) and seven `SDR_READ`s of the samples packed five bytes to two. Each
burst becomes overlapped 2048-point Hann FFTs, its offset removed and its
inverted spectrum turned the right way up; the bins inside each step are
summed (the ±200 kHz around the burst's centre left out, where the LO leaks
through) and the steps go to `spec_acc` like any sweep. A sweep is the bursts
edge to edge across the steps.

**The unit is dBFS**: 0 is a carrier at the converter's full scale. The
receiver's gain sits ahead of the converter and its index is not a
calibrated number of decibels, so nothing here is dBm and the screen says so;
the axis is the dBm axis's height slid 30 dB up.

**While it runs the co-processor does nothing else** (COPROCESSOR §14):
Bluetooth stands down, both sniffers stop and a Wi-Fi driver with two receive
buffers stays up, because without it the converter sees nothing. A Wi-Fi
station is never taken away: the source does not start while one is on, and
says so. Leaving hands the link back to the receiver, which listens again
about 0.6 s later (measured on V1).

### 10.1 Range

Measured on both V1s against the LR2021's own sweep: real signals arrive at
1850–2700 MHz. Below 2210 MHz the synthesiser is set six fifths higher and a
5/6 divider brings it down (CKGEN 0x62, register 16, bit 3); that is what
brings 1850–2000 MHz in at all, and below 1850 nothing arrives either way.
2700–2920 MHz gives output nothing here could confirm, so the band stops at
2700. The spectrum comes out mirrored and image rejection is about 37 dB.

### 10.2 Capture width

The I/Q filter's capacitor code (BBTOP 0x67, registers 4/5) sets how much of a
burst is usable, measured with an nRF24 carrier stepped across a fixed LO:

| View | Rate | Filter code | Flat | Outside |
|---|---|---|---|---|
| 40 MHz | 80 MS/s | 12 | ±18 MHz used | −10 dB at ±22; past ±40 at least 47 dB down |
| 20 MHz | 40 MS/s | the PHY's own (28) | ±10 used | aliases at least 30 dB down |
| 10 MHz | 16 MS/s | 60 | ±5 used | 19 dB down at the edge, 36 past ±14 |

At 16 MS/s the PHY's own code does not filter at all — a carrier 12 MHz away
folds in at full strength — which is why that view forces code 60.

**Measured cost on V1**: a burst and its reads are about 25 ms. 1850–2700 MHz
in 2 MHz steps is 24 bursts, 1.5 sweeps a second in the 40 MHz view; the ISM
band in 250 kHz steps sweeps 11.8 / 7.2 / 3.9 times a second in the 40 / 20 /
10 MHz views. An nRF24 carrier at 2440 MHz read on the 2440.0 step in all
three, at −3 dBFS over a −57 floor.

### 10.3 Gain

A fixed index, 60, rather than the AGC. The AGC settles per burst on whatever
is strongest in it, so the floor jumped up to 15 dB from one burst to the next
across a sweep. Index 60 kept it within a few dB, read the 2100 MHz downlink
36 dB over it, and clipped nothing even with a 0 dBm carrier on the same
board. Index 79, the top, clipped on ordinary Wi-Fi; 40 lost 11 dB of margin.
A spur at 2000 MHz shows at every gain: the chip's own.

### 10.4 Controls

Options adds **capture width** (40 / 20 / 10 MHz) and **range**: the whole
1850–2700 MHz in 2 MHz steps, or the ISM band, the 2100 MHz (B1) or 2600 MHz
(B7) downlink in 250 kHz steps. Either change restarts the band. On V2 and the AIR
the ranges are the C5's (§10.6).

### 10.5 Raw bursts for apps

Apps get the bursts themselves through `os_rf.h`'s IQ mode
([RADIO §5](../RADIO.md)), on the same requests: `svc_sdr_iq_*` holds the
link and the mode for the session, and the sweep cannot start meanwhile.
What the bursts can be, measured on V1 with a probe of those requests:

- **16 384 samples is the engine's limit**: 1.024 ms at 16 MS/s, 410 µs at
  40, 205 µs at 80. Asked for 24 000 or 32 767 it never reports the copy
  done. It writes exactly the words asked for: a sentinel past them stays.
- **A longer burst needs RAM the scanner uses.** The image keeps 64 KiB of
  the bank from boot and gives 48 of it to the heap at the first mode
  change, unless that change asks for the long capture
  (`RID_LINK_SDR_MODE_LONG`), which is therefore entered after a power cycle:
  1.6 s of boot and 0.5 s for the mode. 92 KB of heap stay free in it;
  233 KB in the quiet mode once the 48 KiB are given back.
- **Readout**: a 16 384-sample burst and its reads take 43–46 ms.
- **Timed triggers** run on the system timer (16 MHz), not the CPU's cycle
  counter, which stops in WFI. The request waits until 1.5 ms before its
  time with interrupts on, then sets up the engine and spins with them off:
  the trigger lands 33 ticks (2 µs) after it, the same every burst. With
  300 µs of margin every burst landed 532 µs late: the way into the
  critical section is not ours to time. A burst with the same centre, rate, filter and gain as the
  last skips the retune and its 3 ms settle.
- **Checked against a real cell.** A B1 LTE cell at 2147.6 MHz (PCI 152,
  15 MHz): its PSS phase across 2 s of timed bursts fits a straight line
  (0.97 ppm between the two clocks) to 0.16–0.32 samples, and its MIB
  decodes off-board (CRC good, 2 ports) from two bursts 11 × 100.9 ms apart
  with SFN 138 and 249 -- the 111 frames between them. On the board, bursts
  every 55 ms after a PSS found by correlation landed it where predicted,
  SF0 and SF5 alternating; the DCI of the cell's SIB1 (SI-RNTI) decoded from
  them with its CRC good. The SIB1 itself did not decode: its PRBs sit at
  −6.75 MHz, past this view's flat ±5 MHz, and the off-board turbo decoder
  was never checked against a known vector, so which of the two is not
  established.

### 10.6 The ESP32-C5 of V2 and the AIR

The same debug path, with the C5's own registers and limits. Measured on an
ESP32-C5 board on its own, over a serial port; not on a V2 or an AIR.

- **Two ranges**: 2095–2700 MHz and 4720–6200 MHz. Nothing arrives between them
  nor below, so B3 and DECT are out of reach.
- **80, 40, 20, 10, 8 or 4 MS/s**, and no 16. The three views are 80 MS/s with
  filter code 0, 40 with the PHY's own and 20 with code 60, and use as much of a
  burst as the C6's do.
- **Range** in Options has two more choices. Wi-Fi 5 GHz is 5150–5895 MHz in 2 MHz
  steps, to the end of channel 177. 4720–6200 is the whole upper range in 4 MHz
  steps, 371 of them: at 2 MHz it would be 741, more than a sweep holds.
  The whole lower range is 304 steps.
- **Gain 60**, as on the C6: an empty channel reads 5 to 9 counts at 2.4 and
  5 GHz, and nothing clipped but the strongest downlink at 2140 MHz, 5 samples of
  12,276. At 70 a Wi-Fi network nearby clips. The highest index is 82.
- **It keeps no memory for the capture**, because Bluetooth and Wi-Fi need it all
  (COPROCESSOR §14). Every start of the sweep restarts the co-processor, about
  2 s.
- **A burst takes the CPU's access to 128 KB**, where the main task's stack and
  part of its variables are. It therefore runs on a stack of its own below them,
  interrupts off, and calls nothing until the bank is back.
- **Checked against real cells**, off the board, with the Cell Scanner's own code
  on bursts at 20 MS/s turned into 16. A 4G cell: MIB read. A 5G cell of
  band n1, 15 kHz: MIB read in 6 bursts, 5 of them of 14 asked
  for at the times the first one gave, and the frame number moved in each exactly
  as far as the co-processor's clock. SIB1 was not tried.
