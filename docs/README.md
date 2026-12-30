# Project

How Aether is built, for whoever works on the system itself. To use it, see
[Apps](apps/README.md); to write an app, [Developers](DEVELOPERS.md).

What has been tried on which board is in [What works on each board](SUPPORT.md), and
the ideas for later are [issues on GitHub](https://github.com/avelad/aether/issues). Every other document
describes how things are and why. What changed, and when, is in Git.

## Status

- [What works on each board](SUPPORT.md) — V1, V2 and AIR: what is tried, what is not yet and what is not there.
- [Regions and radio rules](REGIONS.md) — Made for the EU: what that covers, and how to add another region.
- [Releases](RELEASES.md) — Versions, the checks of a pull request and what each release carries.

## The system

- [Architecture](ARCHITECTURE.md) — Boards, layers, components, services and storage.
- [The shell](SHELL.md) — Home, the bars, the control centre, the lock screen and the setup.
- [Built-in apps](BUILT-IN-APPS.md) — How an app in the firmware is put together.
- [Card apps](apps/EXTERNAL-APPS.md) — How an app on the microSD is packed, signed, checked and loaded.
- [Images](IMAGE-DECODE.md) — Decoding and fitting pictures, shared by the apps.
- [Engineering notes](ENGINEERING-NOTES.md) — Memory, input, sound, sensors, fonts and codes.

## Hardware and radios

- [Hardware](HARDWARE.md) — The boards as measured, and how their driver is used.
- [Co-processor](COPROCESSOR.md) — Its firmware, its link, its updates and how it shares one antenna.
- [Radio for apps](RADIO.md) — How `os_rf.h` receives on each chip, with measurements.
- [Scanners](SCANNERS.md) — Remote ID, Bluetooth and Wi-Fi listening, and the tracker watch.
- [Wi-Fi](WIFI.md) — Joining a network, what can fail and where the password is kept.

## Working on it

- [Build and flash](BUILD-AND-FLASH.md) — From the source to a board, and this site on your computer.
- [Simulator](../sim/README.md) — The whole interface on a computer, and every check it runs.
- [File service](FILE-SERVICE.md) — The card from a computer: the protocol and its tools.
- [Co-processor firmware](../coproc/README.md) — Building it, and its first installation.
- [Hardware files](../hardware/README.md) — Schematics and datasheets.
- [Driver patches](../tools/patches/README.md) — What is changed in LILYGO's driver.
- [Working rules](../AGENTS.md) — For people and coding agents.
