# Porting Flipper Zero's NFC stack to Aether (ESP32-P4)

## Why

The ST25R3916 on the keyboard expansion is the exact chip the Flipper Zero uses.
Our own RFAL-based transport got as far as activate → nonce → send {nR}{aR} → tag
replies, but stalled on a subtle MIFARE Classic bit-framing/timing detail. Rather
than keep debugging a bespoke path, we adopt Flipper's proven implementation
(GPL-3, like us) and keep upstream sync cheap.

## Layout

- `libraries/flipper-nfc/` — Flipper's tree, **verbatim**. Never edited. Refreshed
  by re-running `tools/vendor-flipper-nfc.sh` (records the upstream commit in
  `UPSTREAM.md`). This is `lib/nfc/` (the poller/scanner framework, every protocol,
  the helpers), `lib/drivers/st25r3916*` (the register driver), `lib/toolbox/`
  (bit_buffer, simple_array), `lib/bit_lib/`, and `lib/digital_signal/`.
- `components/flipper_nfc/` — **ours**: the ESP-IDF adaptation. This is the only
  code we maintain, and the only seam between Flipper's world and ours.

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

## Order of work

1. ✅ Furi core shim + `st25r3916` driver + SPI shim compiling.
2. ✅ `furi_hal_nfc` (poller: field, ISO14443-A activation, TX/custom-parity, RX,
   timers). The two STM32-specific pieces are rewritten for the P4: the IRQ is a
   GPIO26 ISR (`hal/flipper_hal_nfc_irq.c`) and the FWT/BlockTx timers are
   `esp_timer` one-shots (`hal/flipper_hal_nfc_timer.c`). The listener's
   custom-parity TX is stubbed (needs `digital_signal`; see the caveat).
3. ✅ Wire `lib/nfc` poller + `iso14443_3a` + `mf_classic` on top; read a Classic.
   *Compiles and links into the T-Display-P4 image.* Furi thread flags became
   per-thread (one EventGroup per task) for the sync API's cross-thread signal;
   `FuriThread`/`FuriString` shimmed; the storage/stream/keys_dict/flipper_format
   surface is link-only stubs (only the async dict/nested attacks and NfcDevice
   load/save reach it, and our port takes neither). Trimmed `nfc_poller_defs`
   registers only these two protocols. **Not yet run on hardware.**
4. ✅ (compiles) `board_nfc`'s MIFARE Classic path runs on
   `mf_classic_poller_sync` (`components/flipper_nfc/flipper_nfc_mfc.c`): the app
   keeps its UI, store and dictionary; `mfc_task` hands the chip from RFAL to
   Flipper (`DeinitSt25r3916` → read → `InitSt25r3916`) so only one stack owns
   the ST25R3916 and its GPIO26 ISR at a time. **This is the first on-hardware
   exercise of the ported transport — UNVERIFIED until a real Classic reads.**
5. ⬜ Write, and the other protocols.

## Bring-up (layer 4, first hardware run)

`furi_hal_nfc_init` reads the chip ID over the SPI bridge and waits on the
GPIO26 ISR for the oscillator/VDD measure, so a clean init already proves the
bridge, the ISR and the `esp_timer` timers. Watch the `flipper_mfc` /
`FuriHalNfc` logs on the serial console (pty, not pyserial): init OK → a
default-key sector opening is the goal RFAL never reached.

## Caveat: emulation

Card **emulation** (listener) rides `lib/digital_signal` — STM32 DMA + hardware
timers for bit-exact output. That does not port to the P4 as-is; emulation needs
its own solution later, or stays on the RFAL `rfalListen` path we already have.
Reading and writing do not depend on it.
