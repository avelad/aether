# LVGL SDL simulator — feasibility

**Status: built — see [../sim/README.md](../sim/README.md).**

**Verdict: yes, and it is worth building now.** Not because the board is late, but because
most of what this project has been unable to verify is **LVGL behaviour, not hardware
behaviour** — and that distinction has been blurred in every "not tested on hardware"
caveat written so far.

The caveat that matters in the other direction is at the end, and it is real: a simulator
can make performance and memory problems invisible.

---

## 1. What the code actually depends on — measured

Across the thirty UI components:

| Dependency | Components using it |
|---|---|
| `nvs.h` | 13 |
| `board.h` | 12 |
| `freertos/task.h`, `semphr.h` | 6 |
| `esp_timer.h` | 4 |
| `esp_heap_caps.h` | 4 |
| `esp_log.h` / `esp_err.h` / `esp_system.h` | 4 |
| `esp_lcd_mipi_dsi.h` | 1 — `os_ui`, which is the display port SDL replaces |

**Eight components have no non-LVGL dependency at all** and would compile untouched:
`app_calendar`, `app_gpsinfo`, `app_timer`, `os_clipboard`, `os_input`, `os_list`,
`os_notify`, `os_text`.

The HAL surface is **43 distinct `board_*` functions**, and the distribution is kind:
`board_sd_mounted()` alone accounts for 13 of the call sites and is a stub returning true.
The genuinely interesting fakes are the card (point it at a local directory and Files,
Gallery, Music and Notes all become real), GNSS (replay the NMEA capture already sitting in
`test/host/test_gnss_parser.c`) and the camera (a generated test pattern).

LVGL's SDL driver is **already vendored** — `lv_sdl_window.c`, `lv_sdl_mouse.c`,
`lv_sdl_keyboard.c` are in the managed component — and SDL2 is already on this machine.
Nothing needs downloading.

---

## 2. What it would settle

Every one of these is currently written down as "cannot be judged without hardware". None of
them actually needs hardware:

| Open question | Where it was raised |
|---|---|
| Does `LV_EVENT_LONG_PRESSED` reach a textarea that already handles presses? | NOTES §9 |
| Does disabling scroll hand the drag to text selection? | NOTES §9 |
| Does the continuous month scroll judder — is the offset correction exact? | NOTES-CALENDAR §1 |
| Do ten columns by five rows fit in landscape, and is `log₁₀` legible at 18 px? | CALCULATOR §4 |
| Do the Material Symbols glyphs render centred and readable at 28 px? | ROADMAP B1 |
| Does the keyboard's 42 % height actually keep the field visible in landscape? | ROADMAP Phase 1 |
| Does rotation rebuild the Calculator and Calendar keypads via `LV_EVENT_SIZE_CHANGED`? | CALCULATOR, calendar |
| Does the expression display truncate from the correct end? | CALCULATOR |

And one that has never been raised because it was never checkable: **do the six language
tables fit their controls?** Seventeen apps now carry EN/ES/FR/DE/IT/PT strings that have
never been rendered even once. German compounds are the classic overflow —
"Benachrichtigungen", "Außerhalb des Bereichs", "Rückgängig" — and a simulator makes
switching language and looking a ten-second operation.

---

## 3. What it would NOT settle — and the trap

This is the part that matters more than the list above, because the failure mode is silent.

**Performance.** A desktop CPU is orders of magnitude faster than the P4. The stopwatch's
33 ms redraw of a large label, the year view's ~380 live objects, the map's tile decode, the
Notes editor re-laying-out the whole string on every cut — all of these will feel
instantaneous on a Mac and prove nothing. Worse, they will *look verified*. The simulator
cannot tell us the frame budget is blown; it can only tell us the layout is right.

**Memory.** The host has gigabytes. LVGL allocations that would fail on the device simply
will not fail here, so the very thing that drove the switch from the 64 KB pool to
PSRAM-backed malloc is invisible.

**Touch.** A mouse is not a finger. Long-press, drag-to-select and the accent popovers are
precisely the interactions where a 1-pixel cursor succeeds and a fingertip does not. The
simulator will validate that selection *works*; it cannot validate that it is *usable*.

**Everything physical**: panel colour and contrast, the synthesised tone through the ES8311,
haptics, real GNSS, the camera, and SD insertion and removal.

