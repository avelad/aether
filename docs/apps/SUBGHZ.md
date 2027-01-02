# Sub-GHz

**Included with Aether**

**Optional:** Keyboard accessory

**Can pause:** [Meshtastic](MESHTASTIC.md)

Receives, saves and sends the signals of remotes, gates and doorbells. The
files are the same as a Flipper Zero's.

![Sub-GHz in portrait](../images/apps/subghz-portrait.png)
![Sub-GHz in landscape](../images/apps/subghz-landscape.png)

## What it does

- **Listen** on a frequency and recognise 23 families of fixed-code remotes.
- **Record** any signal, recognised or not.
- **Send** what you saved, with one tap. It does not ask first.
- **Analyse** a band to find where a signal is, and go straight to it.

## What each radio can do

The app uses the keyboard accessory's radio when it is attached, and the LoRa
radio when it is not.

V1 carries an SX1262 or an LR2021, depending on the model. V2 and the AIR carry
an LR2021.

| | CC1101 (keyboard accessory) | LR2021 | SX1262 |
|---|:-:|:-:|:-:|
| **Listen and record, AM** | ✅ | ✅ | ✅ |
| **Listen and record, FM** | ✅ | ✅ | ✅ |
| **Send, AM** | ✅ | ✅ | ✅ |
| **Send, FM** | ✅ | ✅ | ✅ |
| **Analyse** | ✅ | ✅ | ✅ |
| **What pauses** | Nothing | Meshtastic | Meshtastic |

Receiving any FM signal takes its raw pulses. The LR2021 gives its samples and the SX1262 their
signs, and Aether makes the pulses from them (§8.6).

Almost every fixed-code remote is AM.

## Good to know

- Rolling-code remotes cannot be opened or repeated: their receivers refuse a
  code they have already seen.
- It does not jam or try codes.
- Transmit only with equipment that is yours, on a permitted band. The app does
  not check the band for you: see [Regions and radio rules](../REGIONS.md).

## How it works

> What works on each board is in [SUPPORT.md](../SUPPORT.md). This document is why the sub-GHz radio
> runs Flipper's code, how the port is put together, and the hardware
> constraints it lives with.

The 300–928 MHz radio is a TI **CC1101** on the T-Mix-RF module of the keyboard
accessory. Without the accessory the app runs on the board's LoRa chip: the
LR2021 (V1 TFT model, V2, AIR; §8) or V1's SX1262 (§8.5); each receives and
transmits. Every board has one of them, so the app has
no gate and is always on Home. Landscape is its primary orientation.

---

## 1. Why Flipper's stack

The CC1101 is **the exact part the Flipper Zero uses**, both projects are
GPL-3.0, and sub-GHz is not one protocol but ~55, each a set of hard-won timing
constants. Writing our own decoders would re-derive a decade of other people's
radio archaeology. It has the NFC port's shape ([NFC.md](NFC.md)) — vendor
their tree verbatim, own a thin ESP-IDF seam — and fits it especially well: its
protocol code is pure arithmetic over `(level, duration)` pairs with no chip in
it.

### Why not LILYGO's CC1101 driver

`cpp_bus_driver::Cc1101` is a complete **packet radio**: modulation, sync word,
CRC, and payloads through the 64-byte FIFO. That is right for talking to
another CC1101 and wrong for this feature set. A gate remote, a weather station
or a TPMS sensor sends a **bare OOK pulse train** — no sync word, no CRC, no
length — so there is no packet for the FIFO to assemble. Flipper reads these in
the CC1101's **asynchronous serial mode**, where GDO0 becomes the raw
demodulator output and the MCU timestamps every edge. So Flipper's own
`lib/drivers/cc1101.c` is vendored and talks through our SPI bridge; LILYGO's
object stays alive only because it owns the SPI device (§4).

---

## 2. The hardware

| | |
|---|---|
| Part | TI CC1101 on the T-Mix-RF module |
| Bus | SPI port 1, **shared** with the nRF24L01 and ST25R3916; **no hardware CS** (§5) |
| GDO0 | **a real SoC pin**: GPIO 25 (V1), GPIO 30 (V2) |
| Power | XL9555 IO0 (`kTMixRfEn`) — the whole module's rail |
| Antenna path | XL9555 IO1/IO2, three ways: **315 / 434 / 868–915 MHz** |

**GDO0 being a real GPIO is the fact the whole port rests on.** On the expander,
where power and the antenna switch are, edge-accurate capture would be
impossible.

**The antenna path follows the frequency.** `board_subghz_start()` derives it,
so an app can never tune without switching. The switch is on the accessory's
I²C bus, shared with its expander; a switch write that fails silently leaves
the chip tuned behind the wrong filter, so `set_antenna()` retries.

---

## 3. Layout

AIR builds the shared protocol decoders, file support and external pulse receiver
for the LR2021. Its component excludes the CC1101 driver, register presets, SPI
bridge and RMT capture/transmit engine; CC1101 API calls report unavailable.
V1 and V2 include both radio paths for their keyboard accessory and LR2021 SKU.

| Path | Owner | Contents |
|---|---|---|
| `libraries/flipper-subghz/` | Flipper, **verbatim** | `lib/subghz` (protocols, blocks, registry, presets), `lib/drivers/cc1101*`, Manchester helpers. Refreshed by `tools/vendor-flipper-subghz.sh`, which records the commit in `UPSTREAM.md`. M\*LIB comes from its own repository at the commit Flipper pins, because `lib/mlib` is a submodule and a sparse clone leaves it empty |
| `components/flipper_core/` | ours | The chip-free Furi shim shared with NFC: threads, flags, mutexes, `FuriString`, RNG, GPIO sentinels, crash handler — and `lib/flipper_format` + `lib/toolbox/stream` over a Storage shim on stdio (`flipper_storage.c`). They live here, not in either port, because NFC carried link-only stubs for the same symbols and two definitions do not link |
| `components/flipper_subghz/` | ours | The ESP-IDF seam (§4) |
| `components/board/board_subghz.cpp` | ours | Rail, antenna path, chip handoff, plain-C API |
| `components/app_subghz/` | ours | The app: Remotes, Capture, Files and the workbench |

