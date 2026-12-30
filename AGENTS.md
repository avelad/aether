# AGENTS.md — working notes for this repo

Instructions for any AI coding agent working here (Claude Code, Codex, Cursor,
Copilot, Gemini, …) and a fast orientation for people. `CLAUDE.md` only imports
this file, so there is one source: edit this one.

**Aether** is a multi-app OS/firmware (GPL-3.0) for the LILYGO **T-Display-P4** family,
on **ESP-IDF 5.5.5**. An ESP32-**P4** runs the apps on an LVGL 9.6 shell (launcher,
per-app notifications, Settings); an ESP32-**C6/C5** co-processor runs the radios
(Meshtastic, Remote ID, Wi-Fi survey). One repo builds both.

This file is the fast path. Depth lives in `docs/` — follow the pointers rather than
re-deriving. **`docs/SUPPORT.md` says what works on each board**,
`docs/internal/CHECKS.md` what is still to be tried on hardware, and the ideas for
later are GitHub issues; there is no roadmap file. The other docs hold the *why*.

## Golden rules (these override defaults)

- **Commit straight to `main` while the repo has no GitHub remote. Never create a
  branch** then. Once it is on GitHub, every change goes through a pull request,
  squash-merged: its title is the commit release-please reads, so it follows
  *Commit messages* below (`docs/RELEASES.md`).
- **Repo docs, code comments and commit messages are in English**, even when the chat
  is in Spanish.
- **Every commit subject follows Conventional Commits** — see *Commit messages* below.
- **Attribute AI help in every commit** — see *AI agent attribution* below.
- **Run `npm run lint` before every commit** that touches C/C++, and fix what it
  reports. It is clang-tidy with the rules in `.clang-tidy`, on the lines your
  change touches only, and exits 1 on any finding. Other sessions' uncommitted
  work shows up too, so restrict it to your paths:
  `npm run lint -- --diff <your paths>`. A finding that is wrong for that line
  takes `// NOLINT(<check>): <reason>`, never a bare `NOLINT` or a check turned
  off. A parse error means the file was not checked — rebuild the board whose
  `build_*/` lists it. See `docs/BUILD-AND-FLASH.md` §1.6.
- **Verify, don't assume.** "It compiles" is not evidence. Check what the user would
  actually see (simulator screenshot, on-device behavior). Never write "the framework
  can't do X" into a doc without measuring it.
- **Build warnings are work to finish.** Inspect the complete build output and fix
  every warning and error encountered in our code, including pre-existing
  diagnostics; a zero exit status alone is not a clean build. Recompile the affected
  sources with the project's compiler and flags for each affected target and confirm
  the diagnostics are gone; an incremental build that skips those sources proves
  nothing. Prefer fixing the cause; never disable warnings project-wide. **Warnings
  in `libraries/` are not ours to fix**: those are third-party submodules and trees
  vendored verbatim, so neither edit them nor add suppressions for them, and CI
  does not count them (`tools/ci/check-warnings.mjs`). A warning in our own code,
  even one a `libraries/` header provokes, is still ours. For other vendored code
  outside `libraries/`, document why a narrow suppression is valid and keep it
  local to the affected source or include. GCC can emit undefined-static-function warnings at
  end of translation unit, after an include's diagnostic pop: verify the suppression
  with a real compilation. If a fix would touch another session's in-flight files,
  leave those files untouched and report the unresolved diagnostic explicitly.
- **Read the source, not a summary.** A load-bearing claim about someone else's code
  needs the whole function, verbatim; a summarizer's "no such code" means *not
  established*, not *absent*. For how this hardware is driven, the reference is
  LILYGO's own firmware, `Xinyuan-LilyGO/lilygobox-espidf`.
- **Test expectations come from an independent reference**, never from the code's own
  output. Prefer known-answer vectors to round trips — a round trip passes when both
  ends share the mistake. Before quoting a counter as evidence, read what fills it and
  confirm it covers the thing being claimed.
