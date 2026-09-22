# Porting Flipper Zero's sub-GHz stack to Aether (ESP32-P4)

The design argument, the hardware survey and the things that are *not* being
built are in [SUBGHZ-ANALYSIS.md](SUBGHZ-ANALYSIS.md). This file is how the port
is actually put together. Status lives in [ROADMAP.md](ROADMAP.md).

**Nothing here has run on hardware yet.** It builds, it links, it runs in the
simulator against a scripted signal. The CC1101 has never answered.

## Layout

- `libraries/flipper-subghz/` — Flipper's tree, **verbatim**. Never edited.
  Refreshed by `tools/vendor-flipper-subghz.sh` (records the upstream commit in
  `UPSTREAM.md`). That is all of `lib/subghz/` (the protocols, the blocks, the
  registry, the device preset tables), `lib/drivers/cc1101*`, the two
  `manchester_*` helpers, and `level_duration.h`. M\*LIB's `m-array.h` /
  `m-core.h` come from **its own** repository at the commit Flipper's submodule
  pins — a sparse clone of the firmware leaves `lib/mlib` empty, and every
  protocol reaches `<m-array.h>` through `types.h → environment.h →
  subghz_keystore.h`.
- `components/flipper_core/` — **ours**, and new: the half of the Furi shim that
  has no chip in it. Threads, per-thread flags, mutexes, delays, `FuriString`,
  the RNG, the GPIO shim with its chip-select sentinels, `furi_crash_impl`. It
  was inside `flipper_nfc` until this port needed it too; the split is the one
  [SUBGHZ-ANALYSIS.md](SUBGHZ-ANALYSIS.md) argued for.
- `components/flipper_subghz/` — **ours**: the ESP-IDF adaptation. The only code
  we maintain for sub-GHz.
- `components/board/board_subghz.cpp` — the hardware around the radio: the
  module's power rail, its three-way antenna switch, and a plain-C API.
- `components/app_subghz/` — the screen.

## The seam

Upstream's whole sub-GHz stack is hardware-free except for one file,
`targets/f7/furi_hal/furi_hal_subghz.c` (834 lines of STM32). Our replacement is
three:

| Ours | What it replaces |
|---|---|
| `flipper_subghz_spi.cpp` | `furi_hal_spi` for the CC1101, and `furi_hal_cortex`'s deadline timer |
| `hal/flipper_subghz_chip.c` | everything upstream's HAL does to the chip: reset, presets, frequency, RX/TX/idle, RSSI |
| `hal/flipper_subghz_rmt.c` | its TIM2 capture and its TIM+DMA playback |

Above them, `flipper_subghz_rx.c` is the worker, and
`flipper_subghz_protocol_defs.c` is the trimmed registry.

### SPI is simpler here than it was for NFC

Every access in Flipper's `cc1101.c` is **one** full-duplex burst of 1–9 bytes,
so each maps onto one hardware-CS transaction of our bus. The ST25R3916 needed
the buffered CS window (`flipper_nfc/flipper_hal_spi.cpp`) because its driver
holds CS low across several ops; the CC1101 does not, so the sub-GHz bridge is
`furi_hal_spi_bus_trx` and nothing else.

Two sentinels stand in for pins. `cs` is driven by the bus in hardware. `miso`
is what upstream polls for CHIP_RDYn while CS is low — which a hardware-CS bus
cannot expose — and `flipper_core`'s GPIO shim answers a sentinel read with
`false`, i.e. *ready*. That answer is made true by `board_subghz_start()`, which
waits 2 ms after waking the chip; the datasheet's SLEEP→ready is far under that.

### RMT is the timing engine

Upstream captures both edges of GDO0 with TIM2 in reset-slave mode at 1 µs and
plays pulse trains back with TIM+DMA. On the P4 both are RMT, and the fit is
close to exact: `rmt_symbol_word_t` **is** a pair of (level, duration) runs, so
the decoders' input needs no conversion at all.

Three things the P4 forces, all in `flipper_subghz_rmt.c`:

1. **Fifteen bits per duration.** `RMT_LL_MAX_IDLE_VALUE` is 32767, and the
   symbol's duration field is the same width, so at 1 µs a single level cannot
   exceed 32.767 ms. The idle threshold sits at 30 ms and the silence that
   *ends* a transmission is therefore never measured — it is **synthesised**, as
   one 300 ms low run, which is what the decoders' "long gap" tests want.
   Dropping it instead would glue two presses of a remote into one unparsable
   parcel.