---

## 4. The seam

Upstream's stack is hardware-free except `targets/f7/furi_hal/furi_hal_subghz.c`
(834 lines of STM32). Three files replace it:

| Ours | Replaces |
|---|---|
| `flipper_subghz_spi.cpp` | `furi_hal_spi` for the CC1101, and `furi_hal_cortex`'s deadline timer |
| `hal/flipper_subghz_chip.c` | Reset, presets, frequency, RX/TX/idle, RSSI |
| `hal/flipper_subghz_rmt.c` | TIM2 edge capture and TIM+DMA playback |

Above them, `flipper_subghz_rx.c` is the worker, `flipper_subghz_file.c` reads
and writes `.sub`, and `flipper_subghz_protocol_defs.c` is the registry.

### 4.1 RMT is the timing engine

`rmt_symbol_word_t` **is** a pair of (level, duration) runs, so the decoders'
input needs no conversion. Three P4 constraints, all handled in
`flipper_subghz_rmt.c`:

1. **Fifteen bits per duration.** At 1 µs a level cannot exceed 32.767 ms. The
   idle threshold sits at 30 ms, and the silence that ends a transmission is
   **synthesised** as one 300 ms low run — what the decoders' long-gap tests
   expect. Dropping it would glue two presses into one unparsable parcel. This
   is the one place the P4 is poorer than the STM32's 32-bit timer.
2. **Reception is a transaction.** `flags.en_partial_rx` streams while the
   buffer fills; on the final (idle) callback the ISR re-arms first, so the
   stream has no hole.
3. **The drain is a task.** The ISR only copies symbols into a stream buffer;
   every decoder runs on the worker, never on the LVGL task.

TX uses `rmt_new_simple_encoder()` over a signed-microsecond pulse list
(positive = carrier on, the `.sub` RAW convention), with `eot_level` 0.

### 4.2 The worker is ours; the protocols are not

Upstream's `subghz_worker.c` + `receiver.c` pull in `SubGhzEnvironment`, which
means the Keeloq keystore (AES and a file on the card). What they do for us is a
stream buffer and a loop over the registry, so `flipper_subghz_rx.c` does
exactly that and reaches the protocols through the same `SubGhzProtocolDecoder`
vtable. The worker also keeps the current **frame** — every run since the last
silence — so a decoded signal can be replayed verbatim.

**The OOK slicer has no squelch.** With no carrier, GDO0 chatters. The worker
applies upstream's prolong filter (runs under 60 µs are absorbed into the
previous one) and the recorder gates on a learned RSSI floor; without both,
recordings are noise and no decoder completes. RSSI is sampled by the worker and
cached, so one task owns the chip.

### 4.3 The registry

**23 static-code families** (Princeton, CAME, Nice Flo, Holtek, Linear, Gate TX,
Megacode, Hörmann, Magellan, …) plus **Nice FloR-S**, which decodes from timings
alone: a rolling code is then *named*, and the app says it cannot be replayed
rather than showing nothing. The other rolling-code families (Keeloq, Faac SLH,
Somfy, Came Atomo, Alutech, Star Line, Security+) are absent on purpose: they
need the manufacturer keystore, and registering them with a null environment
would not fail at build time — it would fail against somebody's gate. Widening
the list is an edit to that file and its `CMakeLists.txt` line.

### 4.4 `.sub` is Flipper's format, for real

`flipper_format` and its stream layer are vendored (in `flipper_core`), so
`.sub` files interchange with a Flipper in both directions. Two decisions in
`flipper_subghz_file.c`:

- **A decode is serialised when it decodes, not when it is saved.** The decoder
  is a rolling state machine; by the time Save is pressed it describes a later
  parcel. The serialised text travels with the signal.
- **Transmit is one path.** Any `.sub` becomes a pulse list — a RAW file's
  timings, or the frame the protocol's encoder rebuilds from its key
  (`SubGhzTransmitter`). That is how a file recorded on a Flipper transmits
  here.

Round-tripped by `test/host/test_subghz_sub.c` against the bytes Flipper's
format defines. Aether's own `.asub` records are read too, never written.

### 4.5 The analyser

A 35-channel band plan swept at 4 ms dwell (about 5 sweeps a second); reception
stops while it runs. Any channel it finds can be handed to Listen. It answers
the question that comes before every other one: *where* is the signal.

**Each channel learns its own floor** -- down at once to a quieter reading, up
slowly -- and a reading counts when it rises 12 dB above it, or three times the
channel's usual wobble if that is more. Measured on V1 in a quiet room:
clean channels read -91.5 dBm, but 925/927/928 MHz carry
GSM/LTE-900 downlink at -61 to -75, 779 MHz LTE-800 downlink swings between
-87 and -54, and 868.35 sits at a steady -74. Measured against a single floor
for all channels (the quietest channel's), fourteen channels are "found" on
every pass with nothing transmitting; with a floor per channel, a minute of
silence leaves one or two stray readings, and 779 MHz shows a few when the cell
is busy -- real energy, just not a remote.

**Checked on V1** with LoRa at 869.618 MHz from a T-Deck about a metre away and
from the board's own SX1262: found on the nearest channel, 868.95 MHz (peak -42
dBm from the T-Deck, -18 from the board's own radio), within a sweep of each
transmission. The board's own LoRa, centimetres from the CC1101, also leaves a
single stray reading on several distant channels: the front end is overloaded,
not the sweep wrong. A remote on 433.92 MHz has not been swept yet.

---

## 5. Hardware constraints

Each of these is a fault the simulator cannot show; on V1 the port reads
`CC1101 version 0x14` and listens on 433.92 MHz with all of them handled.

- **The CC1101's bus has no hardware CS.** The boot log says so:
  `HardwareSpi config cs: 27` for the ST25R3916, `cs: -1` for the CC1101.
  LILYGO lower the pin by hand inside `Cc1101::Transfer`. The bridge drives CS
  (GPIO 36 on V1, 31 on V2) around each burst and waits for CHIP_RDYn on MISO
  while it is low.
- **Reset needs the datasheet's delays.** `cc1101_reset()` spaces its CS edges
  1 µs apart, which an STM32 stretches and this bus does not. The chip layer
  resets with LILYGO's measured delays instead (5/10/50 µs, CHIP_RDYn, `SRES`,
  wait).
