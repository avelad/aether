<div align="center">

<img src="assets/logo/aether-logo.svg" alt="Aether logo" width="112" height="112">

# Aether

**An open multi-app firmware for the LILYGO T-Display-P4 family.**

A touch-first OS with nearly thirty apps — Meshtastic, offline maps, Remote ID,
ADS-B, NFC, Sub-GHz, a spectrum analyser and the everyday tools — running on
an ESP32-P4, with an ESP32-C6/C5 co-processor driving the radios.

[![License: GPL-3.0](https://img.shields.io/badge/license-GPL--3.0-blue.svg)](LICENSE)
[![ESP-IDF 5.5.5](https://img.shields.io/badge/ESP--IDF-5.5.5-e7352c.svg)](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/)
[![LVGL 9.6](https://img.shields.io/badge/LVGL-9.6-343839.svg)](https://lvgl.io)
[![Target: ESP32-P4](https://img.shields.io/badge/target-ESP32--P4-4c8dff.svg)](https://www.espressif.com/en/products/socs/esp32-p4)

[Website](https://avelad.github.io/aether/) · [Documentation](docs/README.md) · [Apps](docs/apps/README.md) · [What works](docs/SUPPORT.md) · [Build and flash](docs/BUILD-AND-FLASH.md)

</div>

<p align="center">
  <img src="docs/images/apps/launcher-portrait.png" alt="Home screen" width="190">
  <img src="docs/images/apps/meshtastic-portrait.png" alt="Meshtastic conversations" width="190">
  <img src="docs/images/apps/maps-portrait.png" alt="Offline map with Meshtastic nodes" width="190">
</p>
<p align="center">
  <img src="docs/images/apps/espectro-landscape.png" alt="Espectro: 2.4 GHz occupancy on the keyboard accessory's nRF24L01" width="586">
</p>
<p align="center"><sub>Screenshots from the host simulator, which runs the same UI code as the device.</sub></p>

## What it is

Aether turns a T-Display-P4 into a self-contained field device. The ESP32-P4
runs the apps on an LVGL shell with a launcher, a lock screen, a control
centre, per-app notifications and Settings; the ESP32-C6/C5 co-processor
handles Bluetooth LE, Wi-Fi and Remote ID and updates itself from the P4.

- **Off-grid messaging** — a Meshtastic client over LoRa: channels, encrypted
  direct messages, nodes, waypoints, traceroute and QR channel sharing.
- **Maps that work offline** — tiles from the microSD (downloaded on demand
  when there is a network), with your GNSS position, Meshtastic nodes and
  aircraft drawn on top.
- **Eyes on the radio spectrum** — one air-traffic app for Remote ID drones,
  ADS-B aircraft on 1090 MHz and FLARM, ADS-L and FANET on 868 MHz;
  Bluetooth and Wi-Fi scanners, and a 2.4 GHz / sub-GHz spectrum analyser.
- **Flipper-compatible NFC and Sub-GHz** — read, save, write and emulate NFC
  cards; listen, decode, record and replay sub-GHz remotes, using Flipper
  Zero's own file formats.
- **The everyday tools** — camera with QR scanning, gallery, notes, contacts,
  calendar, alarms, timer, music, recorder, files, calculator and more.
- <strong title="English, Spanish, French, German, Italian and Portuguese">Six languages</strong>, portrait and landscape, a touch keyboard and the physical
  keyboard accessory, all from one input layer.
- **Safe updates** — both chips update from the microSD card, with automatic
  rollback if a new image does not boot.

## Region

**Aether is developed for the European Union and designed around its radio rules.** It may
work in other places, but there you use it at your own risk: nobody checks that
it works or that it is legal. Everywhere, it comes without warranty or
liability, and whoever transmits must follow the local rules.

Changes for other regions are welcome, and the community supports them.
[Regions and radio rules](docs/REGIONS.md) says what follows the EU today, what
Aether does not enforce, and how to add a region.

## Supported hardware

All three boards are ESP32-P4 hosts, selected at build time. Within a board,
the fitted radio, panel and keyboard accessory are detected at run time.

| | **T-Display-P4 V1** | **T-Display-P4 V2** † | **T-Display-P4 AIR** † |
|---|---|---|---|
| Status | Supported; runs Aether daily | Builds; not yet run on hardware | Builds; not yet run on hardware |
| Co-processor | ESP32-C6 | ESP32-C5 (2.4 + 5 GHz) | ESP32-C5 (2.4 + 5 GHz) |
| LoRa radio | SX1262 **or** LR2021, by model | LR2021 | LR2021 |
| Display | AMOLED 568×1232 or TFT 540×1168 | AMOLED or TFT | AMOLED or TFT |
| GNSS | L76K | L76K | nRF9151 |
| Keyboard accessory | Supported | Supported | — |
| NFC | On the keyboard accessory | On the keyboard accessory | Onboard |
| Audio | ES8311 | ES8389 (backend built; hardware checks owed) | ES8390 (backend built; hardware checks owed) |

† **V2 and AIR have not been officially released by LILYGO yet.** Aether
builds for both from LILYGO's published driver, but neither has run on real
hardware here, so every V2 and AIR entry below is untested.

The [T-Display-P4 keyboard accessory](https://lilygo.cc/en-us/products/t-display-p4-keyboard)
adds a physical QWERTY keyboard and three radios: a CC1101 (sub-GHz), an
nRF24L01 (2.4 GHz) and an ST25R3916 (NFC). Board details are in
[HARDWARE.md](docs/HARDWARE.md).

## Apps by hardware

Twenty-four apps are on every board: **Maps, Compass, Level, GPS Info, Camera,
Gallery, Notes, Contacts, Meshtastic, Calendar, Calculator, Stopwatch, Timer,
Alarms, Music, Recorder, Files, Air traffic, Bluetooth, Wi-Fi, Network, Updates,
Settings** and **Power**. The rest depend on which radios are fitted:

| App | V1 SX1262 | V1 SX1262 + keyboard | V1 LR2021 | V1 LR2021 + keyboard | V2 † | V2 † + keyboard | AIR † |
|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| [Meshtastic](docs/apps/MESHTASTIC.md) | ✅ | ✅ | ✅ | ✅ | ● | ● | ● |
| [Air traffic](docs/apps/TRAFFIC.md) beyond Remote ID: ADS-B, FLARM and ADS-L, FANET | 🟡 ADS-B ‡ | 🟡 ADS-B ‡ | ✅ ADS-B | ✅ ADS-B | ● | ● | ● |
| [Sub-GHz](docs/apps/SUBGHZ.md) | ✅ SX1262 | ✅ CC1101 | ✅ LR2021 | ✅ CC1101 | ● LR2021 | ● CC1101 | ● LR2021 |
| [Espectro](docs/apps/ESPECTRO.md) | ✅ | ✅ | ✅ | ✅ | ● | ● | ● |
| [NFC](docs/apps/NFC.md) | — | ✅ | — | ✅ | — | ● | ● onboard |
| [Walkie Talkie](docs/apps/WALKIE.md) | 🟡 SX1262 | 🟡 SX1262 | ✅ | ✅ | ● | ● | ● |
| [wM-Bus](docs/apps/WMBUS.md) meters | ✅ SX1262 | ✅ CC1101 + SX1262 | ✅ LR2021 | ✅ CC1101 | ● LR2021 | ● CC1101 | ● LR2021 |
| [LoRaWAN](docs/apps/LORAWAN.md) monitor | ✅ SX1262 | ✅ SX1262 | ✅ LR2021 | ✅ LR2021 | ● LR2021 | ● LR2021 | ● LR2021 |
| [APRS](docs/apps/APRS.md) receiver | ✅ SX1262 | ✅ SX1262 | ✅ LR2021 | ✅ LR2021 | ● LR2021 | ● LR2021 | ● LR2021 |
| [FM radio](docs/apps/FM.md) | — | — | ✅ | ✅ | ● | ● | ● |
| [DECT Scanner](docs/apps/DECT.md) | ✅ | ✅ | ✅ | ✅ | — | — | — |
| [Infrared](docs/apps/INFRARED.md) | — | — | — | — | — | — | ● |
| Sound in [Music](docs/apps/MUSIC.md), [Recorder](docs/apps/RECORDER.md), alarms | ✅ | ✅ | ✅ | ✅ | ● | ● | ● |

✅ verified on V1 hardware · 🟡 works, with limits · ● built, untested (board
not yet released) · — not available

‡ The SX1262 is specified to 960 MHz and matched for 868 MHz: at 1090 MHz it
decodes a few messages a minute where an LR2021 decodes hundreds.

The launcher shows only what the hardware in front of it can run: an app that
needs the keyboard accessory appears when the accessory is plugged in, and the
LR2021 apps appear on boards that carry one. What every app does, and the
limits it states on screen, is in [the apps guide](docs/apps/README.md).

## Getting started

### Flash a board

The quickest way is the **[device page](https://avelad.github.io/aether/device/)**:
open it in a Chromium browser, plug the board in over USB and connect. It shows
which Aether the board runs and offers the newest release; a board without
Aether asks which board it is and installs it. The same connection installs
apps and manages the card. To write your own build instead:

```bash
npm install
npm run build      # all five images (three boards, two co-processors) → dist/
npm run web        # the same page, writing what is in dist/
```

The co-processor is updated by the P4 itself on the next boot. Later updates can be copied to
the microSD card and installed from the **Updates** app.

> **A new V1 needs one extra step for Wi-Fi, Bluetooth and Remote ID.** Its
> ESP32-C6 ships with LILYGO's firmware, which the P4 cannot replace: write
> Aether's once with a 3.3 V USB-TTL adapter
> ([how](coproc/README.md#the-first-flash-once-per-board-by-hand)). Everything
> else works without it, and from then on the P4 keeps it up to date.

### Build from source

**Clone recursively** — the LILYGO driver and its dependencies are git
submodules under `libraries/`:

```bash
git clone --recursive https://github.com/avelad/aether.git
cd aether
```

You need **ESP-IDF 5.5.x** (installed with Espressif's EIM or `install.sh`)
and **Node.js 18.17+**. The build driver finds ESP-IDF by itself:

```bash
npm run build:v1   # or build:v2, build:air, build:c6, build:c5
npm run build:v1 -- --incremental
```

Each board needs its own `sdkconfig` defaults; the driver passes them. To run
`idf.py` directly, see [BUILD-AND-FLASH.md](docs/BUILD-AND-FLASH.md).

### Try it without a board

The whole UI runs on macOS against SDL, driven by this computer's own Wi-Fi
and Bluetooth, so a real AirTag or Remote ID transmitter nearby reaches the
firmware's parsers:

```bash
./sim/run.sh             # the UI in a window
./test/host/run.sh       # the logic test suite
```

See [sim/README.md](sim/README.md) for every simulator command.

## Documentation

The documentation lives in [`docs/`](docs/README.md) and is published at
**[avelad.github.io/aether](https://avelad.github.io/aether/)**; `npm run web`
serves the same site on your computer.

| | |
|---|---|
| [What works on each board](docs/SUPPORT.md) | V1, V2 and AIR: what is tried, what is not yet and what is not there. |
| [Regions and radio rules](docs/REGIONS.md) | Made for the EU: what that covers, and how to add another region. |
| [What's next](https://github.com/avelad/aether/issues) | The ideas for later. Comment on one, or propose yours. |
| [Apps](docs/apps/README.md) | Every app: what it does, what it does not, and what it needs. |
| [Developers](docs/DEVELOPERS.md) | Design, components and SDK: how to write an app. |
| [Architecture](docs/ARCHITECTURE.md) | Boards, layers, components, services, storage and build. |
| [Hardware](docs/HARDWARE.md) | The boards as measured, pin by pin. |
| [Build and flash](docs/BUILD-AND-FLASH.md) | The build driver, the web page and flashing. |

## Contributing

Issues and pull requests are welcome. Before you start, read
[AGENTS.md](AGENTS.md): it is the short list of rules this codebase follows —
Conventional Commits, English in code and docs, every UI change checked in the
simulator, and test expectations taken from an independent reference.
Contributions written with AI coding agents are welcome and must say so with a
`Co-Authored-By` trailer. Support for a region outside the EU is
welcome too, on the terms of [REGIONS.md](docs/REGIONS.md#adding-another-region).
Report security problems privately, as
[SECURITY.md](SECURITY.md) explains, not as issues.

## License

Aether is released under the **GNU General Public License v3.0** — see
[LICENSE](LICENSE). It builds on GPL-3.0 code, including LILYGO's
`lilygo_device_driver`, Meshtastic protocol definitions and Flipper Zero's NFC,
Sub-GHz and infrared stacks, so the firmware as a whole is a GPL-3.0 work.
Permissively licensed code is vendored under its own terms, kept beside it in
`libraries/` — among it antirez's `sx1262-adsb` (MIT), which carries Semtech's
SX126x spectral-scan patch (BSD-3-Clause).

## Trademarks

Meshtastic® is a registered trademark of Meshtastic LLC. Meshtastic software
components are released under various licenses, see GitHub for details. No
warranty is provided, use at your own risk.

Aether is an independent project. It is not affiliated with or endorsed by
Meshtastic LLC, LILYGO, Espressif Systems or Flipper Devices Inc. LILYGO,
T-Display, ESP32, Flipper Zero and other product names are trademarks of their
respective owners.

Radio transmission is regulated. Transmit only on bands and at powers your
local regulations allow, and only to equipment you own or are authorised to
operate.
