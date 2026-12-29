# Build, flash and read the docs

The npm entry points over the ESP-IDF tree:

| | |
|---|---|
| `npm run build` | Clean-builds the five firmware images and collects them into `dist/`. |
| `npm run build:fast` | Reuses configured build directories and collects the five images into `dist/`. |
| `npm run web` | Serves the device page locally: it writes those images to a board over WebSerial, and installs apps and manages the card (§2). |
| `npm run docs` | Serves this documentation as a local website, rendered from the Markdown (§3). |
| `npm run docs:build` | Writes the same website as static files to `site/`, for GitHub Pages (§3). |

Nothing here replaces `idf.py`. Both are drivers: they find the toolchain, run
the same command lines the docs already state, and read the offsets out of the
build's own `flasher_args.json` so nothing can drift.

## Naming

LILYGO call the three boards **T-Display-P4 V1.0**, **T-Display-P4 V2.0** and
**T-Display-P4 AIR**, and the user interface says exactly that. The build
identifiers stay `t_display_p4` / `t_display_p4_v2` / `t_display_p4_air`: they
are the names of the `sdkconfig` files, the build directories and the `board/`
sources, and renaming them would be a repository-wide change with nothing to
gain. The manifest carries a `label` so the two vocabularies meet in one place.

The V1 identifier has no `_v1` in it: `t_display_p4` means V1.0 and nothing
else. It names the build directory, the sdkconfig file and the ROADMAP's rows,
and renaming it would rewrite more files than it would clarify.

---

## Preserving settings when flashing

Before writing a partition table to an existing device, read its current
partition table and compare the `storage` offset and size with the target
image. NVS and microSD survival do not establish LittleFS survival. An app-only
reflash preserves the storage layout; a full CLI flash also writes the partition
table, and LittleFS initialization formats an unmountable storage partition.

If the storage geometry differs, keep a verified backup before flashing:
read the original partition, compare its digest against the device, extract
its files, and build a filesystem for the destination geometry. Verify every
restored file byte-for-byte before writing that filesystem. Preserve the
Meshtastic private key as well as channels and other saved files. Flash dumps
and extracted settings contain secrets and stay outside Git. The measured V1
USB-UART CLI read rate is 230400 baud (§2.7).

## 1. The five builds

| npm id | Board | Chip | Build dir | App binary |
|---|---|---|---|---|
| `t_display_p4` | V1.0 | ESP32-P4 | `build_t_display_p4/` | `aether.bin` |
| `t_display_p4_v2` | V2.0 | ESP32-P4 | `build_t_display_p4_v2/` | `aether.bin` |
| `t_display_p4_air` | AIR | ESP32-P4 | `build_t_display_p4_air/` | `aether.bin` |
| `coproc_c6` | V1.0 | ESP32-C6 | `coproc/firmware/build/` | `aether_coproc.bin` |
| `coproc_c5` | V2.0 **and** AIR | ESP32-C5 | `coproc/firmware/build_c5/` | `aether_coproc.bin` |

**Five builds, three boards.** V2 and the AIR carry the same co-processor and
the co-processor firmware has nothing board-specific in it — one tree, the chip
chosen by `set-target`, and the C5 variant takes only the shared
`sdkconfig.defaults`. So `coproc_c5` is built once and both boards embed it.
`builds.mjs` says this with `alsoBoards: ["air"]`, which is what puts the image
on the AIR's card in the flasher as well as V2's.

The command lines, verbatim from `CMakeLists.txt` and `coproc/README.md`:

```
idf.py -B build_t_display_p4     -D SDKCONFIG=sdkconfig.t_display_p4 \
       -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.t_display_p4" \
       set-target esp32p4 build

idf.py -B build_t_display_p4_v2  -D SDKCONFIG=sdkconfig.t_display_p4_v2 \
       -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.t_display_p4_v2" \
       set-target esp32p4 build

idf.py -B build_t_display_p4_air -D SDKCONFIG=sdkconfig.t_display_p4_air \
       -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.t_display_p4_air" \
       set-target esp32p4 build

# in coproc/firmware
idf.py -B build    set-target esp32c6 build
idf.py -B build_c5 -D SDKCONFIG=sdkconfig.c5 set-target esp32c5 build
```

The per-variant `SDKCONFIG_DEFAULTS` is **mandatory**, not a nicety: a plain
`idf.py build` ignores the pre-production-silicon settings and produces a binary
the board refuses. The driver never offers a path that omits them.

Since `lilygo_device_driver` 2.3.0 it is mandatory for a second reason. V1 and
V2 are the *same* device choice — `CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4` —
distinguished only by `CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V1` /
`_V2`, whose Kconfig default is V1. A V2 build that loses its defaults file does
not fail; it quietly produces a V1 binary.

### 1.1 Build order, and the blob that sits between the two halves

`main/CMakeLists.txt` does `EMBED_FILES "coproc_image.bin"`. The P4 application
carries the co-processor's image inside itself and pushes it over the link on
boot (`os_update_boot()` in `components/os_update`), because the P4 is the only route into that chip.

So the five builds are dependent jobs, grouped by co-processor image:

```
1. build coproc_c6      →  coproc/firmware/build/aether_coproc.bin
2. cp that → main/coproc_image.bin
3. build t_display_p4                 (embeds the C6 image)

4. build coproc_c5      →  coproc/firmware/build_c5/aether_coproc.bin
5. cp that → main/coproc_image.bin
6. build t_display_p4_v2              (embeds the C5 image)
7. build t_display_p4_air             (embeds the SAME C5 image)

8. restore main/coproc_image.bin to the C6 image, so the tree ends in a
   known state and a later bare `idf.py build` of the V1.0 board is right.
```

Steps 6 and 7 each check the blob before configuring — `build-all.mjs` does it
per build, not per pair — so the order of those two does not matter and neither
can inherit the other's state.

The driver checks the co-processor image before each P4 build and copies it
only if its contents differ. In incremental mode a changed image updates the
embedded file's timestamp, so Ninja relinks the P4 image when needed.

CMake validates the embedded image header and application descriptor, and rejects
an image for the wrong chip: V1 requires C6; V2 and AIR require C5. Direct
`idf.py` builds require the matching `main/coproc_image.bin` before configuring.
The Node driver selects that file for each board automatically.