- **`malloc` returns zeroed memory on a Flipper** and the vendored code relies on
  it (a decoder leaves its Manchester state uninitialised and indexes a table
  with it). The vendored sources compile with `-Dmalloc=flipper_subghz_alloc`,
  which keeps that promise.
- **An `assert()` in a radio driver aborts the firmware.** Every accessor in
  `cc1101.c` ends in one, so the chip layer uses their tables and arithmetic but
  its own transfers, which report instead of panicking.
- **Never `DeinitCc1101`.** LILYGO's object owns the SPI *device* on the shared
  bus; deinit tears it down under Flipper's driver (the NFC port's trap). Stop
  is idle + sleep.
- **Internal RAM is the budget.** The RMT driver costs ~4 KB of internal
  `.text`, and the boot-time internal reserve fails (a crash loop) when internal
  RAM runs out. The app's buffers and other apps' cold tables live in PSRAM; the
  64 KB reserve is not lowered, because SDIO DMA and the crypto accelerators
  depend on it.
- **Inner containers swallow taps.** An inner `lv_obj` is clickable by default,
  so list rows clear `LV_OBJ_FLAG_CLICKABLE` on theirs; otherwise a press on a
  row's protocol name does nothing.

---

## 6. The app

Three tabs — **Remotes, Capture, Files** — described in §6.4. Rotation
recomposes the panes from a UI timer, rather than creating widgets inside a
resize event. The keyboard is optional even here: every action is a touch target.

**Sending does not ask first.** A tap on **Send**, or on a remote's button,
transmits at once and the result is shown beside it. The tap is the decision,
so nothing is sent by opening a file or a remote. A rolling code is the one signal
the app refuses to send.

### 6.1 Remote library

The **Remotes** tab is a searchable library. Each remote has a name,
a favourite flag and separately named buttons, initially **A**, **B**, etc.
Adding a second button is an explicit choice of the existing remote when
saving: neither matching frequencies nor protocol serial numbers prove two
signals came from the same physical remote. Live reception also compares the
complete serialized key and bit count, rather than an eight-bit hash, so two
buttons cannot disappear into a hash collision.

The library stores up to 32 remotes and 128 button associations in
`/sdcard/subghz/library.tsv`. Every button points to its own unchanged `.sub`
file. Renaming or removing an association never changes or deletes that file.
The index is written to a temporary file; FAT replacement keeps a backup until
the replacement succeeds, and a missing index can recover that backup. An
invalid index is reported rather than silently replaced with an empty library.
Tapping a remote button sends directly and briefly reports the result beside
the remote name. Nice FloR-S is identified as rolling and remains unavailable
for replay.

### 6.2 Detection assistant

**Add** walks through three actual radio operations:

1. Measure the band with the remote idle for at least two seconds and two
   completed analyser passes. Each channel retains its own floor and maximum
   ambient excursion; a search hit must exceed that idle maximum by 6 dB as
   well as the adaptive floor margin. This includes fluctuating background
   carriers, not just their quiet troughs.
2. Ask the user to hold a button. AM270 narrows acquisition to reduce adjacent
   channel leakage. Only three new radio hits since the baseline can qualify;
   polling a remembered peak does not count. Rank the latest hit against its
   own floor. Ask the user to release and press the same button again: three
   distinct quiet observations over at least 500 ms, followed by three new
   hits, link the candidate to that action. A carrier that never stops is
   rejected after six seconds and the search continues on other channels.
3. Stop the sweep, tune that channel and try AM650, AM270, FM238 and FM476 for
   three seconds each. Two or more decoded frames with the same complete key
   confirm a result. Unsupported signals can be saved as RAW instead.

The result includes protocol, frequency, bit count, serialized key, fixed or
rolling status and the actual matched-frame count. Cancelling, repeating or
leaving the view stops its capture. The assistant holds a wake lock only while
measuring or receiving. A recorder seeded from the candidate's measured floor
keeps a short pre-trigger and the entire triggered burst through its trailing
quiet interval, so low RSSI between bits does not remove frame boundaries.
The channel search covers the analyser's band plan; it is not a continuous
search across every possible CC1101 frequency.

### 6.3 RAW laboratory

Saved RAW files open a time-based waveform with zoom and a pan slider.
**Decode** feeds the captured signed durations, in order, to independent
instances of the same registered protocol decoders on a worker task. It does
not retune or transmit. Closing the screen cancels without waiting for the
worker; the worker owns its input and never touches LVGL objects.

Results group by protocol and complete key, count matching frames and expose
up to eight distinct signals from one sample. Saving a recognised result writes
a new key file and offers the same remote grouping flow. The original RAW
file remains unchanged. A negative result means no supported decoder matched
the available timings; incomplete captures and unsupported rolling families
remain possible. Inspection is limited to the first 16,384 runs, with a visible
limit notice. No leading gap or extra frame is fabricated to obtain a match.

The host links the real protocol decoders, `.sub` reader/writer and encoders;
only radio measurements and on-air reception are fixtures. Known-answer tests
use hand-authored CAME and Princeton timings with expected keys fixed before
decoding. `--test-subghz` taps production controls, checks separate A/B files,
rename/search/unlink, RAW preservation and slider endpoints in both orientations.
The acquisition classifier and state machine have independent RSSI/action
vectors: stronger fluctuating 927 MHz background versus a 433.92 MHz remote,
repeated polling without new measurements, release/repress, and rejection of
a continuous interferer. The UI fixture exercises that same classifier; it
does not decode a signal on a wrong frequency.
Set `AETHER_SUBGHZ_NOISY=1` for the unsupported-signal path and
`AETHER_SUBGHZ_SHOTS` to a scratch directory for rendered screenshots.

### 6.4 Navigation and action placement

