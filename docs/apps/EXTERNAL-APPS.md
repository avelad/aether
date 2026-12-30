# External apps

An external app lives on the microSD, not in the firmware. It is a small ELF
that Aether loads into PSRAM when its tile is opened and unloads when it
closes. Its tile sits on Home with the built-in apps, with the icon, name and
colour its manifest gives. There is no limit to how many a card holds: the
registry grows with them and Home pages through every one.

`components/os_appload` is the loader and the shell side; `components/aeapp`
reads and verifies a package; `sdk/` is what an app is built against;
`tools/apps/` builds, packs and signs one; `apps/` holds the first-party apps,
released apart from Aether (§3.3); `test/apps/probe` is the test app.

## 1. On the card

An app is installed as one signed file, its package (§3):

```
/sdcard/apps/<id>.aeapp
```

or, while it is being written, as a directory of the same files, unsigned:

```
/sdcard/apps/<id>/
    manifest.json   what the app is (§2)
    app.elf         the code (§5)
    icon.png        optional: its mark, white on transparency, up to 96 px
```

and what an app keeps — saves, settings, anything it makes — goes in a
directory of its own, apart from its code (§11):

```
/sdcard/appdata/<id>/
```

The file's or directory's name is the app's id and must match the manifest's.
Aether reads every package's and directory's manifest under `/sdcard/apps` at
boot, after the built-in apps register, and sorts the card's apps by id. When
both forms of one id are there, the package is the one registered. An entry is
skipped, with a log line saying why, when its manifest does not parse, its id is
not its name, it has no `app.elf`, or its id belongs to a built-in app.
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
  "api": "2.0",
  "name": {"en": "Walkie", "es": "Walkie"},
  "description": {"en": "Talk to PMR446 radios."},
  "color": "#8957e5",
  "category": "radio",
  "requires": ["lr2021", "mic"]
}
```

| Key | Required | Meaning |
|---|---|---|
| `id` | yes | Lower-case letters, digits, `_` and `-`; under 32 bytes |
| `api` | yes | `"major.minor"` of the app API it is built for: the oldest that has every name it imports (§4, [API versions](../sdk/versions.md)) |
| `name` | yes | A string, or an object of `en`/`es`/`fr`/`de`/`it`/`pt`; English is required and stands in for a missing language. Under 32 bytes each |
| `description` | no | The same shape, under 160 bytes each |
| `version` | no | The app's own version, shown by the store |
| `color` | no | Tile colour, `"#rrggbb"` |
| `category` | no | The store's shelf: one id from `sdk/categories.txt` (`games`, `utilities`, `radio`, `nfc`, `infrared`, `media`). The list grows by adding ids and never renames one; `pack` refuses an id not in it, and a store that does not know an id shows it as it is |
| `requires` | no | Capabilities, all needed (§6); at most 8 |
| `uses` | no | Capabilities the app does more with but opens without (§6); at most 8 |

Unknown keys are skipped, so a newer manifest still reads. The reader is
`appload_manifest.c` (no allocation, UTF-8 from `\u` escapes, surrogate pairs
included); `test/host/test_appload_manifest.c` checks it against hand-written
expectations.

## 3. Packages and signing

### 3.1 The format

A `.aeapp` is the app's files in one, signed. All integers are little-endian.

| Part | Bytes | Content |
|---|---|---|
| Header | 16 | `"AEAPP"` `0x1A`, u16 format (1), u32 entry count, u32 0 |
| Entry, × count | 6 + name + size | u16 name length, the name, u32 size, the file's bytes |
| Trailer | 104 | `"AESIG"` `0x1A`, u16 1, the publisher's Ed25519 public key (32), the signature (64) |

Names are 1–64 bytes of `[a-z0-9._-]`, do not start with `.` and are unique.
A package holds `manifest.json` and `app.elf` (`app.so` in the simulator, §9),
and `icon.png` when the app has one. The signature is Ed25519 (RFC 8032) over
the 12 bytes `AEAPP-SIG-v1` followed by the SHA-512 of every byte before the
trailer, so a signature cannot be lifted onto another kind of file and the
device hashes the package in one streaming pass.

`components/aeapp` reads it: it checks the layout against the file's size
before trusting any length, finds an entry by name and reads it, or gives its
offset for a reader that streams it (the ELF loader and the icon decoder read
in place). Ed25519 and SHA-512 are the ones the Meshtastic stack already
carries (`libraries/meshtastic-crypto`), so the check adds no crypto code.
`test/host/test_aeapp.c` runs the RFC 8032 vectors through them and opens good,
tampered, foreign-key and six malformed packages; `test/host/test_aeapp.py`
checks the Python signer against the same vectors and against OpenSSL.

### 3.2 What is checked, and when

The signature is checked each time the app is opened, before its code is
loaded, so a card edited after boot is caught. The key in the trailer must be
one of `components/os_appload/trusted_keys.txt`, built into the firmware
(`tools/apps/gen-keys.py`); a fork adds its own there
([In a fork](../sdk/publish.md#in-a-fork)). Each failure has its own screen:

| Package | Screen says |
|---|---|
| Key not trusted | It isn't signed by a publisher this Aether trusts. |
| Signature does not match | The copy on the card was changed after it was signed. Install it again. |
| Layout or read error | The copy on the card is damaged or incomplete. Install it again. |

A development directory is not signed and is not checked. Signing says who
made a package and that it is the one they made; it does not stop someone who
can write the card from running their own code there, and it does not isolate
an app (§7).

### 3.3 Building, signing and releasing

```bash
python3 tools/apps/aeapp.py keygen release.key      # once; prints the public key
python3 tools/apps/aeapp.py pack <app_dir> <id>.aeapp --key release.key
python3 tools/apps/aeapp.py verify <id>.aeapp --trust <public key hex>
python3 tools/apps/aeapp.py list <id>.aeapp
```

`pack` takes `manifest.json`, `app.elf` (or `app.so`) and `icon.png` from the
directory; with no `--key`, the secret comes from `AETHER_APP_KEY` (64 hex
digits). `keygen` writes the secret with mode 0600 and refuses to overwrite.

The first-party apps live in `apps/<id>/` (`apps/README.md`) and are released
apart from Aether: `release-please-apps-config.json` gives each its own
version, changelog and tag (`app-<id>-v<version>`), and the system's
release-please skips `apps/`. `.github/workflows/apps.yml` builds every app
against the SDK of the same commit (`tools/apps/build-all-apps.py`), signs it
with the `AETHER_APP_KEY` secret, held in the `release` environment so that
signing waits for a reviewer's approval ([RELEASES §4](../RELEASES.md)), and attaches each package to its release. CI
builds and packs them, and `test/apps/probe`, on every pull request, with a
throwaway key. The first-party key's public half is in `trusted_keys.txt`,
so every Aether firmware opens the apps of `apps/`
([RELEASES.md §4](../RELEASES.md)).

### 3.4 Installing

A package is installed by putting it in `/apps` on the card, under any name:
the loader reads the card again when the file service or the Store changes
`apps/`, so Home shows it without a restart.

- **The Store app**, on the device over the network: the same catalogue as the
  web page, each package checked for length, SHA-256 and signature before it
  replaces anything ([STORE.md](STORE.md)).

Three ways do it over USB, all through the file service
([FILE-SERVICE.md](../FILE-SERVICE.md)):

- **The web page**, Apps tab: the catalogue of released apps (on GitHub Pages,
  the newest release of each; locally, `npm run web` and the packages in
  `dist/apps/`), shelved by `category`, or a package from a file. It verifies
  the signature in the browser, says when the key is not one the firmware
  trusts or the device lacks a capability, and checks the SHA-256 of a
  catalogue download before writing it.
- **`tools/filesvc/filesvc.py install <id>.aeapp`**.
- Copying the file to the card in a computer.

Whichever way it arrives, the device checks the signature on every open.

## 4. The API

An app sees `sdk/include/aether/app.h` and the firmware's own headers, and may
import only the names in `sdk/api_symbols.csv`. That table is the contract:

- **`name`**: the symbol an app calls.
- **`since`**: the API version that added it.
- **`impl`**: when set, the os_appload wrapper the name resolves to (§7).

`tools/apps/gen-api-table.py` turns it into the loader's sorted symbol table at
build time and refuses a table that is out of order, repeats a name, or names a
`since` newer than `AETHER_API_MAJOR.MINOR`.

The API is **2.0**, 538 names: LVGL, the C library subset an app needs,
FreeRTOS tasks, queues and delays, its data files (§11), NVS under its own id,
`os_notify_post`, the wake lock, the board queries behind §6, receiving with
the radios, text entry, the position, points on Maps, the clock, a text from
the internet, sockets, TLS and ping (§14), and the compiler's arithmetic
helpers. 1.1 added
`os_appdata_write`, `_read`, `_remove` and `_path`,
`lv_obj_set_gesture_bubble` (a board an app swipes on must keep the shade's
gesture) and `aether_display_48`. 1.2 added `os_rf.h`:
`os_rf_count`, `_info`, `_open`, `_tune`, `_read`, `_stats` and `_close`,
packets and wM-Bus frames from the sub-GHz radios ([RADIO.md](../RADIO.md)).
1.3 added `os_rf_iq_at`, the co-processor's timed I/Q bursts. 1.4 added
`os_input.h`: `os_input_bind`, `_bind_multiline`, `_bind_number`,
`_set_autocap`, `_focus` and `_hide`, with `lv_textarea_set_one_line`,
`_set_max_length` and `_set_placeholder_text`, so an app's field takes text
from the touch keyboard and the accessory ([Field](../components/field.md)). 1.5
added LoRa receive to `os_rf.h`, with no new name (RADIO §7), and
`os_location.h` (`os_location_start`, `_stop`, `_get`), `os_map.h`
(`os_map_put`, `_open`, `_opened`, §12) and `os_time.h` (`os_time_now`,
`_is_set`, `_stamp`). 1.6 added `os_rf_wifi_on` and `os_rf_wifi_off` for the
radio that IQ and the Wi-Fi share (RADIO §5), and
`lv_obj_get_scroll_y`, so an app can pin a heading over a list. 1.7 added
`os_http.h` (`os_http_get`, `_result`, `_stop`, §13) and `os_fm.h`
(`os_fm_play`, `_scan`, `_stop`, `_status`, `_found`, `_levels`: broadcast FM on
the LR2021, [FM.md](FM.md)), and I/Q from the LR2021 with no new name
(RADIO §5). A minor version adds names; a major one may remove or change them. The rules, and the CI check
that holds the table to them, are in [API versions](../sdk/versions.md).

An app opens when its major is the firmware's and its minor is no newer, both
in its manifest and in its descriptor's `api`. Otherwise its screen says which
API it is for and which this Aether has: that it needs a newer Aether, or, for
an older major, that it was built for an older one and its new version is in
the Store. An app that imports a name the
table does not have is refused at load, and the screen names the symbol.

## 5. Building an app

```bash
python3 aether-sdk-2.0/build-app.py aether-sdk-2.0 out/app.elf src/main.c [-D NAME=VALUE] [--lib NAME] [--api 2.0]
```

The author's guide is the [SDK](../sdk/README.md); this section is what the
build does.

The SDK, `aether-sdk-<api>.tar.gz`, is attached to every Aether release. It
holds `sdk/headers.txt`'s headers and everything they include, the compiler
flags and include order (`sdk.json`), the API table, the libraries (`lib/`) and
the tools. It needs the
ESP-IDF RISC-V toolchain on `PATH` (`riscv32-esp-elf-gcc`, as ESP-IDF 5.5.5
installs it), not ESP-IDF itself. `tools/apps/make-sdk.py <build_dir> <out>`
makes it from a P4 build. In the repository, `build-app.py` takes the build
directory itself (`build_t_display_p4`) in place of the SDK; both give the
same bytes, which was checked on the probe.

The result is a position-independent ELF:

- the entry point is `aether_app_entry`;
- it links with no start files and no libraries;
- `.comment`, `.dynamic` and the RISC-V attributes are stripped.

Before stripping, every undefined name is checked against the table. A name
outside the API fails the build there, which is earlier and clearer than the
refusal on the device. So does a name whose `since` is newer than `--api`,
the manifest's `api`, which the build passes to `AETHER_API` as
`AETHER_APP_API_MAJOR`/`MINOR`; an `--api` of another major than the SDK's,
or a newer minor, is refused. An SDK finds its own table beside `sdk.json`,
wherever it is unpacked.

**Libraries** are source, in `sdk/lib/<name>/`, and `--lib <name>` compiles one
into the app; an app of the repository lists them in `libs.txt`. What can be
written over the API goes there and not in the firmware: it takes no flash from
who does not use it, it is fixed by releasing the app, and its interface does not
bind the API's version. `mqtt` is the one there is.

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
they mean for a built-in app ([Built-in apps](../BUILT-IN-APPS.md)).

## 6. Capabilities

`requires` names hardware; an app whose requirement is absent is not on Home,
the way a keyboard app is not on Home without the keyboard. A name this
firmware does not know hides the app too, rather than letting it open on
hardware nobody checked. `gps` sets the tile's `needs_gps`, and
`internet`, `lan` and `server` its `needs_internet`, so it dims instead of vanishing while they are off.

`uses` names what an app does more with and opens without: nothing is hidden or
dimmed, and a name this firmware does not know is ignored. `gps` there sets
`wants_gps`. Either list lets the app call `os_location_start()`, which refuses
an app that names `gps` in neither, and `os_http_get()` does the same with
`internet`. `internet`, `lan` and `server` decide what sockets may do (§14).
The Store and the web page show both lists before an app is
installed, so what an app reaches is known beforehand; as with everything an
app does (§7), what holds it to its manifest is the review, not a sandbox.

The shell reads them too (`os_appload_requires()`): Settings › Antennas lists,
beside the built-in apps, every installed app that requires `lr2021`, `walkie`,
`fft` or `fm`, or `lora`, `radio`, `wmbus` or `pulses` on a board whose LoRa chip is the
LR2021, because those use the antenna it switches.

| Capability | Present when |
|---|---|
| `audio` | always |
| `fft` | the LR2021's on-chip FFT is available |
| `fm` | the board has an LR2021 (`os_fm.h`) |
| `gps` | the board has a GNSS receiver |
| `haptic` | the board has a vibration motor |
| `internet` | always (the tile dims without a connection) |
| `iq` | `os_rf.h` has the co-processor's IQ bursts (V1's C6) |
| `keyboard` | the keyboard accessory is attached |
| `lan` | always (the tile dims without a connection) |
| `lora` | any LoRa radio was identified |
| `lr2021` | the LoRa radio is an LR2021 |
| `mic` | the board has a microphone |
| `nrf24` | the accessory's nRF24 is available |
| `pulses` | a radio gives level runs (`os_rf.h` PULSES: the LR2021, V1's SX1262, the keyboard's CC1101) |
| `radio` | `os_rf.h` has a packet radio to open (the LoRa chip, or the keyboard's CC1101) |
| `server` | always (the tile dims without a connection) |
| `subghz` | always: every board has a sub-GHz radio (the CC1101, the LR2021 or V1's SX1262) |
| `walkie` | the walkie engine can run on this board |
| `wmbus` | a radio gives wireless M-Bus frames (`os_rf.h` FRAME: the LR2021's modem, the firmware's decoder on the SX1262 and CC1101) |

## 7. Loading, and what an app leaves behind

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
- wake locks;
- an open `os_rf.h` session;
- the hold on the position (`os_location.h`);
- the FM radio (`os_fm.h`);
- a download in progress (`os_http.h`, §13);
- sockets, encrypted connections and a ping (§14);
- HTTP requests and WebSockets (`os_request.h`, `os_ws.h`, §15);
- connections, servers and the network tools (`os_conn.h`, `os_server.h`,
  `os_lan.h`, §16).

A field bound with `os_input.h` needs no wrapper: os_input drops a binding
when its textarea is deleted, and closes the keyboard if that field was being
edited. Clearing the app's screen deletes its fields, so nothing of the app is
left bound when its code is unloaded.

**NVS is the app's id only.** `nvs_open` from an app opens the namespace
named exactly as its id and refuses every other, so an app cannot read or
overwrite the firmware's (`wifi`, `appload`, a service's). An id longer than
NVS's 15 characters has no namespace; its data goes on the card (§11).

When the app closes, after its `on_destroy` and after its screen is cleared,
whatever it did not release is released, in an order that stops its tasks
first, and logged. One app runs at a time, so up to 16 tasks, 32 queues,
32 timers, 16 files, 8 NVS handles and 16 layer objects are tracked for it; a
log line names anything past those counts.

**Not isolated.** An app runs in the same address space and privilege as the
firmware. Tracking cleans up after an app that forgets; it does not contain one
that misbehaves. Safe mode (§8) is the answer to one that crashes.

## 8. Safe mode

Before loading, Aether writes the app's id to NVS (`appload/opening`) and
clears it once the app has run for 5 s. If the next boot finds the mark and the
reset was a panic or a watchdog, the app is **paused**:

- the id goes on the paused list (`appload/paused`, any length);
- a notification says so;
- its tile opens a screen that explains it, with **Open anyway**.

A power-off while opening leaves the mark but not a crash reason, and pauses
nothing.

## 9. In the simulator

The simulator loads the same source as a host shared object, `app.so`.
`build-app.py` builds one when given `sim/build` instead of an SDK. It
compiles with the simulator's flags and force-includes a header generated from
the table's `impl` column, so `malloc`, `lv_timer_create` and the rest reach
the same tracking wrappers. The simulator exports its symbols, and the host's
dynamic linker resolves the app against them.

Each open loads a fresh copy, as the device does. FreeRTOS tasks are threads
on the host and cannot be stopped from outside, so the simulator counts an
app's tasks but leaves them running, and keeps the copy's code mapped. The
simulator has no queues.

The simulator trusts, besides `trusted_keys.txt`, the keys in
`AETHER_SIM_APP_KEYS` (hex, comma-separated), so a test can sign packages with
a key of its own.

`test/host/run_appload_ui.py` builds directories from `test/apps/probe`
and the published apps in `apps/`, each for its manifest's API, into a
scratch card:

- **probe** leaks one of everything it can, writes and reads its data file,
  tries a name outside its directory, opens its own NVS namespace and the
  firmware's, and binds a name field it leaves bound when it closes;
- **missing** imports a name outside the API;
- **newer** asks for API 2.9;
- **older** is built for API 1.9, an older major;
- **crasher** is the target of the safe-mode pass, which starts with
  `AETHER_SIM_RESET_REASON=panic` and the opening mark left for it;
- **2048**, the published game, built from its own sources and strings;
- **cheatsheets**, as published;
- **walkie**, with settings an older Walkie left in NVS;
- **wmbus**, on the simulated LR2021 and its meters;
- **lorawan**, on the simulated LR2021 and its LoRaWAN frames;
- **aprs**, on the simulated LR2021 and its LoRa-APRS packets; `--aprs` runs
  its steps alone;
- **sky**, with the clock the test sets and invented satellites' orbits;
  `--sky` runs its steps alone;
- **fm**, on a made-up FM band; `--fm` runs its steps alone;
- **points** (`test/apps/points`, never published), which uses the position,
  puts points on Maps and listens to LoRa; `--points` runs its steps alone;
- **fetch** (`test/apps/fetch`, never published), which downloads texts, and
  **nofetch**, the same code with a manifest that does not name `internet`;
  `--fetch` runs their steps alone;
- **sockets** (`test/apps/sockets`, never published), a server, a question over
  TLS and a ping, and **nosockets**, the same code with a manifest that names no
  network; `--net` runs their steps alone;

and three packages of the probe:

- **signed**, by a key it trusts through `AETHER_SIM_APP_KEYS`;
- **tampered**, one byte of its code changed after signing;
- **stranger**, signed by a key it does not trust.

The script is also the internet of the run: `AETHER_SIM_HTTP_REWRITE` sends
every `https://` request to a server of its own, so no test touches the
network.

