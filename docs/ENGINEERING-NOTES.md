# Aether — Engineering notes

> **Reasoning and lessons, not status.** What is finished and what is not lives
> in [ROADMAP.md](ROADMAP.md) and nowhere else. This file keeps the *why* behind
> decisions that were first recorded in the roadmap's running log and have no
> other home: measurements, dead ends, and the bugs that shaped a design. The
> text is kept close to how it was written at the time; where a note has since
> been superseded, the roadmap is right and the note is history.
>
> Topic documents carry their own reasoning and are not repeated here:
> [COPROCESSOR](COPROCESSOR.md), [SCANNERS](SCANNERS.md), [REMOTEID](apps/REMOTEID.md),
> [WIFI](WIFI.md), [MESHTASTIC](apps/MESHTASTIC.md), [NFC](apps/NFC.md),
> [SUBGHZ](apps/SUBGHZ.md), [ESPECTRO](apps/ESPECTRO.md), [UPDATES](apps/UPDATES.md),
> [HARDWARE](HARDWARE.md).

## Contents

1. [Memory and performance](#1-memory-and-performance)
2. [Input, keyboard accessory and shell](#2-input-keyboard-accessory-and-shell)
3. [Audio and notifications](#3-audio-and-notifications)
4. [Sensors: compass and level](#4-sensors-compass-and-level)
5. [Fonts, icons and the early apps (B1–B4)](#5-fonts-icons-and-the-early-apps-b1b4)
6. [Codes, Contacts and Calendar (C1–C4)](#6-codes-contacts-and-calendar-c1c4)
7. [The Network app](#7-the-network-app)

Moved to their topic documents: the LILYGO driver's history, the V1/V2 Kconfig
trap and the battery measurements ([HARDWARE.md](HARDWARE.md) §7–§9); the link,
the co-processor and its update path ([COPROCESSOR.md](COPROCESSOR.md)); the
scanners, GATT and the vendor tables ([SCANNERS.md](SCANNERS.md)).

---

## 1. Memory and performance

### The internal heap had 963 bytes left

**Found by measurement, fixed, measured again.** A Meshtastic message never left the device: the AES accelerator could not allocate 72 bytes of DMA descriptors. The cause was not Meshtastic — the DMA-capable internal heap was **208 KB of 224 KB allocated** across ~1350 small blocks, because `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384` sends everything under 16 KB to internal RAM and LVGL builds its whole object tree out of ~120-byte pieces. Setting it to 0 takes the free DMA-internal heap from 6.6 KB to **56 KB** and its minimum-ever from 963 bytes to 55 KB — **and halves LVGL's frame cost** (850 µs → 412 µs average, 16.3 ms → 11.5 ms worst), because the allocator had been walking three nearly-full heaps before failing over. The mesh task's stack went 8 KB → 12 KB in the same pass: its reported headroom was 648 bytes, and it had been measured before the task had ever sealed a direct message

## 2. Input, keyboard accessory and shell

### The keyboard accessory is seen at all

**It comes up.** `has_keyboard` was read from `IsTca8418Ready()` without anything ever having initialised the expansion board, so it was a status flag nobody had set — MEASURED as `kbd=0` on a device with the keyboard plugged in. `InitKeyboardExpansion()` now runs at boot, and everything on the accessory answers: XL9555, TCA8418, the SY7200A behind the backlight, and the CC1101/nRF24/ST25R3916 that share it. **Detection is a GPIO, not a guess**: the accessory pulls the TCA8418 interrupt up and the mainboard pulls it down, so the line reads high only when something is attached — hot-plug is what the hardware was built for, and Settings › Keyboard polls it once a second. The backlight is a real PWM (LEDC timer 1, separate from the screen's timer 0), remembered in `os_power` because the level cannot live on a board that can be unplugged. **Left: detach detection — INT is also the TCA8418's active-low interrupt, so a low reading is "absent OR a key is waiting" once the matrix is running**

### The keyboard types, and turns the screen

**On the board, unverified under fingers.** The matrix is drained on a 20 ms LVGL timer and typed into the SAME field the drawn keyboard is bound to — one answer to "what has focus", not two. Shift, Caps and Fn are resolved in `board_read_key()` so no caller keeps its own copy of that state; the second legend on a key is a different character, not a capital, so Fn skips the case pass. The **logo key goes Home and the microphone key opens the Recorder**, handed to os_core through a callback because os_core already requires os_input. Which keyboards are allowed is a setting — on-screen / physical only / both — enforced at `show_kb()`, the one place the drawn one goes up. And **the accessory turns the screen 90°**, through `os_ui_rotation_override()` rather than the stored angle, so unplugging gives back whatever the person had chosen; on by default, switchable, because a keyboard left on a desk is a reason to want it upright. Five defects came back from the first hand on it and are fixed: the keyboard's own backlight follows the screen off and on; a key counts as activity and wakes a dark screen while typing nothing (the idle clock only ever watched the touchscreen, so the display timed out mid-sentence); the cursor is drawn — the default theme was drawing none, so a focused empty field showed nothing at all; Backspace and the arrows auto-repeat when held; and Tab moves to the next field, which needed a group. **The group is now the truth about focus**, because a form arrives with its first field focused by LVGL while `lv_keyboard` is bound to nothing, and reading only the keyboard typed into a field that was visibly waiting. `--keys` in the simulator types on the physical keyboard (`\t` Tab, `\b` Backspace, `\B` held), which is what proved all of it. A second round from the board: **Tab did nothing** because `apply_key()` returned early when no field was focused — the one key whose job is to GIVE a field focus was behind that guard; **the lock screen takes the PIN from the number row**, through a key sink that claims every key while it is up (a lock that let the logo key reach Home would not be a lock); and **the camera's quarter-turn is not a constant** — 90 and 270 both make a portrait frame landscape and which lands upright flips with the canvas, which is why the preview came out upside down under the keyboard. **Left: a real hand on the keys; arrows moving focus between widgets rather than only within a field; and the camera at 180/270, which nobody has held**

### The keyboard's three LEDs are the OS's

**Seen on the board (V1), all three modes.** They were three manual switches in Settings › Keyboard. Now `os_kbdled` drives them from its own task (25 ms, never the LVGL task — the XL9555 sits on the bit-banged bus shared with the key matrix and the CC1101's antenna switch), writing only on a change and backing off 1 s after a failed write. Settings offers a mode, with a colour legend under it: **Radio activity** (default) — green = NFC, red = Sub-GHz, orange = 2.4 GHz; solid while the chip listens, a 100 ms wink per event (card read, write finished, signal decoded; at most one per 500 ms, so a held remote flickers instead of going dark), 5 Hz blink while transmitting (Sub-GHz replay, NFC emulation), held ≥ 600 ms so a short replay is still visible. **Keyboard state** — green = Caps Lock, red = Fn held, orange = Alt held. **Off.** All three go dark with the screen, like the backlight. The radios expose `board_*_activity()` (state + a free-running event count) and `board_keyboard_modifiers()`; the policy is pure and host-tested (`test/host/test_kbdled_policy.c`). Checked on a V1 by hand: each radio's LED, the winks, the TX blink, the modifiers, and dark with the screen.

### Home fits the screen it is on

**Measured both ways.** Home was 4 columns by 6 rows because that is what fits in portrait, and sideways it kept them: three rows of icons, two rows of names, and **the third row of names off the bottom of the screen**. The page has a vertical scroll for exactly that and it did not save it — a scroll you have to discover is not an answer to content that looks broken at rest. A page now holds what the page can SHOW: cell size is §2's touch floor, margins are §6's, and the rest is division against the measured pager. Portrait comes out 4×6 and nothing moved; landscape is 9×2 and the overflow becomes a second page, which the pager already carried. **And the rounded corners are the shell's problem, not each app's**: `make_view_root()` keeps content `OS_SAFE_CORNER` off both ends of the long axis when the display is turned, because Home hides the navigation bar and the bottom corners then have app content in them. The 20 px is a judgement made by looking, not a measurement — it is one constant, in os_metrics, for whoever measures the glass properly

### A permission an app can ASK for

**Built, and Maps is the case.** `os_app_t` had one kind of gate: dimmed tile, refuses to open, sent Home if it goes off underneath. Maps carried `.needs_gps` and so refused to open a map that works — it draws tiles from the card, pans under a finger and plots the aircraft Remote ID hears, none of which is a position of its own. `.wants_gps` opens either way and hands the explaining to the app: an amber chip in the corner while the receiver is off, the locate button visible-but-dimmed, and a sheet on either that switches it on. The test for which kind to use, and what an app owes in exchange for opening, is in [APP-PATTERN §gates](APP-PATTERN.md)

### The install curtain

**Built.** A co-processor firmware write is the one thing in this OS that must not be interrupted, and it used to be a progress bar on a screen a back gesture could leave. `os_busy` covers the panel from the top layer: it outlives the screen that started it, swallows every touch, refuses the power menu and holds the screen awake, and it says in six languages what happens if the power goes. Verified in the simulator — taps on the back rail during a write do nothing, and the curtain lowers by itself when the slot has flipped

---

## 3. Audio and notifications

### A notification could skip a song

**Fixed, and it was the notification sound's own fault.** There is one ES8311 and one I²S channel. `board_audio_play_start()` disables the channel to retune the clock and `board_audio_play_stop()` puts the codec to sleep — do either under a track and the music task goes on handing samples to a channel that is not running, which does not fail: it races through the file in silence and the player advances. `os_audio`'s own header had promised since the day it was written that "if the codec is busy the tone is skipped rather than fought over", and nothing checked. It checks now (`board_audio_play_open()`), an alarm is still allowed to take the codec, and `svc_alarms` asks the player to stop first so what it takes has already been given up

### Notifications had no sound at all

**Found and fixed.** Three ringer modes were offered in Settings and in the control centre, `os_audio_alert_start()` existed, and the only callers of it were the timer and the alarm clock — so "Sonido" and "Vibración" were the same setting for every notification this OS produces. Notifications now chirp once (`os_audio_notify()`: one burst of two, against the alarm's twelve, because a message is not something to be dealt with). And a **fourth mode**, which is only expressible now that the sound and the buzz ask the ringer separately: sound + vibration, sound only, vibration only, silent. The order the four are read in is not the order they are stored in, and never can be — the numbers are on disk

### The music transport row was off-centre

**Fixed.** Stop was a sixth control bolted onto the left of a row that is a symmetry — skip, step, PLAY, step, skip — so the play button sat thirty pixels right of centre and disagreed with the mode row underneath, which is centred. Stop moved to the mode row, where it belongs: everything in the transport row moves the position within what is playing, and stop is not a position. And repeat-one fits inside its button now: `⟳1` was spilling out of both sides of a circle sized for one glyph, because the theme's default button padding was eating the whole budget — these are glyphs in the middle of circles, and the circle is the padding

---

## 4. Sensors: compass and level

**Compass and Level rebuilt on LILYGO's official method (2026-09-30)**, from
`lilygobox-espidf` 5db8622 (their compass app with calibration). What changed, and
what is and is not verified:

- **One motion frame per board, in `board.cpp`.** `board_read_motion()` replaces
  `board_read_mag`/`board_read_accel`: accelerometer, gyroscope and magnetometer in
  the accelerometer's own right-handed frame, with LILYGO's magnetometer alignment —
  V1 ICM-20948 `(x,−y,−z)`, V1 QMI8658+QMC6309 as-is, V2 BHI260AP+QMC6309 `(−y,−x,z)`,
  AIR BHI260AP+QMC6310N `(x,y,−z)` (the BHI rows carried back from LILYGO's mirrored
  frame). **The old V1 mapping `(y,x,−z)` was the MPU-9250's**; a 90° "case offset"
  hid it while the device lay flat, and it cost up to 21° at a 10° tilt. Flat, the
  new V1 row reproduces exactly the bearings measured against a phone, so the offset
  is gone. **The gyroscope is read on all four IMU variants now, and the AIR's IMU and
  magnetometer are wired for the first time.** V2/AIR rows are LILYGO's, unmeasured here.
- **`svc_motion`**: a 50 Hz task (off the LVGL task) running LILYGO's quaternion
  fusion (`mag_fusion.c`: gyro-integrated, gravity at 2.5 rad/s gated to ±0.2 g,
  field correcting yaw only with a 0.6 s time constant) and their calibration
  (`magcal.c`: axis-aligned ellipsoid, offset + per-axis gain, RMS ≤ 3 %, 3-D
  coverage, four stable checks, 60 s timeout). Stored as frame 4 in NVS
  `compass/cal`, so every older calibration is discarded and must be redone.
- **The calibration card** (still opened from first-run setup and Settings ›
  Sensors) teaches the tumble with LILYGO's tilt ring; turning flat on the table is
  now refused, since it cannot pin the vertical offset. The Compass corrects for
  the display rotation; the Level reads the fused gravity instead of raw samples.
- **Verified:** host tests (`test_mag_fusion.c`: handedness, tilt to 60°, face down,
  gyro sign, jolts; `test_magcal.c`: recovery within 3°, flat turn, still device,
  the desk sweep and a passing magnet refused), all three P4 builds, and the
  simulator (a tilted device keeps its bearing). **Not verified on hardware:** the
  V2/AIR axes, the gyro signs on each part, the rotation correction's sign, and the
  Level's two `SIGN CHECK` sites (unchanged: its frame is still the accelerometer's).

---

## 5. Fonts, icons and the early apps (B1–B4)

### B1 — Review every app icon
The Home mockup made it obvious: **Files and Maps were indistinguishable** — same
`LV_SYMBOL_DIRECTORY`, same `0x2f9e44`, the identical hex. Three further pairs shared a
glyph and were told apart only by colour. Root cause: LVGL's built-in symbol set is far
too small for the app count.

Fixed by baking our own icon font from **Material Symbols Outlined** (Apache-2.0, GPL-3
compatible): `aether_icons_28` for the 66 px launcher tile and `aether_icons_20` for the
38 px notification badge — two faces because LVGL fonts are fixed-size bitmaps, not
scalable. Sixteen glyphs, +6.7 KB in the image. Every app descriptor now carries a unique
glyph; only **Maps changed colour** (`0x2f9e44` → olive `0x6a9e1f`).

Five glyphs are **reserved ahead of their apps**: Calendar, Notes, Calculator, Remote ID
(`radar`) and Meshtastic (`chat`). The Calculator in particular has no analysis and no
phase — it is an icon for an app nobody has agreed to build yet.

`tools/gen-fonts.sh` is the reproducible record: glyph table, codepoints, both sizes, the
post-generation include patch and the header. Previously the only trace was the `Opts:`
line lv_font_conv leaves in the generated `.c`.

> **Licensing defect found while doing this — since fixed.** `aether_font_16.c`,
> the UI text font, had been generated from `/Library/Fonts/Arial Unicode.ttf`, a
> proprietary Monotype face shipped with macOS: its bitmaps were being
> redistributed in this GPL-3.0 repo with no licence to do so, and the build only
> reproduced on a Mac that had that file.
>
> It now comes from **Roboto** (SIL OFL 1.1), checked into
> `components/assets/fonts/` so the build needs no network and no system font.
> The replacement was chosen by measuring rather than by eye: at 16 px Roboto is
> **0.9% narrower** than the Arial it replaces, so nothing that fitted before can
> overflow. DejaVu — already in the tree, and the obvious lazy choice — measured
> **11% wider**, and 14% on German compounds, which are the tightest strings we
> have. The regeneration also added the typographic punctuation that was missing:
> the em dash had been rendering as an empty box on the Home warning banner.

### B2 — Calendar and Notes
Requested as the next build item, **ahead of Phase 5**. Process agreed with the user:
**Functionality analysis first, validate, only then implement.** Analysis lives in
[apps/README.md](apps/README.md); no code starts until it is validated.

**Calendar is done** — three levels (years / year / month), no events, with a continuous
vertical month scroll and `cal_dates` host-tested underneath. It does not use `lv_calendar`
after all: the year level needs twelve mini-months the widget cannot draw, and rolling our
own also makes the first day of the week a runtime locale rule instead of LVGL's
compile-time constant. **Notes is done too** — see [apps/README.md](apps/README.md). It brought three OS-level pieces with it:
`os_text` (UTF-8 index arithmetic, host-tested, because LVGL reports selections in character
indices and slicing those as byte offsets corrupts accented text), `os_clipboard` (neither
LVGL nor this OS had one), and `os_input_bind_multiline` + `os_input_hide` — the keyboard had
no newline key at all, since every field before this one was a single line.

> **Notes was redesigned against UI-DESIGN on 2026-09-11**, after the whole app
> was photographed in both orientations. Six things the pictures showed, and the
> pictures are the reason each was believed: the editor drew prose at 16 px while
> its own list had already moved to `body`-26; sideways it set a ~135 character
> line, because nothing capped the width; the delete box was hand-built on the
> app root, so it had no scrim — the editor behind it stayed live — and §15's
> grep gate could not see it, since that gate looks for `lv_layer_top()`; the app
> drew its own 38 px back button with the shell's 96 px one below it; a row spent
> two lines saying a title and a date and nothing about the note; and there was
> no way to find a note at all.
>
> It is now one column at **90 % of the available width** in both orientations
> (measured off the root, so the landscape rail is accounted for), `body`-26 in
> the editor, the delete through `os_modal`, the editor a **pushed view** so back
> and the edge swipe are the shell's, rows showing the first line of the body and
> a relative time, and a search field. The design was built in LVGL and validated
> in the simulator *before* it was written here — three of its bugs were caught
> that way, and one of them (an `LV_SIZE_CONTENT` wrapper around a
> `LV_PCT(100)` textarea, which LVGL resolves to 5264 px rather than to an error)
> was invisible in every screenshot and only `--smoke` could see it.

Decisions already taken: user data on the **microSD** (so Notes is SD-gated and no internal
filesystem is needed), **Calendar v1 carries no events** — a date viewer only, which drops
storage, reminders and recurrence from scope — and **provisional icons now**, with the full
review deferred to B1. Remaining risk is concentrated in one place: **multi-line text entry
has no caller anywhere in the tree**, so the note editor cannot be sized from the code.

### B3 — Calculator
Basic and scientific, four layouts, modelled on iOS. Analysis and the two departures from
it in [apps/README.md](apps/README.md).

- `calc_engine` — a recursive-descent evaluator with **no LVGL and no hardware**, so it is
  host-tested: precedence, associativity, angle modes, factorial and percent, the y-th
  root, malformed input, formatting. Around 60 assertions in `test/host/`, joining the GNSS
  parser as the only things in this repo verifiable off-device. The tests earned their keep
  immediately — one caught `strtod` happily reading `0x10` as hex through a guard whose
  comment claimed it could not.
- `app_calculator` — three key tables (4×5, 5×4, 6×5 plus its `2nd` variant) rearranged per
  orientation, not reflowed; session-only history in RAM; memory register; Deg/Rad/Grad.
- Keypad faces subset from **DejaVu Sans**, already vendored by LVGL with its licence. This
  avoids widening the Arial-Unicode-derived text font, which would have deepened the
  licensing defect B1 turned up.

---

### B4 — Drag to rearrange the Home
The order shipped today is grouped by purpose and fixed in `app_main.c`. It is a
guess about how one person uses one device, and the honest answer is to let the
user place the icons — which also makes the initial order matter far less.

Real work, not a tweak: a long press to pick a tile up, a moving gap so the row
reflows under the finger, dropping onto a slot, and the order persisted in NVS
keyed by app id (never by index — apps get added). The launcher currently walks
`os_app_at()` in registration order; that becomes a stored permutation with
unknown ids appended, so a firmware update that adds an app does not scramble
what the user arranged.

Worth doing after hardware, not before: dragging is exactly the interaction a
mouse validates badly and a thumb decides.

> **Built** anyway, on request. The mechanics are verified by driving real
> drags in the simulator — a tile moves slot, the arrangement survives
> reopening, a stored order naming apps that no longer exist is skipped and one
> missing newly-added apps appends them rather than scrambling. What is NOT
> verified, and what the caveat above was about, is whether the long-press
> threshold, the 1.1x lift and the slot-snapping *feel* right under a thumb.
> That is still a hardware question.
>
> Three LVGL behaviours had to be suppressed for a drag to survive at all, none
> of them obvious: the grid scrolling instead of the tile moving, the scroll
> CHAIN handing the press to an ancestor after three pixels, and — past 50 px —
> the movement becoming a gesture that bubbled to the shell, where a rightward
> flick means "go back" and rebuilt Home mid-drag.

---

## 6. Codes, Contacts and Calendar (C1–C4)

Four rounds, agreed 2026-08-03. Reading and writing 2D codes, and the two
personal-data apps that make a scanned code worth something.

**The library is ours on purpose.** `components/codes/` rather than a vendored
QR decoder, because the intent is to grow into 1D barcodes and possibly Data
Matrix, and the parts that would be shared are exactly the parts a QR-only
dependency hides: adaptive binarisation and GF(256) arithmetic are roughly 40%
of a barcode reader, and payload parsing does not depend on the symbology at
all. Adding EAN-13 afterwards should be one file, not a project.

The two halves are not the same size. The encoder is ~800 lines, deterministic,
and verifiable against any phone. The decoder is ~1800 plus real tuning, and is
the only part that needs photographs to be believed. Hence the split below.

**Nothing a code says is ever executed on its own.** A code describes something;
what happens next is always an explicit tap. This is not only a safety position:
there is no browser here, so a URL could not be opened even if we wanted to.

### C1 — Generate
`components/codes/`: `gf256.c`, `qr_encode.c`, `payload.c`. QR model 2, versions
1–20, all four error-correction levels, numeric/alphanumeric/byte modes.

Three places to share from, and no more: a Wi-Fi network from Settings (you type
the password — the device does not know it), a note, and the GNSS position as
`geo:`. One shared code view, screen brightness raised while it is open and
restored on the way out.

**Capped at version 20** — about 660 bytes in byte mode at ECC M. On a 540 px
screen that is 5 px per module, which any phone reads. Version 40 would hold
1273 bytes at 2.8 px per module, which is a lottery. A note longer than the cap
says so instead of drawing something unreadable.

Built and verified. The encoder was judged by macOS's Vision detector — 62
symbols, four correction levels, three modes, seventeen versions, all read back
byte for byte, with a deliberately corrupted table entry as the control. All
three sharing points work end to end: the code is read back out of the
simulator's own framebuffer, so what is verified is what reaches the panel, not
what the encoder believed it produced.

`os_codeview` draws the symbol at exactly its final size rather than scaling an
image — LVGL's transform interpolates, and an interpolated QR is a blurred QR.
It raises the panel with `board_set_brightness()` and NOT
`os_power_set_brightness()`, which persists: turning the screen up to be
photographed must not rewrite the user's preference. It takes a wake lock for
the obvious reason.

### C2 — Read
`bitmap.c`, `qr_detect.c`, `qr_decode.c`, plus the payload types.

Camera scans whenever it is open, four times a second, **on its own task** — a
scan must never run on the LVGL thread. The Gallery scans the RGB565 buffer the
viewer already decodes, so it costs nothing extra there. One code goes straight
to its information; several go to a list first.

One information view with nine faces: Wi-Fi, location, link, text, long text,
contact, event, phone/SMS, and unrecognised — which is the common case in the
wild and gets shown raw rather than guessed at. Actions that this device cannot
perform are visible but off, **with the reason written on the button**, because
a touch screen has no hover to hide an explanation in.

The link screen separates the host from the rest of the address and colours it.
A QR is unreadable to a person, so the destination is the only defence against a
code stuck over another one; it is the reason `open` would not exist here even
with a browser.

Also in this round: `app_notes_create(text)`, so reading a code can end in
something saved rather than only copied.

**Test corpus comes from C1.** Our own encoder generates the QRs, and rotation,
perspective, blur, noise and low contrast are applied to them. Reproducible, and
ships no third-party images — the same rule as the Music fixtures. It proves
synthetic robustness and *not* real photographs; only the board closes that.

**Not supported, deliberately:** Micro QR, Kanji mode, QR model 1, Structured
Append, and Data Matrix / Aztec / PDF417.

**Where it stands.** `test/host/test_codes_corpus.c` scores the corpus on every
host run, with floors that only go up. Through `codes_scan_rgb565`, which is the
entry point the camera and the Gallery's JPEGs call, the reader decodes **all
165** corpus images, the three with no code included (it reads nothing there).
Through `codes_scan_gray` (the Gallery's PNGs) it decodes **164**; the miss is a
noisy one, and it is not luck — 5-6-5 quantisation rounds the luma to six bits
and that is enough to stop per-pixel noise breaking the finder ratios.

Clean, rotated by 7 degrees, rotated by 90, blurred, dimmed, lit by a gradient,
small at three pixels a module, noisy, and all 18 strong-perspective images read.

The last one in was `long_e3_persp`: version 12, 65 modules at 6.4 pixels a
module, under the full keystone. Its size and finders were right, but the map
from three finder centres and a fourth corner fitted to grid sharpness put the
far modules near four pixels out. The corpus's keystone is a pure projection,
so one homography *can* describe it; what was short was measured points. Now,
when a located symbol still fails, `qr_piecewise` measures its alignment
patterns (six on version 12) from near to far -- each searched within three
modules of the prediction by matching the 5x5 bullseye on a quarter-module
lattice, and each found one refitting the map by least squares over every
point so far, so the next prediction walks out on measurements instead of
extrapolating from one corner -- then samples each cell of the pattern lattice
through its own homography. Traced on that image: the first map put the three
far patterns three to five modules out; the walk found all of them.

**The Gallery reads codes and the information view is built.** Opening a photo
scans the RGB565 the viewer has already decoded -- so it costs nothing extra --
and a banner appears over the picture naming what was found. `os_codeinfo` is
one screen for all nine payload types, with the actions this device can honestly
perform and the ones it cannot shown off with the reason written on the button.
`os_notes_import` puts text into Notes from anywhere in the OS.

**The camera scans the preview**, on its own task at four scans a second. It has
to be a task: a scan is tens of milliseconds against a 30 fps preview, so doing
it in the UI timer would drop every third frame. The scanner copies the newest
frame under the lock and scans the copy — the capture task rewrites the shared
one thirty times a second, and a scan reading it in place would see half of two
frames. Same banner as the Gallery, same rule: nothing is ever acted on, the
banner says what was found and waits to be pressed. It clears after eight empty
scans running, because a code at arm's length drops out for a frame whenever the
hand moves and a banner that flickers is worse than one that lingers.

Verified in the simulator against a real code held to the Mac's camera.

**A task-lifecycle bug went with it.** `on_destroy` set a stop flag and returned;
`on_create` started a capture task only `if (!s_running)`. Since
`board_camera_get` waits for a frame before giving up, leaving the camera and
coming straight back caught the old task still running, started nothing, and
then the old task exited — a dead preview until the app was left and entered
again. Both tasks now carry the epoch of the opening they belong to and retire
when it is no longer current, so the new pair always starts and nothing waits on
the UI thread for the old one.

Six separate faults were found in the reading path, and every one of them was
located by comparing against known truth at a stage rather than by reading the
code: a transposed axis (image Y grows downward, so the cross product's sign is
the opposite of the textbook one), thirty format modules being counted as data
(they sit in row 8 and column 8, just outside the corners the map was marking),
and a module size averaged over diagonals whose steps cover sqrt(2) pixels.

Through all of them, across all 165 images, it produced **zero wrong text and
zero false positives**. That was the half worth having correct first, and it
stayed correct through every change below.

**How perspective was actually fixed, after eight wrong guesses.** The corpus
warps the top edge in by 14% of the frame — a harder keystone than a phone held
at a normal angle produces. Every one of the eight rejected hypotheses assumed
the fault was the fourth corner, the one with no finder under it, and every one
of them tried to *locate the alignment pattern* in the picture and put the
corner there. All eight failed, because under a strong keystone the pattern sits
exactly where the current guess is worst: the search looks in the wrong place
with the wrong probe size.

Two things were wrong, and neither was the one being chased.

*The version was one out.* `guess_size` divided the span between two finder
centres by a module width averaged over all **three** finders. Under a keystone
the span is foreshortened while an average that includes the third finder is
not, so the count came up short — by a whole version on **13 of the 18** tilted
images, and every one of those 13 failed to read. This had been invisible for
the whole investigation because nothing ever printed the estimated size next to
the true one. One line of diagnostic output ended eight hypotheses.

*The fourth corner was also wrong,* as suspected, but it is findable without
ever locating the alignment pattern. `qr_refine` scores a candidate grid by
**Crispness**: for every module, how far its 3x3 vote is from unanimous. A grid
that sits right reads nine-for-nine almost everywhere; a grid that is off
samples across module boundaries and the votes split. It needs no known modules
at all, so it can be asked about the data area — which is most of the symbol,
and is nowhere near where the eight searches were looking. Coarse pass at one
module per step out to eight modules, then four halvings. On the 18 tilted
images this finds a perfect grid on 16 and a 2-module-error grid on a 17th.

Both fixes ship. `scan.c` also tries the neighbouring versions on failure and
lets Reed-Solomon adjudicate, as this code does everywhere else. All of it runs
**Only after the cheap grids have failed**, so an image that already read pays
nothing.

**Measured honestly: `guess_size` earned no reads.** It corrects 13 of 18 size
estimates, but the corpus scores 162 with it and 162 without, because the
version-retry in the fallback was already absorbing the error. It is kept
because it is correct at what it computes and makes the first attempt the right
one, which matters for camera preview — not because it moved the number. Do not
credit it with the win.

**Also measured and not kept:** refining all four corners rather than only the
fourth. It costs 25% more time and recovers nothing.

Two cautions for whoever picks this up. One measurement in an earlier session
was taken across two different builds and briefly looked like a contradiction in
the detector; it was not — compare like with like. And a scoring function that
looked useless was simply miswritten: its finder test described a 5x5 alignment
bullseye rather than a 7x7 finder, so it charged 18 penalties to a *perfect*
grid and its minimum sat on garbage. Check an objective against a known-good
input before concluding the objective is wrong.

### C3 — Contacts
`/store/contacts.vcf` on the internal LittleFS partition, **not the card**: an
address book has to survive a missing microSD and an app reflash, which is what
that partition is for. One file rather than one per contact, because `os_store`
can only read and write, and because it is how `svc_alarms` already works.

**The file IS a .vcf.** Not a private format with an importer bolted on. Import
appends, export copies, and — the part that matters — properties we do not model
survive, because they are never discarded in the first place. `BDAY`, `ADR`,
`URL`, any `X-`: kept verbatim, shown read-only, re-emitted on export.

Flash wear is not the `aircraft_store` problem: that was a write per aircraft
sighting, continuously. This is a write per deliberate action, tens per year.

**`os_store` needs `remove()` and `rename()`.** Without write-to-temp-then-rename
a power cut mid-save takes the whole address book with it.

Reads vCard 2.1 / 3.0 / 4.0 — line unfolding, `QUOTED-PRINTABLE` and `BASE64`
(2.1 encodes accents that way constantly), `\n \, \;` escapes, structured `N`
and `ADR`, `CHARSET`, many cards per file, and the `item1.TEL` group prefix iOS
exports. Writes vCard 3.0 in UTF-8, which both iOS and Android accept.

Fields: given and family name, organisation and title, several phones and emails
with labels, and a note. The name is split in two rather than vCard's five
because typing on this screen is expensive and two is the minimum that sorts a
list correctly.

**Photos are discarded on import**, and the import summary says how many, so it
is not a silent loss. Initials on a colour derived from the name — the same
colour for the same contact, always. Storing them whole would need 40 MB for 200
contacts against a 5.8 MB partition.

Import from Contacts, scanning the card for `.vcf`; a summary of new, duplicate
and skipped is shown **before anything is written**. Duplicate means same
display name *and* a shared phone or email; either alone merges relatives.
Delete by swiping, the gesture Notes, Files, Gallery and Recorder already teach.

Sharing a contact as a code emits **MECARD**, not vCard: MECARD was designed to
fit in a symbol, and a vCard 3.0 with several fields passes the version-20 cap
easily.

**Not supported:** photos, groups, favourites, sync of any kind, automatic
duplicate merging, and calling or texting — there is no telephony and there will
not be.

**Built, and the analysis above holds** — with three corrections worth having
in writing.

*`os_store` did not need `rename()`.* `os_store_write` already wrote to `.tmp`
and renamed, so the atomicity the note was worried about was there. What it
did NOT have was atomicity: it called `remove(path)` first, leaving a window in
which no file existed under the name the reader looks for — a power cut in that
gap loses the book the dance exists to protect. LittleFS's rename replaces
atomically, as POSIX's does, and this partition is only ever LittleFS, so the
pre-remove is gone. `os_store_remove()` was added and is used to make an empty
book the file's absence rather than an empty file.

*Duplicate detection compares phone numbers from the right.* Requiring equal
length called `+34 600 11 22 33` and `600112233` two different numbers, which
is exactly the pair that arises when one phone stores the country code and the
other does not. Last nine significant digits, minimum seven.

*Counted lines are phrased "label: n".* "1 fotos" and "1 ya están" were both
wrong, and with six languages and no plural machinery the only phrasing that is
right for every number is `Fotos descartadas: %d`. Worth remembering for any
future screen that counts something.

**Verified**: 15 host-test groups on the parser, all with expectations derived
from RFC 2426, RFC 6350 and the 2.1 spec rather than from our own output. On
screen, with a generated fixture carrying the things that actually break a
parser — 2.1 QUOTED-PRINTABLE with a soft line break, iOS `item1.` group
prefixes, a photo, a duplicate written without a country code, a card with no
name — the import summary reported **6 new, 1 already here, 1 without a name,
1 photo dropped**, which is what the file holds. Sharing round-trips
end to end: contact → MECARD → QR → screen → read back by our own scanner,
accents intact.

**Where it went on Home, and why it is not at the end.** Contacts sits fourth in
the second row, immediately after Notes. The three personal apps — what you
write down, who you know, when you have to be somewhere — read as one run, and
that is worth the row boundary it pushes Calendar across. It also fills the grid
to exactly five rows of four and moves Remote ID down beside the two radio apps,
where it always belonged.

Inserting rather than appending costs almost nothing, and this is the part worth
knowing: the stored home order is a list of app **ids**, so anyone who has
arranged their icons keeps that arrangement and simply finds Contacts appended
at the end. Only a device with no stored order sees the shipped one at all —
which is also why the simulator showed Contacts last until its saved order was
cleared. That is the documented behaviour working, not a bug.

**The editor follows the phone convention, after a round of review.** Three
things were wrong with the first cut, all of them visible the moment it was put
beside iOS's:

*A phone's type has to be editable.* It was shown in the field's caption and
could not be changed, so a number imported as WORK stayed WORK. It is a picker
now — mobile, home, work, main, fax, other for a phone; home, work, other for an
email. The screen shows them translated and the FILE keeps the raw vCard TYPE,
so the card still means something to whatever reads it next. A type the card
carried that we do not offer (iOS writes plenty) lands on "other" rather than
disappearing from the list and changing silently on save.

*Only the rows that exist are shown,* with a green + to add another. Four empty
slots each for phone and email filled the screen with nothing and pushed the
note off the bottom. Each row carries a red − of its own.

*Birthdays are a modelled field.* BDAY used to survive as an unmodelled property
— preserved, but not editable and not shown as a date. It now parses every
spelling that arrives: 3.0's `1984-03-12`, 2.1's basic `19731129`, and 4.0's
`--0229` for a birthday with no year, which is how plenty of people record one
and which the editor keeps by leaving the year blank. The leap-year rule is the
Gregorian one, so 1900 is rejected and 2000 is not. A BDAY we cannot read is
still kept verbatim, because losing what we merely failed to understand is worse
than not modelling it.

**Not done, and deliberately**: photos, groups, favourites, sync, automatic
duplicate merging, and calling or texting.

### C4 — Calendar with real events
**Built.** `/store/calendar.ics` is a real .ics, for the reason the address book
is a real .vcf: import appends, export copies, and unmodelled properties
survive. `svc_calendar` owns the file, the events, the reminders and the
birthday index; `app_calendar` reads through it, which is what lets a reminder
fire with the app closed.

**`dirfmt` is shared.** vCard and iCalendar are the same RFC 2425 content-line
format — folding, the `NAME;PARAM=V:value` split, the group prefix, the
escapes. One copy, so a folding bug is fixed once. vcard's 18 test groups
stayed green across the extraction, which is what made it safe.

**The RRULE subset refuses to guess.** FREQ/INTERVAL/BYDAY/COUNT/UNTIL and
EXDATE are expanded; everything else — BYSETPOS, an ordinal BYDAY like `3MO`,
BYMONTHDAY lists — is marked opaque, kept verbatim, re-emitted intact, and the
event shows on its start date alone. Treating `3MO` as every Monday would put
an appointment on four days it is not on. The editor shows such a rule and
never offers it, so a tap cannot turn a rule we did not understand into one we
invented.

**Three timing rules in the service**, each written against a real annoyance. A
reminder more than an hour late does not fire, so a device switched on after a
week does not dump yesterday into the shade. A live reminder is UPDATED rather
than re-posted — `os_notify_update` changes the body in place — and only when
the phrase would actually read differently, three or four times rather than
sixty. And birthdays are not scheduled at all: they are a question about the
address book, asked at boot and on unlock, with the last day shown in NVS.
Because the lock screen is optional, the day-change tick is the second way in.

**Storage limits, and a bug they exposed.** Settings › Storage grew the
internal partition: usage, the item counts, and the prune (default one month,
count first, and an event that still repeats is never deleted whenever it
started). Writing that surfaced that Contacts discarded every `book_save()`
result — a contact stayed on screen looking saved and was gone at the next boot.
See C3. `os_store_read` returning -1 for both "missing" and "too big" was the
worse half: an unreadable file read as an empty book and the next save
overwrote it. Neither store writes over a file it could not read now.

**The arithmetic worth knowing**: 512 contacts and 512 events are about 330 KB
of a 5.8 MB partition, so the record caps bite long before the flash does.
"Nearly full" is a robustness path, not an everyday one — which is exactly why
it had to stop being silent.

**Verified on screen**, against a seeded .ics: a weekly MO/WE/FR class lands on
5, 7, 10, 12, 14, 17, 19, 21, 24, 26, 28 and 31 August; a five-day all-day
holiday covers the 13th to the 17th and stops; the opaque monthly rule shows on
the 17th alone. Deleting an event from the day panel took the file from four
VEVENTs to three and redrew the month. The prune counted 1 of 6 — the 2025
one-off — and left the 2019 series that still runs, then deleted exactly that
one.

**Not done, deliberately**: CalDAV or sync of any kind, attendees and
free/busy, VTODO/VJOURNAL, attachments, several calendars, and per-event time
zones. And creating an event could not be script-verified in the simulator
because it needs typing and `--tap` does not type; the refusal path (an event
with no title is not saved) and the delete path were verified instead.

The Calendar app becomes able to hold events rather than only draw dates, and
gains an entry point so a scanned `VEVENT` can become one. It can also read the
`BDAY` that C3 will already have been preserving without using.

### The property that ties them together

Each round switches a reason off rather than adding a screen. C2's information
view ships with "save contact" dark and the reason written; C3 lights it up
without touching that screen. C4 does the same for "add to calendar", and
associating with a Wi-Fi network — which belongs to Phase 5, not here — would do
it for "connect".

---

## 7. The Network app

`app_net` (shown as "Red") is a host list for the LAN: address, name, MAC, vendor, round-trip time, and how
the host answered. Plus ping and traceroute against anything, local or not.

**What made it look worth doing.** The pieces are mostly already here.
`vendor_db_oui()` names a maker from a MAC and is host-tested. `etharp_get_entry()`
walks lwIP's small ARP cache. The app runs a bounded ARP sweep, mDNS queries,
ICMP ping with RTT history, a TCP check of 20 common ports and a route trace.
Ping and route accept IPv4, DNS names and `.local` names. `esp_ping` does not
expose Time Exceeded replies as hops despite allowing a configurable TTL, so
traceroute matches the quoted probe in raw ICMP replies instead.

**What the fields are actually worth**, since the obvious list does not
survive contact:
- *Hostname* is the second most valuable field after the address, because
  `192.168.1.35` says nothing. It comes from mDNS (which is what names Macs,
  printers and everything domestic), reverse DNS (works when the router
  resolves its own DHCP leases) or NetBIOS. **mDNS is now a dependency**;
  reverse DNS is implemented, and broader discovery now adds automatic DNS-SD
  type enumeration, a known-type fallback and NetBIOS Node Status. Name source
  priority is DNS > mDNS > NetBIOS. SSDP friendly names remain separate fields.
- *MAC and vendor* are only true for the local segment — anything routed
  returns the router's MAC — and a phone with a randomised MAC has no vendor.
  Both need saying on screen or the field lies.
- *"Up/down"* is redundant: being in the list IS up. What is worth showing is
  HOW it answered — ARP, ICMP, TCP, mDNS, NetBIOS or SSDP. An ARP answer
  establishes presence; a missing ICMP reply does not establish why it was absent.
- *OS guess* is the one to refuse in its usual form. Real fingerprinting needs
  crafted packets and a signature database of megabytes. The honest version is
  the TTL bucket — 64 Linux, 128 Windows, 255 network gear — which is a hint,
  is defeated by hop count, and must be labelled as one or dropped. Same rule
  as the opaque RRULE and the carried Wi-Fi band: do not guess in a field that
  reads like a fact.
- Missing from the obvious list and worth more than the OS guess: **open ports
  from a short fixed set** (631 conventionally carries IPP), **advertised mDNS
  services** (better still — the device saying what it is instead of us
  inferring), first/last seen for consistency with `scan_table`, and marking
  the gateway and ourselves.

**No LAN topology.** On one L2 segment there is nothing to draw: everything is
one hop away and the switches are invisible. A star with the router in the
middle is decoration. Traceroute IS real topology — a path is genuinely linear
and draws itself as a list of hops — so that is where the idea belongs.

**The active-scan boundary.** An active sweep is different in kind
from what this OS does today: the Wi-Fi and BLE scanners are passive, and a
host sweep sends packets to machines that did not ask, which trips an IDS on
any corporate network. Default to the network we are actually on, derived from
address and mask with no free-range field. The app states that Explore sends
ARP requests. The Wi-Fi station backend now exists and the launcher gates
the app on an active IPv4 connection through either transport.

IPv6 is out: NDP discovery is a different mechanism and half-doing it is worse
than saying no. `svc_netscan` owns network work off the LVGL task and
`app_net` presents its snapshots. The simulator now probes the host's real LAN
only after an explicit action, and can replay a fixed corpus for UI regression.
It shares the firmware's pure C DNS-SD/NetBIOS/SSDP parsers, with independent
localhost responders for transport tests. mDNS starts alongside ARP; the
firmware reuses a completed discovery catalogue for overlapping requests,
while each job retains its own results. All tables and temporary large buffers
live in PSRAM on P4. Protocol limits, name precedence, cancellation and the
simulator workflow are documented in [NETWORK](apps/NETWORK.md).

Earlier V1 Ethernet/Wi-Fi validation remains recorded in ROADMAP. The added
protocols need their own on-device coverage and latency measurements;
persistent first/last-seen timestamps remain open.