The app opens on **Remotes**, with **Capture** and **Files** always available,
including inside the assistant, signal detail and RAW laboratory. Remotes is
embedded in the app rather than opened as a separate tool. Landscape shows
the library beside the selected remote; portrait opens that remote's controls
and Back returns to the list. Search and favourites filter the library. **Add
button** starts detection for the selected remote and asks only for a button
name when saving. Saving a capture returns to that remote's controls. Signal
review offers New remote and an existing remote beside its decoded details.
Editing and signal inspection are under **Details**.

Capture offers guided detection, listening, RAW recording and frequency search.
Opening manual recording starts capture immediately; **Stop** opens its review,
and **Discard** returns to Capture. Leaving any radio operation stops it. The
frequency and preset fit in the landscape navigation row. Live status and
previews share the remaining space with a fixed action row, so reviewing,
stopping and discarding require no scrolling. The save form keeps its actions
fixed too, with the remote and button fields side by side in landscape. Signal and frequency lists scroll
independently. Files retains swipe-to-delete and routes RAW captures to the
laboratory. Rotation rebuilds on a UI timer, preserving the current operation.

The simulator regression verifies direct transmission is requested exactly
once without a modal, fixed actions remain in the viewport before and after
rotation, and remote associations and original RAW files survive the workflows.

## 7. Boundaries

- **Transmitting takes a deliberate tap**, on Send or on a remote's button, and
  goes out on the signal's own frequency through the antenna path for its band. The app
  checks neither that the band is permitted nor the time on air. There is no
  jammer, no continuous carrier and no rolling-code brute force: this is a tool
  for signals the user owns.
- **No Keeloq keystore.** It is an encrypted manufacturer-key file this project
  cannot ship; without it Keeloq-family remotes are not decoded.
- **`bin_raw`** is not registered.

## 8. The LR2021 backend

The V1 TFT SKU, V2 and the AIR carry an LR2021 — Meshtastic's LoRa chip — and no
CC1101 unless the keyboard is fitted (the AIR takes no keyboard). The app receives on it when there is no CC1101:
`board_subghz_radio()` picks the CC1101 whenever the accessory is there and the
LR2021 otherwise, so the whole app — Listen, Record, Saved, the detection
assistant, the analyser — runs unchanged, and plugging the keyboard back in
returns it to the CC1101 on the next start. It also transmits — AM presets on
the chip's OOK modem, FM presets from the chip's synthesizer (§8.2) — so Send
and `.sub` replay work whichever radio is fitted.
§8.1–8.3 are the measurements the backend stands on, taken on
a V1 with an LR2021 and no keyboard.

**How it is wired.** For the AM presets, the LR2021's own CPU slices the OOK envelope (power over
24 µs, a floor learned from quiet samples, on at +10 dB and off at +7, a sample
worth 8 µs) from its raw baseband, and the P4 reads only the runs
(`board_lora_subghz`, §8.4); `board_subghz.cpp` pushes them to the same decoder
worker through its external source (`flipper_subghz_rx_start_external`), so the
decoders, the frame, the recorder and the signal list are the CC1101's. When
the chip's program does not start, `board_lora_iq` streams the raw I/Q instead
and the same slicer runs on the P4 (§8.3). For the FM presets the P4 makes the
runs from another I/Q stream (§8.6). The analyser reads the LR2021's RSSI
over the same band plan through the lend API. Borrowing the radio pauses
Meshtastic (the freq chip shows it), and the CC1101 always wins when both are
there. The slice decoded a real fan remote live, frame-for-frame with the
offline path, on V1 (§8.3).

### 8.1 Receiving: there is no GDO0

The LR2021 has **no pin that carries the demodulated bit** (its DIO functions
are IRQ, RF switch, GPIO, clocks and TX/RX triggers) and its OOK modem only
delivers packets. RMT has nothing to time. Two other ways in:

- **RSSI polling** in continuous RX: 105 µs a read through our driver, gaps to
  280 µs. A 300–400 µs OOK pulse would be timed to ±30 %; too coarse.
