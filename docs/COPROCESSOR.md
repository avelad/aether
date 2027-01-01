# The co-processor: one firmware, one link, one antenna

> What works on each board is in [SUPPORT.md](SUPPORT.md). This document is why the co-processor is
> shaped the way it is: the decisions, the alternatives they rule out, and the
> measurements behind them.
>
> **Section numbers are stable.** Code comments cite them (`COPROCESSOR §1.1`,
> `§2`, …). §8–§11 — the scanners, the apps they feed and GATT — are in
> [SCANNERS.md](SCANNERS.md) under the same numbers. Wi-Fi joining is
> [WIFI.md](WIFI.md); Remote ID decoding is [TRAFFIC.md](apps/TRAFFIC.md) §7; updates
> from the card are [UPDATES.md](apps/UPDATES.md).

The ESP32-P4 has no radio. Every 2.4 GHz function — Remote ID reception, the
Bluetooth and Wi-Fi scanners, the Wi-Fi station — runs on an ESP32-C6 (V1) or
ESP32-C5 (V2, AIR) beside it, running `coproc/firmware/`. The questions this
document answers are how many firmwares that chip needs, how the two chips
talk, what state the co-processor may hold, how it is updated, and what its
radios can do at the same time.

---

## 0. What is actually wired

From the driver's `device/t_display_p4/v1/config.h`:

| Line | Where it goes |
|---|---|
| SDIO2 CLK / CMD / D0–D3 | GPIO 18, 19, 14, 15, 16, 17 — a full 4-bit SDIO bus |
| `kEsp32c6En` | XL9535 expander IO14 (over I²C) |
| `kEsp32c6WakeUp` | XL9535 expander IO13 (over I²C) |

