# SDK

An app for Aether is a small program in C that lives on the microSD card. It opens
from Home beside the built-in ones, looks like them and uses the same radios,
because it calls the same functions.

![Tally, the app of the first guide](img/tally.png)

Aether loads it when it is opened and unloads it when it is closed. Nothing is
flashed: an app is installed, updated and removed from the
[Store](https://avelad.github.io/aether/device/#apps).

## Getting started

- [Your first app](first-app.md) — From an empty folder to an app on the screen.
- [Aether Designer](designer.md) — A simple app without writing code.
- [Structure of an app](structure.md) — Its files, its manifest and its life.
- [Languages](languages.md) — Texts in the six languages of Aether.

## Guides

- [Keeping data](storage.md) — Files on the card that survive a power cut.
- [Internet](internet.md) — Downloads, HTTP requests and WebSockets.
- [Servers and MQTT](server.md) — A web page of the app's own, and Home Assistant.
- [Sockets and TLS](sockets.md) — Any other protocol.
- [Position, maps and time](location.md) — Where the device is, points on Maps, the clock.
- [Radio](radio.md) — Receive packets, meters, remotes and LoRa.
- [Sound and notifications](sound-notifications.md) — Play, record and notify.

## Publishing

- [Testing](test.md) — The simulator, a board and what to check.
- [Publishing in the Store](publish.md) — From a pull request to every device.
- [Versions of the API](versions.md) — Which devices an app opens on.

## Reference

- [All functions](api.md) — Everything an app may call.
