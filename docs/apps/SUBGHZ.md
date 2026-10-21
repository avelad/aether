# Sub-GHz: the CC1101 on Flipper Zero's stack

> **Reasoning and structure, not status.** What works on hardware lives in
> [ROADMAP.md](../ROADMAP.md) (section K). This document is why the sub-GHz radio
> runs Flipper's code, how the port is put together, and what the hardware
> taught. It replaces the former `SUBGHZ-ANALYSIS.md` and `SUBGHZ-PORT.md`.

The 300–928 MHz radio is a TI **CC1101** on the T-Mix-RF module of the keyboard
accessory, so the app exists on V1 and V2 only while the accessory is attached
(`needs_keyboard`). Landscape is its primary orientation.

---

## 1. Why Flipper's stack

The CC1101 is **the exact part the Flipper Zero uses**, both projects are
GPL-3.0, and sub-GHz is not one protocol but ~55, each a set of hard-won timing
constants. Writing our own decoders would re-derive a decade of other people's
radio archaeology. The NFC port ([NFC.md](NFC.md)) established the shape —
vendor their tree verbatim, own a thin ESP-IDF seam — and sub-GHz fits it
better than NFC did: its protocol code is pure arithmetic over
`(level, duration)` pairs with no chip in it.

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

**GDO0 being a real GPIO is the fact the whole port rests on.** Had it landed on
the expander, as power and the antenna switch did, edge-accurate capture would
have been impossible.

**The antenna path follows the frequency.** `board_subghz_start()` derives it,
so an app can never tune without switching. The switch is on the accessory's
I²C bus, shared with its expander; a switch write that fails silently leaves
the chip tuned behind the wrong filter, so `set_antenna()` retries.

---

## 3. Layout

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
format defines. The pre-`.sub` `.asub` records are still read, never written.

### 4.5 The analyser

A 35-channel band plan swept at 4 ms dwell (about 5 sweeps a second); reception
stops while it runs. Any channel it finds can be handed to Listen. It answers
the question that comes before every other one: *where* is the signal.

**Each channel learns its own floor** -- down at once to a quieter reading, up
slowly -- and a reading counts when it rises 12 dB above it, or three times the
channel's usual wobble if that is more. Measured on V1 in a quiet room
(2026-10-06): clean channels read -91.5 dBm, but 925/927/928 MHz carry
GSM/LTE-900 downlink at -61 to -75, 779 MHz LTE-800 downlink swings between
-87 and -54, and 868.35 sits at a steady -74. Against the single floor it used
to have (the quietest channel's), fourteen channels were "found" on every pass
with nothing transmitting; now a minute of silence leaves one or two stray
readings, and 779 MHz shows a few when the cell is busy -- real energy, just not
a remote.

**Checked on V1** with LoRa at 869.618 MHz from a T-Deck about a metre away and
from the board's own SX1262: found on the nearest channel, 868.95 MHz (peak -42
dBm from the T-Deck, -18 from the board's own radio), within a sweep of each
transmission. The board's own LoRa, centimetres from the CC1101, also leaves a
single stray reading on several distant channels: the front end is overloaded,
not the sweep wrong. A remote on 433.92 MHz has not been swept yet.

---

## 5. What the hardware taught

The first hardware session (2026-09-21/22) went from "it links" to
`CC1101 version 0x14` and `listening on 433919830 Hz` through faults no
simulator could show.

- **The CC1101's bus has no hardware CS.** The boot log says so:
  `HardwareSpi config cs: 27` for the ST25R3916, `cs: -1` for the CC1101.
  LILYGO lower the pin by hand inside `Cc1101::Transfer`. The bridge now drives
  CS (GPIO 36 on V1, 31 on V2) around each burst and waits for CHIP_RDYn on MISO
  while it is low.
- **Reset needs the datasheet's delays.** `cc1101_reset()` spaces its CS edges
  1 µs apart, which an STM32 stretches and this bus does not. Replaced with the
  sequence at LILYGO's measured delays (5/10/50 µs, CHIP_RDYn, `SRES`, wait).
- **`malloc` returns zeroed memory on a Flipper** and the vendored code relies on
  it (a decoder left its Manchester state uninitialised and indexed a table with
  heap garbage). The vendored sources compile with
  `-Dmalloc=flipper_subghz_alloc`, which keeps that promise.
- **An `assert()` in a radio driver aborts the firmware.** Every accessor in
  `cc1101.c` ends in one, so the chip layer uses their tables and arithmetic but
  its own transfers, which report instead of panicking.
- **Never `DeinitCc1101`.** LILYGO's object owns the SPI *device* on the shared
  bus; deinit tears it down under Flipper's driver (the NFC port's trap). Stop
  is idle + sleep.
- **Internal RAM is the budget.** Linking the RMT driver cost ~4 KB of internal
  `.text` on a tree with ~7 KB to spare before the boot-time internal reserve
  failed, and the first flash crash-looped. The app's buffers and two other
  apps' cold tables moved to PSRAM; the 64 KB reserve was left alone because
  SDIO DMA and the crypto accelerators depend on it.