- **Raw I/Q from the ROM**: an undocumented command (`0x0290`, ROM 1.24 only —
  the version fitted) routes baseband samples to the RX FIFO, found by
  [lr2021-sdr](https://github.com/SAMS0N1TE/lr2021-sdr) (MIT), whose library is
  vendored unmodified in `libraries/lr2021-iq` (`tools/vendor-lr2021-iq.sh`).
  Its `lr2021_iq.c` ran over our `LrContext` at 10 MHz:
  - **125,000 complex samples/s with no FIFO loss for 2 × 30 s**, using the
    1 KiB FIFO (the 256-byte one overflows in 3 ms). One sample is 8 µs.
  - **It costs a core**: the SPI bus is 98 % busy (62 % FIFO reads of ~207 µs,
    36 % level polls of ~122 µs) and the loop never yields. Sleeping 1 ms when
    the FIFO is low overflows it. The idle task then trips the task watchdog
    at 5 s, whose dump looks like a 120 ms chip stall.
  - **The samples are after the AGC**: a carrier stood 15 dB over the floor
    with AGC and 37 dB with the gain fixed (`lr20xx_radio_common_set_agc_gain`,
    G10). An envelope detector needs the gain fixed.
  - **The passband is about ±40 kHz** around the tuned frequency, not the
    31.25 kHz LoRa bandwidth the command is configured under: the board's
    880 MHz spur fell 2–7 dB at ±30 kHz, 8–14 dB at ±50 and to the floor at
    ±80. The CC1101's OOK preset listens across 650 kHz, so a remote that
    drifts tens of kHz needs tuning to it first — which the analyser's RSSI
    sweep on the LR2021 can do (ESPECTRO §8).

**A real remote decoded through Flipper's own decoders.** A 433.92 MHz fan
remote, sliced from the I/Q envelope (power smoothed over 24 µs, a threshold
10 dB over the median floor with 3 dB of hysteresis, runs under 24 µs folded
in) and fed to `flipper_subghz_decode_raw` with the OOK650 preset: 4 of 4
strong presses decoded as Holtek HT12X / CAME 12-bit, eight distinct button
keys, Te 336–337 µs. A press only 14 dB over the floor did not decode.

### 8.2 Transmitting

`board_subghz_transmit` keys the pulse list the way the preset modulates: AM650
and AM270 on the OOK modem, FM238 and FM476 from the synthesizer.

**AM presets on the documented OOK modem** (`board_lora_ook_tx`,
board_lora_iq.cpp). A pulse list is quantised to the modem's bit grid — 10 µs a
bit (100 kbps), each run `round(|µs|/10)` bits of 1 (carrier on) or 0 — and
packed MSB first into the OOK packet payload, with no preamble, sync, CRC,
encoding or header, so what goes on air is the envelope the CC1101 would have
sent. The FIFO is fed as it drains, as the walkie's packet TX does
(`board_walkie.cpp`); the LF PA at the band's ceiling; the radio borrowed for
the burst and given back. `board_subghz_transmit` sends the same bytes whichever
radio is fitted, so Send, the remote library and `.sub` replay all work.

**FM presets from the synthesizer** (`board_lora_fsk_tx` →
`board_lora_pll_fsk_tx`). No documented modem takes an FSK timing list, so the
chip's own CPU plays it: with the radio sending a carrier (`SetTxTestMode`), the
sub-GHz program writes the synthesizer's frequency word per run, carrier + dev
for a positive run and carrier − dev for a negative one — 2,380 Hz for FM238
and 47,607 Hz for FM476, the CC1101 presets' `DEVIATN` — at the PA power the
caller asks. The list goes to the chip's RAM first (up to 4,096 runs) and is
played without anything streamed (§8.4).

**FM238 as I/Q**, for a list the chip's table cannot hold or a chip whose
program does not load. The list becomes baseband (`lora_fsk_iq.c`): a phasor of
radius 48 turning at +2,380 Hz for a positive run and −2,380 Hz for a negative
one, continuous in phase, each run's end rounded on the absolute time, and each
burst's last tone held 8 pairs more — lr2021-sdr measured a receiver losing
the last bit of an I/Q burst without them (its `research/live-tx-rx`). The
I/Q transmit compresses tones past ~28 kHz (lr2021-sdr: a 50 kHz tone came
out at 12.2 kHz, and near the edge the frequency moves with the amplitude), so
it is given at most 20 kHz (`LORA_FSK_MAX_DEV_HZ`). FM476's 47,607 Hz is past
that: an FM476 list the synthesizer cannot play is refused, and the app shows
the transmit as failed. lr2021-sdr's
`lr2021_iq_transmit` plays the pairs through the ROM's undocumented I/Q transmit
(`0x0293`) at 125,000 pairs a second, the rate lr2021-sdr found to keep a 2-FSK
deviation (76,800 halves it, 38,400 inverts it), inside its tested contract
(`LR2021_IQ_TX_CHECKED`: LF PA, 150–960 MHz, at most +10 dBm, |IQ| ≤ 56,
900 ms a burst). A burst holds 32,767 pairs (262 ms); a longer list goes as
several, each ended on a run boundary, with the chip's reset between them. The
library feeds the 1 KiB TX FIFO by polling, so the burst runs like the stream:
priority 1 on core 1.

Measured on V1 at 433.92 MHz and 0 dBm, the FIFO feed (it does not depend on
the deviation): 200 runs of ±400 µs at ±47,607 Hz (one
burst, 164 ms with setup and recovery) and 1,500 runs at ±2,380 Hz (three bursts,
838 ms) both ended in TX_DONE with no FIFO error, the TX FIFO never under
725 bytes, through 1,020-byte FIFO writes.

The on-air check of both paths is a decode of an LR2021 transmit by the
keyboard's CC1101 on a second board (this one has no second receiver);
it is
**not done**.

### 8.3 The stream, measured

The fallback receive path streams I/Q on a pinned task and slices the envelope
live into the pulse list the decoders and RAW recorder take; the analyser uses the RSSI
sweep; transmission goes through the OOK modem; and the app borrows the radio
from Meshtastic the way Espectro does (ESPECTRO §8.3) for as long as it listens.
These measurements (V1) set its shape.

**The stream's cost.** lr2021-sdr's loop driven through the LR2021's own
`spi_device`, with the bus acquired for the session, DMA-capable internal
buffers, `override_freq_hz` and BUSY read from GPIO 6 (the fast path), against
the generic `LrContext` (bus acquired per transaction, buffers the DMA has to
bounce):

| Path | 125 kS/s | 250 kS/s (LoRa BW 62.5) | 500 kS/s |
|---|---|---|---|
| `LrContext`, 10 MHz | 5 s clean, 313 µs a loop | overflows in 7 ms | — |
| Fast path, 10 MHz | 5 s clean, 241 µs a loop | — | — |
| Fast path, 16 MHz | 5 s clean, FIFO peak 148/1024 | **2 × 10 s clean, peak 532–684** | overflows at once |

250 kS/s would double the passband to about ±80 kHz. (20 MHz also runs
250 kS/s but is above the datasheet's 16 MHz.) The loop polls without pause:
`vTaskDelay(1)` sleeps 1.8–2 ms against a FIFO that fills in 2 ms (1 ms at
250 kS/s) and overflows. A 400–500 µs `gptimer` alarm keeps 250 kS/s clean, but
a loop takes ~420 µs, so it sleeps 0.7 % of the time; at 125 kS/s one wake took
5.2 ms with core 1 idle and the FIFO overflowed.

**The chip's FIFO-threshold IRQ does not help on V1.** `LR20XX_SYSTEM_IRQ_FIFO_RX`
on DIO11 reaches the P4 only as the XL9535's INT, which stays low until both
expander ports are read over I2C — 965 µs on average (1.45 ms peak idle, 5.8 ms
during the stream). Every wake pays it: most of the FIFO's 2 ms at 125 kS/s and
all of its 1 ms at 250, so both overflow at once. On V2 the IRQ is a direct GPIO
(5) without that cost; not measured, no board.

**So the stream runs at the lowest priority instead.** A busy loop at priority
1–2 on core 1, below everything that needs that core, runs 125 kS/s clean for
30 s at both priorities (longest gap between FIFO services 500–590 µs, FIFO peak
240–256 of 1024). At 250 kS/s priority 1 runs 30 s clean but priority 2 loses
data after 4.4 s to one 6.4 ms gap: with 1 ms of FIFO the margin is one
preemption. The V1 backend streams 125 kS/s (±40 kHz) at priority 1 on core 1,
owning that core's idle time while it listens. Its idle task leaves the
watchdog meanwhile through `esp_task_wdt_reconfigure`, which also unhooks the
idle callback: removing the idle task with `esp_task_wdt_delete` alone left the
hook feeding a task the watchdog no longer knew, and every pass of the idle
task printed an error line — ~6 ms of UART on core 1 that overflowed the FIFO
at the start of each stream.

**One open-ended session per listen** (`lr2021_iq_stream_session`), not 60 s
streams re-armed back to back. Its FIFO reads and level checks (V1, 433.92 MHz,
6 s each, 125 kS/s):

| FIFO read | Level read | Level reads | Longest gap | Restarts |
|---|---|---|---|---|
| 256 B | 1 pass in 4 | 7,667 | 0.88 ms | 0 |
| **256 B** | **1 pass in 8** | **3,926** | **0.87 ms** | **0** |
| 512 B | 1 pass in 4 | 7,709 | 1.31 ms | 0 |
| 1,020 B | every pass / 1 in 4 | — | ~1.9 ms | 11 / 5 |

Between level reads the library reads 90 % of what the nominal rate delivered
since; a wrong guess is a FIFO underflow the checked stream rejects before the
block is published. 1,020-byte reads are lr2021-sdr's figure on its own
register-level SPI at 26.67 MHz; through this driver at 16 MHz they leave
~1.9 ms between passes against a FIFO that fills in 2 ms, and overflow. The
backend reads 256 bytes with a level read in eight passes. The session ran
clean at 85, 95, 100, 104, 110, 120, 1,300, 2,600 and 2,740 MHz (HF path from
1.5 GHz). Below 100 MHz the synthesizer's word is written by hand and its lock
checked (ESPECTRO §8.1); a session that does not lock ends at once.

**Live slicing works.** The 125 kS/s stream at priority 1 on core 1 (fast SPI
path, gain fixed at G10) slices every block in the stream's own sink — power
over 24 µs, floor learned from quiet samples, on at +10 dB, off at +7, runs under
24 µs folded in — and hands runs through a ring to a task on core 0 feeding live
instances of every Flipper decoder. The same runs, kept and decoded afterwards
with `flipper_subghz_decode_raw`, give the same result. Three 15 s windows with
the fan remote:

| Window | Stream | Runs | Live decodes | Offline, same runs |
|---|---|---|---|---|
| 1 | no loss, gaps ≤ 562 µs | 1,147 | 3 keys (6F, 7F, 7D), Holtek HT12X + CAME | identical, frame for frame |
| 2 | no loss, gaps ≤ 553 µs | 4,993 | 6 keys (7D, 7F, 6F, 75, 77, 7E) | identical |
| 3, no presses | no loss | 1 | none | none |

Slicing costs 2.4 % of the stream's time, the decoders 0.2–1 % of core 0; the
ring peaked at 11 runs and dropped none. No false decode in the quiet window.

FM238 and FM476 need an FM discriminator on the samples, and a wider stream
than this one: §8.6.

### 8.4 The chip's own CPU

The LR2021 has an ARCv2 CPU and a 4 KB Patch RAM the host can load
(ESPECTRO §9). `components/board/pram/radio.c` is a program for it, built with
a GNU ARC cross compiler (`pram/build.sh`; the binary, `radio.bin`, is checked
in) on what
[lr2021-re](https://github.com/beala/lr2021-re) (MIT) measured: the CPU reads
the RX FIFO by moving its base between two buffers in RAM and takes over
IRQ 42 for "buffer full" (its `demod.c`), and a write of the synthesizer word
at `0xF40144` moves a running carrier within ~2 µs, flat in FM to 100 kHz (its
`pll.c`). The chip holds one program at a time and a reset clears it, so each
borrower loads its own and resets the chip before giving it back
(`board_lora_pram.h`, shared with the Zoom's FFT). The same program also
carries the walkie talkie's FM receiver (WALKIE §9) and the ADS-B packet
filter (TRAFFIC §8.4).

**Receiving.** The receive configuration is the stream's (§8.3: source 2,
int16 pairs at 125 kS/s, gain G10), routed into the FIFO at two 480-byte
buffers (0.96 ms each). The handler slices each one with
`pram/ook_slicer.h` — the P4 slicer in integers — and leaves the runs in a
256-entry ring; a task on core 1 reads them every 5 ms. Measured on V1:

- **No sample lost**: 5,095 buffers in 4.97 s (the 1,042 a second 125 kS/s
  makes), no overrun and no ring drop in any session; the handler ends at most
  132–140 bytes into the next buffer, ~0.27 ms of the 0.96.
- **The same slicer**: on the same 20 s of samples at 869.525 MHz, through the
  stream, the integer slicer gave 261,698 runs and the P4's float one 261,712,
  with the same floor. `test/host/test_lora_ook_slicer.c` checks it against
  the pulse lists its test signals are made from (a PT2262 frame at 12 and
  20 dB, frame ends, a 600 ms carrier, clipping, a full ring).
- **A quieter receiver**: on the same channel the chip's path heard ~5,000
  noise highs in 10 s where the stream heard ~60,000, with a floor 1.2 dB lower,
  over three alternations. Keeping the bus 89 % busy with reads during the
  chip's own receive brought it to the stream's numbers (floor +1.1 dB, highs
  ×6): the SPI traffic of the stream is heard by the radio.
- **Its cost**: a status read is 215 µs, a read of 64 runs 348 µs, the RSSI
  158 µs every 50 ms: ~5 % of the bus in a quiet band and ~33 % with the ring
  full every poll, against 98 % for the stream, and no core spinning.

The decode of a real remote through this path is owed: none was at hand, and
the stream's decode (§8.3) stands on the same slicer.

**Transmitting.** The run table sits in the RAM bank lr2021-re's FFT captures
into (`0x804000`, 4,096 runs of a level bit and up to 32,767 µs), written with
`WriteRegMem32` 32 words at a time and read back before the carrier comes up.
The CPU runs at 32.0 MHz in TX and a run costs 26 cycles on top of its delay:
with that, 4,000 runs of 100 µs played in 400,010 µs, 2,000 of 15 µs in
30,003 µs and one of 30 ms in 30,005 µs (V1, 868.3 MHz, −9 dBm). Interrupts
are off for a call and the host's BUSY wait ends near 1 s, so a list plays in
calls of up to 200 ms, each ending on its longest run, which the next call's
start stretches by ~80 µs: 3,000 runs of 300 µs at FM476 went in five calls,
900.66 ms for 900 ms. The bus is free between calls. A 200-run list takes
~200 ms from the call to the radio back with Meshtastic, ~67 ms of it the
setup and program load. A list over 4,096 runs (5,000 in the test) goes as
I/Q instead at FM238 and is refused at FM476 (§8.2). Meshtastic heard the mesh again after each borrow, and ADS-B gave
the radio up and took it back around each one.

The decode of these transmissions by a CC1101 is owed, as for the I/Q path:
the deviation stands on lr2021-re's measurement of the synthesizer word, not
on one of ours.

### 8.5 V1's SX1262

The V1 AMOLED SKU carries an SX1262 instead of the LR2021. It has no OOK
demodulator, no pin with the demodulated bit and no CPU to load, so the P4
reads the envelope itself (`board_sx1262_ook.cpp`, V1 only): the chip sits in
GFSK continuous receive behind its 234 kHz filter, wide enough for a remote
tens of kHz off, and a task on core 1 sends `GetRssiInst` over the bus as
fast as it answers. The runs go to the same external source as the LR2021's,
so the decoders, recorder and lists are the CC1101's. `board_subghz_radio()`
returns `BOARD_SUBGHZ_RADIO_SX1262` when there is no keyboard and no LR2021.

**Measured on V1** (433.92 MHz, external antenna, remotes under 1 m): about
12,000 reads a second through the app, a Nice FLO remote decoded 15 times a
second while held, and a CAME / Holtek HT12X remote decoded as well. Three
things decide that rate, each measured:

| What | Read interval |
|---|---|
| A plain `xTaskCreate`: the task's stack lands in LP RAM, where every stack access is ~100× slower, the SPI driver's transaction included | ~470 µs |
| Buffers that are not whole cache lines: ESP-IDF allocates a DMA bounce buffer for every transfer | +135 µs |
| Stack in PSRAM (`xTaskCreatePinnedToCoreWithCaps`), reads of one 64-byte cache line into aligned buffers | ~83 µs |

The "fast RSSI" registers antirez's ADS-B receiver sets (`0x0807`, `0x089B`)
put the floor at −86 dBm at 433 MHz, so they stay untouched; a carrier moves
the reading from the floor (−110 dBm) to its level (−55 to −83 dBm) from one
read to the next.

The slicer is `board_subghz.cpp`'s, in dB: on at 12 dB over a floor learned
in the first 2,000 reads, off under 9 dB, the floor following quiet readings
only, runs of a single reading (under 120 µs) folded into their neighbours,
20 ms of quiet ending a frame. Widths come out in steps of one read (~80 µs),
which the decoders tolerate. The task runs at priority 10: at 3, other tasks
took the core long enough to merge a pulse with the next or stretch it towards
the other symbol's width, and a CAME / HT12X remote occasionally decoded with
a well-formed but wrong key -- which, saved and sent, a ceiling fan ignored.
It gives the bus and the core away after 5 ms of quiet and at least every
250 ms, so the idle task runs.

**The analyser** reads the SX1262's RSSI over the same channel plan through the
lend API, recalibrating on entering each band: calibrated only at the plan's
first channel (281 MHz), its image rejection let a remote on 433.92 MHz show in
434.42's channel and the detection assistant picked that one. With the
calibration, the remote reads 30–50 dB over the floor on 433.92 and the
channels either side stay at the floor; a pass over the plan takes ~26 ms.

**Transmitting** moves a carrier over SPI (`board_sx1262_pulse_tx()`), since the
chip has no OOK modem. Turning the carrier off is what cannot be fast: leaving
TX -- to FS, either standby or RX, at any power and the shortest ramp -- keeps
the chip busy for 690–720 µs, longer than a remote's 320 µs gap.
`SetRfFrequency` takes effect in TX with ~2 µs of busy, so the carrier stays on
for the whole list and every gap parks it on another band, at the chip's least
power:

| Sending on | Gaps parked on | Power of a pulse | While parked |
|---|---|---|---|
| more than 20 MHz from 869.525 MHz | 869.525 MHz (869.40–869.65 MHz, 500 mW at a 10 % duty cycle) | 22 dBm, the chip's ceiling | −9 dBm |
| 869.40–869.65 MHz | 433.92 MHz | 22 dBm | −9 dBm |
| elsewhere within 20 MHz of it | 433.92 MHz | 14 dBm, what 868 MHz takes | −9 dBm |

- **The power is register `0x0883`** (jeffersonpimenta/sx1262-re), dB over −9 dBm.
  It acts in microseconds; `SetTxParams` does nothing while the chip is in TX.
- **The move makes the edge, not the power.** At −9 dBm on its own frequency the
  carrier is 33 dB down, and the LR2021 a metre away hears no gap at all. Lowered
  before the move, it makes each pulse ~50 µs longer at that distance. So the power
  drops once the carrier is parked and rises 45 µs before it comes back.
- **On 433.92 MHz it never passes 10 dBm**, that band's limit: a stronger pulse starts
  and ends with some 45 µs at 10 dBm.
- **A gap under 150 µs stays at the edges' power**: there is no time for both writes.
- **A parking spot a few MHz away is not enough**: at +2 and +5 MHz the LR2021 still
  heard the gaps.

**FM presets move it between two tones**, the carrier plus and minus the
deviation, by the frequency's registers (`0x088B`–`0x088E`). `SetRfFrequency` keeps
the chip busy ~35 µs, too long for a tyre sensor's 50 µs pulses.

A task on core 1 at priority 20 writes each edge at its instant on `esp_timer`,
5 µs late at most; every edge is the same write, so its latency shifts them alike.

**Measured on V1**, received by the LR2021 board a metre away, every run of a frame
within 45 % of its length:

| What | Frames whole |
|---|---|
| OOK, 338/676 µs, 433.92 MHz | 120 of 120; the runs arrive as 331/669, by the envelope |
| OOK, 100/200 µs, 433.92 MHz | 119 of 120 |
| OOK, 338/676 µs, 868.35 MHz, 14 dBm | 52 of 120. The place's own noise there breaks them: the CC1101 sending the same gives 39 |
| FM476, 50/100 µs, 433.92 MHz | 20 of 20 |
| FM238, 500/1000 µs, 433.92 MHz | 20 of 20 |

On the parking spot the level is 43 dB under a full-power carrier's at 869.525 MHz and
22 dB under a 10 dBm one at 433.92. Over a whole send the mean is 14 and 17 dB
lower than parked at the edges' power, because of the moments around each edge. A ceiling fan's receiver
answers an OOK send keyed by moving the carrier on 433.92 MHz. Borrowing the chip pauses
Meshtastic, as with the LR2021.

### 8.6 The LoRa chips in FM

No pin of the LR2021 or the SX1262 carries the demodulated bit in FSK either, and
their packet modems need the format beforehand. The runs of FM238 and FM476, and
of `os_rf.h`'s FSK PULSES, are made on the P4 from the chip's samples
(`board_lora_fsk.cpp`).

**The LR2021's stream** is broadcast FM's (`board_iq.h`): 250 kS/s behind the chip's
250 kHz filter, flat to about ±100 kHz. The 125 kS/s stream of §8.3 passes
±40 kHz, less than a tyre sensor's two tones once its transmitter is off
frequency. The chip's own CPU, which slices OOK, has no Patch RAM left for this
(§8.4).

**The slicer** (`components/board/fsk_slicer.c`, plain C) multiplies each sample
by the conjugate of the one before and sums five of those products, 20 µs. The
angle of the sum is the frequency. Its length against the power says how steady
the frequency is: noise turns at random and a carrier does not, so that ratio is
the squelch, and it needs no signal level. The threshold is the middle of the
two tones, which are followed, so a transmitter 20 kHz off is sliced about its
own centre. Deviations of 12 kHz and less (FM238) are first filtered and
decimated by four. The level waits 0.4 ms for the squelch's verdict (1.5 ms for
FM238), so the start of a frame is kept.

**It has a task of its own, on core 0.** In the stream's sink, on core 1, it
delayed the reads of a FIFO that fills in 2 ms: 51 to 66 cuts in 60 s. On its
own task, none in 80 s.

**Measured on two V1 boards** about a metre apart, in the full system: the
CC1101 of one transmits at 433.92 MHz and the other receives with its LR2021.
The transmit power was lowered in steps, and every kind of frame was sent at
each. Princeton is a 24-bit code of 400 µs pulses; the tyre sensors are
rtl_433's recordings, ±41 kHz with 50 µs half bits, read by the Sensors app's
decoders from the PULSES bursts.

| Signal | −45 dBm | −72 dBm | −90 dBm | −100 dBm |
|---|:-:|:-:|:-:|:-:|
| FM476 (±47.6 kHz), Princeton | ✅ | ✅ | ✅ | ✅ |
| FM238 (±2.4 kHz), Princeton | ✅ | ✅ | ✅ | ✅ |
| Six tyre sensors, ±41 kHz | ✅ | ✅ | ✅ | ✅ |

- Each of the six tyre sensors was read 25 or 26 times out of about 26. Three
  more recordings, of sensors whose first burst alone does not decode, were not
  part of this. A fifth step, under −105 dBm, was not read.
- Princeton's 400 µs came out as 399 and 400 µs. Runs of a tyre frame are within
  a few µs of the ones sent.
- Nothing on the air: no burst in 20 s, twice, with a floor near −116 dBm.
- **The CC1101 loses the first ~0.5 ms of an FM transmission**, seen in the
  LR2021's raw samples: its carrier appears after the first pulses have gone. It
  samples its input at eight times its data rate, 26 µs apart at the FM476
  preset's 4.8 kbps, so what it sends has edges that far off; the measurements
  above raise that rate to 77 kbps.

| Cost, of one core | Core 1 | Core 0 |
|---|---|---|
| The stream | 55 % | |
| The slicer, FM476 and tyre sensors | | 16 % |
| The slicer, FM238 | | 6 % |

**The SX1262's stream** is made from the signs of its I and Q, which it can put
on two pins (`sx1262_band.h`, `board_sx1262_iq.cpp`): 250 kS/s again, flat to
±100 kHz behind the chip's 467 kHz filter, into the same slicer. SPI cannot read
while the pins carry the signs, so the level is read between frames, four times a
second; during one it is worked out from the signal's share of the power, which
stops growing 20 dB over the noise.

Measured through `os_rf.h`'s driver on V1 at 433.92 MHz, FSK frames of 160 bits
sent by the LR2021 of another board:

| Signal | Frames | Pulse widths, mean error |
|---|---|---|
| ±40 kHz, 50 µs (a tyre sensor's), −84 dBm | 20 of 20, and 20 of 20 with Maps open | 1 µs |
| FM476, 200 µs, −81 dBm | 10 of 10 | under 1 µs |
| FM238, 250 µs, −78 dBm | 10 of 10 | 9 µs |
| ±40 kHz, 50 µs, 19 dB weaker | 17 of 20 | 2 µs |

The stream takes 42 % of core 1, 48 % with Maps open, and lost nothing in any of
those runs of 16 s. Both FM presets of this app open on it; no real FM remote has
been tried.

Host tests (`test/host/test_fsk_slicer.c`) slice signals built from a pulse
list, up to 20 kHz off frequency, 15 to 18 dB over the noise: every case gives
the list back in 49 or 50 frames of 50, and 10 s of noise give no pulse.
