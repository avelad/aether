# Espectro — 2.4 GHz occupancy on the nRF24L01+, power in dBm on the CC1101 and the LR2021

Status lives in [ROADMAP.md](../ROADMAP.md). This is the *why*.

The keyboard accessory carries an nRF24L01+ beside the CC1101 and the ST25R3916.
The nRF24 is a 2.4 GHz transceiver, not a spectrum analyser, and the difference
is the whole design of §1–5. The CC1101 can say how strong a signal is, and §7
is what changes when it can. §8 is the LR2021 — Meshtastic's LoRa chip on the
V1 TFT SKU and on V2 — which can say it too, with no accessory at all.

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

## 2. The numbers, measured before anything was drawn

Measured on hardware on **2026-09-22** with a temporary probe, 926 one-second
passes, keyboard attached, ordinary flat:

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
of a percent of the time. The first mockup of this app used 25 % and 60 % as its
colour thresholds and would have painted the entire real world green. The
absolute scale tops out at **100 per-mille** and the thresholds sit at 10 and 40.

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
which are correct and pay the 130 µs settling **twice** per channel — the probe
measured **16.1 Hz** that way. CE is a real SoC pin (**GPIO 53**), so
`board_nrf_scan.cpp` drives it directly and pays the settling once, exactly as
`flipper_subghz` owns GDO0. `StartReceive()` still runs once at the start to put
`PWR_UP` and `PRIM_RX` where they belong; after that the chip never leaves RX and
only CE moves. A `static_assert` ties the pin number to the driver's own.

**RX only, and it is a guarantee rather than an intention:** `EN_AA` is zero. With
auto-acknowledge on, the chip answers a matching packet with an ACK, which is a
transmission. Nothing in this app emits.

### The three cadences

The dwell is the only real knob, and it trades sensitivity against sweep rate.

Measured on hardware on 2026-09-22, app open, keyboard attached:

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
roughly another third of the sweep rate, and are not worth a second driver
today.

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
- **A waterfall row is 64 sweeps.** It was 32, and looking at it said otherwise:
  the absolute ceiling of 100 per-mille is 3.2 hits at 32 sweeps, so a nine-step
  ramp compressed into three and a busy channel speckled between dark blue, green
  and white from row to row. At 64 the ceiling is 6.4 hits. The cost is time
  resolution, and that is the trade the measurement forced.
- ~48 KB of ring and history, in **PSRAM** — internal `.bss` is what the boot DMA
  pool competes for.

## 5. The screens

**Landscape is the primary orientation**, as with sub-GHz and for the same
reason: the radio arrives with the keyboard, and the keyboard holds landscape.
Portrait works and is checked by `--smoke`, but almost nobody will see it.

- **Bars** answer *what is busy*. Height and colour are occupancy over the
  window; a **white cap** marks the channels that were busy in the **last**
  sweep, which the average cannot say. White is reserved for that cap — an
  earlier fourth colour tier painted saturated bars white too, and in the
  simulator a saturated channel and a live one became the same mark.
- **Waterfall** answers *when* it was busy, which is the only way to tell a
  microwave oven from a router. Newest row at the top. The canvas is **1:1 in Y**
  and stretched only in X by a whole number of pixels per channel: stretching
  rows onto a differently-sized plot gave some rows one pixel and their
  neighbours two, which turned a legible band into speckle. Rows nothing has been
  measured into yet are painted in the **card** colour, not the palette's black,
  because "not yet" and "empty" are different claims.
- **Tap a channel** to pin a cursor; the telemetry box then reads that channel
  instead of the peak. Tap it again to let go.
- **Options** (a sheet): window (100/300/1000 sweeps), cadence, colour scale and
  range. Sideways the four groups sit in two columns — stacked, the last one and
  the footnote fell off a 568 px screen and only a scrollbar said so.

### Absolute or auto

**Absolute** is the default, with thresholds calibrated on §2's measurement: under
1 % green, 1–4 % yellow, over 4 % red. A number keeps its meaning between
sessions and between rooms.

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
through another antenna, are not the nRF24's occupancy, so they never share the
bars' axis.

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
  pinned channel -- and keeps its three empty answers apart: no Wi-Fi receiver,
  nothing heard on 2.4 GHz, nothing over this channel.