**Not** the accelerometer any more, and **not** JPEG. Both used to sit in this list, and both
turned out to be here because the fake was lazy rather than because the host lacked something:

- the accelerometer stub reported a constant "flat on a table", so the Level app read a
  permanent 0° — correct-looking and proof of nothing. Two angles on the arrow keys made every
  attitude reproducible from a keypress;
- `board_jpeg_decode_rgb565()` returned `false`, so Maps could draw nothing but its built-in
  tile and the whole tile cache, LRU and pan path went unexercised. TJPGD — already vendored by
  LVGL, already compiled here — decodes it in software.

The honest difference that remains is **speed**: the P4 decodes JPEG in hardware and can take a
screenful of tiles at a pan, and this cannot. That is a performance gap, which was never
something this simulator claimed to close.

**The UI lock is real here.** `os_ui_lock()` used to be a no-op, with a comment
saying the simulator runs LVGL on the main thread. That stopped being true the
moment services got their own tasks: the FreeRTOS shim creates actual pthreads,
so `svc_timer` and `svc_alarms` call into LVGL alongside the render loop. It is
now a recursive mutex and every `lv_timer_handler()` in `main_sim.c` holds it —
which is what the device has always done, and what makes a threading bug here
mean the same thing there.

So the rule has to be stated plainly and kept: **"works in the simulator" means the layout
and the logic are right. It says nothing about whether it is fast enough, small enough, or
usable with a thumb.** Those three remain hardware questions.

---

## 4. The hazard that would make it lie

LVGL is configured here entirely through **Kconfig** — 109 `CONFIG_LV_*` entries in
`sdkconfig`. A host build needs an `lv_conf.h` instead.

If that file is hand-written, it *will* drift, and a drifted config means the simulator
silently tests a different LVGL than the device runs. The Notes selection work depends on
`CONFIG_LV_LABEL_TEXT_SELECTION=y`; if the simulator's `lv_conf.h` had it off, selection
would appear broken and the fix would be applied to the wrong problem — or the reverse, and
a feature would "work" in the simulator and be missing on the board.

**So `lv_conf.h` must be generated from `sdkconfig`, not written.** A script, run as part of
the simulator build, translating every `CONFIG_LV_*` line. That is the single most important
design decision in this whole exercise.

---

## 5. Effort

| Piece | Size |
|---|---|
| `lv_conf.h` generator from `sdkconfig` | Small, and non-negotiable per §4 |
| Host build file (CMake, globbing component sources) | Small |
| ESP-IDF shims: nvs (file-backed), FreeRTOS (pthreads), esp_timer, heap_caps, log | Medium — but bounded by the table in §1 |
| Fake `board.c` — 43 functions, mostly one-liners | Medium |
| SD → local directory, GNSS → NMEA replay, camera → test pattern | Small, high payoff |

Call it a day's work. It pays for itself the first time a UI change needs checking, which is
every future UI change, not just the current gap.

The maintenance cost is real and should be named: a second build to keep alive. Globbing the
sources rather than listing them keeps new components from silently falling out.

---

## 6. Built — what it cost and what it caught

A day's estimate held. The pieces that needed care were not the ones expected:

- The `-include` of two headers is **deduplicated by CMake**, which strands the
  second path as an input file. `SHELL:` prefixes fix it.
- `#define stat sim_stat` also rewrites every **`struct stat`** in every header
  that follows. Function-like macros only fire before a `(`, so they are the
  right shape here.
- Those macros must come **after** the system headers: macOS decorates `rmdir`
  and `rename` with `__DARWIN_ALIAS` asm labels, and a rewritten declaration
  then clashes with ours.
- The force-included header reached `sdpath.c` itself, turning each wrapper into
  a call to itself — an infinite recursion that presented as a silent hang.

It earned its keep before it even ran: the host compiler found that
`app_notes.c` calls `time()` without including `<time.h>`, which ESP-IDF had
been providing transitively. A real latent bug, fixed.

Verified so far: boot, splash, the first-boot wizard, and the shell building its
launcher with all fourteen apps registered — 81 live objects on the home screen.

## 7. Recommendation

Build it, with three rules:

1. `lv_conf.h` is **generated**, never edited.
2. It is a **UI harness**, not a device emulator. The fakes stay obviously fake.
3. Performance, memory and touch usability stay **hardware questions**, and no simulator
   result is allowed to close one of them.

Phase 5 stays blocked on the board regardless — it needs a second microcontroller. But the
seventeen apps built so far could stop being entirely unobserved before that board arrives.

---

## 8. Command reference

Every flag belongs to the binary, `sim/build/aether_sim`. `sim/run.sh` builds, makes sure
the radio bridge is up, and then execs it — **forwarding its arguments**. It did not always:
it ended `exec ./build/aether_sim` with no `"$@"`, so every flag was silently dropped and
the interactive window opened instead. `run.sh --shot ...` therefore looked like a check
that ran and reported nothing, when in fact no check had run at all. If a harness ever
prints headers and no results, suspect this shape of bug first.

Run from `sim/`. Anything that is not one of these modes falls through to the interactive
window, which never exits on its own — so a script must always pass a mode.

| Command | What it does | Exit |
|---|---|---|
| *(no flags)* | Interactive SDL window. Runs until closed. | — |
| `--frames N` | Renders exactly N frames, then reports the object count. Useful when a screen only misbehaves after its timers have run. | 0 |
| `--smoke` | Opens every registered app in portrait, then again in landscape; scrolls each; walks open→back four times; then clicks every control of every app. Reports containers with content below the fold that will not scroll. | 1 if a container is stuck |
| `--audit-fonts` | Opens every app in all six languages and checks every label resolves every glyph, including the shade and control centre, which only exist while open. | 1 if any label would draw a box |
| `--shot <app-id> <out.bmp>` | Opens one app, runs it for ~700 frames so its timers have fired, writes the frame as a BMP, and prints the deepest scroll offset, the aircraft count, the view depth and which app is actually in front. | 1 if the shell never started |
| `--shot banner <out.bmp>` | Shows a Meshtastic message banner over Home for visual review. | 1 if the shell never started |
| `--shot magcal <out.bmp>` | Opens the compass calibration card over Home, as first-run setup does; `--tap 284,776` then presses Start. | 1 if the shell never started |
| `--landscape` | With `--shot`, rotates before capturing. | — |
| `--magcal on\|off` | Runs with the compass calibrated (identity — the simulated field has no hard iron) or not, for this process only: the stored calibration is swapped in for the load and put back. | — |
| `--tilt pitch[,roll]` | Starts with the imaginary device tipped, as the arrow keys would leave it (see sim/README.md). The simulated field turns with it, so a tilted compass must still read 40°. | — |
| `--panel amoled\|tft` | Which of the two shipping screens this run is. Default **amoled** (568×1232); `tft` is 540×1168. Same as `AETHER_PANEL`. | — |
| `--tap x,y[,waitframes]` | With `--shot`: press and release at a point before capturing. Repeatable. | — |
| `--drag x1,y1,x2,y2[,waitframes]` | With `--shot`: a real finger — press, move in steps, release. A scroll cannot be tested with a tap. | — |

`--tap` and `--drag` are applied **in command-line order**, interleaved. They used to be two
phases with every drag before every tap, which sent a drag meant for a pushed view to the
list still on screen.

### What `--shot` prints

```
I shot: scroll 1984, aircraft 2
I shot: remoteid -> /tmp/a.bmp (view depth 2, showing remoteid)
```

`showing` is the only way to tell "the app opened" from "the app refused to open" — an app
root and Home are both depth 1, so depth alone cannot answer it. Apps gated on a missing
microSD, GPS switched off, or Remote ID switched off simply do not open.

### Environment

| Variable | Effect |
|---|---|
| `AETHER_SCAN_FEED` | Path to the scan feed. Default `/tmp/aether_scan_feed.txt`, which the bridge writes from this Mac's real radios. Point it elsewhere to drive the scanner apps from a fixed file — the only way to test multi-aircraft behaviour, since a real transmitter rotating through four technologies is out of BLE reach for minutes at a time. |
| `AETHER_SIM_SD` | Path mounted as `/sdcard`. Default `sim/sdcard`. |
| `AETHER_PANEL` | `amoled` (default) or `tft`. Same choice as `--panel`; the flag simply sets this, because `board_sim` and `os_ui_sim` both need the answer and the environment is the one place neither has to initialise first. |
| `AETHER_MESH_AIRTIME` | `<tx ms>,<channel ms>` — presets the fake radio's airtime this hour and its channel activity in the last minute, so the Airtime rows in Settings › Meshtastic can be looked at nearly spent or spent without transmitting for an hour. E.g. `331000,24600`. |

