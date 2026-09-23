# Sub-GHz on the CC1101 — what the hardware allows, and what porting Flipper's
# `lib/subghz` would cost

Analysis only. **Nothing here has been run on hardware**: the CC1101 has never
been brought up in this repo beyond LILYGO's `InitCc1101()` at boot, which
immediately puts it to sleep. Everything below is read out of the driver tree,
the vendored Flipper sources and the ESP-IDF 5.5.4 headers; each claim says
which. Status lives in [ROADMAP.md](ROADMAP.md); this file holds the why.

## Why Flipper's stack at all

The same argument as NFC ([FLIPPER-NFC-PORT.md](FLIPPER-NFC-PORT.md)): the chip
on the T-Mix-RF module is the **exact part the Flipper Zero uses**, both
projects are GPL-3, and sub-GHz is not a protocol but ~55 of them, each a pile
of hard-won timing constants. Writing our own decoders would be re-deriving a
decade of other people's radio archaeology. The NFC port already proved the
shape of the answer — vendor their tree verbatim, own only a thin ESP-IDF shim
— and sub-GHz is a **better** fit than NFC was, because its protocol code is
pure arithmetic over `(level, duration)` pairs with no chip in it at all.

## The hardware (read from the tree)

| | |
|---|---|
| Part | TI **CC1101**, on the **T-Mix-RF** module of the keyboard accessory |
| Bus | SPI port 1, **shared** with nRF24L01, ST25R3916 and LR1121; CS is the header's IO36 |
| GDO0 | **ESP32-P4 GPIO 25** (V1; GPIO 30 on V2) — a real SoC pin |
| GDO2 | **ESP32-P4 GPIO 33** — a real SoC pin |
| Power | `XL9555.IO0` (`kTMixRfEn`) — the whole module's rail |
| Antenna path | `XL9555.IO1/IO2`, three ways: **315 / 434 / 868–915 MHz** |

Sources: `libraries/lilygo_device_driver/.../keyboard_expansion_config.h`,
`.../v1/config.h` (the `ext::k2x8PIo25 = 25` line), `.../v1/driver.cpp`
(`InitCc1101`, `SetCc1101RfSwitch`).

**GDO0 being a real GPIO is the fact the whole project rests on.** Had it landed
on the XL9555 expander — as the power and antenna controls did — edge-accurate
capture would have been impossible and this document would end here. It does
not: LILYGO's driver merely sets it to `kInput` (`cc1101.cpp:76`), so the GPIO
matrix can route it to any peripheral we like.

**The antenna switch is not optional.** Three discrete paths, selected by two
expander bits. Frequency selection in the app must drive `SetCc1101RfSwitch()`
or a 433 MHz remote will be listened for through an 868 MHz filter. Whether the
switch really is a band filter (and how lossy it is off-band) is **unverified**;
the driver only names the paths.

## What LILYGO's driver gives us, and why it is the wrong shape

`cpp_bus_driver::Cc1101` (873 h + 1919 cpp) is a competent, complete **packet
radio**: `Configure()` a modulation/rate/deviation, a sync word, hardware CRC,
address filtering, then `Transmit()`/`Receive()` payloads through the 64-byte
FIFO. That is the right driver for talking to *another CC1101*.

It is the wrong tool for the Flipper feature set, and the reason is the air, not
the API: a gate remote, a weather station, a TPMS sensor sends a **bare OOK
pulse train** — no preamble worth the name, no sync word, no CRC, no length
byte. There is no packet for the FIFO to assemble. Flipper reads these by
putting the CC1101 in **asynchronous serial mode**, where GDO0 stops being a
status line and becomes the raw demodulator output, and the MCU timestamps every
edge. The decoders then run over the resulting `(level, duration)` stream.

So of that driver, sub-GHz can use the **register and strobe surface** and
nothing else:

