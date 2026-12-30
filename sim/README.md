# Aether simulator

Runs the real UI on this machine, over SDL2 instead of the panel.

```bash
./sim/run.sh
```

`python3 test/host/run_nfc_ui.py --shots /tmp/aether-nfc-shots` runs `--test-nfc`
on V1/V2 (both panels) and AIR (TFT), in portrait and landscape. It checks the
OS microSD gate, real launcher-label taps, optional names, rename/cancel and
persistence, memory, partial writes, failed saves, emulation and control-centre
Stop. Removing the keyboard closes NFC on V1/V2; AIR uses its onboard reader.
`--languages-only` checks the layouts and name keyboard in all six languages.
`--cancel-only` checks Back/Home during Classic reads and reopening the app.
`--classic-only` covers Mini/1K/4K geometry, full-size saved payloads, emulation
and the awake result screen. `--scroll-only` checks real touch drags on a
populated library, memory, long names and operation panels; memory pagination
and Done must be fully visible and respond to real pointer taps. Each run uses
isolated settings and storage. `--advanced-only` checks DESFire/Type-4A public
content, protected files, native saving, recovery phases and cancellation;
`--advanced-languages` repeats those checks in all six languages.

`python3 test/host/run_nfc_data.py` checks independent native Flipper NFC fixtures and
restoration policy. `run_nfc_type4.py` checks public application/file/NDEF
transcripts and ISO-DEP chaining/WTX. `run_nfc_recovery.py` checks independent
Crypto1 recovery vectors, and `run_nfc_recovery_port.py` checks nonce logs,
storage failures, dictionaries and PRNG vectors. Name-sidecar vectors also run through `test/host/run.sh`.
`run_nfc_listener.py` and `run_nfc_signal.py` cover Classic listener frames and
RMT waveforms with independent references. Command-level transport checks run
with `python3 test/host/run_nfc_transport.py`. Reader fixtures prove neither RF
behaviour nor the AIR's I2C hardware path; those need real tags and readers.

`python3 test/host/run_control.py` checks control-centre composition on V1,
V2 and AIR with both panels and orientations: real checkbox taps, handle taps
and drags, preview, immediate persistence against an independent NVS record,
reset, six-language fonts, invalid records and second-process restoration.
`--shots /tmp/aether-control-shots` captures editor and panel states outside Git.
The default set excludes Screenshot; its saved preference and hardware gate
are independent. The direct simulator entry point is `--test-control`.

`python3 test/host/run_settings_personal.py --shots /tmp/aether-personal-shots`
runs `--test-settings-personal` on both panels. It checks Home and wallpaper,
Lock screen and GNSS:
real label taps, six-language fonts and touch targets, both orientations,
PIN draft preservation during rotation, independent NVS checks, PIN mismatch
and removal validation, three-second feedback and modal teardown. Use an
isolated working directory, NVS and `AETHER_SIM_SD`; set `AETHER_PERSONAL_SHOTS`
to an existing scratch directory for screenshots. Run on both panels.

`python3 test/host/run_settings_details.py --shots /tmp/aether-settings-details`
runs `--test-settings-details` on both panels. It visits every Settings section,
Ethernet, Wi-Fi, hidden networks, network information, the connected network,
all three join forms and both databases in six languages and both orientations.
It checks 32 px margins, font coverage, text bounds, 88 px touch floors and
scroll reachability, plus explicit name/provider saves, language drafts across
rotation and expiring success feedback. The runner creates isolated storage,
NVS and Wi-Fi observations; optional captures include top and bottom states
in English and Spanish, outside the repository. USB UI tests cover V2-specific
Ethernet controls; personal Settings tests cover PIN and GNSS modals.

`--smoke` is the regression net. It runs the whole sweep **twice, portrait and
landscape**: opens every app, scrolls each one hard, walks into every subsection
it can reach and scrolls those too, then clicks every control one at a time,
walks into the Gallery and opens each image, and runs an open/back navigation
sequence.

It also checks that scrolling **works**, not just that dragging does not crash:
any container with content past its bottom edge must actually be able to reach
it.

```bash
./sim/build/aether_sim --smoke
```

`--test-traffic` checks the radar's GPS-off, acquiring and fixed states.
Real label taps in six languages and both orientations verify immediate
activation-button hiding, external GPS preference changes and rotation.
`AETHER_TRAFFIC_SHOTS` points to an existing scratch directory for captures;
use isolated NVS, `AETHER_SIM_SD` and `AETHER_SIM_STORE`, and run on both panels.

`--smoke` also checks shared text input in both orientations: all three
keyboard preferences with/without the accessory, no unsolicited focus or
virtual keyboard, lower-field visibility, numeric rebinding, virtual OK,
Escape, same-field reopening, Tab, covered views, modals, notification shade,
rotation and physical-only fallback after unplugging. It exercises the real
Wi-Fi password, enterprise credentials and the password at the bottom of the
network-information screen. Any input assertion fails the smoke run.

`--test-input` extends those checks to every field in real Settings,
Meshtastic conversations, channel names/links, node search and waypoint editors,
Notes, Contacts, Calendar, Alarms and LAN diagnostics. The smoke also exercises
the real PIN, channel and waypoint forms; `--test-input-extra` runs this subset.
It seeds fixtures: run from an isolated working directory with completed-setup
NVS and an isolated `AETHER_SIM_SD`. Set `AETHER_INPUT_SHOTS` to an existing
scratch directory to capture each state. Run once per `--panel tft` / `amoled`;
each run covers portrait and landscape. Captures stay outside the repository.

`python3 test/host/run_input.py --shots /tmp/aether-input-shots` runs the input
suite with isolated card/store/NVS fixtures on both panels and orientations.
It also checks sentence capitalization through real pointer taps and accessory
events: mixed keyboards, physical-only mode, manual case, held-key accents,
six language maps, cursor movement, deletion, literal/number/password fields
and unchanged drafts/pastes. These casing checks also run with `--smoke`.
Add `--case-only` to run just those focused casing scenarios.

`--test-os-list` checks the opt-in virtual list with 5,000 synthetic rows. It
jumps to distant indices, verifies that the corresponding row is present while
the number of mounted children stays bounded, and checks that replacing the
data set resets the scroll position. `test/ui/run.sh` runs it automatically.

```bash
./sim/build/aether_sim --test-os-list
```