2. **Reception is a transaction.** `flags.en_partial_rx` keeps one streaming
   while the buffer fills; on the last callback (idle) the ISR re-arms
   immediately, before anything else, so the stream has no hole in it.
3. **The drain is a task.** The ISR only copies symbols into a FreeRTOS stream
   buffer. Every decoder runs on the worker.

TX uses `rmt_new_simple_encoder()`, fed from the same signed-microsecond pulse
list the rest of the port speaks (positive = carrier on, the `.sub` RAW
convention). `eot_level` is 0: a high idle level is a keyed transmitter.

### The worker is ours, and the protocols are not

Upstream's `subghz_worker.c` + `receiver.c` do this job in ~270 lines, but
between them they pull in `SubGhzEnvironment` — the Keeloq manufacturer
keystore, which needs AES and a file on the card — and M\*LIB containers. What
they *do* for us is a stream buffer and a loop over the registry, so
`flipper_subghz_rx.c` does exactly that and stops. The protocols, which are the
part nobody should rewrite, are reached through the same `SubGhzProtocolDecoder`
vtable their own receiver uses.

The worker also keeps a **frame**: every run since the last silence. When a
decoder fires, the frame *is* the timing list that produced it, so a recognised
signal can be saved and replayed verbatim — which is what makes this phase
useful before a single encoder is wired up.

### The registry is trimmed, and on purpose

`flipper_subghz_protocol_defs.c` registers 23 **static-code** families
(Princeton, CAME, Nice Flo, Holtek, Linear, Gate TX, Megacode, Hörmann,
Magellan, …). The **rolling-code** ones (Keeloq, Nice Flor-S, Faac SLH, Somfy,
Came Atomo, Alutech, Star Line, Security+) are deliberately absent: they reach
for the keystore, and registering them with a NULL environment would not fail at
build time — it would fail at three in the morning against somebody's gate.
`raw` is absent too, because our capture keeps its own timings and the RAW
pseudo-protocol exists to stream a `.sub` through `flipper_format`.

Widening the list is an edit to that file and the matching line in
`CMakeLists.txt`. Nothing else.

### `flipper_format` is a stub, and this is the one to replace next

Every protocol's serialize/deserialize is written against Flipper's key-value
format, because `.sub` **is** that format. Our port decodes and stores the raw
timings in its own `.asub` record, so the format is needed at compile time and
never at run time — the same trick the NFC port used, with the two extra entry
points sub-GHz reaches (`flipper_format_write_header_cstr`,
`flipper_format_get_raw_stream`).

The cost of that shortcut is exactly two things, and they are worth naming:
**no `.sub` interchange with a real Flipper**, and **no transmit of a decoded
key** (regenerating a parcel from its fields goes through
`deserialize(FlipperFormat*)`). Replay of captured timings does not need it,
which is why it can wait.

## The hardware around the radio

`board_subghz.cpp` owns three things nothing else in the system knows:

- **The rail.** The T-Mix-RF module hangs off the XL9555's IO0; waking the
  accessory turns it on, and `InitCc1101` leaves the chip itself asleep, so it
  takes an explicit `Wakeup` to answer at all.
- **The antenna.** Two expander bits pick one of three filtered paths — 315,
  434, 868/915 MHz. `board_subghz_start()` derives the path from the frequency,
  so an app cannot ask for one without the other.
- **The chip handoff.** `chip().cc1101` owns the SPI *device* on the shared bus.
  `DeinitCc1101` would tear it down under Flipper's driver — the exact trap the
  NFC port hit. So stopping means idle + sleep, **never** deinit. Unlike NFC
  there is no second driver competing for the chip, so there is one owner and
  one session.

`board_subghz_signals()` hands out an **age**, not a timestamp: the board counts
in `esp_timer` microseconds and the UI in LVGL ticks, and a difference between
two clocks is a number that looks right until it does not.

## The app

`app_subghz` is `needs_keyboard`, like NFC and for the same physical reason.
Three segments — Escuchar, Grabar, Guardados — a frequency chip that also shows
which antenna path is in circuit, and a two-pane body in landscape (which is the
primary orientation here, because the radio arrives with the keyboard).

Sending asks first, every time, naming the protocol, the frequency and the
modulation about to go out. Not a setting and not a first-run warning.

The store is `/sdcard/subghz/*.asub`: plain text a person can read and a script
can parse, with the pulse list in the `.sub` RAW convention.

