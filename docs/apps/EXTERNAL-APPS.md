# External apps

An external app lives on the microSD, not in the firmware. It is a small ELF
that Aether loads into PSRAM when its tile is opened and unloads when it
closes. Its tile sits on Home with the built-in apps, with the icon, name and
colour its manifest gives. There is no limit to how many a card holds: the
registry grows with them and Home pages through every one.

`components/os_appload` is the loader and the shell side; `sdk/` is what an app
is built against; `tools/apps/` builds one; `test/apps/probe` is the test app.

## 1. On the card

```
/sdcard/apps/<id>/
    manifest.json   what the app is (§2)
    app.elf         the code (§4)
    icon.png        optional: its mark, white on transparency, up to 96 px
```

The directory's name is the app's id and must match the manifest's. Aether
reads every `manifest.json` under `/sdcard/apps` at boot, after the built-in
apps register, and sorts the card's apps by id. A directory is skipped, with a
log line saying why, when its manifest does not parse, its id is not the
directory's name, it has no `app.elf`, or its id belongs to a built-in app.
Every card app needs the card (`needs_sd`): its tile dims while the card is out.

The icon is decoded once at boot (at most 64 KB encoded, 96 × 96 px) into
ARGB8888 and drawn tinted like a built-in symbol, on Home, in the notification
shade and in the status chip (`os_glyph`). Without it, or if it does not decode,
the tile shows the microSD symbol.

## 2. The manifest

```json
{
  "id": "walkie",
  "version": "1.4.0",
  "api": "1.0",
  "name": {"en": "Walkie", "es": "Walkie"},
  "description": {"en": "Talk to PMR446 radios."},
  "color": "#8957e5",
  "requires": ["lr2021", "mic"]
}
```

| Key | Required | Meaning |
|---|---|---|
| `id` | yes | Lower-case letters, digits, `_` and `-`; under 32 bytes |
| `api` | yes | `"major.minor"` of the app API it was built against (§3) |
| `name` | yes | A string, or an object of `en`/`es`/`fr`/`de`/`it`/`pt`; English is required and stands in for a missing language. Under 32 bytes each |
| `description` | no | The same shape, under 160 bytes each |
| `version` | no | The app's own version, shown by the store |
| `color` | no | Tile colour, `"#rrggbb"` |
| `requires` | no | Capabilities, all needed (§5); at most 8 |

Unknown keys are skipped, so a newer manifest still reads. The reader is
`appload_manifest.c` (no allocation, UTF-8 from `\u` escapes, surrogate pairs
included); `test/host/test_appload_manifest.c` checks it against hand-written
expectations.

## 3. The API

An app sees `sdk/include/aether/app.h` and the firmware's own headers, and may
import only the names in `sdk/api_symbols.csv`. That table is the contract:

- **`name`**: the symbol an app calls.
- **`since`**: the API version that added it.
- **`impl`**: when set, the os_appload wrapper the name resolves to (§6).

`tools/apps/gen-api-table.py` turns it into the loader's sorted symbol table at
build time and refuses a table that is out of order, repeats a name, or names a
`since` newer than `AETHER_API_MAJOR.MINOR`.

The API is **1.0**, 277 names: LVGL, the C library subset an app needs,
FreeRTOS tasks, queues and delays, NVS, `os_notify_post`, the wake lock, the
board queries behind §5 and the compiler's arithmetic helpers. A minor version
adds names; a major one may remove or change them.

An app whose `api` is newer than the firmware's is not loaded: its screen says
which API it needs and which this Aether has. An app that imports a name the
table does not have is refused at load, and the screen names the symbol.

## 4. Building an app

```bash
python3 tools/apps/build-app.py build_t_display_p4 out/app.elf src/main.c [-D NAME=VALUE]
```

`build_t_display_p4` is a configured P4 build: its `compile_commands.json`
gives the compiler, flags and include paths, so the app sees the headers the
firmware was built with. The result is a position-independent ELF:

- the entry point is `aether_app_entry`;
- it links with no start files and no libraries;
- `.comment`, `.dynamic` and the RISC-V attributes are stripped.

Before stripping, every undefined name is checked against the table. A name
outside the API fails the build there, which is earlier and clearer than the
refusal on the device.

An app is a descriptor and the macro that exports it:

```c
#include "aether/app.h"

static void on_create(lv_obj_t *root) { /* build the UI under root */ }

static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
};
AETHER_APP(APP)
```

`on_destroy`, `on_resume`, `on_back` and `on_home` are optional and mean what
they mean for a built-in app (APP-PATTERN.md).

## 5. Capabilities