`AETHER_TEST_MESH_SECURITY_ONLY=1 ./sim/build/aether_sim --test-meshtastic`
`python3 test/host/run_mesh_security_ui.py` supplies isolated stores/cards for
both panels and also checks the existing-channel AEAD switches. The direct
simulator entry point checks the production 2.8.2 authentication gates:
signed first contact, forged signatures, packet-ID reuse after rejection,
signed announcements, pairwise delivery proofs and Strict over channel AEAD.
Run on both panels. `python3 test/host/run_mesh_security.py --all` runs the
mesh host suites with independent cryptographic known-answer vectors.

`python3 test/host/run_mesh_conformance.py --shots /tmp/aether-conformance-shots`
checks 2.8 text admission, modern zero-hop envelopes, signed byte budgets,
NodeInfo response floors and peer message refusal. It runs the production
service and six-language composer on both panels/orientations; `--suite service`
or `--suite ui` selects one half.

`python3 test/host/run_mesh_discovery.py --shots /tmp/aether-discovery-shots`
checks passive preset exploration on both panels. Service cases cover pending
traffic, passive RX without chat/node side effects or ACKs, unchanged stored
settings, physical home-radio restoration, tune/restore failures, Stop,
reconfiguration, radio-off and private-channel retention on a confirmed switch.
With the harness wake lock released, the real idle watchdog checks that an
active exploration stays lit outside the app and terminal paths resume timeout.
The UI visits selection, progress, background continuation, stop/cancel,
partial/quiet results, heard detail and apply/cancel in six languages and both
orientations, checking centred action text and separated metric values.
`--suite service` or `--suite ui` selects one half. The focused flags are
`AETHER_TEST_MESH_DISCOVERY_ONLY=1 --test-meshtastic` and
`AETHER_MESH_UI_DISCOVERY_ONLY=1 --test-mesh-ui`; captures stay outside Git.

`python3 test/host/run_mesh_beacon.py --shots /tmp/aether-beacon-shots`
checks invitation transmission and UI on both panels. It exercises explicit
consent, one-shot independence, actual RF completion, zero-hop headers,
independent protobuf bytes, signing, hourly cooldown, periodic scheduling and
withdrawal after disabling or changing a key. UI checks cover My node entry,
private disclosure/cancellation, persistence and controls in all six languages
and both orientations. SFNarrow (generator override and exact slot) and off-grid
standard profiles omit the invitation section, compatible profiles restore it,
and a stale entry cannot open unsupported settings. The generator frequency
and position/telemetry opt-outs remain intact. Captures remain outside Git. The focused simulator
flags are `AETHER_TEST_MESH_BEACON_ONLY=1` with `--test-meshtastic` and
`AETHER_MESH_UI_BEACON_ONLY=1` with `--test-mesh-ui`.

`python3 test/host/run_mesh_geofence.py --shots /tmp/aether-geofence-shots`
checks the geofence codec/evaluator integration, ordinary notifications, explicit
sharing and background own-node GNSS with the radio off. It also visits zone
preferences, the geometry editor, Maps picker, tracked positions and zone map in
six languages on both panels and orientations, using isolated settings/storage.
Pure geometry, wire and capacity vectors run with
`python3 test/host/run_mesh_security.py --all` and `test/host/run.sh`.

`python3 test/host/run_mesh_config.py --full --shots /tmp/aether-mesh-config-shots`
checks the four Meshtastic sections, explicit identity Save/Cancel, status limits,
channel creation and invitation imports on both panels and orientations in all
six languages. It also checks that Settings retains radio controls and omits
position, identity, channels and duplicate alerts. Fixtures and captures stay
outside Git. The host does not establish radio behavior on a physical board.

`python3 test/host/run_mesh_telemetry.py --shots /tmp/aether-telemetry-shots`
checks opt-in defaults, each emitted protobuf field, mA/V units, the 24-hour
interval, separate device/power packets, unavailable pack current, empty
selections and cancellation of queued snapshots after disabling or changing
fields. Reception of independent uptime/power fixtures is checked with sharing
off. My node → Telemetry is exercised with real label taps in all six languages,
both orientations and both panels, including interval choices and reopening.
Direct entry points are `AETHER_TEST_MESH_TELEMETRY_ONLY=1 --test-meshtastic`
and `AETHER_MESH_UI_TELEMETRY_ONLY=1 --test-mesh-ui`, using isolated stores/cards.

`python3 test/host/run_mesh_retention.py --retention-only --shots /tmp/aether-mesh-shots`
checks 2048 node slots, loading independently written card files without chat markers,
hourly pruning with the radio off, and direct chats that survive message-ring
rollover and card reload until explicitly deleted. Both panels and orientations
use the real chat rows and swipe deletion. Omit `--retention-only` to also run
the complete Meshtastic radio/UI regression suite. Each run isolates its card,
store and NVS. The focused checks run in `test/ui/run.sh`; `--test-maps` also
checks search, selection and cross-app return for node 2048.

`AETHER_TEST_MESH_WAYPOINTS_ONLY=1 ./sim/build/aether_sim --test-meshtastic`
runs the waypoint transport and UI checks, including the map's 500 ms hold,
location confirmation, draft adjustment/cancellation and return to Maps.
Use isolated NVS/store/card fixtures as for the complete Meshtastic suite.
The hold checks use elapsed LVGL milliseconds, independent of frame rendering
speed. `AETHER_TEST_SHOTS` also captures the editor reached by the hold.

For the radio and inline node-traceroute checks alone, run
`AETHER_TEST_MESH_TRACE_ONLY=1 python3 test/host/run_mesh_retention.py --shots /tmp/aether-trace-shots`.
This uses isolated card/store/NVS fixtures on both panels. Real label taps,
both orientations and all six languages cover query, waiting, reply, folding,
timeout and cached state. Parsed outgoing port-70 requests verify that opening,
rotation, language changes and folding send nothing. Reply fields are literal
protobuf vectors, independent of our route encoder. Captures stay outside Git;
the fake radio does not establish on-air behavior.

`python3 test/host/run_mesh_gnss.py --shots /tmp/aether-mesh-gnss-shots`
checks that opening Meshtastic, channels and nodes does not request GPS, while
Pins and direct conversations do. It exercises label taps, Back, rotation,
notification entry and preference changes on both panels and orientations,
using the production GNSS supervisor and isolated card/store/NVS fixtures.
The check clears the shared warm-start linger by toggling the GPS preference;
actual receiver power follows the board stub, not a test-only app flag.