- The lane exists only while there is something in it; with no networks the
  fixed W1/W6/W11 guides come back. Without networks to compare, the guides
  are the only reference the plot has.
- **The switch is the `Wi-Fi` chip on the bar sideways**, and a group in
  Options upright. As a fifth group in the landscape sheet it pushed the
  footnotes off a 568 px screen, and upright the bar has no room for a fifth
  chip.

**This app never asks for a scan.** The station's survey is *active*
(`esp_wifi_scan_start` with the default scan type: probe requests on every
channel), from a radio centimetres from the nRF24, so asking for one would
paint the board's own transmissions across the band being measured. Remote ID's
passive survey fills the table without transmitting.

Read the overlay as a list of suspects. A network over a busy channel is a
candidate, not a proof -- beacons are small and occupancy is traffic -- and a
hump with nothing over it is the interesting case: an oven, a video sender,
Zigbee.

**Checked on V1, 2026-10-07**, with the co-processor feeding the table: the peak sat on channel 77
(2477 MHz), and the telemetry named a network on Wi-Fi channel 13
(2462–2482 MHz) at −84 dBm, read back from the screen's labels over the console.

## 6. The gate

`.present` — the keyboard **or** the LR2021 (`board_lora_spectrum_available()`).
With neither, the tile is **absent**, not dimmed, and `os_core` sends the app
Home if the last of them goes while it is open. So there is deliberately **no
empty state for a missing radio**: it would be a screen nobody can reach. The
LoRa chip is identified by `svc_mesh` seconds after Home is drawn; the shell's
gate tick watches `board_lora_kind()` and brings the tile in then.

Which bands are offered follows the same answer (§8.2), and the app looks at it
once a second: pulling the keyboard with the LR2021 present keeps the app open
and moves an open keyboard band to the LR2021's equivalent, and plugging it in
moves a fine sub-GHz band back to the CC1101.

The module's power rail (`kTMixRfEn`, XL9555 IO0) is shared with the CC1101 and
is switched off when the expansion sleeps, so the scan stops with the screen.
Sub-GHz behaves the same way.

The chip is never `Deinit`'d: the SPI device belongs to LILYGO's driver object,
and tearing it down under our own driver is the exact trap the NFC port hit
(`NFC.md`). Stopping means CE low, out of RX, and `PowerDown`.

The nRF24 shares SPI with the CC1101, the ST25R3916 **and the LoRa radio**. At a
few hundred transactions a second it is the busiest user that bus has had; one
app runs at a time, but `svc_mesh` does not stop when an app opens. Within the
app, **one radio at a time**: picking a sub-GHz band stops the nRF24, and back.

**Band changes checked on V1, 2026-10-13:** repeated manual 2.4 GHz / panorama
changes in landscape Bars took 36–65 ms in the band-change callback; a 20 ms
LVGL heartbeat recorded no gap above 200 ms. The user confirmed fluid switching
after updating the device's `702105b-dirty` image to the current tree. The cause
of the earlier reported five-second pause was not isolated. Timing probes were
removed. The simulator regression now makes pointer-driven return trips in
Bars and Waterfall on both panels and orientations, including pause/resume.

## 7. Sub-GHz on the CC1101

The **band** chip (sideways; a group in Options upright) picks 2.4 GHz or one
of five CC1101 views. The CC1101 gives an RSSI in dBm per step, so these have a
real power axis, and three readings on it, kept by `components/spec_acc` (host
test: `test/host/test_spec_acc.c`, against a brute-force recount):

- **bars**, the last sweep;
- a **white mark**, the maximum held over 1, 3 or 10 s (Options) -- a remote is
  a burst a sweep can miss. Drawn only where it stands 12 dB over the floor:
  over plain noise the held maximum sits a few dB over the last sweep on every
  step, and drawn there it was a stipple across the band that meant nothing;
- a **dashed mark**, the floor each step learns, with the analyser's rules
  (SUBGHZ.md §4.5): a carrier that is always there is the floor of its step.

