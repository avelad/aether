# T-Display-P4 OS — Architecture

Design document for an application OS on the LILYGO T-Display-P4 family (ESP-IDF).
This is the source of truth for the system design; the delivery plan lives in
[ROADMAP.md](ROADMAP.md).

---

## 1. Goals and non-goals

**Goals**

- A small OS shell: a **launcher** (home), a **status bar**, a **notification center**, and a
  **Settings** app.
- A stable **app framework** so apps are self-contained and added/removed by target.
- **Per-app notifications**, configurable in Settings (enable/disable + sound/haptic/LED).
- **Two background radio services** — Meshtastic (LoRa) and Remote ID (C6/C5 sniffer) — that
  can run behind the UI, each with a **"run in background" toggle** in Settings.
- **Screen brightness**, device **info**, **language**, time and power settings.
- **Multi-target build**: one codebase compiles for T-Display-P4 and T-Display-P4-AIR, pulling
  in only the apps available for that hardware.
- **Multi-language UI (i18n)** with a runtime language switch.
- Apps: Compass, Camera, Maps (GPS + SD tiles + Remote ID overlay), Remote ID, Meshtastic, and
  — AIR only — NFC and Infrared.

**Non-goals (for now)**

- No web server / remote UI (Remote ID gets a *local* LVGL UI, unlike the `esp32-p4` origin).
- No OTA-over-link to the co-processor. The C6/C5 sniffer is flashed directly and independently.
- No full Meshtastic node (no MQTT / modules / admin). We implement a **client subset** — see §9.

---

## 2. Hardware targets

Both targets are **ESP32-P4** application hosts. All board specifics come from the GPL-3.0
[`lilygo_device_driver`](https://github.com/Xinyuan-LilyGO/lilygo_device_driver) (an ESP-IDF
component, C++11, ≥ IDF 5.5.3), which centralizes pin maps, power sequencing and chip access.
It exposes a Kconfig `choice "Select the device to build"` — we drive our target selection from
the same switch.

| Function | T-Display-P4 | T-Display-P4-AIR |
|---|---|---|
| Host MCU | ESP32-P4 (RISC-V dual, no radio) | ESP32-P4 |
| Display | HI8561 MIPI-DSI 540×1168 (2 lanes, RGB565/888), auto-detect AMOLED(HI8561 touch)/TFT(GT9895) | HI8561 MIPI-DSI 540×1168 |
| Backlight | PWM (GPIO51) | PWM (GPIO50) |
| Remote ID radio | **ESP32-C6** on SDIO2 (GPIO14–19), `kEsp32c6En`/`WakeUp` via XL9535 | **ESP32-C5** on SDIO2 (dual-band 2.4/5 GHz) |
| LoRa (Meshtastic) | **SX1262** (SPI1, `cs=24 busy=6`), RadioLib | **LR1121** (SPI1, `cs=7 busy=6`), RadioLib |
| GPS | **L76K** UART (tx=22 rx=23) + `kGpsWakeUp` | onboard **GNSS** |
| Compass / IMU | **ICM20948** (accel+gyro+AK09916 mag) | **QMC6310N** mag + **BHI260AP** |
| Camera | OV2710 / SC2336 / OV5645 (MIPI-CSI) | same |
| NFC | — | **ST25R3916** (I2C, INT via XL9535) — same chip family as Flipper Zero, ST RFAL driver |
| Infrared | — | IR **TX=28 / RX=29**, NEC decode |
| Cellular | — | nRF9151 (LTE-M/NB-IoT, UART) — *future app* |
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

---

## 3. Software stack

