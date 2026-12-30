# Wi-Fi

**Included with Aether**

**Needs:** Wi-Fi or Remote ID

The Wi-Fi networks around you, and which channel is the best for yours.

![Wi-Fi in portrait](../images/apps/wifi-portrait.png)
![Wi-Fi in landscape](../images/apps/wifi-landscape.png)

## What it does

- **Networks**: name, channel, width, security and maker of each one.
- **Channels**: how they overlap.
- **Time**: their signal over the last two minutes.
- **Rating**: the best channels, in order.

## What each board hears

| | V1 (ESP32-C6) | V2 and AIR (ESP32-C5) |
|---|:-:|:-:|
| **2.4 GHz** | ✅ | ✅ |
| **5 GHz** | — | ✅ |

## Good to know

- It does not join a network: that is **Settings › Wi-Fi**.
- It does not capture traffic.

## How it works

Status: [Phase 5](../ROADMAP.md#phase-5--co-processor-remote-id-wi-fi-and-bluetooth).
The survey is described in [Scanners](../SCANNERS.md) and the connection in
[Wi-Fi](../WIFI.md).

It works from the Remote ID sniffer or from the station, whichever is running.
The bands shown are the ones heard: 2.4 GHz on the C6, 2.4 and 5 GHz on the C5.
Overlap uses a 22 MHz spectral model. A 2.4 GHz-only co-processor cannot see 80
or 160 MHz channels.