The waterfall maps −100…−40 dBm onto the thermal ramp: at −110 the clean floor
was the ramp's third step and the whole picture a flat blue.

### 7.1 The cost of a step, measured before anything was drawn

V1, 2026-10-07, with a session probe, the board's own carriers as references:
a clean step at **919 MHz (−91 dBm)** and a steady one at **920 MHz (−61 dBm)**,
hopped between with a growing wait, so a wait too short reads the *previous*
step's level.

- **Tuning was two calibrations a step.** The analyser's path strobes SCAL, and
  SRX calibrates again because every Flipper preset sets `MCSM0.FS_AUTOCAL`.
  The spectrum calibrates each step **once** at start, keeps FSCAL3/2/1, and
  hops by writing frequency and calibration together with autocal off
  (datasheet §28.2). What is left is **~250 µs a step**: four SPI transactions
  on a bus with no hardware CS, and the IDLE→RX settling.
- **The data rate, not the filter, set the RSSI's pace.** With the preset's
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
The fine-span rates below were measured on V1 (2026-10-07), the extended
panorama on 2026-10-13. RF sensitivity at its new edges has not been measured.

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
not the official Flipper firmware's narrower receive limits. The previous
281–348 / 387–464 / 779–928 MHz panorama had 392 steps and measured 4.9
sweeps/s on V1. The expanded plan retains the 750 kHz spacing and 812 kHz
filter, with extra samples at upper edges that fall between regular steps.
Its 532 readings fit a 576-step accumulator; the last band is not truncated.
The spectrum selects the 434 MHz antenna path from 378 MHz onward and the
868/915 MHz path from 749 MHz onward.

**281 MHz is below TI's 300**, and is used on purpose, as the analyser already
does: the Clemsa / Pujol gate remotes common in Spain sit at 287.8 and 290 MHz.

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
The canvas still scales by whole pixels. `--test-espectro` checks both
orientations, rotation, all six band edges and single carriers in every added
interval, including 962 MHz beyond the former 512-step ceiling. Both TFT and
AMOLED screenshots were checked (2026-10-12); these are UI and logic checks.

### 7.4 Checked with a known signal

A direct message from the T-Deck to the board (SFNarrow, 869.618 MHz) with the
868 band open and a 10 s hold: the peak moved to **869.550 MHz** and the held
maximum to **−23 dBm**, while the last sweep was back on the floor. Two
transmissions were on the air -- the T-Deck's message and the board's own
acknowledgement, centimetres from the CC1101 (−18 dBm measured from it on
2026-10-06) -- and this did not separate them. The peak sits 68 kHz from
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

### 8.1 Measured before anything was drawn

V1 TFT + LR2021 unit (serial 5C84308131), 2026-10-20, with a session probe
(removed): FSK receive, standby XOSC → frequency → continuous RX → read.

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
- **Range**: the LF path read real signals from 140 MHz to 1.1 GHz (LTE
  700–960 up to −61 dBm), the HF path from 1.5 to 2.75 GHz (Wi-Fi bursts to
  −44 dBm). The bands stop at the datasheet's 960 MHz and 2.5 GHz.
- Floor at 128 kHz: −105 to −125 dBm sub-GHz, −100 to −112 on the HF path.

### 8.2 Bands and who measures them

| Band | Range | Step | Filter | Steps | Sweeps/s (V1) |
|---|---|---|---|---|---|
| 2.4 GHz (dBm) | 2400–2500 MHz | 1 MHz | 1111 kHz | 101 | 20.0 |
| Panorama 150–960 | 150–960 MHz, unbroken | 2 MHz | 2222 kHz | 406 | 5.0 |
| 1.5–2.5 GHz | 1500–2500 MHz | 2 MHz | 2222 kHz | 501 | 4.2 |
| 315 MHz | 281–320 MHz | 200 kHz | 222 kHz | 196 | 10.4–10.6 |
| 433 MHz | 433.050–434.775 | 25 kHz | 59 kHz | 70 | 26.5–26.8 |
| 868 MHz | 863–870 MHz | 50 kHz | 111 kHz | 141 | 14.5–14.8 |
| 915 MHz | 902–928 MHz | 200 kHz | 222 kHz | 131 | 15.5–15.9 |

