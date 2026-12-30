# Aether — Architecture

The system design of **Aether**, an application OS for the LILYGO T-Display-P4
family on ESP-IDF: the hardware it runs on, the layers, the component tree, the
app framework, the services and the build. What works on each board is in
[SUPPORT.md](SUPPORT.md); the index of every document is
[docs/README.md](README.md).

Section numbers are stable; code comments cite them.

---

## 1. Goals and non-goals

**Goals**

- A small OS shell: launcher, status bar, notification shade, control centre,
  lock screen and Settings.
- A stable **app framework**, so apps are self-contained components gated by the
  hardware present.
- **Background radio services** — Remote ID and the scanners on the
  co-processor, Meshtastic on LoRa, GNSS — each switchable by the user and
  governed by one radio policy (§8.1).
- **One codebase, three boards** (T-Display-P4 V1, V2 and AIR) and two
  co-processor chips (C6, C5).
- **Six languages** (EN, ES, FR, DE, IT, PT), each app owning its strings.
- **One input method** (`os_input`) serving the on-screen keyboard and the
  physical keyboard accessory to every app.
- **Rotation** everywhere: fixed or automatic, portrait by default.
- **Firmware updates** over the cable or from the microSD, preserving settings
  (NVS) and user data (microSD) — §7.7.

**Non-goals**

- No web server or remote UI; every feature has a local LVGL UI.
- No full Meshtastic node: a client subset, no MQTT (§9).
- No persistent Remote ID history (aircraft live in RAM).
- No classic Bluetooth — the co-processors are BLE-only.

---

## 2. Hardware targets

