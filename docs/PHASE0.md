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
. $IDF_PATH/export.sh                # activate ESP-IDF (see IDF-version note below)
./build.sh t_display_p4              # base board  → build_t_display_p4/
./build.sh t_display_p4_air          # AIR board   → build_t_display_p4_air/
./build.sh t_display_p4 flash monitor
```

## ⚠️ Build status & the ESP-IDF version blocker

The scaffold was **actually built here** (ESP-IDF 6.0.2 EIM toolchain). Findings, in order:

1. **Aether's own code is fine.** CMake + Kconfig configure cleanly and `board.cpp` / `app_main.c`
   compile with no errors or warnings on 6.0.2.
2. **Dependency resolution needed a pin.** The driver `main` branch depends on `usp_cpp_bus_driver`
   (and the example on `stsw-st25rfal002_cpp_bus_driver`), which are **not public** (404). Pinned to
   the last public release **v2.1.0** (uses the public `cpp_bus_driver`).
3. **The real blocker — the public driver stack targets ESP-IDF 5.5.x, not 6.0.2.**
   `cpp_bus_driver` v2.1.0 (and its `master`, v2.2.0) fail to compile on 6.0.2: the `esp_lcd`
   MIPI-DSI DPI config was redesigned (`lcd_color_rgb_pixel_format_t` / the `pixel_format` field are
   gone), and `i2s`/`ledc` APIs changed. These are third-party sources, not ours, and the 6.0 port
   lives in the unpublished `usp_cpp_bus_driver`.

**Recommended resolution:** build Aether on **ESP-IDF 5.5.4** (what LILYGO's public driver + example
support: `idf: ">=5.5.4"`). Aether and the `esp32-p4` co-processor firmware (6.0.2) are separate
builds, so their IDF versions need not match. This is pending confirmation — the rest of the docs
still say 6.0.2 and will be flipped once the version is settled.

Alternatives: wait for LILYGO to publish `usp_cpp_bus_driver` (unblocks 6.0.2), or patch
`cpp_bus_driver`'s `esp_lcd`/`i2s`/`ledc` sources for 6.0.2 ourselves (fragile, ongoing).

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