`python3 test/host/run_music.py --shots /tmp/aether-music-shots` checks Music's
real catalog/image workers, per-song known artwork, native Back and scroll
history, physical label taps, short-list drag suppression, full-screen player,
Queue/Stop/mini-player, live rotation, 5,000-track virtualization and six-language
fonts on both panels. It creates a temporary card/store/NVS and never changes
the fixture card. `test/ui/run.sh` runs it too.

`python3 test/host/run_files.py --shots /tmp/aether-files-shots` drives Files'
actual pointer events, workers and card operations on both panels/orientations.
Its temporary card has independent known bytes, collision targets, long paths,
5,000 entries, images and two distinct songs. It checks copy/move/rename/create,
confirmed deletion, selection, bounded text, native previews, media handoffs,
Back/Stop return, scroll history, rotation and all six languages. It never
mutates the fixture card; `test/ui/run.sh` runs it too. The pure operation seam
has separate ASan/UBSan known-answer coverage in `test/host/run_file_ops.sh`.

`python3 test/host/run_gallery.py --shots /tmp/aether-gallery-shots` runs the
Gallery's actual workers and widgets on both panels, in portrait and landscape.
It checks thumbnail virtualization with 5,000 images, filename taps, horizontal
swipes, vertical gesture isolation, QR visibility, transparent QR pixels,
metadata, live rotation, deletion confirmation and rapid close/reopen. Known
PNG vectors independently cover all five filters, split IDAT, palette and
one-bit row padding, 16-bit transparency and corrupt data. Viewer and More
fonts are checked in all six languages. Each run uses a temporary card, store
and NVS; captures remain outside the repository. `test/ui/run.sh` runs it too.
P4 ROM DEFLATE, JPEG/PPA performance and real memory pressure need the device;
the host substitutes zlib and the board stubs.

The runner also executes `--test-images` against the real Files, Music and Maps
clients of `image_decode`: native fitted previews and rotation, folder and
embedded MP3 PNG covers with preserved alpha, and a complete offline PNG tile
viewport. It checks the 32-request bound, UI-thread completion and cancellation
of queued/active jobs. `--suite gallery` or `--suite images` selects one harness.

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

`--test-reopen` checks what an app remembers when it is opened again
([Tabs](../docs/components/tabs.md)): the order stays, the section and the filter do not;
and that the Wi-Fi app says why its list is empty and asks for surveys only
while it is open.

`--test-waiting` checks the shared [components](../docs/components/README.md): the
ring stays hidden for its first 0.3 s, turns, fills with its figure and does not
start again on a rebuilt screen; the question before deleting calls back only on
the red button; a long name moves and a short one does not; and a radio an app
borrowed comes back without its setting having changed.

`--test-espectro` checks the CC1101 extended panorama against the
Momentum/Unleashed band limits: all 532 samples, exact endpoints, excluded
gaps, single-carrier peaks in every added interval, column taps, waterfall
aggregation and rotation in both orientations. Run with `--panel tft` and `--panel amoled`.
It also makes repeated panorama/2.4 GHz return trips in bars and waterfall
using pointer press/release events. These check exclusive radio ownership,
sheet closure, pause/resume and a 100 ms ceiling on a simulator UI pass.
That host budget is a regression guard; device latency still needs measurement.
Use an isolated working directory (NVS), `AETHER_SIM_SD` and `AETHER_SIM_STORE`.
`AETHER_ESPECTRO_SHOTS` points to an existing scratch directory for native LVGL
captures. This tests layout and logic, not RF sensitivity or device sweep rate.

`--test-subghz` covers the remote library, all three detection stages and the
RAW laboratory in both orientations. Channel acquisition includes the idle
background maximum, release/repress confirmation and a stronger fluctuating
927 MHz interferer beside a 433.92 MHz remote. It requires an isolated `AETHER_SIM_SD`
and supplies the keyboard fixture. It taps actual controls and checks A/B file
separation, rename/search/unlink, RAW preservation, fonts and pan-slider ends.
It also checks direct send without confirmation, adding a button to the selected
remote, and action visibility without scrolling before and after rotation.
Set `AETHER_SUBGHZ_SHOTS` to an existing scratch directory for each rendered
state, `AETHER_SUBGHZ_SPANISH=1` for Spanish, or `AETHER_SUBGHZ_NOISY=1` to
exercise four-preset failure and the RAW fallback. Offline decoding and `.sub`
handling are the real firmware implementations; reception is a radio fixture.