Every band reads 435–497 µs a step on V1 (2026-10-21), and in the last sweep
of each no step came back without a reading, band edges included. **Under the
59 kHz filter the floor reaches −126 dBm**, below what the accumulator's
`int8_t` holds: the first build counted those steps as no reading (12 of 70),
so a reading under −127 is now −127, the bottom of the range.

The filters are the chip's own, at or above the CC1101's; the wide ones are as
wide as the step, so nothing between steps goes unheard. A one-segment axis
carries landmarks instead of the step footnote: the antenna bands under the
panorama, W1/W6/W11 under 2.4 GHz, GNSS L1 and the LTE 1800/2100 downlinks
(bands 3 and 1) and the ISM band under 1.5–2.5 GHz.

**The keyboard's radios come first** wherever both could measure a band,
because lending the LR2021 stops Meshtastic (§8.3) and the CC1101 and nRF24 do
not. So:

| Hardware | Bands |
|---|---|
| Keyboard only | as before: 2.4 GHz (nRF24), 315/433/868/915 and the panorama (CC1101) |
| LR2021 only | 2.4 GHz, 315/433/868/915, Panorama (150–960) and 1.5–2.5 GHz, all LR2021 |
| Both | the keyboard's, plus *2.4 GHz · dBm*, *150–960 MHz* and 1.5–2.5 GHz on the LR2021 |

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

The telemetry says **Meshtastic paused** under the chip's name only when
Meshtastic actually had the radio. **Checked on V1, 2026-10-20**: with
SFNarrow configured, broadcasts queued meanwhile were refused (telemetry,
status); after leaving the app the next telemetry went out (`sent`) and the
receive watchdog never had to re-arm. Frames meant for this node while the band
is open are not heard.

The labels of every band were read back from the screen over the console; the
board was locked, so no screenshot of it exists. Screens and the hardware
transitions are in the simulator (`--test-espectro` with
`AETHER_SIM_LORA=lr2021`), on both panels.

### 8.4 What a frame of the dBm view costs

Measured on V1, 2026-10-21, with a probe timing `lv_timer_handler`, the draw
calls, the PPA rotation and the touch read, and a 20 ms LVGL heartbeat whose
longest gap is the number below (Home: 25–28 ms).

**It was not the drawing.** With the view open and paused, the worst passes
(73–92 ms, about one a second) drew nothing: they were **touch reads**, taking
as long, and only while the LR2021 swept. The sweep task ran at priority 5 on
core 1 and kept something the touch read needs off that core; at priority 2
the reads take ≤ 14 ms and the sweep rate is unchanged (26.8 sweeps/s at 433).
Which task it starved was not isolated. The CC1101's sweep busy-waits the same
way and got the same priority, unmeasured — no accessory on this board.
(While lent, `board_lora_service` also no longer reads V1's expander over I2C;
that alone did not remove it.)

**The waterfall repainted itself whole** with `lv_canvas_set_px` on every new
row. It now writes RGB565 straight into the canvas buffer, moves the picture
down by the rows that arrived and draws only those. **The plot is invalidated
only when a sweep has arrived**, so a paused view or the panorama between its
sweeps redraws nothing.

| View, longest LVGL gap | Before | After | LVGL busy after |
|---|---|---|---|
| Bars: 433 / panorama / 1.5–2.5 | 91–128 ms | 55 / 65 / 75 ms | 39 / 30 / 31 % |
| Waterfall: 433 / panorama / 1.5–2.5 | 65–187 ms | 64 / 71 / 71 ms | 54 / 36 / 32 % |
| Paused | 95–100 ms | 28 ms | 8 % |

What is left, ~50 ms a frame, is drawing: 8–23 ms of rectangles (one to three
per column), ~4 ms of labels and 13–14 ms of PPA rotation for the plot's area.
A band change costs one full-screen frame, 110–180 ms, the same as opening an
app.

**Not measured**: absolute sensitivity at the band edges (no RF instrument;
the floors at the edges sit within the band's own spread); V2's LR2021 (same
backend, no board).