- **Use the P4's hardware engines whenever they fit, with a software fallback.** Pixel
  work goes to the PPA (rotate, scale, mirror, blend, fill — `board_ppa_fit()`,
  `board_ppa_rotate()`), JPEG to the hardware codec (`board_jpeg_decode_rgb565()`),
  bulk copies to DMA/DMA2D — never a CPU loop on the LVGL task. Check the engine's
  limits (PPA output: 128-byte aligned buffer and size) and keep the CPU path for when
  it refuses. Measure what you gain: the display rotation on the PPA is ~4 ms *slower*
  per full frame but halves LVGL's load on core 0 (V1) — the win is the
  freed CPU, so say which one you measured.
- **Mock up any new screen before building it**, and **validate every UI change in the
  simulator** (screenshot, compare to the mockup). See `docs/design/`
  (**1 dp = 2 px**, so 48 dp = 96 px), `docs/sdk/` (read before writing any app) and
  `docs/BUILT-IN-APPS.md` (one that ships in the firmware).
- **Build every screen from the shared components**, as `docs/components/`
  says: which one, when, with a picture and its code. Read it before writing or changing a
  screen. No app draws its own tabs, chips, filter, sort, empty state, loading
  ring, delete question, signal, figures or colours. When none fits, extend the component or add one and
  document it there; never make a private copy. **Run `npm run lint:ui` before
  every commit** that touches an app or a text; it must print `check-ui: ok`,
  and CI runs it.
- **Docs describe the present.** What the system is, how it works, why it is
  designed that way, and what was measured (and on which board). No history and
  no test dates: no "used to", "legacy", "the old …", "now … instead of …",
  "measured on <date>", removed features, or the story of a bug and its fix —
  that is what `git log` is for. When code
  changes, rewrite the paragraph to describe the new state; do not append to it.
- **Mockups never go into the repo** — show them in the chat or keep them in a scratch
  dir; no `docs/mockups/`, no links to mock files from the docs.
- **Choose text capitalization by the field's meaning.** `os_field()` sets it by
  its kind. A textarea bound by hand does it after `os_input_bind()`:
  enable `os_input_set_autocap(textarea, true)` for human names, labels, messages,
  descriptions and other prose. `os_input_bind_multiline()` enables it by default;
  turn it off explicitly for multiline code or other literal text. Keep it off for
  passwords (including revealed passwords), URLs, email addresses, usernames,
  API keys, hostnames, paths/filenames and search queries; numeric bindings never
  capitalize. Rebinding resets the policy, so set it **after** the final bind.
  The shared input layer applies the same sentence rules to the touch keyboard
  and the accessory, including physical-only mode: the first letter at the start
  of text, after a line break, or after `.?!` plus whitespace is capitalized.
  Loaded drafts and clipboard text retain their exact case. See
  `docs/BUILT-IN-APPS.md` §Typing.
- **Probes must not block the LVGL task, and must be removed in the same session.** See
  the serial trap below — even a read-only monitor can freeze the UI.
- Don't touch another session's in-flight files. **Commit with a pathspec**
  (`git commit -m … -- <your paths>`), not `git add` + a plain commit: other sessions
  leave files staged and a plain commit sweeps them in. Check `git diff --cached --stat`
  before and `git show --stat HEAD` after (submodule pointer changes under
  `libraries/*` are usually not yours).

## Commit messages

Every commit subject is `<type>(<scope>): <summary>` — the scope is optional
but preferred. No free-form subjects ("Fix LAN diagnostics…", "Improve V1…").

- **Types:** `feat` (new user-visible behavior), `fix` (a bug), `docs` (docs only),
  `refactor` (no behavior change), `perf`, `test`, `build` (build driver, CMake,
  sdkconfig, dependencies), `ci`, `chore` (anything else: tooling, cleanup,
  vendor syncs), `revert`.
