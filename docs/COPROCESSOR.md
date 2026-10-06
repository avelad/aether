# The co-processor: one firmware, one link, one antenna

> **Reasoning, not status.** What is built and verified lives in
> [ROADMAP.md](ROADMAP.md) (Phase 5). This document records why the
> co-processor is shaped the way it is: the decisions, the alternatives that
> were rejected, and the measurements that settled them.
>
> **Section numbers are stable.** Code comments cite them (`COPROCESSOR §1.1`,
> `§2`, …). §8–§11 — the scanners, the apps they feed and GATT — are in
> [SCANNERS.md](SCANNERS.md) under the same numbers. Wi-Fi joining is
> [WIFI.md](WIFI.md); Remote ID decoding is [REMOTEID.md](apps/REMOTEID.md); updates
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

The alternative was two images in two OTA slots, one per mode, on the belief
that linking both stacks would not fit. That double-counted: every mode needs
the same Wi-Fi driver, the same BLE controller and host, the same IDF core and
the same link. What differs between modes is a few hundred KB of application
logic, and RAM only ever runs one mode. The measured image is ~1 MB against a
1.875 MB slot (§6.1).

The chip is a **build target, not a fork**: `esp32c5` adds the 5 GHz channels
to the sweep and reports the band rather than assuming 2.4 GHz
([ARCHITECTURE §11](ARCHITECTURE.md)).

### 1.1 The mode is negotiated, not stored

| Where the mode could live | Verdict |
|---|---|
| A strapping pin the P4 drives | **Not available** — no strap line exists (§0) |
| The co-processor's own NVS | Rejected: makes the chip stateful, and it is the chip that is reflashed independently |
| **Nowhere: negotiated over the link** | **Chosen.** The co-processor boots with no radio running; the P4 sends `MODE_SET`; it starts that mode |

This is only possible because there is one firmware and the link exists before
a mode is chosen. The P4 stays the single owner of the setting, as it is of
every other setting. Switching modes needs no reboot — verified on the board.

The modes are a small enumeration (`RID_LINK_MODE_*`): `RID_SCAN` (both
sniffers, by turns), `WIFI_STA` (a station, with the BLE observer alongside if
wanted) and `QUIET` (nothing listening — used while an update is pushed).
`MODE_SET` also carries a mask of which ears the P4 actually wants, so an ear
nobody reads does not cost the other one its share of the antenna (§8.1c).

---

## 2. The link: SDIO, one transport

**Decision: SDIO for everything.** The first design re-muxed two SDIO2 lines as
a 921,600-baud UART for Remote ID and kept SDIO only for Wi-Fi. With one
firmware that was wrong:

- **Bandwidth.** Wi-Fi needs SDIO anyway, so a UART could only ever be a second
  transport.
- **One driver** on each side instead of two plus pin-function switching.
- **The link must exist before the mode is chosen** (§1.1). A transport that
  appears only after mode selection cannot select the mode.
- It removed an open hardware question (the re-mux) rather than answering it.

The framing is `rid_link`: COBS + CRC16, one codec shared by both chips
(`components/rid_link`, symlinked into the co-processor tree). On SDIO the
framing is redundant, and was kept for compatibility with the reference
implementation it was ported from. The P4 drives SDIO2 as host while SDIO1 runs
the microSD — verified on the board.

**The frame is an Ethernet payload** (1,536 bytes: an 802.3 frame plus the
protocol header), because the station moves layer-2 frames across this link.
At the original 250-byte payload the downward direction was limited by packet
rate, not byte rate. Measured after the change: **700 KB/s down (5.6 Mbit/s),
898 KB/s up**. A co-processor OTA runs at ~186 KB/s, which is the C6's flash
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

The P4 originally had one 10 MB `factory` slot and no `otadata`, so a
downloaded image could not be applied at all. It now has **two 6 MiB OTA slots**
with rollback enabled; a new image is confirmed by `os_update_boot()` once the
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
bumped by hand in the commit that changes the co-processor (`fix` → patch,
`feat` → minor, a breaking change → major). Two builds with the same number
are the same co-processor, so flashing a P4 whose co-processor tree did not
change pushes nothing — comparing `app_elf_sha256` did, on every rebuild.
Direction does not matter: an older P4 pushes back the co-processor it
carries, since that is the one it speaks to. A chip from before numbering
reports a `git describe`, which is not a version; for it the sync falls back
to the image hash (`RID_LINK_REQ_APP_SHA`), updates it once, and compares
numbers from then on. Measured: 965 KB in 1.9 s, then a power cycle into
the other slot. A co-processor image from the card pins a version and suppresses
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
(0x1E0000) per slot**. The default 1 MB layout stopped fitting once Wi-Fi was
linked. Measured images: C6 ~985 KB, C5 ~1.03 MB.

