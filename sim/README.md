# Aether simulator

Runs the real UI on this machine, over SDL2 instead of the panel.

```bash
./sim/run.sh
```

`--smoke` is the regression net. It opens every app and scrolls each one hard,
clicks every control one at a time, walks into the Gallery and opens each image,
and runs an open/back navigation sequence:

```bash
./sim/build/aether_sim --smoke
```

`--frames N` renders N iterations and exits, for a quieter check:

```bash
./sim/build/aether_sim --frames 900
```

Drag the window to resize it; the aspect ratio is locked and the resolution
under test never changes. That takes a small dance: LVGL's SDL driver answers a
resize by calling `lv_display_set_resolution()`, which would quietly put the
simulator on a screen size that does not exist, so every frame the drag is
caught, converted back into zoom, and the resolution restored. Because zoom
scales both axes, the proportions cannot drift.

The starting zoom fits your monitor; `AETHER_SIM_ZOOM` overrides it.

Rotation is in Settings → Display. The simulator **resizes the display** rather
than rotating the framebuffer: the SDL driver renders into a texture created at
the original size, so rotating tore. Resizing is also the more faithful test,
since what the apps react to is the resolution.

---

## What this is and is not

**It proves layout and logic.** The apps, the shell, the keyboard, the fonts and
every one of the six language tables are the same code that ships.

**It proves nothing about performance, memory, or touch.** A laptop is orders of
magnitude faster than the P4 and has gigabytes where the board has a budget, so
a slow redraw looks instant here and an allocation that would fail simply does
not. And a mouse is not a thumb: it will make drag-to-select and long-press look
easier than they are. Those three stay hardware questions — see
[../docs/SIMULATOR.md](../docs/SIMULATOR.md).

## The one rule

`sdkconfig_lv.h` is **generated** from the device's `sdkconfig` by
`gen_lv_kconfig.py`, and is regenerated on every build. Never edit it, and never
replace it with a hand-written `lv_conf.h`: LVGL is configured here entirely
through Kconfig, so copying the switches verbatim is what stops the simulator
from quietly testing a different LVGL than the one that ships. The only
divergences are the few host-only lines at the bottom of the generated file.

## The microSD

`/sdcard` is redirected to `sim/sdcard/`, so Files, Gallery, Music and Notes work
on real files — drop things in from the Finder. Set `AETHER_SIM_SD` to point
somewhere else.

Two sample notes are checked in so Notes has something to open.

## What is faked, and how honestly

| | |
|---|---|
| microSD | `sim/sdcard/`, always "mounted" |
| GNSS | replays the same Madrid capture the NMEA parser is tested against, so Maps and GPS Info have a fix |
| RTC / clock | the host clock |
| Battery | a fixed, plausible 87 % |
| Accelerometer | flat on a table, so auto-rotate never fires |
| Camera | **absent** — the viewfinder stays blank rather than showing a fake photo |
| JPEG decode | **absent** — map tiles and JPEG photos will not draw |
| Audio, haptics | **silent** — including the timer's alert tone |
| Ethernet | **no network**, which usefully exercises the offline paths |

The absent ones are absent on purpose. A simulator that pretends to have
hardware is worse than one that admits it does not.

## Keeping it alive

Sources are globbed, so a new component is picked up without editing anything
here. Two things do need hand-editing when they change:

- `main_sim.c` mirrors `main/app_main.c` — a new app or service registered there
  needs adding here too.
- `os_ui_sim.c` mirrors the real `os_ui.c`'s theme and font setup. If that
  changes, this must follow or text will render differently than it ships.

## First run

The first-boot wizard appears, because NVS starts empty — same as a fresh
device. Click through it. `sim_nvs.txt` then persists your settings between
runs; delete it to see the wizard again.