- **Scope:** the area touched, short and lower-case — an app or component without
  its prefix (`nfc`, `subghz`, `mesh`, `gatt`, `os_ui`, `board`, `coproc`, `sim`,
  `flash`, `stack`, …). Several areas: the main one, or none.
- **Summary:** English, imperative, lower-case start, no trailing period, about
  72 characters at most. The *why* goes in the body. The PR title check also
  accepts an upper-case first letter, so Dependabot's "Bump …" passes unedited.
- A breaking change (e.g. a `rid_link` change an old co-processor cannot speak)
  gets `!` after the type/scope and a `BREAKING CHANGE:` line in the body.

Example: `fix(gatt): first_chr is set by the service's first characteristic`.

**Versions are release-please's — never edit `version.txt` or
`coproc/firmware/version.txt` by hand.** The commit types above decide the bump
at release time: `fix` → patch, `feat` → minor, `!` → major; commits under
`coproc/firmware/` move the co-processor's version, all others the system's
(`docs/RELEASES.md`). Because the P4 pushes a released co-processor only when
its number differs, **a change to `rid_link` or `odid` sources must also change
something under `coproc/firmware/`** (the co-processor side of it) or the new
code ships under the old number; CI refuses it otherwise. Development builds
carry `X.Y.Z+g<commit>` and the boot sync compares those as strings, so they
reach the chip without any bump.

## AI agent attribution

We welcome contributions that were written or assisted by AI coding agents.
However, any commit that involved AI assistance must say so clearly.

Attribution is important when using agents for coding. Commits should be
authored by the human contributor and co-signed by the AI agent(s). Always use a
`Co-Authored-By` trailer in commit messages.

The format generally is:
`Co-Authored-By: <Tool Name> (<Current Model Name or Version>) <email address>`.
Substitute the actual names and versions at runtime — e.g.
`Co-Authored-By: Claude Code (Claude Opus 5.5) <noreply@anthropic.com>`.

For GitHub to link these to the correct accounts, these specific email addresses
should be used by these common models:

- Gemini (including gemini-cli and other Gemini models and agent integrations):
  `gemini-cli@users.noreply.github.com`
- Claude (including Claude Code and other integrations of Claude):
  `noreply@anthropic.com`
- Copilot (including Microsoft Copilot, GitHub Copilot, or other variations):
  `198982749+Copilot@users.noreply.github.com`
- ChatGPT (including Codex and other integrations):
  `chatgpt-codex-connector[bot]@users.noreply.github.com`
- Cursor: `cursoragent@cursor.com`
- Warp: `agent@warp.dev`

## Build & flash

Build with the Node build driver, which clean-builds
(removes `build_*/` and the `sdkconfig`, regenerating from `sdkconfig.defaults*`), so
config changes in `sdkconfig.defaults` take effect:

```bash
npm run build          # all four images -> dist/
npm run build:v1       # t_display_p4  (base: keyboard + NFC expansion)
npm run build:v2       # t_display_p4_v2
npm run build:air      # t_display_p4_air (no expansion)
npm run build:c6       # coproc, ESP32-C6
npm run build:c5       # coproc, ESP32-C5
```

For a fast **incremental** P4 build or a one-off `flash`/`monitor`, drive `idf.py`
directly. It needs the **eim** activation script (not `export.sh`, which fails on this
non-default install), sourced in the **same** `bash -c` that runs `idf.py`. Use the
**same version** `npm run build` uses — it picks the newest installed, 5.5.5 — or a build
dir it configured refuses you ("configured with .../v5.5.5/venv/bin/python"):

```bash
bash -c 'source ~/.espressif/tools/activate_idf_v5.5.5.sh >/dev/null 2>&1; \
  idf.py -B build_t_display_p4 -D SDKCONFIG=sdkconfig.t_display_p4 \
  -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.t_display_p4" build'
```

