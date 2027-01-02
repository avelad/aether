# Measurements

What was measured or seen on a board, and how. It is here so that nobody has to
measure it twice, and so that what does not work is not tried again. The reasons
behind the design are in the public documents; the figures that carry a decision are
repeated there.

**V1-A** is the V1 with the SX1262, the AMOLED panel and the keyboard. **V1-L** is the
one with the LR2021 and the TFT panel. Nothing here was measured on V2 or the AIR.

- [Power](#power) · [Memory and tasks](#memory-and-tasks) · [Buses and pins](#buses-and-pins) · [Card, USB and network](#card-usb-and-network)
- [Screens and apps](#screens-and-apps)
- [Antennas](#antennas) · [LR2021](#lr2021) · [SX1262](#sx1262) · [CC1101](#cc1101) · [nRF24](#nrf24) · [Co-processor as a receiver](#co-processor-as-a-receiver)
- [What the radio apps hear](#what-the-radio-apps-hear)
- [Tried, and does not work](#tried-and-does-not-work)
- [How to measure](#how-to-measure)

## Power

V1-A. The board's own BQ27220 measures the system: on battery alone, `Current()` and
`Voltage()` are the system's draw. States stepped through by the firmware with
the USB cable unplugged (20 s to settle, then 40 one-second samples each; the
spread within a window was 1–3 mA). Pack ~3.85 V, brightness 100 %, the lock
screen showing. `Current()` agrees with the pack: SoC fell 8 % of 1000 mAh in
13.5 min at a mean ~400 mA.

| State | mA | W | vs. its baseline |
|---|---:|---:|---|
| Screen off, everything off | 164 | 0.63 | the floor |
| Screen on, everything off | 366 | 1.43 | screen ≈ +200 mA |
| + Ethernet driver on, no cable | 365 | 1.43 | ≈ 0 |
| + Meshtastic receiving (SX1262) | 371 | 1.45 | +5 |
| + Bluetooth (co-processor, BLE ear) | 445 | 1.72 | +79 |
| + Remote ID (both ears) | 455 | 1.76 | +89 |
| + Wi-Fi on, not associated (survey) | 460 | 1.77 | +94 |
| Remote ID + Meshtastic + Ethernet, screen on | 468 | 1.79 | |
| Remote ID + Meshtastic + Ethernet, screen off | 258 | 0.99 | |

Charging, the gauge reads about 138 mA at a reported 100 % (4.16 V, the end of the
taper). What follows from these figures is in [HARDWARE §6.1](../HARDWARE.md).

## Memory and tasks

- **A plain task stack can land in LP RAM**, and every access to it is then about 100
  times slower: an SPI transaction takes 470 µs instead of 83, and a TLS connection
  6–9 s instead of about 1. Where it lands changes from one start to the next. Ask for
  PSRAM (`xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM)`), or for
  `MALLOC_CAP_DMA` when it must be fast internal memory;
  `heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)` counts LP RAM.
- **An SPI buffer that is not whole 64-byte cache lines** costs a bounce buffer, some
  135 µs a transfer.
- **DMA memory can be exhausted with 4 KB free**: the largest block is then under 200
  bytes and no aligned buffer fits. Taking every block in halving sizes provokes it at
  once; leaving the board on for hours does not.
- **Memory over 3 h 10 min** with Remote ID, Meshtastic and the scanners on: one start,
  no panic; 152.1 KB internal and 113.8 KB of DMA memory free, flat from the first
  minute; PSRAM within 1.3 KB; the least stack left was 1452 bytes, in `mesh_rx`. 487
  packets heard, none malformed; the longest silence was 159 s, against 166 s on a
  second node beside it.
- **PSRAM is not executable** with ESP-IDF's memory protection on, so card apps run
  from an alias of their pages. The task that loads one needs an internal stack, since
  loading turns the caches off.
- **Exporting everything to card apps** (all of LVGL, `os_*` and FreeRTOS, 3045 names)
  would add 220 KB to the image; exporting what is already linked, about 50 KB.

## Buses and pins

- **After an I2C address does not answer, the next read can report success with no
  data.** The buffer keeps what it had. Fill it with a known value before believing a
  strange reading.
- **The radio's interrupt shares its line with the touch controller** on V1 (XL9535
  INT, GPIO 5): a finger dragged for 30 s makes about 2,150 edges. Whoever reads the
  expander's inputs acknowledges for everyone.
- **The keyboard's drivers still say "ready" after it is unplugged.** Ask the chip:
  three failures mean it is gone. Releasing the driver leaves the detect pin pulled up,
  which reads as attached for ever, so it is set again each time.
- **The Ethernet chip reads its mode from pins at reset.** Removing the driver leaves
  them pulled up and the next start comes without auto-negotiation; the pins are
  released before every reset.
- **A card without power can keep answering** through its data lines, and
  `stat("/sdcard")` never fails.

## Card, USB and network

- **Wi-Fi from the P4** goes from 3–7 KB/s to 2.1–2.4 MB/s on a local network with the
  co-processor's Wi-Fi buffers sized for a station, its modem sleep off, faster
  checksums on the link and deeper queues. Ethernet reaches 6.1 MB/s with 30 receive
  descriptors of 768 bytes; with 20 of 512 it loses frames.
- **Installing over USB**: 7.1 MB in 37–47 s at 3 Mbaud, and back in about 8 s. The
  serial interrupt must not run on LVGL's core, or bytes are lost.
- **Flashing an image to the first slot does nothing while the other is active**: write
  `ota_data_initial.bin` too. And esptool does not check that an image fits its slot.

### Installing updates

Driven through `os_update`'s own calls (the ones the screen makes) from the
serial console, with the files copied to `/update` over the serial port and
checked by SHA-256 on the card. Two P4 builds told apart by version
(A, B), and a co-processor build other than the one they carry.

| Path | Result |
|---|---|
| Corrupt copy (one byte flipped mid-image) | `OS_UPD_E_CORRUPT` after hashing 5.1 MB in 5.4 s; the other slot untouched |
| Another board's image (a V2 header) | listed as not compatible |
| System + co-processor | verify 5.6 s, write 5.1 MB in **58–84 s**, restart into the other slot, confirmed ("rollback cancelled"); the sync found the chips matched |
| Older system image | allowed; same flow |
| Co-processor only | 985 KB pushed in ~4.4 s; the chip reboots into it, **pinned**; the pin survives a reboot ("pinned by hand; carried … left unused") |
| System without the switch, after a pin | unpinned; on the next boot the sync pushed the carried co-processor |
| Forced rollback | an image that never confirmed (`PENDING_VERIFY`), restarted: the bootloader loaded the other slot and marked the new one `ABORTED`. Installing over the aborted slot works and confirms |

`efuse_hal_chip_revision()` against the header range: V1 silicon v1.0 passed
for the V1 images. **Not measured:** V2 and AIR silicon, and the curtain on
the screen during these installs.

### Card apps and their network

| What | Result |
|---|---|
| Load of the 2.8 KB probe from the card | 4–12 ms; code at `0x4a000000`, the alias |
| Refusals | Missing symbol (`esp_flash_erase_chip`) and newer API, each with its screen |
| Probe's leaks on close | 1 task, 1 timer, 1 top-layer object, 1 file and a 4096-byte block, all released |
| After repeated opens | Timer and task counts back to the baseline |
| Crash while opening | A store to address 0: the board restarted, the app came back paused, and its screen offered Open anyway |
| Walkie (47.5 KB ELF, 49.5 KB package) | Loaded in 78–82 ms; receives on the LR2021 with Meshtastic paused; three opens and closes left the internal heap unchanged and nothing to release |
| Walkie's DCS receiver on the P4, V1 with the LR2021 | All 83 codes read from signals made on the board; 40–55 ms a second of DSP with the channel quiet, 15 ms the longest 10 ms block, no samples lost |
| Walkie hearing DCS 39 from an analogue PMR446 radio, V1 with the LR2021 | Heard and the sound opened; 15,625 samples a second. With the FM task's stack in LP RAM, 13,200 and no code: the word's bits read 023, 18 % too fast |
| Walkie sending DCS 39 to an analogue PMR446 radio, V1 with the LR2021 | Opens every time at 500 Hz of deviation with some distance between them. Side by side it opens only some of the times, whatever the level (300 to 750 Hz): the radio's receiver is overloaded, so levels compared there say nothing. 12,490 bytes a second of the 12,500 due, the FIFO never empty |
| Walkie sending DCS 39 to an analogue PMR446 radio, V1 with the SX1262 | The voice is heard at 9 dBm; transmissions of 2.2 and 2.6 s, none failed |
| Walkie hearing DCS 39 from an analogue PMR446 radio, V1 with the SX1262 | The voice sounds good, by ear, in a run where the app loader warned that the DSP task's stack was in LP RAM |
| Walkie on DCS 45, 66 and 121 with an analogue PMR446 radio, V1 | Work, by ear; 45 is 39 upside down, so the polarity is right |
| `os_map_put()`, on the V1 with the LR2021 and the one with the SX1262 | 512 points in 88 and 96 ms, on the LVGL task |
| An app's layer after a restart, app not opened | In Layers with its 5 points and their age; the point's card and its button back to the app |
| Signed package (3.8 KB) | Loaded in 4 ms after its signature check; the tampered and the untrusted package each refused with its screen |
| Closing with tasks waiting in a read, a connect, a name and a TLS handshake, half the times with a server open too | 0.19 s typically and 0.70 s at most in 89 closes; the heap's integrity check passes and the free internal heap returns to where it was |
| Opening a TLS connection, seven public servers | 0.4–1.4 s, 2.2 s for one; a P-384 signature is 0.28 s of it to check, and the hardware does not help with that curve |
| What a TLS connection holds | about 0.5 KB of internal RAM and 32 KB of PSRAM; 2.7 KB of its task's stack, with ECDSA and with RSA of 4096 bits |
| An HTTPS request (`os_request.h`) over Wi-Fi | 0.9–1.1 s the first time; 0.02 s on a kept connection; 0.08 s for `http://` |
| 2 MB over HTTPS, over Wi-Fi | typically 1.1–1.6 s to memory, 1.8–2.2 s to the card; 3.2 s sent from the card |
| Six HTTPS requests to six servers at once | 4.6 s, with 44 KB of internal RAM free at the lowest |
| A WebSocket over TLS, two public echo servers | open in 1.7–1.9 s; a text back in 0.05–0.17 s and 20,000 bytes in 0.24–0.38 s, both unchanged |
| The task that serves them | 3.0 KB of its 5 KB stack used, with TLS and a file on the card |
| Closing with two requests and a WebSocket left open, at seven moments | 0.12–0.76 s in 21 closes; the heap's integrity check passes and the free internal heap returns to where it was |
| A request to an app's server, over Wi-Fi | 27 ms on a kept connection and 28 ms on a new one, medians; under 0.2 s at most |
| 140 requests from seven clients at once | all answered, in 1.2 s; 48 KB of internal RAM free at the lowest |
| 2 MB from an app's server | 0.3–1.2 MB/s from memory, 0.3–0.7 MB/s from the card; 0.2–1.1 MB/s received to the card |
| The name `aether-XXXX.local`, from macOS | 7–13 ms for the IPv4 address; 5.0 s for a program that asks for IPv6 too |
| MQTT, broker on the local network | connected and subscribed in 0.1 s; a message back in 18–24 ms with any QoS; 200 of 1000 bytes with QoS 1 in 0.5–0.6 s |
| MQTT, a public broker | connected and subscribed in 0.2–4.3 s, 3.8–5.2 s over TLS; a message back in 0.05–1.2 s |
| The network tools, one home network | 9 or 10 devices in 17 s, their services in 14 s, a route of 9 hops in 2.5 s; 1024 silent ports in 13–14 s |
| The task that serves it all | 2.8 KB of its 5 KB stack used at most, by servers, MQTT over TLS and the tools |

### Radio lists over the co-processor's link

#### Wi-Fi survey over the link

**Verified on hardware.** Beacons and Probe Responses are parsed on the
co-processor — SSID, channel, width, PHY, and the strongest AKM rather than the
first — because the P4 has no Beacon parser and a Beacon is hundreds of bytes
where an advertisement is thirty. Measured: 966 frames handed over, 544
forwarded, 188 refused by the dedupe in 110 s. The survey is not gated on the
Wi-Fi toggle (§10.5).

#### BLE observation over the link

**Verified on hardware.** Extended discovery, legacy and Coded PHY, passive.
Measured: 59 sightings forwarded against 702 discarded by the dedupe in ten
seconds, and the P4's frame count matched the co-processor's own. Sightings land
in the same `scan_*_observe()` calls the host feed uses, so the tables cannot
tell where they came from.

#### One radio, two ears

**Measured and scheduled** (§8.1c): 0 Wi-Fi frames in 25 s with a BLE scan
running, ~20 a second without. The co-processor takes turns — 6 s BLE, 4 s
Wi-Fi — and `MODE_SET` carries which ears the P4 wants. On the board: 19–20
networks and 43 BLE devices alive at the same time, with an aircraft in the
table throughout.

## Screens and apps

### Gallery

The comparison used the same three generated files on the same mounted card:
1280 × 720 JPEG (61,243 bytes), 1480 × 1480 RGBA PNG (64,067 bytes) and a
248 × 248 transparent QR PNG (960 bytes). Bluetooth/Wi-Fi observation and
Meshtastic remained enabled, with 1,024 nodes and 300 messages restored.

Durations were recorded around each `lv_timer_handler()` pass and its
after-refresh callback, excluding task sleep; sorting and UART printing ran on a
separate priority-2 task. These are UI-pass durations, **not FPS or end-to-end
image loading times**. Each open returned to Home and reopened the same file;
the opening callback only queues work. Visible native RGB565 descriptors and QR
actions were checked after completion.

The PNG rows use the streaming decoder that `image_decode` contains, called
from Gallery's worker. The shared component is checked on V1 with known
RGB565/ARGB8888 pixels and PPA fits; see
[Shared image decoding](../IMAGE-DECODE.md). There is no end-to-end hardware
timing of the four apps that use it.

| Fixture / orientation | Opens | Maximum UI pass | p99 |
|---|---:|---:|---:|
| JPEG / portrait | 5 | 117.7 ms | 2.0 ms |
| JPEG / landscape | 3 | 230.4 ms | 1.7 ms |
| Transparent QR PNG / portrait | 3 | 117.5 ms | 1.6 ms |
| Large RGBA PNG / portrait | 3 | 118.0 ms | 2.2 ms |

The large PNG's fitted bitmap is present in both orientations. Placeholders and
completed images draw in separate passes, so the decoding happens off the UI
task at the cost of an extra short pass.

After four rapid large-PNG open/close cycles, settled Home had 21,517,688 bytes
of free PSRAM, against 21,517,692 before the cycles: closing the viewer releases
its memory. An immediate close still shows the worker's in-flight allocation;
the settled reading confirms its release. Hardware pointer input confirmed
left/right navigation, QR disappearance and rediscovery, and isolation of
vertical drags.

These results establish V1/AMOLED behavior. Both TFT/AMOLED layouts and both
orientations are exercised in the simulator. Physical TFT timing, V2/AIR,
audio continuity and sustained frame rate were not measured in this run.

### Music

A V1 with the 568 × 1232 AMOLED panel and keyboard, a real card and a folder of
12 MP3 files, starting with a fresh metadata cache after boot. These are
individual measured runs, not an FPS benchmark or a claim about every card.

| Opening the folder in landscape | Measured |
|---|---:|
| Synchronous click handler | 2.8 ms |
| Longest UI pass, including deferred refresh | 105.3 ms |
| UI samples in the capture | 1,133 |
| Passes over 33 ms | 2 |

The catalog labels are available after 584 ms (20 ms observation timer). Card
and tag loading are asynchronous: the UI task is never held for the card. These tracks contain 500 × 500 JPEGs that the hardware
codec rejects, so their thumbnails exercise the software fallback. Physical TFT,
V2/AIR performance and libraries of 5,000 real files on the device are unmeasured.

Two further playback windows exercised Queue/Back and both rotations, then a
cold folder, thumbnail decoding and a physical pointer drag. The
writer completed 2,687 calls / 11,005,952 PCM bytes with zero ring-empty polls
and zero short returns from `board_audio_play_write()`; its longest call was
25.6 ms. These counters cover the app-to-codec handoff, not an acoustic capture
or a raw I2S DMA underrun counter. The playlist stayed on the original song
while browsing the other folder. Settled free memory was about 115 KB internal
and 20.7–20.9 MB PSRAM. The measurement stored samples in PSRAM, ran UI actions
from an LVGL timer, and printed from a priority-2 task.

**A Bluetooth value live (V1, C6)**, from a Mac acting as the sensor at less than a
metre. Reading its tree (8 services, 10 characteristics) takes 5.1 s; connecting again
to follow one, 2.0–2.7 s. A heart rate and an unknown characteristic that notify, and a
temperature that only indicates, sent once a second, arrive 19 to 20 times in 20 s.
Leaving keeps the tree read before.

## Antennas

- **Air traffic and FM need the external antenna.** On ADS-B the internal one gives 0
  frames in 45 s indoors where the external gives 80–141; outdoors, 15 against 350 a
  minute. On FM the stereo pilot stands 0–4 dB with the internal one and 25–34 dB with
  the external.
- **Below 1 GHz the internal antenna is about 16 dB weaker** on strong signals, except
  at 868 MHz, which it is made for.
- **Steady lines of the board itself**: 880.000 MHz (LR2021, about −75 dBm, a good
  reference), 920 and 312 MHz (CC1101), multiples of 40 MHz (SX1262), and lines every
  62.5 kHz in the co-processor's samples.

## LR2021

- **One step of a sweep is about 500 µs**: 260–330 to tune, 100 to settle, 104 to read.
  Read too early it answers −255, never the last step's level.
- **Calibrating the front end takes 9.5 ms** and one per band is enough. It is refused
  beside very strong stations and below 104 MHz; calibrating 16–48 MHz lower works.
- **The on-chip program and that calibration do not mix**: with the program running the
  chip hangs until a reset. Every other setting is safe, and a change of frequency
  alone takes 0.4 ms.
- **I/Q**: 125 kS/s is clean from 104 MHz to 2.74 GHz. At 250 kS/s the FIFO holds 2 ms,
  at 500 kS/s 1 ms, which the full system does not always respect. The usable width is
  ±40 kHz at 125 kS/s and ±55 kHz at 250. Fixed lines at ±20.8 kHz and at the centre
  are the chip's own.
- **It tunes below 100 MHz** by writing the frequency word by hand: from 84.3 MHz with a
  200 kHz filter, 86.7 with a 2.7 MHz one.
- **FSK and LoRa exclude each other**: a LoRa beacon at −48 dBm gives 11–15 packets in
  40 s in LoRa, and 0–1 in FSK.
- **Its status adds up the coding rate and checksum** of every packet since the reset,
  so neither can be shown as a fact. LoRa at SF12 is still read at −22 to −24 dB,
  below the nominal −20.
- **Its own OOK is only 20–25 dB down in the gaps**: from close by, another radio hears
  one long carrier. Test with 0 dBm and the internal antennas.
- **FSK packets**: over about 100 bytes a bit clock 0.025 % off spoils them. Its wM-Bus
  modem stands −1 to +2 %.

## SX1262

- **One step of a sweep is 140 µs and the filter's settling** when the chip stays in
  receive and only the frequency is written: 100 µs at 58.6 kHz, 60 is too few; under
  30 at 234 kHz. Entering receive at each step takes 270–290 µs; then narrow filters
  answer −128 for a while: 140 µs at 58.6 kHz, over 1 ms at 4.8. The levels are the
  same both ways within 0.7 dB on average. It tunes from 36 to 1300 MHz; image calibration takes
  13.3 ms and changes nothing.
- **Reading the level every 50–65 µs is enough to decode a remote.** The registers that
  speed that reading up raise the floor by 30 dB and break it.
- **Leaving transmission takes 690–720 µs**, whatever the power, so OOK keeps the carrier
  on and moves it out of the way in the gaps. `SetTxParams` is ignored meanwhile.
- **Register `0x0883` changes the power while it sends**: dB over −9 dBm, in microseconds.
  From 22 dBm to −9 the LR2021 reads 33 dB less, from 14 it reads 21. It cannot key OOK alone: a metre
  away the LR2021 hears one solid carrier. Gaps moved to 869.525 MHz and lowered read 43 dB
  under the full carrier there.
- **Registers `0x088B`–`0x088E` move a carrier for FSK**: 20 of 20 frames with 50 µs pulses at
  ±47.6 kHz and 20 of 20 at ±2.4 kHz, on the LR2021 a metre away.
- **It gives the signs of I and Q**, with register `0x0587` at `0xE4`: I on MISO while
  BUSY, then a 16 MHz clock, is high, and Q while it is low. 125,000 a second behind the
  58.6 kHz filter and a million behind the 467 kHz one, which gives 125 kS/s with none
  lost in 12 s on Home, Maps and Compass, for 38 % of a core. MISO follows BUSY's edge
  some nanoseconds late: samples right after an edge are wrong and cost 4 dB. One bit has
  no level, and the strongest signal in the filter takes it.
- **From the million signs a second** come 250 kS/s, flat to ±100 kHz, for 42 % of a core.
  FSK frames with 50 µs pulses come whole at −84 dBm, 20 of 20, and 17 of 20 when 19 dB
  weaker. Beside a carrier the spectrum shows others 22 to 24 dB under it.
- **It does not go deaf between FSK packets**: 300 of 300, of 40 bytes at 50 kb/s with
  about 6 ms between them. Other projects report that it does, and clear register
  `0x089F` after each one; Aether does not need to.
- **Voice**: sending, by writing the frequency 16,000 times a second, gives 31 dB of
  signal to noise and distortion; receiving, from the signs of I and Q, 18–20 dB at
  −103 dBm and 22–23 at −91, and from the level at the edge of a filter 8–13 dB. In the full system those writes come late unless a timer interrupt makes them
  from internal memory.

## CC1101

- **One step of a sweep is about 250 µs** with every step calibrated once and its values
  kept, plus the time the level needs: 200 µs with an 812 kHz filter, 800 with 58. Read
  too early it gives the **previous** step's level.
- **Its crystal can be 9 kHz off at 446 MHz**, and its own error register does not tell.
  Beside an SX1262 it can be measured in 47 ms, from the duty of its output.
- **It samples what it sends at 8 times its bit rate**: the FM476 preset moves edges by
  26 µs. For tests set `MDMCFG4` to `0x6B`, and send 1 ms before the message: the start
  of an FM transmission is lost.
- As a packet receiver it needs `BSCFG`'s limit at ±6.25 %; at 0 it fails with 1 % of
  error in the bit rate.

## nRF24

The path works: Wi-Fi and the three Bluetooth channels show, and nothing above channel
86, where the band ends. A busy Wi-Fi channel reads about 6 % of the time occupied,
because each channel is listened to 0.1 % of the time, so the colours are relative.

## Co-processor as a receiver

The ESP32-C6 of V1.

- **Range 1850–2700 MHz**; below 2210 with a divider. From 2700 to 2920 it gives
  something that no reference confirms. The spectrum comes inverted.
- **Useful width**: about 40 MHz at 80 MS/s with filter code 12; ±12 MHz at 40 MS/s;
  ±5 MHz at 16 MS/s with code 60, and with the code it calibrates itself, signals from
  outside fold in at full strength.
- **16,384 samples a burst at most.** Longer ones never finish. Only the 16 KB it writes
  need to be reserved, with interrupts off: the rest of the bank comes back as it was.
- **Bursts can be timed to a third of a sample** with the system timer. The cycle
  counter stops while the processor waits, so it is not a clock.
- **Gain**, against index 70: 60 is 12 dB less, 50 is 17, 40 is 29, 30 is 34 and 20 is
  42. Within 3 dB of full scale it no longer tells how strong a signal is.
- **It needs the Wi-Fi driver started**, or the converter reads nothing.

An ESP32-C5 board (rev 1.0, 48 MHz crystal), on its own over a serial port:

- **Range 2095–2700 and 4720–6200 MHz.** Rates 80, 40, 20, 10, 8 and 4 MS/s; no 16.
- **Level of an empty channel**, in counts, by gain: 2.4 GHz 4 at 50, 9 at 60, 25 at
  70, 85 at 80; 5500 MHz 2.6, 6, 17 and 53.
- **A timed burst** starts 7 to 12 ticks of 62.5 ns late.
- **5G**: with the centre on the cell its MIB came from 1 of 40 bursts spread over the
  20 ms, twice, and from 5 of 14 timed ones. A search of 40 with the centre 2 MHz above
  it found nothing, and the reason is not known.
- **Its memory**: with the C6's configuration, Wi-Fi does not start once Bluetooth has.
  Moving to the flash the FreeRTOS functions, the heap and the ring buffers gives
  10.6 KB; part of the Wi-Fi driver, 6.1; the ROM's flash driver, 11.4; the Bluetooth
  controller, 21.9. The Wi-Fi driver whole would give 19 more, and slows the receiver.
  Turning off periodic advertising in NimBLE gives nothing.
- **Advertisements heard a second**, from the first start: 85 with the controller in RAM
  and 79 in the flash, 8 s each, so no difference beyond the air's own.

## What the radio apps hear

### APRS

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

### Cell Scanner

On a T-Display-P4 V1, indoors, against real cells:

| | |
|---|---|
| Cells found | 12: eight 4G and two 5G carriers of three operators, both 5G ones standalone; two 4G ones too weak to read |
| Search of the four bands | 2 min 20 s, 5 s a window of 10 MHz |
| Naming what it found | 1 min 40 s to 2 min 40 s more, the longer the more weak cells there are; the names appear one by one |
| *Read all*, 12 cells | 4 min 40 s |
| Opening the app from the card | 0.11-0.17 s; `app.elf` is 164 KB |
| Memory | 3.2 MB of PSRAM; the receiver's task has 6.5 of its 10 KB of stack left |
| Closing | nothing left behind, by the loader's count |

A burst takes about 40 ms over the link, and now and then 150. Over
770 recorded bursts, looking for the primary signal's peak between samples too
finds real cells 52 times instead of 49.

2G, on a V1 with the LR2021 and its external antenna, indoors, with the whole
system running:

| | |
|---|---|
| Cells found | 31 of three operators, 28 of them named: the other three too weak |
| Search of the band | 1 min 20 s to 2.5 min, with no break in the stream |
| A cell's page, everything it says | 1 to 3 s |
| Looking through 115 ms for tones | 68 ms of the P4; 290 ms at most, on a pure tone |
| One synchronisation burst, one message | 4 ms, 10 ms |

Beside an independent decoder (Python, from the same specifications) on 23
recordings of real channels: 494 synchronisation bursts against 478, 88
messages against 90, and none that differed.

NB-IoT, on the same board and place, with the whole system running:

| | |
|---|---|
| Cells found | 7 on five carriers of three operators, all in guard bands and all named |
| Search of 2G and NB-IoT together | 3 min 54 s, with no break in the stream |
| Search of NB-IoT alone | 2 min 44 s with the clock unknown, the first cell at 5.5 s; 2 min 22 s with the last search's clock |
| A cell's page, everything it says | 2.5 to 11.6 s; 22 s or more for one about as strong as what covers it, and not always whole |
| Looking through 115 ms for cells | 0.84 s of the P4 with the clock unknown, 0.25 s after a 2G beacon |
| One subframe | 0.38 ms, of the 1 ms it lasts |
| Trying for the master block, one frame in eight | about 65 ms |
| One message of 440 or 680 bits | 7 ms, 10 ms |

Several cells of an operator share a carrier, and where they arrive about as
strong as each other they cover each other: on such a carrier a search finds
one, or none, and not the same one each time.

### DECT Scanner

Indoors, with the board's own antenna and other people's bases only.

| | |
|---|---|
| Reading a burst of 16 MS/s on the P4 | 33 ms at the median, 83 ms at most |
| Bursts looked into, searching | 22 a second |
| Bases found | 6 in 5 s, 9 in 45 s |
| Readings of a base that is followed | 6 to 10 a second |
| Gain index 50 against 70 | 17 dB less |
| Gain index 30 against 70 | 34 dB less |
| Noise of a channel at index 70 | 36 to 38 dB under full scale |
| Weakest base read | 34 dB under full scale |

The gains are a fit over five bases, each measured at every index in two
rounds, leaving out what came within 3 dB of full scale, where the receiver no
longer tells how strong a signal is; the fit is off by 1 dB (rms). The
scale of the percentage comes from the same table: 1 % is the weakest base
read, and 100 % what fills the converter at the least sensitive step.

Checked by hand, not logged: walking towards a base with its screen open, the
signal rises as it should; and the button that turns the Wi-Fi off works.

### Drone Detector

On V1 the app takes 21 bursts a second and looks into each in 46 ms, in either
orientation. With `lv_spinner` for a ring it is 18, and 54 ms.

With a DJI Mini 5 Pro (O4+) and a T-Display-P4 V1:

| | |
|---|---|
| Drone off | No frame in 1537 bursts |
| On, on the ground, with and without a position | One frame every 4.48 s, all empty |
| In flight, 50 to 400 m away, in a park with trees | 24 frames heard; 21 of the 23 kept were read, all with the same identifier |

Those come from recorded bursts. The receiver reads every frame that an
independent decoder does from them, byte for byte, and one more; and it finds
none in some 570 bursts that hold none.

The video link's detector alone, going round the band on V1 with the same drone
on the ground, in a flat with Wi-Fi around:

| | Bursts | Links | Highest likeness |
|---|---|---|---|
| Drone off, then its remote alone | 3431 | 0 | 0.44 |
| Drone and remote on, 3 min | 1472 | 160 | 0.95 |

With the drone on, the longest time without a link was 17 s, which is why the
warning lasts 30. It took some 108 ms a burst, so 8 a second.

O2 was checked with the two recordings that DroneSecurity publishes, brought
to 16 MS/s: all ten frames that were found in them, eight of a Mini 2 and two
of a Mavic Air 2, are read, and the model, serial number and places are the ones
their own reader gives. The app differs from it in two fields and the recordings
back the app: the state's bits count from the lowest (the Mini 2 without a position is
on the ground, the Mavic Air 2 4 m up is flying), and heights are decimetres
(that one climbs at 0.27 m/s and gains 0.3 m between two frames).

### FM radio

- 250 kS/s with a 250 kHz filter and gain step 10. At 500 kS/s the full system breaks
  the stream; at 250, with the reader woken by a timer every 640 µs, there was no cut in
  three runs of 20 s. The reader takes 55–62 % of core 1 and the demodulator about 20 %
  of core 0.
- Names come well; the text is nearly always empty, and no station sent song titles. The
  only clock received was 50 minutes ahead.

### LoRaWAN

On V1 boards indoors, each with an external antenna:

| What | LR2021 | SX1262 |
|---|---|---|
| Replies, 4 min each, twice | 6 devices and 3, at SF12 and SF9, −91 to −119 dBm; a `LinkADRReq` in clear and commands encrypted on port 0 | 7 devices in 5 min, all at SF12, −113 to −128 dBm; a `LinkCheckAns` in clear |
| Both in turns, 3 min | the channel and polarity change every 30 s; one device, a reply | the same, 2 min; two more devices, replies |
| What devices send, 3.5 min | nothing: 868.1, 868.3 and 868.5 MHz at SF7 to SF10, then SF9 to SF12 | nothing in 2 min, one spreading factor at a time |
| Loading | 69 ms; internal heap 0.6 KB while open, all of it back on close | 95 ms; internal heap 0.8 to 1.4 KB less while open and 0.2 KB after closing, with a block of 0.6 KB that comes and goes |
| After closing | Meshtastic has the chip back | Meshtastic has the chip back |

### Sensors

On both V1 boards, with the app installed from the card on firmware with
`pulses`: the keyboard's CC1101 sent, from the Sub-GHz app, the rtl_433
recording of an Auriol LD3091 (Nexus-TH) as a RAW `.sub` at 433.92 MHz, and
the LR2021 board listed it with rtl_433's reading of the same recording,
24.4 °C and 53 %, both with `pulse_min_us` 200 and 100. A name with an accent,
typed on the touch keyboard, was listed and kept when the app opened again.

Listening to the air for ten minutes a band with the CC1101, at 433.92 and 868.3 MHz,
gave no weather station and no tyre: only noise that some decoders took for one.

### wM-Bus

On V1, with meters 20 to 30 m away through walls, ten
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

### The app radio API

V1 with the LR2021 and V1 with the SX1262 and the keyboard, about a metre
apart, stock antennas, through `os_rf.h` itself:

| What | Result |
|---|---|
| LR2021 FRAME T1, frames the SX1262 sent | 6 of 6, bytes as sent, −55 dBm |
| LR2021 FRAME C1, real meters (20–30 m, walls) | 14 frames in 90 s from Techem meters (`68 50`, L = 110), 9 with every block CRC good (−71 to −89 dBm), the rest down to −98 dBm |
| SX1262 PACKET, 100 kbps ±50 kHz, 255 bytes from the LR2021 | 20 of 20 clean |
| CC1101 PACKET, the same, at 99 975 bps | 18 of 20 clean; one taken by a false sync just before it |
| Three radios at once for 180 s, real meters: SX1262 C1 and CC1101 T1+C1 on one board, the LR2021's modem C1 on the other | SX1262: 25 frames, 20 clean (−68 to −96 dBm). CC1101: 10 frames, 6 T1 and 4 C1, 4 clean. LR2021: 21 frames, 15 clean. The 13 frames that the decoder and the LR2021's modem both took clean are the same bytes |
| CC1101 T1+C1, raw, 150 s, beside the LR2021's modem in T1 | 162 packets after the sync word, 4 frames with every CRC good (3 T1 from Techem heat meters, 1 C1); the modem in T1, 34 frames, 1 clean |
| A full ring (simulator) | records dropped, counted in `lost` and in the stats |
| Opening, closing | 0.1–0.6 ms to open; to close, 2 ms the CC1101, 13 ms the LR2021, 36 ms the SX1262 |

## Tried, and does not work

| What | What happens |
|---|---|
| FM radio on the SX1262 | It tunes, and hears no station that the LR2021 hears beside it. What shows between 88 and 107 MHz is the mobile network, through the 9th harmonic |
| CPU frequency scaling | The board hangs within minutes, with any floor: ESP-IDF retunes the PSRAM at each change ([HARDWARE §6.1](../HARDWARE.md)) |
| Radiosondes on the LR2021 | One 5–35 km away, at a window with the external antenna, does not rise above the noise. It would need an antenna for 400 MHz, outdoors |
| HRPT weather satellites | They need about 3 MHz of width; the LR2021 gives 250 kS/s |
| LRPT weather satellites | The width is just enough, but the stream restarts every 10–15 s. Not tried on a real pass |
| Starlink direct to mobile, 2680–2685 MHz | Nothing in 44 minutes and 60 passes, with a sensitivity of about −17 dB. The service is not announced where it was tried |
| Adding up bursts to find weak 4G cells | 31 % more time for two more cells, neither readable |
| 2G at 1800 MHz, 3G | None heard where it was tried; the path does receive 4G there |
| ADS-B from I/Q | It needs 2 MS/s. The chip's own OOK receiver is what works |
| ADS-B with the chip's Manchester decoder | 0–1 frames where raw chips give 80–141 |
| LR2021 learning its own false lines by moving the frequency | It found none: the lines seen are real signals or the board's |
| Walkie Talkie on the CC1101 | It works, worse: its narrowest filter, 58 kHz, lets the neighbour channels in |

## How to measure

- **Say the board, the antenna and whether the whole system was running.** A bare probe
  has no screen traffic: a transmission that was perfect alone was unusable with the
  shell on.
- **Use an independent reference**: another radio beside it, a public decoder, a known
  transmitter. One Aether decoding another proves little when both share the mistake.
- **Repeat with the signal absent.** Shuffled times, the transmitter off or an empty
  frequency tell what noise alone scores.
- **Test with the settings the app uses.** A probe without the app's minimum pulse length
  did not show that the app deleted every tyre frame.
- **Print from a low-priority task.** A line on the console takes milliseconds and breaks
  a radio stream.
- **Buffers of a probe go in PSRAM**, and the probe is removed in the same session.
