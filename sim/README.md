# Aether simulator

Runs the real UI on this machine, over SDL2 instead of the panel.

```bash
./sim/run.sh
```

`--smoke` is the regression net. It runs the whole sweep **twice, portrait and
landscape**: opens every app, scrolls each one hard, walks into every subsection
it can reach and scrolls those too, then clicks every control one at a time,
walks into the Gallery and opens each image, and runs an open/back navigation
sequence.

It also checks that scrolling **works**, not just that dragging does not crash:
any container with content past its bottom edge must actually be able to reach
it. That is how the alarm editor was found unreachable below the day circles in
landscape.

```bash
./sim/build/aether_sim --smoke
```

`--test-os-list` checks the opt-in virtual list with 5,000 synthetic rows. It
jumps to distant indices, verifies that the corresponding row is present while
the number of mounted children stays bounded, and checks that replacing the
data set resets the scroll position. `test/ui/run.sh` runs it automatically.

```bash
./sim/build/aether_sim --test-os-list
```

`--test-calculator` drives the calculator's real button callbacks in portrait and
landscape. It checks consecutive digits, decimals, backspace, sign, result
continuation, implicit multiplication and scientific exponents. It also checks
that the simulator uses the device's 26 px body font and matching fallback chains.
This assertion-based check runs in `test/ui/run.sh`, independently of pixel goldens.
The matching 26 px body font changes older pixel references; review the new
frames before accepting new goldens rather than loosening comparison thresholds.

```sh
cd sim
SDL_VIDEODRIVER=dummy ./build/aether_sim --test-calculator
```

`--check-slider-ends` checks each visible slider after `--shot` navigation at
minimum and maximum, both released and pressed. It checks the renderer's actual
knob rectangle against the parent bounds and neighbouring controls, and fails
if no slider was reached.
It scrolls sliders into view before measuring them. Use `--landscape` and
`--panel` to cover rotation and both displays. Run in isolated NVS to avoid
changing saved settings.

```sh
./sim/build/aether_sim --shot settings /tmp/slider.bmp --settings Display --check-slider-ends
```

`--audit-fonts` opens every app in all six languages and asks each label's font for every
character it draws, following the fallback chain exactly as the renderer does. A missing
glyph here is an empty box on the screen there — the bug that shipped three times before
this existed. It must print `0 bad`:

```bash
./sim/build/aether_sim --audit-fonts
```

It only sees text actually on screen during the sweep, so a string behind a condition the
simulator cannot reach still needs the rule applied by hand — see
[../docs/APP-PATTERN.md](../docs/APP-PATTERN.md).

For heap bugs, build with AddressSanitizer — it found a use-after-free in the notification
banner that had been corrupting the heap quietly for months:

```bash
cmake -S sim -B sim/build-asan -DCMAKE_C_FLAGS="-fsanitize=address -g -O1" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address"
```

`--frames N` renders N iterations and exits, for a quieter check:

```bash
./sim/build/aether_sim --frames 900
```

The window renders **1:1 with your physical pixels** — 540×1168 LVGL pixels in
540×1168 backing pixels — so nothing is filtered and small text looks exactly as
sharp as it will on the panel.

That works because the window asks for `SDL_WINDOW_ALLOW_HIGHDPI`: on a Retina
display a 270×584-*point* window has a 540×1168-*pixel* drawable. It also lands
at roughly the physical size of the real screen, which is a better way to judge
a touch target than a magnified window.

LVGL's own SDL driver is not used for this: it hardcodes its window flags and
cannot be asked for HiDPI, which is why the window used to be zoomed — and a
zoomed window is a rescaled, soft one. `os_ui_sim.c` creates the window,
renderer, texture and input itself.

On a display with no backing scale the 1:1 window would not fit, and the
simulator falls back to a scaled one — with nearest-neighbour filtering, so it
looks honestly blocky, and it says so on startup.

Rotation is in Settings → Display. The simulator resizes the display rather than
rotating the framebuffer: what the apps react to is the resolution, and rotating
the framebuffer is a display-port concern only the board can exercise.

## Tipping the fake accelerometer

The arrow keys tip an imaginary device, so the Level app can be driven without a
board. A fixed "flat on a table" reading makes a level show a permanent 0° —
correct-looking, and proof of nothing.

| Key | Effect |
|---|---|
| `↑` / `↓` | stand it up / lay it down, 5° a step (0° = face up, 90° = upright) |
| `←` / `→` | roll it about the screen normal, 1° a step |
| `0` | back to flat |