### 6.2 No reserved partition for the co-processor image

A proposed 2 MB P4 partition to stage the co-processor image was rejected: a
fixed reservation is the wrong shape for a file that is replaced and is idle
between updates. The image is embedded in the P4 application instead, which
also guarantees the pair can never drift apart.

### 6.3 P4 slot size

The first sizing chose 4 MB slots on a 2 MB image. The image grew past that
with Meshtastic, the Flipper NFC and sub-GHz stacks and the accessory apps; the
slots are now 6 MiB and the images 4.8–5.3 MB (sizes per target in the
ROADMAP). Storage gave up the difference.

### 6.4 Measure sizes in the ELF, not the map

An early estimate credited `libspiffs` with 43 KB of the image, read from the
linker map. `nm` on the ELF found zero SPIFFS symbols: the map lists what the
linker *considered*, and `--gc-sections` discards the rest. **Map-derived sizes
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
| Bluetooth | BLE 5.3: 1M, 2M, Coded PHY, extended advertising | No classic BT |
| 802.15.4 | Thread / Zigbee | Shares the 2.4 GHz front end; not used (§7.3) |

### 7.2 What was adopted, and what was rejected

| | Use | Why |
|---|---|---|
| **Adopted** | Remote ID over BLE and Wi-Fi (Beacon, NAN) | The reason the device has the chip |
| | Wi-Fi station: map tiles, SNTP, updates | Internet without the cable |
| | BLE scanner, tracker watch, Wi-Fi survey | Free: same reception as Remote ID, filtered differently ([SCANNERS §8](SCANNERS.md)) |
| | GATT read of one device on request | A developer's tool, never a sweep ([SCANNERS §11](SCANNERS.md)) |
| **Rejected** | 802.15.4 capture | Exclusive with listening for aircraft ([SCANNERS §8.3](SCANNERS.md)) |
| | Thread border router | Stationary mains infrastructure; wrong device shape |
| | Matter controller | A product, not a feature |
| | BLE peripheral / phone companion app | The device is standalone and never advertises ([SCANNERS §8.4](SCANNERS.md)) |
| | Exposing a Meshtastic BLE interface | Building a product for someone else's app |

### 7.3 The rule behind the list

Everything adopted except the station and the explicit GATT read is a
**receiver**: it observes and displays, and avoids the pairing, certification
and state that transmitting brings.

---

## 12. The Remote ID switch

The Remote ID toggles in Settings and the control centre originally wrote a
preference nothing read — decoration, which is worse than no switch because it
tells the user the receiver is off.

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

## 13. Two defects the tooling was hiding

- **The firmware had stopped compiling** when libopendroneid was vendored: `%u`
  for `uint32_t` is wrong on riscv32 and IDF builds with `-Werror=format`. Only
  simulator checks had run. The warning is downgraded for that one vendored
  file rather than forking it.
- **`sim/run.sh` dropped its arguments**, so `run.sh --shot …` opened the
  interactive window and hung — indistinguishable from a check that ran and
  found nothing. Anything that prints headers and no results should be
  suspected of this first. (Also: `--audit-fonts` left the device in the last
  language it tested; a check must restore what it changes.)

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
and the BLE device list are both alive, fed by the same sniffer. Gating the
survey on the station toggle once left the Wi-Fi app permanently empty.

**Meshtastic excludes nothing.** The SKY13453 switch selects between the
on-board LoRa antenna and the MMCX socket and has nothing to do with the
co-processor ([HARDWARE §0](HARDWARE.md)).

**Airplane mode silences transmitters**, so GNSS and Ethernet stay on, as on
phones. Leaving it restores nothing: a mode whose exit powers radios back up
transmits without being asked. A radio may be switched back on individually
while airplane mode stays set.