- **Per-variant flags are mandatory** (`-B build_<target>`, `-D SDKCONFIG=…`,
  `-D SDKCONFIG_DEFAULTS=…`). Never build with bare `idf.py build`.
- **Flash the P4** yourself over its port (usually `/dev/cu.usbmodem*`):
  `idf.py -B build_t_display_p4 -p <port> flash`.
- **The C6 flashes itself.** The P4 carries the co-processor image and pushes it over
  the link when its **version** differs (`os_update_boot()`, `components/os_update`). Never
  ask the user to tap a button or hold BOOT.
- **Updates from the card** are the Updates app (`docs/apps/UPDATES.md`): a P4 image is the
  combined update (it carries its co-processor), a C6/C5 image is co-processor only and
  pins it. Files are identified by their header (`components/fw_image`), never by name;
  each P4 image carries `aether_fw_desc_t` (board + carried co-processor). Rollback is on,
  so the running image must be confirmed — `os_update_boot()` does it once the shell is up.
- The website, with the device page (flasher, apps, card files) and all the
  documentation, is `npm run web` (`docs/BUILD-AND-FLASH.md` §2 and §3).
- **Flashing speed is not console speed.** On the measured V1 USB-UART bridge
  `1a86:55d3`, CLI stub writes passed through **3000000** (`idf.py -b 3000000`),
  but CLI reads above **230400** failed — on the stream's first data packet, not
  at the speed change (`flash_id` works at 3000000). A full compressed install:
  87 s at 460800, 64 s at 921600, 56 s at 3000000. The web flasher uses **921600** for P4
  stub sessions on that bridge, starting the ROM at that rate to avoid WebSerial
  close/reopen speed changes; connection fallback is 460800 then 115200. Other
  interfaces/chips and ROM-only sessions retain 115200. Do not generalize this
  to native USB, V2/AIR or co-processors without measuring. Full matrix, sample
  sizes and reproduction: `docs/BUILD-AND-FLASH.md` §2.7.
- **Verify transfers, preserve the device.** The web backup reads full flash,
  checks the stub's trailing MD5 and downloads only verified bytes. Keep hardware
  dumps out of Git. `tools/benchmark-flash-baud.py` defaults to reads; `--write`
  rewrites only its independently verified backup and restores on failure.
  Close all other serial users before a benchmark. Run
  `node --test test/flasher/serial-session.test.mjs` after transfer changes;
  rerun hardware tests before changing pinned esptool-js or the baud profile.

## Simulator & host tests

The **simulator** builds the whole UI against SDL on the host — use it for every UI
change (`sim/README.md`):

```bash
./sim/run.sh                       # build + run
./sim/build/aether_sim --smoke     # portrait+landscape regression sweep
./sim/build/aether_sim --shot <screen> /tmp/x.bmp   # screenshot a screen
./sim/build/aether_sim --audit-fonts   # every app, six languages: must print "0 bad"
```

`--landscape` shoots the other orientation, `--click <label>` presses a control by its
text before the shot, and `--panel tft` switches from the default AMOLED panel to the
other shipping screen — check both.

Host **unit tests** (logic, no UI) live in `test/host/`, run with `test/host/run.sh`.
`lv_conf.h` for host builds is generated from `sdkconfig`, not hand-written.

## Architecture (brief — see `docs/ARCHITECTURE.md`)

- **P4 = the app processor.** `main/` boots the board and the OS shell (`os_ui` +
  `os_core`); apps are components (`app_*`) gated by capabilities. The **RFAL C stack**
  and the app layer are single-owner state machines — one task drives NFC, one the UI.
- **C6/C5 = the co-processor.** `coproc/firmware/` is ONE tree built for either chip. It
  does BLE observing, Wi-Fi capture/Remote ID, OTA receive, boot-mode negotiation. Its
  only console is the link back to the P4.
- **One antenna, five radio modes** (`docs/COPROCESSOR.md` §14):
  the ears take turns; only the Wi-Fi station is exclusive.

