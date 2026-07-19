# Phase 0 — board bring-up & multi-target scaffold

Status of the scaffold committed for [Phase 0](ROADMAP.md#phase-0). This is the buildable
skeleton the rest of Aether grows on.

## What's here

```
CMakeLists.txt                     project (target esp32p4)
partitions.csv                     16 MB: nvs (survives reflash) + factory app + spiffs
sdkconfig.defaults                 shared config (PSRAM, flash, C++, driver choices)
sdkconfig.defaults.t_display_p4        selects LILYGO_DEVICE_DRIVER_T_DISPLAY_P4
sdkconfig.defaults.t_display_p4_air    selects …_T_DISPLAY_P4_AIR
build.sh                           multi-target wrapper
main/                              app_main: NVS + board + display test pattern
components/board/                  HAL over lilygo_device_driver (C API, C++ impl)
```

The **board** component wraps the LILYGO driver singleton behind a plain-C API
(`board.h`). The two targets share the driver's core surface, so `board.cpp` is one file
with a couple of Kconfig-guarded differences (keyboard/panel/mic). The driver is pulled as a
**git dependency** (`components/board/idf_component.yml`); the component manager fetches it and
its own deps (`cpp_bus_driver`, …).

## Build

Needs an activated **ESP-IDF 6.0.2** environment:

```bash
. $IDF_PATH/export.sh          # or your EIM activation script
./build.sh t_display_p4        # base board  → build_t_display_p4/
./build.sh t_display_p4_air    # AIR board   → build_t_display_p4_air/
./build.sh t_display_p4 flash monitor
```

The first build downloads the LILYGO driver + `cpp_bus_driver` from git/registry.

> **Not yet built in this repo's dev box:** the local IDF toolchain install was incomplete
> (missing tool packages), so the scaffold has **not** been compiled here yet. Build it in your
> working IDF 6.0.2 shell with the commands above; expect to iterate on the first compile.

## What Phase 0 proves (revised gate)

- Both targets configure and **link**.
- `board_init()` brings up the panel/touch/buses/power via the driver and mounts the microSD.
- The panel shows a **colour-band test pattern** (drawn directly to the esp_lcd handle), and the
  serial log prints model, resolution, panel type, keyboard/mic presence and SD status.

Two items from the original Phase 0 gate moved to where their dependencies live:
- **LVGL "hello" + touch input** → **Phase 1** (they belong to `os_ui`; Phase 0 proves the panel
  with a direct draw instead).
- **C6 link heartbeat** → **Phase 3** (it needs the C6 sniffer firmware, which lands there).

## Known integration points / TODOs

- `board_display_panel()` returns the real `esp_lcd_panel_handle_t` via
  `HardwareMipi::device_handle()`. For LVGL in Phase 1, the DSI **panel-IO** handle is private in
  the driver's `HardwareMipi`; wiring `esp_lvgl_port`'s DSI path may need the driver to expose it
  (or a simpler LVGL flush mode using only the panel handle). To confirm on first integration.
- `board_set_brightness()` and `board_battery_percent()` are stubs — the exact
  `cpp_bus_driver` PWM / Hi8561 / BQ27220 / AXP517 calls are wired in Phase 1.
- `has_mic` is a best-effort proxy (codec-ready) pending a real mic-presence probe (open
  question §13.6); the AIR mic (ES8389) is Phase 6.
- The **C++ exceptions/RTTI** are enabled in `sdkconfig.defaults` defensively for the driver; trim
  if it builds without them.