All three boards are **ESP32-P4** application hosts built with **ESP-IDF 5.5.5**.
Board specifics come from LILYGO's GPL-3.0
[`lilygo_device_driver`](https://github.com/Xinyuan-LilyGO/lilygo_device_driver),
which centralises pin maps, power sequencing and chip access. Its Kconfig
choice selects the device; since driver 2.3.0 T-Display-P4 has a second-level
choice for the hardware revision (`DEVICE_VERSION_V1` / `_V2`). Measurements of
the real boards are in [HARDWARE.md](HARDWARE.md).

| Function | T-Display-P4 **V1** | T-Display-P4 **V2** | T-Display-P4 **AIR** |
|---|---|---|---|
| Host | ESP32-P4 (dual RISC-V, no radio), 32 MB PSRAM, HW JPEG, PPA | same | same |
| Display (MIPI-DSI) | auto-detected: **HI8561 TFT 540×1168** or **RM69A10 AMOLED 568×1232** | same two | same two |
| Backlight | PT4103 PWM (TFT); none on the AMOLED | SY7200A PWM | SY7200A PWM |
| Co-processor | **ESP32-C6** on SDIO2 (GPIO 14–19); EN/WakeUp via XL9535 | **ESP32-C5**, same SDIO2 pins | **ESP32-C5** (2.4 + 5 GHz) |
| LoRa | **SX1262** or LR2021, shared SPI2 | LR2021 — shared backend built, hardware checks owed | LR2021 on its own SPI — shared backend built, hardware checks owed |
| GNSS | L76K (UART) | L76K (moved pins, PPS) | nRF9151 modem over AT (GPS + QZSS) — built, never run |
| IMU / compass | ICM-20948, or QMI8658 + QMC6309 (autodetected) | BHI260AP + QMC6309 | BHI260AP + QMC6309 |
| Power | LGS4056H charger + **BQ27220** gauge | **AXP517** — not driven | AXP517 — not driven |
| Audio codec | **ES8311** | ES8389 + NS4150 — backend built, hardware checks owed | ES8390 + NS4150 — backend built, hardware checks owed |
| RTC | PCF8563 | P4 internal | RX8130CE — built, hardware checks owed |
| Haptics | AW86224 | AW86224 | AW86224 |
| Camera | OV2710 (MIPI-CSI) via `esp_video` | same | same |
| Ethernet | IP101 (RMII) | Onboard RTL8152B over GL852G USB hub; V2-only backend built, hardware checks owed | — |
| Keys | BOOT | power (GPIO 11), volume (35 / 26) | power (GPIO 11); BOOT/KEY unmapped |
| Keyboard accessory | yes (§2.1) | yes, on V2's pins | — |

**V2 is neither a subset of V1 nor a copy of the AIR**: it takes the AIR's power,
audio and BHI260AP, V1's GNSS, panel choice and keyboard accessory, and the
LR2021 also fitted to one V1 variant. `board.cpp` therefore splits three ways
(`BOARD_IS_BASE` / `BOARD_IS_V2` / `BOARD_IS_AIR`) with `BOARD_HAS_*` macros where
boards overlap; those macros are file-local, and other files re-derive what they
need from the Kconfig target ([HARDWARE §8](HARDWARE.md)).

**The co-processor link is SDIO**, in every mode, carrying the `rid_link`
protocol (COBS + CRC16). The co-processor runs our own firmware
(`coproc/firmware`), not LILYGO's stock esp-hosted image. The P4 drives SDIO2 as
host while SDIO1 runs the microSD. The reasoning is
[COPROCESSOR §2](COPROCESSOR.md).

**V1's SKY13453 switch selects the LoRa antenna** — on-board or the MMCX socket —
and has nothing to do with the co-processor; LoRa and the 2.4 GHz radios never
share a path ([HARDWARE §0](HARDWARE.md)). V2 and AIR have no on-board/MMCX
selector; Settings omits that row and its warning on both.

### 2.1 The keyboard accessory

The LILYGO T-Display-P4 Keyboard is a plug-on accessory for **V1 and V2** (not
the AIR), not a build target. It carries:

- a **TCA8418** key matrix (with a Record key), an XL9555 expander, an SY7200A
  keyboard backlight and three status LEDs;
- the **T-Mix-RF** module: **CC1101** (sub-GHz), **nRF24L01** (2.4 GHz) and
  **ST25R3916** (NFC), on a shared SPI bus.

**Detection is a GPIO and supports hot-plug**: the accessory pulls the TCA8418
interrupt line up and the mainboard pulls it down, so the line reads high only
when something is attached. Apps that need the accessory declare
`needs_keyboard` and are **hidden** from Home — not dimmed — while it is absent:
NFC ([NFC.md](apps/NFC.md)) and Sub-GHz ([SUBGHZ.md](apps/SUBGHZ.md)). Espectro
([ESPECTRO.md](apps/ESPECTRO.md)) declares `present` instead — the accessory or
an LR2021 — and stays when only the LR2021 is there. Sub-GHz and Espectro are not compiled
into AIR. Its NFC app uses the onboard I2C ST25R3916 and does not require a keyboard.

### 2.2 The driver dependency

- **Vendored as git submodules under `libraries/`**, pinned to a `main` commit
  (currently `d25dba8`, with `cpp_bus_driver` `50c072b` — the pair LILYGO
  released together for the AIR's LR2021, ES8390, QMC6309 and panel detection). The driver declares its supporting libraries as local
  sibling paths, and LILYGO have said they will not publish them to the
  registry, so submodules are the supported route. Clone with `--recursive`. All
  GPL-3.0. Local patches live in `tools/patches/`. History and the breaking
  changes of each bump: [HARDWARE §7](HARDWARE.md).
- **ESP-IDF 5.5.x only**: the driver stack does not compile on 6.0.x (the
  `esp_lcd` DPI, `i2s` and `ledc` APIs changed). Re-evaluate when LILYGO ships a
  6.0 port.
- **Panels differ in size** (540×1168 vs 568×1232), so nothing hardcodes a
  resolution: the firmware reads `board_info()->screen_w/h` and the simulator
  boots as either. Brightness is a PWM backlight on the TFT and a DCS command on
  the AMOLED, behind `board_set_brightness()`.
- **The camera** uses `espressif/esp_video`, configured by `CONFIG_CAMERA_*`.

---

## 3. Software stack

```
┌──────────────────────────────────────────────────────────────┐
│  Apps      launcher · settings · maps · compass · camera ·    │
│            meshtastic · remote-id · ble · wifi · nfc · …      │
├──────────────────────────────────────────────────────────────┤
│  OS        os_core (registry, lifecycle, gates, navigation) · │
│            os_ui · os_input · os_notify · os_power · os_svc · │
│            os_i18n · os_storage · os_store · os_update · …    │
├──────────────────────────────────────────────────────────────┤
│  Services  svc_scan · svc_mesh · svc_gnss · svc_net ·         │
│            svc_tiles · svc_alarms · svc_calendar · …          │
├──────────────────────────────────────────────────────────────┤
│  UI        LVGL 9.6, hand-rolled port (MIPI-DSI, PPA, touch)  │
├──────────────────────────────────────────────────────────────┤
│  Board     components/board over lilygo_device_driver         │
├──────────────────────────────────────────────────────────────┤
│  Platform  ESP-IDF 5.5 (FreeRTOS, NVS, mbedTLS, esp_video)    │
└──────────────────────────────────────────────────────────────┘
```

- **UI.** LVGL 9.6 on a hand-rolled port following LILYGO's reference: a partial
  render buffer in PSRAM, flush through the driver's
  `SendColorStreamCoordinate`, flush-ready from
  `esp_lcd_dpi_panel_register_event_callbacks()` on the DSI panel handle.
- **Board layer.** `components/board` wraps the driver singleton behind a plain C
  API (`board_*()`), so nothing above it knows a pin. This is where the three
  boards diverge.
- **Services** are FreeRTOS tasks that own a radio or a data store and run
  whether or not their app is open; apps are views onto them.
- **Threading rule.** LVGL is single-threaded. Services never call LVGL; apps
  poll service state from LVGL timers, and notifications go through
  `os_notify`. Nothing blocks the LVGL task — no sleeps, no blocking I/O, and no
  logging on it while a host holds the USB-serial console (the console switches
  to blocking writes and freezes the UI).

### 3.1 Memory

- **PSRAM bandwidth, not size, is the binding constraint**: DSI scan-out
  (~84 MB/s on the AMOLED at 60 fps), LVGL rendering, PPA rotation and camera
  frames all hit it at once.
- **Internal RAM is the scarce resource.** Large static buffers go to PSRAM
  (`EXT_RAM_BSS_ATTR`, and cold tables through `main/aether_extram.lf`); a few
  tens of KB of internal `.bss` starves the boot-time DMA-pool reservation.
  `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0`, because LVGL's small allocations
  otherwise exhaust the DMA-capable heap ([ENGINEERING-NOTES §1](ENGINEERING-NOTES.md)).
- ESP-IDF's `xTaskCreate` takes its stack size in **bytes**.

---

## 4. Component tree

```
aether/
├── main/                  app_main: board, OS boot, app registration; image descriptor
├── components/
│   ├── board/             board HAL over lilygo_device_driver (+ board_nfc, board_subghz, board_nrf_scan)
│   ├── os_*/              the shell and OS services (os_core, os_ui, os_input, os_notify,
│   │                      os_power, os_svc, os_i18n, os_storage, os_store, os_update, os_modal, …)
│   ├── svc_*/             background services (svc_scan, svc_mesh, svc_gnss, svc_net,
│   │                      svc_tiles, svc_alarms, svc_calendar, svc_trackers, svc_motion, …)
│   ├── app_*/             the apps (26 plus the launcher)
│   ├── image_decode/      shared background PNG/file decoding and PPA fitting (IMAGE-DECODE.md)
│   ├── meshtastic/        protocol stack: header, crypto, protobuf subset, router, NodeDB (§9)
│   ├── rid_link/          the co-processor link protocol, shared with coproc/firmware
│   ├── odid/              vendored libopendroneid + container unwrappers
│   ├── rid_table/ scan_table/ scan_metrics/ ble_adv/ vendor_db/   scanner data and maths
│   ├── codes/ vcard/ ical/ dirfmt/ …   pure-C libraries, host-tested
│   ├── flipper_core/ flipper_nfc/ flipper_subghz/   the Flipper Zero ports' ESP-IDF seam
│   └── fw_image/          firmware image identification for updates
├── libraries/             vendored: LILYGO driver + its libraries, Flipper NFC and sub-GHz trees
├── coproc/firmware/       the co-processor firmware: one tree, C6 or C5
├── sim/                   the SDL simulator
├── test/host/             host unit tests
├── tools/                 build driver, web flasher, vendoring scripts, generators
└── docs/
```

Pure logic lives in components with no LVGL and no hardware (`codes`,
`calc_engine`, `cal_dates`, `scan_metrics`, `mesh_*`, `fw_image`, …) precisely so
it can be host-tested.

---

## 5. App framework

Every app is a component that registers one static `os_app_t` descriptor
(`components/os_core/include/os_core.h`). The shell owns the screen: it creates
the app's root, drives `on_create` / `on_destroy` / `on_resume`, and owns Back
and the navigation stack (`os_view_push/pop`). **How to write one** — strings,
fonts, gates, lifecycle and the traps behind each rule — is
[BUILT-IN-APPS.md](BUILT-IN-APPS.md); how it must be laid out is
[Design](design/README.md).

**Gates.** Availability is decided at three levels:

| Level | Mechanism | Example |
|---|---|---|
| Compile time | Kconfig target in `main/app_main.c` | The accessory's apps are not built for the AIR |
| Hidden | `needs_keyboard`, or `present` for hardware of several shapes | NFC and Sub-GHz disappear without the accessory; Espectro without both the accessory and an LR2021 |
| Dimmed, refuses to open | `needs_sd`, `needs_gps`, `needs_internet`, `needs_radio` (any one of a mask) | Files with no card; Network with no IP connection; Remote ID with its radio off |
| Opens, offers | `wants_gps` | Maps works without a fix and offers to switch GNSS on |

A dimmed tile explains itself when tapped, and an app is sent Home if its gate
goes off underneath it.

**Services and their switches.** Radio services are started and stopped by
`os_core` from the preferences in `os_svc`, not by whichever app happens to be
open (§8.1). Home order is stored by app id, so a firmware that adds an app
never scrambles an arrangement.

---

## 6. Notifications

`os_notify` is the only path to user alerts. A post names its app; the shade
groups entries per app, a banner shows the body, and tapping opens the app (or
a specific place in it, through an opaque reference the app gets back).
Per-app mute in Settings silences banner and sound but keeps the entry. Sound
and vibration follow the ringer mode (sound + vibration, sound, vibration,
silent), and a notification tone never takes the audio codec from a playing
track. A ring does — see below. A paused player holds nothing: its PCM writer
parks until the codec is reopened for it.
A notification that interrupts (not a muted app, not a quiet update) turns the
screen on, as a phone does; with a lock set, it lands on the lock screen.

V2/AIR also pulse the front LED for 150 ms every 3 s when an interrupting
notification arrives while locked or with the screen off. Automatic screen
wake keeps the reminder; a real unlock acknowledges the existing notices
without consuming their cards or changing message unread state. Relocking
does not replay acknowledged notices. New messages can re-arm a retained
conversation card; muted apps and quiet reconciliation cannot. Removing the
last pending notice or muting its app clears the LED. Silent ringer mode still
allows this visual indication.

`os_front_led` publishes state through an atomic flag and a semaphore. Its
priority-2 worker owns the timed I2C writes, retries failures after 1 s, and
writes only on changes. V2/AIR link wrappers serialize the XL9535's complete
read/modify/write operations across all driver callers; the shutdown path
quiesces the output before releasing the expander. V1 compiles out the worker,
notification flags, hooks, board adapter and wrappers. Physical LED polarity,
visibility and current remain hardware checks.

V1 exclusion measured with ESP-IDF 5.5.5: before and after the
LED change, `aether.bin` is **5,399,200 bytes (0-byte delta)**. The comparison
uses a frozen source/dependency copy, the same V1 configuration and the same
embedded C6 image. Every allocated ELF section retains its size, including
flash text (2,585,184), flash rodata (2,603,144), both internal BSS sections
(28,824 / 49,504) and PSRAM BSS (1,711,016 bytes). Neither LED symbols nor
expander wrappers appear in the V1 image. This is a size comparison, not a
binary identity claim: build metadata and source-line diagnostics can change.

**Ringing is not a notification.** A finished timer and an alarm going off take
the whole screen until answered, and `os_ring` is the one owner of that: the
full-screen takeover on `lv_layer_top()` (kept in front of the lock screen), the
tone through Silent, the buzz, the wake hold that keeps the screen lit, and
stopping the player first — the tone opens the codec only once the player has
closed it (bounded at 3 s), since opening it any earlier is opening it for the
player to close under the ring. `svc_alarms` and `svc_timer` keep their own
clocks (wall and monotonic, on purpose) and only raise and clear. When both ring
the alarm takes the screen, the timer waits behind it in a chip, and it rings
again when it comes back to the front. Raise and clear take no UI lock, so the
timer's priority-5 task can ring; everything else runs in a 200 ms `lv_timer`.
The shade gets a quiet entry for each ring.

---

## 7. Cross-cutting subsystems

### 7.1 Settings

Settings is one app with sectioned screens; preferences persist in **NVS** and
are owned by the component they configure (`os_power`, `os_svc`, `os_time`,
`svc_mesh`, …), not by a central model. Meshtastic's configuration is a text file
in `/store/mesh.cfg`.

### 7.2 Internationalisation

`os_i18n` owns only the current language. **Each app keeps its own string
table**, generated from JSON in six languages. Changing the language persists it
and restarts, by design: there is no live re-translation. The UI font is Roboto
(Latin-1 and extended) with colour emoji bound through `lv_imgfont`; CJK and
Cyrillic would need per-language fonts on the card and are not planned.

### 7.3 Power

`os_power` owns brightness, the auto-off timeout, wake locks and the battery
screen (the BQ27220 on V1). The DPI panel holds a max-CPU power-management lock
while it exists, so light sleep only helps once screen-off tears the panel down.
Restart on V2 and the AIR is a power cycle (3V3 cut, timed deep sleep); on V1 it
is `esp_restart()`, and an image pending OTA verification always restarts
normally so rollback is not bypassed.

### 7.4 Storage

Two stores, deliberately separate:

- **`/sdcard`** — user files. The shared layout is defined in `os_storage.h`
  (`maps/`, `DCIM/`, `recordings/`, `notes/`, `Music/`, `Meshtastic/`); feature
  apps keep their own folders (`nfc/`, `subghz/`, `update/`). `DCIM` and `Music`
  are capitalised because a camera or player expects them. `os_storage_ensure()` creates paths;
  `os_storage_dir_bytes()` tells Settings where the space went.
  Exports (Contacts, Calendar) go to the card root through
  `os_storage_export_file()`: dated names, never over an earlier file, written
  via a temporary file and a rename.
  **A file that is replaced goes through `os_save.h`**: FAT's rename refuses an
  existing target, so the old file steps aside as `<f>.bak` until the new one has
  its name, and a reader calls `os_save_recover()` first. Never `fopen(path, "w")`
  over something worth keeping, nor `remove()` before a `rename()`.
- **`/store`** — the internal LittleFS partition (`os_store`), for what must
  survive a missing card: contacts, the calendar, alarms, Meshtastic
  configuration. Writes go to a temporary file and are renamed atomically.
- **Vendor tables** are large, optional and refreshable, so they live on the
  card, in `/sdcard/vendors`; without a card the scanners show addresses.

FAT rejects `:` in filenames, which only shows up on hardware.

### 7.5 Input

One input method: `os_input` binds any textarea to the shared on-screen keyboard
(per-language layouts, accent popovers, numeric and multiline modes) **and** to
the physical keyboard accessory, which types into the same focused field. The
focus group is the single truth about focus. Which keyboards are allowed is a
setting (on-screen / physical / both). Attaching the accessory holds landscape
through a rotation override, which unplugging releases.

### 7.6 Rotation

`os_ui` owns rotation: fixed (0/90/180/270) or automatic from the accelerometer,
portrait by default, with touch transformed to match. The keyboard's landscape
override is an override, not a change to the stored setting. Every screen must
work in both orientations; apps rebuild on `LV_EVENT_SIZE_CHANGED` where their
layout differs.

### 7.7 Firmware update

- **Partitions** (`partitions.csv`, 16 MB): 128 KB NVS, `otadata`, **two 7.75 MiB
  OTA slots**, and a 320 KiB LittleFS `storage`. Reflashing an app leaves NVS and
  the microSD untouched; only the factory reset clears settings. Installing a
  different partition layout requires a cable flash and a backup/restore of
  LittleFS data.
- **Over the cable**: `npm run build` and the web flasher
  ([BUILD-AND-FLASH.md](BUILD-AND-FLASH.md)).
- **From the card**: the Updates app writes the inactive slot with rollback
  enabled; the new image confirms itself once the shell is up
  ([UPDATES.md](apps/UPDATES.md)). The bootloader changes only over the cable.
- **The co-processor** is updated by the P4 over the link: the P4 image carries
  it and pushes it at boot when the hashes differ ([COPROCESSOR §4](COPROCESSOR.md)).

### 7.8 Stored secrets are not encrypted

Wi-Fi passwords, Meshtastic channel and private keys, and the lock PIN are
stored unencrypted, by decision: every real key scheme burns eFuses, and people
must be able to put other firmware on their board. Anyone who can read the
flash can read them.

---

## 8. Remote ID and the co-processor

The co-processor (`coproc/firmware`) captures on 2.4 GHz (and 5 GHz on the C5):
BLE extended scanning (legacy and Coded PHY) and Wi-Fi promiscuous capture of
Beacons and NAN action frames. It forwards raw BLE advertisements and extracted
Wi-Fi ODID containers over `rid_link`, deduplicated and rate-limited.

On the P4, **`svc_scan`** is the single consumer of the link and fans out to
three tables: aircraft (`rid_table`, decoded once with `odid`), Bluetooth devices
and Wi-Fi networks (`scan_table`). `app_traffic`, `app_ble`, `app_wifi`, Maps
and Settings' network list all read those tables; a new aircraft raises a
notification through `os_notify`. The design is [COPROCESSOR.md](COPROCESSOR.md),
[SCANNERS.md](SCANNERS.md) and [TRAFFIC.md](apps/TRAFFIC.md) §7.

### 8.1 Radio modes

The co-processor runs **one firmware** and is told its mode over the link at
boot and whenever a toggle changes — no strapping pin, no stored state, no
reboot. The user's toggles map to modes like this:

| Toggles | The co-processor does |
|---|---|
| Remote ID | both sniffers, taking turns (6 s BLE / 4 s Wi-Fi); not associable |
| Wi-Fi | a station, associable |
| Bluetooth | a BLE observer |
| Wi-Fi + Bluetooth | a station and an observer, sharing the antenna through the coexistence scheduler |
| airplane mode, or nothing on | the rail is off, except while an I/Q session or a 2.4 GHz sweep runs |

**The one exclusion is the Wi-Fi MAC**: a survey hops channels and an
association holds one, so Remote ID and the Wi-Fi station exclude each other.
`os_radio_set()` enforces it. Meshtastic (its own chip), GNSS (a receiver) and
Ethernet (the P4's own MAC) exclude nothing; airplane mode leaves GNSS and
Ethernet on. The full model and its reasoning:
[COPROCESSOR §14](COPROCESSOR.md).

---

## 9. Meshtastic client (`svc_mesh`)

A **client subset** reimplemented in C over mbedTLS, with a hand-written
protobuf codec pinned field by field to Meshtastic v2.7.26. The device is always
**CLIENT_MUTE**: it never relays. Reasoning and every decision:
[MESHTASTIC.md](apps/MESHTASTIC.md).

1. **PHY** — the `mesh_phy` seam. `mesh_phy_board.c` sits on `board_lora_*()`,
   which drives V1's SX1262 or the LR2021 fitted to V1/V2 through Semtech's
   drivers. V2 and the AIR share the LR2021 backend.
   `mesh_phy_fake.c` serves host tests and the simulator.
   TX follows the radio and frequency limits; the regional airtime budget is
   enforced, and EU_866 is receive-only.
2. **Config** — `/store/mesh.cfg`. EU_433, EU_868, EU_866, EU_N_868 and
   LR2021-only LORA_24, with standard modem presets and named community
   profiles. Presets are filtered by region and radio; the frequency slot is
   derived as upstream does.
3. **Packet and crypto** — 16-byte header, channel hash, AES-CTR with the
   expanded PSK for channels; PKC (X25519 + AES-CCM) for direct messages.
4. **Decode** — `Data`, `User`, `Position`, `Routing`, `DeviceMetrics`,
   `RouteDiscovery`, `Waypoint`.
5. **Router** — `(from, id)` deduplication; acknowledges `want_ack` addressed to
   us and answers NodeInfo and traceroute requests.
6. **NodeDB and messages** — up to 2,048 nodes in PSRAM, persisted under
   `/sdcard/Meshtastic/` by write-and-rename.

`svc_mesh` is one task below LVGL's priority that owns the radio lifecycle, the
transmit queue, DM retries, traceroute, position and telemetry timers, and
notifications. `app_meshtastic` is the UI; Maps draws the node and waypoint
layers.

---

## 10. Apps

What each app is and the limits it states on screen: [apps/README.md](apps/README.md). By
target:

| | V1 | V2 | AIR |
|---|---|---|---|
| Shell, Settings, Updates, productivity apps, Camera, Gallery, Music, Recorder, Files, Maps, GPS Info, Compass, Level | ✅ | ✅ | ✅ |
| Remote ID, Bluetooth, Wi-Fi, Network | ✅ | ✅ | ✅ |
| Meshtastic | ✅ | LR2021 backend built; no hardware check | no LoRa backend |
| NFC, Sub-GHz | with the accessory | with the accessory | — |
| Espectro | with the accessory, or on the LR2021 SKU | with the accessory or its LR2021 (no board yet) | — |

---

## 11. Build and multi-target

- `npm run build` clean-builds every image into `dist/`; per-target scripts and
  the incremental `idf.py` invocation are in
  [BUILD-AND-FLASH.md](BUILD-AND-FLASH.md) and `AGENTS.md`. **Per-variant flags
  are mandatory** (`-B build_<target>`, `SDKCONFIG`, `SDKCONFIG_DEFAULTS`): a V2
  build that loses its defaults silently produces a V1 binary.
- **Board selection** comes from the driver's Kconfig choice, pinned per target
  in `sdkconfig.defaults.<target>`.
- **The co-processor firmware is one tree built for two chips.** The chip is a
  build target (`esp32c6` / `esp32c5`), not a fork; the band list is data and the
  scan loop iterates it, so a `#if` around the channel table is the whole
  difference. The P4 does not assume which chip it talks to: the chip and band
  arrive in `rid_link`'s status message, because one P4 image serves boards with
  either.
- **Every P4 image carries its co-processor image** and an `aether_fw_desc_t`
  descriptor (board and carried co-processor) that identifies it for updates.

---

## 12. Testing

- **Host unit tests** (`test/host/`, `test/host/run.sh`): every pure-C component
  — the link framing, ODID, the scanner tables and maths, the Meshtastic stack
  (including captured over-the-air packets), codes, vCard, iCalendar, the
  calculator, firmware images, the motion fusion and calibration, and more.
- **Simulator** (`sim/`, [sim/README.md](../sim/README.md)): the whole UI on SDL,
  with scripted suites per app and the `--smoke`, `--audit-fonts` and
  `--audit-touch` sweeps.
- **Hardware**: what has been tried on each board is in [SUPPORT.md](SUPPORT.md);
  what was measured is in [HARDWARE.md](HARDWARE.md).

---

## 13. Open questions

1. **AMOLED sleep versus blank** — whether panel sleep saves meaningfully more
   than blanking ([HARDWARE §3](HARDWARE.md)).
2. **Airplane mode against the rail** — the co-processor actually unpowered, and
   the link recovering ([HARDWARE §2](HARDWARE.md)).
3. **V2 and AIR LR2021 hardware checks; PMIC and audio on both**
   — AXP517, ES8389 (V2), ES8390 (AIR).
4. **V2 and AIR axes** for the IMU and magnetometer (LILYGO's table, unmeasured).

Answered, and recorded in the documents that ask them: the SDIO link beside the
microSD (yes), the SDIO→UART re-mux (not needed), the SKY13453 routing (LoRa antenna
only), mode switching without a reboot (yes), keyboard detection (GPIO,
hot-plug), and the brightness path per panel (PWM on the TFT, DCS on the AMOLED).