## Repo layout

- `apps/<id>/` — external apps (Walkie): built against the app SDK, loaded from
  `/apps` on the microSD, released apart with their own release-please; they
  may call only `sdk/api_symbols.csv` (`docs/apps/EXTERNAL-APPS.md`). Writing
  and publishing one, and the API's version rules: `docs/sdk/`.
- `components/app_*` — the built-in apps. `components/os_*` — the shell/services the apps sit on
  (`os_ui`, `os_core`, `os_input`, `os_i18n`, `os_store`, `os_notify`, …).
  `components/svc_*` — background services (`svc_mesh`, `svc_scan`, `svc_gnss`, …).
- `components/board` — board HAL (display, touch, NFC, power). `BOARD_IS_BASE` (V1
  only) and the `BOARD_HAS_*` macros are **file-local to `board.cpp`**; other files
  re-derive what they need from the Kconfig target (the accessory files use
  `BOARD_HAS_EXPANSION` = any T-Display-P4, V1 or V2).
- `components/flipper_nfc` + `libraries/flipper-nfc` — the ported Flipper NFC stack
  (see NFC below). `components/flipper_subghz` + `libraries/flipper-subghz` — the
  ported Flipper sub-GHz stack (see Sub-GHz below). `components/flipper_core` — the
  Furi shim both of them stand on (threads, flags, FuriString, GPIO/SPI sentinels).
- `coproc/` — co-processor firmware. `sim/` — host simulator. `tools/buildsys/` — the
  Node build driver. `docs/` — design docs. `main/` — P4 app entry + the image descriptor (`aether_fw_desc.c`).

## Landmines (each of these has cost real debugging time)

- **ESP-IDF `xTaskCreate` takes stack in BYTES**, not words (unlike vanilla FreeRTOS).
  Dividing by `sizeof(StackType_t)` starves the task and it overflows.
- **FAT rejects `:` in filenames.** Only surfaces on hardware, never in the simulator's
  host FS. Name files with bare hex, not colon-separated.
- **FAT's rename refuses an existing target**, so replacing a file on the card has
  one way: `os_save.h` (`os_storage`). `fopen(path, "w")` over the old one, or
  `remove()` before `rename()`, loses it to a power cut. A card app uses
  `os_appdata_write()`, the same thing.
- **Big static buffers must go in PSRAM.** Tag `.bss` arrays with `EXT_RAM_BSS_ATTR`
  (`esp_attr.h`); a few tens of KB of internal `.bss` starves the boot DMA-pool
  reservation and the board crash-loops on "Could not reserve internal/DMA pool".
  **Never lower `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL`** to get past it (it is LILYGO's
  measured figure for SDIO DMA + crypto); move cold tables out with
  `main/aether_extram.lf` instead.
- **ESP-IDF allocates a DMA bounce buffer on nearly every SPI transfer, and
  panics when it cannot** (`uninstall_priv_desc()` copies from NULL). Radio
  transfers are safe because `components/radio_bus/radio_spi.c` serves them from
  a reserve: reach a radio only through `spi_device_polling_transmit()` (what
  `HardwareSpi` uses), never `spi_device_transmit()` or a queue.
- **Old and new co-processors must both speak `rid_link`.** A P4 carrying a new C6/C5
  image still has to talk to the old one long enough to push it; a link change that
  only the new side understands is a dead link mid-update.
- **LVGL containers are clickable by default and events do not bubble.** An inner
  `lv_obj_create` row inside a clickable card swallows the tap on its text; clear
  `LV_OBJ_FLAG_CLICKABLE` on inner containers, and test by clicking the label.
- **Parallel sessions share `managed_components/`.** A build of another target
  re-fetches it, so a sudden "No such file" for a managed header may be that session,
  not a real break — rebuild once it finishes before believing it
  (`docs/BUILD-AND-FLASH.md` §1.2a).
