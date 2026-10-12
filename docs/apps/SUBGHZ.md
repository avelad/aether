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
