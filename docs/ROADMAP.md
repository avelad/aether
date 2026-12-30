# Aether — Roadmap and status

This file is the single source of truth for what is finished and what is not.
If another document disagrees with it, the other document is stale.

It records **status only**. The reasoning behind each decision lives in the
topic documents linked from each section and in
[ENGINEERING-NOTES.md](ENGINEERING-NOTES.md); how the system is built is
[ARCHITECTURE.md](ARCHITECTURE.md); what each app does and cannot do is
[apps/README.md](apps/README.md).

### How to read the status markers

| Marker | Meaning |
|---|---|
| ✅ | **Verified on hardware** (T-Display-P4 V1), or fully verifiable off-device and verified there |
| 🟢 | **Built**; host tests and/or simulator pass; the hardware check is owed |
| 🟡 | **Partial**: in use, with named items outstanding |
| 🔴 | **Not done** and owed |
| ⛔ | **Blocked** on hardware this project does not have |
| — | Decided against; see [Out of scope](#out-of-scope-decided) |

"Verified" names what was checked and against what. A build that compiles, or a
simulator run, is never recorded as hardware verification.

---

## Summary

- **The V1 board is the daily test platform** and runs every image. The shell,
  the core apps, the co-processor link, Remote ID, Wi-Fi, NFC, Sub-GHz, the
  spectrum analyser, the Walkie Talkie and the keyboard accessory are exercised
  on it. Meshtastic interoperates with a stock T-Deck (firmware 2.7.26) on
  SFNarrow, on both of V1's LoRa radios; our position broadcast reaches another
  Aether and is shown correctly by a stock receiver.
- **Every assumption that could have invalidated the architecture is answered**
  (Phase 7.2): the SDIO link coexists with the microSD, the co-processor switches
  modes without a reboot, and the SKY13453 antenna switch concerns only LoRa.
- **V2 and AIR build but have never run.** Neither board has been officially
  released by LILYGO yet, and no board of either is available. Both use V1's
  LR2021 backend (Meshtastic, ADS-B, Sub-GHz, the Espectro LR2021 bands); AXP517
  battery reporting and charging are built on both, with PD/PPS negotiation on
  V2; the AIR's onboard NFC, nRF9151 GNSS, infrared, haptics and power key are
  built, as is ES8389 (V2) / ES8390 (AIR) audio. The AIR's cellular side is
  not integrated.
- **The largest open debts:** the rest of the power budget and a longer soak
  run on V1.

---

## Targets

| Target | Build | Hardware | Image (app slot 7.75 MiB) | Notes |
|---|---|---|---|---|
| **T-Display-P4 V1** (`t_display_p4`) | ✅ | ✅ in daily use | 6.59 MiB · 15 % free | Test unit: ESP32-P4 rev v1.0 (pre-production), RM69A10 AMOLED 568×1232, SX1262, keyboard accessory. A second V1 (HI8561 TFT + LR2021) runs Aether, and its LR2021 talks to a stock T-Deck on 868 MHz both ways ([HARDWARE §5d](HARDWARE.md#5d-the-v2-board)). The QMI8658 + QMC6309 IMU variant is unchecked |
| **T-Display-P4 V2** (`t_display_p4_v2`), not yet officially released | ✅ | ⛔ no board | 6.81 MiB · 12 % free | P4 v1.0–v1.99 build (includes v1.3; LILYGO OTA range v0.0–v1.99), C5, LR2021, AXP517, ES8389, BHI260AP + QMC6309; panel choice and keyboard accessory. See Phase 9 |
| **T-Display-P4 AIR** (`t_display_p4_air`), not yet officially released | ✅ | ⛔ no board | 7.24 MiB · 6.6 % free | P4 v3.1–v3.99 per LILYGO's OTA target, explicitly selected in the build; C5, HI8561 TFT or RM69A10 AMOLED, LR2021, AXP517, ES8390, BHI260AP + QMC6309, onboard NFC and nRF9151. NFC without a keyboard gate; Sub-GHz, Espectro and ADS-B on the LR2021. See Phase 8 |
| **Co-processor ESP32-C6** (`coproc_c6`) | ✅ | ✅ on V1 | 985 KB · slot 1.875 MB | Version in `coproc/firmware/version.txt`, set by release-please ([RELEASES.md](RELEASES.md)); pushed by the P4 at boot when its version differs |
| **Co-processor ESP32-C5** (`coproc_c5`) | ✅ | ⛔ no board | 1.03 MB · slot 1.875 MB | Same tree, dual-band channel plan |

Toolchain: **ESP-IDF 5.5.5**, **LVGL 9.6** (no deprecated API in use), LILYGO
`lilygo_device_driver` **`d25dba8`** with `cpp_bus_driver` `50c072b` (the pair
LILYGO released together for the AIR's LR2021).

---

## Status at a glance

| Phase | State | Outstanding |
|---|---|---|
| [0 · Platform, build and bring-up](#phase-0--platform-build-and-bring-up) | ✅ | V2/AIR power-key hardware checks and boot time |
| [1 · OS shell](#phase-1--os-shell) | ✅ | AMOLED sleep vs. blank measurement |
| [2 · Core apps](#phase-2--core-apps) | 🟡 | Compass on the other IMU variants |
| [3 · GNSS and offline maps](#phase-3--gnss-and-offline-maps) | ✅ | Remote ID track polyline from a real aircraft |
| [4 · Online maps](#phase-4--online-maps) | ✅ | — |
| [5 · Co-processor, Remote ID, Wi-Fi, Bluetooth](#phase-5--co-processor-remote-id-wi-fi-and-bluetooth) | 🟡 | Tracker alert from a tag separated from its owner |
| [6 · Meshtastic](#phase-6--meshtastic) | 🟡 measurements and soak | V2's and the AIR's LR2021 on air; RF power measurements; IRQ servicing and packet-loss soak |
| [7 · Integration, field test and soak](#phase-7--integration-field-test-and-soak) | 🟡 | Soak run; the rest of the power budget |
| [8 · T-Display-P4 AIR](#phase-8--t-display-p4-air) | ⛔ | No board; battery/charging, LoRa, NFC, nRF9151 GNSS, infrared and audio hardware checks owed; cellular integration pending |
| [9 · T-Display-P4 V2](#phase-9--t-display-p4-v2) | ⛔ | No board; battery/charging/PD, LR2021 and audio hardware checks owed; Type-C OTG to integrate |
| [K · Keyboard-accessory and LR2021 radios](#k--keyboard-accessory-radios) | 🟡 | NFC emulation and verified restores on hardware |
| [C · Codes, Contacts, Calendar](#c--codes-contacts-and-calendar) | ✅ on V1 | — |
| [U · Firmware updates](#u--firmware-updates) | ✅ on V1 | Card update and rollback on V2/AIR; update from the Internet on hardware |
| [E · External apps](#e--external-apps) | 🟡 | Loader, signed packages, SDK and Walkie as an external app on V1; release key, the serial file service and web store; app data on the card and 2048 in the simulator; the first published app for the Pages catalogue |

---

## Phase 0 — Platform, build and bring-up

**State: ✅** · Detail: [HARDWARE.md](HARDWARE.md), [BUILD-AND-FLASH.md](BUILD-AND-FLASH.md), [sim/README.md](../sim/README.md)

| Item | State | Notes |
|---|---|---|
| Board bring-up (V1) | ✅ | Display, touch, microSD (4-bit), fuel gauge, Ethernet, camera, codec, IMU, GNSS, SX1262/LR2021, keyboard accessory |
| Multi-target build | ✅ | `npm run build` clean-builds V1, V2, AIR, C6 and C5 into `dist/`, including the microSD update files |
| Web flasher | ✅ | `npm run web`, System › Advanced; several devices at once; card update files; verified P4 flash backup; V1 UART profile at 921600 (BUILD-AND-FLASH §2.7) |
| Documentation site | ✅ | `npm run web` locally, GitHub Pages from `main`, with a check of links and of the code in the guides |
| Partition table | ✅ | Two 7.5 MiB OTA slots, 128 KB NVS, 832 KiB LittleFS `storage` (vendor tables on the card). Rollback enabled |
| LILYGO driver | ✅ | Vendored as submodules at `d25dba8`; local patches in `tools/patches/` ([HARDWARE §7](HARDWARE.md#7-the-lilygo-driver-as-vendored)) |
| Boot time (V1) | ✅ | Driver init 1.43 s, `app_main()` returns at 4.5 s (HARDWARE §0) |
| Host unit tests | ✅ | 49 suites in `test/host/` (`test/host/run.sh`) |
| Simulator | ✅ | Full UI on SDL; `--smoke`, `--audit-fonts`, `--audit-touch` and per-app scripted suites ([sim/README.md](../sim/README.md)) |

**Open**

- **Boot time on V2 and the AIR.** Both run `Init(kSync)`; unmeasured.
- **V1 has no power button.** `OS_POWER_BUTTON_GPIO` is −1 there; the Power tile
  opens the power menu.
- **V2/AIR power button hardware checks.** Both use GPIO 11, active-low; short
  press toggles the screen and long press opens the power menu. The state machine
  is host-tested.
- Power-off charging screen (LILYGO's `InitMinimal()` path) — not designed.

---

## Phase 1 — OS shell

**State: ✅** · Detail: [ARCHITECTURE.md](ARCHITECTURE.md), [SHELL.md](SHELL.md), [BUILT-IN-APPS.md](BUILT-IN-APPS.md)

| Item | State | Notes |
|---|---|---|
| App framework (`os_core`) | ✅ | Registry, lifecycle, navigation stack with Back/Home controls (no global back gesture), gates (`needs_*`, `wants_*`, `needs_keyboard`, `present`) |
| Shell layout ([SHELL.md](SHELL.md)) | ✅ | 48 px status bar with title, 96 px navigation bar in portrait, 96 px rail in landscape, rounded-corner safe area; V1 TFT camera hole handled |
| Shared components | ✅ | `os_modal` (every modal; enforced by a grep gate), `os_empty`, `os_list` (virtualised rows), `os_swipe`, `os_busy`, `os_item` (rows), `os_field`, `os_dropdown`, `os_slider`, `os_notice`, `os_copy`; the whole list is [COMPONENTS](components/README.md) |
| Home | ✅ | Grid sized per orientation (four columns portrait, eight landscape), paged when it overflows, drag to rearrange (order stored by app id), status-bar date |
| Notifications | ✅ | Shade, banners with body, per-app mute, aggregated per-app cards, sound and vibration by ringer mode (four modes) |
| Control centre | 🟢 | Round quick-control buttons; Settings editor for persistent visibility, drag/tap order, optional brightness/volume/media blocks and reset; default order starts with Sound, all controls selected except Screenshot, with microSD gate; host simulator coverage, physical-board interaction check owed |
| Chip owners | ✅ | Status bar shows who holds each radio chip (LR2021, CC1101, nRF24, NFC), teal receiving, red transmitting; the app on screen takes the LR2021 before air traffic, which takes it before Meshtastic, with one pause notification. Simulator-checked; on-device yield timing not measured |
| Lock screen | ✅ | Information screen first; swipe unlocks or opens a separate 6-digit PIN keypad; private notifications; touch/accessory entry; sleep cancels attempts and wake returns to information |
| Power and screen (`os_power`) | ✅ | Auto-off, wake locks, brightness; battery screen with live draw, voltage, temperature and health; charging vs. plugged-in vs. battery switched off |
| Input | ✅ | On-screen keyboard with six per-language layouts and accent popovers; field-specific sentence capitalization on touch and accessory keyboards; numeric keypad; multiline; keyboard viewport and covered-view isolation; clipboard; colour emoji OS-wide (three picker pages) |
| Keyboard accessory — input | ✅ | Detection by GPIO with hot-plug, key matrix into the focused field, Tab/Backspace/arrows with repeat, arrows move a ring between controls outside a field (checked by hand on V1 across the apps), logo key → Home, mic key → Recorder, rotation override, backlight, three status LEDs |
| Rotation | ✅ | Auto and fixed angles; touch transformed; keyboard override restores the user's choice on unplug |
| i18n | ✅ | Six languages (ES, EN, FR, DE, IT, PT); per-app catalogues; `--audit-fonts` checks every label |
| Settings | ✅ | Sectioned home; responsive detail layouts across all subsections and nested network/database pages; local expiring success feedback, explicit language restart and provider/name saves; display, date/time, battery, network, sensors, storage, notifications, keyboard, lock, about and factory reset; six-language simulator coverage on both panels/orientations |
| First-boot setup | ✅ | Responsive language/name/time/zone/PIN wizard, conditional microSD guidance, compass calibration, explicit final commit and restart recovery |

**Open**

- Whether `SetScreenSleep()` saves meaningfully more than blanking on the AMOLED
  (HARDWARE §3).
- Keyboard detach detection while a key is pending (the detect line doubles as
  the TCA8418 interrupt).

---

## Phase 2 — Core apps

**State: 🟡** · Detail: [apps/README.md](apps/README.md)

| App | State | Notes |
|---|---|---|
| Camera | ✅ | CSI preview through the PPA at the applied rotation, hardware JPEG capture at 1280×720, QR scanning of the preview. ~10 fps with no full-frame CPU copy; 80 open/close cycles and two 5-minute soaks on V1, no panic or watchdog. **Open:** 180°/270° with the keyboard fitted unchecked |
| Gallery | ✅ | Folder mosaic, swipe viewer, file info and confirmed delete; QR action only for a detected code. Off-UI decode/fit/scan workers; maximum UI pass ~118 ms on V1 ([GALLERY](apps/GALLERY.md)) |
| Music | ✅ | WAV/MP3, ID3, per-song artwork, full-screen player, shared control-centre/lock card; maximum UI pass ~105 ms opening a cold folder on V1 ([MUSIC](apps/MUSIC.md)) |
| Recorder | ✅ on V1 | 16 kHz WAV with live levels; capture and playback checked by ear; the codec's settling is dropped so takes start at room level |
| [Files](apps/FILES.md) | ✅ on V1 | Card folders, search, sort, async rename/copy/move/new-folder and confirmed batch delete, previews and handoffs; operation on a real microSD checked by the user. Host/simulator checks cover known-byte operations and 5,000 entries |
| Notes | ✅ | Search; import from codes |
| Calculator | ✅ | Basic and scientific, four layouts; `calc_engine` host-tested |
| Stopwatch · Timer · Alarms | ✅ Alarms on V1 | On V1, with the app closed: alarms fire on the minute over a playing track and over a paused one; the ringing screen (`os_ring`) wakes the screen, rings through Silent, and orders alarm before timer; Snooze, Dismiss and Repeat. The adaptive layouts are checked in the simulator in both orientations and six languages. **Owed on hardware:** the current layouts by touch |
| Compass | 🟡 | LILYGO's fusion and calibration (`svc_motion`, 50 Hz). V1 (ICM-20948), flat against a phone: north 0–3°, east 88–91°; the display-rotation correction checked. **Owed:** V1 QMI8658 variant, V2/AIR axes |
| Level | ✅ on V1 | Fused gravity projected onto the screen by the applied rotation; checked against real gravity in both orientations |

---

## Phase 3 — GNSS and offline maps

**State: ✅** · Detail: [HARDWARE.md §0](HARDWARE.md), [apps/README.md](apps/README.md)

The L76K path applies to V1 and V2; hardware verification is on V1. The AIR's
GNSS is its nRF9151 modem, driven through AT commands and feeding the same
parser; built, never run (Phase 8).

| Item | State | Notes |
|---|---|---|
| GNSS service (`svc_gnss`) and parser | ✅ | L76K over the driver; RMC/GGA/GSA/GSV; host-tested. The constellation is a board strap, not a setting |
| GPS Info app | ✅ | Sky, Signal and Status views |
| System time from GNSS | ✅ | Alongside SNTP |
| Offline map | ✅ | `{z}/{x}/{y}` JPEG/PNG tiles read and decoded on the shared background worker (hardware codec for baseline JPEG), visible-tile-protected LRU, viewport cancellation, OSM attribution |
| Map layers | ✅ | Own position, Meshtastic nodes and waypoints, and one Air traffic layer: Remote ID, ADS-B, ADS-L and FANET aircraft |
| Distance scale | ✅ | Discreet bottom-right metric and imperial rulers, local Mercator resolution; known-answer host vectors and both simulator panels/orientations |
| Pinch to zoom | ✅ | Continuous: PPA-composed scaled view off the UI task, level change past 1.66x/0.78x with hysteresis and parent fallback; the place under the fingers stays put. Simulator on both panels; on-device frame time and V1 HI8561/GT9895 feel owed |

**Open**

- The Remote ID track polyline with two distinct positions from a real aircraft
  (the marker and heading are verified).
- Time to fix with a known-good GNSS antenna on V1 (the test unit's antenna path
  is ~10 dB short; HARDWARE §0).

---

## Phase 4 — Online maps

**State: ✅**

`svc_tiles` downloads missing tiles into the card cache: Wadamesh JPEG tiles by
default, custom URL templates with an optional API key, a rate-limited queue that
serves the visible tile first, and cache management in Settings › Maps. An
optional extended area adds two tile rows around each visible edge at the same
zoom, behind visible requests, with a 128-job queue. Works over Ethernet or
Wi-Fi; cached tiles render offline. PNG downloads are refused (no hardware
decoder).

---

## Phase 5 — Co-processor, Remote ID, Wi-Fi and Bluetooth

**State: 🟡** · Detail: [COPROCESSOR](COPROCESSOR.md), [TRAFFIC.md](apps/TRAFFIC.md), [WIFI.md](WIFI.md), [coproc/README.md](../coproc/README.md)

| Item | State | Notes |
|---|---|---|
| Co-processor firmware | ✅ | One tree for C6 and C5: link, OTA receiver, mode negotiation, BLE observer, Wi-Fi capture |
| P4 ↔ co-processor link | ✅ | COBS + CRC16 over SDIO, both ways, beside the microSD. 1,536-byte frames: 700 KB/s down, 898 KB/s up |
| Co-processor self-update | ✅ | P4 compares versions at boot and pushes over the link (965 KB in 1.9 s), under the `os_busy` curtain |
| Factory C6 detection (V1) | ✅ | A C6 on LILYGO's ESP-AT is recognised by its stage register, alerted at every boot, its apps dimmed and its rail cut ([UPDATES §1.1](apps/UPDATES.md)) |
| Mode negotiation | ✅ | Radio state set at runtime; no reboot and no strapping pin |
| Shared 2.4 GHz front end | ✅ | BLE and Wi-Fi capture take turns (6 s / 4 s), only for the ears the P4 wants; 19–20 networks and 43 BLE devices alive with an aircraft tracked |
| Remote ID (`app_traffic`, `rid_table`, `odid`) | ✅ | **Verified on V1 against a transmitter cycling BT4, BT5 Long Range, Wi-Fi Beacon and Wi-Fi NAN.** List, live detail, map overlay; one new-aircraft notification per listening session, by serial, with the app closed and the screen off |
| Bluetooth scanner (`app_ble`) | ✅ | Passive, legacy and Coded PHY; eight per-type detail screens, filters, identity cache, vendor names |
| Unwanted-tracker watch (`svc_trackers`) | 🟢 | Background alert, notification and *Possible tracker* detail fire on V1 (Apple Find My advertisers followed the board outdoors with a fix). Time and distance count only from a settled fix (3D, HDOP ≤ 2, ≥ 6 satellites, 30 s unbroken; host-tested). **Owed:** those thresholds against the L76K on V1, and a tag separated from its owner |
| GATT read over the link | ✅ | Device Information walk on explicit request; results streamed. Seven devices walked on V1, also while joined to Wi-Fi |
| Wi-Fi survey (`app_wifi`) | ✅ | Beacon/Probe parsing on the co-processor; four views; works with Remote ID on |
| Wi-Fi station | ✅ | Join open/OWE, PSK (WPA2 and WPA3-Personal with SAE/H2E; **owed:** a WPA3-only join on hardware) and WPA2/WPA3-Enterprise (PEAP/TTLS, no CA check; **owed:** a join against a real RADIUS server); hidden networks by typed SSID (simulator; **owed:** on hardware); AP-steered roaming with 802.11k/v, MBO and 802.11r (**owed:** a roam on a multi-AP network on hardware); per-network automatic rejoin; `svc_net` merges Ethernet and Wi-Fi |
| Bluetooth beside a joined station | ✅ | On V1: 16/16 pings to the router (3–15 ms) while the BLE ear heard 23 devices |
| Vendor tables | ✅ | Downloaded and built on the device into `/sdcard/vendors` (40,081 IEEE, 4,024 SIG entries); the repository ships none |
| Network tools (`app_net`) | ✅ | LAN hosts (ARP, mDNS, SSDP, NetBIOS names), services, ports, ping, route. On V1 every host gets a name over Ethernet and Wi-Fi within one 250 ms poll of its discovery; the device's name is the DHCP hostname on both. **Owed:** coverage and latency of the DNS-SD/NetBIOS/SSDP discovery on V1 ([NETWORK](apps/NETWORK.md)) |

---

## Phase 6 — Meshtastic

**State: 🟡 — V1 functionality, mobile waypoint display, regional profiles and LR2021 at 2.4 GHz are hardware-validated, including the features covered by host/simulator tests. User confirmation covers these functional checks; RF power measurements, packet-loss soak and V2/AIR hardware checks remain.**
Detail: [MESHTASTIC.md](apps/MESHTASTIC.md)

Scope is LoRa only; this handheld is always `CLIENT_MUTE` (never relays).
Settings offers canonical regions and one radio-profile selector for standard
modem presets and named community profiles: `EU_433`, `EU_868`, `EU_866`,
`EU_N_868` and LR2021-only `LORA_24`. Conducted output follows the fitted PA
limit (up to 22 dBm sub-GHz, 20 dBm below 700 MHz on the LR2021, 5 dBm at
2.4 GHz); `EU_866` is receive-only until spectrum access and mitigation
requirements are resolved.

| Feature | State | Evidence |
|---|---|---|
| Stack (crypto, protobuf, router, node DB) | ✅ | Host suites; a whole encrypted frame captured from a T-Deck is a regression fixture |
| Meshtastic 2.8 identity and security | 🟢 built / ⛔ hardware | Public-key ID, XEdDSA policies, optional channel AEAD and ACK proofs; independent OpenSSL/HMAC/CRC fixtures and production-service simulator checks. Stock 2.8.2 on-air interoperability and device stack headroom remain owed |
| CAD/LBT, congestion and automatic hops | 🟢 built / ⛔ RF matrix | Nonblocking SX1262/LR2021 CAD, utilization backoff, ACK/alert priority, actual-TX duty accounting, exact-byte DM retries with adaptive ACK timing, periodic interval scaling and profile-local hop adaptation. Twenty-three ASan/UBSan mesh suites; production-service and six-language UI checks on both panels/orientations. Four atomic persistent contexts bind RF, channels and identity; offline aging, reliable-clock checks, fixed-location guards and fresh RF/congestion revalidation retain the configured maximum at startup. V1 SX1262 ↔ LR2021 on SFNarrow (869617981 Hz, BW 62500, SF7, CR4/5): 10/10 matched traceroute replies each way, including five simultaneous requests per endpoint; no access faults or resets. Busy/RX deferrals observed on both chips; these counters do not isolate CAD detections. CAD at 2.4 GHz, sustained interference, multi-hour hop adaptation and multi-node stock 2.8 RF validation remain owed |
| Passive preset discovery | 🟢 built / ⛔ multi-preset RF | My node → Find meshes: region/hardware-filtered public, community, exact-current and saved profiles; manual receive-only sessions, isolated observations, background reservation, automatic home-radio restoration and confirmed switching with private-channel retention. Independent host vectors and production-service/six-language simulator checks cover both panels/orientations, pending traffic, failed restoration and unchanged settings. Multi-preset stock-node RF validation remains owed ([MESHTASTIC §4.9](apps/MESHTASTIC.md#49-passive-mesh-discovery)) |
| Directed next-hop hints | 🟢 built / ⛔ multi-hop RF | Confirmed ACK/reply plus matching ciphertext echo, unique direct-neighbor resolution, bounded caches, absolute expiry and final-attempt flooding. Persistent candidates require a fresh local fix and a newly heard relay, with one provisional selection; independent wire/aging vectors and separate-process recovery checks cover clock, movement, channel/key binding, corruption and failed writes. Independent router vectors and production-service encrypted-DM/retry checks; physical learned-relay and asymmetric/hidden-node recovery remain owed |
| Position/telemetry queries and remote sensor readings | 🟢 built / ⛔ stock RF | Directed, rate-limited queries integrated into node details; exact response matching and separate radio/data outcomes. Opt-in answers respect fields, fresh fix and public precision; prepared responses cancel on sharing changes. Nine received telemetry variants, localized labels/units/age and bounded PSRAM snapshots; no added local sensors. Host vectors and production-service/six-language UI checks on both panels/orientations; stock-peer query and sensor-report RF checks remain owed |
| Name budget and public position privacy | 🟢 built / ⛔ hardware | Long names: 24 UTF-8 bytes without splitting characters; public/default/unencrypted channel position capped at 15 bits. Host and simulator coverage |
| Node capacity and retention | ✅ | 2048 nodes; favourites and saved direct chats survive eviction and 30-day pruning; hourly maintenance with the radio off; ASan/UBSan storage checks. Functionality hardware-validated by the user; extended device soak owed |
| Channel text, both ways | ✅ | V1 ↔ T-Deck Plus on SFNarrow, SX1262 and LR2021 |
| PKC direct messages, acks | ✅ | Both ways with acknowledgements |
| Direct-message retries | ✅ | On the air: three attempts then *unacked*; a relay's echo is not taken as delivery |
| NodeInfo exchange | ✅ | Requests carry our User, verified on the T-Deck's app; short names persist; nameless nodes are asked |
| Channels, QR join/share, manual editor | ✅ | On V1: a four-channel link read from the Gallery replaces the configuration, and text on the new channel goes both ways. Our "Channel and radio" QR reads correctly in the iOS app; functionality hardware-validated by the user |
| Notifications (per channel / DM, muting, aggregation) | ✅ | |
| Conversations, sections rail, security labels, message sheet, channel information | ✅ | Both panels, both orientations, six languages in the simulator; V1, V2 and AIR builds ([MESHTASTIC §4.3](apps/MESHTASTIC.md#43-how-it-looks)). Hardware functionality checked by the user |
| My node: identity, status, channels and position | 🟢 built / ⛔ stock RF | Identity editor, status and channel controls. Location has a general stop switch, independent channel permission/precision and a shared schedule; the first permitted channel broadcasts. Query replies preserve channel authorization, including PKI, and public caps apply in the radio. Host vectors and six-language simulator flows on both panels/orientations; per-channel stock-peer RF validation remains owed |
| Mesh time fallback | 🟢 built / ⛔ stock RF | Primary-channel UTC only when no clock source exists; valid board/internal RTC blocks mesh, and GNSS/Internet overrides it. Weak provenance survives restart, mesh never seeds the board RTC or validates persisted routing/hop checkpoints. Production-service and restart checks; stock-peer RF validation remains owed |
| Channel key entry | ✅ | Default (AQ==), Generate key, Enter key and No encryption; malformed/weak lengths refused before save; known-answer host vectors. Hardware functionality checked by the user |
| European profiles, RF selection and policy | ✅ | Region geometry, modem parameters, channel width, canonical names, SFNarrow and Medium24 exports with known answers. Regional profiles hardware-validated by the user; EU_866 remains receive-only |
| Channel sets per radio profile | 🟡 | A profile switch keeps the outgoing channels and history and restores them on return; kept profiles are listed read-only with Switch and Forget; direct chats warn when the peer was heard on another profile. Host tests and simulator (both orientations, six languages); hardware owed ([MESHTASTIC §3](apps/MESHTASTIC.md#switching-profiles)) |
| Conversation thread | ✅ | Incremental updates, upward loading, jump button. On V1: open 151 ms, another channel's message 4.9 ms with no movement, each load from the top 82 ms with the read bubble in place ([MESHTASTIC §4.2](apps/MESHTASTIC.md#42-the-conversation-thread)) |
| Maps layer (nodes, distance, bearing) | ✅ | |
| GPS requests by view | ✅ | Pins and direct conversations request a fix; Chats, channels and node views do not. Hardware functionality checked by the user |
| Position broadcast | ✅ | Aether → Aether on the air (11 and 16 bits, truncated as sent); position shown correctly by a stock receiver, checked by the user |
| Device telemetry | 🟢 built / ⛔ new fields on-air | My node → Telemetry: opt-in, 15 min–24 h interval, individual battery/voltage/channel activity/TX airtime/uptime switches and optional pack current (PowerMetrics channel 1). Persistence/field omission, cancellation and schedules checked against decoded simulator frames; controls checked on both panels, orientations and six languages. Battery/voltage/radio metrics interoperate with a stock T-Deck; field selection, uptime and power-report interoperability remain owed on hardware |
| Environment telemetry (receive only) | ✅ | Decoder against vectors from the official meshtastic Python package; hardware functionality checked by the user |
| Node status (port 36), both ways | ✅ | Codec against protobuf-serialized vectors; hardware functionality checked by the user ([MESHTASTIC §4.5](apps/MESHTASTIC.md#45-node-status)) |
| Mesh beacons (port 37, receive only) | ✅ | Protobuf-serialized vectors; add or confirmed switch; hardware functionality checked by the user ([MESHTASTIC §4.8](apps/MESHTASTIC.md#48-mesh-beacons)) |
| Mesh beacon emission (port 37) | 🟢 built / ⛔ stock interoperability | My node → Mesh invitations: one-time or periodic opt-in, 60-byte message, explicit offered channel and private-channel key disclosure confirmation. The entry is available for standard presets on exact regional slots; custom/off-grid profiles (including SFNarrow) omit it. Zero-hop on the primary transport, current radio only; shared signing/AEAD/CAD/LBT/duty policy. Host protobuf vectors and service/UI simulator checks; physical stock-2.8 interoperability remains owed |
| Detection sensors (port 10, receive only) | ✅ | The firmware's own texts in host tests; hardware functionality checked by the user ([MESHTASTIC §4.6](apps/MESHTASTIC.md#46-detection-sensors)) |
| Favourites, search, sort | ✅ | |
| Quoted replies and reactions | ✅ | Both ways with a stock T-Deck |
| Traceroute | ✅ | Both ways with a stock T-Deck |
| Waypoints (map, Pins, editor, private shares) | ✅ | Both ways with a stock T-Deck, on a channel and sealed; mobile waypoint display validated by the user. Map crosshair selection, confirmation, draft location adjustment and contextual help validated in the simulator on both panels and orientations |
| Waypoint geofences (Meshtastic 2.8) | 🟢 built / ⛔ hardware | Circle/rectangle/union codec, local saves, own + other-node monitoring off by default, local preferences, uncertainty/freshness safeguards, tracked positions and crossing history; host/service/UI simulator coverage. Stock 2.8 exchange, GPS boundary walks and battery/soak measurements remain owed |
| Critical alerts (`ALERT_APP`, port 11) | ✅ | Received from a stock T-Deck; full-screen ring and sending covered by simulator tests and hardware functionality checked by the user ([MESHTASTIC §4.4](apps/MESHTASTIC.md#44-critical-alerts)) |
| Acknowledged pages (Aether private, port 256) | ✅ | Human confirmation separate from radio ACKs; independent wire/storage vectors; hardware functionality checked by the user ([MESHTASTIC §4.7](apps/MESHTASTIC.md#47-acknowledged-pages-aether-private-v1)) |
| LoRa on V1's LR2021 (TFT model) | ✅ | 868 MHz both ways with a stock T-Deck, DMs acknowledged, the real mesh decoded on LongFast ([HARDWARE §5d](HARDWARE.md#5d-the-v2-board)); 2.4 GHz hardware-validated by the user |
| LoRa on V2 (LR2021) | 🟢 built / ⛔ hardware | V1's LR2021 backend with V2's init/sleep APIs; no antenna selector |
| LoRa on AIR (LR2021) | 🟢 built / ⛔ hardware | V1's LR2021 backend; the driver configures the chip as V2's (3.0 V TCXO, same RF-switch DIOs), IRQ on GPIO 2; no antenna selector |
| LoRa RX/TX via interrupts | ✅ V1 / 🟢 V2, AIR | One radio task woken by the radio's line (GPIO 5 on V1/V2, GPIO 2 on the AIR); polling fallback. On V1 (SX1262): 25/25 DMs from a stock T-Deck acknowledged, edge → packet read 1.26 ms median, ~60 SPI status reads per idle minute. V2/AIR direct line, loss counts and soak owed ([MESHTASTIC §1.1](apps/MESHTASTIC.md#11-radio-interrupts)) |

### Meshtastic 2.8 coverage and remaining gaps

The comparison reference is firmware `v2.8.2.d5f1619`, rather than an
unspecified future `2.8.x`. Public-key IDs, XEdDSA policies, optional channel
AES-CCM (`use_aead`), `ack_proof`, 24-byte long names, public-position limits,
geofences, cooperative CAD/congestion control, per-channel position permissions
and RTC-prioritized mesh time fallback have implementations. Their
physical validation is tracked separately in the feature rows above.

Outgoing Data carries the optional bitfield before signing, including zero-hop
traffic. Receive admission rejects third-party text/alerts and channel-encrypted
legacy text DMs before deduplication or delivery ACKs. The composer/service
preflight the complete signature/cipher/reply envelope; receive storage retains
233 payload bytes. Directed NodeInfo responses have a 60-second global floor
and twelve-hour per-requester suppression, stamped on actual transmission.
Incoming MeshBeacon offers without a preset select the advertised region's
default, and User keys over 32 bytes are rejected. An explicit
`User.is_unmessagable` announcement persists and blocks user messages, including
queued sends/retries; position/telemetry queries remain available. These paths
have host-vector, production-service and six-language composer tests on both
panels and orientations. Multi-node stock 2.8 RF validation remains owed.


| Area | Remaining functional gap |
|---|---|
| Key-conflict UI | A different key is refused by the database, but no conflict state reaches the security badge or a recovery flow |
| Reboot-safe transmission history | Routes and hop observations persist, but MeshBeacon's last-send/cooldown and schedule are RAM-only. Upstream `TransmitHistory` retains emission markers independently of route/hop history |
| Human key verification | No `KEY_VERIFICATION_APP` handshake or six-digit comparison/acceptance UI. Cryptographic signature verification authenticates a key; it does not provide this human verification flow |
| Stock client connection | No Meshtastic `ToRadio`/`FromRadio` serial, TCP or BLE GATT interface for stock phone/desktop clients; the handheld uses its own app |
| Radio coverage | Region selection is limited to EU_433, EU_868, EU_866, EU_N_868 and LR2021 LORA_24; EU_866 is receive-only. HAM/Tiny region and preset families are absent; hardware/antenna suitability is a separate requirement |

**Partial coverage and optional work:** the nine current telemetry variants'
scalar fields are covered; the deprecated repeated
`EnvironmentMetrics.one_wire_temperature` field 23 is skipped. Extended remote
position fields (speed, course, satellites and fix quality), fixed/manual local
mesh positions, a shared-secret cache
and local LoRa noise-floor diagnostics have no complete counterpart here.
Additional sensor acquisition remains outside the hardware scope. Detection
sensor transmission, Remote Hardware/GPIO, Serial bridge, Paxcounter, ATAK/
TakTalk, Reply/ReplyBot and DMShell are optional upstream modules without an
Aether implementation, rather than prerequisites for a `CLIENT_MUTE` node.
External-notification GPIO and ambient-lighting controls are not exposed as
Meshtastic modules; native app notifications, ringing and haptics already have
OS implementations.

The protocol/code evidence and independent receive probes are described in
[MESHTASTIC §9.2e](apps/MESHTASTIC.md#92e-official-reference-and-compatibility-boundaries).

**Development reference:** firmware `a8f6f580476f0884965bc24fc94e6c0f24867dcb`
identifies itself as 2.8.3 in development and is 58 commits ahead of the 2.8.2
tag. Its MeshBeacon remaining-interval/backoff scheduling, NMEA sub-second
timing/PPS discipline, transparent LoRa API mode, local display mirroring,
typed client notifications and BLE-address metadata are absent or incomplete
here. The API-only features depend on the missing
stock-client interface. `FEM_LNA_Mode.AUTO` and TakTalk voice-profile additions
are protobuf definitions; that alone does not establish complete firmware and
client support. RadioLib-specific changes need mapping and measurements
against Aether's own Semtech/LILYGO driver path. These development differences
are separate from released-2.8.2 defects and from the measured RF matrix.

**Implemented, with RF validation still owed:** stock 2.8.2 identity/signature/
AEAD/ACK-proof interoperability; learned multi-hop routes and asymmetric/hidden
nodes; sustained CAD interference, LR2021 2.4 GHz and multi-hour adaptive hops;
per-channel position queries and mesh time fallback. Persistent routes and hop
histories have host/restart coverage; that does not establish the RF matrix.

**Deliberate product scope:** `CLIENT_MUTE` without relay/router roles; MQTT, remote administration,
Store & Forward, Range Test, Neighbor Info and audio/codec2 are outside the
current scope ([MESHTASTIC scope](apps/MESHTASTIC.md#out-and-why)).
These are scope differences, not claims that every stock 2.8 build enables
every optional module. Canned messages and ignored-node controls are also
excluded by product decision. Additional local sensors and environmental/health
transmission are also outside the hardware/product scope; receiving their
reports is supported.

**Validation gaps:** a stock 2.8.2 peer for the security additions, geofence
exchange and new telemetry fields; GPS boundary walks and battery impact;
stock-peer position/telemetry queries and received sensor variants; learned
next-hop routing/recovery; CAD at 2.4 GHz; sustained interference, hidden-node/multi-hop operation and
multi-hour congestion/hop recovery; V2/AIR hardware. The V1 pair test above
checks two Aether implementations on a direct sub-GHz link, not independent
stock-firmware interoperability or long-duration adaptive behaviour.

**Open**

- Confirm the SX1262 high-power PA path and measure conducted power
  (MESHTASTIC §10).
- IRQ servicing on V2/AIR's direct GPIO 5 and on V1's LR2021; sequence-numbered
  packet loss in bursts and over a multi-hour soak (MESHTASTIC §1.1).

---

## Phase 7 — Integration, field test and soak

**State: 🟡 on V1.** Integration testing runs continuously; what remains is the
measured, long-duration part.

### 7.1 What V1 has proven

- **Boot and shell:** clean boot with no missing peripherals; the shell in daily
  use by touch; the keyboard accessory typing.
- **Media:** camera preview and capture, QR scanning from the preview, music
  playback, codec sharing between music, tones and alarms.
- **Co-processor:** SDIO link both ways beside the microSD, self-update over the
  link, BLE and Wi-Fi capture taking turns.
- **Radios:** Remote ID from all four broadcast technologies; Wi-Fi join and
  Internet over it; Meshtastic channel traffic, PKC direct messages, retries and
  NodeInfo against a stock T-Deck on both LoRa chips; NFC read and MIFARE Classic
  read/restore; CC1101 and LR2021 sub-GHz; the spectrum analyser; ADS-B; the
  PMR446 Walkie Talkie in the field.
- **Power:** fuel gauge readings, charging vs. plugged-in vs. battery switch off,
  screen-off timeout, airplane mode cutting the co-processor rail.

### 7.2 The architectural assumptions — all answered

| # | Assumption | Answer |
|---|---|---|
| 1 | The co-processor switches between sniffing and station without a reboot | **Yes.** Mode negotiation at runtime |
| 2 | The P4 drives SDIO2 as host while SDIO1 runs the microSD | **Yes.** The link runs over SDIO with the card mounted |
| 3 | The SDIO2→UART re-mux behaves as documented | **Moot.** It was only the fallback for #2 |
| 4 | The SKY13453 switch forces LoRa and the co-processor to share a path | **No.** It selects the on-board LoRa antenna or the MMCX socket |
| 5 | `WakeUp` is readable as a GPIO at boot | **Moot.** Only a strapping option needed it |

### 7.3 Remaining checks

- [x] **Power budget, battery side** (HARDWARE §6.1): screen-off floor 164 mA,
      screen ≈ +200 mA, co-processor ≈ +80–95 mA with any ear, LoRa RX +5 mA;
      Remote ID + Meshtastic with the screen off ≈ 3.9 h. Owed: Wi-Fi associated,
      Ethernet with a link, brightness levels, the USB side.
- [x] **Screen-off stops the DSI stream** (HARDWARE §6.1): 135 → 118 mA screen
      off on V1's AMOLED, 8–9 ms to rebuild on wake. CPU frequency scaling stays
      off. Owed: the HI8561 TFT path.
- [ ] **Soak run.** Multi-hour run with Remote ID, Meshtastic and the scanners
      on. Measured on V1 over 3 h 10 min with a stock T-Deck logging every packet
      as a witness: one boot, no panic or watchdog; internal free 152.1 KB and
      DMA 113.8 KB, flat from the first minute; PSRAM within 1.3 KB; lowest stack
      headroom outside system tasks `mesh_rx` 1452 bytes, unchanged; 487 packets
      heard, 0 malformed; longest silence 159 s against the witness's 166 s; a
      T-Deck DM received and acked in 4.5 s. **Owed:** a run of several hours
      more.
- [x] Meshtastic position shown correctly by a stock receiver, checked by the user (Phase 6).
- [x] Compass on V1's ICM-20948 including the rotation correction; Level against
      real gravity. Owed on other hardware: the QMI8658 variant, V2/AIR axes.
- [ ] NFC emulation against a reader, and the RFAL writes against real tags (K).
- [x] GATT walk; Bluetooth beside a joined station; Network tools on both
      interfaces (Phase 5).
- [x] Card update of system and co-processor, and a forced rollback (U).
- [x] The `-Wframe-larger-than=4096` build on all three P4 targets (HARDWARE §0).
      Re-run it after work that adds buffers.

---

## Phase 8 — T-Display-P4 AIR

**State: ⛔ builds, never run; the AIR is not yet officially released.** Detail: [HARDWARE §5e](HARDWARE.md#5e-the-air-board-and-its-onboard-peripherals)

The markers describe **Aether's functional paths**: 🟢 built, hardware check
owed; 🔴 integration or purpose owed. Initialization by the driver is not an app
path or hardware verification. Every 🟢 below needs an AIR board.

| Component | State | Driver | Aether integration |
|---|---|---|---|
| Display | 🟢 | HI8561 TFT 540×1168 or RM69A10 AMOLED 568×1232, detected | Shared panel path (both panels) built |
| Touch | 🟢 | HI8561 touch controller or GT9895 | Shared input path |
| Backlight | 🟢 | SY7200A PWM | TFT brightness path built |
| Camera | 🟢 | CSI profiles for SC2336 / OV2710 / OV5645 | Shared camera path; fitted sensor, supply profile and capture unverified |
| Camera regulator | 🟢 | SGM38121 | Driver init and camera rail controls used |
| GPIO expander | 🟢 | XL9535 | Driver init and board control paths used |
| microSD | 🟢 | Four-bit SDMMC; power on XL9535 IO0 | Mount/unmount built; removal/reinsertion measured on V1 by cutting the card's power, unverified by hand |
| IMU | 🟢 | BHI260AP | Motion path wired; axes unverified |
| Compass | 🟢 | QMC6309 | Magnetometer path wired; LILYGO's AIR axis row assumed for it; axes/calibration unverified |
| Co-processor | 🟢 | ESP32-C5, SDIO and power/download controls | Dual-band C5 image; link, update and Remote ID unverified |
| LoRa | 🟢 | LR2021 initialized and left asleep | Shared LR2021 backend: Meshtastic (sub-GHz and 2.4 GHz), ADS-B, Sub-GHz, Espectro bands; no antenna selector |
| LoRa IRQ servicing | 🟢 | LR2021 DIO11 directly on P4 GPIO 2, rising | Shared with V1, verified there; the AIR's line and latency unverified ([MESHTASTIC §1.1](apps/MESHTASTIC.md#11-radio-interrupts)) |
| Battery reporting | 🟢 | AXP517 with ADC/NTC protection; 1000 mAh nominal pack | Cached SOC/SOH, current, voltage, power, cycles and pack temperature; capacity/time estimates follow LILYGO; host-tested (HARDWARE §5d) |
| Charging policy | 🟢 | AXP517 Type-C sink, ADC/NTC protection | 4.2 V / 512 mA, 128 mA precharge, 64 mA termination; NTC protection and the 5 V input path kept. No high-voltage PD/PPS profile is declared for the AIR |
| Audio codec | 🟢 | ES8390 input/output handles; asleep until used | Playback, recording, tones and volume through `esp_codec_dev` (HARDWARE §Audio); unverified on hardware |
| Speaker amplifier | 🟢 | NS4150 controlled by the driver | On while the codec is awake; unverified on hardware |
| Haptics | 🟢 | AW86224 with the `12k_041230_235` RAM library | Shared vibration path |
| Onboard NFC | 🟢 | ST25R3916 over I²C (`0x50`, SDA 9 / SCL 10, IRQ 13); explicit init API | Initialized before the UI, then asleep; shared NFC app without keyboard gate, RFAL and the Flipper I²C bridge. Host command vectors and simulator gating pass |
| GNSS | 🟢 | nRF9151 UART with RTS/CTS, power control and AT API | Powered on first use; LILYGO's AT sequence; NMEA taken out of the AT stream (host-tested); hot/warm/cold restart. GPS + QZSS only. The NMEA switch's name and format are read off LILYGO's sources ([HARDWARE §5e](HARDWARE.md#5e-the-air-board-and-its-onboard-peripherals)) |
| Cellular | 🔴 | Same modem and AT API | No cellular service path; LILYGO makes it exclusive with GNSS |
| Infrared | 🟢 | GPIO TX 28 / RX 29; P4 RMT, 38 kHz / 33 % carrier | AIR-only app: Remotes/Capture/Files, decoded and RAW learn/replay, Flipper codecs; universal libraries downloaded to the card at the pinned commit (size + SHA-256); independent NEC/.ir vectors and simulator workflows ([INFRARED](apps/INFRARED.md)) |
| Power key | 🟢 | GPIO 11, active-low | Shared reader |
| Volume keys | 🟢 | BOOT 35 (up) / KEY 49 (down) | Polling, repeat, lateral panel and synchronized sliders; shown once the codec is up |
| Front LED | 🟢 | XL9535 IO16, `SetLedEnabled()` | Notification reminder until unlock |
| External UART selector | 🔴 | P4/C5 selection through XL9535 IO11 | No user-facing selector |
| ADL161 control signals | 🔴 | TRIG/RESET on XL9535 IO3/IO4, parked low | Peripheral purpose unconfirmed; no Aether feature |
| Restart and power-off | 🟢 | GPIO 12 controls peripheral 3V3 | Shutdown, GPIO isolation and 5 s timed deep-sleep restart |
| RTC / system time | 🟢 | RX8130CE over I²C (`0x32`), P4 internal RTC behind it | Read at boot, set after a GNSS or Internet sync; host-tested against a register model; alarm unused ([HARDWARE §5e](HARDWARE.md#5e-the-air-board-and-its-onboard-peripherals)) |

No keyboard expansion or onboard Ethernet is declared by this board's driver.
Sub-GHz, Espectro and ADS-B run on the LR2021, as on V1's LR2021 model without
the keyboard; NFC uses the onboard reader independently of keyboard presence.

**Gate:** an AIR boots and lights its panel; touch, card, motion and C5 link work
on the board; the C5 detects Remote ID; power-key short/long presses and haptics
work. NFC, LoRa, infrared and the nRF9151 GNSS need their on-board checks — for
the GNSS, a capture of the modem's UART first. Battery reporting needs
pack/cable/NTC and charge/termination checks; audio needs playback, recording
and volume checks. Cellular needs an Aether service path.

---

## Phase 9 — T-Display-P4 V2

**State: ⛔ builds, never run; the V2 is not yet officially released.** Detail: [HARDWARE §5d](HARDWARE.md#5d-the-v2-board)

As in Phase 8, 🟢 means an Aether path is built and 🔴 means integration is
pending. **Every 🟢 owes a V2 hardware check.**

| Component | State | Driver | Aether integration |
|---|---|---|---|
| Display | 🟢 | HI8561 TFT / RM69A10 AMOLED detected | Shared path; panel choice follows detection |
| Touch | 🟢 | HI8561 touch / GT9895, paired with the panel | Shared input path |
| Backlight | 🟢 | SY7200A on the TFT variant | Shared PWM brightness path; AMOLED uses DCS |
| Camera | 🟢 | SC2336 / OV2710 / OV5645 profiles | Shared code; build selects OV2710, fitted sensor/supply profile unverified |
| Camera regulator | 🟢 | SGM38121 | Driver init and camera rail controls used |
| GPIO expander | 🟢 | XL9535 | Driver init and board control paths used |
| microSD | 🟢 | Four-bit SDMMC, active-high power; detect GPIO 49 | Mount/unmount built; detect pin unused |
| Keyboard | 🟢 | Accessory TCA8418 + XL9555 on V2 pins | Shared detection/input path |
| Keyboard backlight and LEDs | 🟢 | Accessory SY7200A, three LEDs on its XL9555 | Shared control and status policy |
| Accessory NFC | 🟢 | ST25R3916 over SPI | Shared NFC path; IRQ `static_assert`ed against the driver |
| Accessory Sub-GHz | 🟢 | CC1101 | Shared receive/replay path; differing pins checked against the driver |
| Accessory 2.4 GHz scanner | 🟢 | nRF24L01 | Shared occupancy scanner |
| IMU | 🟢 | BHI260AP | Motion path wired, LILYGO's axis table; axes unverified |
| Compass | 🟢 | QMC6309 | Magnetometer path wired; axes/calibration unverified |
| Haptics | 🟢 | AW86224 | Shared vibration path |
| Power key | 🟢 | GPIO 11 | Shared reader |
| Restart and power-off | 🟢 | Peripheral 3V3 on GPIO 12 | GPIO isolation and 5 s timed-deep-sleep power cycle |
| GNSS | 🟢 | L76K, UART pins 37/38, PPS 36 | Shared L76K path; PPS unused, constellation strap unknown |
| Co-processor | 🟢 | ESP32-C5, SDIO pins identical to V1 | Shared C5 image and link/update code |
| LoRa | 🟢 | LR2021 with V2 power/reset/CS/IRQ wiring | V1's LR2021 backend: sub-GHz configuration, RX/TX, airtime, RX watchdog and sleep; no antenna selector |
| LoRa IRQ servicing | 🟢 | LR2021 DIO11 directly on P4 GPIO 5, rising | Shared with V1, verified there; V2's line and latency unverified ([MESHTASTIC §1.1](apps/MESHTASTIC.md#11-radio-interrupts)) |
| PMIC / battery | 🟢 | AXP517; 1000 mAh internal pack, NTC, external-battery selector | Same cached reporting as the AIR; EX_VBAT selection leaves capacity/time unknown |
| Charging policy | 🟢 | AXP517 with ADC/NTC protection | Same 4.2 V / 512 mA profile as the AIR; setup failures pause charging and retry |
| PD/PPS | 🟢 | Sink policy: up to 12 V / 2 A, 512 mA charge | One worker services LILYGO's Sink every 2 ms: fixed/PPS selection, voltage settling, PPS renewal, failure fallback, contract withdrawal at shutdown. Host wire vectors and deadline tests |
| Audio codec | 🟢 | ES8389 input/output handles; asleep until used | Playback, recording, tones and volume through `esp_codec_dev` (HARDWARE §Audio); unverified on hardware |
| Speaker amplifier | 🟢 | NS4150 controlled by the driver | On while the codec is awake; unverified on hardware |
| Volume keys | 🟢 | BOOT 35 (up) / KEY 26 (down) | Polling, repeat, lateral panel and synchronized sliders; shown once the codec is up |
| Front LED | 🟢 | XL9535 IO12 | Notification reminder until unlock |
| USB Ethernet | 🟢 | Onboard RTL8152B, GL852G port 2, AXP517 boost | V2-only ECM backend, DHCP/DNS/SNTP, persistent ETH_DEF, Wi-Fi route priority (HARDWARE §5d) |
| USB Type-A host / power | 🟢 | GL852G port 4; XL9535 IO10 load gate | High-Speed host lifecycle and independent remembered 5 V control; no MSC/HID driver |
| Type-C OTG | 🔴 | Separate Full-Speed controller; AXP517 RBFET | Reverse power and host data not built; Type-C is the charging/debug path |
| RTC / system time | 🟢 | P4 internal RTC; no external RTC | Shared system clock |
| Infrared | 🔴 | Planned by LILYGO; pins tentative, not in the driver | Not built for V2; waits for LILYGO's final schematic ([HARDWARE §5d](HARDWARE.md#5d-the-v2-board)) |

**Gate:** a V2 boots; display/touch, card, motion, GNSS and C5 link/update work
on the board; the keyboard and its radios pass functional checks. The LR2021
backend needs receive/transmit and sleep/resume checks. Battery reporting and
charging/PD need pack/cable/NTC, selector, termination and contract checks; USB
Ethernet and Type-A need physical checks. Audio needs playback, recording and
volume checks; Type-C OTG needs Aether integration.

**Build note.** V1 and V2 are one Kconfig device separated by a version choice;
`board.cpp` splits three ways (`BOARD_IS_BASE` / `BOARD_IS_V2` /
`BOARD_IS_AIR`). Build all three P4 variants after any change to `board*.cpp`
([HARDWARE §8](HARDWARE.md#8-board-variants-the-v1v2-kconfig-trap)).

---

## K — Keyboard-accessory radios

**State: 🟡** · The accessory fits V1 and V2; on boards with an LR2021, that chip
also runs Sub-GHz, Espectro, ADS-B and the Walkie Talkie.
Detail: [NFC.md](apps/NFC.md), [SUBGHZ.md](apps/SUBGHZ.md), [ESPECTRO.md](apps/ESPECTRO.md), [TRAFFIC.md](apps/TRAFFIC.md), [WALKIE.md](apps/WALKIE.md)

The AIR uses the same NFC app with its onboard ST25R3916 over I²C and no
keyboard gate (Phase 8).

### NFC (ST25R3916)

| Item | State | Notes |
|---|---|---|
| Read NFC-A/B/F/V, ST25TB | ✅ | Real cards, including transport cards; 1 ms RFAL worker task |
| Native Flipper `.nfc` files | 🟢 | Version 4 only; native serializers, Classic unknown-byte/key maps and structured DESFire/Type-4A/B content; independent host fixtures; physical Flipper exchange owed |
| Adaptive UI and named card library | 🟢 | 32-character names, rename/delete, continuous virtual landscape memory and portrait pagination, OS microSD gate and foreground NFC activity; simulator checks on V1/V2/AIR, both panels, orientations and six languages |
| Ultralight / NTAG read | 🟢 | Twelve native models, 16–492 pages, I2C sector mapping, optional PWD/3DES; public and secret pages distinguished; native host vectors and simulator coverage; per-card RF checks owed |
| Ultralight C key dictionary | 🟢 | Explicit read-only search using Flipper's verbatim 48-key asset, user keys first, same-UID reactivation, mutual 3DES verification, progress and cancellation; host/simulator coverage; physical cards owed |
| Classic and Ultralight C dictionary management | 🟢 | Dedicated tab, read-only system lists, masked keys, validated add and confirmed delete of personal keys on microSD; host and simulator coverage |
| Ultralight / NTAG password unlock | 🟢 | Explicit Amiibo (NTAG215) and Xiaomi filter (NTAG213) UID profiles. Read-only Type 2 target captures one CRC-valid PWD_AUTH from a reader and rereads the same UID and model. Physical tags and readers owed |
| MIFARE Classic 1K read | ✅ | Flipper Zero's stack, vendored verbatim; 1K reads 16/16 sectors in ~5.5 s with Flipper's dictionary |
| MIFARE Classic write (data-block restore) | 🟢 | Mini/1K/4K; known keys and 256-block read-validity map; read-back verification and partial results have host coverage; hardware regression owed |
| Ultralight / NTAG write | 🟢 | Model/version checks, destination credentials, user pages only, I2C sector selection and read-back; public captures usable when all user pages are present; hardware tags owed |
| NFC-V / ICODE SLIX read, files and restore | 🟢 | SLIX, SLIX-S, SLIX-L and SLIX2 identification, native files, up to 256 blocks, block security, SLIX2 metadata, supplied read/write/privacy passwords and verified user-block restore. Host vectors and simulator coverage. Physical tags owed |
| NFC-V / SLIX emulation | 🟢 on V1/V2 | Native ISO15693/SLIX listeners, complete capture and required credentials, transparent IRQ RX and RMT MOSI TX. Host command and coding vectors. Physical reader timing owed. AIR has no configured transparent TX route |
| FeliCa Lite-S read, save and emulate | 🟢 | Public block capture, supplied 16-byte 3DES key for protected blocks, native FeliCa Lite records, and an NFC-F target that serves captured blocks and supports reader authentication with the known key. Host crypto/frame and simulator coverage. Physical cards and readers owed |
| ST25TB write | 🟢 | Same-model restore of ordinary EEPROM with destination lock preflight and per-block read-back. Host map vectors pass. Physical writes owed |
| Classic Mini / 4K read/write | 🟢 | 5/40 sectors and 320/4096-byte dumps; independent host geometry/restore vectors; hardware tags owed |
| Emulation (NFC-A UID, Ultralight/NTAG memory) | 🟢 | Twelve native models; complete identified memory required, including secret pages; I2C configuration/session mapping and listener frames have host coverage; physical reader checks owed |
| Automatic magic identification | 🟢 | Normal discovery and native memory reads show a badge only for recognized Gen1A/1B, Gen2 ATS or Gen4; inconclusive cases stay unlabelled; default-password, read-only, UID-pinned checks; physical card timing owed |
| Magic cloning (Gen1A/1B, Gen2/CUID, Gen4 GTU) | 🟢 | Official Flipper generation scope; read-only preparation then explicit clone, full source, destination identity/key checks and verified copies; Gen4 excludes multi-sector I2C images; physical cards owed |
| Antenna profile handoff | ✅ on V1 | RFAL antenna-tuning voltages/AAT enable preserved across Flipper reset; register-order host vectors; user confirms reliable reading across card positions on V1 with the NFC keyboard; V2/AIR RF checks owed |
| Classic memory emulation (Mini/1K/4K) | 🟢 | Flipper listener, independent Crypto1 vectors and RMT waveforms; V1/V2 transparent TX awaits reader checks; AIR has no configured TX pin route |
| Classic emulation changes and original-card synchronization | 🟢 | Persistent modified copy, original/modified selection, same-card update and verified data-block write-back, and local discard; host and simulator coverage; physical card and reader checks owed |
| Selective reading and hybrid cards | 🟢 | Technology and NFC-A family selection, matching RFAL activation, stable UID selection, separate captures for shared UIDs, and an NFC-V-only privacy shortcut; physical hybrid cards owed |
| Classic weak nested key recovery | 🟢 | Enhanced collection, on-P4 solver and separate RF verification; independent solver/PRNG/storage vectors and six-language simulator coverage; physical calibration/recovery timing owed |
| Hard/static encrypted nonce capture | 🟡 | Native per-session `.nested.log` records and explicit external-calculation result; on-device hardnested solver and Darkside are not implemented |
| DESFire public applications and files | 🟢 | Native version/settings/app/file enumeration and bounded free-access data/value/record reads; protected data requires supplied credentials; transcript and simulator coverage; physical cards owed |
| Type-4A/B NDEF content | 🟢 | Capability-container and NDEF-file selection, normal/extended lengths, ISO-DEP TX/RX chaining/WTX and APDU retries; B uses the owning RFAL worker; physical cards owed |
| Type-4A NDEF emulation | 🟢 | Read-only NFC Forum application over the shared ISO-DEP target with CC, NLEN, retransmission and chaining. Physical readers owed |
| Type-4B NDEF emulation | 🔴 | NFC-B target needs a verified custom RF path. ST25R3916 native target modes cover NFC-A and NFC-F |
| NDEF interpretation | 🟢 | Chunked and unchunked Text, URI, Smart Poster, vCard, Wi-Fi WSC, Bluetooth Classic/LE OOB, Android Application Records, text/JSON, URI lists, iCalendar, Smart Poster target metadata and Connection Handover Request/Select in the memory view on Type-2, Type-4A/B, Type-5 and formatted Classic. Independent host vectors and simulator coverage. Unsupported record types remain raw |
| Selected ISO 7816 files | 🟢 | Explicit AID/file selection, public EF.DIR enumeration and optional single ISO VERIFY on stable NFC-A/B identities. Transparent/record reads, host transcripts and simulator coverage. Passport and ID card BAC and PACE (ECDH-GM/AES-128 with CAN or MRZ) read EF.COM, the TD3/TD1 holder's fields (DG1), JPEG and JPEG 2000 portraits (DG2), Passive Authentication (EF.SOD against the Spanish CSCAs) and Chip Authentication (DG14), all on host vectors. **Owed:** on-air DNIe/passport reads — the V1 keyboard reader's small hinge antenna reaches a DESFire EV3 only at one spot directly over it; a DNIe read there and on AIR is pending. ISO/IEC 39794-5 facial records are pending |
| DESFire authenticated content | 🟢 | D40/EV1 and AES EV2 supplied-key sessions, plain/MAC/encrypted reads; independent wire vectors, native-file and simulator coverage; physical cards owed |
| DESFire verified writes and application emulation | 🟢 | EV2 standard/backup range writes to the original UID with MACed commit/abort and read-back. Read-only target serves captured public and protected files with supplied keys for one AID. D40 DES/2K3DES, EV1 DES/2K3DES/3K3DES/AES and AES EV2 First/NonFirst; NonFirst retains the transaction identifier and command counter. Host vectors and simulator coverage. Physical card and reader checks owed |
| Transport card summaries | 🟢 | Twenty-nine profiles across Classic, Ultralight, DESFire, ST25TB, FeliCa and ISO 7816. Captured purses, counts, dates and identifiers appear in the transport view on reads and native saves. Supported Calypso captures include public contract validity and recent event times, plus Navigo ticket counts and Rav-Kav balance where readable. Host vectors and simulator coverage; physical cards owed ([NFC](apps/NFC.md)) |
| Other card profiles | 🟢 | Aime, Banapass, Amusement IC (Lite-S), Skylanders, Disney Infinity, Gallagher, HID, H World, Saflok, Onity, VingCard, HI!, All-In-One, Microel, MiZIP, WashCity and MyKey. Host vectors and simulator coverage; physical cards owed |

The NFC reading baseline is Flipper's official
[Reading NFC cards](https://docs.flipper.net/zero/nfc/read) page and its linked
[password-unlocking workflows](https://docs.flipper.net/zero/nfc/unlock-with-password).
The implemented protocol subset above does not establish full parity with that
baseline. These gaps are distinct from the physical checks recorded above:

| Reading-baseline gap | State | Present behavior and required coverage |
|---|---|---|
| Protected operator records | 🟡 | Barik requires a verified fingerprint and layout. Protected tickets for CRTM Madrid and T-mobilitat remain uninterpreted |

Classic Mini/1K/4K dictionaries, Ultralight/NTAG public and supplied-key reads,
Ultralight C dictionary search, DESFire public files, NFC-A identity,
ISO15693/SLIX and ST25TB capture have implemented paths. ST25TB's six native
models require per-model physical checks. Native files and listener command
vectors do not establish on-air interoperability.
Type-4A/B content and supplied-key DESFire D40/EV1 reads extend the cited reading
baseline. Darkside and an on-device hardnested solver are outside
the requested scope.

### Sub-GHz (CC1101, LR2021 or SX1262)

| Item | State | Notes |
|---|---|---|
| Radio bring-up, RMT capture, listening (CC1101) | ✅ | Chip version 0x14; edges reach the decoders |
| LR2021 receive backend | ✅ | Without the keyboard, the OOK slicer runs on the LR2021's own CPU (Patch RAM program, no sample lost, ~5 % of the bus, a quieter floor than streaming) and feeds the same decoders; the raw I/Q stream and the P4 slicer are the fallback, and decoded a real remote live on V1 (SUBGHZ §8). FM238 and FM476 are sliced on the P4 from the 250 kS/s stream, decoded on V1 down to −100 dBm from the CC1101 (§8.6). Owed: a real remote through the on-chip slicer, and a real FM one |
| SX1262 receive and send (V1 AMOLED SKU) | ✅ on V1 | Without the keyboard, the P4 slices the SX1262's RSSI (~12,000 reads/s) into the same decoders (SUBGHZ §8.5): Nice FLO and CAME / HT12X remotes decoded in Listen, and the detection assistant finds the Nice on 433.92 MHz. Send keeps the carrier on and parks it on 869.525 MHz in the gaps (433.92 MHz at 10 dBm for 868 MHz sends): the LR2021 decodes it on 433.92 and 868.35 MHz, and a ceiling fan answers a saved CAME/HT12X remote. Range and other remotes' receivers not measured |
| LR2021 transmit | 🟢 | AM presets on the chip's OOK modem, FM presets from the synthesizer written by the chip's CPU (runs timed within 0.01 % on V1), I/Q (ROM `0x0293`) for lists over 4,096 runs; on-air decode of both by a CC1101 owed |
| `.sub` files (Flipper format) | ✅ | Read and written; round-trip host test |
| Frequency analyser | ✅ on V1 | 35-channel plan with a floor per channel; LoRa at 869.6 MHz found within a sweep |
| Decoding a static-code remote from the air | ✅ | A fixed-code remote decoded and named on V1 |
| Replay opening a real receiver | ✅ | The replayed signal opened a real door |
| Remote library, detection assistant, RAW laboratory | ✅ | Named remotes and buttons, guided acquisition in the 434 MHz band, RAW decoding on a worker; host and simulator checks, and confirmed working on hardware |
| Integrated interface | ✅ simulator | Remotes/Capture/Files navigation, direct send with inline feedback, fixed landscape actions; both panels/orientations |
| Rolling-code families (Keeloq keystore), `bin_raw` | — | Keystore cannot be shipped |

### Espectro

| Item | State | Notes |
|---|---|---|
| 2.4 GHz occupancy (nRF24L01) | ✅ | Wi-Fi channels and BLE advertising channels visible, hard edge at the ISM band top; 29.5 / 22.1 / 8.9 Hz sweep rates |
| Sub-GHz power (CC1101) | ✅ on V1 | 315 / 433 / 868 / 915 spans and a 281–962 MHz panorama with a broken axis (3.7 sweeps/s); a T-Deck message shows at 869.55 MHz. **Owed:** a remote on 433.92, sensitivity at the panorama's edges |
| LR2021 (no keyboard) | ✅ on V1 | 2.4 GHz in dBm (20 sweeps/s), 87.5–1500 MHz panorama (4.0/s), 1.5–2.74 GHz (4.3/s), fine spans 10.5–26.4/s; Meshtastic lent and given back; 55–75 ms LVGL frames viewing, 28 ms paused (ESPECTRO §8) |
| SX1262 (V1 AMOLED SKU) | ✅ on V1 | 100–1100 MHz panorama in 2.5 MHz steps under a 467 kHz filter (7.0 sweeps/s, gaps between steps), fine spans 14.1–26.3/s; 100–1300 MHz locks; no 2.4 GHz, occupancy or zoom; Meshtastic lent (ESPECTRO §8.6). **Owed:** a sent frame seen after the give-back |
| 2.4 GHz occupancy (LR2021) | ✅ on V1 | The nRF24's view from the LR2021's dBm: busy above −64 / −72 / −80 dBm, 126 channels at 17.2 sweeps/s; peak ~11 % at −80, 5.4–5.8 % at −64 (ESPECTRO §8.5) |
| Wi-Fi layer | ✅ on V1 | The networks `svc_scan` holds, over every 2.4 GHz plot (occupancy on either radio, the LR2021's dBm) and in the telemetry; never by scanning |
| Co-processor SDR (C6) | ✅ on V1 | Espectro's "Co-processor SDR" band: the C6's RF dump engine (register knowledge from ESPARGOS/esp-sdr; the code is ours) in `RID_LINK_MODE_SDR`, bursts of 4,092 I/Q samples turned into a 1850–2700 MHz sweep in dBFS on the P4 (2048-point FFTs). Capture width 40 / 20 / 10 MHz (80 MS/s code 12, 40 MS/s, 16 MS/s code 60) and range full / ISM / B1 / B7; fixed gain index 60. Measured on both V1s: 1.5 sweeps/s over the whole range, 11.8 / 7.2 / 3.9 on ISM; an nRF24 carrier read on its own step; the receiver listens again 0.6 s after leaving (ESPECTRO §10). **Owed:** 2700–2920 MHz against a reference; the refusal while the Wi-Fi station is on, seen on a board |
| Co-processor SDR (C5) | ⛔ no board | TODO: the C5's dump-engine registers, LO and range (esp-sdr reports 2200–2650 and 5180–5800 MHz, not measured here). The source is offered only where the co-processor says it can capture |
| Zoom: on-chip FFT (LR2021) | ✅ on V1 | lr2021-re's Patch RAM program: 256 bins over ±125 / ±62.5 kHz, overlapped single-segment FFTs at 419 / 400 a second, ~26 rows/s; filter ±50 kHz hatched; a move is the frequency alone (<1 ms, first row ~42 ms), a new span or the other path reloads (~150 ms); Meshtastic lent (ESPECTRO §9). **Owed:** the 869.5 MHz 30 kHz-spaced lines' source |

**Owed:** V2's and the AIR's LR2021; the CC1101
sweep's priority on hardware.

### Walkie Talkie (LR2021, SX1262)

✅ **V1's SX1262** sends to and receives from an analogue walkie-talkie from the
card app, CTCSS 01 included when sending, with more background noise than the
LR2021 when receiving ([WALKIE.md](apps/WALKIE.md) §4). **Owed:** range.

✅ **Validated on V1 + LR2021 hardware and field-tested** against analogue
PMR446 walkie-talkies: 16 channels, CTCSS, squelch, time-out. The transmit path:
GFSK at 446.08125 MHz, 100 kbit/s, ±2.5 kHz, a 1-bit sigma-delta stream through
the TX FIFO with no underflow. Receiving runs on the LR2021's own CPU (channel
filter and discriminator; the P4 reads 15.6 kS/s of audio): on V1, no sample
lost, core 1 82 % free, a real walkie heard with the app open; the P4's I/Q path
remains as the fallback. **Owed:** ERP and harmonics (no RF instrument),
DCS (no independent vectors), V2/AIR radio and audio hardware checks
([WALKIE.md](apps/WALKIE.md)). An external app since section E: installed
from the card, not carried by the firmware.

### Air traffic — `app_traffic`, `svc_air`

🟡 **One app for Remote ID, ADS-B, FLARM, ADS-L and FANET** on every board
([TRAFFIC.md](apps/TRAFFIC.md)). Remote ID keeps its own switch; the LR2021
receives one of ADS-B, FLARM and ADS-L, or FANET, chosen from the app's sheet,
Settings › Air traffic or the Traffic tile, for the session. FSK and LoRa
measured exclusive on V1 (a LoRa beacon at −48 dBm: 11–15 packets per 40 s
held in LoRa, 0–1 held in FSK). FLARM/ADS-L/FANET decoders host-tested
against SoftRF and the EASA ADS-L specification; the 868 MHz screens checked
in the simulator on constructed packets, Maps included. **Owed:** any FLARM, ADS-L or FANET
packet received on air (a field test at a gliding or paragliding site); FLARM
positions are encrypted and not decoded.

### ADS-B on the LR2021 — `adsb`

🟡 **Running on V1 + LR2021**: the LR2021's OOK engine at 2 Mchip/s with the
Mode S preamble as its detector pattern. Indoors with an external antenna,
90 CRC-clean frames from 3 aircraft in 60 s and positions from even/odd pairs;
outdoors, the internal antenna hears 1 aircraft at 15 frames/min and an external
one 12 at 350 frames/min. The aircraft and airline database downloads on the
board over Wi-Fi (572,397 records, matched against an independent parser) and the
list shows registrations, types and airlines. Decoder host-tested against pyModeS
and *The 1090 MHz Riddle* vectors ([TRAFFIC.md](apps/TRAFFIC.md) §8). The LR2021's own
CPU drops the noise detections before the P4 sees them: on V1 the same frames
as the P4 polling every detection (483 vs 459 in alternating windows), with
core 1 98 % free instead of 2 %. **Owed:** V2's LR2021; whether the download's
32–86 kB/s is the network or the card; sensitivity (the detector fires 500–1,900
times a second on noise); the battery current saved (not measured).

### ADS-B on V1's SX1262 — `board_sx1262_adsb`

🟡 **Works, very low reception**: antirez/sx1262-adsb's in-radio RSSI sampler
and its decoder, vendored verbatim, feeding the same `svc_adsb` table
([TRAFFIC.md](apps/TRAFFIC.md) §8.7). V1 only; the V2 and AIR builds compile
none of it. On V1 at a window with an external antenna, beside an LR2021
decoding 115–466 messages a minute: 0–4 valid words a minute (7 in 272 s at
best), even in minutes when the P4 decodes nearly every capture; the replies
reach the SX1262, specified to 960 MHz and matched for 868 MHz, too weak. The
radio task's stack is in PSRAM, so a capture is read and re-armed in ~1.06 ms
on every boot; a plain task stack sometimes landed in LP RAM, where that took
4.8 ms and left the receiver deaf 22–35 % of the time. With the stack in fast
memory either way, 0–8 words a minute (14 and 14 in two 5-minute runs with it
in HP RAM, 3 and 8 in PSRAM) beside an LR2021 at 360–1,300 frames a minute:
the limit is the radio, not the P4. The decoder passes upstream's recordings
check on the host and every reference word returns through
`adsb_from_chips()`. **Owed:** outdoors with a 1090 MHz antenna.

---

## C — Codes, Contacts and Calendar

**State: ✅ on V1** · Reasoning: [ENGINEERING-NOTES §6](ENGINEERING-NOTES.md#6-codes-contacts-and-calendar)

| Round | State | Notes |
|---|---|---|
| C1 · Generate QR | ✅ | Versions 1–20, all ECC levels; Wi-Fi, note, position and contact (MECARD) |
| C2 · Read QR | ✅ | Camera preview and Gallery; 165/165 synthetic corpus images through the camera/JPEG path, 164/165 through grey (PNGs), zero false positives, scored by a host test. On V1, large transparent, cropped and palette PNGs all show their banner (scan 17–46 ms) |
| C3 · Contacts | ✅ on V1 | `/store/contacts.vcf`; vCard 2.1/3.0/4.0 import with unmodelled properties preserved, MECARD sharing; a scanned MECARD or vCard opens the editor pre-filled. On V1: import from the card, byte-identical export, a MECARD QR read from the Gallery and saved |
| C4 · Calendar events | ✅ on V1 | `/store/calendar.ics`; an RRULE subset that refuses to guess; reminders; birthdays from Contacts; `.ics` import with a summary before writing, and export; an event from a scanned code. On V1: import (UTC in summer and winter, all-day, weekly with COUNT and a reminder), byte-identical export, re-import all duplicates, a VEVENT QR saved at the right local time |

---

## U — Firmware updates

**State: ✅ on V1** · Detail: [UPDATES.md](apps/UPDATES.md)

The Updates app installs the system, the co-processor, or both from `/update` on
the microSD, identifying each file by its header (`fw_image`) rather than its
name, or downloads the newest GitHub release's system image to the card and
installs it the same way. The system image goes to the inactive OTA slot with
rollback enabled; the next boot confirms it and pushes the carried
co-processor image. Versions, releases and their assets: [RELEASES.md](RELEASES.md).

**On V1** (UPDATES §8): every path from the card — system plus co-processor,
co-processor only (pinned, surviving a reboot), system without the switch
(unpins; the boot sync pushes the carried co-processor), an older image, a
corrupt copy refused before any erase, another board's image not offered, and a
forced rollback. **Owed:** V2 and the AIR. A board gets the rollback-capable
bootloader with a full USB flash. **From the Internet** (UPDATES §7): check,
download, SHA-256 and confirmation run in the simulator against a local copy of
a release; **owed** on hardware against GitHub, which has no release yet.

---

## E — External apps

**State: 🟡** · Detail: [EXTERNAL-APPS.md](apps/EXTERNAL-APPS.md)

Apps that live on the microSD and load into PSRAM when opened, released apart
from the firmware.

| Item | State | Notes |
|---|---|---|
| Loader (`os_appload`) | ✅ | ELF from the card, code through an executable alias of PSRAM pages with the PMP left on, imports resolved only against API 2.0 (538 names, `sdk/api_symbols.csv`); 4–12 ms for the probe on V1 |
| Home tiles from manifests | ✅ | Name in six languages, colour, image icon (Home, shade, status chip), `requires` capabilities; no limit on how many |
| Resource tracking | ✅ | Leaked task, timer, top-layer object, file and heap block released on close (V1) |
| Refusals | ✅ | Missing symbol named on screen; newer API stated (V1) |
| Safe mode | ✅ | A crash while opening pauses the app; Open anyway (V1) |
| Simulator | 🟢 | Apps as host shared objects; `test/host/run_appload_ui.py` on both panels |
| App data on the card (`os_appdata.h`) | 🟢 | `/sdcard/appdata/<id>/`, whole files replaced atomically on FAT (move aside, rename, drop); every cut state and FatFs's refusing rename covered by host tests; NVS limited to the app's id; the Store's uninstall offers to delete it, Settings counts it (simulator). Walkie keeps its settings there, moved from NVS once. **Owed:** a run on V1 |
| A text from the internet (`os_http.h`) | 🟢 | One small `https://` text at a time, in the firmware's own task, dropped when the app closes; only for an app whose manifest names `internet`, which the Store shows (EXTERNAL-APPS §13). Host-tested, and in the simulator against a local server. **Owed:** a run on a board |
| Sockets, TLS and ping (`os_net.h`, `os_tls.h`) | 🟢 | The C library's TCP and UDP sockets, client and server, TLS 1.2 with the public authorities, an app's own or a pinned certificate, the network's state and ping; what an app may do is its manifest's `internet`, `lan` and `server`, shown in words by the Store and the web page, and asked again when an update wants more (EXTERNAL-APPS §14). Host-tested under the sanitizers, every screen in the simulator, and measured on V1: closing the app in the middle of any call, and what a connection costs. **Owed:** V2 and AIR |
| HTTP requests and WebSockets (`os_request.h`, `os_ws.h`) | 🟢 | Any method, headers, a body from memory or a file; the answer in memory, to a file or in pieces; kept connections, redirects, Basic authentication, the app's own certificates; messages both ways over ws:// and wss://. One task of the firmware's serves them all and the app needs none (EXTERNAL-APPS §15). Host-tested under the sanitizers against another HTTP implementation, in the simulator, and measured on V1 against public servers: speeds, six at once, both kinds of WebSocket message, and closing the app in the middle. **Owed:** V2 and AIR |
| Servers, the local network and MQTT (`os_server.h`, `os_conn.h`, `os_lan.h`, `sdk/lib/mqtt`) | 🟢 | An app's own web page, with files, forms, passwords and WebSockets; connections that need no task; the devices, services, route and ports of the local network, and being found by name; MQTT 3.1.1 with every QoS and TLS, as a library compiled into the app (EXTERNAL-APPS §16). Host-tested under the sanitizers, in the simulator, and measured on V1 against a Mac and a public broker. **Owed:** V2 and AIR |
| 2048 | 🟢 | The SDK's example game ([2048.md](apps/2048.md)): swipes on the board, game kept on the card; played by synthetic swipes in the simulator on both panels and orientations. **Owed:** a run on V1; no release yet |
| Cheat sheets | 🟢 | Twelve reference sheets, a resistor calculator and its reverse ([CHEATSHEETS.md](apps/CHEATSHEETS.md)); the logic is host-tested against the standards' vectors; installed from the card and used on V1, portrait and landscape. **Owed:** no release yet |
| wM-Bus | 🟢 | Water, heat, gas and electricity meters on 868.95 MHz ([WMBUS.md](apps/WMBUS.md)): T1 and C1 on the CC1101 or the SX1262, the LR2021 in one mode or in turns, the CC1101 and the LoRa chip at once if asked; AES mode 5, mode 7 with its CMAC and the ELL's CTR with keys from the card; OMS records and Techem's own layouts (Compact V and Vario 4.5.1 heat meters, FHKV data III heat cost allocators, MK Radio 3/3a/4 water meters, TSD2 smoke detectors), and those of Apator, BFW, BMETERS, Diehl (Izar), GWF, Landis+Gyr, Qundis, Zenner and the FM Radio 4, with their status flags; the OMS records of 110 wmbusmeters drivers' meters with their model names, status flags, phases, tariffs and compact profiles, Diehl's scrambled OMS frames, and compact frames with the drivers' formats or the ones their full frames teach. Crypto and frames host-tested against FIPS-197, SP 800-38A, RFC 4493 and wmbusmeters' published readings; every screen, both panels and orientations in the simulator. Measured on both V1 boards against the meters of a block of flats: 45–52 meters on the CC1101 and SX1262 together, 21 in 200 s on the LR2021 in turns; Techem Compact V heat meters read, Hydrometer meters behind Techem converters (mode 7) shown encrypted. **Owed:** a key to check decryption against a real meter; the other makers' layouts and the OMS drivers against a real meter (host vectors only); no release yet |
| Sensors | 🟢 | Weather stations and tyre pressure sensors on 315, 433.92, 868.3 and 915 MHz ([SENSORS.md](apps/SENSORS.md)), over `os_rf.h` PULSES and the new `pulses` capability: Flipper's Weather Station (26 OOK protocols) and TPMS Reader (38 FSK and OOK) decoders vendored verbatim, every radio of the board at once on its own band, or alternating 433.92 and 868.3 MHz; named and pinned sensors, every burst, undecoded ones saved as Flipper RAW `.sub`. Host-tested on 33 rtl_433 recordings against rtl_433's readings; every screen, both panels and orientations in the simulator. Measured on both V1 boards: the LR2021 decodes a real Nexus-TH recording sent by the CC1101, and in FSK the recordings of six tyre sensors down to −100 dBm (SUBGHZ §8.6). **Owed:** a real station or tyre heard over the air; FSK tyres on the CC1101; no release yet |
| Cell Scanner | 🟢 | The 2G cells at 900 MHz and the NB-IoT ones at 800 MHz (the LR2021), and the 4G and 5G ones between 1850 and 2700 MHz, by operator, with what each one broadcasts, its neighbour map and the spectrum ([CELLS.md](apps/CELLS.md)), over `os_rf.h` IQ (4G and 5G: V1's ESP32-C6). Receiver and decoders written from the 3GPP specifications and host-tested against an independent transmitter; every screen, both panels and orientations in the simulator. Measured on V1 indoors against real cells of three operators: 12 found, 10 read, in 5 min; and 31 of 2G and 7 of NB-IoT in 4 min. **Owed:** other countries' networks; 2G and NB-IoT on V2 and AIR |
| LoRaWAN | 🟢 | The LoRaWAN devices and networks on Europe's 868 MHz ([LORAWAN.md](apps/LORAWAN.md)), over `os_rf.h` LORA: the networks' replies on 869.525 MHz, the devices' on the three join channels, or both in turns; address, network by its prefix, counter, interval, signal, clear commands and joins, with doubtful frames told apart. Decoder host-tested against published vectors; every screen, both panels and orientations in the simulator. On V1 indoors: real replies to six devices in four minutes with the LR2021 and to seven in five with the SX1262. **Owed:** V2 and AIR; a device's own sending heard on the air; no release yet |
| Drone Detector | 🟢 | DJI drones by their DroneID on 2429.5 MHz ([DRONES.md](apps/DRONES.md)), over `os_rf.h` IQ (V1's ESP32-C6): O4 and O4+ as an encrypted identifier with its signal, O2 and O3 with model, position, height, pilot and serial number. Before that it warns of a possible drone by its video link in 2.4 GHz, with settings for it and for the channel. Host-tested against an independent transmitter; reads a Mini 5 Pro's recorded frames as an independent decoder does, and the Mini 2 and Mavic Air 2 (O2) recordings DroneSecurity publishes; every screen, both panels and orientations in the simulator. On V1: 21 bursts a second, and its button turns the Wi-Fi off and listens 2 s later. **Owed:** a flight with the app itself, the warning's times and range on the board, O2 on the board, O3 on air |
| APRS | 🟢 | Amateur radio stations and voice repeaters over LoRa-APRS ([APRS.md](apps/APRS.md)), over `os_rf.h` LORA, `os_location.h` and `os_map.h`: author, digipeater and repeater kept apart, distance and direction, weather, a layer of Maps, and what was heard kept on the card for 30 days. Decoder host-tested against the packets of Ham::APRS::FAP; every screen, both panels and orientations in the simulator, with the card taken out and a restart. On both V1 boards indoors: real stations, a weather station and a D-Star repeater, Maps and back, and the list after a restart. **Owed:** distances with a satellite fix on the board, V2 and AIR; no release yet |
| Sky | 🟢 | Sun, moon, planets, eclipses and meteor showers for the board's position, 1900 to 2100, without internet, and satellite passes from downloaded orbits ([SKY.md](apps/SKY.md)), over `os_location.h`, `os_time.h` and `os_http.h`. The engine is host-tested against the US Naval Observatory, NASA's eclipse catalogues, JPL Horizons and SGP4's published vectors; every screen, both panels and orientations in the simulator. Runs on V1, tried by hand, without the satellites. **Owed:** the satellites' download and search on a board, its speed there and the position from a real fix, measured; no release yet |
| FM radio | 🟢 | Broadcast FM on the LR2021 ([FM.md](apps/FM.md)), over the new `os_fm.h` and capability `fm`: a player, a search of the band, station name, type and text by RDS, and favourites. Demodulator and RDS host-tested against an independent station encoder, and the RDS read from 23 recordings made on V1; every screen, both panels and orientations in the simulator. On V1 with an external antenna: 30 stations found in 114 s with their names where they came, no cut in the stream, an alarm over it and back, the radio given back on close and the same free memory after reopening. **Owed:** V2 and AIR; hours of play; a run of the released package |
| DECT Scanner | 🟢 | The bases of cordless phones ([DECT.md](apps/DECT.md)), over `os_rf.h` IQ (V1's ESP32-C6): the list with names kept on the card, one base's signal to walk with, what it announces and the ten channels. Receiver host-tested against an independent transmitter written from the standard; every screen in six languages, both panels and orientations in the simulator. On V1: 9 neighbours' bases in 45 s, a followed one read 6 to 10 times a second, gain steps measured, and walking up to one and turning the Wi-Fi off from the app both work. **Owed:** a run of the released package |
| Signed packages (`.aeapp`) | ✅ | Ed25519 over a domain tag and SHA-512, checked on every open against keys built into the firmware; tampered and untrusted packages refused with their screens (V1, simulator); RFC 8032 and OpenSSL cross-checks |
| SDK | 🟢 | `aether-sdk-<api>.tar.gz` on each release: headers, flags, tools; the probe builds byte-identical outside the repository |
| Separate release | 🟢 | `apps/`, its own release-please and `apps.yml`; CI builds and packs every app. The first-party key is in `trusted_keys.txt`; signing runs in the `release` environment (`AETHER_APP_KEY`, `main` only) and waits for approval; no app is released yet |
| Walkie as an external app | 🟢 | Out of the firmware (−33 KB on V1), built from `apps/walkie/`; signed package loads on V1 in 78–82 ms and receives, heap unchanged over repeated opens. Transmit from the external build not yet keyed against a hand-held; not yet released |
| Radio for apps (`os_rf.h`) | 🟢 | PACKET receive on the LR2021, SX1262 and CC1101, a session per radio at once; wM-Bus T1/C1 frames from the LR2021's modem and from the firmware's decoder on the SX1262 and CC1101 (T1 and C1 together); capabilities `radio` and `wmbus` ([RADIO.md](RADIO.md)). IQ: raw bursts from V1's C6 at 80/40/16 MS/s, 1850–2700 MHz, up to 16 384 samples (the long mode restarts the co-processor), timed on its 16 MHz clock (`os_rf_iq_at`), capability `iq` (RADIO §5, ESPECTRO §10.5). PULSES (in 1.3, no new names): OOK level runs from all three sub-GHz radios (FSK too on the CC1101 and the LR2021) cut into bursts by a learned-floor squelch, for rtl_433-style decoders in apps (RADIO §6); measured through the API on both V1 boards, each radio decoding the other board's Nexus-TH frame 5 of 5 at 433.92 MHz (the LR2021 needs `pulse_min_us` against its slicer's chatter). Measured on both V1 boards through the API: real C1 and T1 meters on all three radios at once, the decoder's frames byte for byte the modem's, 255-byte packets SX1262 and CC1101 clean. **Owed:** PULSES FSK from a real transmitter; the LR2021's generic FSK receive of the SX1262's packets (corrupt from byte ~60, cause not established); format B from a real meter |
| LoRa for apps (`os_rf.h` LORA) | 🟢 | Receive on any frequency, bandwidth, sync word and polarity, four spreading factors at once on the LR2021 and one on the SX1262 ([RADIO §7](RADIO.md#7-lora-packets-of-other-lora-networks)). On both V1 boards with external antennas: real LoRa-APRS stations at 433.775 MHz and downlinks at 869.525 MHz, Meshtastic back on close. **Owed:** V2 and AIR |
| Position and Maps for apps (`os_location.h`, `os_map.h`) | 🟢 | The board's position for an app that names `gps`; up to 512 points as a layer of Maps, kept on the card, with a card that leads back to the app ([EXTERNAL-APPS §12](apps/EXTERNAL-APPS.md#12-an-apps-points-on-maps)). Simulator, both panels, and both V1 boards: the layer written, shown, there after a restart without opening the app, and its card's button and Back returning to it. **Owed:** a satellite fix through the API (indoors it only searches); V2 and AIR |
| Serial file service and web store | 🟢 | Access allowed on the screen; browse, copy, rename, delete and install over UART0, atomic writes, apps re-read without a restart; 3 Mbaud negotiated: 1 MiB at 280 KiB/s written and 162 KiB/s read on V1, byte-identical. One device page (`npm run web`, Pages `device/`) with one connection for System, Apps (catalogue by category, signature checked in the browser) and Files; file tabs connected and used on V1 in Chrome. Archive tab (remotes, NFC cards, key dictionaries, import) used on V1 in Chrome, and run against an in-memory card holding Flipper Zero's reference files. Installed vs newest Aether, Update everything (apps, then Aether, the port lent to the flasher and taken back) and the first-install path checked in the simulator; the device installs a system image sent over USB by itself, with the question and progress on its screen: run on V1 with `filesvc.py` (37–47 s, the new image confirmed, a cancel and a cut leave the running system), in the simulator, and the page against a simulated device; from the page on a board, and over Bluetooth, not yet run. V2 and AIR not run ([FILE-SERVICE.md](FILE-SERVICE.md)) |
| File service over Bluetooth LE | 🟡 | A GATT peripheral on the co-processor relayed over `rid_link`, visible only while Settings › Bluetooth › Connect a computer or phone is open; LE Secure Connections with the passkey on the screen, peers remembered on the co-processor and listed by their own name with Forget and Forget all; access without a question; Connect over Bluetooth on the device page. On V1 with Chrome on macOS: paired, reconnected without the code, access taken by the page, copies to the card at about 30 KB/s (MTU 247, 2M PHY, 30 ms interval). Android, V2 and AIR not tried; first installs stay on USB ([FILE-SERVICE.md](FILE-SERVICE.md), [COPROCESSOR §7.4](COPROCESSOR.md)) |
| Store app on the device | 🟢 | Reads `catalog.txt` from Pages, installs and updates over the network with length, SHA-256 and signature checked before the package replaces anything; Home picks the app up at once. Installed apps listed and uninstalled offline, with their data if asked (simulator). Update, untrusted and tampered refusals checked on V1 over Wi-Fi against a LAN catalogue, and with Update all in the simulator on both panels; not yet run against Pages, where no app is published ([STORE.md](apps/STORE.md)) |
| Third-party apps | 🟢 | Published by pull request into `apps/` and signed with the project key at release ([publishing](sdk/publish.md)). The build holds an app to its manifest's `api` (no import newer than it); CI holds the API table to its version (`check-api-table.mjs`, 11 host cases); an older-major app says so on its screen (simulator, both panels). An app written outside the repository and built with only the SDK tarball and the toolchain opened on V1 from an unsigned directory installed by `filesvc.py install`. No outside app published yet |

---

## Cross-cutting

| Concern | State | Notes |
|---|---|---|
| Memory | ✅ | Large static buffers in PSRAM (`EXT_RAM_BSS_ATTR`); `SPIRAM_MALLOC_ALWAYSINTERNAL=0` keeps the DMA-capable heap at ~56 KB free |
| Task layout | ✅ | Audio above LVGL on core 0; radio workers never on the LVGL task |
| Idle wake-ups | ✅ | LVGL tick from a callback, slower polls while dark |
| UI conformance | ✅ | `--audit-touch` (96 px targets) and `--audit-fonts` in the smoke run |
| Licensing | ✅ | All fonts OFL/Apache; no third-party data tables shipped |

---

## Out of scope (decided)

- **MQTT** and all Meshtastic features that hang off it; remote administration,
  store-and-forward, range test, canned messages, ignored nodes, compressed text.
- **IEEE 802.15.4 capture**, Thread border router, Matter controller.
- **Persisting Remote ID history to flash** (aircraft live in RAM by design).
- **IPv6 host discovery** in the Network app.
- **Encrypting stored secrets** (Wi-Fi passwords, Meshtastic keys, the lock PIN)
  and **secure boot**. Both burn eFuses, and people must be able to change
  firmware on their board. Secrets are stored unencrypted, and any signed or
  unsigned image boots.
- Contacts sync, photos, groups; CalDAV and multiple calendars; telephony.
- **CJK and Cyrillic scripts**: they would need per-language fonts on the card
  (ARCHITECTURE §7.2).

## Backlog

- LR2021 on V2 and the AIR.
- Co-processor SDR on the C5 (V2, AIR): its dump engine, LO plan and real range, measured against a reference transmitter.
- LoRa IRQ servicing on V2's (GPIO 5) and the AIR's (GPIO 2) direct line; packet loss in bursts and a soak (MESHTASTIC §1.1).
- AXP517 battery/charging on V2/AIR: pack/cable/full states, current, NTC protection, charge termination and V2's EX_VBAT selector; V2 fixed/PPS contracts with real chargers.
- ES8389 (V2) and ES8390 (AIR) audio on hardware: playback at 44.1/48/16 kHz, capture, volume range, start-up pops, AIR speaker polarity; then the volume keys and lateral panel.
- AIR NFC read/write/emulation and RFAL/Flipper handoff on hardware.
- V2/AIR front LED polarity, visibility, current and screen-off reminders.
- V2 USB Ethernet topology, DHCP/DNS/traffic, Wi-Fi route fallback, Type-A power, PD charging and USB shutdown; Type-A MSC/HID and Type-C OTG.
- Power-off charging screen; double-tap to wake.
- Classic weak nested recovery on physical cards; Classic transparent TX route on AIR.
- AIR infrared RX/TX, carrier, range and long AC frames on hardware.
- The AIR's RX8130CE on hardware: set, read back after a reboot and after a power-off, and how long its backup supply lasts.
- Infrared on V2, once LILYGO publishes the final schematic and pins.
- Cellular service through the AIR's nRF9151; its GNSS path on hardware.
- Network discovery coverage and latency on V1 Ethernet and hosted Wi-Fi.
- exFAT detection on a card that does not mount (MESHTASTIC §7).
- Joining a hidden Wi-Fi network on hardware, against an access point with its SSID hidden (WIFI §3.4).
- Firmware update from the Internet on hardware, against a published GitHub release.
