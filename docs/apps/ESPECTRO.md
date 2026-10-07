# Espectro — 2.4 GHz occupancy on the nRF24L01+

Status lives in [ROADMAP.md](../ROADMAP.md). This is the *why*.

The keyboard accessory carries an nRF24L01+ beside the CC1101 and the ST25R3916.
It is a 2.4 GHz transceiver, not a spectrum analyser, and the difference is the
whole design.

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

`.needs_keyboard` — the tile is **absent**, not dimmed, without the accessory,
and `os_core` sends the app Home if the accessory is unplugged while it is open.
So there is deliberately **no empty state for a missing radio**: it would be a
screen nobody can reach.

The module's power rail (`kTMixRfEn`, XL9555 IO0) is shared with the CC1101 and
is switched off when the expansion sleeps, so the scan stops with the screen.
Sub-GHz behaves the same way.

The chip is never `Deinit`'d: the SPI device belongs to LILYGO's driver object,
and tearing it down under our own driver is the exact trap the NFC port hit
(`NFC.md`). Stopping means CE low, out of RX, and `PowerDown`.

The nRF24 shares SPI with the CC1101, the ST25R3916 **and the LoRa radio**. At a
few hundred transactions a second it is the busiest user that bus has had; one
app runs at a time, but `svc_mesh` does not stop when an app opens.