**The file service.** `AETHER_SIM_FILESVC=<path>` opens a pseudo-terminal for
the microSD file service and links `<path>` to it, so `tools/filesvc/filesvc.py
--port <path>` or the web page (through a bridge to WebSerial) reach the card
in `AETHER_SIM_SD` as they would a board's
([FILE-SERVICE §6](../docs/FILE-SERVICE.md#6-in-the-simulator)). `--click-wait
<label>` keeps trying to press a control labelled `<label>` for up to 60 s, for
a question that appears later, such as the file service's Allow (in English
NVS); it may be given up to four times.

```sh
AETHER_SIM_FILESVC=/tmp/aether-tty AETHER_SIM_SD=card ./sim/build/aether_sim \
  --shot launcher /tmp/x.bmp --click-wait Allow --settle-ms 60000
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
glyph here is an empty box on the screen there. It must print `0 bad`:

```bash
./sim/build/aether_sim --audit-fonts
```

`AETHER_SIM_BOARD=v2` or `air` changes the board identity for variant-specific
UI checks (default: V1). For example, Settings → Meshtastic must omit the
on-board/MMCX antenna selector on both. Host peripheral fixtures are unchanged;
this does not test either board's electronics.

It only sees text actually on screen during the sweep, so a string behind a condition the
simulator cannot reach still needs the rule applied by hand — see
[Typography](../docs/design/typography.md).

`--test-radio-owners` runs V1 with a simulated LR2021 (`AETHER_SIM_LORA=lr2021`,
set by the test): Meshtastic on, the Traffic tile starting ADS-B, the Meshtastic
tile and notification turning to paused, an app's sweep sending air traffic
waiting and the notice naming both, air traffic listening again when the app
lets go, the switch to FLARM and ADS-L and to FANET, and Nothing inside
Settings › Air traffic stopping it and updating the row's summary on return. `AETHER_TEST_SHOTS=<dir>` writes the shade, the
status bar and Settings; run it with `--panel amoled` and `--panel tft`.
The simulator's ADS-B replay stands in for the receiver, so this checks the
policy and the UI, not the board's 20 ms yield on hardware.

`--test-front-led` exercises the real notification store, lock and LED worker
against a simulated output. Run on V1, V2 and AIR using `AETHER_SIM_BOARD`:
V1 has no output; V2/AIR pulse until unlock, including with PIN, retain unread
cards, re-arm new messages on retained cards, ignore muted/quiet posts, handle
ring compaction and stop writing during shutdown. `test/host/run_front_led_ui.py`
runs the board/panel matrix in isolated NVS. Pulse timing and clock wrap have
independent host vectors in `test_front_led_policy.c`. This verifies state and
UI behavior, not the fitted LED or electrical I2C behavior.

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
cannot be asked for HiDPI, so its window is zoomed — and a zoomed window is a
rescaled, soft one. `os_ui_sim.c` creates the window,
renderer, texture and input itself.

On a display with no backing scale the 1:1 window would not fit, and the
simulator falls back to a scaled one — with nearest-neighbour filtering, so it
looks honestly blocky, and it says so on startup.

Rotation is in Settings → Display. The simulator resizes the display rather than
rotating the framebuffer: what the apps react to is the resolution, and rotating
the framebuffer is a display-port concern only the board can exercise.

## Two fingers

A mouse has one pointer. Hold **Alt (Option)** while dragging and a second
finger follows the pointer mirrored through the middle of the display: away
from the centre pinches out, towards it pinches in. It reaches LVGL only while
a screen has multi-touch on (`os_ui_set_multitouch()`, Maps), exactly as on the
board. Tests place both fingers with `os_ui_sim_touch2()` (`sim/maps_tests.inc`).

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
[What it cannot prove, in detail](#what-it-cannot-prove-in-detail).

## V2/AIR volume controls

`AETHER_SIM_BOARD=v2` or `air` enables the board-specific volume-key path.
The host audio backend exercises the real controls; `AETHER_SIM_AUDIO=0`
checks that unavailable audio hides the Settings volume slider and the panel.
This validates the UI, not the ES8389/ES8390 electronics.

`--test-volume` feeds raw key levels through the production recognizer and
checks repeat, touch ownership, Settings synchronization, the brightness-only
V2/AIR control centre and lateral feedback above the shade (also over Settings),
locking, screen-off behavior, six-language fonts and the five-second NVS
deadline. Run it from a scratch directory containing a seeded `sim_nvs.txt`
(`setup<TAB>done<TAB>i<TAB>1`), with isolated `AETHER_SIM_SD` and
`AETHER_SIM_STORE` directories. `AETHER_VOLUME_SHOTS` optionally names a
scratch screenshot directory. `test/host/run_volume_policy.sh` checks the
timing policy against fixed LILYGO thresholds, including tick wrap.

`--shot volume`, `--shot volume-control` and `--shot volume-lock` photograph
the actual panel, control centre and locked panel. They accept `--landscape`
and `--panel tft` like other shots. Volume shots require V2/AIR identity and
an available host audio backend. Keep these captures outside the repository.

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
worth versioning. A random blob will not do: files are identified by their ESP
image header, and one without it is not listed at all. Use real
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
| Camera | the Mac's own (below), or the still picture `AETHER_SIM_CAMERA` names; otherwise **absent** and the viewfinder stays blank |
| 2D engine (PPA) | `board_ppa_fit()` in **software**, with the device's arithmetic: contain, centre, turn clockwise. `board_ppa_rotate()` declines, so the display rotates with LVGL |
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
device. Click through language, name, time/zone, an optional six-digit PIN,
card guidance (only without a mounted card), compass calibration and final review.
Only the final confirmation marks setup complete. A reset or power-off before
that starts the wizard at language again. `sim_nvs.txt` persists the completed
settings between runs; delete it to see the wizard again.

`python3 test/host/run_setup.py --full --shots /tmp/aether-setup-shots` runs the
real first-boot screens on both panels and orientations in six languages,
checks conditional microSD routing, PIN confirmation, calendar validation and
final persistence, and starts fresh processes after interruptions at each
checkpoint. The command creates isolated NVS, store and card fixtures.
`--test-setup` is the underlying simulator mode; it requires incomplete setup.

The 868 MHz receiver is silent unless `AETHER_SIM_AIR868=demo`, which sends
constructed FLARM, ADS-L and FANET packets (not recordings);
`AETHER_SIM_AIR_LR=adsb|fsk|fanet` starts with that LR2021 choice made, so a
`--shot traffic` shows them (with `AETHER_SIM_LORA=lr2021`).

The FM radio hears a made-up band of seven stations (`fm_sim.c`, with
`AETHER_SIM_LORA=lr2021` on V1); `AETHER_SIM_FM=empty` leaves it without any and
`fail` makes the radio not answer.

Air traffic's Remote ID assertions: `--test-remoteid` checks compact counters, empty-state
copy, the nothing-listening state, stable aircraft rows and detail navigation in both orientations.
Run from `sim/`, or set `AETHER_REMOTEID_TEST_FEED` to the absolute path of
`test/ui/feeds/two.txt`. Use an isolated working directory/NVS for automated runs.

Maps assertions: `--test-maps` checks 2048 visible/selectable nodes, coincident
markers, stable controls, whole-row layers, GNSS actions and a single no-fix
notice, stale-node policy and exact
camera/zoom/selection return in both orientations. The waypoint picker checks
confirmation and Cancel/Back, touch targets, rotation, zoom anchoring and a
64-pixel drag against an independent Web Mercator longitude calculation.
It also requires the zoom
badge to be absent and the transparent distance rulers to stay bottom-right
through pinch zoom, and covers continuous pinch zoom: intermediate scales,
the anchor under the fingers, a tile-level change mid-gesture, reversal
without drift, +/− from a fractional scale, and a stalled compositor that
falls back to scaled tile widgets and resumes. `AETHER_MAPS_SHOTS=<dir>` saves
frames at 1x, 1.5x, the level change and the fallback. Level choice, hysteresis and the
PPA scale grid run in `test/host/test_maps_zoom.c`. Known-answer ground resolutions, metre/foot/mile conversions,
latitude correction and the fitted world tile run in `test/host/test_maps_scale.c`.
Camera state is read through a simulator-only seam rather than a visible zoom label.
`AETHER_MAPS_HELP_ONLY=1` selects the focused introductory-help checks: touch
pass-through, eight visible seconds with a covering-sheet pause, dismissal by
pan/zoom (including help pending behind missing tiles), persisted
completion and Back precedence for the location dialog above the picker.
It **replaces the node file**,
so an explicit isolated `AETHER_SIM_SD` and completed-setup NVS are required.
`test/ui/run.sh` creates this sandbox automatically. Use `--panel tft` and
`--panel amoled` to cover both displays. `--test-remoteid` additionally exercises
both aircraft return routes from Maps.

`python3 test/host/run_gallery.py --suite images --shots /tmp/aether-maps-shots`
checks JPEG zoom, invalid-JPEG-to-PNG fallback and rapid viewport changes on both
panels and orientations, alongside the shared image consumers. Independently
created color tiles verify the final level and encode each coordinate at z17/z18.
Every loaded tile is checked throughout zoom, pan and cancellation; its widget
and bitmap descriptor must stay stable while its neighbours load. A first GPS
fix arriving after a button zoom must retain the manually chosen camera. Thread-local
filesystem counters require zero tile-directory lookups on the UI thread during
zoom and completion. These establish scheduling and image correctness, not device
latency.

Lock assertions: `--test-lock` exercises real pointer PIN entry, wrong-PIN
feedback, optional physical entry, Home/Record interception, live arrival and
body updates, stable/stale notification identity, shade/banner privacy, three
cards and rotation with a partial PIN. It checks both orientations, with and
without `AETHER_KEYBOARD`, and the NFC accessory gate. Run once for
each panel (`--panel tft` / `--panel amoled`) in an isolated working directory
with completed-setup NVS and an empty radio feed. Preference values are restored;
test notifications and the selected foreground app are temporary fixtures.
`--shot lock --lock-pin` uses the fixture PIN `123456` and restores the stored
PIN afterwards. Isolated NVS is still recommended for screenshots and tests.

Ring assertions: `--test-ring` lets a real 1 s timer run out on `svc_timer`'s
thread, rings an alarm over it through `svc_alarms`, and presses os_ring's own
buttons: the alarm takes the screen with the timer in a chip, the timer comes
back after Dismiss, Repeat reruns the same duration, Stop and Snooze clear it,
the overtime counts, and the buttons clear §2's floor in both orientations. It
adds a switched-off alarm and removes it again; run it with isolated NVS and
`AETHER_SIM_STORE`. `--shot ring-timer|ring-alarm|ring-both <out.bmp>` photographs
the takeover, which is not an app and exists only while something rings.

Clock assertions: `--test-clocks` checks Alarms, Stopwatch and Timer on both
orientations and all six languages, with actual pointer presses. It verifies
the 88 px touch floor, unclipped text, Save without scrolling, the repeat
picker, keyboard visibility, four-angle draft preservation, save/cancel/delete,
immediate next-alarm updates, laps and pause/reopen/reset. Timer adds zero-duration
handling, presets, long-hour values, draft/deadline retention, background counting
and six-language setup/running/paused/completion captures. Timer expiry, alarm
ringing and capacity feedback must leave notification counts unchanged. Run once with
`--panel tft` and once with `--panel amoled`, from isolated completed-setup NVS,
`AETHER_SIM_SD` and `AETHER_SIM_STORE`: the suite replaces alarm fixtures.
`AETHER_CLOCK_SHOTS` saves native screenshots outside the repository.
Once a harness injects a touch, it owns pointer input for that process; native
SDL mouse motion/buttons cannot perturb scripted taps or drags. Interactive
runs keep normal mouse input. Clock coverage injects desktop motion during a
preset press to verify that isolation.

Settings assertions: `--test-settings` checks stacked sections, one/two columns,
96px rows, retained controls on live rotation, GNSS summary updates and real
pointer navigation into all 19 detail screens in both orientations.
`test/ui/run.sh` runs it for TFT and AMOLED with isolated NVS and storage.
Reset checks cover six languages, the 112 px primary action, separate 96 px
confirmation actions, cancellation, outside dismissal, reopening and rotation.
`python3 test/host/run_settings_reset.py --shots /tmp/aether-reset-shots` also
confirms actual NVS erasure and restart while preserving independently seeded
internal and microSD files. Every destructive run uses isolated storage.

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

`python3 test/host/run_mesh_paging.py --shots /tmp/aether-paging-shots` isolates
the acknowledged-page flow on both panels: real Send hold, both menu options,
explicit confirmation, silence/read/lock negative controls, sealed radio and
human receipts kept separate, three-attempt receipt exhaustion, retry, late
confirmation and persistence. Receiver captures cover six languages and both
orientations. Set `AETHER_TEST_MESH_PAGING_ONLY=1` to select the same subset of
`--test-meshtastic` manually. This is Aether's private v1 format on port 256,
not the upstream reserved `PAGING_APP` format; see MESHTASTIC §4.7.

`--test-mesh-ui` checks message actions, every emoji page, rotation, Unicode
reaction references, keyboard sequence insertion/deletion and automatic page
growth, channel creation/removal/cancellation, and invitation add/replacement
with literal protobuf vectors. It runs all six languages in portrait and
landscape. Run separately with `--panel tft` and `--panel amoled`, in isolated
working directories and cards as above. Set `AETHER_MESH_UI_SHOTS` to an existing
scratch directory to save the screens; no physical radio or camera is accessed.
Set `AETHER_MESH_UI_CHIPS_ONLY=1` to run just the checks that every section
(segmented control upright, rail sideways) and the node favourites filter are
on screen without scrolling, across all languages and both orientations.
Set `AETHER_MESH_UI_PREVIEWS_ONLY=1` to check adaptive conversation cards:
one- and two-line heights, multiline/empty/CRLF/Unicode excerpts, truncation,
mute notices, heading taps and the hairline spacing and reachability of 24
mixed rows.
This subset does not start the mesh radio. Run on both panels; screenshots
use the same `AETHER_MESH_UI_SHOTS` directory.
Set `AETHER_MESH_UI_THREAD_ONLY=1` to run only the conversation-thread checks
(also run at the end of the full suite), in Spanish and both orientations: a
120-message channel opens at the newest, another channel's message moves no
bubble, arrivals while reading are counted on the corner button, an
acknowledgement redraws in place, loading from the top keeps the read bubble
at the same pixel, and fourteen unread open at the divider. A 120-unread
fixture checks full three-digit counts on Chats, conversation cards and the
down button, centered portrait captions, and a single tap reaching the end.
Screens include `thread-far`, `thread-new`, `thread-loading`, `thread-start`,
`thread-unread`, `unread-counts` and `unread-counts-thread`.

---

## Infrared (AIR app)

`python3 test/host/run_infrared_ui.py --shots /tmp/ir-shots` runs the real app and
service against isolated cards on TFT/AMOLED, in portrait/landscape. The binary
also accepts `--test-infrared` with an isolated `AETHER_SIM_SD`. It captures known
NEC and RAW fixtures, saves grouped buttons, rotates while naming, reloads the
index, sends multi-button `.ir` records and exercises universal pause/save.
`AETHER_INFRARED_SPANISH=1` selects Spanish;
`AETHER_INFRARED_SHOTS` captures its rendered screens.

Physical RMT is the only fake: frames require explicit harness injection, and
TX still uses the real Flipper encoder. No AIR hardware behavior is established.
The app registers only with `AETHER_SIM_BOARD=air`; `--test-infrared` selects
that profile automatically; V1/V2 simulator profiles do not show it.

## What it cannot prove, in detail

The failure mode here is silent, which is why it is spelled out.

**Performance.** A desktop CPU is orders of magnitude faster than the P4. The stopwatch's
33 ms redraw of a large label, the year view's ~380 live objects, the map's tile decode, the
Notes editor re-laying-out the whole string on every cut — all of these will feel
instantaneous on a Mac and prove nothing. Worse, they will *look verified*. The simulator
cannot tell us the frame budget is blown; it can only tell us the layout is right.

**Memory.** The host has gigabytes. LVGL allocations that would fail on the device simply
will not fail here, so the very pressure that puts LVGL on PSRAM-backed malloc rather than
a 64 KB pool is invisible.

**Touch.** A mouse is not a finger. Long-press, drag-to-select and the accent popovers are
precisely the interactions where a 1-pixel cursor succeeds and a fingertip does not. The
simulator will validate that selection *works*; it cannot validate that it is *usable*.

**Everything physical**: panel colour and contrast, the synthesised tone through the ES8311,
haptics, real GNSS, the camera, and SD insertion and removal.

**Not** the accelerometer, and **not** JPEG — the simulator provides both rather than faking
them:

- the accelerometer is driven by two angles on the arrow keys, so every attitude is
  reproducible from a keypress (a constant "flat on a table" would make the Level app read a
  permanent 0° — correct-looking and proof of nothing);
- `board_jpeg_decode_rgb565()` decodes in software with TJPGD — vendored by LVGL, compiled
  here — so Maps exercises its whole tile cache, LRU and pan path.

The difference that remains is **speed**: the P4 decodes JPEG in hardware and can take a
screenful of tiles at a pan, and this cannot. That is a performance gap, which this simulator
does not claim to close.

**The UI lock is real here.** The FreeRTOS shim creates actual pthreads, so `svc_timer` and
`svc_alarms` call into LVGL alongside the render loop. `os_ui_lock()` is a recursive mutex
and every `lv_timer_handler()` in `main_sim.c` holds it — as the device does — so a
threading bug here means the same thing there.

So the rule has to be stated plainly and kept: **"works in the simulator" means the layout
and the logic are right. It says nothing about whether it is fast enough, small enough, or
usable with a thumb.** Those three remain hardware questions.

---

## Command reference

Every flag belongs to the binary, `sim/build/aether_sim`. `sim/run.sh` builds, makes sure
the radio bridge is up, and then execs it — **forwarding its arguments** (`"$@"`). A wrapper
that drops them opens the interactive window instead, which looks like a check that ran and
reported nothing. If a harness ever prints headers and no results, suspect that first.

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
| `--keyboard-portrait` | With `--shot` and `AETHER_KEYBOARD=1`: releases the accessory's landscape hold, so a keyboard app's portrait face can be captured. | — |
| `--magcal on\|off` | Runs with the compass calibrated (identity — the simulated field has no hard iron) or not, for this process only: the stored calibration is swapped in for the load and put back. | — |
| `--tilt pitch[,roll]` | Starts with the imaginary device tipped, as the arrow keys would leave it (see sim/README.md). The simulated field turns with it, so a tilted compass must still read 40°. | — |
| `--panel amoled\|tft` | Which of the two shipping screens this run is. Default **amoled** (568×1232); `tft` is 540×1168. Same as `AETHER_PANEL`. | — |
| `--tap x,y[,waitframes]` | With `--shot`: press and release at a point before capturing. Repeatable. | — |
| `--keys <text>` | With `--shot`: type on the accessory keyboard after the taps (needs `AETHER_KEYBOARD=1`). `\t` Tab, `\b` Backspace, `\B` held Backspace, `\n` Enter, `\e` Esc, `\<` `\>` `\^` `\v` the arrows. | — |
| `--drag x1,y1,x2,y2[,waitframes]` | With `--shot`: a real finger — press, move in steps, release. A scroll cannot be tested with a tap. | — |

`--tap` and `--drag` are applied **in command-line order**, interleaved, so a drag meant for
a pushed view reaches that view and not the list under it.

### What `--shot` prints

```
I shot: scroll 1984, aircraft 2
I shot: traffic -> /tmp/a.bmp (view depth 2, showing traffic)
```

`showing` is the only way to tell "the app opened" from "the app refused to open" — an app
root and Home are both depth 1, so depth alone cannot answer it. Apps gated on a missing
microSD, GPS switched off, or Remote ID switched off simply do not open.

### Environment

| Variable | Effect |
|---|---|
| `AETHER_SCAN_FEED` | Path to the scan feed. Default `/tmp/aether_scan_feed.txt`, which the bridge writes from this Mac's real radios. Point it elsewhere to drive the scanner apps from a fixed file — the only way to test multi-aircraft behaviour, since a real transmitter rotating through four technologies is out of BLE reach for minutes at a time. |
| `AETHER_SIM_SD` | Path mounted as `/sdcard`. Default `sim/sdcard`. |
| `AETHER_SIM_SD_EXFAT` | `1` with `AETHER_SIM_SD` at a path that is not there: the card in the slot is exFAT, so it does not mount and every screen says why. Formatting it in Settings › Storage makes that folder after two seconds; with `bad`, it fails. |
| `AETHER_SIM_CAMERA` | An image file the camera shows instead of the Mac's, without needing the app bundle. |
| `AETHER_PANEL` | `amoled` (default) or `tft`. Same choice as `--panel`; the flag simply sets this, because `board_sim` and `os_ui_sim` both need the answer and the environment is the one place neither has to initialise first. |
| `AETHER_MESH_AIRTIME` | `<tx ms>,<channel ms>` — presets the fake radio's airtime this hour and its channel activity in the last minute, so the Airtime rows in Settings › Meshtastic can be looked at nearly spent or spent without transmitting for an hour. E.g. `331000,24600`. |

### Two panels, and why the default is not the one the goldens use

The board ships with either panel and **they are not the same size** —
RM69A10 AMOLED **568×1232**, HI8561 TFT **540×1168** (ARCHITECTURE §2.2). Five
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

## The UI test harness

A human looking at a PNG finds what green tests cannot — ragged columns, an icon
drawn as a blank square, a control centre that does not fit landscape — but does
not catch any of them a second time. This harness does.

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

A real transmitter rotates through four technologies every two minutes and is out
of BLE reach for six minutes in eight; nothing repeatable can be built on that.

### What `--smoke` asserts

Beyond nothing crashing, it checks:

- **every app has a name in every language** — an app whose `name()` returns ""
  opens perfectly, with a blank nav bar and an uncaptioned tile, and nobody
  notices in the language they read;
- **no readable label is wider than the box it sits in** — "Temporizador" can
  spill out of a 96 px Home tile, invisible in English.

Icons are excluded from the second check: an icon is one glyph from the
private-use block sitting in a box measured to it.

It runs on a **copy of the card**, never the card. Clicking every control means
clicking the Recorder's record button, the Camera's shutter and destructive
actions in Gallery, Files, Notes and Recorder. The sweep therefore both creates
files and **destroys** them, and a run that quietly removes one file out of four
looks exactly like a run that removed nothing at all.

Pointing `/sdcard` at a throwaway copy (`AETHER_SIM_SD`) covers both, and needs
no list of which buttons are dangerous — a list that would go stale the first
time somebody adds a delete to another app. Verified by hashing the whole card
before and after: identical with the copy, changed without it.

### The host's own speaker, microphone and camera

Three things use the machine underneath, and each falls back to doing nothing
when it cannot:

| | Through | When it is absent |
|---|---|---|
| Speaker | SDL2 audio | `board_audio_play_start()` returns false |
| Microphone | SDL2 capture | same, and `board_info()->has_mic` follows it, so the Recorder says "no microphone" only when there is none |
| Camera | AVFoundation, macOS only | the viewfinder stays blank |

The board's contract is unchanged: 16-bit stereo interleaved for audio, RGB565
frames borrowed from a pool for the camera. Nothing above the HAL can tell which
it is talking to.

**A scenario that hangs is a failure, not a stuck terminal.** `test/ui/run.sh`
gives every scenario 60 s (`SIM_TIMEOUT`) and reports `HUNG` if no frame comes,
then carries on with the rest: a single LVGL refresh that never returns shows up
only as a simulator that has to be killed by hand. `--smoke` cannot see this
class at all: it clicks by sending `LV_EVENT_CLICKED` to the object, so a viewer
never renders a scaled frame. It takes a real tap at real coordinates, which is
what `gallery-view` is.

**Audio is shut down before the process ends.** A playback task is a detached
thread that streams until the file runs out; an exit that finds one mid-write
with CoreAudio running never ends, with nothing on stdout because `main` has
already returned. `audio_sim.c` raises a flag that lets the streaming threads out
of the back-pressure wait, and waits a bounded 200 ms for them. It
deliberately does **not** close the devices: this links `sdl2-compat` on top of
SDL3, where a queued device owns an `SDL_AudioStream`, and SDL's own teardown
then destroys what we already destroyed -- which segfaults. Getting the writers
out is the whole job; SDL closes its own devices perfectly well.

### The host's network, reported as Ethernet

The simulator presents whatever network the Mac has as the Ethernet link, so
the online tile fetcher runs here and the network settings screen reaches all
four of its states, not only the offline one.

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

The simulator compiles **the same vendored Helix sources the P4 runs**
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
delivering nothing — a black viewfinder with no error. `sim/bundle.sh` builds
one:

```bash
sim/bundle.sh
open -a "$PWD/sim/build/Aether.app"      # answer the camera prompt once
```

Everything automated keeps running the plain binary, because a bundle gives back
no stdout. `sim/bridge` is a bundle for Bluetooth for the same reason. For the
plain binary, `AETHER_SIM_CAMERA=<image>` stands in a still picture, delivered as
the board's sensor delivers a scene (a quarter turn that the app's mount turn
undoes); `tools/docs/shoot-apps.sh` photographs the Camera app with
`test/ui/fixtures/camera-still.jpg`.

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
**This is the only one that fails when the seams between them are wrong**: a
service nobody polls, a notification with no path, a map card keyed differently
from the list beside it.

Two things make it worth trusting:

- **Assertions are on text, not pixels.** "The detail says SYNTH-ALPHA-0001"
  survives a font change and a colour change, and still fails if the wrong
  aircraft is shown.
- **Controls are clicked by name**, not by coordinate. A fixed scroll and a
  fixed tap would make every assertion depend on how tall the screen above
  happens to be — and the aircraft with no UAS ID has a shorter detail, so the
  same tap would hit the button for one and miss for the other.

The feed carries **an aircraft with no UAS ID**, heard only through a Location
message, on purpose: without it the story passes while the map card is keyed
wrongly.

### A check must not change your settings

- **`--landscape` restores the rotation.** Rotation is persisted, so otherwise
  the scenario after a landscape one would start sideways and compare a 1168×540
  frame against a 540×1168 golden.
- **`--audit-fonts` restores the language.** It cycles all six languages and
  `os_i18n_set_lang()` persists.

### A landmine: airplane mode outlives the run

`sim/sim_nvs.txt` (git-ignored) persists the simulated preferences between runs,
airplane mode included. With it on, the mesh service never brings the radio up and
`--test-meshtastic` fails at its first radio step (`mesh radio starts`) with no log
line to say why — the same shape as a regression, and not one. If that is the only
failure, look for `svc airplane i 1` in that file.

`test/ui/run.sh` never uses that file: each test has a folder of its own with
fixed settings. A test run by hand from a folder where the first start is not
done stops after 30 s and says so (`E harness: …`).


### Live LAN discovery

The Network app's LAN and Services tabs read the Mac's real network when
Explore LAN or Search services is pressed. `lan_live.c` runs `lan_bridge.py` in
a background subprocess and publishes locked snapshots; it does no network
probing on the LVGL thread. Cancel and app close terminate that job's subprocess
group, including its ping and Bonjour queries.

Discovery uses the host interface selected by the default IPv4 route. As on the
board, the sweep is limited to the current segment and at most its /24, and the
host list stops at 128 entries. macOS `ping` triggers neighbour resolution;
`arp` supplies MACs from that interface's neighbour cache, so a cached neighbour
is not proof that a device still answers. DNS names are queried as discoveries
arrive (router first, active resolver second), while enumerated and known
Bonjour service types and SSDP/UPnP announcements are discovered concurrently.
NetBIOS queries remaining unnamed neighbours in batches, including hosts
without an ICMP reply. Name priority is DNS > mDNS > NetBIOS. SSDP friendly
name, manufacturer and model are shown separately. Only actual answers and cached neighbours are shown;
DNS records alone do not create hosts. The UI marks self and gateway, records
real ICMP response times, and uses the same vendor database as the other apps.

The helper uses Python 3 and macOS `ping`, `arp`, `dig`, `scutil` and `dns-sd`.
Its DNS-SD enumeration, NetBIOS, SSDP and XML parsers are the same C sources
compiled into P4, loaded from `libaether_discovery_wire` built with the simulator.
Service results are capped at 64, deduplicated by mDNS instance/type or SSDP
USN. Services owns its snapshot and does not mutate a concurrent LAN run.
It is independent of the Wi-Fi/BLE bridge, which serves the radios.
The Ping, Route and Ports tabs have their own diagnostic UI fixtures.

For a screenshot that waits for real discovery before capturing:

```bash
./sim/build/aether_sim --shot net /tmp/lan.bmp --click 'Explore LAN' --wait-net-scan
```

`--wait-net-scan` pumps the UI while waiting, with a 60-second limit. The scan is
started only by the explicit button click; simply opening LAN sends no sweep.


### Network discovery regression

`./build/aether_sim --test-net` automatically selects the fixed discovery corpus
and verifies name priority, SSDP metadata, protocol labels, both orientations,
overlapping LAN/Services jobs, cancellation and restart. Repeat with
`--panel tft` to cover the second panel. It sends no host-network probes.

For deterministic screenshots, set
`AETHER_LAN_FIXTURE=../test/host/fixtures/net-discovery.json` from `sim/` and use
the scan buttons with `--wait-net-scan`. This also supplies a known
IPv4 connection on an offline host. The fixture includes DNS/NetBIOS names,
SSDP friendly names and a custom mDNS service on both TCP and UDP.

The fixture tests UI and merge semantics. Actual UDP queries and HTTP/XML
retrieval are tested against independent localhost responders in
`test/host/test_discovery_live.py`, run by `test/host/run.sh`; the latter builds
the shared parser library independently of SDL. Local socket access is required.
Real device timing and Ethernet/hosted-Wi-Fi behaviour require hardware tests.
See [Network](../docs/apps/NETWORK.md) for the protocol budgets and limits.

### V2 USB Ethernet and Type-A power

`python3 test/host/run_usb_ui.py --shots /tmp/aether-usb-shots` verifies the
Ethernet detail screen on both V2 panels/orientations, English USB
phase labels, pointer-controlled Type-A power, independent Ethernet/Type-A
toggles and six-language glyphs. V1/AIR checks ensure the controls are absent.
`AETHER_USB_STATE=starting|missing|no-link|dhcp|connected|error` selects a V2-only
fixture. `bash test/host/run_usb.sh` exercises production host lifecycle and
power policy. After building all three variants, run
`python3 test/host/check_usb_isolation.py`; optional `--baseline-v1` and
`--baseline-air` compare application sizes to saved pre-change binaries.
The simulator proves neither physical USB transfers nor power.

`--test-lock` checks both information and PIN phases, real upward swipes,
physical/touch entry, Back, private notification arrivals, rotation and screen
timeout followed by touch/programmatic wake. Run on both panels with isolated
NVS/store/card fixtures. `--shot lock` captures the information phase; add
`--lock-pin` to configure privacy, `--lock-pin-entry` to swipe into the keypad,
`--lock-music` for media and `--landscape` for rotation. PIN entry captures
contain no clock, notifications or playback controls.


`python3 test/host/run_mesh_remote.py --shots /tmp/aether-remote-shots` checks
confirmed next-hop hints, immutable encrypted retries and final flooding,
directed query matching/timeouts, opt-in responses and cancellation. Its UI
pass exercises node-detail queries, nine received report types, all scalar
labels/units and the picker on both panels/orientations in six languages.
The isolated card/configuration never changes attached hardware.


`python3 test/host/run_mesh_history.py` uses separate simulator processes and
actual checkpoint files to check offline aging, conservative startup, fresh
relay/location gates, a single provisional route selection, movement while off,
unknown/delayed/rolled-back clocks, changed channels, corrupt files and failed
atomic-write recovery. Its test clock never changes the host clock. GPS is
acquired by the fixture, not by persistence. `test_mesh_history.c` also checks an
independently encoded protobuf/SHA-256 vector under ASan/UBSan. Host filesystem
checks do not establish LittleFS power-cut safety or physical RF interoperability.


`python3 test/host/run_mesh_position.py --shots /tmp/aether-position-shots`
checks channel-specific periodic/query/PKI permissions, public precision caps,
revoked prepared responses and the clock order GNSS/Internet > board/internal
RTC > mesh. Separate processes check persisted weak-clock provenance. Its UI
pass taps real labels in all six languages on both panels/orientations and
captures overview, channel and schedule screens, including long toggle text.
`--service-only` and `--ui-only` select either part. The isolated simulator clock
never changes the host clock; these checks do not prove stock-peer RF behavior.