It then checks, on both panels and in both orientations:

- registration, icon, name and language;
- that the probe's leaked timer and top-layer object are gone after it closes;
- that the probe's name field opens the keyboard with capitals, takes text
  from touch and the accessory, which the app reads back, and that closing
  the app with the field focused closes the keyboard and leaves it bound to
  nothing, and a new field types when the app opens again;
- that the signed package opens, with the icon from inside it, and its leaks
  are released;
- each refusal screen, the two signature ones included;
- the paused screen and Open anyway;
- that the probe's data lands in its own directory with no side files, that
  the escaping name and the firmware's NVS namespace are refused, and that
  each app's directory is its own;
- the Store's uninstall: no box for an app without data, the box unticked by
  default, ticked removes the package and its data, unticked keeps the data,
  and a development directory goes with a file copied in beside the app;
- that Walkie's NVS settings reach its data file byte for byte and leave NVS;
- that swipes on 2048's board move the tiles and never open the shade, that
  Undo restores the previous board, and that the game is on the card and
  resumes when it opens again;
- that wM-Bus holds the LoRa chip while it listens, lists the simulated
  meters with their states, opens one to its readings, and lets the chip go
  and leaves no timer when it closes;
- that LoRaWAN holds the LoRa chip while it listens, lists the simulated
  devices with their networks, tells a doubtful frame from the rest, changes
  to the devices' channels when asked and keeps that choice;