The simulator caught one bug no build would: an inner `lv_obj` container is
clickable by default and swallowed every press on a list row's protocol name.

---

## 6. The app

Four segments — **Listen, Record, Saved, Analyse** — with a frequency chip that
also shows which antenna path is in circuit. Landscape is two panes (list left,
live signal or record right, per [UI-DESIGN.md](../UI-DESIGN.md)); portrait stacks
them. In portrait the frequency and Remotes action share a separate full-width
row; the signal list and live monitor also span the full width. Rotation
recomposes these panes from a UI timer, rather than creating widgets inside a
resize event. The keyboard is optional even here: every action is a touch target.

**Sending asks first, every time**, naming the protocol, frequency and
modulation about to go out. Not a setting, not a first-run warning.

### 6.1 Remote library

The **Remotes** button opens a searchable library. Each remote has a name,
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
The channel search covers the existing analyser plan; it is not a continuous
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
does not decode a signal on a wrong frequency. Hardware validation status and
user reports are recorded in [ROADMAP.md](../ROADMAP.md#sub-ghz-cc1101).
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

- **Receiving is unrestricted; transmitting is not.** A deliberate Send or
  remote-button tap transmits directly and follows the antenna path for the band. There is no
  jammer, no continuous carrier and no rolling-code brute force: this is a tool
  for signals the user owns.
- **No Keeloq keystore.** It is an encrypted manufacturer-key file this project
  cannot ship; without it Keeloq-family remotes are not decoded.
- **`bin_raw`** is not registered.

## 8. The LR2021 backend

The V1 TFT SKU and V2 carry an LR2021 — Meshtastic's LoRa chip — and no CC1101
unless the keyboard is fitted. The app receives on it when there is no CC1101:
`board_subghz_radio()` picks the CC1101 whenever the accessory is there and the
LR2021 otherwise, so the whole app — Listen, Record, Saved, the detection
assistant, the analyser — runs unchanged, and plugging the keyboard back in
returns it to the CC1101 on the next start. It also transmits, on the chip's
OOK modem (§8.2), so Send and `.sub` replay work whichever radio is fitted.
The app is gated by `present` (the accessory **or** an LR2021), not
`needs_keyboard`. §8.1–8.4 are the measurements the backend stands on; they
were taken on V1 (serial 5C84308131, no keyboard) on 2026-10-20/21 with
session probes since removed.

**How it is wired.** `board_lora_iq` streams the raw I/Q; `board_subghz.cpp`
slices the OOK envelope (power over 24 µs, a floor learned from quiet samples,
on at +10 dB and off at +7, a sample worth 8 µs) and pushes the runs to the
same decoder worker through its external source
(`flipper_subghz_rx_start_external`), so the decoders, the frame, the recorder
and the signal list are the CC1101's. The analyser reads the LR2021's RSSI over
the same band plan through the lend API. Borrowing the radio pauses Meshtastic
(the freq chip shows it), and the CC1101 always wins when both are there. The
slice decoded a real fan remote live, frame-for-frame with the offline path, on
V1 (§8.4).

### 8.1 Receiving: there is no GDO0

The LR2021 has **no pin that carries the demodulated bit** (its DIO functions
are IRQ, RF switch, GPIO, clocks and TX/RX triggers) and its OOK modem only
delivers packets. RMT has nothing to time. Two other ways in:

- **RSSI polling** in continuous RX: 105 µs a read through our driver, gaps to
  280 µs. A 300–400 µs OOK pulse would be timed to ±30 %; too coarse.
- **Raw I/Q from the ROM**: an undocumented command (`0x0290`, ROM 1.24 only —
  the version fitted) routes baseband samples to the RX FIFO, found by
  [lr2021-sdr](https://github.com/SAMS0N1TE/lr2021-sdr) (GPL-3.0). Its
  `lr2021_iq.c`, unmodified, ran over our `LrContext` at 10 MHz:
  - **125,000 complex samples/s with no FIFO loss for 2 × 30 s**, using the
    1 KiB FIFO (the 256-byte one overflows in 3 ms). One sample is 8 µs.
  - **It costs a core**: the SPI bus is 98 % busy (62 % FIFO reads of ~207 µs,
    36 % level polls of ~122 µs) and the loop never yields. Sleeping 1 ms when
    the FIFO was low overflowed it. The idle task then trips the task watchdog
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

**Built on the documented OOK modem** (`board_lora_ook_tx`,
board_lora_iq.cpp). A pulse list is quantised to the modem's bit grid — 10 µs a
bit (100 kbps), each run `round(|µs|/10)` bits of 1 (carrier on) or 0 — and
packed MSB first into the OOK packet payload, with no preamble, sync, CRC,
encoding or header, so what goes on air is the envelope the CC1101 would have
sent. The FIFO is fed as it drains, as the walkie's packet TX does
(`board_walkie.cpp`); the LF PA at the band's ceiling; the radio borrowed for
the burst and given back. `board_subghz_transmit` sends the same bytes whichever
radio is fitted, so Send, the remote library and `.sub` replay all work.

**Raw I/Q TX** (`0x0293`, undocumented) stays unused: the OOK modem is the
documented path and enough for a remote. The on-air check is a decode of an
LR2021 transmit by the keyboard's CC1101 on a second board (this one has no
second receiver); **owed** — see ROADMAP.

### 8.3 What a backend would be

The app already speaks only `board_subghz_*`, so an LR2021 backend is a board
file, not an app change: receive by streaming I/Q on a pinned task, slicing
the envelope live into the pulse list the decoders and RAW recorder already
take; analyse and spectrum with the RSSI sweep that exists; transmit through
the OOK modem. Before that, in this order:

1. **The stream's cost** — measured 2026-10-21, half done. A probe drove
   lr2021-sdr's loop (bandwidth check widened) through the LR2021's own
   `spi_device` with the bus acquired for the session, DMA-capable internal
   buffers, `override_freq_hz` and BUSY read from GPIO 6, against our
   `LrContext` as it is (polling transactions already, but bus acquired per
   transaction and buffers the DMA has to bounce):

   | Path | 125 kS/s | 250 kS/s (LoRa BW 62.5) | 500 kS/s |
   |---|---|---|---|
   | `LrContext`, 10 MHz | 5 s clean, 313 µs a loop | overflows in 7 ms | — |
   | Fast path, 10 MHz | 5 s clean, 241 µs a loop | — | — |
   | Fast path, 16 MHz | 5 s clean, FIFO peak 148/1024 | **2 × 10 s clean, peak 532–684** | overflows at once |

   **250 kS/s is in reach**, which would double the passband to about
   ±80 kHz. (20 MHz also ran 250 kS/s but is above the datasheet's 16 MHz;
   not an option.) **The core is not freed yet**: the loop still polls
   without pause. `vTaskDelay(1)` sleeps 1.8–2 ms against a FIFO that fills
   in 2 ms (1 ms at 250 kS/s) and overflows. Waking on a 400–500 µs
   `gptimer` alarm (an `esp_timer` in task dispatch was later still) kept
   250 kS/s clean, but a loop takes ~420 µs, so it slept 0.7 % of the time;
   at 125 kS/s one wake took 5.2 ms with core 1 idle and the alarms firing
   there, and the FIFO overflowed — not isolated.

   **The chip's FIFO-threshold IRQ does not help on V1** (2026-10-21).
   `LR20XX_SYSTEM_IRQ_FIFO_RX` on DIO11 reaches the P4 only as the XL9535's
   INT, which stays low until both expander ports are read over I2C — and
   that read takes 965 µs on average (1.45 ms peak idle, 5.8 ms during the
   stream). Every wake pays it, which is most of the FIFO's 2 ms at 125 kS/s
   and all of its 1 ms at 250: both overflowed at once. On V2 the IRQ is a
   direct GPIO (5) and this cost is absent; not measured, no board.

   **What V1 can do is give the stream the lowest priority instead.** A busy
   loop at priority 1–2 on core 1, below everything that needs that core,
   ran 125 kS/s clean for 30 s at both priorities (longest gap between FIFO
   services 500–590 µs, FIFO peak 240–256 of 1024). At 250 kS/s priority 1 ran
   30 s clean but priority 2 lost data after 4.4 s to one 6.4 ms gap: with
   1 ms of FIFO the margin is one preemption. So a V1 backend would stream
   125 kS/s (±40 kHz) at the bottom of core 1, owning that core's idle time
   while it listens (its idle task must leave the watchdog meanwhile); V2
   might stream 250 kS/s woken by the IRQ.
2. **Live slicing** — measured 2026-10-21, works. The 125 kS/s stream at
   priority 1 on core 1 (fast SPI path, gain fixed at G10) sliced every block
   in the stream's own sink — power over 24 µs, floor learned from quiet
   samples, on at +10 dB, off at +7, runs under 24 µs folded in — and handed
   runs through a ring to a task on core 0 feeding live instances of every
   Flipper decoder. The same runs were kept and decoded afterwards with
   `flipper_subghz_decode_raw`. Three 15 s windows while the fan remote was
   pressed:

   | Window | Stream | Runs | Live decodes | Offline, same runs |
   |---|---|---|---|---|
   | 1 | no loss, gaps ≤ 562 µs | 1,147 | 3 keys (6F, 7F, 7D), Holtek HT12X + CAME | identical, frame for frame |
   | 2 | no loss, gaps ≤ 553 µs | 4,993 | 6 keys (7D, 7F, 6F, 75, 77, 7E) | identical |
   | 3, no presses | no loss | 1 | none | none |

   Slicing cost 2.4 % of the stream's time, the decoders 0.2–1 % of core 0;
   the ring peaked at 11 runs and dropped none. No false decode in the quiet
   window.
3. **TX through the OOK modem**, checked on a receiver that is not this chip.
4. **Meshtastic**: the same lending Espectro uses (ESPECTRO §8.3), for as long
   as the app listens.

FM238/FM476 would need an FM discriminator on the samples; not looked at.