| Needed | Public API | |
|---|---|---|
| Arbitrary config registers (`PKTCTRL0` async bits, `IOCFG0`, `MDMCFG*`, `FREQ*`…) | `ApplyRegisterSettings(settings, n, cfg)` | ✅ exactly what Flipper's presets are |
| Strobes (`SRX`/`STX`/`SIDLE`/`SRES`/flush) | `Strobe()` | ✅ |
| PATABLE | `SetOutputPowerRaw()` | ✅ |
| RSSI / LQI / MARCSTATE / status byte | `GetRssi/GetLqi/GetState/GetChipStatus` | ✅ |
| Read **any** register | `ReadRegister` is **private** | ❌ |
| Async serial mode, GDO release | absent | ❌ (but nothing stops us reconfiguring the pin) |

Which leaves a choice, and the NFC precedent settles it: rather than bend a C++
packet driver into a register poke-hole, **vendor Flipper's own
`lib/drivers/cc1101.c` (192 lines)** and let it talk through the SPI shim we
already have. Same code Flipper's presets were written against, no impedance
mismatch, and upstream sync stays a copy.

## The Flipper stack, measured

Upstream `dev` @ `7f0b6e1c` (the commit already vendored for NFC):

| Piece | Size | Note |
|---|---|---|
| `lib/subghz` total | **~25 700 LOC** of C | |
| `lib/subghz/protocols/` | **55 protocols** | Came, Nice, Keeloq, Princeton, Secplus, Somfy, Holtek, … plus `raw` and `bin_raw` |
| `lib/subghz/blocks/` | decoder/encoder/generic/math/const | the shared machinery every protocol uses |
| `receiver.c` / `transmitter.c` / `environment.c` | 125 / 64 / 119 | tiny |
| `subghz_worker.c` | **149** | the RX thread: a stream buffer of durations → the decoders |
| `subghz_keystore.c` | 613 | Keeloq manufacturer codes, AES-encrypted on disk |
| `subghz_setting.c` | 553 | frequency lists / presets from a config file |
| `lib/flipper_format` + `lib/toolbox/stream` | ~2 400 | the `.sub` file format |
| `targets/f7/furi_hal/furi_hal_subghz.c` | 834 | **STM32-specific — the only file we rewrite** |

### The seam is already a struct

`lib/subghz/devices/types.h` defines `SubGhzDeviceInterconnect`: a table of ~25
function pointers (`begin`, `reset`, `idle`, `sleep`, `load_preset`,
`set_frequency`, `set_rx`, `set_tx`, `start_async_rx`, `start_async_tx`,
`get_rssi`, …). Flipper built it so external radio modules could plug in.
**Filling that struct in is the port.** Everything above it — the worker, the
receiver, all 55 protocols — is hardware-free.

## Mapping the STM32 HAL onto the ESP32-P4

The two interesting functions in `furi_hal_subghz.c`, read verbatim:

- **RX.** GDO0 is routed to **TIM2** in reset-slave mode; channel 2 captures
  rising edges, channel 1 (indirect) falling; the ISR hands the app
  `callback(level, duration_µs)`. Prescaler 64 on a 64 MHz clock → **1 µs**
  ticks.
- **TX.** A DMA ring feeds TIM2's PWM reload from a middleware that pulls
  `LevelDuration` items out of the protocol encoder, coalescing equal levels and
  inserting guard time. GDO0 is the modulator's data **input** in this mode.

Both map onto **RMT**, which is the P4 peripheral built for exactly this shape
of signal (`SOC_RMT_SUPPORTED`, 8 channels, 4 TX + 4 RX, DMA, ping-pong RX —
`soc_caps.h`):

| Flipper (STM32) | Aether (P4) | Verified |
|---|---|---|
| TIM2 input capture, both edges | **RMT RX** at 1 µs, `flags.en_partial_rx` for a continuous stream | `en_partial_rx` exists in IDF 5.5.4 `rmt_rx.h:59` |
| the capture ISR's `(level, duration)` | `rmt_symbol_word_t` **is** `(level, duration)` — no conversion | — |
| TIM2 PWM + DMA ring + refill IRQ | **RMT TX** with `rmt_new_simple_encoder()` pulling from Flipper's async-TX callback | `rmt_encoder.h:228` |
| `furi_hal_gpio` / threads / timers / mutexes | **already shimmed** by the NFC port | shipping |
| `furi_hal_spi` | the NFC shim, extended (below) | shipping |