```
┌──────────────────────────────────────────────────────────────┐
│  Apps      launcher · settings · compass · camera · maps ·    │
│            remote-id · meshtastic · nfc(AIR) · ir(AIR)         │
├──────────────────────────────────────────────────────────────┤
│  OS core   app framework · lifecycle · event bus · notify ·   │
│            settings store · i18n · power/brightness · storage │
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

- **UI:** LVGL 9 via `esp_lvgl_port`, MIPI-DSI panel driver, PPA-accelerated blits, double
  buffer in PSRAM. Portrait 540×1168 (matches the phone-like form factor).
- **Board layer:** a thin `board/` component wraps the LILYGO driver singleton so the rest of
  the OS never hardcodes pins — it asks `board_*()` for the display handle, an I2C bus, the LoRa
  module, the GPS UART, etc. This is where the two targets diverge.
- **Services** are UI-independent FreeRTOS tasks that own a radio and a data store; apps are
  views onto them.

---

## 4. Component tree (ESP-IDF)

```
t-display-p4/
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
│   ├── os_i18n/                       string catalogs + runtime language switch
│   ├── os_notify/                     notification manager (badge/list/sound/haptic/LED)
│   ├── os_settings/                   settings store (NVS) + Settings data model
│   ├── os_power/                      PMIC, fuel gauge, sleep, backlight/brightness
│   ├── os_storage/                    SD mount + path helpers
│   ├── svc_rid/                       Remote ID service (ports aircraft_store + link_rx)
│   ├── svc_mesh/                      Meshtastic client service (§9)
│   ├── rid_link/                      vendored from esp32-p4 (COBS+CRC link protocol)
│   ├── opendroneid/                   vendored from esp32-p4 (ODID decode)
│   ├── meshtastic_proto/             nanopb-generated from official .proto (pinned)
│   ├── app_launcher/
│   ├── app_settings/
│   ├── app_compass/
│   ├── app_camera/
│   ├── app_maps/
│   ├── app_remoteid/
│   ├── app_mesh/
│   ├── app_nfc/                       AIR only (Kconfig-gated)
│   └── app_ir/                        AIR only (Kconfig-gated)
├── coproc/
│   ├── firmware-c6/                   ESP32-C6 sniffer (T-Display-P4) — ported from esp32-p4
│   └── firmware-c5/                   ESP32-C5 sniffer (T-Display-P4-AIR)
└── docs/
```

Vendored-from-`esp32-p4`: `rid_link`, `opendroneid`, `aircraft_store` logic, the C6 sniffer.
Dropped-from-`esp32-p4`: HTTP server, web SPA, MAVLink bridge, Ethernet, C6 OTA-over-link.

---

## 5. App framework

Every app is a component that registers one descriptor. Apps never own the screen lifecycle;
the launcher creates/destroys their root object and drives resume/pause.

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
    void  *ctx;
} os_app_t;

void os_app_register(const os_app_t *app);   // called from a constructor per app component
```

- The **registry** is populated at startup; the launcher lists only apps whose `targets` bit
  matches the compiled target. Apps unavailable on a target are also Kconfig-gated so they never
  compile in (NFC/IR link ST25R3916 / RMT which don't exist on the base board).
- **Lifecycle:** at most one foreground app. `on_pause` keeps the app's *service* running (if
  any) but frees heavy UI. `on_destroy` is called under memory pressure or on explicit close.
- **Event bus** (`os_core`): a lightweight publish/subscribe for cross-cutting events
  (new Meshtastic message, new aircraft, GPS fix, battery low, SD mounted). Apps and the
  notification manager subscribe; services publish.

### Services vs apps

A **service** owns a radio + a data store and runs whether or not its app is foreground:

- `svc_rid` — drives the C6/C5 link, feeds `aircraft_store`, emits `EVT_RID_NEW_AIRCRAFT`.
- `svc_mesh` — drives LoRa, maintains the mesh NodeDB + message log, emits `EVT_MESH_RX`.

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

- **Display:** brightness (0–100 → backlight PWM), auto-dim timeout, rotation.
- **Notifications:** per-app enable + sound/haptic/led; global Do Not Disturb.
- **Services:** `rid.background` (on/off), `mesh.background` (on/off); Meshtastic region/preset
  and channel PSK; Remote ID TTL and log-to-SD.
- **Language:** UI language (see 7.2).
- **Time:** RTC (PCF8563 / GNSS), timezone.
- **Info:** model + firmware version, battery % (BQ27220 / AXP517), SD free space, co-processor
  firmware version, chip temps.
- **Power:** sleep timeout, sleep level.

### 7.2 Internationalization (`os_i18n`)

