# Receiving from apps: `os_rf.h`

`os_rf.h` lets an app receive with the board's sub-GHz radios -- the LoRa
chip (LR2021 or V1's SX1262) and the keyboard accessory's CC1101 -- and with
the co-processor's own Wi-Fi receiver. It is part of the app API from **1.2**
(**1.3** for IQ and PULSES, **1.5** for LORA, **1.6** for `os_rf_wifi_off()`,
**1.7** for the LR2021's IQ, [API versions](sdk/versions.md)), and the
built-in firmware uses the same calls. PULSES adds no names, so it brought no
new version: a firmware has it when `os_rf_info()` lists `OS_RF_PULSES` in
`modes`, and one without it refuses the mode with `OS_RF_E_MODE`. It receives only; nothing here
transmits.

Five modes:

- **PACKET**: FSK or GFSK at a bitrate, deviation and sync word the app
  chooses, a fixed number of bytes after the sync word. The app gets the raw
  bytes: no length field, CRC or whitening is applied.
- **FRAME**: frames of a protocol, decoded before the app sees them. Only
  **wireless M-Bus T1 and C1** (EN 13757-4, 868.95 MHz): on the LR2021 by
  its own wM-Bus modem, one mode at a time; on the SX1262 and the CC1101 by
  the firmware (`os_rf_wmbus.c`), T1 and C1 together if the app asks.
- **PULSES**: the demodulated signal as runs of one level, signed
  microseconds (positive high, negative low), cut into bursts by an RSSI
  squelch, for the app's own decoders in the manner of rtl_433 (§6).
- **IQ**: raw complex baseband (§5). From V1's ESP32-C6, 1850–2700 MHz at 80,
  40 or 16 MS/s, up to 16 384 samples a burst, at once or at times on the
  co-processor's clock. From the LR2021, 250 kS/s without a gap. The app does its own signal processing.
- **LORA**: LoRa packets with a header, on a frequency, bandwidth, sync word
  and polarity the app chooses, on up to four spreading factors at once (§7).

The layers: `components/os_rf` (sessions, the ring, validation, the wM-Bus
decoder, the PULSES burst assembler) over `components/board/board_radio*` (one receiver per chip). The
CC1101's lives in `board_subghz.cpp`, beside the Sub-GHz app's use of the
same chip.

## 1. Using it

```c
#include "os_rf.h"

os_rf_info_t info = {.size = sizeof info};
for (int i = 0; i < os_rf_count(); i++) {
    os_rf_info(i, &info);            /* name, modes, bands, limits */
}

os_rf_cfg_t cfg = {.size = sizeof cfg, .mode = OS_RF_FRAME,
                   .proto = OS_RF_PROTO_WMBUS, .proto_mode = OS_RF_WMBUS_C1};
os_rf_session_t *s;
if (os_rf_open(index, &cfg, &s) == OS_RF_OK) {
    os_chip_claim(info.os_chip, my_id, false);   /* the status bar names the holder */
    ...
}
```

A task of the app's own then reads records:

```c
os_rf_rec_t rec = {.size = sizeof rec};
uint8_t buf[512];
while (os_rf_read(s, &rec, buf, sizeof buf, 1000)) { ... }
```

- **One session per radio**, and the radios run at once: on V1 with the
  keyboard, a session on the LoRa chip and one on the CC1101, each with its
  own task and ring. A second `os_rf_open` on the same radio returns
  `OS_RF_E_BUSY`, and so does a radio that something else holds (the
  Sub-GHz app on the CC1101, for example).
- **Opening on the LoRa chip pauses Meshtastic** (`info.pauses_mesh`) until
  the session closes; that is the chip's lending rule
  (`board_lora_lend.h`).
- **Records**: `STARTED` (each time the radio starts or retunes, with its
  frequency), `PACKET`, `FRAME`, and a last `STOPPED` with a status when the
  radio goes away (the keyboard pulled, the chip failing). Each carries a
  microsecond time, the frequency, RSSI in half-dB steps and the chip's LQI;
  a `FRAME` also says which wM-Bus mode it came in (`proto_mode`).
- **A ring between the radio and the app**, 64 KiB unless `cfg.ring_bytes`
  says otherwise (4 KiB to 1 MiB, in PSRAM). When the app reads too slowly
  the newest records are dropped and counted: the next record that fits says
  how many in `lost`, and `os_rf_stats()` keeps the totals.
- **`os_rf_tune()`** moves an open session to another frequency in the same
  band (a stop and restart, with a new `STARTED`).
- **Validation names the problem**: `OS_RF_E_FREQ`, `_BITRATE`,
  `_DEVIATION`, `_BW`, `_SYNC`, `_LENGTH`, `_PROTO`, `_SF` or `_MODE`, against the
  limits `os_rf_info()` gives for that radio.
- **The structures carry their size.** An app sets `.size`; a firmware with a
  longer structure fills only what the app knows.
- **What an app leaves open is closed** when it exits, after its tasks are
  stopped (EXTERNAL-APPS §7). Claiming the chip is the app's, like the walkie:
  the shell drops its claims when it closes.

An app that needs a radio says so in its manifest: `radio` (a radio with
PACKET: any sub-GHz one), `wmbus` (a radio with the wM-Bus FRAME mode, which
all of those have), `pulses` (a radio with PULSES), `lora` (a LoRa chip, which has LORA) or `iq` (the co-processor's bursts; an app for the LR2021's asks for `radio` and looks for its rate) (EXTERNAL-APPS §6).

## 2. The radios

| | LR2021 | SX1262 (V1) | CC1101 (keyboard) |
|---|---|---|---|
| Modes | PACKET, FRAME (wM-Bus T1 or C1), PULSES, LORA, IQ | PACKET, FRAME (wM-Bus T1, C1 or both), PULSES, LORA | PACKET, FRAME (wM-Bus T1, C1 or both), PULSES |
| Bands | 150–960 MHz | 150–960 MHz | 300–348, 387–464, 779–928 MHz |
| Modulation | FSK, GFSK BT 0.5, BT 1.0 | FSK, GFSK BT 0.5, BT 1.0 | FSK, GFSK BT 0.5 |
| Bitrate | 600–300 000 | 600–300 000 | 600–250 000 |
| Packet | 1–512 bytes | 1–255 bytes | 1–255 bytes |
| Sync word | 1–8 bytes | 1–8 bytes | 2 bytes |
| Bitrate tolerance (`bitrate_tol_ppm`) | 0: must match | ±2 % | −2 … +4 % |
| PULSES | OOK, 8 µs; FSK, 4 µs (16 µs at ≤ 12 kHz deviation) | OOK, ~83 µs | OOK and FSK, 1 µs |
| LORA spreading factors at once | 4 | 1 | – |
| Pauses Meshtastic | yes | yes | no |

**The receive filter**, when the app gives none, is 1.5 × Carson
(2 × deviation + bitrate), and at least Carson + 14 kHz; each chip then takes
its nearest setting at or above it. For 100 kbps at ±50 kHz that is 307 kHz on
the LR2021 and 325 kHz on the CC1101; for 4800 bps at ±2.4 kHz, 24 kHz.

## 3. How each chip is driven

**LR2021, PACKET.** 8-bit preamble, no preamble detector, implicit (fixed)
length, CRC and whitening off; the sync word right-aligned in the chip's
eight bytes, sent MSB first. The low-frequency path with boost mode 7, a
front-end calibration at the frequency, and continuous receive. The chip
hands bytes over while the packet is still arriving (247 of 255 before
RX_DONE), so the session drains its FIFO every millisecond and a 512-byte
packet never needs more than ~20 bytes of it.

**LR2021, FRAME.** The chip's wM-Bus modem, format A, automatic receive
filter, a 48-bit preamble with detection. It hands over a frame from its
C field, without the L field and the block CRCs, with a bit per block whose
CRC failed (`crc_bad`; all bits when the length was wrong). The frame bytes
are as the meter sent them: decrypting is the app's.

**SX1262 and CC1101, FRAME.** A PACKET receiver at 100 kbps, ±50 kHz,
waiting for `0x54 0x3D` and taking 255 bytes after it (T1 is 100 kchip/s
at ±50 kHz, C1 100 kbps at ±45 kHz: one setting hears both). Both modes
send that sync word; what follows tells them apart. C1 continues with
`0x54 0xCD` (format A) or `0x54 0x3D` (format B), then NRZ bytes; T1
continues straight with 3-of-6 symbols, and `0x54` is not one. The
session's task decodes each packet before it reaches the ring: 3-of-6 for
T1 (high nibble first), then the blocks of format A (10 bytes and 16, each
with its CRC) or B (one CRC per 126 bytes), out as the LR2021's modem gives
them: from the C field, no L or CRCs, `crc_bad` per block, zeros where the
packet ended. A packet whose first block fails (the header) is dropped, so
the sync word's false starts never reach the app. Format B is decoded but
no meter here sends it, so it is checked by host tests alone.

**SX1262 (V1 only).** 16-bit preamble, an 8-bit preamble detector, fixed
length, boosted receive, image calibration across ±5 MHz of the frequency.
It keeps the first 255 bytes of anything longer.

**CC1101.** Flipper's FM476 preset first (through the ported stack's seam),
then the packet registers: fixed length, no CRC or whitening, GDO0 on the
sync word, and a bit-synchronisation limit of ±6.25 % (BSCFG). Its FIFO is
read every millisecond, never down to its last byte before the packet ends
(the chip's errata). The antenna switch follows the frequency.

## 4. Measured

V1 with the LR2021 and V1 with the SX1262 and the keyboard, about a metre
apart, stock antennas, through `os_rf.h` itself:

| What | Result |
|---|---|
| LR2021 FRAME T1, frames the SX1262 sent | 6 of 6, bytes as sent, −55 dBm |
| LR2021 FRAME C1, neighbours' meters (20–30 m, walls) | 14 frames in 90 s from Techem meters (`68 50`, L = 110), 9 with every block CRC good (−71 to −89 dBm), the rest down to −98 dBm |
| SX1262 PACKET, 100 kbps ±50 kHz, 255 bytes from the LR2021 | 20 of 20 clean |
| CC1101 PACKET, the same, at 99 975 bps | 18 of 20 clean; one taken by a false sync just before it |
| Three radios at once for 180 s, neighbours' meters: SX1262 C1 and CC1101 T1+C1 on one board, the LR2021's modem C1 on the other | SX1262: 25 frames, 20 clean (−68 to −96 dBm). CC1101: 10 frames, 6 T1 and 4 C1, 4 clean. LR2021: 21 frames, 15 clean. The 13 frames that the decoder and the LR2021's modem both took clean are the same bytes |
| CC1101 T1+C1, raw, 150 s, beside the LR2021's modem in T1 | 162 packets after the sync word, 4 frames with every CRC good (3 T1 from Techem heat meters, 1 C1); the modem in T1, 34 frames, 1 clean |
| A full ring (simulator) | records dropped, counted in `lost` and in the stats |
| Opening, closing | 0.1–0.6 ms to open; to close, 2 ms the CC1101, 13 ms the LR2021, 36 ms the SX1262 |

**Short sync words catch noise.** A 16-bit sync word starts a packet on
noise about once every 3–7 s on the LR2021 and 1.7 times a second on the
CC1101; such a packet is bytes of noise at a low RSSI, and a packet that
arrives while one is being taken is lost. A longer sync word, or a check in
the app, is the cure: with a 64-bit sync word none came in 20 s.

**The LR2021's generic FSK receiver does not follow the bit clock.** A
transmitter 250 ppm off (a CC1101 at its real 99 975 bps against
100 000) corrupts the packet from about byte 100; at the exact rate it is
clean. Packets from the SX1262 corrupt from about byte 60 even at the same
nominal rate and at ±500 ppm, through `os_rf.h` and through a bare receive
loop alike, while the LR2021's wM-Bus modem takes the SX1262's frames
cleanly; why is not established. `bitrate_tol_ppm` is 0 on the LR2021 for
this reason. wM-Bus does not depend on it: its modem tolerates −1 to +2 %.

Host tests: `test/host/test_board_radio_calc.c` (CC1101 register values
against SmartRF Studio's, filter choices, the LR2021 filter table) and
`test/host/test_os_rf.c` (the ring against a model, validation per chip,
the wM-Bus decoder: the CRC against its catalogue check value, T1 from
rtl-wmbus's 3-of-6 coder, formats A and B, a T1 and a C1 packet off the
air against a decoder written apart, and 20 000 noise packets). The
simulator's `--test-rf` (in `test/ui/run.sh`) runs the API against
`sim/radio_sim.c`, which makes up a meter frame every 2 s (as the modem
gives it, or on the wire for the decoder) and noise packets, and opens the
SX1262 and the CC1101 at once.

## 5. IQ: raw samples

### The co-processor's bursts

The last radio in the list on V1 is `OS_RF_CHIP_C6`, "ESP32-C6": the
co-processor's Wi-Fi receiver, its baseband copied raw into its own RAM
([ESPECTRO §10](apps/ESPECTRO.md)). It takes `OS_RF_IQ` only. V2 and AIR do
not list it (the C5's capture is owed, ROADMAP).

```c
os_rf_cfg_t cfg = {.size = sizeof cfg, .mode = OS_RF_IQ,
                   .freq_hz = 2147600000u,      /* the centre, to the kHz */
                   .iq_rate_hz = 16000000u,     /* one of info.iq_rate_hz */
                   .iq_samples = 16384,         /* up to info.iq_samples_max */
                   .iq_period_ticks = 80000,    /* every 5 ms; 0: back to back */
                   .iq_gain = 60};              /* OS_RF_IQ_GAIN_AGC, or 1..79 */
```

- **A record is a burst**: `OS_RF_REC_IQ`, `iq_samples` pairs of `int16` I
  and Q, ten bits of range, the spectrum the right way up (the chip delivers
  it mirrored; the firmware undoes that). The converter's DC offset (tens of
  counts) and the LO's leak at the centre are left in: remove them first.
  `iq_t` is the trigger on the co-processor's 16 MHz clock (at 16 MS/s one
  tick is one sample), with the burst's gain span and clipped samples.
- **The rates and what each is good for**, from ESPECTRO §10.2:

  | `iq_rate_hz` | Filter | Flat (`iq_flat_hz`) | Longest burst |
  |---|---|---|---|
  | 80 MS/s | code 12 | ±18 MHz | 205 µs |
  | 40 MS/s | the PHY's own | ±10 MHz | 410 µs |
  | 16 MS/s | code 60 | ±5 MHz | 1.024 ms |

- **Up to 4092 samples a session opens at once; more** (to 16 384, the
  engine's own limit) **power-cycles the co-processor first**, about 2.1 s,
  because a longer burst needs 64 KiB of its RAM that the scanner otherwise
  uses (COPROCESSOR §14).
- **Timed bursts.** With `iq_period_ticks` the bursts fall on a grid of the
  co-processor's clock: the first as soon as it can, the rest every period
  from it. `os_rf_iq_at()` moves the grid: an app that found where something
  starts in one burst (`iq_t` + the sample index) asks for the next ones
  there. A burst whose time has gone by is not taken late; it is counted in
  `lost`, as is one on the grid the app had no room for (back to back, the
  next burst simply waits for room). Reading a burst out over the
  link takes 25–45 ms, so a period shorter than that loses most of them.
- **While a session is open the co-processor does nothing else**: no
  Remote ID, no Bluetooth scan, and Espectro's co-processor source cannot
  start. It does not open (`OS_RF_E_BUSY`) while the Wi-Fi station is on or
  the sweep runs. An app that finds `os_rf_wifi_on()` can offer a button that
  calls `os_rf_wifi_off()`: it holds the system's Wi-Fi
  off, whatever the setting says, until the app closes; the setting is not
  touched, so the network comes back by itself. The session may be opened right
  after; it waits for the station to leave the link. A co-processor pinned to an image without the long mode
  stops the session with `OS_RF_E_SAMPLES` (more than 4092) or `_MODE` (a
  period).
- **The ring holds bursts**: four by default, `ring_bytes` / (4 ×
  `iq_samples`) otherwise, at most 256. The samples are copied with no lock
  held (a 64 KiB copy inside one would stop interrupts on core 1 for about a
  millisecond).

**Measured on V1** through `os_rf.h`: a burst of 16 384 at 16 MS/s and its
reads in 43–46 ms; a timed trigger 33 ticks after its time, every burst.
An LTE cell's PSS (B1, 2147.6 MHz, PCI 152) found in one burst and the grid
moved onto it with `os_rf_iq_at()`: on a 55 ms grid every burst then held
it at its predicted sample, drifting 0.9 sample a burst (the two clocks are
1 ppm apart). Its MIB decodes off-board from such bursts (ESPECTRO §10.5).

### The LR2021's stream

Where the LoRa chip is an LR2021 it lists `OS_RF_IQ` too, at one rate:
250 kS/s, flat to ±100 kHz, on any frequency it tunes. The co-processor is
always the last of the list and the only one with the fast rates, so an app
looks for the `iq_rate_hz` it needs.

```c
os_rf_cfg_t cfg = {.size = sizeof cfg, .mode = OS_RF_IQ,
                   .freq_hz = 956400000u,
                   .iq_rate_hz = 250000u,
                   .iq_samples = 4096,          /* 16 ms; up to 65 536 */
                   .iq_period_ticks = 16384,    /* 4 ticks a sample: no gap */
                   .ring_bytes = 512 * 1024,    /* half a second */
                   .iq_gain = 11};              /* the chip's step, 1..13 */
```

- **The chip streams; the firmware cuts it into bursts** (`os_rf_cut.c`).
  `iq_t` counts samples on a 1 MHz clock, four ticks each, so the place of any
  sample is exact, whatever was lost before it. A period of one burst's length
  makes them one stream.
- **Samples are `int16` with the chip's eight bits times four.** The spectrum
  is the right way up; there is a small DC offset.
- **`rssi_x2` is the chip's own reading** in the filter, every 10 ms. The
  samples cannot say how strong a signal is: their level is held about even.
- **A new `STARTED`** comes with every `os_rf_tune()` and whenever the stream
  is cut and starts over by itself; the clock starts over with it. A place in
  one stream is nothing in the next.
- **Tuning takes some 145 ms**, a reset and a calibration of the front end
  included. That calibration hears the antenna, and the chip refuses it beside
  a strong station (`0x0123`, error −4): next to a town's cells, nearly every
  time from 936 to 952 MHz. It is then done 16, 32 or 48 MHz lower. Measured on
  V1 over the 174 channels of the 900 MHz band: 46 calibrated in place, 81
  16 MHz lower, 47 32 MHz lower, and every one started.
- **It pauses Meshtastic** and is `os_chip` `OS_CHIP_LORA`, as the chip's other
  modes. The Wi-Fi and the co-processor go on.

## 6. PULSES: level runs for the app's decoders

```c
os_rf_cfg_t cfg = {.size = sizeof cfg, .mode = OS_RF_PULSES,
                   .freq_hz = 433920000u,
                   .pulse_mod = OS_RF_PULSE_OOK, /* FSK: info.pulse_mods says */
                   .pulse_gap_us = 0,            /* 0: 10 ms, 1 ms .. 1 s */
                   .pulse_squelch_db = 0,        /* 0: 8 dB over the floor */
                   .pulse_min_us = 0,            /* runs shorter join the one before */
                   .pulse_max = 0};              /* 0: 4096 runs a record */
```

- **A record is a burst**: `OS_RF_REC_PULSES`, `int32` runs, positive for
  the high level (carrier on in OOK, the upper frequency in FSK), negative
  for the low. Two runs of one level never follow each other. `rssi_x2` is
  the burst's peak, `noise_x2` the floor it was measured against. A burst
  longer than `pulse_max` comes in records of `pulse_max` runs, each but the
  last with `pulse_more` set. `pulse_dropped` counts runs the radio's own
  buffer lost before the session took them.
- **The squelch.** The session learns the floor from the radio's RSSI: it
  follows any reading down at once and climbs back 1 dB a second while no
  burst is open, so one quiet reading does not leave it open to the next
  noise. A burst opens when the RSSI reaches the floor + `pulse_squelch_db`,
  with up to 128 runs from before that (minus the quiet that led into them),
  so the frame's first pulses, heard before the RSSI settled, are kept.
- **A burst ends** at a low run as long as `pulse_gap_us` (the run is cut to
  the gap and kept, so the app sees how it ended), or once the RSSI has been
  under the squelch for that long (FSK on the CC1101, whose slicer never goes
  quiet; the LR2021's does), or
  when the radio sends nothing for the gap.
- **Each chip's own receiver** makes the runs:
  - **CC1101**: Flipper's presets (OOK at ≤ 270 kHz filter → `OOK270`, else
    `OOK650`; FSK at ≤ 12 kHz deviation → `FM238`, else `FM476`), the slicer
    out on GDO0 and timed by the P4's RMT at 1 µs, with none of the Sub-GHz
    app's filtering: a 50 µs half-bit survives.
  - **LR2021**: its OOK demodulator, sampled every 8 µs
    (`board_lora_ook_rx_start`). In FSK, a discriminator on the P4 over the
    250 kS/s stream of §5 (`board_lora_fsk_rx_start`), so an IQ session and an
    FSK one exclude each other; `deviation_hz` 0 takes FM476's 47.6 kHz. A
    50 µs half-bit survives as long as `pulse_min_us` is under it. Costs, reach
    and what was decoded: [SUBGHZ §8.6](apps/SUBGHZ.md#86-the-lr2021-in-fm).
  - **SX1262**: the RSSI against a threshold, read every ~83 µs
    (`board_sx1262_ook_rx_start`): pulses shorter than ~170 µs are not
    resolved.
- **The Sub-GHz app and a PULSES session exclude each other** on a chip:
  whichever has it first keeps it, and the other gets `OS_RF_E_BUSY` (the
  Sub-GHz app, its "busy" screen).
- **Validation**: a gap outside 1 ms–1 s, a squelch above 60 dB, a minimum
  above 10 ms or a `pulse_max` outside 16–16 384 return `OS_RF_E_PULSE`; a
  modulation the radio lacks, `OS_RF_E_MODE`. The ring must hold two records
  of `pulse_max` runs (`OS_RF_E_ARG` otherwise).

Measured through `os_rf.h` on the two V1 boards about a metre apart, each
radio receiving a Nexus-TH frame (rtl_433's layout, ten repeats) that the
other board transmitted five times with OOK at 433.92 MHz:

| Receiver | Floor | Frame | Bursts | Decoded |
|---|---|---|---|---|
| LR2021, external antenna | −118 to −120 dBm | −44 dBm | 5 of 5 | 5 of 5, with `pulse_min_us` 200 |
| CC1101 | −86 dBm | −29 dBm | 5 of 5 | 5 of 5, pulses within ±30 µs |
| SX1262 | −110 to −117 dBm | −63 dBm | 5 of 5 | 5 of 5, pulses ~70 µs long |

With nothing on the air the LR2021 opened no burst in 20 s. **The LR2021's
OOK slicer chatters in the gaps of a strong signal**: 16–150 µs pulses fill the
1000 and 2000 µs gaps (bursts of 1700–2200 runs for a 743-run frame);
`pulse_min_us` 200 folds them back and the bursts come out at 725–745 runs.
The cause is not established: the leak of the CC1101's off level a metre
away would do it. A transmission with a pause longer than the gap arrives
as two bursts (the LR2021's own transmit pauses that way). Host tests
(`test/host/test_os_rf.c`) check the assembler against a Nexus-TH frame laid
out from rtl_433's `nexus.c` behind slicer noise, the squelch's edge, the FSK
close, the joins, `pulse_more` and the floor's climb. The simulator sends
that Nexus frame at −60 dBm every `AETHER_SIM_RF_MS` (4 s) amid noise.

## 7. LORA: packets of other LoRa networks

```c
os_rf_cfg_t cfg = {.size = sizeof cfg, .mode = OS_RF_LORA,
                   .freq_hz = 869525000,             /* LoRaWAN's RX2 in Europe */
                   .bw_hz = 125000,
                   .sync = {0x34}, .sync_bits = 8,   /* LoRaWAN's; 0x12 is LoRa-APRS's */
                   .lora_sfs = 0xF << 9,             /* SF9 to SF12 */
                   .lora_invert_iq = 1};             /* what a gateway sends */
```

Each `OS_RF_REC_LORA` record is one packet's payload with its spreading
factor, RSSI and SNR. `rssi_x2` is the signal's own strength, below the
noise's when the SNR is negative. A packet whose header or CRC failed is only
counted (`os_rf_stats_t.bad`). LoRaWAN downlinks carry no CRC, so an app that
hears them checks what it can of the content.

- **Spreading factors.** `info.lora_sf_count` says how many the chip hears at
  once: four on the LR2021, one on the SX1262, where an app takes turns. On
  the LR2021 the lowest one asked for is the main detector and the others are
  its side detectors, which the chip allows no more than four above it, at
  most three factors at 500 kHz and two there from SF10 up; anything else is
  `OS_RF_E_SF`.
- **Low data rate optimisation** follows the standard rule, a symbol
  longer than 16 ms (SF11 and SF12 at 125 kHz), per spreading factor.
- **Implicit-header packets are not heard**: length and coding rate come from
  the header.
- **The LR2021 cannot always say the coding rate or whether there was a
  CRC.** Its packet status ORs both fields over every packet received since
  the chip was reset: with an SX1262 sending 4/5, 4/6, 4/7 and 4/8 in turn it
  reads 1, 3, 3, 7, and the CRC bit stays set on packets sent without one.
  Clearing the statistics, going to standby, and setting the packet or
  modulation parameters again do not empty it, and neither does closing and
  opening the session. So `lora_cr` is 0 (not known) unless the value can only
  be one rate, and `lora_crc` is 0 (none) or 2 (not known), never 1. The
  packets themselves are not affected: a bad CRC is still reported as such.
  The SX1262 reports both for each packet.

Measured on two V1 boards indoors, each with an external antenna, through
`os_rf.h`:

| What | LR2021 | SX1262 |
|---|---|---|
| The other board's packets at 433.6 MHz | SF9 to SF12, four at once, bytes as sent | SF12, bytes as sent |
| LoRa-APRS at 433.775 MHz, SF12 | real stations, −120 to −121 dBm, SNR −13.5 to −14.75 dB | real stations, −126 to −127 dBm, SNR −9 to −10 dB |
| 869.525 MHz inverted, sync word 0x34 | 32 and 44 bytes at −114 dBm | 15 to 48 bytes, −110 to −125 dBm |
| After closing | Meshtastic has the chip back | the same |

Host tests (`test/host/test_board_radio_calc.c`, `test/host/test_os_rf.c`)
check the validation per chip, the side detectors' limits, the low data rate
rule and the status decoding against the values read on the board. The
simulator sends LoRaWAN-shaped downlinks across the factors asked for, one in
seven with a bad CRC.