- that APRS lists the simulated stations and repeaters, opens one on Maps and
  comes back, says when the card is gone and saves again once it is back, and
  after a restart still has its stations until they are deleted;
- that Sky says when the clock is not set and asks for a position, takes one
  typed in, shows the eclipse of 12 August 2026 from A Coruña at the US Naval
  Observatory's times, gets the position from the satellites, and keeps it
  and the list's filter;
- that FM radio finds the seven stations of its band with their names, holds the
  LoRa chip only while it sounds, keeps a favourite and the last search, and says
  when the band is empty or the radio does not answer;
- that Points opens with the location off and says so, gets the position once
  it is on, and leaves no hold on the receiver when it closes without stopping
  it; that its points are drawn on Maps with their row in Layers, the card's
  text and its button back to the app; that 512 points draw, text that is not
  UTF-8 is drawn as `?`, hiding the layer and an empty `os_map_put` take it off;
  and that after a restart the layer is there with the app never opened;
- that Fetch is told of no network, 403, 503 and a text one byte too long,
  gets the others whole, is refused `http://` and a second request at once,
  and that one it leaves downloading when it stops or closes neither reaches
  it later nor stops the next; and that Nofetch is refused;
- that Sockets answers a connection from outside while the status bar and a
  notification say so, that *Stop accepting* ends it, that it reads a page over
  TLS, that closing it with tasks waiting in a read, a connect, an accept, a
  name and a handshake takes well under a second and frees everything, and that
  Nosockets is refused.