All three P4 builds use `MINIMAL_BUILD`: component discovery follows the explicit
`REQUIRES` graph rooted at `main`, including each board's conditional services.

`main/coproc_image.bin` is **not tracked** (`.gitignore` has `*.bin`), so on a
fresh clone the P4 build cannot link at all until a co-processor build has run.
`npm run build` fixes that as a side effect: the C6 half always runs first.

### 1.2 "No cache"

Per build, before compiling:

- `rm -rf` the build directory.
- `rm -f` that variant's `sdkconfig` (`sdkconfig.t_display_p4`, `sdkconfig.c5`,
  the coproc's plain `sdkconfig`, …) so kconfig regenerates from the defaults.
  Without this, `set-target` reuses a stale config and "clean build" is a word.
- `IDF_CCACHE_ENABLE=0` in the child environment.

Not removed by default: `managed_components/` and `dependencies.lock`. Those are
fetched dependencies, not build cache, and dropping them makes the build need
the network and silently float versions off the lock. `npm run build -- --purge-deps`
opts in for the rare case where that is the actual question.

**Incremental builds.** `npm run build:fast` keeps each target's build directory
and `sdkconfig`, then runs `idf.py build` without `set-target`. Ninja recompiles
changed inputs. If a target has no configured build directory, has the wrong
chip in `sdkconfig`, or has newer `sdkconfig.defaults` files, the driver cleans
and configures that target first. The five builds remain serial because the P4
targets share `managed_components/` and the P4 image embeds a copied
co-processor binary. Use `npm run build` when a fully clean build is required.

### 1.2a One `managed_components/`, three targets — and one observed flake

`managed_components/` belongs to the **project**, not the build directory. ESP-IDF
offers no way to move it: the component manager is invoked with
`--project_dir=${project_dir}` and only the lock file's path is configurable.

The three P4 targets do not want the same components. `espressif/esp_codec_dev`
is pulled in for V2 and the AIR and not for V1, so a run that builds V1 first
prints, truthfully, that it is deleting it, and the V2 build that follows
fetches it back. Normally that is fine — the
re-fetch is served from the component manager's local cache, and both the V2 and
AIR builds compile those sources afterwards.

**One known flake, observed once and not explained.** A full `npm run build`
failed in `t_display_p4_v2` at `ldgen`, well after configure, with

```
kconfigs.in:91: '.../managed_components/espressif__esp_codec_dev/Kconfig' not found
```

even though the component had been fetched, listed in `-- Components:` and had
its objects compiled earlier in the same build. The next full run, on the same
tree, completed all five images. The mechanism (a shared directory pruned and
refilled between targets) is certain; the trigger is not.

If it happens, `npm run build -- --purge-deps` is the deterministic route — every
target then resolves from nothing instead of inheriting the previous one's
leftovers. It is not the default because it makes the build need the network and
float versions off the lock, which is a worse failure most days than a rerun.

### 1.3 Finding ESP-IDF 5.5.x

The environments differ and the driver must not care. Resolution order, first hit wins:

1. `AETHER_IDF_ACTIVATE` — an explicit path to an activation or `export.sh` script.
2. **Already active**: `idf.py` is on `PATH` and `idf.py --version` says `v5.5.x`.
   Used as-is, no script sourced. This is the Docker (`espressif/idf:release-v5.5`)
   and "already ran export.sh" case.
3. **EIM layout**: glob `~/.espressif/tools/activate_idf_v5.5.*.sh`, sort by
   version, take the highest. This machine has `v5.5.4` *and* `v6.0.2` — the glob
   is what keeps 6.0.2 out.
4. **Classic layout**: `export.sh` under, in order, `$IDF_PATH`, `~/esp/esp-idf`,
   `~/esp/v5.5.*/esp-idf`, `~/.espressif/v5.5.*/esp-idf`, `/opt/esp/idf`,
   `~/esp-idf`. The version is read from `version.txt` or `git describe` and must
   match `5.5.`.

Whatever is found, the version is confirmed by running `idf.py --version` once
before any build, and a mismatch is a hard stop with the found path printed.

Every invocation is `bash -c 'source <script> >/dev/null 2>&1; idf.py …'`:

- `bash`, because the activation script does not target zsh.
- sourced in the **same** shell as `idf.py` — `idf.py` is a shell *function* the
  script defines, so piping the source through anything, or `exec idf.py`, loses it.
  `exec idf.py` cannot reach it.

**Platform scope.** macOS and Linux are supported. On Windows the IDF exposes
`export.ps1` / the ESP-IDF command prompt and there is no `bash` to source into;
the driver detects `win32`, and either finds case 2 (the user is already in an
IDF prompt) or stops with a message pointing at that prompt or WSL. Promising
more than that would be a promise the script cannot keep.

### 1.4 Output

```
dist/
  manifest.json
  t_display_p4/     bootloader.bin  partition-table.bin  ota_data_initial.bin  aether.bin
  t_display_p4_air/ …
  coproc_c6/        bootloader.bin  partition-table.bin  ota_data_initial.bin  aether_coproc.bin
  coproc_c5/        …
  sd/               aether-v1-<git>.bin  aether-v2-…  aether-air-…
                    aether-coproc-c6-<git>.bin  aether-coproc-c5-<git>.bin
```

`dist/sd/` holds the card copies the Updates app installs: each build's
application image under a name that says which board or chip and which commit.
The manifest's per-build `ota` field (`path`, `filename`, `sd`) points at them.

`dist/` is generated and gitignored. A GitHub release carries the same images
under their version numbers, `dist/` as a zip and the Updates app's manifest
([RELEASES.md](RELEASES.md)); `node tools/buildsys/release-assets.mjs` builds
that set from `dist/`.

`manifest.json` is built **from each build's own `flasher_args.json`** — offsets,
flash mode/size/freq, chip, and whether the stub is usable all come from there,
never from a constant in our code. They already differ between variants: the P4
bootloader sits at `0x2000`, the C6's at `0x0`, the C5's back at `0x2000`; and
the C5 build sets `"stub": false`.

