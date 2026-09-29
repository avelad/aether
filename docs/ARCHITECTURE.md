# Aether — Architecture

Design document for **Aether**, an application OS on the LILYGO T-Display-P4 family (ESP-IDF).
This is the source of truth for the system design; the delivery plan lives in
[ROADMAP.md](ROADMAP.md).

---


## Where the other documents are

| | |
|---|---|
| [ROADMAP.md](ROADMAP.md) | **What is done and what is not.** The single source. |
| [APPS.md](APPS.md) | What each app is, and the limitations it states on screen. |
| [APP-PATTERN.md](APP-PATTERN.md) | **How to build an app** — the descriptor, gates, i18n, lifecycle, and the traps each rule exists because of. Read it before writing one. |
| [SIMULATOR.md](SIMULATOR.md) | What the simulator proves, what it cannot, and every command. |

This file is the system: the component tree, the services, storage, and the
multi-target build.

## 1. Goals and non-goals

**Goals**

- A small OS shell: a **launcher** (home), a **status bar**, a **notification center**, and a
  **Settings** app.
- A stable **app framework** so apps are self-contained and added/removed by target.
- **Per-app notifications**, configurable in Settings (enable/disable + sound/haptic/LED).
- **Two background radio services** — Meshtastic (LoRa) and Remote ID (C6/C5 sniffer) — that
  can run behind the UI, each with a **"run in background" toggle** in Settings.
- **Screen brightness**, device **info**, **language**, time and power settings.
- **Multi-target build**: one codebase compiles for T-Display-P4 V1.0, V2.0 and T-Display-P4-AIR, pulling
  in only the apps available for that hardware.
- **Multi-language UI (i18n)** with a runtime language switch.
- **A central input method** (`os_input`): one on-screen + physical keyboard served to every
  app, so no app implements its own.
- **Display rotation** (fixed value or auto via accelerometer, portrait default; landscape
  forced while a keyboard is active).
- **Firmware update** over cable (USB) or from the microSD (the Updates app), both preserving user
  settings (NVS) and data (SD) — §7.7.
- Apps: Compass, Camera, Maps (GPS + SD tiles + Remote ID overlay), Remote ID, Meshtastic,
  **Recorder** (if a mic is present), **NFC** and **Sub-GHz** on V1 and V2 (keyboard accessory —
  the same accessory fits both revisions) and NFC on the AIR, and — AIR only — **Infrared**.

**Non-goals (for now)**

- No web server / remote UI (Remote ID gets a *local* LVGL UI, unlike the `esp32-p4` origin).
- ~~No OTA-over-link to the co-processor.~~ **Superseded.** The P4 cannot put the C6 into download
  mode, so an image can only reach it over the link — see §8.1 and `coproc/README.md`. The image
  ships inside the P4 application and is pushed automatically whenever the two disagree.
- **Networking is deliberately narrow, but it exists.** LoRa is only Meshtastic and gives no
  Internet path. Two paths do: the **base board's wired Ethernet** (SNTP time, connection info,
  map tiles), and the **C6 as a Wi-Fi station** — one 2.4 GHz MAC cannot both survey channels and
  hold an association, so Wi-Fi and Remote ID are mutually exclusive (§8.1). Bluetooth is not:
  BLE is a separate stack and runs beside the station.
  Maps therefore render from an SD cache and **top it up opportunistically** when a path is
  available (Phase 4). Firmware updates remain over cable (§7.7).
- No full Meshtastic node (no MQTT / modules / admin). We implement a **client subset** — see §9.

---

## 2. Hardware targets

Both targets are **ESP32-P4** application hosts. We build against **ESP-IDF 5.5.5** (the line the
public LILYGO driver supports; see §2.2 for why not 6.0.2). All board specifics come from the GPL-3.0
[`lilygo_device_driver`](https://github.com/Xinyuan-LilyGO/lilygo_device_driver) (an ESP-IDF
component, C++11, needs ≥ IDF 5.5.3), which centralizes pin maps, power sequencing and chip
access. It exposes a Kconfig `choice "Select the device to build"` — we drive our target
selection from the same switch.

Since driver 2.3.0 that `choice` has a **second** level: T-Display-P4 is one
device with two hardware revisions, `DEVICE_VERSION_V1` and `_V2`, defaulting to
V1. Three boards, two device choices.

| Function | T-Display-P4 **V1.0** | T-Display-P4 **V2.0** | T-Display-P4-AIR |
|---|---|---|---|
| Host MCU | ESP32-P4 (RISC-V dual, no radio) | ESP32-P4 | ESP32-P4 |
| Display | MIPI-DSI (2 lanes, RGB565/888), auto-detected: **HI8561 TFT 540×1168** or **RM69A10 AMOLED 568×1232** — see §2.1 | same two | same two |
| Backlight | **PT4103** PWM (GPIO51), ≤ 1 kHz | **SY7200A** PWM (GPIO50), 20 kHz | **SY7200A** PWM (GPIO50) |
| Remote ID radio | **ESP32-C6** on SDIO2 (GPIO14–19), `kEsp32c6En`/`WakeUp` via XL9535 | **ESP32-C5** on SDIO2, *same pins as V1* | **ESP32-C5** on SDIO2 (dual-band 2.4/5 GHz) |
| LoRa (Meshtastic) | **SX1262** (SPI1, `cs=24 busy=6`), Semtech SX126x driver via `usp_cpp_bus_driver` — **the only LoRa chip Aether drives** | **LR2021** (SPI1, `cs=7 busy=6`), fitted — **not driven yet** | **LR1121** (SPI1, `cs=7 busy=6`) — **not driven yet** |
| GPS | **L76K** UART (tx=22 rx=23) + `kGpsWakeUp` | **L76K** UART (tx=37 rx=38, PPS=36) | onboard **GNSS** |
| Compass / IMU | **ICM20948** (accel+gyro+AK09916 mag), or **QMI8658** + **QMC6309** — autodetected | **BHI260AP** + **QMC6309** mag | **QMC6310N** mag + **BHI260AP** |
| Charger / gauge | LGS4056HDA + **BQ27220** | **AXP517** (both) | **AXP517** |
| Audio codec | **ES8311** | **ES8389** + NS4150 amp | **ES8389** |
| RTC | **PCF8563** | ESP32-P4 internal | ESP32-P4 internal |
| Camera | OV2710 / SC2336 / OV5645 (MIPI-CSI) | same | same |
| NFC | **ST25R3916** on the keyboard accessory (SPI) | **ST25R3916** on the same accessory (CS 28, IRQ 27) | **ST25R3916** (I2C, INT via XL9535) — same chip family as Flipper Zero, ST RFAL driver |
| Keyboard accessory | TCA8418 + XL9555 + CC1101 + nRF24L01 | **the same accessory**, on V2's own pins (I²C 45/46) | — |
| Ethernet | IP101 PHY (RMII) | USB adapter (RTL8152B) on the Type-A host port — not wired here | — |
| Keys | BOOT | **power (GPIO 11)**, volume up (BOOT 35), volume down (KEY 26) | — |
| Infrared | — | — | IR **TX=28 / RX=29**, NEC decode |
| Cellular | — | — | nRF9151 (LTE-M/NB-IoT, UART) — *future app* |