## 10. Measured (V1)

| What | Result |
|---|---|
| Load of the 2.8 KB probe from the card | 4–12 ms; code at `0x4a000000`, the alias |
| Refusals | Missing symbol (`esp_flash_erase_chip`) and newer API, each with its screen |
| Probe's leaks on close | 1 task, 1 timer, 1 top-layer object, 1 file and a 4096-byte block, all released |
| After repeated opens | Timer and task counts back to the baseline |
| Crash while opening | A store to address 0: the board restarted, the app came back paused, and its screen offered Open anyway |
| Walkie (47.5 KB ELF, 49.5 KB package) | Loaded in 78–82 ms; receives on the LR2021 with Meshtastic paused; three opens and closes left the internal heap unchanged and nothing to release |
| `os_map_put()`, on the V1 with the LR2021 and the one with the SX1262 | 512 points in 88 and 96 ms, on the LVGL task |
| An app's layer after a restart, app not opened | In Layers with its 5 points and their age; the point's card and its button back to the app |
| Signed package (3.8 KB) | Loaded in 4 ms after its signature check; the tampered and the untrusted package each refused with its screen |
| Closing with tasks waiting in a read, a connect, a name and a TLS handshake, half the times with a server open too | 0.19 s typically and 0.70 s at most in 89 closes; the heap's integrity check passes and the free internal heap returns to where it was |
| Opening a TLS connection, seven public servers | 0.4–1.4 s, 2.2 s for one; a P-384 signature is 0.28 s of it to check, and the hardware does not help with that curve |
| What a TLS connection holds | about 0.5 KB of internal RAM and 32 KB of PSRAM; 2.7 KB of its task's stack, with ECDSA and with RSA of 4096 bits |
| An HTTPS request (`os_request.h`) over Wi-Fi | 0.9–1.1 s the first time; 0.02 s on a kept connection; 0.08 s for `http://` |
| 2 MB over HTTPS, over Wi-Fi | typically 1.1–1.6 s to memory, 1.8–2.2 s to the card; 3.2 s sent from the card |
| Six HTTPS requests to six servers at once | 4.6 s, with 44 KB of internal RAM free at the lowest |
| A WebSocket over TLS, two public echo servers | open in 1.7–1.9 s; a text back in 0.05–0.17 s and 20,000 bytes in 0.24–0.38 s, both unchanged |
| The task that serves them | 3.0 KB of its 5 KB stack used, with TLS and a file on the card |
| Closing with two requests and a WebSocket left open, at seven moments | 0.12–0.76 s in 21 closes; the heap's integrity check passes and the free internal heap returns to where it was |
| A request to an app's server, over Wi-Fi | 27 ms on a kept connection and 28 ms on a new one, medians; under 0.2 s at most |
| 140 requests from seven clients at once | all answered, in 1.2 s; 48 KB of internal RAM free at the lowest |
| 2 MB from an app's server | 0.3–1.2 MB/s from memory, 0.3–0.7 MB/s from the card; 0.2–1.1 MB/s received to the card |
| The name `aether-XXXX.local`, from macOS | 7–13 ms for the IPv4 address; 5.0 s for a program that asks for IPv6 too |
| MQTT, broker on the local network | connected and subscribed in 0.1 s; a message back in 18–24 ms with any QoS; 200 of 1000 bytes with QoS 1 in 0.5–0.6 s |
| MQTT, a public broker | connected and subscribed in 0.2–4.3 s, 3.8–5.2 s over TLS; a message back in 0.05–1.2 s |
| The network tools, one home network | 9 or 10 devices in 17 s, their services in 14 s, a route of 9 hops in 2.5 s; 1024 silent ports in 13–14 s |
| The task that serves it all | 2.8 KB of its 5 KB stack used at most, by servers, MQTT over TLS and the tools |