Three P4-specific details that will bite if not designed for:

1. **15 bits per duration.** `RMT_LL_MAX_IDLE_VALUE = 32767` (`rmt_ll.h:38`), and
   the symbol's duration field is the same width. At 1 µs that caps a single
   level at **32.767 ms**. Inter-frame gaps in these protocols are typically
   10–30 ms, so it *mostly* fits — but the HAL must set the idle threshold just
   under the cap and, on the RX-done/timeout event, **synthesise** the long
   silence the decoders expect rather than dropping it. (2 µs resolution buys
   65 ms at half the timing precision; Flipper's own constants assume 1 µs, so
   start at 1 µs.)
2. **Continuity.** Flipper's capture never stops. RMT RX finishes a transaction
   on idle; the port must re-arm in the done-callback and treat partial
   receives as the normal case, not the exception.
3. **Jitter under load.** The capture is hardware, but the drain is a task. The
   worker gets its own high-priority task and a FreeRTOS stream buffer, as
   Flipper's does — and per [aether-probes-break-the-device], not a single
   `vTaskDelay` on the LVGL task.

### The SPI shim: one handle, two chips

`components/flipper_nfc/flipper_hal_spi.cpp` already implements
`furi_hal_spi_bus_tx/rx` and `furi_hal_gpio_read/write`. Those are **global
symbols**; a second copy in a `flipper_subghz` component is a duplicate-symbol
link error. The shim already takes a `FuriHalSpiBusHandle*` it currently
ignores — so the port **dispatches on the handle**: `..._handle_subghz` selects
`bus().cc1101_spi_bus`, `..._handle_nfc` keeps `st25r3916_spi_bus`. Its
CS-window buffering (open on CS-low, flush as one hardware transaction) is
exactly what CC1101 burst access needs, and CC1101 bursts are ≤ 64 bytes, well
inside the existing buffer.

That also argues for splitting the Furi core shim out of `flipper_nfc` into a
shared component — NFC and sub-GHz both want `FuriString`, threads, timers,
event flags — with `flipper_nfc` and `flipper_subghz` on top.

### The handoff trap, again

The NFC port lost a flash cycle to this and the same mine is laid here:
**`DeinitCc1101()` tears down the shared SPI *device*, not just a config.**
LILYGO's `Cc1101` object owns that device handle; Flipper's driver must ride it,
not replace it. The rule from `mfc_task` carries over unchanged: wake the chip
(`SetCc1101OperatingMode(kStandby)`), leave LILYGO's device alive, take over
only the pin and the registers, and never call Deinit while our stack is up.

Unlike NFC there is no second *driver* competing for the chip — nothing else in
Aether talks to the CC1101 — so this is simpler: one owner, one session.

## What `flipper_format` costs, and why NFC got away without it

The NFC port stubbed `flipper_format`/`storage` at link level because its path
(`mf_classic_poller_sync` + our own `.anfc` store) never reached them. **Sub-GHz
cannot do that.** Every protocol's `serialize`/`deserialize` is written against
`FlipperFormat*`; `SubGhzTransmitter` is *constructed* from one; `.sub` is that
format. Three honest options:

- **Vendor it for real** (`lib/flipper_format` + `lib/toolbox/stream` + a
  `Storage` shim over FATFS, ~2 400 LOC + shim). Buys `.sub` files that
  interchange with a real Flipper — which is most of the point of the exercise.
- **Ship phase 1 without it**: capture and replay RAW timings into our own store
  (the `.anfc` pattern), no decoding, no interchange.
- **String-only**: `flipper_format_string_alloc` needs the same library minus
  the file streams. Little saved.

Recommendation: option 2 for the first hardware proof, then option 1 — the
format is plain text and its stream layer is small, and without it "saved
signals" are a private dead end.

