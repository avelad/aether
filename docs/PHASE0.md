# Phase 0 — board bring-up & multi-target scaffold

Status of the scaffold committed for [Phase 0](ROADMAP.md#phase-0).

## What's here

```
CMakeLists.txt                     project (target esp32p4)
partitions.csv                     16 MB: nvs (survives reflash) + factory app + spiffs
sdkconfig.defaults                 shared config (PSRAM HEX, L2 cache, C++, FATFS UTF-8, driver)
sdkconfig.defaults.t_display_p4        selects LILYGO_DEVICE_DRIVER_T_DISPLAY_P4
sdkconfig.defaults.t_display_p4_air    selects …_T_DISPLAY_P4_AIR
build.sh                           multi-target wrapper
main/                              app_main: NVS + board + display test pattern
main/idf_component.yml             pins lilygo_device_driver v2.1.0
components/board/                  HAL over lilygo_device_driver (C API, C++ impl)
```

## Build

```bash
. ~/.espressif/tools/activate_idf_v5.5.4.sh   # activate ESP-IDF 5.5.4 (EIM), or `. $IDF_PATH/export.sh`
./build.sh t_display_p4              # base board  → build_t_display_p4/
./build.sh t_display_p4_air          # AIR board   → build_t_display_p4_air/
./build.sh t_display_p4 flash monitor
```

## Build target: ESP-IDF 5.5.4 — ✅ base target builds clean

`./build.sh t_display_p4` produces `build_t_display_p4/aether.bin` (~698 KB, 89% of the app
partition free) with **no errors or warnings** on ESP-IDF 5.5.4. Not yet flashed to hardware
(no board attached here) — the on-device gate (test pattern + serial info) is the next step.

**AIR target is not buildable on v2.1.0.** It configures, but v2.1.0's manifest only wires the bus
drivers for `T_DISPLAY_P4` (none for `_AIR`), so `t_display_p4_air_config.h` fails on a missing
`cpp_bus_driver_library.h`; and the AIR driver code needs `stsw-st25rfal002` (ST25R3916) + ES8389,
which aren't public. AIR support effectively lands with LILYGO's `main`/`usp_*` publication —
tracked under **Phase 8** (deferred to the end). Our `board.cpp` AIR path is written and will
compile once the driver supports it.

The scaffold was **built here** to nail the toolchain down. What we learned:

1. **Aether's own code is fine.** CMake + Kconfig configure cleanly and `board.cpp` / `app_main.c`
   compile with no errors or warnings.
2. **Dependency pin.** The driver `main` branch depends on `usp_cpp_bus_driver` (and the example on
   `stsw-st25rfal002_cpp_bus_driver`), which are **not public** (404). Pinned to the last public
   release **v2.1.0** (uses the public `cpp_bus_driver`).
3. **ESP-IDF version.** The public driver stack (`cpp_bus_driver` v2.1.0 and its `master` v2.2.0)
   **does not compile on ESP-IDF 6.0.2** — the `esp_lcd` MIPI-DSI DPI config was redesigned
   (`lcd_color_rgb_pixel_format_t` / the `pixel_format` field are gone), and `i2s`/`ledc` changed.
   The 6.0 port lives in the unpublished `usp_cpp_bus_driver`. So **Aether builds on ESP-IDF 5.5.4**
   (the driver's supported line, `idf: ">=5.5.4"`). Aether and the `esp32-p4` co-processor firmware
   (6.0.2) are separate builds, so their IDF versions need not match.

Revisit 6.0.2 once LILYGO publishes `usp_cpp_bus_driver`.

## What Phase 0 proves (revised gate)

- Both targets configure and Aether's code compiles.
- Once on a supported IDF: `board_init()` brings up panel/touch/buses/power and mounts the microSD;
  the panel shows a **colour-band test pattern** (drawn to the esp_lcd handle); the serial log
  prints model/resolution/panel/keyboard/mic/SD.

Moved from the original Phase 0 gate: **LVGL "hello" + touch → Phase 1** (they belong to `os_ui`;
Phase 0 uses a direct draw), **C6 link heartbeat → Phase 3** (needs the C6 sniffer firmware).

## Known integration points / TODOs

- **LVGL (Phase 1):** adopt the LILYGO `common_lvgl` pattern — partial-render buffer, flush via
  `screen->SendColorStreamCoordinate`, flush-ready via `esp_lcd_dpi_panel_register_event_callbacks`
  on `bus().screen_mipi_bus->device_handle()`. No `esp_lvgl_port` (ARCHITECTURE §2.2).
- `board_set_brightness()` / `board_battery_percent()` are stubs — brightness is HI8561 PWM
  backlight vs RM69A10 `SetBrightness()`; battery from BQ27220/AXP517. Wired in Phase 1.
- Panel type (HI8561/RM69A10) and a real mic-presence probe: Phase 1.
- **NFC / AIR** are blocked on the unpublished `stsw-st25rfal002` component.
