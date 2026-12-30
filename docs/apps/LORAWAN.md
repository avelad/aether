# LoRaWAN

**From the Store** · [Install LoRaWAN](https://avelad.github.io/aether/device/#apps)

**Needs:** microSD

**Pauses:** [Meshtastic](MESHTASTIC.md)

The LoRaWAN devices and networks around you on Europe's 868 MHz band.

![LoRaWAN in portrait](../images/apps/lorawan-portrait.png)
![LoRaWAN in landscape](../images/apps/lorawan-landscape.png)

## What it does

- Lists every address heard with its network, its signal and whether it was the
  device or the network talking.
- Shows the devices asking to join.
- Opens a device to see its counter, how often it talks and the network's
  orders sent in clear.
- Marks as doubtful what does not look like LoRaWAN.

## Good to know

- The content is encrypted, and it does not try to open it.
- It hears the network's common channels only, and does not know which gateway
  sent a message.
- The devices heard are forgotten when it closes.
- An external antenna by a window makes the difference.

## How it works

The LoRaWAN devices and networks around the board on Europe's 868 MHz band:
which addresses are in use, whose network they belong to, how often they talk
and how strong. An external app: it lives on the microSD, is released apart
from Aether (`app-lorawan-v<version>`) and listens through the app radio API,
`os_rf.h` LORA ([RADIO.md](../RADIO.md) §7, [SDK](../sdk/README.md),
API 2.0). Its sources are `apps/lorawan/`. It only listens: nothing is sent,
nothing is decrypted, and the devices heard are forgotten when it closes.

## 1. What there is to hear

A device sends a frame on one of the network's channels, and the network may
answer in one of two windows after it. The two directions use opposite chirp
polarities, so a receiver set for one does not hear the other, and one radio
listens to one of them at a time:

| *What to listen to* | Channel | Polarity | Spreading factors |
|---|---|---|---|
| The network's replies (the default) | 869.525 MHz, the second window's | Inverted | LR2021: SF9 to SF12 at once. SX1262: SF12 and SF9 in turns |
| What devices send | 868.1, 868.3 and 868.5 MHz in turns, the channels every device has | Normal | LR2021: SF7 to SF10 on each, then SF9 to SF12. SX1262: one at a time, the eighteen pairs in turns |
| Both in turns | One turn of each | | |

A turn is 30 s (`apps/lorawan/src/lw_turn.c`). All at 125 kHz, with the public
sync word (0x34). Replies are the default because they carry: a gateway sits
high and may send 27 dBm on 869.525 MHz, while a device sends 14 dBm from
wherever it is. A reply in the first window goes out on the device's own
channel and is not heard.

What a frame says without a key: the device's address (DevAddr), a counter, a
port, how many bytes its payload has, and the commands in its header. The
payload is encrypted. **Nothing says which gateway sent a frame**, so the app
lists no gateways; a `LinkCheckAns` does say how many heard the device.

## 2. Screens

**Devices.** One row per address, up to 200: the address, its network, the
spreading factor of the last frame, how long ago, its signal and what it was:

| Label | Meaning |
|---|---|
| Reply | From the network, to this device |
| Sending | From the device |
| Join | A device asking to join a network, listed by its DevEUI: it has no address yet |
| Doubtful | Nothing but frames without the shape of LoRaWAN (§3) |

Above the list, the radio, the channel and spreading factors of this turn and
the count of devices, and three chips, on the tabs' row sideways: what to
listen to, a filter (what was heard, and the network) and the order: last
heard, strongest, most frames, address or as they came. What to listen to and
the order are kept; the filter is off each time the app opens. An order other
than as they came is worked out again every 5 s, so that rows do not move
under the finger. With the list full, the device heard longest ago gives its
place, a doubtful one before the rest.

**A device.** Its last signal with the SNR and the last twelve as bars; for
each direction heard, the time, the counter, the interval, the port and what
the frame carried; and the commands of the last frame that had any. The
interval is the time between two frames over the difference of their
counters, so frames not heard in between count. Commands are named as the
specification does, and three say what they mean: `LinkCheckAns` (gateways
that heard the device and the margin of the best), `LinkADRReq` (the
spreading factor and power it is told to use) and `DevStatusAns` (battery and
margin). The others show their bytes. A LoRaWAN 1.1 network encrypts them:
they show as unreadable.

**Frames.** The last 40, newest first: whose, when, which way, spreading
factor, signal, length and the bytes in hexadecimal. A join accept has no
address and is encrypted whole: it shows here and lists no device.

## 3. What can be trusted

- **An address does not identify a device.** Networks hand them out again,
  and two networks can use the same. Whether a frame is really from that
  device is said by its integrity code, which needs the network's key.
- **The network is a guess from the prefix.** The LoRa Alliance gives each
  network a range of addresses (its NetID); `lw_nets.inc` has those The
  Things Network publishes. Networks do use ranges that are not theirs, and
  the two anybody may use show as *Private network*.
- **Replies carry no CRC**, so damage in one goes unnoticed by the radio. A
  frame is *Doubtful* when its shape is wrong: reserved bits set, a type that
  does not go that way, options longer than the frame, commands both in the
  header and on port 0, a reserved port, or a join of the wrong length. A
  doubtful frame never changes a device already known by a sound one. A
  damaged frame that keeps its shape passes: a device heard once, on an
  unknown network, may not exist.
- The LR2021 cannot say whether a frame had a CRC ([RADIO.md](../RADIO.md)
  §7), so the label *CRC good* only shows on the SX1262.

## 4. The radio

The app takes the board's LoRa chip while it is open (`os_chip_claim`), which
pauses Meshtastic, and gives it back on close. Changing only the channel
retunes the session; changing polarity or spreading factors opens another. If
another job holds the chip, the app tries again every two seconds.

## 5. Measured

On V1 boards indoors, each with an external antenna:

| What | LR2021 | SX1262 |
|---|---|---|
| Replies, 4 min each, twice | 6 devices and 3, at SF12 and SF9, −91 to −119 dBm, in the private range and the prefixes of Senet and Netmore; a `LinkADRReq` in clear and commands encrypted on port 0 | 7 devices in 5 min, all at SF12, −113 to −128 dBm, in the private range and the prefixes of Senet and Orbiwise; a `LinkCheckAns` in clear |
| Both in turns, 3 min | the channel and polarity change every 30 s; one device, a reply | the same, 2 min; two more devices, replies |
| What devices send, 3.5 min | nothing: 868.1, 868.3 and 868.5 MHz at SF7 to SF10, then SF9 to SF12 | nothing in 2 min, one spreading factor at a time |
| Loading | 69 ms; internal heap 0.6 KB while open, all of it back on close | 95 ms; internal heap 0.8 to 1.4 KB less while open and 0.2 KB after closing, with a block of 0.6 KB that comes and goes |
| After closing | Meshtastic has the chip back | Meshtastic has the chip back |

## 6. Tests

- `test/host/test_lorawan.c`: the decoder against the vectors published with
  lora-packet and brocaar/lorawan and The Things Network's prefix list,
  frames of the wrong shape, noise under the sanitizers, and that within a
  round the turns cover every channel at every spreading factor.
- `test/host/run_appload_ui.py`: the app as built for the card, on the
  simulated LR2021 and the frames of `sim/radio_sim.c`: both directions, a
  device, a join, the filter, the order, and that the chip is given back.
- No capture is in the repository: DevAddr and DevEUI belong to other
  people's devices. The simulator's are made up.
