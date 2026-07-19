# T-Display-P4 OS — Roadmap

Phased delivery plan. Each phase has a concrete deliverable and an **acceptance gate** —
something observable on hardware or in a host test before moving on. Design lives in
[ARCHITECTURE.md](ARCHITECTURE.md).

Legend: 🟢 low risk · 🟡 medium · 🟠 high (large scope) · ⚙️ needs hardware.

---

## Phase 0 — Board bring-up & multi-target skeleton  ⚙️ 🟡

Stand up the project on the base T-Display-P4 and prove the two-target build works.

- ESP-IDF project scaffold: `main/`, `board/` wrapper over `lilygo_device_driver`,
  `sdkconfig.defaults[.t_display_p4|.t_display_p4_air]`, `partitions.csv`.
- Bring up: display (MIPI-DSI) + LVGL + touch, backlight PWM, SD mount, power/PMIC + fuel gauge,
  I2C bus scan.
- Multi-target selection wired to the driver's Kconfig choice; both targets **link** (AIR may be
  bring-up-incomplete but must compile).
- Verify the C6↔P4 SDIO2→UART re-mux carries a heartbeat (proves the `rid_link` transport).

**Gate:** LVGL "hello" renders on the panel with working touch; SD reads/writes a file; battery %
prints; both targets build; C6 heartbeat received over the link.

---

## Phase 1 — OS shell  🟡

The app framework and everything non-app-specific.

- `os_core`: app registry + lifecycle + event bus + service supervisor.
- `os_ui`: LVGL theme, status bar (time/battery/badges), launcher grid, notification center.
- `os_notify`, `os_settings` (NVS model), `os_i18n` (ES/EN + catalog plumbing), `os_power`,
  `os_storage`.
- Settings app: brightness, language, notifications (framework, even if few apps yet), device
  info, time, service background toggles (wired but services land later).

**Gate:** launcher shows registered apps for the target; opening/closing apps respects
lifecycle; changing brightness and language works live; a test notification appears in the center
with badge + optional buzz; settings persist across reboot.

---

## Phase 2 — First apps: Compass + Camera  🟢

Validate the framework with two self-contained apps.

- **Compass:** read magnetometer + accel, tilt-compensated heading, calibration flow.
- **Camera:** MIPI-CSI preview on an LVGL canvas; capture JPEG (HW encoder) to
  `/sdcard/captures`; basic gallery thumbnail.

**Gate:** compass tracks north and survives a figure-8 calibration; camera shows a live preview
and a saved photo opens from SD.

---

## Phase 3 — Remote ID  ⚙️ 🟡

Port the `esp32-p4` detector, replace web/MAVLink with a local LVGL UI.

- Vendored `rid_link`, `opendroneid`, `aircraft_store`.
- `coproc/firmware-c6` sniffer (ported) flashed to the C6; `svc_rid` on the P4.
- `app_remoteid`: live aircraft list + detail with tech badge, RSSI, IDs, position.
- New-aircraft → `os_notify`; background toggle honored via the supervisor.

**Gate:** a real Remote ID transmitter (OpenDroneID app / `transmitter-linux`) appears in the
list per technology; notification fires; disabling the background toggle powers the C6 down when
the app is closed.

---

## Phase 4 — Maps  ⚙️ 🟡

- GPS driver (L76K UART on base) → own position; NMEA parse, fix status.
- Slippy-map renderer from `/sdcard/maps/{z}/{x}/{y}` (JPEG via HW decoder), pan/zoom, tile cache.
- Overlays: own position/heading + Remote ID aircraft from `aircraft_store`.

**Gate:** map pans/zooms smoothly over SD tiles; own GPS marker tracks; a detected aircraft shows
at its reported position.

---

## Phase 5 — Meshtastic (subset)  🟠

See ARCHITECTURE §9. Build bottom-up with host tests before hardware.

- `meshtastic_proto` (nanopb from official `.proto`, pinned).
- `svc_mesh`: RadioLib PHY (SX1262) → header parse → AES-CTR (mbedTLS) → nanopb decode → flood
  router → NodeDB.
- **v1:** primary PSK channel, TX/RX text, node list + positions (Maps overlay), message
  notifications. `app_mesh` UI with on-screen keyboard.

**Gate (host):** parse + decrypt + decode known-good captured packets; round-trip a text message
through the encode path. **Gate (hardware):** exchange text with a stock Meshtastic node on the
same PSK channel; nodes and positions populate; message raises a notification.

- **v2 (later):** multi-channel, PKC DMs (X25519 + AES-CCM), telemetry views.

---

## Phase 6 — AIR target: NFC + Infrared  ⚙️ 🟠

Bring up the second board and its exclusive apps.

- Complete AIR bring-up in `board/` (LR1121, GNSS, QMC6310N/BHI260AP, ES8389, AXP517).
- **C5 sniffer** (`coproc/firmware-c5`) for Remote ID on AIR (dual-band).
- **NFC** (`app_nfc`, ST25R3916 via ST RFAL): read UID/dump ISO14443A/B + ISO15693, save to
  `/sdcard/nfc`, emulate saved cards. Scope v1 to read/save/emulate; MIFARE key attacks later.
- **Infrared** (`app_ir`, RMT + NEC): learn a code, save to `/sdcard/ir`, replay.

**Gate:** all cross-target apps run on AIR; C5 sniffer detects Remote ID; NFC reads and re-emits a
card UID; IR learns and replays a remote button.

---

## Cross-phase / continuous

- Host unit tests kept green (`rid_link`, mesh crypto/parse, i18n completeness).
- Each app ships its i18n catalog with all initial languages.
- Power budget tracked as services are added (RAM in PSRAM, task priorities, sleep behavior).

## Deferred / backlog

- Meshtastic PKC DMs, multi-channel, telemetry (Phase 5 v2).
- Cellular app (nRF9151) on AIR.
- MIFARE Classic key cracking / magic-card cloning on NFC.
- CJK/Cyrillic languages (per-language SD fonts).
- Ethernet-based features on the base board.