- Each component registers a **catalog**: an array of `{key, translations[LANG_COUNT]}`.
  `os_tr(key)` returns the string for the active language; UI text is always looked up, never
  hardcoded.
- Initial languages (all Latin-script, cheap on glyphs): **ES, EN, FR, DE, IT, PT**. The
  `esp32-p4` web UI already shipped 5 languages, so the string corpus has precedent.
- Active language stored in NVS; switching re-issues an `EVT_LANG_CHANGED` and the shell rebuilds
  visible text.
- **Fonts:** one embedded LVGL font covering Latin-1 + extended is enough for the initial set.
  CJK/Cyrillic would require per-language fonts loaded from SD (large glyph atlases) — deferred.

### 7.3 Power (`os_power`)

Brightness via backlight PWM; battery % and health from the fuel gauge/PMIC; auto-dim and
light/deep sleep with wake on touch/button/GPS/co-processor. Background services keep the P4
awake when enabled; with both toggles off the device can reach deep sleep.

### 7.4 Storage (`os_storage`) — SD layout

```
/sdcard/
├── maps/{z}/{x}/{y}.jpg    slippy-map tiles (JPEG via HW decoder, or raw RGB565)
├── captures/               camera photos (JPEG)
├── mesh/                    message log + NodeDB cache
├── rid/rid_log.csv         Remote ID detections
├── nfc/                     saved NFC dumps            (AIR)
├── ir/                      saved IR code sets         (AIR)
└── config/                 optional settings backups
```

---

## 8. Remote ID service (`svc_rid`)

Direct reuse of the `esp32-p4` project with the network/web/MAVLink layers removed:

- **Co-processor firmware** (`coproc/firmware-c6`, and a C5 port for AIR) does the 2.4 GHz (and,
  on C5, 5 GHz) sniffing: Wi-Fi promiscuous (Beacon + NAN) and BLE ext-scan (legacy + Coded PHY),
  extracts the OpenDroneID *container* bytes and forwards them over `rid_link`.
- **P4 side** decodes once with `opendroneid` into `aircraft_store` (thread-safe table of
  aircraft with position tracks) — reused verbatim.
- **App UI** (`app_remoteid`): a live LVGL list/detail of detected aircraft with tech badge
  (BLE / BLE-LR / Wi-Fi-Beacon / Wi-Fi-NAN), RSSI, IDs and position; feeds the Maps overlay.
- New-aircraft events raise a notification (the old "alarm") through `os_notify`.

No OTA-over-link: the co-processor is flashed on its own; the P4 just reads/writes the link.

---

## 9. Meshtastic client service (`svc_mesh`) — subset design

**Decision: reimplement a client subset on RadioLib + nanopb + mbedTLS**, using the **official
protobufs** (pinned). Rationale: the LILYGO driver already ships RadioLib with a non-Arduino HAL
(`RadioLibHal`), so we avoid dragging the Arduino-coupled upstream firmware into an ESP-IDF OS,
and an app only needs a messaging client, not a full node with MQTT/modules/admin.

**Layers**

1. **PHY** — RadioLib on SX1262 (base) / LR1121 (AIR) via the driver's HAL. LoRa params from a
   region **preset** (e.g. LongFast on EU868/US915, selectable in Settings): frequency, BW, SF,
   CR, Meshtastic sync word `0x2b`, preamble.
2. **Packet** — parse the (unencrypted) header: `dest`, `sender`, `packetId`, `flags`
   (`hopLimit`, `wantAck`, `viaMQTT`), and the 1-byte **channel hash** that selects the key.
3. **Crypto** — AES-256/128-**CTR** via **mbedTLS**; nonce derived from `packetId` + `sender`;
   key derived from the channel name + PSK. Decrypt → payload.
4. **Decode** — nanopb decodes the payload `Data` submessage; we handle `TEXT_MESSAGE`,
   `NODEINFO` (`User`), `POSITION`, and basic `TELEMETRY`.
5. **Router** — dedup by `(sender, packetId)` in a seen-cache; **flood rebroadcast** when
   `hopLimit > 0` and the packet isn't ours; TX our own messages with a fresh `packetId`.
