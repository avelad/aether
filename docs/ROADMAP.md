# Aether — Roadmap and status

**Status as of 2026-10-14.** This file is the single source of truth for what is
finished and what is not. If another document disagrees with it, the other
document is stale.

It records **status only**. The reasoning behind each decision lives in the
topic documents linked from each section and in
[ENGINEERING-NOTES.md](ENGINEERING-NOTES.md); how the system is built is
[ARCHITECTURE.md](ARCHITECTURE.md); what each app does and cannot do is
[apps/README.md](apps/README.md).

### How to read the status markers

| Marker | Meaning |
|---|---|
| ✅ | **Verified on hardware** (T-Display-P4 V1), or fully verifiable off-device and verified there |
| 🟢 | **Built**; host tests and/or simulator pass; the hardware check is still owed |
| 🟡 | **Partial**: in use, with named items outstanding |
| 🔴 | **Not done** and owed |
| ⛔ | **Blocked** on hardware this project does not have |
| — | Decided against; see [Out of scope](#out-of-scope-decided) |

"Verified" names what was checked and against what. A build that compiles, or a
simulator run, is never recorded as hardware verification.

---

## Summary

- **The V1 board is the daily test platform.** It arrived on 2026-08-17 and has
  run every image since. The shell, the core apps, the co-processor link, Remote
  ID, Wi-Fi, NFC, Sub-GHz, the 2.4 GHz scanner and the keyboard accessory have
  all been exercised on it. Meshtastic interoperates with a stock T-Deck
  (firmware 2.7.26) on SFNarrow; the v2 features were checked against it on
  2026-09-30 and QR links on 2026-10-06; our position broadcast has reached
  another Aether, and a stock receiver is what remains.
- **Every assumption that could have invalidated the architecture has been
  answered** (Phase 7.2): the SDIO link coexists with the microSD, the co-processor
  switches modes without a reboot, and the SKY13453 antenna switch concerns only
  LoRa.
- **V2 and AIR build but have never run.** Neither board has been officially
  released by LILYGO yet, and no board of either is available.
  V2 now shares V1's LR2021 backend and AIR has an LR1121 backend (both
  built, on-air checks owed). The driver initializes both boards'
  AXP517 and ES8389. Aether's AXP517 battery reporting is built and host-tested;
  Charging policy is also built on both, with PD/PPS negotiation on V2;
  AIR has no declared high-voltage PD profile. ES8389 audio remains pending.
  AIR's nRF9151 GNSS and infrared paths are built, never run; its cellular
  side awaits integration (Phase 8). Infrared uses the P4's RMT with Flipper
  codecs, `.ir` learn/replay and universal libraries; AIR hardware checks are owed.
  Its onboard NFC, haptics and GPIO 11 power-key paths are now built,
  with hardware checks still owed.
- **The largest open debts:** complete the power budget and extend the soak
  run beyond the recorded 95 min and 3 h 10 min passes on V1; Meshtastic's
  position broadcast still needs a stock receiver to show it.

---

## Targets

| Target | Build | Hardware | Image (app slot 6 MiB) | Notes |
|---|---|---|---|---|
| **T-Display-P4 V1** (`t_display_p4`) | ✅ | ✅ in daily use | 5.11 MB · 19 % free | Test unit: ESP32-P4 rev v1.0 (pre-production), RM69A10 AMOLED 568×1232, SX1262, keyboard accessory. Driver also detects HI8561, LR2021 and QMI8658 + QMC6309 variants; a second V1 (HI8561 TFT + LR2021) boots Aether and its LR2021 talked to a stock T-Deck on 868 MHz both ways (HARDWARE §V2 radio note, 2026-10-19); the QMI8658 + QMC6309 check is owed |
| **T-Display-P4 V2** (`t_display_p4_v2`), not yet officially released | ✅ | ⛔ no board | 5.28 MB · 16 % free | C5, LR2021, AXP517, ES8389, BHI260AP + QMC6309; panel choice and keyboard accessory. See Phase 9 |
| **T-Display-P4 AIR** (`t_display_p4_air`), not yet officially released | ✅ | ⛔ no board | 5.60 MiB · 7 % free | C5, HI8561 TFT, LR1121, AXP517, ES8389, BHI260AP + QMC6310N, onboard NFC and nRF9151. NFC is included without a keyboard gate; Sub-GHz and Espectro are excluded. See Phase 8 |
| **Co-processor ESP32-C6** (`coproc_c6`) | ✅ | ✅ on V1 | 985 KB · slot 1.875 MB | Version `1.0.0` (`coproc/firmware/version.txt`); pushed by the P4 at boot when its version differs |
| **Co-processor ESP32-C5** (`coproc_c5`) | ✅ | ⛔ no board | 1.03 MB · slot 1.875 MB | Same tree, dual-band channel plan |