- **Never take `os_ui_lock()` from a task above LVGL's priority** (`esp_timer` is 22).
  The mutex inherits priority, so LVGL runs at the waiter's level for as long as its
  pass lasts and starves the audio tasks on its core: measured, a 1 Hz `esp_timer`
  poll that takes it drops the music for 664 ms. Use an `lv_timer` instead.
- **An LVGL layout that never settles fails silently**: it stops after
  `LV_OBJ_LAYOUT_UPDATE_MAX_PASSES` with the assert off and just costs ~0.8 s per
  relayout. Never create or delete widgets from a `SIZE_CHANGED` handler; a new
  `LV_SIZE_CONTENT` child clears the parent's flex-assigned size (`os_list`).
- **"Discarded input sections" in the `.map` is not proof of dead code** — a function
  inlined into its own file is discarded too while still used. Grep the whole tree,
  `sim/*.inc` included, before deleting.
- **GCC 14 makes an implicit function declaration a hard error even under `-w`.** A
  vendored/ported file that uses an undeclared symbol fails the build; give it the
  declaration (shim header, or `-include`).
- **Serial console (V1): the USB port is a WCH CH343 bridge (`1a86:55d3`) on UART0 at
  115200, not the P4's USB-Serial/JTAG.** Measured: **RTS asserted holds EN
  low** — the board sits in reset with no output — and releasing it boots.
  So opening the port resets the board (even `idf.py monitor --no-reset`), and anything
  that opens it and leaves RTS asserted (pyserial or node-serialport with defaults)
  keeps it in reset: captures come back empty. Use `idf.py monitor --no-reset` in a pty,
  which releases the lines. Input for a probe arrives on UART0's RX FIFO. A pty
  monitor stays attached for hours with the UI running. Keep
  log floods off the LVGL task: UART output costs ~87 µs a character whether or not
  anyone listens.
- **`uart_read_bytes()` returns only when it has the length asked for, or at
  the timeout.** Asking for a buffer's worth holds a short request for the
  whole timeout: wait for one byte, then take what is buffered
  (`filesvc_uart.c`). Above ~1 Mbaud also lower the RX FIFO threshold
  (`uart_set_rx_full_threshold`): the driver's 120 of 128 bytes leaves 27 µs at
  3 Mbaud, and long writes lose bytes (measured on V1).
- **Camera frames** go through the P4's 2D (PPA) engine at the display's *applied*
  rotation angle.

## NFC (ST25R3916 on the keyboard expansion or onboard AIR)

- T-Display-P4 **V1 and V2** use the keyboard accessory over SPI;
  `app_nfc` is `needs_keyboard` there (hidden without the accessory).
  **AIR has an onboard reader over I2C** (`0x50`, SDA 9, SCL 10, IRQ 13);
  the same app is built and registered without the keyboard gate. AIR explicitly
  initializes NFC before the UI, then sleeps it until the app requests it. The
  chip is driven from a **dedicated task calling the RFAL worker every 1 ms** (LILYGO's
  own cadence); ticking it from the LVGL timer kills B/F/V anticollision.
- **Read/write/emulate run on a vendored port of Flipper Zero's NFC stack** (same chip,
  both GPL-3): `libraries/flipper-nfc/` is **verbatim** (sync = re-run
  `tools/vendor-flipper-nfc.sh`, which also re-applies `tools/flipper-nfc-patches/`).
  `components/flipper_nfc/` is the ESP-IDF seam (Furi shim, HAL rewrite, board runners).
  RFAL still does discovery; `board_nfc` hands the chip between them. See
  `docs/apps/NFC.md`. Classic Mini/1K/4K memory emulation uses the Flipper listener and RMT
  custom-parity TX on V1/V2; AIR remains UID-only until a transparent TX route is
  verified. Full Classic memory emulation requires every block and both keys
  per sector. Card dumps use native Flipper `.nfc` version 4. Weak nested recovery solves on
  the P4 and RF-verifies candidates; hard/static-encrypted captures can require
  external calculation. Ultralight C offers an explicit read-only dictionary
  search: user keys first, then Flipper's verbatim embedded asset, with mutual
  3DES verification and same-UID activation. DESFire supports supplied-key
  D40/EV1 and AES EV2 reads, verified EV2 standard/backup writes, and read-only
  application emulation with supplied keys, including EV2First and EV2NonFirst.
  Type-4A/B NDEF and selected ISO 7816 files are readable; B keeps the owning
  RFAL worker. Host vectors pass; physical protected-content interoperability
  and on-air reader validation remain owed.

