# Aether

**Aether** is an application OS (firmware) for the LILYGO **T-Display-P4** family, built on
**ESP-IDF**. It runs multiple apps on top of a small LVGL-based shell with a launcher, a per-app
notification system and a Settings app, and hosts two heavy background radio services
(**Meshtastic** and **Remote ID**) that keep running behind the UI.

> Status: **Phase 0 in progress** (board bring-up & multi-target scaffold). See the architecture
> and roadmap below.

## Supported hardware (multi-target)

All three targets are ESP32-P4 hosts and are selected at build time. LILYGO
call the first two by the same name — **T-Display-P4** — and they are different
boards; V2 is not a respin of V1.

| | T-Display-P4 **V1.0** | T-Display-P4 **V2.0** | T-Display-P4 **AIR** |
|---|---|---|---|
| Radio co-processor (Remote ID) | ESP32-C6 | ESP32-C5 (dual-band) | ESP32-C5 (dual-band) |
| LoRa (Meshtastic) | SX1262 | LR2021 *(not driven yet)* | LR1121 *(not driven yet)* |
| GPS | L76K (UART) | L76K (UART) | onboard GNSS |
| Compass / IMU | ICM20948 | — | QMC6310N + BHI260AP |
| Charger / gauge | LGS4056 + BQ27220 | AXP517 | AXP517 |
| Audio codec | ES8311 | ES8389 | ES8389 |
| RTC | PCF8563 | internal (P4) | internal (P4) |
| Camera | OV2710 / SC2336 / OV5645 | same | same |
| NFC (Flipper-style) | ST25R3916 (keyboard accessory) | ST25R3916 (keyboard accessory) | ST25R3916 |
| Keyboard accessory | TCA8418 | TCA8418 | — |
| Infrared (remote) | — | — | IR TX/RX |
| Display | HI8561 MIPI-DSI 540×1168 | same | same |

**Only V1.0 has ever been run on hardware.** V2 and AIR build and link; neither
has booted. [docs/ROADMAP.md](docs/ROADMAP.md) is the only place that states
what is actually finished.

## Apps

Launcher · Settings · Compass · Camera · Maps · Remote ID · Meshtastic — on every target
(Meshtastic transmits and receives only on V1 for now: the V2 and AIR LoRa chips have no driver yet).
**Recorder** — on any board with a microphone. **NFC, Sub-GHz and Espectro** —
compiled only for V1 and V2, whose keyboard accessory carries those radios;
they are absent from the AIR firmware. **Infrared** — AIR only.
The launcher shows only the apps available for the active hardware (compile-time by target,
runtime by peripheral).

A central input method serves one on-screen + physical keyboard to every app, and the display
supports fixed/auto rotation (portrait default, landscape while typing).

### Accessory

The [T-Display-P4-Keyboard](https://lilygo.cc/en-us/products/t-display-p4-keyboard) is a plug-on
accessory of the **base** board (detected at runtime): a physical QWERTY plus a multi-RF module
(CC1101 sub-GHz, nRF24L01, ST25R3916 NFC, LR1121 LoRa). Full support is backlog; the design
reserves the input and accessory-detection hooks for it. See
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) §2.1.

## Building

**Clone recursively.** The LILYGO driver lives in `libraries/` as a git
submodule, not as a registry dependency, and it has nested submodules of its
own:

```bash
git clone --recursive https://github.com/<you>/aether.git
```

Already cloned flat? `git submodule update --init --recursive`.

