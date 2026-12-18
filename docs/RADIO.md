# Receiving from apps: `os_rf.h`

`os_rf.h` lets an app receive with the board's sub-GHz radios: the LoRa chip
(LR2021 or V1's SX1262) and the keyboard accessory's CC1101. It is part of the
app API from **1.2** ([APPS-SDK §6](APPS-SDK.md)), and the built-in firmware
uses the same calls. It receives only; nothing here transmits.

Two modes, both measured on the boards below:

- **PACKET**: FSK or GFSK at a bitrate, deviation and sync word the app
  chooses, a fixed number of bytes after the sync word. The app gets the raw
  bytes: no length field, CRC or whitening is applied.
- **FRAME**: a protocol the chip decodes itself. Only **wireless M-Bus T1 and
  C1** (EN 13757-4, 868.95 MHz) on the **LR2021's** own wM-Bus modem.

The layers: `components/os_rf` (sessions, the ring, validation) over
`components/board/board_radio*` (one receiver per chip). The CC1101's lives
in `board_subghz.cpp`, beside the Sub-GHz app's use of the same chip.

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

- **One session at a time**, on the whole board. A second `os_rf_open`
  returns `OS_RF_E_BUSY`, and so does a radio that something else holds (the
  Sub-GHz app on the CC1101, for example).
- **Opening on the LoRa chip pauses Meshtastic** (`info.pauses_mesh`) until
  the session closes; that is the chip's lending rule
  (`board_lora_lend.h`).
- **Records**: `STARTED` (each time the radio starts or retunes, with its
  frequency), `PACKET`, `FRAME`, and a last `STOPPED` with a status when the
  radio goes away (the keyboard pulled, the chip failing). Each carries a
  microsecond time, the frequency, RSSI in half-dB steps and the chip's LQI.
- **A ring between the radio and the app**, 64 KiB unless `cfg.ring_bytes`
  says otherwise (4 KiB to 1 MiB, in PSRAM). When the app reads too slowly
  the newest records are dropped and counted: the next record that fits says
  how many in `lost`, and `os_rf_stats()` keeps the totals.
- **`os_rf_tune()`** moves an open session to another frequency in the same
  band (a stop and restart, with a new `STARTED`).
- **Validation names the problem**: `OS_RF_E_FREQ`, `_BITRATE`,
  `_DEVIATION`, `_BW`, `_SYNC`, `_LENGTH`, `_PROTO` or `_MODE`, against the
  limits `os_rf_info()` gives for that radio.
- **The structures carry their size.** An app sets `.size`; a firmware with a
  longer structure fills only what the app knows.
- **What an app leaves open is closed** when it exits, after its tasks are
  stopped (EXTERNAL-APPS §7). Claiming the chip is the app's, like the walkie:
  the shell drops its claims when it closes.

An app that needs a radio says so in its manifest: `radio` (any radio here)
or `wmbus` (a radio with the wM-Bus FRAME mode) (EXTERNAL-APPS §6).

## 2. The radios

| | LR2021 | SX1262 (V1) | CC1101 (keyboard) |
|---|---|---|---|
| Modes | PACKET, FRAME (wM-Bus T1, C1) | PACKET | PACKET |
| Bands | 150–960 MHz | 150–960 MHz | 300–348, 387–464, 779–928 MHz |
| Modulation | FSK, GFSK BT 0.5, BT 1.0 | FSK, GFSK BT 0.5, BT 1.0 | FSK, GFSK BT 0.5 |
| Bitrate | 600–300 000 | 600–300 000 | 600–250 000 |
| Packet | 1–512 bytes | 1–255 bytes | 1–255 bytes |
| Sync word | 1–8 bytes | 1–8 bytes | 2 bytes |
| Bitrate tolerance (`bitrate_tol_ppm`) | 0: must match | ±2 % | −2 … +4 % |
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
`test/host/test_os_rf.c` (the ring against a model, validation per chip).
The simulator's `--test-rf` (in `test/ui/run.sh`) runs the API against
`sim/radio_sim.c`, which makes up a meter frame every 2 s and noise packets.
