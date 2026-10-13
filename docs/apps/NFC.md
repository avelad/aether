# NFC: the ST25R3916 on Flipper Zero's stack

> **Reasoning and structure, not status.** What works on hardware lives in
> [ROADMAP.md](../ROADMAP.md) (section K). This document is why NFC runs Flipper's
> code, how the port is put together, and the traps it hit.

V1 and V2 carry the ST25R3916 on the keyboard accessory over SPI, so `app_nfc`
is hidden without that accessory (`needs_keyboard`). AIR carries the same chip
onboard over I2C, and builds and registers the same app without the keyboard gate.

| Board | Transport | IRQ | App requires keyboard |
|---|---|---|---|
| V1 | Accessory SPI | GPIO 26 | Yes |
| V2 | Accessory SPI | GPIO 27 | Yes |
| AIR | Onboard I2C, `0x50`, SDA 9 / SCL 10 | GPIO 13 | No |

AIR's driver exposes `InitSt25r3916()` but does not call it from its normal
`Init()`. Aether calls it before the UI starts, then enters low power mode;
the existing NFC lifecycle wakes the reader for an operation and sleeps it
afterwards. The board layer selects AIR's driver and uses the chip's low-power
API directly. V1/V2 retain their existing driver calls and accessory readiness
check. Each IRQ number is checked against LILYGO's C++ configuration with a
`static_assert` in `board_nfc.cpp`.

The Flipper bridge keeps its buffered command windows on every board. V1/V2
flush them as one hardware-CS SPI transaction. AIR uses the already initialized
RFAL I2C device: writes send the command and payload together, and reads use a
command write followed by a repeated-start read, without SPI dummy clocks.
The vendored Flipper code is unchanged. During a Flipper operation the RFAL
bus device stays alive; the existing Deinit/Init handoff restores RFAL and its
IRQ handler afterwards.

`python3 test/host/run_nfc_transport.py` checks both register banks, test
registers, the 512-byte FIFO, passive-target memory (including its prepended
byte), direct commands and failed reads against ST's command format on all
three variants. `python3 test/host/run_nfc_ui.py` checks visibility, real NFC
label taps and accessory removal in both orientations, on both V1/V2 panels
and AIR's TFT. These are host checks; AIR's RFAL/Flipper read, write and
emulation paths still need real tags and a reader on an AIR board.

Build comparison on 2026-10-13, using the same local dependency tree and
ESP-IDF 5.5.5 before and after enabling AIR NFC:

| Image | Before (bytes) | After (bytes) | Difference |
|---|---:|---:|---:|
| V1 | 5,357,520 | 5,357,520 | 0 |
| V2 | 5,511,776 | 5,511,776 | 0 |
| AIR | 4,974,528 | 5,171,392 | +196,864 |

Every allocated ELF section also retains its size on V1/V2, including code,
static data and PSRAM. AIR's I2C and power helpers are excluded from those two
images at compile time. The NFC screen body matches the previous simulator
capture on both V1 panels and orientations (the changing status clock is
excluded). AIR has 25 visible apps without a keyboard, so its 24-tile
landscape launcher uses two pages; portrait still fits one.

## Two stacks, one chip

- **ST's RFAL** does discovery and the simple memory reads and writes: NFC-A/B/F/V
  and ST25TB, type identification from SAK/ATQA, T2T / NFC-V / ST25TB dumps. It
  is driven from a **dedicated task calling the RFAL worker every 1 ms**, which
  is LILYGO's own cadence; ticking it from the LVGL timer in 30 ms bursts let
  NFC-A through and killed the B/F/V anticollision in the gaps.
- **Flipper Zero's stack** does MIFARE Classic read and write and all card
  emulation. `board_nfc` hands the chip between the two (see *The chip
  handoff*).

## Why Flipper's stack

