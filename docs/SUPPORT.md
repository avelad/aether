# What works on each board

Aether runs on the three boards of the T-Display-P4 family. V1 is the one it is
used and tried on every day. V2 and the AIR are not on sale yet: the system builds
for them and carries their drivers, but it has never run on either.

| Mark | Meaning |
|---|---|
| **Yes** | It works, tried on the board |
| **In part** | It works, with the limit that the row or its page gives |
| Untested | It is built, and nobody has tried it on that board yet |
| No | The board does not have it, or Aether does not support it there |

There are two kinds of V1, told apart by the LoRa radio inside: Settings ›
Connections › Antennas names yours. The keyboard is an accessory for V1 and V2.

Aether is made for the European Union. Elsewhere it may work, with no guarantee:
see [Regions and radio rules](REGIONS.md).

## The board itself

| | V1 | V2 | AIR |
|---|---|---|---|
| Screen and touch, both panels | **Yes** | Untested | Untested |
| microSD | **Yes** | Untested | Untested |
| Saying that a microSD is exFAT, and formatting it as FAT32 | Untested | Untested | Untested |
| Camera | **Yes** | Untested | Untested |
| Speaker and microphone | **Yes** | Untested | Untested |
| Vibration | **Yes** | Untested | Untested |
| Battery level and charging | **Yes** | Untested | Untested |
| Compass and level | **In part**: tried with one of the two sensors V1 is made with | Untested | Untested |
| GPS | **Yes** | Untested | Untested |
| Ethernet | **Yes** | Untested, over USB | No |
| Power button | No: use the Power app | Untested | Untested |
| Volume keys | No | Untested | Untested |
| Notification light | No | Untested | Untested |
| USB-A port | No | Power only, not tried | No |
| Devices on the USB-C port | No | No | No |
| Infrared | No | No | Untested |
| Mobile network | No | No | No |
| Keyboard accessory | **Yes** | Untested | No |

## Wi-Fi and Bluetooth

| | V1 | V2 | AIR |
|---|---|---|---|
| Wi-Fi, open and with a password | **Yes** | Untested | Untested |
| Wi-Fi for companies, hidden networks, and WPA3 only | Untested | Untested | Untested |
| Wi-Fi at 5 GHz | No | Untested | Untested |
| Bluetooth and Wi-Fi scanners | **Yes** | Untested | Untested |
| Remote ID of drones | **Yes** | Untested | Untested |
| Warning of an unwanted tracker | **In part**: it warns, not yet tried with a tag far from its owner | Untested | Untested |

## Radios

| | V1 with SX1262 | V1 with LR2021 | V2 | AIR |
|---|---|---|---|---|
| Meshtastic, 868 and 433 MHz | **Yes** | **Yes** | Untested | Untested |
| Meshtastic, 2.4 GHz | No | **Yes** | Untested | Untested |
| Sub-GHz: receive remotes | **Yes** | **Yes** | Untested | Untested |
| Sub-GHz: send, AM | **Yes** | **Yes** | Untested | Untested |
| Sub-GHz: send, FM | With the keyboard; on its own radio, tried only between two boards | Untested | Untested | Untested |
| Espectro below 1 GHz | **Yes** | **Yes** | Untested | Untested |
| Espectro at 2.4 GHz | With the keyboard | **Yes** | Untested | Untested |
| Espectro from 1850 to 2700 MHz | **Yes** | **Yes** | Untested, from 2095 | Untested, from 2095 |
| Espectro at 5 GHz | No | No | Untested | Untested |
| Planes, by ADS-B | **In part**: very few | **Yes** | Untested | Untested |
| Gliders, by FLARM, ADS-L and FANET | No | Untested in the air | Untested | Untested |
| NFC: read cards | With the keyboard | With the keyboard | With the keyboard, not tried | Untested |
| NFC: write and emulate | With the keyboard, **in part** | With the keyboard, **in part** | With the keyboard, not tried | Untested, and fewer kinds |

Which bands and modulations each radio covers is in the page of each app:
[Sub-GHz](apps/SUBGHZ.md), [Espectro](apps/ESPECTRO.md),
[Air traffic](apps/TRAFFIC.md), [NFC](apps/NFC.md) and
[Meshtastic](apps/MESHTASTIC.md).

## Apps from the Store

| | V1 with SX1262 | V1 with LR2021 | V2 | AIR |
|---|---|---|---|---|
| [Walkie Talkie](apps/WALKIE.md) | **Yes** | **Yes** | Untested | Untested |
| [FM radio](apps/FM.md) | No | **Yes** | Untested | Untested |
| [Cell Scanner](apps/CELLS.md), 2G and NB-IoT | No | **Yes** | Untested | Untested |
| [Cell Scanner](apps/CELLS.md), 4G and 5G | **Yes** | **Yes** | No | No |
| [DECT Scanner](apps/DECT.md) | **Yes** | **Yes** | No | No |
| [Drone Detector](apps/DRONES.md) | **In part**: one drone model tried | **In part**: the same | Untested | Untested |
| [LoRaWAN](apps/LORAWAN.md) | **Yes** | **Yes** | Untested | Untested |
| [APRS](apps/APRS.md) | **Yes** | **Yes** | Untested | Untested |
| [wM-Bus](apps/WMBUS.md) | **Yes** | **Yes** | Untested | Untested |
| [Sensors](apps/SENSORS.md) | **In part**: tried with recordings, not with a real sensor | **In part**: the same | Untested | Untested |
| [Sky](apps/SKY.md) | **In part**: satellites not tried on a board | **In part**: the same | Untested | Untested |
| [Cheat sheets](apps/CHEATSHEETS.md) | **Yes** | **Yes** | Untested | Untested |
| [2048](apps/2048.md) | Untested | Untested | Untested | Untested |

## Not planned

These are decided, not forgotten:

- **MQTT in Meshtastic**, remote administration, store and forward, range test, canned
  messages, ignored nodes and compressed text. Aether never relays other nodes'
  messages.
- **Encrypting what the device keeps** (Wi-Fi passwords, Meshtastic keys, the PIN) and
  secure boot. Both lock the chip for ever, and you must be able to put any firmware on
  your board.
- **Regions outside the EU, by the project itself**, Meshtastic's included. The
  community can add and look after them: [Regions and radio rules](REGIONS.md#adding-another-region).
- **Thread and Matter**, and listening to IEEE 802.15.4.
- **A history of the drones seen**: they are forgotten when Aether restarts.
- **Synchronising contacts and calendars** with an account, and phone calls.
- **Chinese, Japanese, Korean and Cyrillic text**: they would need fonts
  of their own on the card.

What may come later, and where to propose something, is in the
[issues on GitHub](https://github.com/avelad/aether/issues).