## 11. An app's data

`os_appdata.h` gives an app its own directory on the card,
`/sdcard/appdata/<id>/`. The loader supplies the id of the app that is
running, so the functions reach that directory and no other, and they fail
when no card app runs.

| Call | What it does |
|---|---|
| `os_appdata_write(name, data, len)` | Replaces a whole file, atomically |
| `os_appdata_read(name, out, max)` | Reads a whole file; its length, or -1 |
| `os_appdata_remove(name)` | Deletes a file and its side files |
| `os_appdata_path(name, out, cap)` | The full path, directory created, for `fopen` |

**Names** are 1 to 63 characters of `[a-z0-9._-]`, with at most one `/` for a
subdirectory; never a leading `.`, `..`, or a `.tmp` or `.bak` ending. Lower
case only, because FAT folds case.

**The replace survives a cut** (`components/os_storage/os_save.c`, the same the
system uses). FatFs's `f_rename` refuses an existing
target (`FR_EXIST`), so writing a `.tmp` and renaming it over the file does
not work on the card. The write moves the old file aside instead:

1. write `<name>.tmp`, flush, `fsync`, close;
2. if `<name>` exists: remove `<name>.bak`, rename `<name>` to `<name>.bak`;
3. rename `<name>.tmp` to `<name>`;
4. remove `<name>.bak`.