Other dependencies worth naming: **M\*LIB** (`m-array.h`) in receiver /
environment / keystore — not currently vendored; `manchester_decoder`/`encoder`
(65 LOC, trivial); and `subghz_keystore`'s **AES-CTR** over mbedtls, which
ESP-IDF ships. The keystore is only needed for Keeloq *manufacturer* keys —
Keeloq still **decodes** without it, it just cannot name the maker or emit a
valid rolling code. Phase it out of v1.

## Suggested order of work

Each step ends in something measurable on hardware, per
[aether-verify-dont-assume].

0. **Bring-up.** Wake the module (`kTMixRfEn`, `kStandby`), read `PARTNUM`/
   `VERSION` through Flipper's `cc1101.c` over the extended SPI shim, set a
   frequency, read RSSI. *Measured:* RSSI must move when a remote is pressed
   next to the antenna. This alone proves the bus handoff, the rail and the
   switch.
1. **Async RX plumbing.** RMT RX → a duration stream → `subghz_worker`. *Measured:*
   a pressed remote produces a plausible burst pattern in the log (edge counts,
   durations in the hundreds of µs).
2. **RAW capture + replay.** RMT TX from a recorded timing list, our own store.
   *Measured:* the gate opens. This is the first genuinely useful feature and it
   needs **zero** protocol code.
3. **Decoders.** Vendor `lib/subghz` + `blocks` + a **trimmed registry** (the
   `nfc_poller_defs` pattern): Princeton, Came, Nice Flo, Holtek, Linear,
   Gate TX, Secplus, Keeloq (decode-only) — then widen. *Measured:* a named
   protocol with a key that matches what a Flipper reads from the same remote.
4. **`flipper_format` + `.sub`.** Save/load, interchange with Flipper.
5. **TX of decoded keys**, frequency analyser (RSSI sweep), keystore/Keeloq,
   `bin_raw`.

## Risks and open questions

- **The chip has never answered.** Every line above is source-reading. Step 0
  exists to turn that into a measurement, and until it passes, treat the rest as
  a plan and not a schedule.
- **The 32.767 ms ceiling** is the one place where the P4 is genuinely poorer
  than the STM32 (32-bit timer). If a target protocol wants a longer silence,
  the synthesised-gap trick has to be right.
- **Antenna switch behaviour** off-band is unmeasured; so is the module's
  effective sensitivity and the PA level the `SetOutputPowerRaw` tables give at
  each band.
- **RMT channel budget**: 4 TX + 4 RX, and nothing else in Aether uses RMT
  today (checked). No contention expected.
- **Legality.** Receiving is unrestricted in practice; **transmitting is not**.
  The app must gate TX behind an explicit, per-shot confirmation, respect the
  band the antenna switch is set to, and ship no jammer, no continuous carrier
  and no rolling-code brute force. This is a tool for signals the user owns.
- **`needs_keyboard`.** Like NFC, the radio rides the accessory, so the app is
  hidden from Home when the keyboard is not attached (`os_app_t.needs_keyboard`).
- The simulator needs a synthetic source (`sim/board_sim.c`, as it fakes NFC)
  so the UI can be built and audited before any of this runs.

## The app

See the mockups produced with this analysis: a segmented **Escuchar / Grabar /
Guardados**, a frequency+preset header carrying the antenna path, a live RSSI
meter, a decoded-signal list, and a signal detail with **Enviar** behind a
confirmation. The screen is laid out so decoding (phase 3) drops into the list
that RAW capture (phase 2) already fills.

**Landscape is this app's primary orientation**, not an afterthought: the radio
rides the keyboard accessory, so the app only exists while the keyboard is
attached, and attaching it holds landscape when the user's keyboard-rotation
setting is on. The mockups are drawn at 1168 × 540 in the two-pane shape Maps
and Settings already use in landscape — list on the left, the live signal or the
selected record on the right (a ~376 px side panel, per
[UI-DESIGN.md](UI-DESIGN.md)) — with the segmented control and the frequency
chip sharing one header row. Portrait must still work (touch is never optional),
by stacking the same two panes.

The accessory being present does not make the app a keyboard app: every action
is a touch target on screen, with no key-only route and no shortcut legend
taking up a row.