### Two panels, and why the default is not the one the goldens use

The board ships with either panel and **they are not the same size** —
RM69A10 AMOLED **568×1232**, HI8561 TFT **540×1168** (ARCHITECTURE §2.1). Five
per cent in both axes is exactly the margin an absolute offset eats, and the
two failures it causes are both silent: pinned to the small panel you cannot
see a layout leaving a band of dead screen on the big one; pinned to the big
one you cannot see one overflowing the small one.

So the coverage is split on purpose:

| | Panel | Why |
|---|---|---|
| Interactive, `--smoke`, `--audit-fonts`, `--shot` | AMOLED, 568×1232 | the default: what a person opens |
| `test/ui/run.sh` | TFT, 540×1168 (pinned in the script) | the goldens were recorded at that size, and a golden belongs to one panel or it means nothing |

Run the golden suite against the other panel and every scenario fails at once,
because a comparison between different sizes is not a comparison. It says so
rather than leaving you to work it out:

```
E compare: 568x1232 vs 540x1168 — different sizes, so nothing was compared (wrong --panel?)
```

Changing which panel `test/ui/run.sh` pins means re-recording every golden.

A synthetic feed must be generated by libopendroneid's own encoder, not by hand-written
bytes: hand-written bytes test the reader against the author's idea of the wire format,
which is the very thing that could be wrong.

---

## 9. The UI test harness

Everything visual in this project was verified by a human looking at a PNG. That
finds what green tests cannot — ragged columns, an icon drawn as a blank square,
a control centre that does not fit landscape — and it catches none of them a
second time. This is that, automated.

```bash
test/ui/run.sh              # check every scenario against test/ui/golden/
test/ui/run.sh --update     # accept what it looks like now
```

**`test/ui/scenarios.txt`** is one line per screen: a name, a feed, an app, the
flags to get there, and what to expect — `showing`, `depth`, `aircraft`, and
`compare`, the percentage of pixels allowed to differ from the golden image. The
threshold is per scenario on purpose: the clock in the status bar changes every
minute and a live scan list changes every second, while a settings screen should
not move at all.

A scenario with no golden image yet is **recorded, not failed** — adding one
should not mean editing two files.

**`test/ui/feeds/`** holds synthetic radio corpora, generated by
`test/ui/mkfeed.c` using libopendroneid's own encoder rather than hand-written
bytes: hand-written bytes would be wrong in the same way our reader is wrong, and
the test would agree with the bug.

| Feed | What it is for |
|---|---|
| `two` | two aircraft, 880 m apart, both airborne |
| `rotate` | one aircraft that changes address mid-flight — the table must show **one** |
| `malformed` | truncated, over-long and wrong-UUID containers — the table must show **none** |

This exists because a real transmitter rotates through four technologies every
two minutes and is out of BLE reach for six minutes in eight. Nothing repeatable
can be built on that.

### What `--smoke` asserts now

It used to assert that nothing crashed. It also checks:

- **every app has a name in every language** — an app whose `name()` returns ""
  opens perfectly, with a blank nav bar and an uncaptioned tile, and nobody
  notices in the language they read;
- **no readable label is wider than the box it sits in** — the first run found
  "Temporizador" spilling 100 px into a 96 px Home tile, invisible in English.

Icons are excluded from the second check: an icon is one glyph from the
private-use block sitting in a box measured to it, and flagging those buried the
one real finding under four false ones.

It runs on a **copy of the card**, never the card. Clicking every control means
clicking the Recorder's record button and the Camera's shutter — and the trash
that Gallery, Files, Notes and Recorder reveal behind a swipe row, which is a
button like any other. The sweep therefore both creates files and **destroys**
them. It cost a photograph off this card before anyone noticed, because a run
that quietly removes one file out of four looks exactly like a run that removed
nothing at all.