This is not a preference. `lilygo_device_driver` declares three of its
dependencies as local sibling paths, so it cannot resolve as a standalone
Component Manager dependency, and LILYGO have confirmed they will not publish
those to the Espressif registry — see
[issue #1](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/issues/1).
`libraries/` is the sibling layout those `../` paths expect.

The short way builds everything, finds ESP-IDF 5.5.x by itself, and needs no
activated environment:

```bash
npm install
npm run build        # all five images, clean and without ccache → dist/
npm run build:fast   # all five images, incremental after the first build → dist/
npm run flasher      # write them to a board from a browser, over WebSerial
```

`npm run build:v1` / `:v2` / `:air` / `:c6` / `:c5` build one variant (a board
pulls in the co-processor image it embeds; V2 and AIR share one C5 image). See
[docs/WEB-FLASHER.md](docs/WEB-FLASHER.md).
For a quick incremental build of one board, use
`npm run build:v1 -- --incremental` (or `:v2` / `:air`).

By hand, with an activated environment:

```bash
. ~/.espressif/tools/activate_idf_v5.5.5.sh   # ESP-IDF 5.5.5 (EIM), or `. $IDF_PATH/export.sh`
./build.sh t_display_p4                       # V1.0 board → build_t_display_p4/
./build.sh t_display_p4 flash monitor
```

```bash
./build.sh t_display_p4_v2                    # V2.0 board → build_t_display_p4_v2/
./build.sh t_display_p4_air                   # AIR board → build_t_display_p4_air/
```

The per-target `SDKCONFIG_DEFAULTS` that `build.sh` passes is **mandatory**.
V1 and V2 are the same driver device with a version sub-choice that defaults to
V1, so a V2 build without it does not fail — it quietly produces a V1 binary.

`t_display_p4_air` and `t_display_p4_v2` **build and link**, and neither has run
on hardware. `board/` still has gaps on both (power, audio; and on the AIR the
QMC6310N magnetometer and BHI260AP IMU return nothing). A binary that links is
not a board that works.

**Without a board**, everything runs on a Mac:

```bash
cd sim && ./run.sh              # the UI, in a window
./test/host/run.sh              # the pure-logic test suite
```

To have the scanners name a device's maker, build the vendor tables onto the
card — they are about a megabyte of published-but-not-redistributable data, so
the repository ships none of it:

```bash
tools/build-vendor-db.sh sim/store
```

The simulator drives the scanner apps from **this Mac's own Wi-Fi and
Bluetooth**, so a Remote ID transmitter or a real AirTag in the room reaches the
firmware's own parsers. Its commands are in
[docs/SIMULATOR.md](docs/SIMULATOR.md) § 8.

## Documentation

| | |
|---|---|
| [ROADMAP.md](docs/ROADMAP.md) | **What is done and what is not.** The single source; if another file disagrees, it is stale. |
| [ARCHITECTURE.md](docs/ARCHITECTURE.md) | System design, component tree, services, storage, multi-target build. |
| [APPS.md](docs/APPS.md) | What each app is, and the limitations it states on screen. |
| [APP-PATTERN.md](docs/APP-PATTERN.md) | How to build an app: descriptor, gates, i18n, lifecycle. |
| [UI-DESIGN.md](docs/UI-DESIGN.md) | How to lay a screen out: the panel in millimetres, touch minimums, spacing and type — and which of it the shell should own rather than each app. |
| [SIMULATOR.md](docs/SIMULATOR.md) | What the simulator proves, what it cannot, and every command. |
| [WEB-FLASHER.md](docs/WEB-FLASHER.md) | `npm run build` and `npm run flasher`: how the four builds are found, ordered and served to a browser. |

Long-form reasoning, linked from the roadmap phase it belongs to — these carry
the *why*, never the status:

| | |
|---|---|
| [PHASE5-ANALYSIS.md](docs/PHASE5-ANALYSIS.md) | The co-processor: one binary or two, the link, where credentials must not live, what the third radio is good for. |
| [PHASE5-REMOTEID.md](docs/PHASE5-REMOTEID.md) | Remote ID itself: the fields, and keying by UAS ID. |
| [PHASE5-WIFI-JOIN.md](docs/PHASE5-WIFI-JOIN.md) | Joining a network: the five decisions, and the eight ways it fails. |

## License

**GPL-3.0** (see [LICENSE](LICENSE)). This is not optional: the project builds on the
GPL-3.0 `lilygo_device_driver` and reuses Meshtastic protocol code/definitions (also
GPL-3.0), so the whole firmware is a GPL-3.0 combined work.
