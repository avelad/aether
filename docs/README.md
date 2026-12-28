# Aether documentation

Aether is a multi-app OS for the LILYGO T-Display-P4 family: an ESP32-P4 runs the
apps on an LVGL shell, and an ESP32-C6/C5 co-processor runs the 2.4 GHz radios.
This is the map of its documentation, published as a website; `npm run docs`
serves the same site locally.

Aether runs on the **T-Display-P4 V1**. The **V2** and the **AIR** have not been
officially released by LILYGO yet: Aether builds for both, and neither has run
on hardware here.

**Three rules keep these documents honest.** Status — what is built, what is
verified and on which board — lives in the [ROADMAP](ROADMAP.md) and nowhere
else. Every other document describes the design as it is: how it works, why it
is built that way, and what was measured, on which board. None of them tells
history or dates its tests: what changed and when is in the git log.

## Project

- [Roadmap and status](ROADMAP.md) — what is done and what is not, per phase; the single source of status.
- [Architecture](ARCHITECTURE.md) — boards, layers, component tree, app framework, services, storage, build.
- [Engineering notes](ENGINEERING-NOTES.md) — cross-cutting design: memory, input, audio, sensors, fonts, codes.

## Hardware and build

- [Hardware](HARDWARE.md) — the boards as measured, the LILYGO driver as used, open measurements.
- [Build and flash](BUILD-AND-FLASH.md) — `npm run build`, the web flasher, and this documentation site.
- [Writing an app](APPS-SDK.md) — the SDK, building and trying a card app, its limits, API versions, and publishing it here.
- [File service](FILE-SERVICE.md) — the microSD over USB: the protocol, the line rates, the command line and the web page's Apps and Files tabs.
- [Releases, versions and CI](RELEASES.md) — release-please, the two version numbers, the pull-request checks and the assets every release carries.
- [Simulator](../sim/README.md) — the UI on SDL: what it proves, what it cannot, every command.

## Building apps and screens

- [App pattern](APP-PATTERN.md) — how to build an app, and the reason behind each rule.
- [Components](COMPONENTS.md) — which shared component answers which need, with examples, and the checker that holds apps to it.
- [UI design](UI-DESIGN.md) — how a screen is laid out: millimetres, touch, spacing, type, shared components.
- [Shared image decoding](IMAGE-DECODE.md) — PNG pixels, bounded file jobs, alpha and PPA fitting across apps.

## System

- [Co-processor](COPROCESSOR.md) — one firmware, the SDIO link, updates, and the radio model.
- [Receiving from apps](RADIO.md) — `os_rf.h`: packets and wM-Bus frames from the sub-GHz radios, per chip, measured.
- [Scanners](SCANNERS.md) — the scanner service behind Remote ID, Bluetooth and Wi-Fi; tracker watch, GATT, vendor names.
- [Wi-Fi](WIFI.md) — joining a network, its failures, and where the password lives.

## Apps

Documents about one app each live in [`apps/`](apps/README.md).

- [The apps](apps/README.md) — every app on Home: what it is, and the limitations it states on screen.
- [Gallery](apps/GALLERY.md) — virtualized thumbnails, swipe viewer, QR visibility and P4 measurements.
- [Music](apps/MUSIC.md) — the player, the catalog, artwork and their limits.
- [Files](apps/FILES.md) — the card browser and its background operations.
- [Air traffic](apps/TRAFFIC.md) — one app for Remote ID, ADS-B, FLARM, ADS-L and FANET; what the LR2021 can hear at once, the 868 MHz receiver; Remote ID decoding and its map; ADS-B on the LR2021's OOK modem and the aircraft database.
- [Meshtastic](apps/MESHTASTIC.md) — the LoRa client: radio, presets, crypto, privacy, storage.
- [NFC](apps/NFC.md) — the ST25R3916 on Flipper Zero's ported stack.
- [Sub-GHz](apps/SUBGHZ.md) — the CC1101 on Flipper Zero's ported stack, over RMT.
- [Espectro](apps/ESPECTRO.md) — 2.4 GHz and sub-GHz occupancy on the accessory's radios or the LR2021.
- [Walkie Talkie](apps/WALKIE.md) — PMR446 voice on the LoRa radio.
- [FM radio](apps/FM.md) — broadcast FM on the LR2021: the radio's stream, the demodulator, RDS.
- [DECT Scanner](apps/DECT.md) — the bases of cordless phones on the co-processor's receiver: what they announce, and following one by its signal.
- [Infrared](apps/INFRARED.md) — the AIR's IR transmitter and receiver, with Flipper's codecs.
- [Network](apps/NETWORK.md) — IPv4 tools, DNS/mDNS/NetBIOS names, SSDP devices, and simulator tests.
- [Updates](apps/UPDATES.md) — firmware for both chips from the microSD or the Internet, and rollback.
- [External apps](apps/EXTERNAL-APPS.md) — apps that load from the microSD: manifest, API, building one, safe mode.
- [Store](apps/STORE.md) — installing the published apps on the device over the network: catalogue, checks, states.

## Elsewhere in the repository

- [Repository README](../README.md) — what Aether is and how to start.
- [Agent instructions](../AGENTS.md) — working rules for AI coding agents (and a fast orientation for people).
- [Co-processor firmware](../coproc/README.md) — building and the one-time USB flash.
- [Hardware files](../hardware/README.md) — schematics and datasheets.
- [Driver patches](../tools/patches/README.md) — local patches carried on the LILYGO driver.