The first attempt snapshotted the file names and deleted the extras afterwards,
which only ever covered what the sweep created; nothing brought back what it
deleted. Pointing `/sdcard` at a throwaway copy (`AETHER_SIM_SD`) covers both,
and needs no list of which buttons are dangerous — a list that would go stale
the first time somebody added a delete to a fifth app. Verified by hashing the
whole card before and after: identical with the copy, changed without it.

### The host's own speaker, microphone and camera

Three things that used to do nothing now use the machine underneath, and each
falls back to doing nothing when it cannot:

| | Through | When it is absent |
|---|---|---|
| Speaker | SDL2 audio | `board_audio_play_start()` returns false, as before |
| Microphone | SDL2 capture | same, and `board_info()->has_mic` follows — it was hardwired false, so the Recorder said "no microphone" on a Mac that plainly has one |
| Camera | AVFoundation, macOS only | the viewfinder stays blank, as before |

The board's contract is unchanged: 16-bit stereo interleaved for audio, RGB565
frames borrowed from a pool for the camera. Nothing above the HAL can tell which
it is talking to.

**A scenario that hangs is a failure, not a stuck terminal.** `test/ui/run.sh`
gives every scenario 60 s (`SIM_TIMEOUT`) and reports `HUNG` if no frame comes,
then carries on with the rest. Twice a single LVGL refresh has failed to return
-- Music's cover art, then the Gallery viewer, both the same scaled encoded JPEG
-- and both times the only symptom was a simulator that had to be killed by
hand. `--smoke` cannot see this class at all: it clicks by sending
`LV_EVENT_CLICKED` to the object, so the viewer never renders a scaled frame.
It takes a real tap at real coordinates, which is what `gallery-view` is.

**Audio is shut down before the process ends.** A playback task is a detached
thread that streams until the file runs out, so exit used to find one mid-write
with CoreAudio still running, and the process simply never ended -- the
simulator "hung" and had to be killed, with nothing on stdout because `main` had
already returned. `audio_sim.c` now raises a flag that lets the streaming
threads out of the back-pressure wait, and waits a bounded 200 ms for them. It
deliberately does **not** close the devices: this links `sdl2-compat` on top of
SDL3, where a queued device owns an `SDL_AudioStream`, and SDL's own teardown
then destroys what we already destroyed -- which segfaults. Getting the writers
out is the whole job; SDL closes its own devices perfectly well.

### The host's network, reported as Ethernet

`svc_net` used to answer "no network" flatly. That exercised the offline paths
and nothing else — so the online tile fetcher **could not be run at all**, and
the network settings screen only ever showed one of its four states.

The board has exactly one wired backend, so "is there internet" and "is the PHY
up" are the same question up there. Down here the Mac may be on Wi-Fi, a cable
or a phone's hotspot, and none of that is a distinction this OS models.
Presenting whatever the host has as the Ethernet link is the only mapping that
keeps the screens meaning what they say.

It does not pretend: `getifaddrs` for the address and mask, `route -n get
default` for the gateway, and an address with no default route counts as
offline. Turn the Mac's Wi-Fi off and Maps goes back to the card — which is the
behaviour worth being able to try.

`sim/http_sim.c` implements `esp_http_client` over libcurl. The whole body is
fetched on `open()` and `read()` serves it from memory: the streaming shape of
the ESP API exists for a device with 512 KB of RAM, and a map tile is tens of
kilobytes. Certificate verification stays **on** — a simulator that skipped it
would be testing something the board does not do, and the self-check confirms an
expired certificate is refused.

**Two things to know before trusting a green tile run.** The device decodes
JPEG in hardware and `svc_tiles` rejects anything else loudly, so a PNG tile
source will fetch and then be thrown away; that is a product constraint, not a
simulator one. And what this does NOT reproduce is the device's TLS stack, its
certificate bundle, its timeouts on a flaky RMII link, or its memory pressure —
anything that turns on those is still a hardware claim.

To try it without touching anybody's tile server, serve a 256×256 JPEG locally
and point Settings › Maps at `http://127.0.0.1:PORT/{z}/{x}/{y}.jpg`. Tiles that
are not square cache fine and draw wrong, which is worth knowing before blaming
the renderer.

### MP3, with the decoder the board uses

Music's WAV path always worked here. MP3 hit a stub that reported "no frame"
forever, so half a library was silent and nothing about ID3, cover art or the
transport could be exercised end to end.