`requires` names hardware; an app whose requirement is absent is not on Home,
the way a keyboard app is not on Home without the keyboard. A name this
firmware does not know hides the app too, rather than letting it open on
hardware nobody checked. `gps` and `internet` also set the tile's `needs_gps`
and `needs_internet`, so it dims instead of vanishing while they are off.

| Capability | Present when |
|---|---|
| `audio` | always |
| `fft` | the LR2021's on-chip FFT is available |
| `gps` | the board has a GNSS receiver |
| `haptic` | the board has a vibration motor |
| `internet` | always (the tile dims without a connection) |
| `keyboard` | the keyboard accessory is attached |
| `lora` | any LoRa radio was identified |
| `lr2021` | the LoRa radio is an LR2021 |
| `mic` | the board has a microphone |
| `nrf24` | the accessory's nRF24 is available |
| `subghz` | a sub-GHz radio is available (CC1101 or LR2021) |
| `walkie` | the walkie engine can run on this board |

## 6. Loading, and what an app leaves behind

Opening a card app loads `app.elf` with Espressif's `elf_loader` (2.1.0),
streamed from the card. The loader resolves each import through the table.

**Code in PSRAM, without lifting its protection.** The PSRAM heap is
read/write and never executable: the PMP protects it. The rest of the
external-RAM address window is not covered by a locked PMP entry, which in
machine mode means read, write and execute. So `.text` is allocated as whole
64 KB MMU pages from the PSRAM heap and mapped a second time, with
`esp_mmu_map`, above the protected range. The code is relocated and run
through that alias; data stays in the ordinary, non-executable heap.
`appload_exec.c` wraps `elf_loader`'s allocator with the linker's `--wrap`, so
the vendored component is not edited.

**Resources are tracked.** The names an app would use to create something that
outlives its screen resolve to wrappers that record it (`appload_track.c`):

- heap blocks;
- tasks and queues;
- LVGL timers and pending `lv_async_call`s;
- objects created on the top and system layers;
- open files and NVS handles;
- wake locks.

When the app closes, after its `on_destroy` and after its screen is cleared,
whatever it did not release is released, in an order that stops its tasks
first, and logged. One app runs at a time, so up to 16 tasks, 32 queues,
32 timers, 16 files, 8 NVS handles and 16 layer objects are tracked for it; a
log line names anything past those counts.

**Not isolated.** An app runs in the same address space and privilege as the
firmware. Tracking cleans up after an app that forgets; it does not contain one
that misbehaves. Safe mode (§7) is the answer to one that crashes.

## 7. Safe mode

Before loading, Aether writes the app's id to NVS (`appload/opening`) and
clears it once the app has run for 5 s. If the next boot finds the mark and the
reset was a panic or a watchdog, the app is **paused**:

- the id goes on the paused list (`appload/paused`, any length);
- a notification says so;
- its tile opens a screen that explains it, with **Open anyway**.

A power-off while opening leaves the mark but not a crash reason, and pauses
nothing.

## 8. In the simulator

The simulator loads the same source as a host shared object, `app.so`.
`build-app.py` builds one when given `sim/build` instead of a P4 build. It
compiles with the simulator's flags and force-includes a header generated from
the table's `impl` column, so `malloc`, `lv_timer_create` and the rest reach
the same tracking wrappers. The simulator exports its symbols, and the host's
dynamic linker resolves the app against them.

Each open loads a fresh copy, as the device does. FreeRTOS tasks are threads
on the host and cannot be stopped from outside, so the simulator counts an
app's tasks but leaves them running, and keeps the copy's code mapped. The
simulator has no queues.

`test/host/run_appload_ui.py` builds four apps from `test/apps/probe` into a
scratch card:

- **probe** leaks one of everything it can;
- **missing** imports a name outside the API;
- **newer** asks for API 1.9;
- **crasher** is the target of the safe-mode pass, which starts with
  `AETHER_SIM_RESET_REASON=panic` and the opening mark left for it.

It then checks, on both panels and in both orientations:

- registration, icon, name and language;
- that the probe's leaked timer and top-layer object are gone after it closes;
- each refusal screen;
- the paused screen and Open anyway.

## 9. Measured (V1)

| What | Result |
|---|---|
| Load of the 2.8 KB probe from the card | 4–12 ms; code at `0x4a000000`, the alias |
| Refusals | Missing symbol (`esp_flash_erase_chip`) and newer API, each with its screen |
| Probe's leaks on close | 1 task, 1 timer, 1 top-layer object, 1 file and a 4096-byte block, all released |
| After repeated opens | Timer and task counts back to the baseline |
| Crash while opening | A store to address 0: the board restarted, the app came back paused, and its screen offered Open anyway |