Stand it upright to reach the Level's surface view; roll one step off zero to
watch the green drop out. The angles become a gravity vector in `board_sim.c`,
and the earth's field (Madrid, the device's +X at 40° magnetic) is turned by the
same attitude, so both reach the apps through `board_read_motion()` and
`svc_motion` — the path they take on the device. There is no simulated gyro:
the fusion runs on gravity alone, which is a mode it supports anyway. A tilted
compass still reading 40° is tilt compensation checked on the host.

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

**Updates needs firmware images to list.** It reads `/sdcard/update` and the
card root, and none is checked in -- five megabytes per image is not a fixture
worth versioning. A random blob will not do any more: files are identified by
their ESP image header, and one without it is not listed at all. Use real
builds:

    mkdir -p sim/sdcard/update && cp dist/sd/*.bin sim/sdcard/update/

The simulator runs as a V1 carrying a C6 (sim/update_stub.c), so the V1 system
and the C6 image are installable and the V2/AIR/C5 ones show as not compatible.
Without any the screen draws its empty state, which is the other half worth
looking at.

## What is faked, and how honestly

| | |
|---|---|
| microSD | `sim/sdcard/`, always "mounted" |
| GNSS | replays the same Madrid capture the NMEA parser is tested against, so Maps and GPS Info have a fix |
| RTC / clock | the host clock |
| Battery | a fixed, plausible 87 % |
| Accelerometer | **driven from the arrow keys** — see above |
| RTC alarm | compared against the host clock and latched, as the PCF8563 does |
| Internal store | `/store` → `sim/store/`, a directory standing in for the LittleFS partition |
| Co-processor | `sim/coproc_stub.c` — connects, reports a version and a slot, and walks a transfer to 100 %. The states are real; the transport is not, and the two faults this link actually had were sizes and alignment, which only a board can show |
| Camera | **absent** — the viewfinder stays blank rather than showing a fake photo |
| JPEG decode | **software (TJPGD)** — real tiles and photos draw, just slower than the P4's hardware unit |
| Audio, haptics | **silent** — including the timer's and alarms' alert tone |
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

Remote ID assertions: `--test-remoteid` checks compact counters, empty-state
copy, the radio gate, stable aircraft rows and detail navigation in both orientations.
Run from `sim/`, or set `AETHER_REMOTEID_TEST_FEED` to the absolute path of
`test/ui/feeds/two.txt`. Use an isolated working directory/NVS for automated runs.

Maps assertions: `--test-maps` checks 1024 visible/selectable nodes, coincident
markers, stable controls, whole-row layers, GNSS actions and a single no-fix
notice, stale-node policy and exact
camera/zoom/selection return in both orientations. It **replaces the node file**,
so an explicit isolated `AETHER_SIM_SD` and completed-setup NVS are required.
`test/ui/run.sh` creates this sandbox automatically. Use `--panel tft` and
`--panel amoled` to cover both displays. `--test-remoteid` additionally exercises
both aircraft return routes from Maps.

Lock assertions: `--test-lock` exercises real pointer PIN entry, wrong-PIN
feedback, optional physical entry, Home/Record interception, live arrival and
body updates, stable/stale notification identity, shade/banner privacy, three
cards and rotation with a partial PIN. It checks both orientations, with and
without `AETHER_KEYBOARD`, and the existing NFC accessory gate. Run once for
each panel (`--panel tft` / `--panel amoled`) in an isolated working directory
with completed-setup NVS and an empty radio feed. Preference values are restored;
test notifications and the selected foreground app are temporary fixtures.
`--shot lock --lock-pin` uses the fixture PIN `123456` and restores the stored
PIN afterwards. Isolated NVS is still recommended for screenshots and tests.

Settings assertions: `--test-settings` checks stacked sections, one/two columns,
96px rows, retained controls on live rotation, GNSS summary updates and real
pointer navigation into all 19 detail screens in both orientations.
`test/ui/run.sh` runs it for TFT and AMOLED with isolated NVS and storage.

### Compact home regression

```sh
cmake --build sim/build -j8
python3 test/host/run_launcher.py --shots /tmp/aether-home-shots
```

Runs the real LVGL launcher in isolated NVS/SD on TFT and AMOLED, six languages
and all four angles. Checks full label bounds, 4/8 columns and three landscape
rows, pointer opening/reordering, hidden NFC IDs, accessory orientation, gates,
background/reset, forced overflow swipe and held-touch cancellation on rotation.
`--sim sim/build-asan/aether_sim` runs the same scenarios under AddressSanitizer.

`--test-meshtastic` checks swipe-to-delete with real pointer input in All and
Direct, preserves channel conversations, and reloads the saved history. Run
with an isolated working directory (NVS and internal store) and an isolated
`AETHER_SIM_SD`, with `setup/done=1` in the test NVS file.