The ST25R3916 is the exact chip the Flipper Zero uses. Our own RFAL-based
MIFARE Classic transport (software Crypto1) got as far as activate → nonce →
`{nR}{aR}` → tag reply, then stalled on a bit-framing detail that ~15 bench
cycles did not pin down. Rather than keep debugging a bespoke path, we adopted
Flipper's proven implementation (GPL-3.0, like us), vendored verbatim so
upstream sync stays a copy.

## Layout

- `libraries/flipper-nfc/` — Flipper's tree, **verbatim**. Never edited. Refreshed
  by re-running `tools/vendor-flipper-nfc.sh` (records the upstream commit in
  `UPSTREAM.md`). This is `lib/nfc/` (the poller/scanner framework, every protocol,
  the helpers), `lib/drivers/st25r3916*` (the register driver), `lib/toolbox/`
  (bit_buffer, simple_array), `lib/bit_lib/`, and `lib/digital_signal/`.
- `components/flipper_core/` — **ours**, shared with sub-GHz: the chip-free Furi
  shim (threads, flags, mutexes, `FuriString`, GPIO sentinels) and the vendored
  `flipper_format` + stream layer over a Storage shim ([SUBGHZ.md §3](SUBGHZ.md)).
- `components/flipper_nfc/` — **ours**: the ESP-IDF adaptation — the SPI bridge,
  the `furi_hal_nfc` rewrite, the MIFARE Classic and emulation runners. This is
  the only NFC-specific code we maintain.
- `tools/flipper-nfc-patches/` — the few patches re-applied on top of the
  verbatim tree by the vendor script.

## The seam (what the shim provides)

Flipper's NFC code is written against Furi, its own OS layer. Furi's concurrency
is built on FreeRTOS — which ESP-IDF also is — so most of it maps cleanly. The
shim has three parts, in dependency order:

1. **Furi core → ESP-IDF/FreeRTOS.** `<furi.h>` and friends:
   - `furi_check` / `furi_assert` / `furi_crash` → assert + `esp_system` abort.
   - `FuriString` → a compact string over a heap buffer (heavy user: printf/cat/cstr).
   - `FuriThread`, `FuriMutex`, `FuriMessageQueue`, `FuriEventFlag`, `FuriTimer`
     → thin wrappers over FreeRTOS tasks / mutexes / queues / event groups /
     timers. `furi_thread_flags_*` → task notifications.
   - `furi_delay_ms` → `vTaskDelay`. `furi_hal_random_*` → `esp_fill_random`.
   - `furi_record_open/close` — only a couple of call sites; stub or minimal.

2. **`furi_hal_spi` / `furi_hal_gpio` → ESP-IDF.** SPI master on the ST25R3916's
   existing bus/pins (already wired for the RFAL path — reuse them), and GPIO +
   an ISR on the chip's IRQ line.

3. **`furi_hal_nfc` → OUR ST25R3916 HAL.** The transceive engine: init, field on,
   the ISO14443-A poller frames, and crucially **transmit-with-custom-parity** and
   the IRQ-driven RX — the exact thing we were missing. Written for ESP-IDF against
   the vendored `st25r3916` driver, using Flipper's `targets/f7/furi_hal/furi_hal_nfc*.c`
   as the register/IRQ reference (that file is STM32-specific, so it is a reference,
   not a copy). The IRQ wait becomes a FreeRTOS event group fed by the GPIO ISR.

## How the port was built, layer by layer

1. Furi core shim + `st25r3916` driver + SPI shim compiling.
2. `furi_hal_nfc` (poller: field, ISO14443-A activation, TX/custom-parity, RX,
   timers). The two STM32-specific pieces are rewritten for the P4: the IRQ is a
   per-board GPIO ISR (`hal/flipper_hal_nfc_irq.c`, pins above) and the FWT/BlockTx timers are
   `esp_timer` one-shots (`hal/flipper_hal_nfc_timer.c`). The listener's
   custom-parity TX is stubbed (needs `digital_signal`; see the caveat).