That is the entire connection. **There is no BOOT/strapping line from the P4 to
the co-processor** (`kChipBoot = 35` is the P4's own boot pin). This one fact
decides how the co-processor is updated (§4) and how its mode is chosen (§1.1).
V2 uses the same SDIO2 pins.

---

## 1. One firmware for every mode

**Decision: one image, built for C6 or C5 from one tree.**

Two images in two OTA slots, one per mode, would not save space: every mode
needs the same Wi-Fi driver, the same BLE controller and host, the same IDF core
and the same link. What differs between modes is a few hundred KB of application
logic, and RAM only ever runs one mode. The measured image is ~1 MB against a
1.875 MB slot (§6.1).

The chip is a **build target, not a fork**: `esp32c5` adds the 5 GHz channels
to the sweep and reports the band rather than assuming 2.4 GHz
([ARCHITECTURE §11](ARCHITECTURE.md)).

### 1.1 The mode is negotiated, not stored

| Where the mode could live | Verdict |
|---|---|
| A strapping pin the P4 drives | **Not available** — no strap line exists (§0) |
| The co-processor's own NVS | No: it makes the chip stateful, and it is the chip that is reflashed independently |
| **Nowhere: negotiated over the link** | **Chosen.** The co-processor boots with no radio running; the P4 sends `MODE_SET`; it starts that mode |

This is only possible because there is one firmware and the link exists before
a mode is chosen. The P4 stays the single owner of the setting, as it is of
every other setting. Switching modes needs no reboot — verified on the board.

The modes are a small enumeration (`RID_LINK_MODE_*`): `RID_SCAN` (both
sniffers, by turns), `WIFI_STA` (a station, with the BLE observer alongside if
wanted), `QUIET` (nothing listening — used while an update is pushed) and
`SDR` (the receiver lent to baseband capture, §14).
`MODE_SET` also carries a mask of which ears the P4 actually wants, so an ear
nobody reads does not cost the other one its share of the antenna (§8.1c).

---

## 2. The link: SDIO, one transport

**Decision: SDIO for everything**, rather than re-muxing two SDIO2 lines as a
UART for Remote ID beside SDIO for Wi-Fi:

- **Bandwidth.** Wi-Fi needs SDIO anyway, so a UART could only ever be a second
  transport.
- **One driver** on each side instead of two plus pin-function switching.
- **The link must exist before the mode is chosen** (§1.1). A transport that
  appears only after mode selection cannot select the mode.
- No pin re-mux, so no open hardware question about one.

The framing is `rid_link`: COBS + CRC16, one codec shared by both chips
(`components/rid_link`, symlinked into the co-processor tree). On SDIO the
framing is redundant; it keeps the protocol compatible with the UART reference
implementation it follows. The P4 drives SDIO2 as host while SDIO1 runs
the microSD — verified on the board.

**The frame is an Ethernet payload** (1,536 bytes: an 802.3 frame plus the
protocol header), because the station moves layer-2 frames across this link;
with small frames the downward direction is limited by packet rate, not byte
rate. Measured: **700 KB/s down (5.6 Mbit/s), 898 KB/s up**. A co-processor OTA runs at ~186 KB/s, which is the C6's flash
write, not the bus.

---

## 3. What the co-processor may hold

**Decision: firmware and nothing else.** No Wi-Fi credentials, no saved
networks, no paired devices, no history.

1. User data on two chips means a factory reset and a backup that must reach
   both.
2. The co-processor is updated independently; anything stored on it can vanish
   under an update.
3. Secrets belong on the application processor, which owns the storage — not on
   a peripheral reachable over a bus.
4. It matches the station's own split: the co-processor associates and moves
   frames; DHCP, DNS, TLS and every socket live on the P4 (`coproc/firmware/main/sta.h`).

Credentials therefore live in the P4's NVS, unencrypted by decision
([ARCHITECTURE §7.8](ARCHITECTURE.md)).

---

## 4. Updates

### 4.1 The P4

The P4 has **two 7.75 MiB OTA slots** and `otadata`, with rollback enabled; a new image is confirmed by `os_update_boot()` once the
shell is up. See `partitions.csv` and [UPDATES.md](apps/UPDATES.md).

### 4.2 The co-processor updates itself

`esp_serial_flasher` needs the host to hold the target's BOOT strap low. There
is no such line (§0), so **the co-processor must update itself**: receive the
image over the link, write its own inactive OTA slot, verify, and switch. Two
consequences follow and both are built:

- the OTA receiver is present in every mode — it is the only way in;
- the chip needs two app slots, which is what bounds the image (§6.1).

The P4 carries the co-processor image inside its own and compares its
**version** with the running one at every boot; when they differ it quiesces
the radios (`MODE_QUIET`) and pushes the image under the `os_busy` curtain.
The version is a number, `MAJOR.MINOR.PATCH` in `coproc/firmware/version.txt`,
moved by release-please when a release includes a change to the co-processor
(`fix` → patch, `feat` → minor, a breaking change → major;
[RELEASES.md](RELEASES.md)). Two releases with the same number are the same
co-processor, so a release whose co-processor did not change pushes nothing
(an image hash would differ on every rebuild). Development builds carry
`X.Y.Z+g<commit>`, the last commit that touched the co-processor's inputs, and
two of those are compared as whole strings; a release against a development
build is compared by image hash.
Direction does not matter: an older P4 pushes back the co-processor it
carries, since that is the one it speaks to. A chip that reports a
`git describe` rather than a version is compared by image hash
(`RID_LINK_REQ_APP_SHA`), updated once, and compared by number from then on.
Measured: 965 KB in 1.9 s, then a power cycle into the other slot. A co-processor image from the card pins a version and suppresses
the boot sync ([UPDATES.md](apps/UPDATES.md)). A USB-TTL flash
([coproc/README.md](../coproc/README.md)) is needed only once per board, for the
partition table.

---

## 5. Decisions at a glance

| Question | Decision |
|---|---|
| One firmware or one per mode? | **One**, built per chip (§1) |
| How is the mode chosen? | **Negotiated over the link at boot**; no strap, no stored state, no reboot (§1.1) |
| UART or SDIO? | **SDIO only** (§2) |
| Credentials on the co-processor? | **Never** (§3) |
| How is the co-processor updated? | **By itself, from an image the P4 pushes** (§4.2) |
| C6 app slots | **2 × 1.875 MB** (§6.1) |
| A P4 partition to hold the co-processor image? | **No** — it travels inside the P4 image (§6.2) |
| 802.15.4 as a third mode? | **No** ([SCANNERS §8.3](SCANNERS.md)) |

---

## 6. Sizing

### 6.1 The co-processor's 4 MB is not 2 + 2

Bootloader, table, NVS, `otadata` and `phy_init` push the first 64 KB-aligned
app offset to 0x20000, leaving 3.88 MB for two slots. The layout is **1.875 MB
(0x1E0000) per slot**; the default 1 MB layout does not fit an image with Wi-Fi
linked. Measured images: C6 ~985 KB, C5 ~1.03 MB.

### 6.2 No reserved partition for the co-processor image

There is no P4 partition to stage the co-processor image: a fixed reservation is
the wrong shape for a file that is replaced and is idle between updates. The
image is embedded in the P4 application, which also guarantees the pair can
never drift apart.

### 6.3 P4 slot size

Two 7.75 MiB slots, for the system images with Meshtastic, the Flipper NFC and
sub-GHz stacks and the radio apps. The AIR
image is the largest, and ESP-IDF warns when a slot has under 5 % free. The rest
of the 16 MB flash is NVS, `otadata` and the 320 KiB `storage` partition.

### 6.4 Measure sizes in the ELF, not the map

The linker map can credit a library with tens of KB (`libspiffs`: 43 KB) while
`nm` on the ELF finds none of its symbols: the map lists what the linker
*considered*, and `--gc-sections` discards the rest. **Map-derived sizes
are an upper bound; confirm against the ELF before acting on one.**

---

## 7. What the co-processor's radios are for

### 7.0 There is no classic Bluetooth

The C6 and C5 are **Bluetooth LE only** — no BR/EDR. A2DP, HFP, classic HID and
SPP are impossible at the silicon. Every Bluetooth feature here is BLE.

### 7.1 The radios

| Radio | C6 | Notes |
|---|---|---|
| Wi-Fi | 802.11ax, **2.4 GHz only** | The C5 (V2, AIR) adds 5 GHz |
| As a receiver of raw signal | 1850–2700 MHz, 80, 40 or 16 MS/s | The C5: 2095–2700 and 4720–6200 MHz, 80, 40 or 20 ([ESPECTRO §10.6](apps/ESPECTRO.md)) |
| Bluetooth | BLE 5.3: 1M, 2M, Coded PHY, extended advertising | No classic BT |
| 802.15.4 | Thread / Zigbee | Shares the 2.4 GHz front end; not used (§7.3) |

### 7.2 What is used, and what is not

| | Use | Why |
|---|---|---|
| **Used** | Remote ID over BLE and Wi-Fi (Beacon, NAN) | The reason the device has the chip |
| | Wi-Fi station: map tiles, SNTP, updates | Internet without the cable |
| | BLE scanner, tracker watch, Wi-Fi survey | Free: same reception as Remote ID, filtered differently ([SCANNERS §8](SCANNERS.md)) |
| | GATT read of one device on request | A developer's tool, never a sweep ([SCANNERS §11](SCANNERS.md)) |
| | The management peripheral | The file service over Bluetooth, only while the person has "Connect over Bluetooth" open (§7.4) |
| **Not used** | 802.15.4 capture | Exclusive with listening for aircraft ([SCANNERS §8.3](SCANNERS.md)) |
| | Thread border router | Stationary mains infrastructure; wrong device shape |
| | Matter controller | A product, not a feature |
| | A phone companion app | The device is standalone; the web page is the only client of the peripheral |
| | Exposing a Meshtastic BLE interface | Building a product for someone else's app |

### 7.3 The rule behind the list

Everything used except the station, the explicit GATT read and the
management peripheral is a **receiver**: it observes and displays, and avoids
the pairing, certification and state that transmitting brings. The three
exceptions each start from a person's action on the screen and end with it.

### 7.4 The management peripheral

The file service ([FILE-SERVICE.md](FILE-SERVICE.md)) reaches the card over
Bluetooth through a GATT peripheral on this chip (`coproc/firmware/main/periph.c`),
relayed to the P4 over `rid_link`.

- **Visible only on request.** It advertises only after `RID_LINK_REQ_PERIPH_START`,
  which the P4 sends when Settings › Bluetooth › Connect a computer or phone
  opens, for 5 minutes, and stops (`PERIPH_STOP`, connection dropped) when that
  screen closes. The P4 asks only while the Bluetooth switch is on, and stops
  it when the switch goes off with the screen open: this chip cannot tell,
  because its BLE stack also runs for Remote ID, which only listens. It is
  refused until the BLE stack is up and while a GATT walk holds the one
  connection; the screen asks again for 6 s before it shows a refusal. Cutting
  this chip's power ends the session on the P4's side too (`coproc_stop()`).
- **Advertising.** Legacy PDUs through the extended-advertising API (instance
  1, 100 ms): flags and the 128-bit service UUID, the name (`Aether` and the
  last two bytes of the P4's MAC) in the scan response.
- **One service, two characteristics**, UUIDs `a3e1000N-6b9c-4f2e-9a51-7d3c2f0e8b41`:
  `…01` the service, `…02` RX (write, write without response; encrypted and
  authenticated), `…03` TX (notify). RX writes go to the P4 as
  `RID_LINK_MSG_PERIPH_DATA` through a 16 KB ring, so a write without response
  is never refused; the file service's window (three 4 KB requests in flight)
  keeps it from filling, and a client that overflows it is disconnected rather
  than handed a stream with a hole. The P4's answers come back as the same
  message type into a 32 KB ring, sent as notifications of MTU − 3 bytes.
- **The link's speed is asked for.** On connect the chip requests an MTU
  exchange (it offers 247), 251-byte link-layer packets, the 2M PHY and a
  15–30 ms interval, and logs what the peer grants; the MTU travels in every
  `RID_LINK_MSG_PERIPH` record. Chrome on macOS grants MTU 247, 251-byte
  packets and 2M, and picks the 30 ms interval.
- **Pairing.** LE Secure Connections with MITM, display-only: this chip draws a
  six-digit passkey and the P4 shows it (`RID_LINK_MSG_PERIPH`, state
  `PASSKEY`). The peer is bonded in this chip's NVS (up to 16) and reconnects
  encrypted with no passkey; a peer that forgot its keys pairs again. Bonding
  and the IO capability are set only while the peripheral runs, so a GATT walk
  never bonds. A remembered peer can encrypt before `CONNECT` is delivered:
  with the extended-advertising API NimBLE holds `CONNECT` until the
  advertising set reports its end. So an early `ENC_CHANGE` is left to
  `CONNECT`, which starts the session when it finds the link already
  encrypted and authenticated, without a security request of its own; the
  subscription NimBLE restores with the keys, also delivered before
  `CONNECT`, is kept. A
  security request that ends after the link is encrypted is ignored.
- **The peer's name.** Once encrypted, the chip reads the peer's GAP Device
  Name and sends it in a second `SECURE` record; the P4 keeps it in NVS
  (`periph` namespace, keyed by address) to list remembered peers by name.
- **Bonds from the P4.** `RID_LINK_REQ_BOND_LIST` answers count + (type,
  address) entries; `RID_LINK_REQ_BOND_FORGET` takes one entry, or none for
  all, and drops the connection if it is that peer's.
- **The radio.** While it advertises or is connected, `radios_tick` keeps the
  radio on BLE (the Wi-Fi survey pauses, the BLE ear keeps listening), as for a
  GATT walk. An older co-processor answers none of these requests, and the P4
  says Bluetooth is not answering.

---

## 12. The Remote ID switch

The Remote ID toggles in Settings and the control centre drive the receiver: a
switch that only wrote a preference would be worse than no switch, because it
would tell the user the receiver is off.

- `os_svc` owns the radio preferences. It is its own component because
  `os_core` depends on `os_ctrl`, which must read them; putting them in
  `os_core` would close a dependency cycle.
- **Remote ID defaults to on.** It is a receive-only safety feature. NVS cannot
  tell "never set" from "set to 0" without checking the return code.
- `os_core` watches the flags, starts or stops `svc_scan`, and sends the user
  Home if the open app depends on a radio that went off. `os_app_t.needs_rid`
  gates an app the way `needs_sd` does.
- **Stopping the scanner clears its tables**, or Maps would keep drawing
  aircraft the receiver is no longer hearing.

---

## 13. Checks that must cover the firmware

- **Simulator checks do not compile the firmware.** IDF builds with
  `-Werror=format`, where `%u` for `uint32_t` is wrong on riscv32; vendored
  libopendroneid uses it, so the warning is downgraded for that one vendored
  file rather than forking it. Build the firmware, not only the simulator.
- **A check that prints headers and no results did not run.** `sim/run.sh`
  passes its arguments through to the simulator; a wrapper that drops them opens
  the interactive window and hangs, which looks like a check that found
  nothing. A check also restores what it changes (`--audit-fonts` restores the
  language).

---

## 14. The radio model

What can run beside what is decided by chips and MACs, not by taste, and
`os_radio_set()` enforces it so no caller has to remember
(`components/os_svc/include/os_svc.h`).

| Radio | Chip | Excludes | Airplane mode |
|---|---|---|---|
| Remote ID | co-processor: both sniffers, by turns | the Wi-Fi station | off |
| Wi-Fi station | co-processor: station | Remote ID | off |
| Bluetooth | co-processor: BLE observer | nothing — coexists with either | off |
| Meshtastic | LoRa on its own chip and bus | nothing | off (it transmits) |
| GNSS | its own receiver | nothing | **stays on** |
| Ethernet | the P4's MAC + IP101 | nothing | **stays on** |

**The one exclusion is the Wi-Fi MAC.** A survey hops channels and an
association holds one, so Remote ID's Wi-Fi ear and a station cannot both
exist. BLE is a separate stack and runs beside a station through the
controller's coexistence scheduler.

**Internet is not Wi-Fi.** Ethernet touches no co-processor, so tiles, SNTP
and updates run over the cable *while Remote ID listens*. No screen may tell the
user to turn Wi-Fi on "to get online".

**Listening to Wi-Fi is not the station.** With Remote ID on, the Wi-Fi survey
and the BLE device list are both alive, fed by the same sniffer; the survey is
not gated on the station toggle, or the Wi-Fi app would stay empty.

**Meshtastic excludes nothing.** The SKY13453 switch selects between the
on-board LoRa antenna and the MMCX socket and has nothing to do with the
co-processor ([HARDWARE §0](HARDWARE.md)).

**The SDR is not a radio of this table.** It is a mode the co-processor is
lent while Espectro's co-processor source or an app's IQ session is open
([ESPECTRO §10](apps/ESPECTRO.md), [RADIO §5](RADIO.md)): it excludes Remote
ID, Bluetooth and the station, so it does not start while the station is on,
and the receiver gets the link back when it closes. A co-processor that can
capture says so in its STATUS (`RID_LINK_FEAT_SDR`; `RID_LINK_FEAT_SDR_LONG`
for long and timed bursts); one that cannot answers the mode change with the
mode it stayed in. **The long capture** keeps 48 KiB of the bank that every
other mode gives to the heap, so it is only the first mode after a power
cycle, and an IQ session that needs it restarts the co-processor
(ESPECTRO §10.5). A C5 has only the long capture, so there the sweep restarts
it too.

**The C5 has less memory**: 384 KB of SRAM where the C6 has 512. With the C6's
configuration Bluetooth and Wi-Fi do not fit in it together, so
`coproc/firmware/sdkconfig.defaults.esp32c5` moves to the flash what runs well
from it: FreeRTOS, the heap, the flash driver (the ROM has one), part of the
Wi-Fi driver and the Bluetooth controller. The scanner's Wi-Fi buffers are
fewer, and the station's have half the C6's ceiling. Free heap, measured on an
ESP32-C5 board on its own:

| | Free | The least it reached |
|---|---|---|
| Quiet, before anything started | 174 KB | |
| Bluetooth and the Wi-Fi scanner | 52 KB | 52 KB |
| Bluetooth and a station, no transfer | 40 KB | 39 KB |
| The Wi-Fi scanner, Bluetooth paused | 55 KB | |
| The capture, before the bank is given back | 85 KB | 83 KB |

Bluetooth never gives its memory back once started. A station's transfer has not
been measured on a C5.

**Airplane mode silences transmitters**, so GNSS and Ethernet stay on, as on
phones. Leaving it restores nothing: a mode whose exit powers radios back up
transmits without being asked. A radio may be switched back on individually
while airplane mode stays set.