A read takes `<name>`, or `<name>.bak` when `<name>` is missing — the state a
cut between steps 2 and 3 leaves. A cut anywhere else leaves `<name>` whole,
old or new. `test/host/test_os_save.c` and `test_appdata.c` check each state, set
up by hand, with POSIX `rename` and with one that refuses an existing target as
FatFs does; the plain `.tmp`-and-rename write fails the second.

**Each call is card I/O on the calling task.** Write on a change that matters
(a game ends, the app closes), not on every frame.

**Data outlives the code.** Replacing a package keeps the directory, so an
update finds its files (a version byte in them is the app's way to change
format). The Store's uninstall offers to delete the data too, unchecked by
default, and Settings → Storage counts the directory under App data. The web
page's Apps tab removes only the app (its package, or its development
directory); Files shows `appdata/` like any other directory.

## 12. An app's points on Maps

`os_map_put()` writes the app's layer to `/sdcard/appdata/<id>/.map` and Maps
reads the layers of every installed app when it opens (`os_map_layers.h`), so
nothing is held in memory between the two and a restart changes nothing. The
name starts with a dot, which `os_appdata.h` refuses, so an app cannot write it
by hand.

- **The file** starts with `"AEMP"` and a version. The reader
  (`appload_mapfile.c`) checks every length and coordinate and leaves the layer
  out if one is wrong; text is cleaned to valid UTF-8 on the way in, so bytes
  from the air cannot reach the font code.
  `test/host/test_appload_mapfile.c` runs it on hand-laid files, every
  truncation of one and text with broken sequences.