3. Wire `lib/nfc` poller + `iso14443_3a` + `mf_classic` on top; read a Classic.
   Furi thread flags became
   per-thread (one EventGroup per task) for the sync API's cross-thread signal;
   `FuriThread`/`FuriString` shimmed; the storage/stream/keys_dict/flipper_format
   surface started as link-only stubs; `flipper_format` and the stream layer are
   now real, in `flipper_core`, and `keys_dict` stays a stub because only the
   nested attacks reach it. Trimmed `nfc_poller_defs` registers only the
   protocols the port drives.
4. `board_nfc`'s MIFARE Classic path runs on Flipper's poller
   (`components/flipper_nfc/flipper_nfc_mfc.c`); the app keeps its UI, store and
   dictionary. First hardware read (2026-09-16): a MIFARE Classic 1K, **16/16
   sectors** — the read the RFAL transport never achieved.
5. MIFARE Classic restore: `flipper_mfc_write` writes the saved dump's data
   blocks back with the keys the read left in its trailers. Trailers and block 0
   are never written, so it cannot brick a sector (47/47 blocks on a 1K). Other
   protocols (Ultralight, DESFire, NFC-V) can ride the same port for read/write.
6. **Emulation on Flipper's listener** (`flipper_nfc_emu.c`), replacing the RFAL
   `rfalListen` path. NFC-A UID emulation (any card — the ST25R3916 answers
   anticollision in hardware) and full MIFARE Ultralight / NTAG emulation (the
   saved pages answer READ / FAST_READ / GET_VERSION). Uses the listener mode
   already in the ported HAL — standard-parity FIFO TX, **no `digital_signal`**.
   MIFARE Classic emulation is the one thing still out (its Crypto1 responses need
   custom-parity TX; see the caveat).

## The chip handoff — the subtlety that bit

RFAL and Flipper share the *one* ST25R3916 SPI device and its GPIO26 interrupt.
The trap: `DeinitSt25r3916()` does not merely release RFAL's ISR, it tears down
the shared SPI *device* — after which Flipper's bridge faults with
`spi_master: invalid dev handle` and the chip-ID read returns garbage
("Wrong chip id"). So `mfc_task` does **not** deinit RFAL before the read: it
leaves RFAL's live SPI device in place and lets `furi_hal_nfc_init` take over
only GPIO26's ISR (RFAL is idle meanwhile — the sole NFC task). Afterwards a
`DeinitSt25r3916` + `InitSt25r3916` cycle rebuilds RFAL's chip config and
re-installs its interrupt (RFAL is interrupt-driven, and Flipper removed its ISR
on the way out).

The read runs Flipper's **async Standard dictionary attack** (its state machine +
key-reuse), one RF field session for the whole card: `flipper_nfc_mfc.c` allocs
an `nfc_poller`, answers its `RequestKey` events from the dictionary, and extracts
the found keys + read blocks from `nfc_poller_get_data`. A 1K reads 16/16 sectors
in ~5.5 s against the full dictionary. Standard mode is pure dictionary — it never
enters the nested/enhanced states that need the SD-backed storage/keys_dict stubs
(Phase 3b). This replaced a first cut that used the per-key
`mf_classic_poller_sync` API, which cycled the field on/off every attempt and was
far slower.

**The dictionary is Flipper's own** `mf_classic_dict.nfc` (~2000 keys), vendored
next to the lib (the vendor script fetches it), embedded in flash via
`EMBED_TXTFILES`, and streamed to the poller line-by-line — so we maintain no key
list. A user `keys.txt` is tried first. Extraction iterates the caller's sector
count and checks per sector/block what was actually found; it must NOT trust
`data->type`, which the seed forces and a marginally-coupled card can mis-detect
as Mini.