6. **NodeDB** — in-RAM node table (id, long/short name, position, SNR, lastHeard), persisted to
   `/sdcard/mesh/` and/or NVS.

**App UI** (`app_mesh`): channel message list + compose (LVGL on-screen keyboard), node list with
detail, and node positions surfaced to Maps. Incoming messages raise `os_notify`.

**Scope by version**

- **v1:** primary channel, PSK (default key), TX/RX text, node list + positions, message
  notification. Interop target: current Meshtastic **PSK channels**.
- **v2:** multiple channels; **PKC** direct messages (X25519 + AES-CCM, added upstream in 2.5.0)
  via mbedTLS; telemetry views.

**Interop caveat:** we track the protocol version we build against; upstream protocol drift is
our maintenance cost (the price of Option B). Because we pull the **official `.proto`**, schema
changes are a regenerate-and-review, not a rewrite.

**Licensing:** using Meshtastic definitions/algorithms makes the OS a GPL-3.0 combined work —
already required by the GPL-3.0 LILYGO driver. See LICENSE.

---

## 10. Apps summary

| App | Targets | Core hardware | Notes |
|---|---|---|---|
| Launcher | both | display/touch | Home grid, status bar, notification center |
| Settings | both | NVS, PMIC, RTC | §7.1; hosts background + notification toggles, language, brightness |
| Compass | both | ICM20948 / QMC6310N+BHI260AP | tilt-compensated heading (accel+mag) |
| Camera | both | MIPI-CSI + HW JPEG | preview on LVGL canvas, save JPEG to `/sdcard/captures` |
| Maps | both | GPS + SD tiles | slippy-map from `/sdcard/maps`, own position + Remote ID overlay |
| Remote ID | both | C6 / C5 sniffer | §8, local LVGL UI |
| Meshtastic | both | SX1262 / LR1121 | §9, messaging client |
| NFC | **AIR** | ST25R3916 (ST RFAL) | read/save/emulate ISO14443A/B + ISO15693; MIFARE. Flipper-style, scoped |
| Infrared | **AIR** | IR TX/RX (RMT, NEC) | learn/save/replay remote codes to `/sdcard/ir` |

Future (AIR): cellular (nRF9151) data/SMS app.

---

## 11. Build & multi-target

- `idf.py set-target esp32p4` for both boards (same host MCU).
- **Board selection** is driven off the LILYGO driver's Kconfig choice
  (`LILYGO_DEVICE_DRIVER_T_DISPLAY_P4` vs `_AIR`), pinned per target via
  `sdkconfig.defaults.t_display_p4` / `.t_display_p4_air` fed through `SDKCONFIG_DEFAULTS`.
- **App availability:** each AIR-only app component is wrapped in a Kconfig `depends`/`if` on the
  AIR target, so it neither compiles nor appears in the launcher on the base board.
- **Co-processor firmware** is a separate sub-project per target (`coproc/firmware-c6` for
  esp32c6, `coproc/firmware-c5` for esp32c5), built and flashed independently.
- Suggested wrapper: a `build.sh <target>` that selects the right defaults and builds host + the
  matching co-processor image.

---

## 12. Testing

- **Host-testable (IDF `linux` target + Unity):** `rid_link` COBS+CRC framing (already has 2003
  round-trip checks upstream), Meshtastic packet parse + AES-CTR against known vectors, nanopb
  decode of captured payloads, i18n catalog completeness (no missing keys per language).
- **On-hardware bring-up gates** are enumerated per phase in the ROADMAP.

---

## 13. Open questions / to verify on hardware

1. SDIO2→UART re-mux and baud on the LILYGO boards (proven on Waveshare; re-confirm here).
2. `SKY13453` antenna routing on the base board vs concurrent LoRa + C6 RX.
3. AIR GPS source API (onboard GNSS access path) and its driver.
4. Camera stack (`esp_video`) support for the specific sensor variant fitted.
5. Meshtastic region/preset defaults to ship, and the exact protocol version to target for v1.
6. Physical keyboard: the driver ships `t_display_p4_keyboard_config.h` — confirm whether a
   hardware keyboard accessory exists and whether Meshtastic compose should support it.