- **The layer goes** with the app's data when that is deleted, and off the map
  while the app is not on the card.
- **Opening Maps closes the app.** `os_map_open()` returns first and the
  firmware switches on the next LVGL pass: the app's code is unloaded, so it
  cannot be on the stack. Back in Maps opens the app again, and so does the
  card's button, which leaves the point's id for `os_map_opened()`.
- **Drawing.** From zoom 9 a point is its symbol with its name; one that would
  cover another symbol is a dot, and below that zoom all are. The point the
  card is about is always whole and on top.

## 13. A text from the internet

`os_http_get()` (`appload_http.c`, over `os_fetch_text()`) downloads one text
of up to 256 KB into PSRAM, and the app asks for the result from a timer.

- **The task is the firmware's**, 8 KB of stack for the TLS handshake, below
  LVGL's priority, and exists only while there is something to download. An app
  task deleted in the middle of a TLS session would leak its socket and memory,
  so none is ever inside one.
- **Closing the app drops the request.** The app is told nothing more, and the
  worker, which holds nothing of the app's, throws the text away: at its next
  look between reads of 2 KB, or when a silent server's 20 s timeout ends. One
  worker means the next request waits for that, and two TLS sessions never
  share the internal heap.
- **`https://` only**, checked against the certificate bundle; a redirect to
  `http://` is refused by `esp_http_client`. The app gives no headers and gets
  no cookies: the server sees `aether/1.0`, the URL and the board's address.
- **Whole or nothing.** An answer shorter than the server announced is
  `OS_HTTP_E_NO_ANSWER`, one longer than the app allowed `OS_HTTP_E_TOO_BIG`.
  There is no hash: `os_fetch_file()` is for files known beforehand.
- **The status is the app's to obey.** Nothing here retries or limits how often
  an app asks; the rules for a public source are in
  [Internet](../sdk/internet.md), and the log names the app, the URL and the
  status of every request that ends.

`test/host/test_os_fetch.c` runs the download against a hand-written server
(statuses, exact fit, cut short, redirects, cancel), and
`test/host/test_appload_http.c` the request's life on real threads, under the
address and thread sanitizers. Not yet run on a board.

## 14. Sockets, TLS and ping

An app uses the C library's sockets. The names in the table resolve to wrappers
(`appload_net.c`) over lwIP, so that three things hold that a bare lwIP does not
give: the manifest is checked, the LVGL task never waits, and an app can close
while its tasks are in the middle of a call.

- **A call never waits inside lwIP.** ESP-IDF's lwIP is not protected against a
  task deleted while it is in a call: the stack keeps pointers into the dead
  task's stack. Every app socket is non-blocking underneath, and the wrapper
  waits in slices of 100 ms, looking between them at whether the app is
  closing. `SO_RCVTIMEO`, `SO_SNDTIMEO`, `O_NONBLOCK` and `FIONBIO` are the
  wrapper's to honour.
- **Closing.** `on_destroy` runs, then every call starts to fail with
  `ECONNABORTED`; the loader waits until no task of the app is inside one, and
  only then deletes the tasks and closes the sockets. A task that has not left in
  3 s is suspended instead of deleted, and the log says so.
- **Names** are looked up in a task of the firmware's, up to four at once,
  because lwIP's lookup cannot be interrupted. An app that closes leaves the
  answer to that task, which throws it away.
- **The manifest** (§6). `internet` covers public addresses; `lan` private,
  link-local, multicast and broadcast ones and binding a UDP port; `server`
  `listen()`. The address decides, after the name is looked up, for `connect()`
  and for each `sendto()`. This is a declaration the firmware holds the app to,
  not isolation (§7): what the person reads in the Store is what the calls do.
- **While an app listens** (`appload_serving.c`), the status bar has an amber
  icon, and a notification gives the address, how many are connected and
  *Stop accepting*, which closes the listening sockets and the connections
  they accepted.
- **TLS** (`appload_tls.c`) is mbedTLS 1.2 over the same wrapped sockets, so all
  of the above holds in a handshake too. The certificate is checked against
  ESP-IDF's bundle, the app's own authority or one certificate's SHA-256.
- **Ping** (`appload_ping.c`) runs in the firmware's task, one at a time.
- `CONFIG_LWIP_MAX_SOCKETS` is 24: 16 for the app and the rest for the system.

`test/host/test_appload_net.c` runs the wrappers and TLS on real sockets and
threads, under the address and thread sanitizers: what each word of the manifest
allows, timeouts, the LVGL task, TLS against `openssl s_server` with a wrong
authority, name and pin, and closing with a task inside every call that waits.