## Sub-GHz (CC1101 on the same keyboard expansion)

- V1 and V2, like NFC; `app_subghz` is `needs_keyboard`. **Landscape is its
  primary orientation** — the radio arrives with the keyboard, and the keyboard holds
  landscape.
- **Flipper Zero's sub-GHz stack, vendored verbatim** (`libraries/flipper-subghz/`,
  sync = `tools/vendor-flipper-subghz.sh`; M\*LIB comes from its own repo at the commit
  Flipper pins, because `lib/mlib` is a submodule and a sparse clone leaves it empty).
  `components/flipper_subghz/` is the seam. See `docs/apps/SUBGHZ.md`.
- **Their one STM32 file is ours: RMT replaces TIM2.** `rmt_symbol_word_t` *is* a
  (level, duration) pair, so the decoders need no conversion. Two P4 limits to respect:
  a duration field is **15 bits** (32.767 ms at 1 µs, so the end-of-transmission silence
  is *synthesised*, not measured), and RX is a transaction that must be re-armed from
  the ISR (`flags.en_partial_rx`).
- **GDO0 is a real SoC pin (GPIO 25 on V1, 30 on V2)**; the module's power and its three-way antenna
  switch (315 / 434 / 868-915) are on the XL9555. `board_subghz.cpp` derives the antenna
  path from the frequency — an app never asks for one without the other.
- **Never `DeinitCc1101`** while our driver is up: LILYGO's object owns the SPI *device*
  on the shared bus. Stop = idle + sleep. (Same trap as NFC.)
- **The CC1101's bus has no hardware CS** (`cs: -1` in the boot log, vs `cs: 27` for
  the ST25R3916): we drive its CS (GPIO 36 on V1, 31 on V2) per transfer and wait for CHIP_RDYn on MISO, the
  way `Cc1101::Transfer` does. Its reset needs the datasheet's µs delays, not
  `cc1101_reset()`'s 1 µs ones.
- **SPI2 is shared by the SX1262 (LoRa), CC1101, nRF24 and ST25R3916.** The CC1101
  and nRF24 select themselves by hand, so hold `radio_bus_lock()` from CS low to CS
  high and around every SX1262 access. Without it, a Meshtastic acknowledgement
  clocked while the CC1101 is selected rewrites its registers, and every channel
  of the analyser reads -12 dBm from then on (measured on V1).
- **`malloc` returns ZEROED memory on a Flipper** and the vendored code counts on it,
  so `libraries/flipper-subghz` compiles with `-Dmalloc=flipper_subghz_alloc`. An
  `assert()` in their driver aborts the firmware, so `flipper_subghz_chip.c` calls
  nothing that can — their tables and arithmetic, our transfers.
- Mostly **static-code** protocols are registered (`flipper_subghz_protocol_defs.c`);
  **Nice FloR-S is the exception** — it decodes from the timing stream alone, so the
  app names it and says a rolling code cannot be replayed rather than showing nothing.
  The rest of the rolling families need the Keeloq keystore, which this build does
  not carry.
- **The OOK slicer has no squelch**: with no carrier GDO0 chatters, so the worker
  applies upstream's prolong filter (< 60 µs absorbed into the previous run) and the
  recorder gates on a learned RSSI floor. Without both, recordings are noise and no
  decoder ever completes. RSSI is sampled by the worker and cached — one task owns
  the chip.