```json
{
  "generatedAt": "2026-09-14T09:12:44Z",
  "idf": "v5.5.4",
  "git": "231db3f",
  "boards": [
    { "id": "v1",  "label": "T-Display-P4 V1.0", "builds": ["t_display_p4", "coproc_c6"] },
    { "id": "air", "label": "T-Display-P4 AIR",  "builds": ["t_display_p4_air", "coproc_c5"] }
  ],
  "builds": [
    {
      "id": "t_display_p4",
      "board": "v1",
      "role": "app",
      "label": "Aether",
      "chip": "ESP32-P4",
      "flash": { "size": "16MB", "mode": "dio", "freq": "80m" },
      "useStub": true,
      "connection": "usb",
      "parts": [
        { "path": "t_display_p4/bootloader.bin",       "offset": 8192,   "size": 25344   },
        { "path": "t_display_p4/partition-table.bin",  "offset": 32768,  "size": 3072    },
        { "path": "t_display_p4/ota_data_initial.bin", "offset": 172032, "size": 8192    },
        { "path": "t_display_p4/aether.bin",           "offset": 196608, "size": 4368528 }
      ]
    }
  ]
}
```

`board`, `role` (`app` | `coproc`) and `connection` (`usb` | `uart`) are ours,
not the IDF's. They drive the two-step choice in §2.4 and the device filtering
in §2.5.

### 1.5 npm scripts

```json
"build"        : full clean build of all five, then dist/
"build:fast"   : the same, incremental after the first build
"build:v1"     : --only t_display_p4      (pairs with the C6 build it needs)
"build:v2"     : --only t_display_p4_v2   (pairs with the C5 build it needs)
"build:air"    : --only t_display_p4_air  (pairs with the C5 build it needs)
"build:c6"     : --only coproc_c6
"build:c5"     : --only coproc_c5
"dist"         : re-collect dist/ from existing build dirs, compiling nothing
"lint"         : clang-tidy on the C/C++ lines changed since HEAD (§1.6)
"flasher"      : serve the page and open a browser
"docs"         : serve the documentation site (§3)
"docs:build"   : write the documentation site to site/ (§3)
```

Builds run sequentially. They are already `ninja -j$(nproc)` internally, so
running two at once trades a contended machine for nothing — and the blob swap
in §1.1 makes the two pairs genuinely ordered.

Expect roughly 20–30 minutes for the full five from cold.

### 1.6 Lint: clang-tidy

`.clang-tidy` at the root holds the rules; `npm run lint`
(`tools/lint/lint.mjs`) runs them. It is the C/C++ counterpart of ESLint, and
it runs before every commit (`AGENTS.md`).

```bash
npm run lint                          # lines changed since HEAD, untracked files whole
npm run lint -- --base origin/main    # lines changed since a revision
npm run lint -- --diff components/app_nfc   # changed lines, only under these paths
npm run lint -- components/os_ui/os_ui.c   # whole files
npm run lint -- --all                 # every source of ours and the headers they reach, every line
npm run lint -- --fix ...             # also apply clang-tidy's fixes
npm run lint -- --skip-unknown        # a file no build here compiles is a note, not a failure
npm run lint -- --config <file> ...   # another rule file instead of .clang-tidy
```

**What it checks.** Two families. *One thing per line*: one declaration per
statement (`readability-isolate-declaration`), braces on every branch, no
nested `?:`, no assignment or `++`/`--` inside a condition, no `else` after
`return`, and a cognitive-complexity ceiling of 40 per function. *Bugs*:
`bugprone-*` and the clang static analyzer. The checks left out, and why, are
listed at the top of `.clang-tidy`. Layout — one statement per line,
indentation, wrapping — is `.clang-format`'s job, not clang-tidy's: every
source under `components/`, `main/` and `coproc/firmware/` conforms to it, and
`.clang-format-ignore` lists the generated and vendored files it leaves alone.
Run esp-clang's `clang-format -i` on the files you change.

**Only the lines you touch.** The default reports a finding only when it sits
on a line the diff adds or changes, so a run takes seconds and another
session's uncommitted work does not fail yours; the exit status is 1 when
anything is reported. `--all` reports every line, and CI runs it: a change can
cause a finding on a line it does not touch, such as a function that grows
past the complexity ceiling, which is reported where the function starts. A
changed header is checked through every source of its component. `--fix`
applies fixes to the whole file, not just your lines; review the diff before
committing it.

**Exceptions.** A finding that is wrong for that line takes a
`// NOLINT(<check>): <reason>` on the line, or `// NOLINTNEXTLINE(<check>)`
above it. Never a bare `NOLINT`, never a check turned off in `.clang-tidy` to
pass one commit.

**Where the flags come from.** Every ESP-IDF build directory writes
`compile_commands.json` at configure time; the linter reads all `build_*/`
ones (V1 first, then V2, AIR and the co-processors under `coproc/firmware/`),
so the board must have been built or configured at least once. A source added
since then borrows the flags of a sibling in its directory. The card apps
(`apps/<id>/src/`) and the SDK's libraries (`sdk/lib/`) are in no database:
the linter makes their entries the way `tools/apps/build-app.py` compiles them
— the flags of `os_appload.c` in the first P4 build, the app's own directory
first, the libraries of its `libs.txt`, its string tables generated from
`i18n/` into a temporary directory (this needs `python3`), and the API version
of its manifest. No SDK has to be built. GCC-only options are dropped and
compiler warnings silenced: the GCC build already polices those
(`tools/ci/check-warnings.mjs`). A parse error is always reported and fails
the run — typically a managed component another target's build removed
(§1.2a); rebuild that board.

**Which clang-tidy.** Espressif's, from `esp-clang` (it knows the P4's
`xesppie` extension): the newest under `~/.espressif/tools/esp-clang/`.
Install it with `python $IDF_PATH/tools/idf_tools.py install esp-clang`, or
point `CLANG_TIDY` at another binary. clangd reads the same `.clang-tidy`, so
an editor using clangd with `build_t_display_p4/` shows the findings live.

**In CI.** Each `firmware` job of a pull request installs esp-clang and runs
`lint.mjs --all` after its build: every source of ours that the board and its
co-processor compile, with their flags, and the card apps. A file the board
does not compile is left to the job that does. It runs whenever the build
succeeded, also when the compiler-warnings check failed, so a pull request
shows both. Findings are annotations on the pull request and fail the job.