Toolchain: **ESP-IDF 5.5.5**, **LVGL 9.6** (no deprecated API in use), LILYGO
`lilygo_device_driver` **`b1e4cea`** with `cpp_bus_driver` `acf1ba2` (the pair
LILYGO's own `lilygobox-espidf` pins). Image sizes are from the 2026-09-30
builds.

---

## Status at a glance

| Phase | State | Outstanding |
|---|---|---|
| [0 · Platform, build and bring-up](#phase-0--platform-build-and-bring-up) | ✅ | V1 power-button GPIO; V2/AIR power-key hardware checks and boot time |
| [1 · OS shell](#phase-1--os-shell) | ✅ | AMOLED sleep vs. blank measurement |
| [2 · Core apps](#phase-2--core-apps) | 🟡 | Compass on the other IMU variants |
| [3 · GNSS and offline maps](#phase-3--gnss-and-offline-maps) | ✅ | Remote ID track polyline from a real aircraft |
| [4 · Online maps](#phase-4--online-maps) | ✅ | — |
| [5 · Co-processor, Remote ID, Wi-Fi, Bluetooth](#phase-5--co-processor-remote-id-wi-fi-and-bluetooth) | 🟡 | Tracker alert from a tag separated from its owner |
| [6 · Meshtastic](#phase-6--meshtastic) | 🟡 field testing | Our position on a stock receiver; LR2021 on air on V2 (V1 sub-GHz done 2026-10-19, 2.4 GHz owed); LR1121 on air on AIR; IRQ servicing on V2/AIR and a soak |
| [7 · Integration, field test and soak](#phase-7--integration-field-test-and-soak) | 🟡 in progress | Soak run; the rest of the power budget |
| [8 · T-Display-P4 AIR](#phase-8--t-display-p4-air) | ⛔ | No board; battery/charging, LoRa, NFC, nRF9151 GNSS and infrared hardware checks owed; audio and cellular integration pending |
| [9 · T-Display-P4 V2](#phase-9--t-display-p4-v2) | ⛔ | No board; verify battery/charging/PD and shared LR2021 path; integrate audio, LED and USB host; verify volume keys once audio is available |
| [K · Keyboard-accessory radios](#k--keyboard-accessory-radios) | 🟡 | NFC emulation vs. a reader; T2T / NFC-V / ST25TB writes |
| [C · Codes, Contacts, Calendar](#c--codes-contacts-and-calendar) | ✅ on V1 | — |
| [U · Firmware updates](#u--firmware-updates) | ✅ on V1 | Card update and rollback on V2/AIR; update from the internet |

---

## Phase 0 — Platform, build and bring-up

**State: ✅** · Detail: [HARDWARE.md](HARDWARE.md), [BUILD-AND-FLASH.md](BUILD-AND-FLASH.md), [sim/README.md](../sim/README.md)

| Item | State | Notes |
|---|---|---|
| Board bring-up (V1) | ✅ | Display, touch, microSD (4-bit), fuel gauge, Ethernet, camera, codec, IMU, GNSS, SX1262, keyboard accessory. Two first-boot faults fixed: panel woken after the DPI stream, and three stack frames larger than their tasks |
| Multi-target build | ✅ | `npm run build` clean-builds V1, V2, AIR, C6 and C5 into `dist/`, including the microSD update files |
| Web flasher | ✅ | `npm run flasher`; several devices at once; card update files; verified P4 flash backup; measured V1 UART profile at 921600 (BUILD-AND-FLASH §2.7) |
| Documentation site | ✅ | `npm run docs` renders `docs/` and the repository READMEs as a local website, read-only over the Markdown sources |
| Partition table | ✅ | Two 6 MiB OTA slots, 128 KB NVS, 3.8 MB LittleFS `storage`. Rollback enabled |
| LILYGO driver | ✅ | Vendored as submodules at `b1e4cea`; two local patches in `tools/patches/` (AIR SPIFFS include, I2S ring note; the OV2710 alternate-address patch was dropped 2026-10-01). Pin history: [HARDWARE §7](HARDWARE.md#7-the-lilygo-driver-pin-history) |
| Host unit tests | ✅ | 49 suites in `test/host/` (`test/host/run.sh`) |
| Simulator | ✅ | Full UI on SDL; `--smoke`, `--audit-fonts`, `--audit-touch` and per-app scripted suites ([sim/README.md](../sim/README.md)) |

**Open**

- **Boot time on V2 and the AIR.** V1's driver init went from 5.18 s to 1.43 s
  on 2026-10-03 (GNSS identified on first use, driver logging at WARNING;
  HARDWARE §0) and `app_main()` returns at 4.5 s. V2 and the AIR still run
  `Init(kSync)`, unmeasured. `kAsync` was not adopted: HARDWARE §0 says why.
- **V1 power button.** The GPIO is still unconfirmed on V1
  (`OS_POWER_BUTTON_GPIO` is −1 there, so the long-press power menu is
  unreachable by button); V2 uses GPIO 11 from the driver's config.
- **V2/AIR power button hardware checks.** Both use the driver's GPIO 11,
  active-low; short press toggles the screen and long press opens the power
  menu. The state machine is host-tested; neither board has been checked.
- Power-off charging screen (LILYGO's `InitMinimal()` path) — not designed.

---

## Phase 1 — OS shell

**State: ✅** · Detail: [ARCHITECTURE.md](ARCHITECTURE.md), [UI-DESIGN.md](UI-DESIGN.md), [APP-PATTERN.md](APP-PATTERN.md)

| Item | State | Notes |
|---|---|---|
| App framework (`os_core`) | ✅ | Registry, lifecycle, navigation stack with Back/Home controls (no global back gesture), gates (`needs_*`, `wants_*`, `needs_keyboard`, `present`) |
| Shell layout (UI-DESIGN §4) | ✅ | 48 px status bar with title, 96 px navigation bar in portrait, 96 px rail in landscape, rounded-corner safe area; V1 TFT camera hole: 88 px two-ear status bar in portrait, home at the rail's lower end in landscape (UI-DESIGN §4) |
| Shared components | ✅ | `os_modal` (every modal; enforced by a grep gate), `os_empty`, `os_list` (virtualised rows), `os_swipe`, `os_busy`. `os_actionbar` measured and deliberately not built |
| Home | ✅ | Grid sized per orientation (four columns portrait, eight landscape), paged when it overflows, drag to rearrange (order stored by app id), status-bar date |
| Notifications | ✅ | Shade, banners with body, per-app mute, aggregated per-app cards, sound and vibration by ringer mode (four modes) |
| Control centre | ✅ | Ringer, radio toggles and brightness; volume slider on V1 only (V2/AIR use physical keys and the lateral panel) |
| Lock screen | ✅ | Information screen first; swipe unlocks or opens a separate 6-digit PIN keypad; private notifications; touch/accessory entry; sleep cancels attempts and wake returns to information |
| Power and screen (`os_power`) | ✅ | Auto-off, wake locks, brightness; battery screen with live draw, voltage, temperature and health; charging vs. plugged-in vs. battery switched off |
| Input | ✅ | On-screen keyboard with six per-language layouts and accent popovers; field-specific sentence capitalization on touch and accessory keyboards; numeric keypad; multiline; explicit focus except attached physical-only entry; keyboard viewport and covered-view isolation; clipboard; colour emoji OS-wide (three picker pages) |
| Keyboard accessory — input | ✅ | Detection by GPIO with hot-plug, key matrix into the focused field, Tab/Backspace/arrows with repeat, arrows move a ring between controls outside a field (Enter presses, Esc goes back; checked by hand on V1 across the apps, Meshtastic included, 2026-10-06), logo key → Home, mic key → Recorder, rotation override, backlight, three status LEDs (radio activity / modifiers / off) |
| Rotation | ✅ | Auto and fixed angles; touch transformed; keyboard override restores the user's choice on unplug |
| i18n | ✅ | Six languages (ES, EN, FR, DE, IT, PT); per-app catalogues; `--audit-fonts` checks every label |
| Settings | ✅ | Sectioned home; display, date/time (SNTP, GNSS, DST-aware zones), battery, network, sensors, storage, notifications, keyboard, lock, language, about, factory reset |
| First-boot setup | ✅ | Language, device name, lock screen |

**Open**

- Whether `SetScreenSleep()` saves meaningfully more than blanking on the AMOLED
  (HARDWARE §3) — not measured.
- Keyboard detach detection while a key is pending (the detect line doubles as
  the TCA8418 interrupt).

---

## Phase 2 — Core apps

**State: 🟡** · Detail: [apps/README.md](apps/README.md)

| App | State | Notes |
|---|---|---|
| Camera | ✅ | CSI preview through the PPA at the applied rotation, hardware JPEG capture at 1280×720 (LILYGO's mode), QR scanning of the preview. Startup checked on V1 over cold boots and fast close/reopen cycles (2026-10-01). No full-frame CPU copy per frame (the core-1 watchdog, 5–6 fps → ~10 fps) and a failed sensor stream-off no longer leaves the CSI DMA running (the reopen crash): 80 open/close cycles and two 5-minute soaks on V1, no panic or watchdog (2026-10-02). Open: an SCCB write to the sensor sometimes fails ~1.6 s into a session, and once (of ~80) the sensor then came back sending a data type the ISP rejects, which IDF logs from its interrupt until the interrupt watchdog fires. 180°/270° with the keyboard fitted not yet held |
| Gallery | ✅ | Folder mosaic, horizontal swipe viewer, file info and confirmed delete; QR action only for a detected code. Decode/fit/scan workers and 24-slot thumbnails. V1 AMOLED measured 2026-10-14: maximum JPEG UI pass 481 → 118 ms portrait, 469 → 230 ms landscape; 1480 px RGBA PNG now displays. Both panels/orientations and six-language viewer fonts checked in the simulator; physical TFT/V2/AIR timing remains unmeasured. [Design and measurement scope](apps/GALLERY.md) |
| Music | ✅ | WAV/MP3 (Helix), ID3v1/v2.2–2.4 and OS now-playing. Per-song APIC catalog, asynchronous directory/tag reads, preserved folder/scroll history, full-screen player in both orientations, round controls and visible Stop. Shared control-center/lock card: per-song artwork, elapsed/remaining time, circular controls, small upper-right Stop and disabled unavailable steps. Landscape retains a full-width stacked player; PIN entry has a separate page. Both panels/orientations, PIN rotation, 5,000-track catalog and six-language fonts checked in the simulator. V1 AMOLED measured 2026-10-15: cold-folder maximum UI pass 543 → 105 ms. [Design and measurement scope](apps/MUSIC.md) |
| Recorder | ✅ on V1 | WAV capture with live levels; playback shares the codec with Music. On V1 2026-10-03: a 50 s take is 49.9 s of 16 kHz stereo (format and clock right), the two channels are the same mono mic, earlier voice takes sit ~20 dB over the room floor, playback runs. Capture and playback confirmed by ear on the board the same day (a 1 kHz tone from the Mac had not reached the mic at that distance). Playback writes of 300–900 ms every ~2 s were measured during steady music playback; checked by ear, no audible gap. Takes used to open with a thump (a step to −21 000 settling over ~300 ms as the codec's front end came up); the first 300 ms are now dropped, and three new takes start at room level (first-100 ms peak 500–1 300 vs ≈16 000) |
| [Files](apps/FILES.md) | ✅ simulator | Actual card folders, search and one sort selector; async rename/copy/move/new-folder and confirmed batch delete. Native image thumbnails/landscape preview, focused text reader, Gallery return and direct Music now-playing handoff. Known-byte operations, long paths, 5,000 entries and both panels/orientations checked (2026-10-15); this revision is not verified on hardware |
| Notes | ✅ | Redesigned to UI-DESIGN; search; import from codes |
| Calculator | ✅ | Basic and scientific, four layouts; `calc_engine` host-tested |
| Stopwatch · Timer · Alarms | ✅ Alarms on V1 | On V1 2026-10-03, app closed, from Home: one-shot alarms fired on the minute and switched themselves off, over a playing MP3, a playing WAV and a paused track. That pass found the alarm going **silent ~2 s in** over a playing track (the player's late stop closed the codec under the tone) and the paused player writing into the closed codec once a second; both fixed and re-checked (0 failed writes). Stopwatch and Timer: no dedicated hardware check recorded. **2026-10-07:** the ringing screen moved to `os_ring` and the Timer got it too (through Silent, over a track, alarm first); checked in the simulator (`--test-ring`, both panels and orientations) and on V1 the same day with a UART0 probe (removed): timer alone (tone ~190 ms after the run-out, overtime counting, over the lock screen); timer on Silent with the screen off (screen woke, tone played, screen held past a 10 s timeout, Repeat reran 3 s, released afterwards; no buzz on Silent, which is os_haptic's policy); an alarm over a ringing timer (tone restarted for the alarm, chip shown, the timer back with a fresh tone after Dismiss); Snooze and Dismiss; timer and alarm each over a playing MP3 (player stopped before the tone opened the codec, 0 short writes, no next track). The timer task took `os_ui_lock()` 0 times. Not yet checked: a real alarm firing on its minute on the new path, and touch presses (the probe sent CLICKED). **2026-10-13:** adaptive Stopwatch and Alarms UI on TFT/AMOLED: larger readouts, landscape panes, portrait repeat picker, separate label entry, delete confirmation and live next-alarm summary. Simulator pointer/input/rotation checks pass in both orientations and all six languages; P4 V1 firmware builds. The new presentation has not been checked on hardware. **2026-10-14:** adaptive Timer setup/countdown/completion on TFT/AMOLED, retained duration/deadline on rotation and larger readings. Timer and Alarms no longer post notification cards or expose notification preferences. Native simulator captures and pointer/state/ringing checks cover both orientations and all six languages; V1 firmware builds. This UI revision has not been checked on hardware |
| Compass | 🟡 | Rebuilt 2026-09-30 on LILYGO's fusion and calibration (`svc_motion`, 50 Hz). V1 (ICM-20948), 2026-10-01: flat against a phone, north read 0–3° and east 88–91°; the display-rotation correction checked at 90° (the bearing is the top of the screen as read) and the card keeps N on north while turned. **Owed:** V1 QMI8658 variant, V2/AIR axes |
| Level | ✅ on V1 | Reads fused gravity. Checked against real gravity 2026-10-01: the board frame is +X top edge, +Y right edge, +Z into the glass, and the app had it as x right, y up, z out — the bubble went down with the right edge raised and left with the top raised. Now projected onto the screen by the applied rotation; right edge raised → bubble right, verified in landscape |

---

## Phase 3 — GNSS and offline maps

**State: ✅** · Detail: [HARDWARE.md §0](HARDWARE.md), [apps/README.md](apps/README.md)

The L76K path applies to V1 and V2; hardware verification is on V1. AIR's
GNSS is its nRF9151 modem, driven through AT commands and feeding the same
parser; built, never run (Phase 8).

| Item | State | Notes |
|---|---|---|
| GNSS service (`svc_gnss`) and parser | ✅ | L76K over the driver; RMC/GGA/GSA/GSV; host-tested. The receiver runs its own default configuration and is sent no PCAS commands; the constellation is a board strap, not a setting |
| GPS Info app | ✅ | Sky, Signal and Status views |
| System time from GNSS | ✅ | Alongside SNTP |
| Offline map | ✅ | `{z}/{x}/{y}` tiles from the card on the hardware JPEG decoder, LRU of decoded tiles, OSM attribution. PNG tiles use the shared background decoder, viewport cancellation and batched redraws; complete PNG viewports checked on both simulator panels/orientations (2026-10-14) |
| Map layers | ✅ | Own position, Meshtastic nodes (up to 1,024) and waypoints, Remote ID aircraft |
| Pinch to zoom | ✅ | Whole zoom levels; the place under the fingers stays put. LVGL's pinch recogniser fed by `board_touch_read_multi()` only while Maps is open (`os_ui_set_multitouch()`); rotation and two-finger swipe recognisers off, since they won every real pinch. Simulator (Alt-drag, scripted turning pinches) and V1 HI8561 (2026-10-20); GT9895/AMOLED not yet tried on hardware |

**Open**

- The Remote ID track polyline has never been seen with two distinct positions
  from a real aircraft (the marker and heading have).
- The first V1 unit's poor GNSS reception was traced to the antenna path, not
  software; re-verify time to fix with a known-good antenna during the soak.

---

## Phase 4 — Online maps

**State: ✅**

`svc_tiles` downloads missing tiles into the card cache: Wadamesh JPEG tiles by
default, custom URL templates with an optional API key, a rate-limited queue
that serves the visible tile first, and cache management in Settings › Maps.
An optional extended area adds two tile rows around each visible edge at the
same zoom, behind visible requests, with a 128-job queue. Works over Ethernet
or Wi-Fi; cached tiles render offline. PNG is refused at download (no hardware decoder).

---

## Phase 5 — Co-processor, Remote ID, Wi-Fi and Bluetooth

**State: 🟡** · Detail: [COPROCESSOR](COPROCESSOR.md), [REMOTEID.md](apps/REMOTEID.md), [WIFI.md](WIFI.md), [coproc/README.md](../coproc/README.md)

| Item | State | Notes |
|---|---|---|
| Co-processor firmware | ✅ | One tree for C6 and C5: link, OTA receiver, mode negotiation, BLE observer, Wi-Fi capture |
| P4 ↔ co-processor link | ✅ | COBS + CRC16 over SDIO, both ways, beside the microSD. 1,536-byte frames: 700 KB/s down, 898 KB/s up |
| Co-processor self-update | ✅ | P4 compares image SHA at boot and pushes over the link (965 KB in 1.9 s), under the `os_busy` curtain |
| Factory C6 detection (V1) | ✅ | A C6 still on LILYGO's ESP-AT is recognised by its stage register, alerted at every boot, its apps dimmed and its rail cut; measured on a factory V1 2026-10-19 ([UPDATES §1.1](apps/UPDATES.md)) |
| Mode negotiation | ✅ | Radio state set at runtime; no reboot and no strapping pin |
| Shared 2.4 GHz front end | ✅ | BLE and Wi-Fi capture take turns (6 s / 4 s), only for the ears the P4 wants; measured 19–20 networks and 43 BLE devices alive with an aircraft tracked |
| Remote ID (`app_remoteid`, `rid_table`, `odid`) | ✅ | **Verified on the board against a transmitter cycling BT4, BT5 Long Range, Wi-Fi Beacon and Wi-Fi NAN.** List, live detail, map overlay, new-aircraft notification |
| Bluetooth scanner (`app_ble`) | ✅ | Passive, legacy and Coded PHY; eight per-type detail screens, filters, identity cache, vendor names |
| Unwanted-tracker watch (`svc_trackers`) | 🟢 | Background alert fired on 2026-10-06 on the board carried outdoors with a fix for the position test: three Apple Find My advertisers (static random addresses; one at 43 sightings, −58 dBm), notification and *Possible tracker* detail. All three sent a 2-byte `0x12` frame (`12 02 00 03`), not the 25-byte one that a lost or offline device sends with its public key (furiousMAC/continuity, `messages/findmy.md`); they were the user's own AirTags, and **the board never moved**: a false alarm. The ten minutes had run before the first fix, so a first fix and a settled one 300 m apart alerted within seconds; the clock now starts with the fix (host test). Owed: an origin taken only from a settled fix (to be measured on a cold start, not guessed), and a tag separated from its owner |
| GATT read over the link | ✅ | Device Information walk on explicit request; results streamed. Walked on V1 2026-09-30: seven devices, all complete, Device Information from a MacBook (`Mac14,9`) and an Apple Watch (`Watch7,2`), also while joined to Wi-Fi |
| Wi-Fi survey (`app_wifi`) | ✅ | Beacon/Probe parsing on the co-processor; four views; works with Remote ID on |
| Wi-Fi station | ✅ | Join open/OWE, PSK (incl. WPA3) and enterprise; saved networks rejoin; `svc_net` merges Ethernet and Wi-Fi |
| Bluetooth beside a joined station | ✅ | On V1 2026-09-30: 16/16 pings to the router (3–15 ms) while the BLE ear heard 23 devices; the same from a rejoin at boot |
| Vendor tables | ✅ | Downloaded and built on the device (40,081 IEEE, 4,024 SIG entries); the repository ships none |
| Network tools (`app_net`) | ✅ | LAN hosts (ARP, mDNS, SSDP, NetBIOS names), ports, ping, traceroute. Broader discovery implemented 2026-10-07: automatic DNS-SD types plus fallback, three asynchronous mDNS queries, NetBIOS for unnamed hosts, SSDP device metadata, deterministic name priority and independent LAN/Services snapshots. Shared-parser known-answer and localhost transport tests pass; simulator UI regression passes on both panels/orientations and font audit has 0 bad. Real host enumeration found 17 types including a temporary custom UDP service; final Services retained 20 mDNS + 16 SSDP advertisements with device metadata and an overflow notice. P4 V1 build passes. New protocol coverage/latency on V1 Ethernet and hosted Wi-Fi still requires hardware measurement (see [Network](apps/NETWORK.md)). Progressive reverse-DNS/mDNS naming: on V1 2026-10-03 every host got a name over Ethernet (11/11 at service level, 9/9 on screen) and Wi-Fi (9/9, 10/10), each within one 250 ms poll of its discovery; mDNS completed the one reverse DNS missed. Both interfaces now send the device name as the DHCP hostname (Wi-Fi sent lwIP's default `espressif` until 2026-10-03; the router now resolves both addresses as `aether-p4`). Simulator LAN/Services use the host network. Both interfaces on V1 2026-09-30; mDNS over Wi-Fi found nothing until that pass (the co-processor's interface was never registered) |

**Open**

- ~~Remote ID notification with the app closed, and background toggle
  behaviour~~ — on V1, 2026-10-03/05, against a transmitter cycling four
  carriers one minute on, one off: one notification per listening session, by
  serial, with the app closed and the screen off (it had announced the same
  aircraft again on every carrier cycle, by MAC; fixed in `rid_table`).
  Switching Remote ID off and on starts a new session and announces it again.
  A notification now turns the screen on, onto the lock screen.

---

## Phase 6 — Meshtastic

**State: 🟡 — existing V1 ↔ T-Deck traffic and SFNarrow QR are radio-tested; the new regional profiles and LR2021 2.4 GHz path are host/simulator/build-validated only.**
Detail: [MESHTASTIC.md](apps/MESHTASTIC.md)

Scope is LoRa only; this handheld is always `CLIENT_MUTE` (never relays).
Settings offers canonical regions and a unified radio-profile selector for
standard modem presets and named community profiles: `EU_433`, `EU_868`,
`EU_866`, `EU_N_868` and LR2021-only `LORA_24`. Community profile names are
shown throughout Settings and Meshtastic while canonical modem names remain
the protocol values for hashes and QR exports.
The 433/868 choice is shown for supported SX1262/LR2021 radios and is the
owner's responsibility for the fitted RF module and antenna. `SFNarrow` stays
an explicit `EU_868` community profile; `Medium24` uses standard
`MediumSlow` with its own channel and 2482 MHz override. Turbo presets are
region-limited rather than excluded from all of Europe: 500 kHz fits the
1 MHz `EU_433` plan but not the 250 kHz `EU_868` plan; LR2021 does not support
the 1.625 MHz wide-LoRa Turbo bandwidth at 2.4 GHz.

The displayed conducted transmit output follows the fitted PA limit (up to
22 dBm sub-GHz, with LR2021's reviewed low-band table capped at 20 dBm below
700 MHz, and 5 dBm on LR2021 at 2.4 GHz). ERP/EIRP depends on antenna gain and
is shown separately in Settings guidance; the board cap is not a certification
of regulatory compliance. `EU_866` remains receive-only until spectrum access
and network/APC or equivalent mitigation requirements are resolved. Its
metadata budget is 90 s/h; `EU_868` and `EU_N_868` share an airtime history.

| Feature | State | Evidence |
|---|---|---|
| Stack (crypto, protobuf, router, node DB) | ✅ | Host suites; a whole encrypted frame captured from a T-Deck is a regression fixture |
| Node capacity and retention | ✅ simulator | 2026-10-15: 2048 nodes; favourites and saved direct chats survive eviction and 30-day pruning. Chats remain after message rollover/expiry until explicitly deleted; legacy history migrates before pruning. Hourly maintenance with the radio off, card reload and swipe deletion on both panels/orientations; ASan/UBSan storage checks and V1 build. Device soak not measured |
| Channel text, both ways | ✅ | V1 ↔ T-Deck Plus on SFNarrow |
| PKC direct messages, acks | ✅ | Both ways with acknowledgements |
| Direct-message retries | ✅ | On the air 2026-09-30: three attempts then *unacked*; a relay's echo is no longer taken as delivery |
| NodeInfo exchange | ✅ | Requests carry our User (as Android does), verified on the T-Deck's app 2026-09-30; short names persist; nameless nodes are asked |
| Channels, QR join/share, manual editor | ✅ | On V1, 2026-10-06: a four-channel link (SFNarrow, Iberia, Test, Madrid) read from the Gallery replaced the configuration, and text on Iberia went both ways. Our "Channel and radio" QR read by the iOS app shows all four channels and EU868 with SF7, 62.5 kHz, CR 4/5 and 869.618 MHz (not saved: no radio was paired to the phone). Android not tried |
| Notifications (per channel / DM, muting, aggregation) | ✅ | |
| Conversation previews and adaptive cards | ✅ simulator | 2026-10-09: at most two visual lines with dots, preserved empty/CRLF/Unicode breaks, content heights with a 96 px touch floor, 24 mixed cards reachable, heading taps and keyboard focus after live updates. Both panels, portrait/landscape and six languages; V1 build. Hardware check owed |
| Redesign: sections rail, avatars, security labels, message sheet, channel information | ✅ simulator | 2026-10-13: Chats/Nodes/Pins as a segmented control upright and a rail on every view sideways; violet accent; true black on the AMOLED; channel security from the PSK (host-tested against the published default key); tap-a-message sheet with quick reactions, copy, resend and details. Both panels, both orientations, six languages; V1, V2 and AIR builds. Hardware check owed ([MESHTASTIC §4.3](apps/MESHTASTIC.md#43-how-it-looks-redesign-2026-10-13)) |
| My node: identity, channels and position | ✅ simulator | 2026-10-16: fourth My node section; one identity editor with Save/Cancel and an 80-byte UTF-8 status limit; Add channel in Chats for QR, links, creation and full configuration sharing. Position sharing, precision and movement controls now live under My node → Location; portrait and landscape reviewed in the simulator on 2026-10-19. Settings retains its radio cards, without duplicate alerts, and shows 22 dBm. Both panels, both orientations, six languages and V1 build for the identity/channel work; hardware check owed |
| Channel key entry and terminology | ✅ simulator | 2026-10-16: compact “+ Add” action; Default (AQ==), Generate key, Enter key and No encryption with explanations. Visible generated keys, regeneration and literal Base64/hex paste; malformed/weak lengths refused before save. Known-answer host vectors and UI flows on both panels/orientations in six languages; V1 build and boot checked, physical UI review owed |
| European profiles, RF selection and policy | ✅ host / simulator / build | Host known answers cover region geometry, modem parameters, full channel width, canonical names, migration, privacy preservation, SFNarrow and Medium24 protobuf exports. Settings shows the device-band note; 2.4 GHz is exposed only for LR2021; V1 offers it on either antenna (internal or MMCX1, 5 dBm cap; LILYGO T-Display-P4#33, changed 2026-10-19), while V2 uses its dedicated MMCX2 path. Conducted output respects board/PA caps, while EU_866 TX is blocked. No new profile exchange has been tested over the air; no claim of an official phone-client decode for the Medium24 QR |
| Conversation thread (incremental updates, upward loading, jump button) | ✅ | 2026-10-12: a change elsewhere in the store leaves the thread untouched; arrivals while reading are counted on a WhatsApp-style corner button; older messages load above without moving the bubble being read; many unread open at the divider. Both panels, portrait/landscape in the simulator; on V1 (landscape, probe): open 151 ms, another channel's message 4.9 ms and no movement, each load from the top 82 ms with the read bubble in place. Not yet tried by hand on the device ([MESHTASTIC §4.2](apps/MESHTASTIC.md#42-the-conversation-thread)) |
| Maps layer (nodes, distance, bearing) | ✅ | |
| GPS requests by view | ✅ simulator | 2026-10-16: Pins and direct conversations request a fix; Chats, channels and node views do not. Back, notifications, rotation and GPS preference changes checked on both panels and orientations. Hardware check owed |
| Position broadcast | 🟢 | Aether → Aether on the air, 2026-10-06 (11 and 16 bits, truncated as sent). Precision went out as field 11 (PDOP) instead of 23 until then; fixed. A stock receiver is still owed |
| Device telemetry (battery, voltage, channel/air util) | ✅ | Both ways with a stock T-Deck, 2026-09-30; ours every 30 min |
| Environment telemetry from weather stations (temperature, humidity, pressure; receive only) | ✅ simulator | 2026-10-14: decoder against vectors serialized by the official meshtastic Python package, end to end through the radio path into the node detail (both orientations); V1 compile. A real station on the air is owed |
| Node status (`NODE_STATUS_APP`, port 36) both ways | ✅ simulator | 2026-10-15: theirs under the name in the list (one scrolling line) and as the detail's first card, kept in `status.txt`; ours in Meshtastic › My node (80 bytes), sent on a change and every 12 h, cleared with an empty one. Codec against protobuf-serialized vectors; both panels and orientations; V1 compile. On-air check against a stock node owed ([MESHTASTIC §4.5](apps/MESHTASTIC.md#45-node-status)) |
| Mesh beacons (`MESH_BEACON_APP`, port 37; receive only) | ✅ simulator | 2026-10-19: invitations kept and announced once (not when already joined); the sheet offers one action — add the channel when its mesh is on our radio, or a confirmed switch that replaces the channels and turns location off. Plan compares resolved radios (regions, community profiles). Protobuf-serialized vectors in the host tests; V1 compile. A stock node in beacon mode is owed ([MESHTASTIC §4.8](apps/MESHTASTIC.md#48-mesh-beacons)) |
| Detection sensors (`DETECTION_SENSOR_APP`, port 10; receive only) | ✅ simulator | 2026-10-15: filed as a sensor's message (radar mark); events notify and ring with a BEL, heartbeats never unread; radar beside the node, last event in its row, a Sensor card in the detail. Firmware's own texts in the host tests; V1 compile. A real sensor on the air is owed ([MESHTASTIC §4.6](apps/MESHTASTIC.md#46-detection-sensors)) |
| Favourites, search, sort | ✅ | |
| Quoted replies and reactions | ✅ | Both ways with a stock T-Deck, 2026-09-30 |
| Traceroute | ✅ | Both ways with a stock T-Deck, 2026-09-30; the reply returns |
| Waypoints (map, Pins, editor, private shares) | ✅ | Both ways with a stock T-Deck, on a channel and sealed; whether a phone app draws ours is untested |
| `ALERT_APP` (port 11) | 🟢 | Received as text from a stock T-Deck (2026-09-30). Since 2026-10-14 a critical alert both ways: rings full screen (60 s, once a minute per sender, through Silent and mute), sent with a long press on Send on port 11 + BEL. Simulator, both panels; on-air check owed ([MESHTASTIC §4.4](apps/MESHTASTIC.md#44-critical-alerts)) |
| Acknowledged pages (Aether private v1, port 256) | ✅ simulator | 2026-10-15: added beside Send as alert in the existing Send hold menu, direct chats only; explicit human confirmation kept separate from radio ACKs. Favourite senders ring; others leave quiet pending cards. Lock privacy, durable intent before transmission (including card-write failure), three receipt attempts and manual retry, peer/id validation, late receipts and card reload pass on both simulator panels; receiver captured in both orientations and six languages. Independent wire/storage host vectors and V1 build pass. On-air checks owed. Upstream port 38 is reserved only; this private format does not claim stock paging interoperability ([MESHTASTIC §4.7](apps/MESHTASTIC.md#47-acknowledged-pages-aether-private-v1)) |
| LoRa on V1's LR2021 module (TFT SKU H753-01-B) | 🟢 | `board_lora_*` backend after LILYGO's reference; built, no LR2021 board to try it on |
| LoRa on V2 (LR2021) | 🟢 built / ⛔ hardware | Shared V1 LR2021 configuration, RX/TX, airtime and SPI locking; V2 init/sleep APIs. Antenna selector hidden (V1 only). No on-air test |
| LoRa on AIR (LR1121) | 🟢 built / ⛔ hardware | Own `board_lora_*` backend after LILYGO's AIR `radio.cpp`: HP PA at +22 dBm, image calibration per band, single-packet RX, internal antenna only. `mesh_phy` unchanged. No on-air test |
| LoRa RX/TX via ISR notifications | ✅ V1 / 🟢 V2, AIR | Built 2026-10-12: one radio task woken by GPIO 5 owns RX and TX; 1 s full check and TX deadlines kept; polling fallback. On V1 (SX1262, XL9535 INT): 25/25 DMs from a stock T-Deck acknowledged by V1, edge → packet read 1.26 ms median, SPI status reads 1 200 → ~60 per idle minute, touch storm capped by a 50 ms pause. V2/AIR direct line, loss counts and soak owed ([MESHTASTIC §1.1](apps/MESHTASTIC.md#11-radio-interrupts)) |

**Open**

- Our position shown by a stock receiver; whether the Android/iOS apps
  draw our waypoints. Results and stock quirks of the 2026-09-30 check (NodeInfo
  replies are rationed to one per requester per 12 h): MESHTASTIC, *Field check*.
- Confirm the SX1262 high-power PA path and measure conducted power
  (MESHTASTIC §10).
- Validate IRQ servicing on V2/AIR's direct GPIO 5 and on V1's LR2021; count
  sequence-numbered packet loss in bursts and over a multi-hour soak
  (MESHTASTIC §1.1).

---

## Phase 7 — Integration, field test and soak

**State: 🟡 in progress on V1.** Integration testing started the day the board
arrived and runs continuously; what remains is the measured, long-duration part.

### 7.1 What V1 has proven

- **Boot and shell:** clean boot with no missing peripherals; the shell in
  daily use by touch since 2026-08-17 (the touch, keyboard and rotation fixes
  in Phase 1 came from it); the keyboard accessory typing.
- **Media:** camera preview and capture, QR scanning from the preview, music
  playback, codec sharing between music, tones and alarms.
- **Co-processor:** SDIO link both ways beside the microSD, self-update over the
  link, BLE and Wi-Fi capture taking turns.
- **Radios:** Remote ID from all four broadcast technologies; Wi-Fi join and
  Internet over it; Meshtastic channel traffic, PKC direct messages, retries and
  NodeInfo against a stock T-Deck; NFC read and MIFARE Classic read/restore;
  CC1101 receiving; nRF24 spectrum.
- **Power:** fuel gauge readings, charging vs. plugged-in vs. battery switch off,
  screen-off timeout.

### 7.2 The architectural assumptions — all answered

| # | Assumption | Answer |
|---|---|---|
| 1 | The co-processor switches between sniffing and station without a reboot | **Yes.** Mode negotiation at runtime; the station joins while the ears are managed separately |
| 2 | The P4 drives SDIO2 as host while SDIO1 runs the microSD | **Yes.** The link runs over SDIO with the card mounted (measured throughput above) |
| 3 | The SDIO2→UART re-mux behaves as documented | **Moot.** It was only the fallback for #2 |
| 4 | The SKY13453 switch forces LoRa and the co-processor to share a path | **No.** It selects the on-board LoRa antenna or the MMCX socket |
| 5 | `WakeUp` is readable as a GPIO at boot | **Moot.** Only the rejected strapping option needed it |

### 7.3 Remaining checks

- [x] **Power budget, battery side** (2026-10-01, HARDWARE §6.1): screen-off floor
      164 mA, screen ≈ +200 mA,
      co-processor ≈ +80–95 mA with any ear, LoRa RX +5 mA; Remote ID + Meshtastic
      with the screen off ≈ 3.9 h. Owed: Wi-Fi associated, Ethernet with a link,
      brightness levels, the USB side.
- [x] **Screen-off stops the DSI stream** (2026-10-19, HARDWARE §6.1): 135 →
      118 mA screen off on V1's AMOLED, 8–9 ms to rebuild on wake. CPU
      frequency scaling deadlocks in IDF 5.5.5's PSRAM retune and stays off.
      Owed: the HI8561 TFT path (V1 TFT, V2, AIR).
- [ ] **Soak run.** Multi-hour run with Remote ID, Meshtastic and the scanners
      on; heap minimum, task stacks, no watchdog. **First pass, 95 min on V1
      (2026-10-05)**, Remote ID + Meshtastic (scanners fed by the sniffer;
      Bluetooth host and Wi-Fi off), screen mostly off: one boot, no panic or
      watchdog. Internal free 151.9 KB (minimum 78 KB, reached during boot),
      DMA 113.6 KB, both unchanged from minute 5 to the end; PSRAM one 3.3 KB
      step and otherwise flat. Lowest stack headroom outside system tasks:
      `mesh_rx` 1452 bytes, reached in the first 5 minutes and unchanged after.
      Meshtastic heard 587 packets, 0 malformed, but none from 11:48 to 12:15 —
      ~9/min before — then resumed right after our own telemetry TX; whether
      the mesh went quiet or the receiver stalled is not established (no
      reference node on air during the gap). Afterwards a T-Deck DM was
      received and acked (ack at the T-Deck 14 s after sending). **Second
      pass, 3 h 10 min on V1 (2026-10-05, 13:17-16:27)**, after the SX1262
      fix (748a6e7), same radios, with a stock T-Deck on the Mac logging every
      packet it heard as a witness: one boot, no panic or watchdog; internal
      free 152.1 KB and DMA 113.8 KB, unchanged from minute 1 to the end;
      PSRAM within 1.3 KB; stack headroom unchanged (`mesh_rx` 1452 bytes).
      Meshtastic heard 487 packets, 0 malformed; longest silence 159 s,
      against the witness's longest of 166 s on a 614-packet log -- the
      morning's 27-minute gap did not recur. The receive watchdog never
      fired, apart from one re-arm forced on purpose at the start (sleep and
      wake the radio; re-armed in 0.7 s and kept receiving). A T-Deck DM was
      received and acked in 4.5 s. Owed: a run of several hours more; the
      first gap's cause stays unproven (the race the fix closed, or not).
- [x] **Airplane mode** cuts the co-processor rail and recovers the link (2026-09-30, HARDWARE §2).
- [ ] Meshtastic position on a stock receiver (Phase 6); Aether → Aether 2026-10-06, the rest of v2 2026-09-30, QR links 2026-10-06.
- [x] Level sign checks (fixed, 2026-10-01); Compass on V1's ICM-20948 incl. the rotation correction. Owed on other hardware: the QMI8658 variant, V2/AIR axes (Phase 2).
- [ ] NFC emulation against a reader, and the RFAL writes against real tags (K).
- [x] GATT walk; Bluetooth beside a joined station; Network tools on both interfaces (Phase 5, 2026-09-30).
- [x] Card update of system and co-processor, and a forced rollback (U, 2026-10-01).
- [x] Re-run the `-Wframe-larger-than=4096` build after work that adds buffers (2026-09-30, all three P4 builds; HARDWARE). Keep re-running it.

---

## Phase 8 — T-Display-P4 AIR

**State: ⛔ builds, never run; the AIR is not yet officially released.** Detail: [HARDWARE §5e](HARDWARE.md#5e-the-air-board-and-its-onboard-peripherals)

Driver inventory and Aether integration audited against local driver
`b1e4cea` on 2026-10-09. The component markers describe **Aether's functional
paths**: 🟢 built, hardware check owed; 🔴 integration or purpose still owed.
Initialization by the driver is not an app path or hardware verification.
Every 🟢 below still needs an AIR board.

| Component | State | Driver | Aether integration |
|---|---|---|---|
| Display | 🟢 | HI8561 TFT 540×1168 | TFT display path built |
| Touch | 🟢 | HI8561 touch controller | Shared input path |
| Backlight | 🟢 | SY7200A PWM | TFT brightness path built |
| Camera | 🟢 | CSI profiles for SC2336 / OV2710 / OV5645 | Shared camera path; fitted sensor, supply profile and capture unverified |
| Camera regulator | 🟢 | SGM38121 | Driver init and camera rail controls used |
| GPIO expander | 🟢 | XL9535 | Driver init and board control paths used |
| microSD | 🟢 | Four-bit SDMMC; power on XL9535 IO0 | Mount/unmount built; removal/reinsertion unverified |
| IMU | 🟢 | BHI260AP | Motion path wired (2026-09-30); axes unverified |
| Compass | 🟢 | QMC6310N | Magnetometer path wired; axes/calibration unverified |
| Co-processor | 🟢 | ESP32-C5, SDIO and power/download controls | Dual-band C5 image built; link, update and Remote ID unverified |
| LoRa | 🟢 | LR1121 initialized and left asleep | Meshtastic backend built (2026-10-12): sub-GHz configuration, RX/TX, airtime, RX watchdog and sleep; no on-board/MMCX selector, so Settings omits the antenna controls. On-air checks owed |
| LoRa IRQ servicing | 🟢 | Radio IRQ directly on P4 GPIO 5, rising | Built 2026-10-12 (shared with V1, verified there). AIR's line and latency unverified ([MESHTASTIC §1.1](apps/MESHTASTIC.md#11-radio-interrupts)) |
| Battery reporting | 🟢 | AXP517 with ADC/NTC protection; 1000 mAh nominal pack | Built 2026-10-14: cached SOC/SOH, current, voltage, power, cycles and pack temperature; capacity/time estimates follow LILYGO. Host state/failure/worker tests pass; hardware checks owed (HARDWARE §5d) |
| Charging policy | 🟢 | AXP517 Type-C sink, ADC/NTC protection | Built 2026-10-14: worker applies 4.2 V / 512 mA, 128 mA precharge, 64 mA termination; preserves NTC protection and existing 5 V input path. No high-voltage PD/PPS profile is declared for AIR. Hardware checks owed |
| Audio codec | 🔴 | ES8389 input/output handles; initialized and left asleep | Playback, recording, tones and alarms have no ES8389 audio path |
| Speaker amplifier | 🔴 | NS4150 controlled by the driver | Activation available through the codec API; Aether audio path pending |
| Haptics | 🟢 | AW86224 initialized with the `12k_041230_235` RAM library | Shared vibration path enabled on AIR (2026-10-09); actuator feel unverified |
| Onboard NFC | 🟢 | ST25R3916 over I²C (`0x50`, SDA 9 / SCL 10, IRQ 13); explicit init API | Built 2026-10-13: initialized before the UI, then asleep; shared NFC app without keyboard gate, RFAL and Flipper I²C bridge. Host command vectors and simulator gating/label taps pass; read/write/emulation and stack handoff on AIR hardware unverified |
| GNSS | 🟢 | nRF9151 UART with RTS/CTS, power control and AT API; explicit init | Built 2026-10-13: powered on first use; LILYGO's AT sequence, GNSS only; NMEA taken out of the AT stream (host-tested against the Serial Modem format); hot/warm/cold restart through `#XGNSSDEL`. GPS + QZSS only. The NMEA switch's name and the notification format are read off LILYGO's sources, not this module ([HARDWARE §5e](HARDWARE.md#5e-the-air-board-and-its-onboard-peripherals)) |
| Cellular | 🔴 | Same modem and AT API | No cellular service path; LILYGO makes it exclusive with GNSS |
| Infrared | 🟢 | GPIO TX 28 / RX 29; P4 RMT, default 38 kHz / 33% carrier | Built 2026-10-14, AIR only: SD-gated Remotes/Capture/Files, decoded and RAW learn/replay, Flipper codecs and TV/audio/projector/AC universals. Independent NEC/.ir vectors and simulator workflows pass; RX/TX, range, long AC frames and appliance response on AIR hardware remain unverified ([INFRARED](apps/INFRARED.md)) |
| Power key | 🟢 | GPIO 11, active-low in LILYGO's reference HAL | Shared reader enabled on AIR (2026-10-09); short/long press behavior unverified |
| Volume keys | 🟢 | BOOT 35 (up) / KEY 49 (down) | Built 2026-10-13: independent GPIO polling, repeat, lateral panel and synchronized sliders; hidden/inactive until an audio backend is available. Flash save after 5 s since the last actual change. Host/simulator checks pass; AIR hardware checks owed |
| Front LED | 🟢 | XL9535 IO16, `SetLedEnabled()` | Built 2026-10-14: 150 ms / 3 s notification reminder until unlock; muted/quiet posts excluded, unread state preserved. Physical checks owed |
| External UART selector | 🔴 | P4/C5 selection through XL9535 IO11 | No user-facing selector |
| ADL161 control signals | 🔴 | TRIG/RESET on XL9535 IO3/IO4, parked low | Peripheral purpose unconfirmed; no Aether feature |
| Restart and power-off | 🟢 | GPIO 12 controls peripheral 3V3 | Shutdown, GPIO isolation and 5 s timed deep-sleep restart built |
| RTC / system time | 🟢 | P4 internal RTC; no external RTC declared | Shared system clock; the external-chip `board_rtc_*` API is unavailable |

No keyboard expansion or onboard Ethernet is declared by this board driver.
Sub-GHz and Espectro are excluded; NFC uses AIR's onboard reader independently
of keyboard presence.

**Gate:** an AIR boots and lights the TFT; touch, card, motion and C5 link
work on the board; the C5 detects Remote ID; power-key short/long presses and
haptics work. NFC, LoRa and the nRF9151 GNSS need their on-board checks;
for the GNSS, a capture of the modem's UART first. Battery reporting needs
pack/cable/NTC and charge/termination checks; audio and cellular need their Aether paths.
The volume controls are built but remain hidden until the audio backend is available.

**Infrared reference audited on 2026-10-13:** LILYGO's
[`infrared.cpp`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/c16d7df9a0303a2e90e39d24fdf6255c5109f680/main/hal/device/t_display_p4_air/infrared.cpp)
provides initialization, standard NEC transmission, reception and repeat decoding.
The physical emitter/receiver models are unnamed, but the reference supplies a
NEC implementation path. Aether's AIR-only learn/replay app, RAW frame capture
and Flipper universal libraries were integrated on 2026-10-14; host and UI checks
do not establish physical AIR behavior. Details: [INFRARED](apps/INFRARED.md) and
[HARDWARE §5e](HARDWARE.md#5e-the-air-board-and-its-onboard-peripherals).

---

## Phase 9 — T-Display-P4 V2

**State: ⛔ builds, never run; the V2 is not yet officially released.** Detail: [HARDWARE §5d](HARDWARE.md#5d-the-v2-board-and-what-is-different-about-it)

As in Phase 8, 🟢 means an Aether path is built and 🔴 means integration is
pending. **Every 🟢 still owes a V2 hardware check.** Driver readiness flags
establish initialization only, not that an Aether app can use the part.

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
| Keyboard backlight | 🟢 | Accessory SY7200A | Shared brightness/control path |
| Keyboard LEDs | 🟢 | Three LEDs on accessory XL9555 | Shared status policy |
| Accessory NFC | 🟢 | ST25R3916 over SPI | Shared NFC path; IRQ `static_assert`ed against the driver |
| Accessory Sub-GHz | 🟢 | CC1101 | Shared receive/replay path; differing pins checked against the driver |
| Accessory 2.4 GHz scanner | 🟢 | nRF24L01 | Shared occupancy scanner |
| IMU | 🟢 | BHI260AP | Motion path wired, LILYGO's axis table; axes unverified |
| Compass | 🟢 | QMC6309 | Magnetometer path wired; axes/calibration unverified |
| Haptics | 🟢 | AW86224 | V1/V2 vibration path wired |
| Power key | 🟢 | GPIO 11 | Reader wired |
| Restart and power-off | 🟢 | Peripheral 3V3 on GPIO 12 | GPIO isolation and 5 s timed-deep-sleep power cycle (LILYGO `cdc2c29`) |
| GNSS | 🟢 | L76K, UART pins 37/38, PPS 36 | Shared L76K path; PPS unused, constellation strap unknown |
| Co-processor | 🟢 | ESP32-C5, SDIO pins identical to V1 | Shared C5 image and link/update code |
| LoRa | 🟢 | LR2021 with V2 power/reset/CS/IRQ wiring | Shared V1 backend enabled (2026-10-09): sub-GHz configuration, RX/TX, airtime, RX watchdog and sleep; no external-antenna selector. On-air checks owed |
| LoRa IRQ servicing | 🟢 | LR2021 DIO11 directly on P4 GPIO 5, rising | Built 2026-10-12 (shared with V1, verified there). V2's line and latency unverified ([MESHTASTIC §1.1](apps/MESHTASTIC.md#11-radio-interrupts)) |
| PMIC / battery | 🟢 | AXP517; 1000 mAh internal pack, NTC, external-battery selector | Built 2026-10-14: same cached reporting as AIR; EX_VBAT selection leaves capacity/time unknown. Host state/failure/worker tests pass; hardware checks owed |
| Charging policy | 🟢 | AXP517 with ADC/NTC protection | Built 2026-10-14: same 4.2 V / 512 mA profile as AIR; setup failures pause charging and retry. Physical current, temperature protection and termination checks owed |
| PD/PPS | 🟢 | Default sink policy: up to 12 V / 2 A, 512 mA charge | Built 2026-10-14: one worker services LILYGO's Sink every 2 ms; fixed/PPS selection, measured-voltage settling, PPS renewal, failure fallback and shutdown contract withdrawal. Host wire vectors/deadline tests pass; charger/cable compatibility and VBUS measurements owed |
| Audio codec | 🔴 | ES8389 input/output handles; initialized and left asleep | No Aether playback, recording, tone or alarm audio path |
| Speaker amplifier | 🔴 | NS4150 controlled by the driver | Activation available through the codec API; Aether audio path pending |
| Volume keys | 🟢 | BOOT 35 (up) / KEY 26 (down) | Built 2026-10-13: independent GPIO polling, repeat, lateral panel and synchronized sliders; hidden/inactive until an audio backend is available. Flash save after 5 s since the last actual change. Host/simulator checks pass; V2 hardware checks owed |
| Front LED | 🟢 | XL9535 IO12 | Built 2026-10-14: shared notification reminder until unlock, serialized expander writes and shutdown quiescence. Physical checks owed |
| USB Ethernet | 🟢 | Onboard RTL8152B, GL852G port 2, AXP517 boost | Built 2026-10-14: V2-only ECM backend, DHCP/DNS/SNTP, persistent ETH_DEF and existing Wi-Fi route priority. Host/power/UI tests; physical topology, traffic and power checks owed (HARDWARE §5d) |
| USB Type-A host / power | 🟢 | GL852G port 4; XL9535 IO10 load gate | Shared High-Speed host lifecycle and independent remembered 5 V control built; no MSC/HID driver yet. Hardware checks owed |
| Type-C OTG | 🔴 | Separate Full-Speed controller; AXP517 RBFET | Reverse-power and host-data role switching pending; Type-C remains the charging/debug path |
| RTC / system time | 🟢 | P4 internal RTC; no external RTC | Shared system clock; the external-chip `board_rtc_*` API is unavailable |

**Gate:** a V2 boots; display/touch, card, motion, GNSS and C5 link/update
work on the board; the keyboard and its radios pass functional checks.
The shared LR2021 backend needs receive/transmit and sleep/resume checks.
Battery reporting and charging/PD need pack/cable/NTC, selector, termination and
contract checks. Audio and Type-C OTG still need Aether integration; USB Ethernet/Type-A need physical checks.
Volume controls are built and stay hidden until the audio backend is available.

**Build note.** V1 and V2 are one Kconfig device separated by a version choice; `board.cpp`
splits three ways (`BOARD_IS_BASE` / `BOARD_IS_V2` / `BOARD_IS_AIR`). All three
P4 variants must be built after any change to `board*.cpp`
([HARDWARE §8](HARDWARE.md#8-board-variants-the-v1v2-kconfig-trap)).

---

## K — Keyboard-accessory radios

**State: 🟡** · V1 and V2 (the accessory fits both); not on the AIR.
Detail: [NFC.md](apps/NFC.md), [SUBGHZ.md](apps/SUBGHZ.md), [ESPECTRO.md](apps/ESPECTRO.md), [ADSB.md](apps/ADSB.md)

This section covers the accessory. AIR uses the same NFC app with its onboard
ST25R3916 over I²C and no keyboard gate (Phase 8); its hardware checks are owed.

### NFC (ST25R3916)

| Item | State | Notes |
|---|---|---|
| Read NFC-A/B/F/V, ST25TB; store `.anfc` | ✅ | Real cards, including transport cards; 1 ms RFAL worker task |
| MIFARE Classic read | ✅ | Flipper Zero's stack, vendored verbatim; 1K read 16/16 sectors in ~5.5 s with Flipper's dictionary |
| MIFARE Classic write (data-block restore) | ✅ | 47/47 blocks restored; trailers and block 0 never written |
| T2T / NFC-V / ST25TB write | 🟢 | Awaits a writable tag |
| Emulation (NFC-A UID, Ultralight/NTAG) | 🟢 | Flipper's listener; awaits a reader or phone |
| Classic emulation beyond UID | — | Needs custom-parity TX (`digital_signal`), not ported |
| Key recovery (nested, darkside, hardnested) | — | Backlog |

### Sub-GHz (CC1101 or LR2021)

✅ **LR2021 receive backend** (2026-10-21): with no keyboard, the app receives
on the LR2021 — raw I/Q streamed at 125 kS/s on core 1, the OOK envelope sliced
to the same decoders, the analyser reading its RSSI — and the gate is `present`
(accessory or LR2021). A real fan remote decoded live, frame-for-frame with the
offline path, on V1 (SUBGHZ.md §8). Transmit is built on the chip's OOK modem
(board_lora_ook_tx): the pulse list quantised to the bit grid and keyed on air,
so Send and `.sub` replay work. Meshtastic is lent and given back. **Owed:**
on-air decode of an LR2021 transmit against a CC1101; V2 on hardware.

| Item | State | Notes |
|---|---|---|
| Radio bring-up, RMT capture, listening | ✅ | Chip version 0x14; edges reach the decoders |
| `.sub` files (Flipper format) | ✅ | Read and written; round-trip host test |
| Frequency analyser | ✅ on V1 | 35-channel plan, a floor per channel (cellular downlink and the board's own spurs were reported as signals against one shared floor); LoRa at 869.6 MHz found on 868.95 within a sweep (2026-10-06). The radio SPI bus lock fixed the CC1101 being rewritten by LoRa traffic. Guided acquisition in the 434 MHz band confirmed by the user (2026-10-07; board revision unspecified) |
| Decoding a static-code remote from the air | ✅ | A fixed-code remote decoded and named on the board |
| Replay opening a real receiver | ✅ | The replayed signal opened a real door |
| Remote library | ✅ host/simulator + user hardware | Named remotes, independent A/B buttons, search, favourites and rename; `.sub` files preserved when associations are removed. Native LVGL screens verified on both panels and orientations |
| Integrated interface | ✅ simulator | Remotes opens first; persistent Remotes/Capture/Files navigation, direct send with inline feedback, selected-remote button detection, and fixed landscape actions. Both panels/orientations and rotation covered; this interface revision has not been verified on hardware |
| Detection assistant | ✅ host/simulator + user hardware | Per-channel ambient maxima, three new hits, AM270 acquisition and release/repress confirmation → repeated protocol/key confirmation across four presets; unsupported-signal RAW fallback. Regression vectors reject stronger 927 MHz background for a 433.92 MHz remote; acquisition fix confirmed by the user |
| RAW laboratory | ✅ host/simulator + user hardware | Actual vendored decoders on a cancellable worker, eight distinct results, time-based zoom/pan, separate key saving; original RAW bytes preserved. Hand-authored CAME/Princeton known-answer tests |
| Rolling-code families (Keeloq keystore), `bin_raw` | — | Keystore cannot be shipped |

**User hardware confirmation (2026-10-07):** the user reports all three new
workflows now work after the portrait layout and false 927 MHz candidate were
fixed for their remote in the 434 MHz band. The board revision was not specified;
the checks on both panels and orientations are simulator evidence.

### 2.4 GHz scanner (nRF24L01) — `espectro`

✅ **Verified on the board** (2026-09-22): Wi-Fi channel and BLE advertising
fingerprints visible, hard edge at the ISM band top; 29.5 / 22.1 / 8.9 Hz sweep
rates. Draws occupancy, never power (the RPD is one bit).

✅ **Sub-GHz view on V1** (2026-10-07): the CC1101 swept on stored
calibrations, 315 (from 281 MHz) / 433 / 868 / 915 spans and a 281–928 MHz
panorama with a broken axis; 12.9 / 7.8 / 10.7 / 4.9 sweeps a second measured
for that original plan, with step cost and RSSI settling measured first
(ESPECTRO §7). A T-Deck message
showed at 869.55 MHz. **Owed:** a remote on 433.92, and the 281–320 span's rate
on the board.

✅ **Extended panorama** (2026-10-12, host/simulator): 281–361 / 378–481 /
749–962 MHz, 532 steps at 750 kHz plus exact band edges, with the 812 kHz
filter retained. Pixel aggregation preserves peaks in bars and waterfall
on both panels/orientations and after rotation. The 378 MHz band uses the
434 MHz antenna path. **V1 hardware (2026-10-13):** 3.7 sweeps/s; repeated manual
2.4 GHz / panorama changes in landscape Bars were fluid after updating to the
current tree, as confirmed by the user. The earlier five-second pause's cause
was not isolated (ESPECTRO §6). Pointer-driven simulator return trips also pass
in Bars/Waterfall, both panels/orientations and AddressSanitizer.
**Owed:** reception/sensitivity at the new endpoints on hardware.

✅ **LR2021 on V1, no keyboard** (2026-10-20): Espectro on the LR2021 SKU
— 2.4 GHz in dBm (101 steps, 20 sweeps/s), an unbroken 150–960 MHz panorama
(406, 5.0/s), 1.5–2.5 GHz (501, 4.2/s) and the fine spans (433: 26.4/s); the
keyboard's radios keep the bands they can measure. Meshtastic's radio is lent
and given back: refused broadcasts while open, `sent` after (ESPECTRO §8).
Read from the screen's labels over the console (board locked); screens and
plug/pull transitions in the simulator on both panels. 315/868/915 measured
on 2026-10-21 (10.5 / 14.7 / 15.7 sweeps/s), with every step reading at every
band edge. The dBm view's 91–187 ms LVGL stalls were touch reads starved by
the sweep task's priority plus a whole-picture waterfall repaint; now 55–75 ms
viewing and 28 ms paused (ESPECTRO §8.4). **Owed:** V2's LR2021 on hardware;
a Wi-Fi layer on the dBm view; the CC1101 sweep's new priority on hardware.

✅ **PMR446 transmit probe on V1 + LR2021** (2026-10-21): GFSK at 446.08125 MHz,
100 kbit/s, ±2.5 kHz, a 1-bit sigma-delta stream of CTCSS 67.0 Hz and 1 kHz beeps
through the TX FIFO; 6 bursts of 4 s, no underflow, and a real walkie on channel 7 /
CTCSS 01 played the beeps. **Owed:** which power was heard, ERP and harmonics, voice
quality, the gap between chained packets (WALKIE §2). 🟡 **Walkie Talkie app**:
built (CTCSS, 16 channels, squelch, time-out), simulator-checked and builds on V1/V2/AIR;
**owed:** validation on air both ways, ERP, DCS ([WALKIE.md](apps/WALKIE.md)).

✅ **Wi-Fi layer on V1** (2026-10-07): the networks `svc_scan` holds drawn
over the 2.4 GHz plot and named in the telemetry; read from the table only,
never by scanning (a station scan transmits). Checked by reading the screen's
labels over the console; a screenshot was not taken (the board was locked).

### ADS-B on the LR2021 — `adsb`

🟡 **Built and running on V1 + LR2021** (2026-10-26, Madrid, indoors, external
antenna): the LR2021's OOK engine at 2 Mchip/s with the Mode S preamble as its
detector pattern. A feasibility probe first: 80 and 141 CRC-clean frames in
45 s, 1–4 aircraft, -64 to -102 dBm; the internal antenna heard none indoors.
Then the app's own firmware, driven over the console: 90 frames from 3
aircraft in 60 s (HAT3032 at FL310, 431 kt, squawk 5067), and a position from
an even/odd pair -- TVF22DP at FL390, 40 km south of Madrid, track 214°; no
frame lost to the ring; receiver stopped and the radio given back cleanly.
App, service and Maps layer simulator-checked with the probe's real frames
replayed (both orientations, `--smoke`, `--audit-fonts` 0 bad); the aircraft
database download -- Settings › Network › Aircraft, beside Manufacturers,
LR2021 boards only -- run end to end in the simulator (572,397 records,
matched an independent parser), and then on the board over Wi-Fi: 7,977 KB
in 132 s through the ROM's inflate, the same 572,397 records and 26,831 KB,
and the list showing registrations and types of what was overhead (EC-MSS
C56X, 9H-LOW A320, CP-3214 A332). Airlines (Mictronics' operators table, 6,287,
fetched by the same button) shown by radiotelephony name in the list, detail
and map card; checked in the simulator against Python's JSON parser and by the
owner on V1. Decoder host-tested against pyModeS and 1090 MHz Riddle
vectors ([ADSB.md](apps/ADSB.md)). Builds on V1, V2 and AIR (no app on AIR).
Outdoors (the owner, same day): internal antenna 1 aircraft at 15 frames/min,
external 12 at 350 frames/min.
**Owed:** V2's LR2021; whether the download's
32–86 kB/s is the network or the card; sensitivity
(the detector fires 600–1,250 times a second on noise); positions indoors
come rarely -- a pair within 10 s is needed without a GNSS fix.

---

## C — Codes, Contacts and Calendar

**State: 🟡** · Reasoning: [ENGINEERING-NOTES §6](ENGINEERING-NOTES.md#6-codes-contacts-and-calendar-c1c4)

| Round | State | Notes |
|---|---|---|
| C1 · Generate QR | ✅ | Versions 1–20, all ECC levels; Wi-Fi, note, position and contact (MECARD) |
| C2 · Read QR | ✅ | Camera preview and Gallery; 165/165 synthetic corpus images through the camera/JPEG path, 164/165 through grey (PNGs), zero false positives, scored by a host test; the version-12 keystone reads since 2026-10-06 (alignment patterns measured near to far, piecewise grid). Gallery PNGs are scanned too: on V1 (2026-10-06) a 1480 px transparent, a 232 px cropped to the symbol and a 165 px palette PNG all show their banner (decode 0.9 s for the large one, scan 17-46 ms), and JPEGs still read |
| C3 · Contacts | ✅ on V1 | `/store/contacts.vcf`; vCard 2.1/3.0/4.0 import, unmodelled properties preserved, MECARD sharing; a scanned MECARD or vCard opens the editor pre-filled with a duplicate warning. **On V1, 2026-10-05:** import from the card (2.1 quoted-printable accents, 3.0 with an `X-` property kept, 4.0, a duplicate counted), export byte-identical to the store, a MECARD QR read from the Gallery and saved. Re-importing the export counted one name-only contact as new; two cards of one name with no phone or email on either side are now one person (relatives are still told apart by what they can be reached on) |
| C4 · Calendar events | ✅ on V1 | `/store/calendar.ics`; RRULE subset that refuses to guess; reminders; birthdays from Contacts; `.ics` import with a summary before writing, and export, from the Card screen at the Years level; **an event from a scanned code** (VEVENT, bare or in a VCALENDAR) opens the editor pre-filled, warning when it is already here. **On V1, 2026-10-05:** import (UTC in summer and winter, all-day, weekly with COUNT and a reminder, one undated event skipped), export byte-identical, re-import all duplicates, a VEVENT QR from the Gallery saved at the right local time. UTC times are read in the device's zone per date (they were read as local until 2026-10-03) |

---

## U — Firmware updates

**State: ✅ on V1** · Detail: [UPDATES.md](apps/UPDATES.md)

The Updates app installs the system, the co-processor, or both from `/update`
on the microSD, identifying each file by its header (`fw_image`) rather than
its name. The system image goes to the inactive OTA slot with rollback enabled;
the next boot confirms it and pushes the carried co-processor image.

**On V1, 2026-10-01** (UPDATES §8): every path from the card — system plus
co-processor, co-processor only (pinned, and the pin survives a reboot), system
without the switch (unpins; the boot sync pushes the carried co-processor back),
an older image, a corrupt copy refused before any erase, another board's image
not offered, and a forced rollback to the previous slot. **Still owed:** V2 and
the AIR. Boards receive the rollback-capable bootloader only with their next
full USB flash. Update from the internet is not built.

---

## Cross-cutting

| Concern | State | Notes |
|---|---|---|
| Memory | ✅ | Large static buffers in PSRAM (`EXT_RAM_BSS_ATTR`, ~124 KB moved 2026-09-28); `SPIRAM_MALLOC_ALWAYSINTERNAL=0` keeps the DMA-capable heap at ~56 KB free |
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

## Backlog

- Verify LR2021 receive/transmit and sleep/resume on V1/V2, and LR1121 on AIR.
- LoRa IRQ servicing: validate V2/AIR's direct GPIO 5 path; packet loss in bursts and a soak (MESHTASTIC §1.1).
- Verify AXP517 battery/charging on V2/AIR: pack/cable/full states, current, NTC protection, charge termination and V2 EX_VBAT selector. Verify V2 fixed/PPS contracts, renewal, unplug and ordinary 5 V fallback with real chargers. AIR high-voltage PD ratings are undeclared; ES8389 playback/recording remains pending.
- AIR NFC read/write/emulation and RFAL/Flipper handoff on hardware.
- Verify volume keys and the lateral panel on V2/AIR once ES8389 audio is available.
- Verify V2/AIR front LED polarity, visibility, current and screen-off reminders.
- Verify V2 onboard USB Ethernet topology, DHCP/DNS/traffic, Wi-Fi route fallback, independent Type-A power, PD charging and orderly USB shutdown. Type-A MSC/HID and Type-C OTG remain pending.
- Power-off charging screen; double-tap to wake.
- MIFARE Classic key recovery; Classic emulation beyond UID.
- Verify AIR infrared RX/TX, carrier, range and long AC frames; decoded/RAW learn/replay and universal remotes are built (Phase 8).
- Cellular service through the AIR's nRF9151; verify its GNSS path on hardware (Phase 8).
- Measure the added Network discovery protocols on V1 Ethernet and hosted Wi-Fi: DNS-SD type enumeration, NetBIOS names and SSDP descriptions; record coverage and latency independently of the earlier reverse-DNS/mDNS measurements.
- CJK and Cyrillic scripts (per-language fonts on the card).
- Firmware update from the internet.
