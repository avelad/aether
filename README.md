# T-Display-P4 OS

An application OS (firmware) for the LILYGO **T-Display-P4** family, built on **ESP-IDF**.
It runs multiple apps on top of a small LVGL-based shell with a launcher, a per-app
notification system and a Settings app, and hosts two heavy background radio services
(**Meshtastic** and **Remote ID**) that keep running behind the UI.

> Status: **design phase.** No firmware code yet — see the architecture and roadmap below.
> The name "T-Display-P4 OS" is provisional.

## Supported hardware (multi-target)

Both targets are ESP32-P4 hosts and are selected at build time.

| | T-Display-P4 (AMOLED / TFT) | T-Display-P4-AIR |
|---|---|---|
| Radio co-processor (Remote ID) | ESP32-C6 | ESP32-C5 (dual-band) |
| LoRa (Meshtastic) | SX1262 | LR1121 |
| GPS | L76K (UART) | onboard GNSS |
| Compass / IMU | ICM20948 | QMC6310N + BHI260AP |
| Camera | OV2710 / SC2336 / OV5645 | same |
| NFC (Flipper-style) | — | ST25R3916 |
| Infrared (remote) | — | IR TX/RX |
| Display | HI8561 MIPI-DSI 540×1168 | same |

## Apps

Launcher · Settings · Compass · Camera · Maps · Remote ID · Meshtastic — on both targets.
**Recorder** — on any board with a microphone. **Infrared** — AIR only. **NFC** — AIR, or the
base board with the keyboard accessory. The launcher shows only the apps available for the
active hardware (compile-time by target, runtime by peripheral).

A central input method serves one on-screen + physical keyboard to every app, and the display
supports fixed/auto rotation (portrait default, landscape while typing).

### Accessory

The [T-Display-P4-Keyboard](https://lilygo.cc/en-us/products/t-display-p4-keyboard) is a plug-on
accessory of the **base** board (detected at runtime): a physical QWERTY plus a multi-RF module
(CC1101 sub-GHz, nRF24L01, ST25R3916 NFC, LR1121 LoRa). Full support is backlog; the design
reserves the input and accessory-detection hooks for it. See
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) §2.1.

## Documentation

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — system design, component tree, app framework,
  services, i18n, storage layout, build/multi-target scheme.
- [docs/ROADMAP.md](docs/ROADMAP.md) — phased delivery plan with acceptance criteria.

## License

**GPL-3.0** (see [LICENSE](LICENSE)). This is not optional: the project builds on the
GPL-3.0 `lilygo_device_driver` and reuses Meshtastic protocol code/definitions (also
GPL-3.0), so the whole firmware is a GPL-3.0 combined work.