- **`.sub` is Flipper's format, for real**. `lib/flipper_format` +
  `lib/toolbox/stream` are vendored and built in **`flipper_core`**, over a Storage
  shim on stdio (`flipper_storage.c`) — there, not in either port, because both
  ports use the same symbols and two definitions do not link. A decoded
  signal is serialised **when it decodes**, not when it is saved: the decoder is a
  rolling state machine and by Save time it describes a later parcel. Any `.sub`
  becomes a pulse list — RAW timings, or the frame the protocol's encoder rebuilds
  from its key (`SubGhzTransmitter`), which is how a file from a Flipper transmits
  here. Round-tripped by `test/host/test_subghz_sub.c`.
- **The analyser** sweeps a 28-channel band plan (4 ms dwell) and ranks peaks against
  a learned floor; receiving stops while it runs. The antenna switch is on the
  **keyboard's I2C bus, shared with its expander** (a hardware I2C port), and a
  `SetCc1101RfSwitch` that fails silently
  leaves the chip tuned behind the wrong filter, so `set_antenna()` retries.
- **ADS-B on V1's SX1262** is antirez/sx1262-adsb, vendored verbatim in
  `libraries/sx1262-adsb` (sync = `tools/vendor-sx1262-adsb.sh`); the seam is
  `components/board/board_sx1262_adsb.cpp`, V1 only. Its `main/` is never on an
  include path: `radio.c` includes its own `radio_bus.h` by quotes, and ours
  (`components/radio_bus`) has the same name. TRAFFIC §8.7.
- **Build all three P4 variants** after touching `board*.cpp`: the no-accessory
  branch is `#else`d out of the V1 and V2 builds, and the V1/V2 pins differ, so a
  mistake is invisible until the other variant is built. Pins that C files carry
  as bare numbers (GDO0, NFC IRQ) are `static_assert`ed against the driver's.

## Docs index

`npm run web` serves it as the website, in three parts, all but the internal
documents:

- **Apps** — `docs/apps/README.md` lists them by category. **One page per app**:
  what it does, its limits and what it needs, for whoever uses it, and the
  technical part under `## How it works`. No app has a second document.
  `EXTERNAL-APPS.md`, how a card app is loaded, is there too.
- **Developers** — `docs/design/` (how a screen looks), `docs/components/` (one
  page per shared component) and `docs/sdk/` (writing, testing and publishing an
  app).
- **Internal** — `docs/internal/`, in the repository and not on the website:
  `MEASUREMENTS.md` (what was measured or seen on a board, and what does not
  work: read it before measuring or trying something again, and add what you
  measure) and `CHECKS.md` (what is built and still has to be tried on
  hardware). No place, serial number, cell, base, callsign, device address or
  network name goes in them. What a user would notice changes `docs/SUPPORT.md`
  too: what works on each board.
- **Project** — `docs/README.md`: `SUPPORT.md`, `REGIONS.md`,
  `ARCHITECTURE.md`, `SHELL.md`, `BUILT-IN-APPS.md`, `HARDWARE.md`,
  `COPROCESSOR.md`, `SCANNERS.md`, `WIFI.md`, `RADIO.md`, `FILE-SERVICE.md`,
  `ENGINEERING-NOTES.md`, `BUILD-AND-FLASH.md`, `RELEASES.md`, `sim/README.md`.

The pictures of the guides come from real code: an example is a function
`ex_<name>` in `sim/examples.inc`, `tools/docs/shoot-examples.sh` photographs it,
and its page shows both. Take the pictures again after changing a component
(`tools/docs/shoot-apps.sh` does the apps'). A page must be listed in its
section's index, and `node tools/docs/build.mjs --out site --strict` must print no
problem: CI runs it.

Code cites `COPROCESSOR §n` / `SCANNERS §n` by number — keep the numbering
stable.