## 15. HTTP requests and WebSockets

`os_request.h` and `os_ws.h` stand on the sockets and the TLS of §14, so the
manifest, the limits and what happens on closing are the same. What they add is
in `appload_web.c` (the task, the connections, and what both need of HTTP),
`appload_request.c`, `appload_ws.c` and `appload_wsframe.c`. `http_parser`,
from ESP-IDF, reads the answers.

- **One task for all of them.** A TLS handshake needs 3 KB of stack in fast
  internal memory, and with a card app open there are under 14 KB in one piece, so
  a task for each connection does not scale. Each request is a state machine
  that goes as far as it can without waiting, and the task waits for all of
  them in one `poll()`, 20 ms at most so that a new one is soon seen. Its 5 KB
  stack is asked for as DMA memory, which is never the slow low-power RAM. The
  arithmetic of a handshake is the one thing that holds the others up, one step
  of it at a time.
- **The app is never waited for, nor waits.** What a server sends stops being
  read while the app has 32 KB of a body, or `max` bytes of messages, still to
  take: TCP then holds the server back.
- **Closing.** Each turn of the task is a call like the app's own (§14), so the
  loader waits for it to end and no other begins. Then what was left is freed: an
  open WebSocket sends its goodbye (1001), and half a download is deleted.
- **Kept connections.** Two stay idle for up to 15 s, and serve only a request
  with the same scheme, name, port and trust settings. When one breaks before
  answering, the request is repeated on a new one, unless it is a `POST` or a
  `PATCH`: nobody knows what the server had already done.
- **Redirects** (RFC 9110 §15.4): 301 and 302 turn a `POST` into a `GET`, 303
  everything but `HEAD`, and 307 and 308 repeat the request. A pin, an authority or
  a certificate of the app's is for the server it was given for.
- **What the app may not send** is what frames the message (`Content-Length`,
  `Transfer-Encoding`, `Connection`, `Upgrade`, `Expect`), or a line end inside
  a header.
- **WebSocket** (RFC 6455): no extensions, so no compression. A frame that breaks
  the rules, text that is not UTF-8 or a message above `max` closes the
  connection with the RFC's code.

`test/host/test_appload_web.c` runs it all against Python's HTTP server and a
WebSocket written from the RFC (`test/host/web_server.py`), in the clear and over
TLS, under the address and thread sanitizers; the frames are checked against
RFC 6455's examples and the relative URLs against RFC 3986's.

## 16. Servers, connections, the local network and MQTT

`os_server.h` and `os_conn.h` are more kinds of work for the task of §15, with
its rules: no waiting, the manifest checked in the sockets of §14, and all of it
over when the app closes. `appload_server.c` and `appload_conn.c` have them.

- **A server answers when the app does.** The task reads a request whole, puts
  it in a queue, and stops reading that connection until the app has answered.
  `os_server_next()` takes it from there. An app that does not answer in
  `answer_ms` has it answered with a 503.
- **Six guests, and a queue.** A connection has a place until the task has seen
  that it ended. While the six are taken nobody is let in: up to five wait in lwIP's
  queue, which holds six (`CONFIG_LWIP_TCP_ACCEPTMBOX_SIZE`). lwIP resets a
  connection that does not fit in the queue, but does not answer one above
  `listen()`'s number, and that one asks again by itself. An idle guest is let go
  when somebody waits.
- **The app's own page only.** A browser sends a page's orders to any address,
  so a request other than `GET`, `HEAD` or `OPTIONS`, and any WebSocket, whose
  `Origin` is not the server itself is refused with a 403 (`any_origin` lifts it).
- **A folder is a folder.** `os_server_reply_from()` decodes the path first and
  then refuses `..`, a backslash and any name that begins with a dot.
- **A server's WebSocket** is `os_ws.h`'s, from the other end: it asks for the
  mask that clients must use, and sends none. One it refuses is drained before it
  is closed, so that the reason arrives.
- **The network tools** (`appload_lan.c`) are the Networks app's own scanner,
  `svc_netscan`; an app and Networks share its results and there is one scan of each
  kind at a time. Ports are apart, four connections at a time, and through the
  sockets of §14.
- **The announcement** is mDNS, by ESP-IDF's component. It has no way to say
  that there is no IPv6 address (RFC 6762 §6.1), so whoever asks for one waits until
  its own time runs out.
- **MQTT** (`sdk/lib/mqtt`) is 3.1.1 over `os_conn.h`: a library (§5), one file, no
  task. What the broker has not confirmed is kept, up to 64 messages or 256 KB,
  and sent again on the next connection with its mark of repeated.

`test/host/run_appload_net.sh server` runs the server against Python's HTTP client
and a WebSocket client written from the RFC (`test/host/server_client.py`), and
`lan` the connections, the tools and MQTT, this against a broker written from the
standard (`test/host/mqtt_broker.py`), under the address and thread sanitizers.