## Verified so far

**On hardware (2026-09-22): the app opens, the radio comes up, and the capture
reaches the decoders.** 140 s with the app open gave 1 ESP-ROM banner and 0
panics, and the log reads:

```
subghz_chip: CC1101 version 0x14
board_subghz: listening on 433919830 Hz (asked 433920000), preset 0
subghz_rx: 23 decoders armed
```

Still unproven: that a decoder recognises a real remote. That needs a
transmitter in the room, not another flash.

### Three faults stood between "it links" and that log

Opening the app aborted the firmware, and because the shell restores the last
app, the board then looped. One fault per layer, each found with a pty monitor
(`idf.py monitor` under `pty.fork()` — a hand-rolled reader gets nothing out of
this USB-JTAG part):

1. **Chip select was never asserted.** The two chips on that bus are not
   arranged alike, and the boot log says so: `HardwareSpi config cs: 27` for the
   ST25R3916, `cs: -1` for the CC1101. LILYGO initialise the CC1101's bus with
   `kPinNotConnected` and lower the pin by hand inside `Cc1101::Transfer`. The
   bridge had assumed the ST25R3916's arrangement, so every transfer went out
   with CS high and the chip never heard one. CS is now a real pin (`kCs`,
   GPIO 36), asserted around each burst, with CHIP_RDYn awaited on MISO while it
   is low — MISO stays a sentinel for Flipper's own pre-transfer poll, which
   happens when CS is still high and the line means nothing.
2. **Their reset timing is not ours.** `cc1101_reset()` spaces its CS edges 1 µs
   apart; an STM32 stretches that and this bus does not. Replaced with the
   datasheet's sequence at the delays LILYGO measured on this board (5/10/50 µs,
   then wait for CHIP_RDYn, strobe `SRES`, wait again).
3. **`malloc` returns zeroed memory on a Flipper** — their `memmgr` promises it
   and the vendored code relies on it.
   `subghz_protocol_decoder_power_smart_alloc()` mallocs its instance, sets two
   fields, and leaves the Manchester state uninitialised; the first captured
   edge indexed a four-entry transition table with heap garbage. The vendored
   sources now compile with `-Dmalloc=flipper_subghz_alloc`, which keeps that
   promise, and every decoder is reset after alloc the way upstream's receiver
   does.

**The lesson under all three: an `assert()` in a radio driver does not fail the
radio, it aborts the firmware.** Every accessor in `cc1101.c` ends in one. The
chip layer no longer calls anything that can — the register addresses, the
preset tables and the frequency arithmetic are still upstream's, unchanged, but
the transfers are ours and they report instead of panicking.

**The first flash crash-looped**, and the cause is worth keeping: linking the
RMT driver costs ~4 KB of internal `.text`, and the tree had ~7 KB of headroom
before the boot-time reservation of `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL`
(64 KB) fails — which it did, in `main_task`, before a single app log line. The
app's own buffers went to PSRAM (`EXT_RAM_BSS_ATTR`, ~14 KB) and two other apps'
cold tables followed through `main/aether_extram.lf`; the 64 KB reserve was left
alone, because `sdkconfig.defaults` records it as a measured figure that SDIO's
DMA and the crypto accelerators depend on. DIRAM free: 87,168 → 79,724 → 135,484.


- Firmware builds and links with all 23 protocols and the vendored CC1101
  driver; **0x462b70 bytes, 12 % of the app partition free**.
- Simulator: `--smoke` opens the app in both orientations and pokes every
  control; `--audit-fonts` prints `0 bad`; the store round-trips a saved signal.
- The simulator's scripted signals use a **real decoder's rendering** (what
  Flipper's `princeton.c` and `came.c` print), so the layout is exercised
  against the shape the firmware will produce.

One real bug the simulator caught, which no build would have: `lv_obj_create`
objects are clickable by default and LVGL does not bubble events unless asked,
so the list row's inner container swallowed every press that landed on the
protocol name — the row opened only from the few pixels of padding around it.

## What is left

1. **Hardware bring-up (phase 0).** Wake the module, read PARTNUM/VERSION, watch
   RSSI move when a remote is pressed. Until this passes, everything above is a
   plan.
2. Async RX on real edges; then RAW capture and replay against a real gate.
3. `flipper_format` for real → `.sub` interchange, and transmit of decoded keys.
4. The rolling-code families, which means the keystore (AES + the file), and the
   frequency analyser.