**V2 is not a subset of V1 and not a copy of the AIR.** It takes the AIR's power,
audio and BHI260AP, V1's GNSS, panel choice and keyboard accessory, and a radio
neither has. (Driver 2.3.0 compiled the accessory and the motion sensors for V1
only, and this table said V2 had none of them; the driver's September commits
and LILYGO's own V2 firmware say otherwise — BOARD-BRINGUP §5d.) `board.cpp` therefore splits three
ways rather than base-versus-rest; see the macro block at the top of that file
for why a two-way test would have compiled V1 code onto a V2.
| Audio codec | ES8311 | ES8389 + NS4150 amp |
| Haptics | AW86224 | AW86224 |
| RTC | PCF8563 | — (RTC via PMIC/GNSS) |
| Fuel gauge / PMIC | BQ27220 / SGM38121 | AXP517 (PMIC) + SGM38121 |
| I/O expander | XL9535 (power enables, resets) | XL9535 |
| Storage | microSD, SDIO 4-bit `/sdcard` | same |
| Extra | Ethernet (IP101) | — |
| Memory | 768 KB SRAM + up to 32 MB PSRAM, HW JPEG codec, 2D PPA accel | same |

**Co-processor link.** On these boards the C6/C5 sits on the SDIO2 bus. We re-mux two of those
lines as a **UART** (same trick proven in the `esp32-p4` project at 921600 baud) and speak the
`rid_link` protocol (COBS + CRC16) over it. `esp-hosted` is deliberately *not* used because
Wi-Fi RID needs promiscuous RX, which esp-hosted does not expose. The co-processor runs custom
sniffer firmware (§8).

> **To verify on real hardware (Phase 0):** SDIO2→UART re-mux on the LILYGO board; the
> `SKY13453` antenna switch routing on the base board (must not force LoRa and the C6 to share
> one antenna path in a way that breaks concurrent RX).

### 2.1 Accessory: T-Display-P4-Keyboard (base target)

The [T-Display-P4-Keyboard](https://lilygo.cc/en-us/products/t-display-p4-keyboard) is **not a
separate build target** — it is a plug-on accessory of the base T-Display-P4 (the driver's
`t_display_p4_keyboard_config.h` reuses the base pin map via the 2×8P / 1×4P headers). It is
detected at runtime by probing its I2C devices. It carries far more than keys:

- **TCA8418** — 10×7 physical QWERTY matrix (F-keys, Ctrl/Alt/Fn/Shift, arrows, and a dedicated
  **Record** key), backlit (SY7200A), with a second XL9555 expander and status LEDs.
- **T-Mix-RF** module: **CC1101** (sub-GHz 300–928 MHz, Flipper-style), **nRF24L01** (2.4 GHz),
  **ST25R3916** (NFC — same chip as the AIR), **LR1121** (LoRa).

Split of work: the **input side is implemented in Phase 1** — the physical keyboard driver
(TCA8418 + XL9555 + SY7200A backlight + LEDs) behind the central input method (§7.5), plus
`board/` **accessory detection** (probe the TCA8418/XL9555 on I2C port 3 **at boot only** — no
hot-plug) so the OS uses the physical keys when attached and falls back to the on-screen keyboard
when not. This validates the
`os_input` abstraction against real hardware instead of a stub and makes text-heavy development
easier. The **RF chips stay in backlog** — CC1101 (sub-GHz), nRF24L01, LR1121 (LoRa), and the
ST25R3916 (NFC). All four hang off **SPI1, shared with the SX1262** (LoRa), so any RF app must
arbitrate the bus with Meshtastic; and the accessory ST25R3916 is on **SPI**, whereas on the AIR
it is on **I2C**, so NFC there needs a second RFAL transport binding. For both reasons **NFC on
base + keyboard is backlog** — NFC ships on the AIR only for now.

### 2.2 Driver integration & versioning (from the reference example)

Findings from the official [`lilygo_device_driver_example`](https://github.com/Xinyuan-LilyGO/lilygo_device_driver_example)
that shape how Aether uses the driver:

- **Version pin — `main` commit `2a039bd` (2.1.1), vendored; ESP-IDF 5.5.x (not 6.0.2).** The
  driver is a **git submodule under `libraries/`**, not a registry or `git:` dependency, because it
  declares three of its own dependencies as local sibling paths and LILYGO have confirmed those will
  not be published to the registry ([issue #1](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/issues/1)).
  Five submodules in total; `cpp_bus_driver` is among them because this commit needs **2.2.0** and
  the registry stops at 2.1.0. Cloning is `--recursive` — `usp_cpp_bus_driver` nests
  `Lora-net/usp`. All GPL-3.0.
  **The stack still targets ESP-IDF 5.5.x and does not compile on 6.0.2** (the `esp_lcd` MIPI-DSI
  DPI config, `i2s` and `ledc` APIs changed in 6.0). Verified: Aether's own code and the
  CMake/Kconfig configure cleanly on 6.0.2, but `cpp_bus_driver`'s low-level sources fail. **Aether
  builds on ESP-IDF 5.5.x** (5.5.5 since 2026-09-28, 5.5.4 before) until LILYGO publishes the 6.0 port. See PHASE0.md.
  - **Consequences:** **both targets now build** — base and AIR. AIR has never run on hardware and
    `board/` still returns nothing for its magnetometer and IMU, so building is not working. **NFC**
    is no longer blocked on availability: `stsw-st25rfal002_cpp_bus_driver` is vendored, and what
    remains is writing the app (Phase 8). Aether's IDF (5.5.5) differs from the `esp32-p4`
    co-processor project (6.0.2) — fine, they are separate builds.
- **LVGL port pattern** (adopted for Phase 1 `os_ui`, from `common_lvgl.cpp`): a hand-rolled port,
  **not** `esp_lvgl_port`. `lv_display_set_buffers(..., LV_DISPLAY_RENDER_MODE_PARTIAL)` with a
  PSRAM draw buffer; flush via the driver's `screen->SendColorStreamCoordinate(x1,y1,x2,y2,px)`;
  flush-ready signalled by `esp_lcd_dpi_panel_register_event_callbacks()` on the MIPI-DSI **panel
  handle** (`bus().screen_mipi_bus->device_handle()`). This resolves the earlier open question — no
  separate panel-IO handle is needed.
- **Panels are HI8561 or RM69A10**, auto-detected; `GT9895` is a touch controller, not a panel.
  **They are different sizes**, which is not a detail the UI may ignore:

  | Panel | Resolution | Diagonal | Density | Glass |
  |---|---|---|---|---|
  | HI8561 (TFT) | **540 × 1168** | 4.05″ | ≈318 ppi | ≈43.2 × 93.4 mm |
  | RM69A10 (AMOLED) | **568 × 1232** | 4.1″ | ≈331 ppi | ≈43.6 × 94.6 mm |

  Both figures are the driver's own (`device/t_display_p4/config.h` since 2.3.0, namespaces `hi8561` and
  `rm69a10`); the diagonals are LILYGO's. Physically the two are nearly the same piece of
  glass — the AMOLED just puts 5 % more pixels on it. **Nothing may hardcode 540**: the
  firmware reads `board_info()->screen_w/h`, and the simulator can boot as either
  (SIMULATOR.md § 8). See [UI-DESIGN.md](UI-DESIGN.md) for what that costs a layout.

  Brightness also differs: **HI8561 → PWM backlight** (`chip().hi8561_backlight`),
  **RM69A10 → panel command** (`chip().rm69a10->SetBrightness()`). `board_set_brightness()`
  abstracts the two.
- **Camera** uses `espressif/esp_video` (submodule `esp-video-components`), configured by
  `CONFIG_CAMERA_*` Kconfig (e.g. `CONFIG_CAMERA_OV2710`), *not* the driver's camera Kconfig.
- **Stock C6/C5 firmware is esp_hosted** ("network_adapter", over SDIO), updatable from a
  `coprocessor_fw` flash partition. Aether's Remote ID replaces it with custom sniffer firmware
  (§8) — so we forgo the stock Wi-Fi-over-esp_hosted path, consistent with dedicating the C6/C5 to
  Remote ID.

- **⚠️ Driver-version watch (maintenance task).** Five submodules now move together, and nothing
  tells us when they diverge — a `git submodule update --remote` that builds is the only check
  there is. **When LILYGO tags a release that builds on ESP-IDF 6.0**, re-evaluate moving Aether to
  **6.0.x** and drop the `main/Kconfig.projbuild` shim if the driver moves those options back into
  its own Kconfig. Bumping the pin is now `git -C libraries/<lib> checkout <sha>` plus a build, not
  a manifest edit. Watch
  [commits](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/commits/main) rather than
  releases — this project pins a commit, and the interesting changes land there first.

---

## 3. Software stack

```
┌──────────────────────────────────────────────────────────────┐
│  Apps      launcher · settings · compass · camera · maps ·    │
│            remote-id · meshtastic · nfc(AIR) · ir(AIR)         │
├──────────────────────────────────────────────────────────────┤
│  OS core   app framework · lifecycle · event bus · notify ·   │
│            input/keyboard · settings · i18n · power · storage │
├──────────────────────────────────────────────────────────────┤
│  Services  svc_rid (C6/C5 sniffer + store) ·                  │
│            svc_mesh (LoRa mesh client)                        │
├──────────────────────────────────────────────────────────────┤
│  UI        LVGL 9 + esp_lvgl_port (MIPI-DSI, PPA, touch)      │
├──────────────────────────────────────────────────────────────┤
│  Board     board/ wrapper over lilygo_device_driver          │
├──────────────────────────────────────────────────────────────┤
│  Platform  ESP-IDF (FreeRTOS, NVS, mbedTLS, esp_video, SDMMC) │
└──────────────────────────────────────────────────────────────┘
```

- **UI:** LVGL 9 with a **hand-rolled port** following the LILYGO reference (`common_lvgl`, see
  §2.2): partial-render draw buffer in PSRAM, flush via the driver's `SendColorStreamCoordinate`,
  flush-ready via `esp_lcd_dpi_panel_register_event_callbacks()` on the DSI panel handle. Portrait,
  at whichever of the two panel sizes §2.1 detected (matches the phone-like form factor).
- **Board layer:** a thin `board/` component wraps the LILYGO driver singleton so the rest of
  the OS never hardcodes pins — it asks `board_*()` for the display handle, an I2C bus, the LoRa
  module, the GPS UART, etc. This is where the two targets diverge.
- **Services** are UI-independent FreeRTOS tasks that own a radio and a data store; apps are
  views onto them.
- **UI threading:** LVGL is single-threaded and not thread-safe. Service tasks **never call LVGL
  directly** — they publish to the event bus, and any subscriber handler that touches the UI runs
  on the LVGL task under the `esp_lvgl_port` lock.

### 3.1 Memory & PSRAM bandwidth budget

On the P4 the binding constraint is **PSRAM bandwidth, not size** (32 MB is ample). Several
masters hit PSRAM at once: the MIPI-DSI controller scans the framebuffer out every refresh
(568×1232×2 B ≈ 1.40 MB/frame on the AMOLED, ~84 MB/s at 60 fps; 1.26 MB and ~76 MB/s on the
smaller TFT), LVGL renders into it, the PPA rotates, and the
camera writes CSI frames (1080p ≈ 4 MB/frame). Design rules, tracked from Phase 0 rather than
discovered in Phase 7:

- **Framebuffers:** budget explicitly — start with one full framebuffer + a smaller LVGL partial
  render buffer rather than two full buffers, and measure. RGB565 unless a screen needs RGB888.
- **Camera:** preview at a reduced resolution; go full-res only for the capture itself, and avoid a
  live preview running concurrently with another PSRAM-heavy service when the budget is tight.
- **Worst case to validate:** "camera preview + Meshtastic + Remote ID + LVGL" together — buffer
  count/size and task priorities are part of the plan, not an afterthought.

---

## 4. Component tree (ESP-IDF)

```
aether/
├── CMakeLists.txt                     project
├── partitions.csv
├── sdkconfig.defaults                 common
├── sdkconfig.defaults.t_display_p4
├── sdkconfig.defaults.t_display_p4_air
├── main/                              app_main: NVS, board, OS boot, launcher
├── components/
│   ├── board/                         wrapper over lilygo_device_driver (per-target glue)
│   ├── os_core/                       app registry, lifecycle, event bus, service supervisor
│   ├── os_ui/                         LVGL init, theme, status bar, notification center, widgets
│   ├── os_input/                      shared virtual + physical keyboard, rotation-aware
│   ├── os_i18n/                       string catalogs + runtime language switch
│   ├── os_notify/                     notification manager (badge/list/sound/haptic/LED)
│   ├── os_settings/                   settings store (NVS) + Settings data model
│   ├── os_power/                      PMIC, fuel gauge, sleep, backlight/brightness
│   ├── os_kbdled/                     keyboard accessory's 3 LEDs: radio activity / modifiers / off
│   ├── os_storage/                    SD mount + path helpers
│   ├── svc_rid/                       Remote ID service (ports aircraft_store + link_rx)
│   ├── svc_mesh/                      Meshtastic client service (§9)
│   ├── rid_link/                      vendored from esp32-p4 (COBS+CRC link protocol)
│   ├── opendroneid/                   vendored from esp32-p4 (ODID decode)
│   ├── meshtastic/                    protocol stack: header, crypto, hand-written protobuf, NodeDB, messages, config, QR (§9)
│   ├── app_launcher/
│   ├── app_settings/
│   ├── app_compass/
│   ├── app_camera/
│   ├── app_recorder/                  registered only if a mic is present (runtime-gated)
│   ├── app_maps/
│   ├── app_remoteid/
│   ├── app_meshtastic/                conversations, nodes, traceroute
│   ├── app_nfc/                       AIR only (Kconfig-gated); base+keyboard NFC is backlog
│   └── app_ir/                        AIR only (Kconfig-gated)
├── coproc/
│   └── firmware/                      ONE sniffer, two build targets: C6 (V1) / C5 (V2 and AIR)
└── docs/
```

Vendored-from-`esp32-p4`: `rid_link`, `opendroneid`, `aircraft_store` logic, the C6 sniffer.
Dropped-from-`esp32-p4`: HTTP server, web SPA, MAVLink bridge, Ethernet, C6 OTA-over-link.

---

## 5. App framework

Every app is a component that registers one descriptor. Apps never own the screen lifecycle;
the launcher creates/destroys their root object and drives resume/pause.

> **Writing one?** [APP-PATTERN.md](APP-PATTERN.md) is the working reference: the descriptor,
> the six-language string table, which font a label may use, the `lv_layer_top()` font trap,
> gesture bubbling, and what to run before calling it done. This section describes the
> framework; that one describes how to use it without repeating a bug we have already shipped.

> **This mask was designed and never built.** No `os_target_mask_t` exists in
> `components/`; app availability is decided by Kconfig at compile time and by
> peripheral probes at runtime, which is the "two gating levels" described
> below. The declaration is kept here as the shape a third level would take if
> one is ever needed — and it would need a third bit now, for V2.

```c
typedef enum { OS_TARGET_P4 = 1 << 0, OS_TARGET_P4_AIR = 1 << 1 } os_target_mask_t;

typedef struct os_app {
    const char       *id;            // stable slug, e.g. "compass"
    const char       *name_key;      // i18n key for the display name
    const lv_img_dsc_t *icon;        // launcher icon
    os_target_mask_t  targets;       // which boards this app supports
    void (*on_create)(lv_obj_t *root, void *ctx);  // build UI under root
    void (*on_resume)(void *ctx);    // became foreground
    void (*on_pause)(void *ctx);     // left foreground (still alive)
    void (*on_destroy)(void *ctx);   // reclaim UI + memory
    bool (*available)(void);         // optional runtime gate (mic present, accessory attached…)
    void  *ctx;
} os_app_t;

void os_app_register(const os_app_t *app);   // called from a constructor per app component
```

- The **registry** is populated at startup; the launcher lists an app only when its `targets`
  bit matches the compiled target **and** its `available()` gate (if any) returns true. Two
  gating levels: **compile-time** (Kconfig — e.g. `app_nfc` and `app_ir` are AIR-only; the base
  board has no IR transceiver wired — the P4 *has* the RMT peripheral, but neither the base board
  nor the keyboard accessory routes an IR LED/receiver) and **runtime** (`available()` — e.g.
  `app_recorder` needs a microphone to be detected).
- **Lifecycle:** at most one foreground app. `on_pause` keeps the app's *service* running (if
  any) but frees heavy UI. `on_destroy` is called under memory pressure or on explicit close.
- **Event bus** (`os_core`): a lightweight publish/subscribe for cross-cutting events
  (new Meshtastic message, new aircraft, GPS fix, battery low, SD mounted). Apps and the
  notification manager subscribe; services publish. Since LVGL is single-threaded, UI-touching
  handlers run on the LVGL task (the bus marshals them there); service tasks never touch LVGL.

### Services vs apps

A **service** owns a radio + a data store and runs whether or not its app is foreground:

- `svc_rid` — drives the C6/C5 link, feeds `aircraft_store`, emits `EVT_RID_NEW_AIRCRAFT`.
- `svc_mesh` — drives LoRa through `mesh_phy`, maintains the mesh NodeDB + message log, and
  raises Meshtastic notifications through `os_notify` directly (no event bus message).

A **service supervisor** in `os_core` starts/stops each service task and powers its radio based
on two inputs: the Settings **background toggle**, and whether the owning app is foreground.

| background toggle | app foreground? | service runs? |
|---|---|---|
| ON | any | yes (always) |
| OFF | yes | yes |
| OFF | no | no (radio powered down) |

This is what makes "allow Remote ID / Meshtastic in background" in Settings meaningful, and it
lets a user trade battery for always-on detection per service.

---

## 6. Notifications

A single `os_notify` manager is the only path to user alerts.

```c
typedef enum { OS_NOTE_INFO, OS_NOTE_WARN, OS_NOTE_ALERT } os_note_level_t;

void os_notify_post(const char *app_id, os_note_level_t level,
                    const char *title_key, const char *body, uint32_t flags);
```

- On post, the manager checks the **per-app notification setting** (Settings → Notifications).
  If disabled for that app, it's dropped.
- If allowed: adds an entry to the **notification center** (pull-down list), shows a **status-bar
  badge**, and — per the app's setting and `flags` — optionally plays a **sound** (ES8311/ES8389),
  a **haptic** buzz (AW86224), and/or an **LED** blink (AIR).
- The Remote ID "new aircraft alarm" and an incoming Meshtastic message both go through this one
  path, so behavior is consistent and centrally muteable.

Per-app notification config (persisted in NVS): `enabled`, `sound`, `haptic`, `led`, plus a
global "Do Not Disturb".

---

## 7. Cross-cutting subsystems

### 7.1 Settings (`os_settings`)

A typed key/value model persisted in **NVS**, with a Settings app rendering it. Groups:

- **Display:** brightness (0–100; PWM backlight on the TFT panel, panel dimming command on the
  AMOLED — abstracted behind `board_set_brightness()`, since the driver auto-detects the panel),
  auto-dim timeout, **rotation** (Auto / 0 / 90 / 180 / 270; see §7.6).
- **Notifications:** per-app enable + sound/haptic/led; global Do Not Disturb.
- **Services:** `rid.background` (on/off), `mesh.background` (on/off); Meshtastic config in
  `/store/mesh.cfg` — names, a preset from a fixed EU868 table (SFNarrow is one row), hop limit,
  eight channels, position sharing, per-conversation alerts —
  defaulting to LongFast (§9); Remote ID TTL and log-to-SD.
- **Language:** UI language (see 7.2).
- **Time:** set from **GPS/GNSS** (configurable sync interval) or **SNTP over Ethernet** when the
  base board is connected; the RTC (PCF8563 on base) holds time between syncs; timezone; manual
  override as fallback.
- **Info:** model + firmware version, battery % (BQ27220 / AXP517), SD free space, co-processor
  firmware version, chip temps.
- **Power:** sleep timeout, sleep level.
- **System:** **factory reset** (clears NVS only; SD user data is left intact — see §7.7).

### 7.2 Internationalization (`os_i18n`)

- **The system only owns the current language.** `os_i18n` exposes `os_i18n_lang()`,
  `OS_LANG_LABELS[]`, and a setter; it holds **no central catalog**. **Each app keeps its own
  string table** (`STR[OS_LANG_COUNT][...]`, indexed by `os_i18n_lang()`, EN fallback) — apps own
  their text.
- App descriptors expose a localized `name()` and an `icon`, so the shell (launcher/nav bar/
  notification shade) shows each app's own translated name.
- Initial languages (all Latin-script, cheap on glyphs): **EN, ES, FR, DE, IT, PT**.
- **Changing the language persists it and reboots** (`os_i18n_apply_restart`) — a cold switch, by
  design: no live re-translation, which keeps every app's text handling trivial.
- **Fonts:** one embedded LVGL font covering Latin-1 + extended is enough for the initial set.
  CJK/Cyrillic would require per-language fonts loaded from SD (large glyph atlases) — deferred.

### 7.2a Shell chrome (status bar + notification shade)

- **Status bar** (`os_core`): a thin top bar with the **clock** + **battery** + an unread-dot;
  below it a nav bar (back + title). Tapping the status bar, or a **swipe-down gesture**, pulls the
  **notification shade** down (iOS/Android style).
- **Notification shade** (`os_notify`): each entry shows the posting app's **icon + text** and
  **opens that app on tap**. `os_notify` stays decoupled from `os_core` via a provider
  (icon/color/name/open) the shell installs at startup.
- **Home** (`app_launcher`): a springboard — clock + date + an app-icon grid (per-app color), over
  a **user-customizable background** (swatches in Settings, persisted in NVS).

### 7.3 Power (`os_power`)

Brightness via `board_set_brightness()` (PWM backlight on the TFT panel, panel dimming command on
the AMOLED — the two panel variants are auto-detected by the driver); battery % and health from
the fuel gauge/PMIC; auto-dim and light/deep sleep with wake on touch/button/GPS/co-processor.
Background services keep the P4 awake when enabled; with both toggles off the device can reach
deep sleep.

### 7.4 Storage (`os_storage`) — SD layout

**The names below are the ones in `os_storage.h`, and that header is the only
place they are written down.** This section described `captures/` and `mesh/`
for months while the code wrote `DCIM/` and `Meshtastic/` — the layout was
twelve string literals scattered across as many components, so there was nothing
to keep the document and the card in step. There is now.

```
/sdcard/
├── maps/{z}/{x}/{y}.jpg    slippy-map tiles — JPEG (HW-decoded on the P4; chosen for speed +
│                           size). PNG works but decodes in software; raw RGB565 is an option
│                           for zero-decode panning at ~128 KB/tile.
├── DCIM/                   camera photos and screenshots (JPEG/PNG)
├── recordings/             voice memos (WAV, mono PCM)
├── notes/                  plain-text notes
├── Music/                  audio the Music app plays
├── Meshtastic/             message log + node database
├── nfc/                    saved NFC dumps            (AIR, not built)
└── ir/                     saved IR code sets         (AIR, not built)
```

**DCIM and Music are capitalised deliberately.** A camera or a music player put
in front of this card expects those names, and the card is a shared object — it
is not ours to rename.

`os_storage` also owns the two things every app was doing by hand:
`os_storage_ensure()` creates a directory and every missing level above it
(six components had their own `mkdir`, with different rules, and `svc_tiles` had
grown a private recursive one), and `os_storage_dir_bytes()` walks a directory
so Settings can say **where** the card went rather than only how much of it is
gone. Not `os_store` — that is the internal LittleFS partition for what must
survive a missing card.

### 7.5 Input & virtual keyboard (`os_input`)

One central input method, so **no app implements its own keyboard**. Provided from Phase 1.

- **On-screen keyboard:** a single shared `lv_keyboard`. An app just creates an `lv_textarea`
  and calls `os_kbd_attach(textarea, mode)`; `os_input` owns show/hide, placement, and the
  **layout per language** (wired to i18n).
- **Physical keyboard:** the same module multiplexes hardware key events (the TCA8418 QWERTY on
  the keyboard accessory — §2.1, driver implemented in Phase 1 and gated by accessory detection)
  into the focused textarea; when a physical keyboard is present the on-screen one auto-hides.
  Apps are agnostic to the source.
- **Orientation coupling:** while any keyboard is active, the screen is forced **landscape**
  (typing on a ~550-px-wide portrait panel is cramped; the long edge in landscape is far better, and the
  physical accessory is landscape by construction). The prior orientation is restored on dismiss.
  See §7.6.

### 7.6 Display rotation & orientation

Rotation is a first-class, day-one capability of the display + input layer (retrofitting later
is expensive). Backed by the P4's **PPA** (2D accelerator) via `esp_lvgl_port`: 0°/180° via the
panel (`MADCTL`), 90°/270° via PPA framebuffer rotation — cheap on the P4, no CPU-bound software
rotate. Pixel count is identical either way (540×1168 ↔ 1168×540, or 568×1232 ↔ 1232×568), so
the PSRAM framebuffer budget is unchanged. Touch coordinates are transformed to match.

- **Modes (Settings → Display → Rotation):** **Fixed** (0/90/180/270) or **Auto** (driven by the
  accelerometer — ICM20948 / BHI260AP). **Portrait is the default.**
- **Keyboard override:** landscape is forced whenever a keyboard is active (§7.5), regardless of
  the current mode, then the previous orientation is restored.
- **Ownership:** `os_ui` owns the display and the rotation state; `os_input` only *requests*
  landscape when a keyboard opens and releases it on dismiss.
- Per-app UI must be laid out responsively for both aspect ratios (LVGL flex/grid); polishing the
  landscape layout of each app beyond "usable" is a per-app, later concern.

### 7.7 Firmware update

Firmware can be flashed **over the cable (USB-C)**. The P4 partition table has a dedicated **NVS**
partition and two 6 MiB app slots (`ota_0` and `ota_1`). Reflashing an app slot leaves NVS settings
and the **microSD** (recordings, captures, maps, logs, NFC/IR saves) untouched. The only path that
clears settings is the **factory reset** in Settings (NVS only; SD is never wiped).

**From the card, too** — the Updates app (`components/os_update`, design in
[UPDATES.md](UPDATES.md)). A system image is written into the inactive slot and
booted on probation: `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` is on, the new image
confirms itself once the shell is up, and one that never gets that far is
abandoned for the slot that wrote it. The bootloader itself only changes over the
cable, so a board gets rollback with its next full USB flash. A system image
carries its co-processor, which the next boot pushes over the link. Changing from
the previous 5 MiB slot layout requires flashing the new partition table and backing up and
restoring internal LittleFS data, since `storage` moves and shrinks to 0x3D0000 bytes. The
co-processor (C6/C5) is flashed separately over its own link (§8).

### 7.8 NVS encryption — not enabled, and not a decision for a laptop

**NVS is not encrypted.** Recording why, because the finding cost a read of
ESP-IDF 5.5.4's Kconfig and the answer is not the obvious one.

`CONFIG_NVS_ENCRYPTION` is not a flag that can be turned on by itself. It needs
one of two key-protection schemes, and **both burn eFuses irreversibly** the
first time a device boots with them:

| Scheme | What it needs | What it costs, permanently |
|---|---|---|
| `NVS_SEC_KEY_PROTECT_USING_FLASH_ENC` (the default) | `CONFIG_SECURE_FLASH_ENC_ENABLED`, plus a separate `nvs_keys` partition that flash encryption then encrypts | Flash encryption cannot be undone. §7.7's update story is a USB cable and plaintext images, and this ends that |
| `NVS_SEC_KEY_PROTECT_USING_HMAC` | An eFuse block key with purpose `HMAC_UP`. The ESP32-P4 has the HMAC peripheral, so this one does **not** require flash encryption | One of six eFuse key blocks, gone |

**Turning it on without either would be theatre**: the keys would sit in
plaintext beside the data they protect, and a status line reading "encrypted" is
something a person then trusts.

So it waits for hardware — there is nothing to validate a scheme against without
a board, and the first boot that gets it wrong cannot be taken back. **The
`nvs_keys` partition is not reserved either.** That is a deliberate consequence
of waiting rather than an oversight: adding it later moves `factory`, which means
a full reflash. On a device that has not shipped, that is a cheap bill, and
paying it later beats guessing the scheme now.

What is at stake, for whoever takes the decision: settings, saved Wi-Fi
credentials, the Meshtastic channel PSKs and the lock PIN. The credentials are
the part that argues for yes.

---

## 8. Remote ID service (`svc_rid`)

Direct reuse of the `esp32-p4` project with the network/web/MAVLink layers removed:

- **Co-processor firmware** (`coproc/firmware`, built for C6 or C5) does the 2.4 GHz (and,
  on C5, 5 GHz) sniffing: Wi-Fi promiscuous (Beacon + NAN) and BLE ext-scan (legacy + Coded PHY),
  extracts the OpenDroneID *container* bytes and forwards them over `rid_link`.
- **P4 side** decodes once with `opendroneid` into `aircraft_store` (thread-safe table of
  aircraft with position tracks) — reused verbatim.
- **App UI** (`app_remoteid`): a live LVGL list/detail of detected aircraft with tech badge
  (BLE / BLE-LR / Wi-Fi-Beacon / Wi-Fi-NAN), RSSI, IDs and position; feeds the Maps overlay.
- New-aircraft events raise a notification (the old "alarm") through `os_notify`.

The co-processor is updated over the link by the P4 (§7.7, `components/os_update`): from the
image the system carries, at boot, or from a co-processor image on the card.

### 8.1 Co-processor dual-mode (decided — Phase 3)

The C6/C5 runs **either** the Remote ID sniffer **or** a Wi-Fi station. The two are **mutually
exclusive** — one 2.4 GHz MAC cannot do promiscuous capture across hopping channels and hold an
association at the same time.

**WHAT IS BUILT DIFFERS FROM THE DECISION BELOW IN TWO WAYS**, and both were measured rather than
argued:

- **Not `esp-hosted`, and not a boot-mode reflash.** `coproc/firmware` is one image with one
  transport (SDIO, `rid_link`) and a `MODE_SET` message. Nothing reboots to change mode.
- **BLE IS NOT PART OF THE EXCLUSION.** The exclusion belongs to the Wi-Fi MAC, not to the radio:
  `CONFIG_ESP_COEX_SW_COEXIST_ENABLE` puts a scheduler between the Wi-Fi and Bluetooth stacks and
  they take the antenna in slots. So the modes the P4 can ask for are:

  | Toggles | The co-processor does |
  |---|---|
  | Remote ID | both sniffers, taking turns; **not** associable |
  | Wi-Fi | a station, associable, with the whole MAC |
  | Bluetooth | a BLE observer |
  | Wi-Fi + Bluetooth | a station **and** an observer, sharing the antenna |
  | airplane, or nothing on | the rail is off |

  Remote ID still excludes the other two, because its Wi-Fi ear *is* the survey.

**Implementation:** a **single combined C6 firmware** that reads a **boot-mode flag** and starts
either the sniffer (**UART + `rid_link`** transport) or the esp-hosted slave (**SDIO** transport).
Switching mode **reboots the co-processor** (no reflash) and the P4 reconfigures its side to the
matching transport (adding `esp_hosted` / `esp_wifi_remote` on the host for Normal mode). Default =
**Remote ID** (the device's purpose); **first-boot asks the initial mode (Wi-Fi vs Remote ID)** and
it's changeable in Settings.

Effect: **Normal mode re-enables wireless networking** (Wi-Fi Internet → online map tiles, OTA,
NTP; BT peripherals) — but only while *not* in Remote ID mode. When Normal is active the Remote ID
app is unavailable and Wi-Fi settings appear, and vice-versa. On the **AIR** this matters more (no
Ethernet, so C5 Normal mode is its main wireless path); on the base, Ethernet already covers wired
networking.

---

## 9. Meshtastic client service (`svc_mesh`) — subset design

**Decision: reimplement a client subset** in plain C over mbedTLS, with a small
hand-written protobuf codec pinned field by field to `meshtastic/protobufs`
v2.7.26. The original plan was RadioLib + nanopb + generated protobufs; both
went: RadioLib left with the LILYGO driver update, and nanopb is not in the
Espressif registry and would have added a generator to the build. An app only
needs a messaging client, not a full node with MQTT/modules/admin. The reasoning
and every decision live in [PHASE6-MESHTASTIC.md](PHASE6-MESHTASTIC.md); status
lives in the ROADMAP.

**Layers** (all in `components/meshtastic` unless noted)

1. **PHY** — `mesh_phy` seam. `mesh_phy_board.c` sits on `board_lora_*()`, which
   drives the **SX1262 on V1 only**, through Semtech's SX126x driver
   (`usp_cpp_bus_driver`). V2 (LR2021) and AIR (LR1121) have no backend yet.
   `mesh_phy_fake.c` serves host tests and the simulator. Sync word `0x2B`,
   preamble 16, boosted RX on, TX at the PA ceiling (22 dBm). Duty cycle: 360 s
   of TX per rolling hour, enforced.
2. **Config** — `/store/mesh.cfg`, text. Region is fixed to **EU868**; the preset
   is a row of our own table (seven stock presets + SFNarrow). Default:
   **LongFast**, hop limit 3, position off. A full QR link may carry an explicit
   frequency.
3. **Packet + crypto** — 16-byte header, channel hash, AES-CTR with the expanded
   PSK for channels; **PKC** (X25519 + AES-CCM) for direct messages, which are
   never sent with a channel key.
4. **Decode** — `mesh_proto.c`: `Data`, `User`, `Position`, `Routing`,
   `DeviceMetrics`, `RouteDiscovery`. Text, NodeInfo, Position, Routing,
   Telemetry and Traceroute ports are handled; others are ignored.
5. **Router** — `(from, id)` seen-cache for deduplication. The device is fixed
   **CLIENT_MUTE**: it never relays, but it acknowledges `want_ack` packets
   addressed to it and answers NodeInfo and traceroute requests addressed to it.
6. **NodeDB + messages** — up to 1024 nodes and 300 messages in RAM,
   persisted to `/sdcard/Meshtastic/nodes.txt` and `messages.txt` by
   write-and-rename, pruned after 30 days on load.

**Service** (`svc_mesh`) — one task (12 KB stack, priority 3, below LVGL) owns
the radio lifecycle (gated on the Meshtastic radio switch and airplane mode), a
four-slot transmit queue, DM retries (3 attempts, 30 s ACK window), traceroute,
position and telemetry timers, and notifications through `os_notify`.

**App UI** (`app_meshtastic`, `.needs_sd`): conversations (all / channels /
direct), node list with search, sort and favourites, node detail, traceroute,
replies and reactions. Settings › Meshtastic holds identity, radio, alerts,
location, antenna, channels and QR sharing. Maps draws the node layer.

**Interop caveat:** we track the protocol version we build against (firmware
v2.7.26.54e0d8d); upstream drift is our maintenance cost, and with a
hand-written codec a new field is a reviewed edit, not a regenerate.

**Licensing:** using Meshtastic definitions/algorithms makes the OS a GPL-3.0 combined work —
already required by the GPL-3.0 LILYGO driver. See LICENSE.

---

## 10. Apps summary

| App | Targets | Core hardware | Notes |
|---|---|---|---|
| Launcher | both | display/touch | Home grid, status bar, notification center |
| Settings | both | NVS, PMIC, RTC | §7.1; hosts background + notification toggles, language, brightness |
| Compass | both | ICM20948 / QMC6310N+BHI260AP | tilt-compensated heading (accel+mag) |
| Camera | both | MIPI-CSI + HW JPEG | **low-res** preview on LVGL canvas, full-res **JPEG** capture to `/sdcard/captures`; video is backlog |
| Recorder | both **if mic** | ES8311 / ES8389 ADC (I2S) | record WAV mono to `/sdcard/recordings` + playback; runtime-gated on `board_has_mic()` (the mic may be on the keyboard accessory); keyboard **Record** key launches it |
| Maps | both | GPS + SD tiles | slippy-map from `/sdcard/maps`, own position + Remote ID overlay |
| Remote ID | both | C6 / C5 sniffer | §8, local LVGL UI |
| Meshtastic | all (radio on V1 only) | SX1262 (V1); LR2021 / LR1121 not driven | §9, messaging client |
| NFC | **AIR** | ST25R3916 (ST RFAL, I2C) | read/save/emulate ISO14443A/B + ISO15693; MIFARE. Flipper-style, scoped. Base+keyboard NFC (SPI) is backlog |
| Infrared | **AIR** | IR TX/RX (RMT, NEC) | learn/save/replay remote codes to `/sdcard/ir` |

Future: cellular (nRF9151) data/SMS app (AIR); and on base **+ keyboard accessory** (§2.1) —
sub-GHz (CC1101), 2.4 GHz (nRF24L01), and **NFC** (ST25R3916 over SPI).

---

## 11. Build & multi-target

- **ESP-IDF 5.5.5**; `idf.py set-target esp32p4` for both boards (same host MCU); the
  co-processor sub-projects target `esp32c6` (base) / `esp32c5` (AIR).
- **Driver dependency:** `lilygo_device_driver` pinned to **`2a039bd`** as a git submodule under
  `libraries/`, alongside `cpp_bus_driver`, `usp_cpp_bus_driver`,
  `stsw-st25rfal002_cpp_bus_driver` and `bhi2xy_sensorapi_cpp_bus_driver`. The remaining transitive
  deps (arduino/radiolib/icm20948) resolve from the component registry. Clone `--recursive`. This
  stack requires **ESP-IDF 5.5.x** (it does not compile on 6.0.2) — see §2.2.
- **Board selection** is driven off the LILYGO driver's Kconfig choice
  (`LILYGO_DEVICE_DRIVER_T_DISPLAY_P4` vs `_AIR`), pinned per target via
  `sdkconfig.defaults.t_display_p4` / `.t_display_p4_air` fed through `SDKCONFIG_DEFAULTS`.
- **App availability:** AIR-only apps (`app_nfc`, `app_ir`) are wrapped in a Kconfig
  `depends`/`if` on the AIR target, so they neither compile nor appear on the base board. Apps that
  are present on a target but hardware-conditional (e.g. `app_recorder` on mic presence) compile in
  and self-gate at runtime via `available()`.
- **Partitions:** two 6 MiB app slots, a dedicated **NVS** data partition, `otadata`, `phy_init`,
  and a 0x3D0000-byte LittleFS `storage` partition (§7.7). MicroSD data is untouched by an app
  reflash.
- **Co-processor firmware is ONE sub-project, `coproc/firmware`, built twice.** The chip is a
  build target — `idf.py set-target esp32c6` or `esp32c5` with the matching
  `sdkconfig.defaults.<chip>` — exactly as the P4 side already selects base or AIR. It is built and
  flashed independently of the P4.

  **This is a constraint, not an observation.** Two source trees for one sniffer would drift: a fix
  to the container extraction, the dedupe policy or the link framing would have to be made twice,
  and the second one would be made late or not at all. The parts that genuinely differ are narrow
  enough to be compile-time constants:

  | | C6 (base) | C5 (AIR) |
  |---|---|---|
  | Bands | 2.4 GHz | 2.4 + 5 GHz |
  | Wi-Fi widths observable | 20 / HT40 | up to 80/160 in 5 GHz |
  | Everything else — BLE scanning, ODID extraction, dedupe, `rid_link` | identical | identical |

  **The band list is data, and the scan loop iterates it.** A `#if` around the channel table is the
  whole difference; a `#if` inside the packet path would be the smell that the split was wrong.

  **The P4 must not assume which one it is talking to.** The band and chip are reported in
  `rid_link`'s STATUS message rather than compiled into the P4, because one P4 image runs on both
  boards and a UI that promises 5 GHz on a device that cannot hear it is lying about coverage.
- Suggested wrapper: a `build.sh <target>` that selects the right defaults and builds host + the
  matching co-processor image.

---

## 12. Testing

- **Host-testable (IDF `linux` target + Unity):** `rid_link` COBS+CRC framing (already has 2003
  round-trip checks upstream), Meshtastic header, crypto, PKC (RFC 7748 vectors), protobuf
  decode of payloads captured off the air (`test/host/test_mesh_*.c`), i18n catalog completeness (no missing keys per language).
- **On-hardware bring-up gates** are enumerated per phase in the ROADMAP.

---

## 13. Open questions / to verify on hardware

1. SDIO2→UART re-mux and baud on the LILYGO boards (proven on Waveshare; re-confirm here).
2. `SKY13453` antenna routing on the base board vs concurrent LoRa + C6 RX.
3. AIR GPS source API (onboard GNSS access path) and its driver.
4. Camera stack (`esp_video`) support for the specific sensor variant fitted.
5. ~~Meshtastic region/preset defaults and protocol version~~ — settled: EU868, LongFast default, firmware v2.7.26.54e0d8d.
6. **Microphone presence**: whether a physical mic is fitted on the base board, on the AIR, or
   only on the keyboard accessory (the *Record* key hints at the last) — probe the codec I2S-RX at
   boot; Recorder gates on `board_has_mic()`.
7. **Keyboard accessory detection**: reliable runtime probe of the TCA8418/XL9555 on I2C port 3
   (**boot-only** — hot-plug is out of scope by decision).
8. PPA-accelerated rotation path in `esp_lvgl_port` on this panel, and touch-transform correctness
   at 90°/270°.
9. **Brightness path per panel**: confirm whether the HI8561 AMOLED variant dims via a panel
   command (no PWM backlight) while the TFT uses the PWM pin, so `board_set_brightness()` covers
   both.