The simulator now compiles **the same vendored Helix sources the P4 runs**
(`managed_components/chmorgan__esp-libhelix-mp3`) rather than reaching for a
second decoder chosen for the host, so a file that decodes here decodes there,
with the same fixed-point rounding. The one part that cannot be shared is
`real/assembly.h`: it knows ARM, RISC-V and Xtensa and ends in `#error
Unsupported platform`, which is every Mac and every Linux box. `sim/shims/helix/`
supplies the same primitives in portable C and is force-included so the vendored
header preprocesses away. Nothing under `managed_components/` is modified, and
the device build still takes its own `__riscv` branch.

`sim/sdcard/Music` holds five fixtures, all synthesised by
`tools/gen-music-fixtures.py` so the repository ships no recording it does not
own, and so anyone can regenerate them:

| File | What it is for |
|---|---|
| `01 - Sine Sweep.wav` | the WAV path: no decoder, no tags |
| `02 - Arpeggio.mp3` | ID3v2.3, Latin-1 text, and an APIC front cover |
| `03 - Chime.mp3` | ID3v1 **only** -- the fallback at the end of the file |
| `04 - Acordeon Anonimo.mp3` | ID3v2.4, UTF-16 text, accented characters |
| `05 - Untagged.mp3` | no tags at all: the filename is all there is |

It needs `lame` (`brew install lame`).

**The camera needs an app bundle.** macOS grants camera access only to a
LaunchServices-launched bundle with a usage description; a terminal-launched
binary is refused *before the user is asked*, and the session then runs happily
delivering nothing — a black viewfinder with no error, which is the worst
failure of all. `sim/bundle.sh` builds one:

```bash
sim/bundle.sh
open -a "$PWD/sim/build/Aether.app"      # answer the camera prompt once
```

Everything automated keeps running the plain binary, because a bundle gives back
no stdout. This is the same wall `sim/bridge` hit for Bluetooth, and the same
fix.

Speaker and microphone need none of that — they work from a terminal, verified
by capturing real samples rather than by assuming.

### `--story`: one run, one device, the whole sequence

```bash
cd sim && AETHER_SCAN_FEED=../test/ui/feeds/story.txt ./build/aether_sim --story
```

It boots with an **empty sky**, then the feed arrives mid-run — "two aircraft
were heard" means nothing if they were already there before anything was
running. From there: they are announced while Home is still in front, the shade
names one, Remote ID lists all three, a row opens its detail, the Map button
leads to a card about the aircraft you came from, and the tracker watch is
running underneath.

Every other check here is a slice — a table in isolation, a screen in isolation.
**This is the only one that fails when the seams between them are wrong**, and
the seams are where this codebase has been bitten: a service nobody polled, a
notification with no path, a map card keyed differently from the list beside it.

Two things make it worth trusting:

- **Assertions are on text, not pixels.** "The detail says SYNTH-ALPHA-0001"
  survives a font change and a colour change, and still fails if the wrong
  aircraft is shown.
- **Controls are clicked by name**, not by coordinate. It used to scroll a fixed
  distance and tap a fixed point, so every assertion after it depended on how
  tall the screen above happened to be — and the aircraft with no UAS ID has a
  shorter detail, so the same tap hit the button for one and missed for the
  other.

The feed carries **an aircraft with no UAS ID**, heard only through a Location
message, on purpose. That is the case that caught out three separate screens,
and without it the story passes while the map card is keyed wrongly.

### Two harness bugs worth knowing about

Both were found by the harness on its **second** run, which is the argument for
having it:

- **`--landscape` left the device rotated.** Rotation is persisted, so the
  scenario after a landscape one started sideways and compared a 1168×540 frame
  against a 540×1168 golden. `--shot` restores it now.
- **`--audit-fonts` left the device in Portuguese.** It cycles all six languages
  and `os_i18n_set_lang()` persists. It restores it now.

A check must not change your settings.

### A landmine: airplane mode outlives the run

`sim/sim_nvs.txt` (git-ignored) persists the simulated preferences between runs,
airplane mode included. With it on, the mesh service never brings the radio up and
`--test-meshtastic` fails at its first radio step (`mesh radio starts`) with no log
line to say why — the same shape as a regression, and not one. If that is the only
failure, look for `svc airplane i 1` in that file.