**Cost.** Measured on an M2 Pro with ten jobs: a change touching two large
sources (`svc_mesh.c` among them) took 10 s; `--all` 90 s.

---

## 2. The web flasher

The flasher is part of the device page. The page has **one connection**,
made from the bar at its top (`device.js`): the person picks the port once,
and the page asks the device over the file service
([FILE-SERVICE.md](FILE-SERVICE.md)) what it is — board, Aether version, card.
Four tabs use that connection; the hash names them (`#system`, `#apps`,
`#archive`, `#files`; `#flasher` opens System):

- **System** (`system.js`) shows what the device runs beside the newest Aether
  for its board and installs it in one step: the board's application image,
  which carries its co-processor's, everything else in flash and on the card
  kept. **The device installs it itself** ([FILE-SERVICE §4.1](FILE-SERVICE.md#41-installing-the-system)),
  over the cable or Bluetooth: it asks on its screen, shows the progress, and
  an install cut short leaves the running system. The page waits for a locked
  device to be unlocked, offers **Cancel**, and after the restart says whether
  the device came back on the new version. When the device refuses or fails,
  over the cable the page offers **Install without its screen**: the ROM loader
  (§2.7), which also writes the bootloader and the partition table. That is the
  way in too for a device whose Aether cannot install by itself; it is told to
  show a notice first ([FILE-SERVICE §4.2](FILE-SERVICE.md#42-the-notice-before-the-rom-loader)),
  as it is before any write from Advanced. A port where
  no Aether answers in 30 s — a board without Aether, or one too old for the
  file service — is a first install: the browser can tell the chip but not
  the board, so the person picks the board, then installs. Under
  **Advanced** is the whole flasher described below, for another image,
  several boards at once, erasing and backups.
- **Apps**, **Archive** and **Files** are the store, the radios' saved signals and
  cards, and the card's files (FILE-SERVICE §7).

When the device is behind the newest Aether, or apps on its card are behind
the catalogue, a bar under the connection offers **Update everything**: the
apps first, over the file service, then Aether, which restarts the device.

A port has one owner at a time. The flasher borrows the page's (`lend`)
before it opens a port — a probe, a write, a backup — and gives it back
(`giveBack`) after, when the page asks the device again what it is, for up to
90 s, since the first start of a new image updates the co-processor. The
flasher does not probe on its own a port the page holds.

The newest version comes from the release's `update.json` on the site and
from each build's `version` in `dist/manifest.json` locally (read from the
image's `esp_app_desc_t` by `collect-dist.mjs`). A release is newer by its
number; locally, a different build of the same number counts as newer too,
so a development build can be put on a board from the page.

One page, two places. On the documentation site, at **`<site>/device/`**
(`<site>/flasher/` redirects to System), it
writes **the newest GitHub release** — published beside it by the docs
workflow (§3) — and needs nothing installed. `npm run web` serves the same
page locally, where it writes **what `npm run build` left in `dist/`** and has
the `/fetch` proxy (§2.8). The page asks for `firmware/manifest.json` (the
release) and then `dist/manifest.json` (the local build), and the first that
answers is its primary source; its paths are relative, so it works at `/` and
under the site's base alike.

### 2.1 The server

`tools/web/serve.mjs`, on `node:http`, **no dependencies of its own**.
`npm run web` opens a browser at the System tab (`--tab apps` or `--tab files`
for another, `--no-open` for none, `--port` for another port). It serves:

| Route | From |
|---|---|
| `/` | `tools/web/public/` |
| `/dist/*` | `dist/` |
| `/flasher/vendor/esptool-js.js` | `node_modules/esptool-js/bundle.js` |
| `/flasher/vendor/spark-md5.js` | `node_modules/spark-md5/spark-md5.js` |
| `/catalog.json`, `/catalog.txt`, `/apps/*` | the store's catalogue for the page and for the device's Store, made from `--apps` (default `dist/apps/`) on every request ([FILE-SERVICE §7](FILE-SERVICE.md#7-the-web-page)) |
| `/doc/coproc` | `coproc/README.md`, the one document a card links to |
| `/fetch?url=…` | whatever that URL holds — §2.8 |

Then it opens the browser (`open` / `xdg-open` / `start`). Port 7331, `--port`
and `PORT` override, next free port if taken. `--no-open` for a headless run.

If `dist/manifest.json` is missing the page still loads and shows an empty state
naming `npm run build`; on the site, before the first release, it says no
release has been published yet. If esptool-js or spark-md5 is missing the server stops
before opening anything and says `npm install`.

### 2.2 esptool-js

`esptool-js@0.6.1`, a real dependency in `package.json`. Its published
`bundle.js` is a single self-contained ES module (pako and every flasher stub
inlined, 218 KB) — served straight from `node_modules`, no build step, no CDN,
works offline. Verified to carry `ESP32P4ROM`, `ESP32C6ROM` and `ESP32C5ROM` and
their stubs.

### 2.3 Language

The page speaks the six languages the firmware itself carries
(`components/os_i18n`): English, Spanish, French, German, Italian and
Portuguese. It takes the first entry of `navigator.languages` that it has
strings for and falls back to English, which is also the fallback for any single
key a translation is missing — a missing string renders in English, never blank.

`tools/web/public/flasher/i18n.js` holds all six tables and nothing else; the static
markup carries `data-i18n` keys and is filled at boot.

### 2.4 Browser support

WebSerial needs a Chromium desktop browser (Chrome, Edge, Opera, Brave…) and a
secure context. `http://localhost` **is** a secure context, so no TLS is needed.

The page checks `'serial' in navigator` before anything else and, when it is
missing, replaces the whole flow with a plain explanation rather than letting a
Connect button fail later. Firefox and Safari have no WebSerial and no flag for it.

### 2.5 The flow: board first, then what to write

The board is chosen **before** anything is offered, because three of the four
images are wrong for any given board and showing all four invites exactly the
mistake the page exists to prevent.

```
1. Your board      V1.0  |  V2.0  |  AIR               (kept in localStorage)
2. What to write   latest release (site) or built here (local)
                   · other sources: from a URL | your own files   (§2.8)
                   Aether (ESP32-P4)  |  Co-processor (ESP32-C6 or -C5)
3. Device          §2.6 — pick among everything plugged in
4. Options         erase-all (§2.7)
5. Write           progress, then log
```

Step 1 applies to the primary source only, so it disappears on the other two tabs
— and the step numbers are assigned to the steps that are actually on screen,
so none of them ever looks missing.

On the primary tab, step 2 shows exactly two options and both are named for
the chosen board: on V1.0 the co-processor is a C6, on V2.0 and on AIR it is a
C5. The user never sees another board's application image. (The C5
co-processor image is one binary listed under both V2 and AIR — see §1 — so
that one entry does appear on two cards. It is the same file either way, which
is why it is not a leak of one board's images into another's.)

Both options offer a **download for the microSD** for local builds: *system +
co-processor* on the Aether card (a P4 image carries its co-processor, so it is
the combined update) and *co-processor only* on the co-processor card. Either is
the application image alone, saved as the manifest's `ota.filename`
(`aether-v1-<git>.bin`, `aether-coproc-c6-<git>.bin`). Copy it into `/update` on
the card and open the **Updates** app, which identifies a file by its header,
not its name ([UPDATES.md](apps/UPDATES.md)). A manifest without an `ota`
field offers no download. The co-processor option also offers serial flashing,
which needs a USB-TTL adapter. The procedure behind it (the P4 running
`coproc/prepare_download`, BOOT held, RESET tapped) belongs in
`coproc/README.md`, and the card links there instead of restating it.

### 2.6 Several boards plugged in at once

Yes, and the chip can be identified for real.

**What WebSerial gives us.** `navigator.serial.getPorts()` returns every port the
user has already granted this origin, with no user gesture — so on the second
visit the list is already populated. `requestPort()` (gesture required) adds one
through Chrome's own picker. `port.getInfo()` returns `usbVendorId` /
`usbProductId` and **nothing else**: the page cannot see `/dev/cu.usbmodem5B91…`,
cannot see a product string, and cannot correlate a row with what `ls /dev/cu.*`
shows. Any UI that pretends otherwise is lying. Rows are therefore identified by
VID/PID, by what a probe finds, and by the order they were added.

**What VID/PID already tells us**, before touching the chip:

| VID:PID | What it is | Therefore |
|---|---|---|
| `303A:1001` | Espressif USB-Serial-JTAG | the P4 itself — the board's own USB |
| `10C4:EA60` | CP210x | a USB-TTL adapter ⇒ the co-processor |
| `1A86:7523` / `1A86:55D4` | CH340 / CH9102 | a USB-TTL adapter ⇒ the co-processor |
| `0403:6001` / `0403:6010` | FTDI | a USB-TTL adapter ⇒ the co-processor |

That is a strong hint, not proof — it identifies the USB bridge, not the silicon
behind it. So it is used to **rank and filter**, never to decide.

**The probe is the proof.** `ESPLoader.detectChip()` resets the part into
download mode and reads the chip-magic register, returning `ESP32-P4`,
`ESP32-C6` or `ESP32-C5`. Two things make this safe to lean on here:

- esptool-js picks the reset strategy itself: `esploader.js:514` selects
  `UsbJtagSerialReset` whenever the PID is `0x1001`. That is precisely the P4's
  own USB, and precisely the sequence that a hand-rolled DTR/RTS attempt gets
  wrong, landing the chip in `boot:0x307 (DOWNLOAD)` while reporting
  `rst:0x1 (POWERON)`.
- A probe ends with a hard reset, so a board that was running the app goes back
  to running the app.

**When each port is probed.** Automatically on the `303A:1001` ports, because
those answer in well under a second and they are the common case. On demand
(a "Identificar" button per row) for the UART-adapter ports, because a
co-processor that is not already in download mode cannot answer, and seven
connect attempts against silence is ten seconds of nothing. The result is cached
per port for the session.

**The list, then.** One row per port: VID/PID, the guess from the table, the
detected chip once known, and a state — not identified / identifying… / the chip
/ no answer. Rows whose chip does not match the image chosen in step 2 stay
visible but are marked incompatible and cannot be selected; a row that has not
been probed is selectable, and the mismatch is then caught at step 5 instead.

The rows are labelled this way because WebSerial gives the page no port name to
label them with. That is a fact about the API, not something the reader needs
explained on screen, so it lives here and not in the interface.

**Detection narrows the board choice; it cannot always make it.** All three
boards are ESP32-P4, so the app image cannot be told apart by probing and the
step-1 selector is needed. The co-processor narrows it: V1 carries a C6, V2 and
the AIR a C5, so seeing a C5 narrows the board to one of two and names neither.
`boardMismatch()` returns what it actually knows:

| what is on the bus | what the page does |
|---|---|
| the chip the chosen board expects | nothing |
| a chip exactly one other board has | says which, offers **Switch to …** |
| a chip two boards share (a C5) | names both, offers **no** button |

A "Switch to …" button in the last row would be picking one of two at random and
presenting it as a detection. Distinguishing a V2 from an AIR over USB is not
possible from the chip alone, and pretending otherwise is worse than the honest
"it is one of these two".

**The guard stays.** Even with the row labelled, `writeFlash` is refused when the
connected chip is not the image's chip. It is the one check that stops a C6
image going into a P4, and it costs nothing to keep behind a UI that should
already have made it impossible.

### 2.7 Flashing

One `writeFlash` over the manifest's parts, per-part and overall progress, then a
hard reset. esptool-js's own output goes to a monospace log panel, cleared at the
start of each run. When something fails, that is the thing to paste.

**On V1's USB bridge the web flasher runs at 921600.** It starts at **921600**
for an ESP32-P4 image using a stub and USB bridge `1a86:55d3`. Failed connections fall back to 460800, then 115200, before any
erase/write. Other chips, unidentified images, USB interfaces and ROM-only
sessions retain 115200. A write failure is reported, never silently retried.

`serial-session.js` starts the ROM handshake at the selected speed. In
esptool-js 0.6.1, `main()` otherwise changes speed by closing and reopening
WebSerial, which fails on the tested connection; starting at the final speed
avoids that failure. This is an observed workaround, not proof of a driver root
cause. The dependency is pinned because `romBaudrate` is an internal field.
Python esptool changes the open port's speed in place. ESP-IDF 5.5.5's `idf.py`
defaults to **460800** and accepts `-b`, `--baud` or `ESPBAUD`; its initial
115200 handshake is separate from the transfer speed
([esptool basic options](https://docs.espressif.com/projects/esptool/en/release-v4/esp32/esptool/basic-options.html)).

Writes provide `calculateMD5Hash`, enabling the library's comparison with
the digest computed from device flash. The reset implementation asserts and
releases RTS: upstream 0.6.1's `HardReset` only releases it. Connections close
on success and failure, including each unsuccessful connection attempt.

The erase-all checkbox defaults off. It is disabled for the C5 image, whose
manifest declares `stub: false`; upstream only implements erase-all with a stub.

#### Reading / saving a backup

Select one device and an ESP32-P4 source, then **Save flash backup**. This reads
the detected flash size (up to 32 MiB), verifies the device's trailing MD5,
resets/releases the device and downloads a raw `.bin`. It never erases or writes.
A failed read starts again at the next profile speed; incomplete or corrupt
copies are never downloaded. Multi-device backup and ROM-only backup are not
implemented. This raw full-flash backup is not a microSD Updates image.

`readVerified()` follows Espressif's
[READ_FLASH protocol](https://github.com/espressif/esptool/blob/master/docs/en/advanced-topics/serial-protocol.rst):
4096-byte packets, a 64-packet window, cumulative byte acknowledgements, and a
16-byte MD5 trailer. It allocates once, avoiding upstream `readFlash()`'s repeated
copy of all preceding bytes, and consumes/verifies the trailer that upstream
leaves unread. MD5 detects transfer corruption; it is not an authenticity check.

#### Measured support matrix

V1, ESP32-P4 revision v1.0, 16 MiB flash, **USB-UART bridge `1a86:55d3`**, macOS
26.6.2, Chrome 153, esptool-js 0.6.1 and ESP-IDF 5.5.5 / esptool 4.12.0.
These are measurements of this unit/host/cable, not guarantees for V2, AIR,
C6/C5 or the P4's native USB-Serial/JTAG interface.

| Mode / operation | Rates that passed (baud) | Failure / limit | Choice |
|---|---|---|---|
| CLI + stub, write | 115200, 230400, 460800, 921600, 1500000, 2000000, 3000000; 3/3 each | No failure through 3M; not a measured maximum | `-b 3000000` on this setup; the IDF default is 460800 |
| CLI + stub, read | 115200; 230400 (3/3 at both 64 and 256 KiB; 2/2 again) | 460800, 921600, 2M, 3M: 0/3 at 64 KiB, invalid packet 0x00 (0/10 again at 460800, 921600 and 3M); 1.5M not tested | 230400 for tested block sizes; full-flash CLI backup at this rate untested |
| Web + stub, direct ROM start, write | 115200, 230400, 460800, 921600 | 1.5M/3M stub upload failed; 2M connection failed | 921600 → 460800 → 115200 on connection failure |
| Web + stub, direct ROM start, read | 115200, 230400, 460800, 921600; 921600 repeated 3/3 | Full 16 MiB production backup also passed digest verification | Same profile; restart failed reads at a lower rate |
| Web, conventional 115200 start then speed change | 115200 | Higher-rate session failures on this setup | Not used on the measured bridge |
| Web ROM-only (including C5), other chips/interfaces | No new hardware measurements | No verified backup without stub | 115200; not a measured ceiling |
| CLI ROM-only, other boards/interfaces | Not measured in this experiment | Cannot infer their limit from V1 UART results | Tool defaults |

The tests backed up and independently digest-verified the 256 KiB already at
`0x30000`, then rewrote exactly those bytes with flash parameters unchanged.
No test patterns, partition changes or new firmware were installed. Every CLI
write exited successfully and reported `Hash of data verified.` A final read's
SHA-256 matched the original:
`49e1f472afd19de00db1889b011086a7425bbee5ab501af93994c1a53a3a1300`.

| Baud | CLI write median (3 trials) | Web write (one trial) | Web read |
|---:|---:|---:|---:|
| 115200 | 22.8 s | 23.23 s | 23.21 s |
| 230400 | 11.5 s | 11.91 s | 11.84 s |
| 460800 | 6.1 s | 6.28 s | 6.23 s |
| 921600 | 3.4 s | 3.59 s | 3.44 s (median of 3) |
| 1500000 | 2.7 s | Failed before writing | Not tested |
| 2000000 | 2.6 s | Failed before writing | Not tested |
| 3000000 | 2.3 s | Failed before writing | Not tested |

All timings above use the same 256 KiB, writes without compression. CLI times
are the tool's transfer interval; web times include the operation and digest
check. Neither includes connection/stub setup. Thus the within-tool speedups
are about **9.9× CLI writing**, **6.5× web writing**, and **6.7× web reading**.
Do not extrapolate them to a complete compressed firmware installation.
The final CLI 230400 read sweep took 13.10, 12.83 and 13.06 s including process
startup/connection and passed SHA-256 comparison three times.

**What the CLI read failure is, and is not.** It is not the speed
change: `flash_id` after the same change passed 2/2 at 230400, 460800, 921600 and
3000000, and every write at those rates verified. It fails on the **first data
packet** of the READ_FLASH stream (no progress line is ever printed), when the
stub starts sending 4 KiB packets with up to 64 in flight. The same stream at
921600 passes through WebSerial, opened with a 64 KiB buffer and no speed change.
So the limit is the sustained device→host stream through Python esptool on this
host and bridge; which layer drops the byte was not isolated.

**A complete install, measured.** The whole V1 image set
(bootloader, partition table, OTA data, a 4.9 MB app; compressed, every part
`Hash of data verified.`) with `idf.py -b <rate> flash`, wall time including
connection and reset:

| Rate | Total | App part |
|---:|---:|---:|
| 460800 (IDF default) | 87 s | 70.8 s |
| 921600 | 64 s | 48.5 s |
| 3000000 | 56 s (2 more runs: app 40.7 s each) | 40.7 s |

Compressed, the flash's own erase and write dominate: 3000000 is ~13 % faster
than 921600 here, not 3×. Through the web flasher's own session code at
921600 the same set wrote and verified in **58 s**.

The `connectSession` / `readVerified` code passes three consecutive cycles at
921600: each rewrote the same 256 KiB uncompressed, then
compressed, and read/compared every byte with the original. All six writes passed
device MD5 verification and all three reads passed both MD5 and byte comparison.
This also checks that the trailing read digest is consumed and the port is reusable.

The production web backup downloaded exactly 16,777,216 bytes, MD5
`30998c21c58517f62c6e3dfae7fc87c3`, SHA-256
`73b9db0da61a1f0506f0557811d70a6bb40119daa6192d1325d4108a86303efb`.
Its `0x30000..0x70000` bytes matched the independent pre-test reference.
Through the same `connectSession` / `readVerified` code a full backup takes
**16 MiB in 209.6 s** at 921600 (~80 KB/s), MD5 verified, and its
`0x30000` region is identical to a separate CLI read at 115200.
The page is checked visually in Chrome; the firmware simulator does not render
it.

**The reset, checked on the board.** With one port held open
across the reset and switched to 115200 to listen: upstream 0.6.1's `HardReset`
(RTS released only) leaves the chip in the stub, silent for 15 s; the flasher's
reset gives `rst:0x1 (POWERON), boot:0x30f (SPI_FAST_FLASH_BOOT)` and the new
app's banner. On this bridge **RTS asserted holds EN low**: anything that opens the
port and leaves RTS asserted keeps the board in reset, and releasing it boots.
The fallback is checked by forcing it: a first attempt at 3000000 or 1500000
(stub upload refused) or 2000000 (no connection) recovers at the next rate and reads
256 KiB with the same MD5 at 921600 and at 460800.

#### When esptool stops reaching the bootloader

Observed on V1, with nothing changed in firmware, host or cable: the
board stops entering download mode from esptool's default reset: "No serial data
received" on every attempt, while the ROM banner showed the boot strap read
differently from one reset to the next (`boot:0x30f`, `0x307`, `0x1b`, `0xb`).
A full power cycle did not clear it. Holding IO0 low for **500 ms** after EN is
released, instead of esptool's 50 ms, connected every time:

```bash
printf '[esptool]\ncustom_reset_sequence = D0|R1|W0.2|D1|R0|W0.5|D0\n' > /tmp/esptool.cfg
ESPTOOL_CFGFILE=/tmp/esptool.cfg idf.py -B build_t_display_p4 -p <port> -b 921600 flash
```

Cause not found. esptool-js's classic reset uses the same 50 ms, so the web
flasher may see the same thing on a board in this state; it was not retested.

#### Reproducing the measurements

After activating IDF 5.5.5, use the actual port on the current host:

```bash
idf.py -B build_t_display_p4 -D SDKCONFIG=sdkconfig.t_display_p4 \
  -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.t_display_p4" \
  -p /dev/cu.usbmodem5B910813241 -b 3000000 flash

# Read-only by default; fresh output directory, baseline and per-trial logs/JSON.
python tools/benchmark-flash-baud.py --port /dev/cu.usbmodem5B910813241 \
  --output /tmp/aether-baud-new --rates 115200 230400 --repeats 3
# Add --write for the complete rate sweep (rewrites the backed-up bytes).
node --test test/flasher/serial-session.test.mjs
```

The benchmark's `seconds` is whole-process time, unlike esptool's logged transfer
interval. `--write` restores at 115200 after a failed write and on interruption;
retain the baseline file and inspect restoration logs if it fails. Close browser
serial sessions and monitors before starting it. Hardware dumps stay outside Git.
Hardware outcomes are kept in `test/flasher/v1-measurements.json`.
Unit tests cover known-answer MD5 vectors, profile boundaries, connection fallback,
reset sequencing, packet acknowledgements, truncated/corrupt reads and range guards.

### 2.8 Two more sources: a URL, and your own files

Step 2 is the primary source — **latest release** on the site, **built here**
locally — with **from a URL** and **your own files** as secondary links beside
it, for whoever brought a file of their own. All three share one shape. A
release, a local build, a build from a remote manifest and a pile of dropped
files all reduce to

```
Source = { label, chip | null, useStub, flash, parts: [{ name, address, data | url }] }
```

and everything downstream of step 2 only ever sees that. The one field that
changes behaviour is `chip`.

**A URL is two different things and they are not treated alike.** The page
downloads it, and a first byte of `0xE9` — the ESP image magic — settles the
question before any `JSON.parse` is attempted:

- A **`manifest.json`** brings its own chip, offsets and flash settings, so it
  is exactly as trustworthy as the local one: the §2.6 guard stays a **refusal**.
  Its `parts[].path` are resolved against the manifest's own URL. Its cards
  follow the order in its own `boards[].builds`, not its `builds` array, because
  that is where the application-before-co-processor ordering lives (§1.4). The
  board selector in step 1 is hidden: a remote manifest brings its own grouping
  and ours has no business overriding it.
- A **loose `.bin`** declares nothing — not the chip, not the offset, not the
  layout. So the guard **cannot** be a refusal; there is nothing to compare
  against. It degrades to a confirmation that names the chip actually found and
  its MAC, and the write does not start until the user says so. Never silently.

**The proxy.** A browser `fetch` to a release asset dies on CORS almost every
time, so locally `GET /fetch?url=…` has Node download it and hand it back — for
the manifest and for every part it names. The site has no server: there a URL is
fetched directly, works only from a host that allows it, and a refused fetch
says it was CORS and points at *your own files*. The site's own release needs
neither, because its files are on the same origin as the page. It takes `http` and `https` only, follows
redirects, and refuses anything over 64 MB. It is a server-side fetch of an
arbitrary URL, which is worth saying out loud; the server binds `127.0.0.1` and
the URL is one the user pasted into their own machine.

**Offsets are not guessed, because they cannot be.** The bootloader sits at
`0x0` on the C6 and `0x2000` on the P4 and the C5 — one filename, two answers.
So the only prefill is `partition-table.bin → 0x8000`, which is the same in all
four builds. Everything else is the user's to type, and until it is typed the
write is refused.

What is checked, and why:

| Rule | Reason |
|---|---|
| offset is a number (`0x…` or decimal) | — |
| offset is a multiple of `0x1000` | esptool erases flash a sector at a time; a misaligned offset cannot be written at all |
| no two parts overlap | the second would eat the first |

**Flash settings for a foreign file default to `keep`.** It is a legal esptool
value and it means *do not rewrite the image's header*. Re-stamping the mode or
frequency of a binary nobody here compiled is precisely how a good image becomes
a board that does not boot. `16MB dio 80m` and `4MB dio 80m` are offered for
when the user knows better.

The device list stops filtering by chip whenever the source declares none —
there is nothing to filter on — and the confirmation above is what covers it.

## 3. The documentation site

```bash
npm run docs                     # serve it locally, on http://localhost:7340
npm run docs -- --port 8080 --no-open
npm run docs:build               # write it as static files to site/
npm run docs:build -- --base /aether/ --repo https://github.com/avelad/aether
```

One renderer (`tools/docs/site.mjs`) produces the site two ways: `npm run docs`
serves it from the Markdown on each request, and `npm run docs:build` writes it
to `site/` for **GitHub Pages**. Its one dependency is
[`marked`](https://marked.js.org), the Markdown parser.

- **The Markdown is the source.** Each `.md` is published at the same path as
  `.html` (`docs/ROADMAP.md` → `docs/ROADMAP.html`); nothing is written back to
  the repository, and `site/` is ignored by git.
- **The home page** is a hero with the screenshots in `docs/images/`, followed
  by the repository [README](../README.md) from its first `##` section, so the
  board and app tables have one source.
- **The sidebar is [docs/README.md](README.md)'s own index**: each `## Group`
  heading and its `- [Title](file) — description` items. A document under
  `docs/` that the index does not list still appears, under *Other*, so a new
  file is never invisible. The static build writes every indexed page and every
  page they link to.
- **Links work as written for GitHub.** Relative `.md` links become pages and
  heading anchors use GitHub's slugs. Links into the code (`file.c`, or an
  IDE-style `file.c:215`) open a read-only source view at that line locally,
  and the file on GitHub in the published site (`--repo`). A link into a
  submodule under `libraries/` goes to that submodule's own repository at the
  commit this tree pins (from `.gitmodules` and `git ls-tree`), because GitHub
  serves no submodule file under this repository's URLs and the Pages build
  checks out no submodules; where the submodule is checked out, the link check
  still requires the file to exist. Images and other files the pages
  reference are copied next to them.
- **Search** (`/` to focus) runs in the browser over `search-index.json`, one
  record per heading section: full text, accent- and case-insensitive, landing
  on the section.
- **Locally, pages reload themselves** when their file changes, keeping the
  scroll position, so a document can be edited beside the browser. The local
  server binds to 127.0.0.1 only.
- Light and dark follow the system, with a toggle; the layout works down to a
  phone's width, and printing drops the chrome. Every page carries the license
  and trademark notice in its footer.

**The device page** (§2) is part of the site, at `device/`, with esptool-js
and spark-md5 copied beside it; `flasher/` is a redirect to its System tab.
It carries the site's top bar and palette, light and dark, and the docs'
theme toggle with the same stored choice, so switching on either page holds
for both; served alone by `npm run web`, its top-bar links go to the
published docs.
`--firmware <dir>` publishes a `dist/`-shaped
directory (its `manifest.json`, the parts it lists and `update.json`) as
`device/firmware/`, which is what the page writes; without it the page says
no release has been published. `--apps <dir>` makes the store's catalogue from
the `.aeapp` packages there; without it the catalogue is empty. The header and
the home page link to the System and Apps tabs.

**Publishing.** `.github/workflows/docs.yml` builds the site on every push to
`main` — every merged pull request, whatever it touched — and deploys it with
GitHub's Pages actions. It passes `--base` from the Pages configuration
(`/<repository>/` for a project site) and `--repo` from the repository itself.
For the flasher it takes the newest release that has its files attached
(`aether-flash-X.Y.Z.zip` and `update.json`; a release still being built is
skipped) and passes it as `--firmware`; GitHub serves release assets without
CORS, so they have to be on the page's own origin. The release workflow runs it
again once a release's assets are attached ([RELEASES §2](RELEASES.md)). For
the store it downloads the newest `<id>.aeapp` of each app release (`app-*`
tags) and passes them as `--apps`; `apps.yml` runs it again after publishing an
app ([RELEASES §4](RELEASES.md)). Enable
it once under *Settings › Pages › Source: GitHub Actions*.

## 4. Files

```
package.json                        new, repository root
tools/buildsys/builds.mjs           the four builds, and the two pairs they form
tools/buildsys/idf-env.mjs          §1.3, the only place that knows about layouts
tools/buildsys/build-all.mjs        the build driver
tools/buildsys/patches.mjs          tools/patches/ onto the submodules, before every build
tools/buildsys/collect-dist.mjs     flasher_args.json → dist/ + manifest.json
tools/lint/lint.mjs                 §1.6, clang-tidy on changed lines
.clang-tidy                         §1.6, the rules
tools/web/serve.mjs                 §2.1, the device page's local server
tools/web/catalog.mjs               the store's catalogue (FILE-SERVICE §7)
tools/web/public/index.html         the page: connection bar, System, Apps, Archive and Files tabs
tools/web/public/shell.js           the bar, the tabs and the update offer
tools/web/public/device.js          the page's one connection; lending it to the flasher
tools/web/public/system.js          System: installed and newest Aether, install, first install
tools/web/public/style.css
tools/web/public/flasher/i18n.js    §2.3, the six language tables
tools/web/public/flasher/app.js     flow (§2.5), devices (§2.6), writing (§2.7),
                                    URL and file sources (§2.8)
tools/web/public/store/             the Apps, Archive and Files tabs (FILE-SERVICE §7);
                                    cardfmt.js reads and writes .sub, .ir, .nfc and the indexes
tools/docs/site.mjs                 §3: rendering, index, home page, search index
tools/docs/serve.mjs                §3: the local server, source viewer, live reload
tools/docs/build.mjs                §3: the static build for GitHub Pages
tools/docs/public/app.js            search, theme, table of contents, copy buttons
tools/docs/public/style.css
.github/workflows/docs.yml          §3: publishing to GitHub Pages
.gitignore                          += dist/
```

Not `tools/build/`: this repository's `.gitignore` kills `build/` and
`**/build/` everywhere, so a directory by that name would never have been
committed.