Three bugs the port surfaced, all fixed:
- `mf_classic_poller_alloc` never initialises `state`, relying on zeroed malloc
  (`MfClassicPollerStateDetectType == 0`). ESP-IDF's `heap_caps_malloc` doesn't
  zero, so after the detect passes dirtied the heap, `state` was garbage and
  `mf_classic_poller_run` indexed its handler table out of bounds (Load access
  fault). Carried as `tools/flipper-nfc-patches/0001-…`, re-applied by the vendor
  script — the tree stays "verbatim + patches". (The `sync` API dodged it: it
  drives the transceive itself and never runs that state machine.)
- The `FuriThread` shim divided the stack size by the word size, but ESP-IDF
  `xTaskCreate` counts BYTES — the worker got 2 KB, not 8 KB, and overflowed deep
  in the poller. Pass bytes straight through.
- `furi_hal_nfc_get_irq` looped unbounded while the IRQ line was high (upstream's
  pattern); on this port the line can stay asserted and the high-priority worker
  froze the system. Bounded now.

`furi_hal_nfc_init` reads the chip ID over the SPI bridge and waits on the
GPIO26 ISR for the oscillator/VDD measure, so a clean init already proves the
bridge, the ISR and the `esp_timer` timers. Watch the `flipper_mfc` /
`FuriHalNfc` logs on the serial console (pty, not pyserial).

## Emulation (the listener)

`flipper_nfc_emu.c` answers a reader as a card, on Flipper's ported **listener**
stack. It drives the protocol listeners directly, WITHOUT the generic
`nfc_listener.c` front-end: that pulls in `nfc_device.c` (the all-protocols data
model plus `flipper_format` load/save), which the port does not carry. So we
build the same 1–2 element listener chain by hand — the way
`nfc_listener_list_alloc()` does — holding the emulated data ourselves:

- **UID mode** — `Nfc → iso14443_3a` only. The ST25R3916 answers ISO14443-3A
  anticollision (ATQA/SAK/UID) in **hardware target mode**; nothing else is
  served. Enough for access control that only checks the UID — any NFC-A card,
  including a MIFARE Classic.
- **Ultralight mode** — `Nfc → iso14443_3a → mf_ultralight`. The child listener
  serves READ / FAST_READ / GET_VERSION / … from the saved pages, so a phone
  reads the stored memory back. The dump → `MfUltralightData` mapping (type and
  GET_VERSION guessed from the page count) is in `emu_build_ultralight()`.

Our `nfc_start` callback wraps each raw Nfc event as a generic event addressed to
the chain head, exactly like `nfc_listener_start_callback()`.

The chip handoff is the read's (see above): `board_nfc`'s emu task leaves RFAL's
live SPI device in place, lets `furi_hal_nfc_init` take GPIO26's ISR, runs the
listener, then `Deinit`+`Init` restores RFAL. `flipper_emu_run` blocks the board
task until `stop`; the listener itself runs on Flipper's worker thread.

**Why no `digital_signal`.** The listener's TX uses the ST25R3916 FIFO with the
chip computing CRC and parity — the HAL's `furi_hal_nfc_iso4443a_listener_tx`,
standard parity. `lib/digital_signal` (STM32 DMA bit-banging) is only needed for
**custom-parity** TX, and the sole caller is MIFARE **Classic** emulation, whose
Crypto1 responses carry deliberately wrong parity. That one stays stubbed
(`furi_hal_nfc_iso14443a_listener_tx_custom_parity`), so a Classic is emulated
UID-only. NFC-A UID and Ultralight/NTAG do not touch it.

**mbedtls DES.** MIFARE Ultralight-C AUTHENTICATE answers a 3DES challenge, so
`mf_ultralight` pulls `mbedtls_des3_*`. Enabled with `CONFIG_MBEDTLS_DES_C` in
`sdkconfig.defaults`; `shim/mbedtls/include/mbedtls/des.h` redirects Flipper's
in-tree include to ESP-IDF's mbedtls. Nothing else in the port needs DES.
