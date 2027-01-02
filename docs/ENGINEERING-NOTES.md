# Aether — Engineering notes

> What works on each board is in [SUPPORT.md](SUPPORT.md). This file holds the cross-cutting
> design decisions that have no topic document of their own, with the
> measurements behind them.
>
> Topic documents carry their own reasoning and are not repeated here:
> [COPROCESSOR](COPROCESSOR.md), [SCANNERS](SCANNERS.md), [TRAFFIC](apps/TRAFFIC.md),
> [WIFI](WIFI.md), [MESHTASTIC](apps/MESHTASTIC.md), [NFC](apps/NFC.md),
> [SUBGHZ](apps/SUBGHZ.md), [ESPECTRO](apps/ESPECTRO.md), [UPDATES](apps/UPDATES.md),
> [HARDWARE](HARDWARE.md).

## Contents

1. [Memory and performance](#1-memory-and-performance)
2. [Input, keyboard accessory and shell](#2-input-keyboard-accessory-and-shell)
3. [Audio and notifications](#3-audio-and-notifications)
4. [Sensors: compass and level](#4-sensors-compass-and-level)
5. [Fonts, icons and the core apps](#5-fonts-icons-and-the-core-apps)
6. [Codes, Contacts and Calendar](#6-codes-contacts-and-calendar)
7. [The Network app](#7-the-network-app)

---

## 1. Memory and performance

### The DMA-capable internal heap

LVGL builds its object tree out of ~120-byte pieces, and
`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384` would send every allocation under
16 KB to internal RAM: the DMA-capable heap then sits at **208 KB of 224 KB
allocated** across ~1350 small blocks, and the AES accelerator cannot allocate
the 72 bytes of DMA descriptors a Meshtastic message needs. **Aether sets it to
0.** Measured on V1: free DMA-internal heap 6.6 KB → **56 KB**, its minimum-ever
963 bytes → 55 KB, and **LVGL's frame cost halves** (850 µs → 412 µs average,
16.3 ms → 11.5 ms worst), because the allocator does not walk three nearly
full heaps before failing over.

**Task stacks are the other big tenant.** A plain `xTaskCreate` takes its
stack from internal RAM, which on the P4 is the same DMA-capable heap. A heap
trace on V1 with the shell up put ~110 KB of it in task stacks and 33 KB in
the Ethernet DMA buffers (a measured choice, see
`sdkconfig.defaults.t_display_p4`). A stack moves to PSRAM
(`xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM)`) only when the task
can never reach the flash: ESP-IDF turns the cache off for a flash operation
and asserts that the stack is in internal RAM, so a task that writes NVS or
touches `/store` (littlefs on the flash) keeps its stack internal. The Files
app's worker (16 KB) and Music's catalog walker (8 KB) are in PSRAM and refuse
any path off the card. Measured on V1 once the shell is up, against keeping
them internal: DMA-capable heap free 11 KB → **25 KB**, largest block 2.8 KB →
**14 KB**, minimum-ever 1.0–1.7 KB → **15–17 KB**. Code that needs a DMA
buffer for as long as it runs keeps it static (`board_sx1262_adsb.cpp`)
rather than asking a heap with blocks this small.

**Static tables count too.** On V1 the internal `.bss` and that heap are the
same RAM. Tables that only tasks read (the Sub-GHz ring of runs, the 2.4 GHz
sweep's accumulator, the band and snapshot behind Espectro, the contact being
edited) are `EXT_RAM_BSS_ATTR`. On the V1 with the SX1262, on Home, against
keeping them internal: free 11.5 KB → **41.8 KB**, largest block 6.9 KB →
**31.7 KB**, lowest since boot 4.1 KB → **30.0 KB**, with the 3 KB of the next
paragraph already taken out.

**The radios' SPI transfers have a DMA reserve of their own**
(`components/radio_bus/radio_spi.c`). ESP-IDF allocates an internal bounce
buffer, on every transfer, for a buffer in PSRAM and for any receive buffer
whose length is not a whole number of cache lines, which is nearly all of a
radio's: rounding the length up would clock extra bytes and pop the CC1101's
and the ST25R3916's FIFOs. When that allocation fails, `uninstall_priv_desc()`
in ESP-IDF 5.5.5 copies the reply from a null pointer and the board restarts.
Every radio (SX1262, LR2021, CC1101, nRF24, ST25R3916 over SPI) goes through
`spi_device_polling_transmit()`, so the link wraps that function and
`heap_caps_aligned_alloc()`: inside a transfer, the bounce buffers come from a
3 KB static region registered as a heap under a capability of its own, which
is why ESP-IDF's `free()` gives them back unchanged. If the reserve and the
shared heap are both full, the transfer returns `ESP_ERR_NO_MEM` and nothing
is copied. New code that reaches a radio through another SPI call
(`spi_device_transmit()`, `spi_device_queue_trans()`) is not covered.

Measured on both V1 boards with every aligned DMA allocation failing for
0.5 to 3 s at a time: the SX1262 and the LR2021 (LoRa and pulses) and the
CC1101 answer every 1 ms poll, a session opens and closes, LoRa packets go on
arriving afterwards, and the board stays up with the ST25R3916 or the nRF24
running. Without
the reserve the first transfer of the first shortage restarts the board. With
the reserve taken away too, the SX1262's session stops with an error, the
board stays up, Meshtastic goes on receiving, and the receiver opens again
within 16 s.

Task stacks are sized from the measured headroom on the worst path, not an
average one: the mesh task has 12 KB because sealing a direct message is its
deepest call, and 8 KB leaves 648 bytes there.

## 2. Input, keyboard accessory and shell

### Detecting the keyboard accessory

`InitKeyboardExpansion()` runs at boot, and everything on the accessory answers:
XL9555, TCA8418, the SY7200A behind the backlight, and the CC1101, nRF24 and
ST25R3916 that share it. A readiness flag read without that init means nothing
(`IsTca8418Ready()` reads false on a device with the keyboard plugged in).

**Detection is a GPIO, not a guess**: the accessory pulls the TCA8418 interrupt
up and the mainboard pulls it down, so the line reads high only when something is
attached — hot-plug is what the hardware is built for, and Settings › Keyboard
polls it once a second. The backlight is a real PWM (LEDC timer 1, separate from
the screen's timer 0), remembered in `os_power` because the level cannot live on
a board that can be unplugged. **Open:** detach detection — INT is also the
TCA8418's active-low interrupt, so a low reading means "absent OR a key is
waiting" once the matrix is running.

### Typing, and turning the screen

The matrix is drained on a 20 ms LVGL timer and typed into the **same** field the
drawn keyboard is bound to — one answer to "what has focus", not two. **The LVGL
group is the truth about focus**: a form arrives with its first field focused
while `lv_keyboard` is bound to nothing, so reading only the keyboard would type
into a field that is visibly waiting. Shift, Caps and Fn are resolved in
`board_read_key()` so no caller keeps its own copy of that state; the second
legend on a key is a different character, not a capital, so Fn skips the case
pass.

- **Tab works with no field focused** — it is the one key whose job is to *give*
  a field focus.
- The **logo key goes Home and the microphone key opens the Recorder**, handed to
  `os_core` through a callback because `os_core` already requires `os_input`.
- A key counts as activity and wakes a dark screen; the idle clock watches the
  keyboard as well as the touchscreen, so the display does not time out
  mid-sentence. The keyboard's backlight follows the screen off and on.
- The cursor is drawn (the default theme draws none, so a focused empty field
  would show nothing). Backspace and the arrows auto-repeat when held.
- **The lock screen takes the PIN from the number row**, through a key sink that
  claims every key while it is up — a lock that let the logo key reach Home would
  not be a lock.
- Which keyboards are allowed is a setting — on-screen / physical only / both —
  enforced at `show_kb()`, the one place the drawn one goes up.

**The accessory turns the screen 90°**, through `os_ui_rotation_override()`
rather than the stored angle, so unplugging gives back whatever the person had
chosen; on by default, switchable, because a keyboard left on a desk is a reason
to want it upright. **The camera's quarter-turn is not a constant**: 90 and 270
both make a portrait frame landscape, and which one lands upright flips with the
canvas.

`--keys` in the simulator types on the physical keyboard (`\t` Tab,
`\b` Backspace, `\B` held). **Open:** the camera at 180/270 with the keyboard
fitted.

### The keyboard's three LEDs

`os_kbdled` drives them from its own task (25 ms, never the LVGL task — the
XL9555 sits on the bus shared with the key matrix and the CC1101's antenna
switch), writing only on a change and backing off 1 s after a failed write.
Settings offers a mode, with a colour legend under it:

- **Radio activity** (default) — green = NFC, red = Sub-GHz, orange = 2.4 GHz;
  solid while the chip listens, a 100 ms wink per event (card read, write
  finished, signal decoded; at most one per 500 ms, so a held remote flickers
  instead of going dark), 5 Hz blink while transmitting (Sub-GHz replay, NFC
  emulation), held ≥ 600 ms so a short replay is visible.
- **Keyboard state** — green = Caps Lock, red = Fn held, orange = Alt held.
- **Off.**

All three go dark with the screen, like the backlight. The radios expose
`board_*_activity()` (state + a free-running event count) and
`board_keyboard_modifiers()`; the policy is pure and host-tested
(`test/host/test_kbdled_policy.c`). Checked on V1 by hand: each radio's LED, the
winks, the TX blink, the modifiers, and dark with the screen.

### Home fits the screen it is on

A page holds what the page can **show**: cell size is the touch floor, margins
the spacing scale, and the rest is division against the measured pager; overflow
becomes another page ([Home](SHELL.md#home)). A vertical scroll would not
do — a scroll you have to discover is not an answer to content that looks broken
at rest.

**The rounded corners are the shell's problem, not each app's**:
`make_view_root()` keeps content `OS_SAFE_CORNER` off both ends of the long axis
when the display is turned, because Home hides the navigation bar and the bottom
corners then have app content in them. The 20 px is a judgement made by looking,
not a measurement — one constant in `os_metrics.h` for whoever measures the
glass.

### A permission an app can ask for

`.needs_*` is a door: dimmed tile, refuses to open, sent Home if it goes off
underneath. `.wants_*` opens either way and hands the explaining to the app —
Maps' amber chip while the receiver is off, the locate button visible but
dimmed, and a sheet on either that switches it on. The test for which kind to
use, and what an app owes in exchange for opening, is in
[Built-in apps](BUILT-IN-APPS.md).

### The install curtain

A firmware write is the one thing in this OS that must not be interrupted.
`os_busy` covers the panel from the top layer: it outlives the screen that
started it, swallows every touch, refuses the power menu and holds the screen
awake, and it says in six languages what happens if the power goes. Checked in
the simulator: taps on the back rail during a write do nothing, and the curtain
lowers by itself when the slot has flipped.

---

## 3. Audio and notifications

### A notification never skips a song

There is one ES8311 and one I²S channel. `board_audio_play_start()` disables the
channel to retune the clock and `board_audio_play_stop()` puts the codec to
sleep — do either under a track and the music task goes on handing samples to a
channel that is not running, which does not fail: it races through the file in
silence and the player advances. So `board_audio_play_open()` refuses a tone
while the codec is busy (the tone is skipped rather than fought over), an alarm
may still take the codec, and `svc_alarms` asks the player to stop first so what
it takes has already been given up.

### Notifications sound and buzz separately

Notifications chirp once (`os_audio_notify()`: one burst of two, against the
alarm's twelve, because a message is not something to be dealt with). The sound
and the buzz ask the ringer separately, so there are **four modes**: sound +
vibration, sound only, vibration only, silent. The order the four are shown in
is not the order they are stored in, and never can be — the numbers are on disk.

### The music transport row is a symmetry

Skip, step, PLAY, step, skip — everything in the transport row moves the position
within what is playing, so Stop is not in it: it belongs with the modes. A sixth
control bolted onto one side would put Play off centre against the mode row
underneath. Repeat-one's `⟳1` fits its circle because the button padding is zero:
these are glyphs in the middle of circles, and the circle is the padding.

---

## 4. Sensors: compass and level

Compass and Level follow LILYGO's method, from `lilygobox-espidf` 5db8622 (their
compass app with calibration):

- **One motion frame per board, in `board.cpp`.** `board_read_motion()` returns
  accelerometer, gyroscope and magnetometer in the accelerometer's own
  right-handed frame, with LILYGO's magnetometer alignment — V1 ICM-20948
  `(x,−y,−z)`, V1 QMI8658+QMC6309 as-is, V2 BHI260AP+QMC6309 `(−y,−x,z)`, AIR
  BHI260AP+QMC6309 `(x,y,−z)` (the BHI rows carried back from LILYGO's mirrored
  frame). The MPU-9250's mapping `(y,x,−z)` is wrong for the ICM-20948: a 90°
  offset hides it while the device lies flat, and it costs up to 21° at a 10°
  tilt. Flat, the V1 row reproduces the bearings measured against a phone. The
  V2/AIR rows are LILYGO's, unmeasured here.
- **`svc_motion`**: a 50 Hz task (off the LVGL task) running LILYGO's quaternion
  fusion (`mag_fusion.c`: gyro-integrated, gravity at 2.5 rad/s gated to ±0.2 g,
  field correcting yaw only with a 0.6 s time constant) and their calibration
  (`magcal.c`: axis-aligned ellipsoid, offset + per-axis gain, RMS ≤ 3 %, 3-D
  coverage, four stable checks, 60 s timeout). Stored as frame 4 in NVS
  `compass/cal`; a calibration stored in another frame is discarded and must be
  redone.
- **The calibration card** (opened from first-run setup and Settings › Sensors)
  teaches the tumble with LILYGO's tilt ring; turning flat on the table is
  refused, since it cannot pin the vertical offset. The Compass corrects for the
  display rotation; the Level reads the fused gravity instead of raw samples.
- **Verified:** host tests (`test_mag_fusion.c`: handedness, tilt to 60°, face
  down, gyro sign, jolts; `test_magcal.c`: recovery within 3°, flat turn, still
  device, the desk sweep and a passing magnet refused), all three P4 builds, and
  the simulator (a tilted device keeps its bearing). On V1's ICM-20948, Compass
  heading and display-rotation correction are checked against a phone; Level's
  screen-axis projection is checked against real gravity in both orientations.
  **Hardware checks owed:** the QMI8658 variant and V2/AIR axes and calibration.

---

## 5. Fonts, icons and the core apps

### Icons

LVGL's built-in symbol set is far too small for the app count — Files and Maps
would share `LV_SYMBOL_DIRECTORY`, and several apps would be told apart only by
colour. So Aether bakes its own icon font from **Material Symbols Outlined**
(Apache-2.0, GPL-3 compatible) in three sizes (20, 28, 40 px) — several faces
because LVGL fonts are fixed-size bitmaps. Every app has a unique glyph.
`tools/gen-fonts.sh` is the reproducible record: glyph table, codepoints, every
size, the post-generation include patch and the header.

### The UI text face is Roboto

`aether_font_*` come from **Roboto** (SIL OFL 1.1), checked into
`components/assets/fonts/` so the build needs no network and no system font, and
every glyph in this GPL-3.0 repository comes from a font licensed for
redistribution. Chosen by measuring: at 16 px Roboto is narrow enough that the
UI's strings fit, while DejaVu — already in the tree — measures **11 % wider**,
and 14 % on German compounds, the tightest strings there are. The faces carry
typographic punctuation (the em dash, quotes, the ellipsis). Keypad faces are
subset from **DejaVu Sans**, and the LVGL symbols from **Font Awesome 5 Free**.
Both sources sit beside Roboto with their licences, because the LVGL package in
the ESP Component Registry leaves out the fonts LVGL builds its own faces from.

### Notes

One `.txt` per note on the microSD (so Notes is SD-gated and needs no internal
filesystem). Three OS pieces come from it: `os_text` (UTF-8 index arithmetic,
host-tested, because LVGL reports selections in character indices and slicing
those as byte offsets corrupts accented text), `os_clipboard`, and
`os_input_bind_multiline` + `os_input_hide` (a real newline key).

The editor is one column at **90 % of the available width** in both orientations
(measured off the root, so the landscape rail is accounted for, and capping a
sideways line well short of ~135 characters), `body`-26 prose, a **pushed view**
so Back is the shell's, delete through `os_modal`, rows showing the first line of
the body and a relative time, and a search field. An `LV_SIZE_CONTENT` wrapper
around an `LV_PCT(100)` textarea resolves to 5264 px rather than to an error —
invisible in a screenshot, visible to `--smoke`.

### Calendar

Three levels (years / year / month) with a continuous vertical month scroll and
`cal_dates` host-tested underneath. It does not use `lv_calendar`: the year
level needs twelve mini-months the widget cannot draw, and drawing its own makes
the first day of the week a runtime locale rule instead of LVGL's compile-time
constant. Events are §6's C4.

### Calculator

Basic and scientific, four layouts, modelled on iOS.

- `calc_engine` — a recursive-descent evaluator with **no LVGL and no hardware**,
  host-tested: precedence, associativity, angle modes, factorial and percent, the
  y-th root, malformed input, formatting. `strtod` reads `0x10` as hex, so the
  engine guards number parsing against it.
- `app_calculator` — three key tables (4×5, 5×4, 6×5 plus its `2nd` variant)
  rearranged per orientation, not reflowed; session-only history in RAM; memory
  register; Deg/Rad/Grad.

### Arranging Home

A long press picks a tile up, a moving gap reflows the row under the finger, and
the order is stored in NVS **keyed by app id** (never by index — apps get added),
as a permutation with unknown ids appended, so a firmware that adds an app does
not scramble what the user arranged; ids that no longer exist are skipped. The
simulator drives real drags. Whether the long-press threshold, the 1.1× lift and
the slot snapping *feel* right under a thumb is a hardware question.

Three LVGL behaviours are suppressed for a drag to survive: the grid scrolling
instead of the tile moving, the scroll **chain** handing the press to an ancestor
after three pixels, and — past 50 px — the movement becoming a gesture that
bubbles to the shell.

---

## 6. Codes, Contacts and Calendar

Reading and writing 2D codes, and the two personal-data apps that make a scanned
code worth something.

**The library is Aether's own.** `components/codes/` rather than a vendored QR
decoder, because the intent is to grow into 1D barcodes and possibly Data Matrix,
and the parts that would be shared are exactly the parts a QR-only dependency
hides: adaptive binarisation and GF(256) arithmetic are roughly 40 % of a barcode
reader, and payload parsing does not depend on the symbology at all. Adding
EAN-13 is one file, not a project.

**Nothing a code says is ever executed on its own.** A code describes something;
what happens next is always an explicit tap. There is no browser here, so a URL
could not be opened anyway.

### C1 — Generate

`components/codes/`: `gf256.c`, `qr_encode.c`, `payload.c`. QR model 2, versions
1–20, all four error-correction levels, numeric/alphanumeric/byte modes.

Three places share as a code: a Wi-Fi network from Settings (you type the
password — the device does not know it), a note, and the GNSS position as
`geo:`. One shared code view raises the screen's brightness while it is open and
restores it on the way out.

**Capped at version 20** — about 660 bytes in byte mode at ECC M. On a 540 px
screen that is 5 px per module, which any phone reads; version 40 would hold
1273 bytes at 2.8 px per module, which is a lottery. A note longer than the cap
says so instead of drawing something unreadable.

**Verified** by macOS's Vision detector: 62 symbols, four correction levels,
three modes, seventeen versions, all read back byte for byte, with a deliberately
corrupted table entry as the control. The three sharing points are read back out
of the simulator's own framebuffer, so what is verified is what reaches the
panel, not what the encoder believed it produced.

`os_codeview` draws the symbol at exactly its final size rather than scaling an
image — LVGL's transform interpolates, and an interpolated QR is a blurred QR. It
raises the panel with `board_set_brightness()` and **not**
`os_power_set_brightness()`, which persists: turning the screen up to be
photographed must not rewrite the user's preference. It takes a wake lock.

### C2 — Read

`bitmap.c`, `qr_detect.c`, `qr_decode.c`, plus the payload types.

**Camera** scans its preview four times a second **on its own task** — a scan is
tens of milliseconds against a 30 fps preview, so the UI timer would drop every
third frame. The scanner copies the newest frame under the lock and scans the
copy; the capture task rewrites the shared one thirty times a second, and a scan
reading it in place would see half of two frames. The banner says what was found
and waits to be pressed, and clears after eight empty scans running, because a
code at arm's length drops out for a frame whenever the hand moves and a banner
that flickers is worse than one that lingers. Checked in the simulator against a
real code held to the Mac's camera.

**A scan can be stopped, and has to be.** Clutter that looks like finders sends
the reader through every candidate grid, twice, which on the P4 is minutes. So
`codes_scan_*` takes a `stop` callback and asks it before every grid it scores;
on V1 that is at most every 58 ms. Camera answers yes when the app has closed,
when the QR button is off, or after 2 s on one frame. Gallery answers yes when
the photo is no longer on screen or after 30 s. Measured on V1 with a cluttered
frame, the scan task is gone within 0.2 s of leaving the Camera. The limits come
from what reading costs there: 1.1 to 1.6 s for tilted symbols of 41 and 57
modules, 14 s for the corpus's worst (85 modules, a full keystone, version and
corner both wrong at first).

**Scans share nothing.** The 48 KB a scan works in is allocated for that scan,
in PSRAM, rather than kept static: the Camera's last scan can still be winding
down when the next opening, or the Gallery, starts its own.

**Camera tasks belong to an opening.** Both of a preview's tasks carry the epoch
of the opening they belong to and retire when it is no longer current, so
leaving the camera and coming straight back always starts a new pair, and
nothing waits on the UI thread for the old one. Closing bumps the epoch first and
then frees the frame buffers under the lock, and each task checks its epoch
again after taking that lock: a task that was waiting for a frame finds itself
retired and neither allocates the buffers again nor publishes a code.

**Gallery** scans the bitmap the viewer has already decoded, so it costs nothing
extra ([GALLERY](apps/GALLERY.md)). One code goes straight to its information;
several go to a list first.

**One information view** (`os_codeinfo`) with nine faces: Wi-Fi, location, link,
text, long text, contact, event, phone/SMS, and unrecognised — the common case in
the wild, shown raw rather than guessed at. Actions this device cannot perform
are visible but off, **with the reason written on the button**, because a touch
screen has no hover to hide an explanation in. The link screen separates the host
from the rest of the address and colours it: a QR is unreadable to a person, so
the destination is the only defence against a code stuck over another one.
`os_notes_import` puts text into Notes from anywhere in the OS.

**Not supported:** Micro QR, Kanji mode, QR model 1, Structured Append, and Data
Matrix / Aztec / PDF417.

#### The test corpus

Generated from C1's own encoder, then rotated, warped, blurred, dimmed, lit by a
gradient, shrunk and noised. Reproducible, and ships no third-party images — the
same rule as the Music fixtures. It proves synthetic robustness, not real
photographs.

`test/host/test_codes_corpus.c` scores it on every host run, with floors that
only go up. Through `codes_scan_rgb565` (the camera and the Gallery's JPEGs) the
reader decodes **all 165** images, the three with no code included (it reads
nothing there). Through `codes_scan_gray` (the Gallery's PNGs) it decodes
**164**; the miss is a noisy one, and 5-6-5 quantisation's six-bit luma is what
keeps per-pixel noise from breaking the finder ratios on the other path. Across
all 165 the reader produces **zero wrong text and zero false positives**.

#### How the grid is found

- **Orientation and format.** Image Y grows downward, so the cross product's sign
  is the opposite of the textbook one; the thirty format modules in row 8 and
  column 8 are not data; and a module size measured along a diagonal is divided
  by √2.
- **The version from the finders.** `guess_size` measures the span between two
  finder centres against the module width of those two finders, not of all
  three: under a keystone the span is foreshortened while the third finder is
  not, which would put the estimate a version short. `scan.c` also tries the
  neighbouring versions on failure and lets Reed-Solomon adjudicate.
- **The fourth corner by crispness.** Under a strong keystone the alignment
  pattern sits exactly where a first guess is worst, so `qr_refine` does not look
  for it: it scores a candidate grid by how far each module's 3×3 vote is from
  unanimous. A grid that sits right reads nine-for-nine almost everywhere; one
  that is off samples across module boundaries and the votes split. It needs no
  known modules, so it can judge the data area — most of the symbol. A coarse pass
  at one module per step out to eight modules, then four halvings; on the 18
  strongly tilted images it finds a perfect grid on 16. A grid is dropped as soon
  as its score passes the best so far, which changes no result.
- **Piecewise sampling for large symbols.** When a located symbol still fails,
  `qr_piecewise` measures its alignment patterns from near to far — each searched
  within three modules of the prediction by matching the 5×5 bullseye on a
  quarter-module lattice, each found one refitting the map by least squares over
  every point so far — then samples each cell of the pattern lattice through its
  own homography. That reads version 12 under the full keystone.

All of this runs **only after the cheap grids have failed**, so an image that
reads at once pays nothing. Refining all four corners rather than only the fourth
costs 25 % more time and recovers nothing, so it is not done.

Two rules for whoever works on it: compare measurements from the same build, and
check an objective function against a known-good input before concluding it is
useless (a finder test written for a 5×5 bullseye instead of a 7×7 finder scores
a perfect grid as bad).

### C3 — Contacts

`/store/contacts.vcf` on the internal LittleFS partition, **not the card**: an
address book has to survive a missing microSD and an app reflash. One file rather
than one per contact.

**The file IS a .vcf.** Import appends, export copies, and properties Aether does
not model survive, because they are never discarded: `ADR`, `URL`, any `X-` —
kept verbatim, shown read-only, re-emitted on export. Writes are deliberate
actions, tens a year, so flash wear is not a concern.

**Atomic saves.** `os_store_write` writes to `.tmp` and renames over the target,
with no remove first: LittleFS's rename replaces atomically, as POSIX's does, so
there is never a window in which no file exists under the name the reader looks
for. An empty book is the file's absence (`os_store_remove()`), not an empty
file. **A store never writes over a file it could not read**: "missing" and "too
big" are different answers from `os_store_read`, so an unreadable book is not
mistaken for an empty one and overwritten, and a failed save is reported rather
than left looking saved.

Reads vCard 2.1 / 3.0 / 4.0 — line unfolding, `QUOTED-PRINTABLE` and `BASE64`
(2.1 encodes accents that way constantly), `\n \, \;` escapes, structured `N`
and `ADR`, `CHARSET`, many cards per file, and the `item1.TEL` group prefix iOS
exports. Writes vCard 3.0 in UTF-8, which both iOS and Android accept.

Fields: given and family name, organisation and title, several phones and emails
with editable types (mobile, home, work, main, fax, other for a phone; home,
work, other for an email — shown translated, stored as the raw vCard `TYPE`, and
a type Aether does not offer lands on "other"), a birthday and a note. Only the
rows that exist are shown, each with its own −, and a + adds another. The name is
split in two rather than vCard's five because typing on this screen is expensive
and two is the minimum that sorts a list correctly.

**Birthdays** parse every spelling that arrives: 3.0's `1984-03-12`, 2.1's basic
`19731129`, and 4.0's `--0229` for a birthday with no year, which the editor
keeps by leaving the year blank. The leap-year rule is the Gregorian one. A
`BDAY` that cannot be read is kept verbatim.

**Photos are discarded on import**, and the import summary says how many.
Initials on a colour derived from the name stand in — the same colour for the
same contact, always. Storing photos whole would need 40 MB for 200 contacts
against a 320 KiB partition.

Import scans the card for `.vcf` and shows a summary of new, duplicate and
skipped **before anything is written**. Duplicate means the same display name
*and* a shared phone or email (either alone merges relatives); phone numbers
compare on their last nine significant digits (minimum seven), so
`+34 600 11 22 33` and `600112233` are the same number. Counted lines read
"label: n" (`Photos dropped: 1`), the only phrasing right for every number in six
languages without plural machinery.

Sharing a contact as a code emits **MECARD**, not vCard: MECARD fits a symbol,
and a vCard 3.0 with several fields passes the version-20 cap easily.

**Verified:** 15 host-test groups on the parser, all with expectations derived
from RFC 2426, RFC 6350 and the 2.1 spec rather than from our own output. On
screen, a generated fixture carrying what breaks parsers — 2.1
QUOTED-PRINTABLE with a soft line break, iOS `item1.` group prefixes, a photo, a
duplicate written without a country code, a card with no name — imports as
**6 new, 1 already here, 1 without a name, 1 photo dropped**, which is what the
file holds. Sharing round-trips: contact → MECARD → QR → screen → read back by
our own scanner, accents intact.

**On Home** Contacts follows Notes: what you write down, who you know, when you
have to be somewhere read as one run.

**Not supported:** photos, groups, favourites, sync of any kind, automatic
duplicate merging, and calling or texting — there is no telephony.

### C4 — Calendar with events

`/store/calendar.ics` is a real .ics, for the reason the address book is a real
.vcf: import appends, export copies, and unmodelled properties survive.
`svc_calendar` owns the file, the events, the reminders and the birthday index;
`app_calendar` reads through it, which is what lets a reminder fire with the app
closed.

**`dirfmt` is shared.** vCard and iCalendar are the same RFC 2425 content-line
format — folding, the `NAME;PARAM=V:value` split, the group prefix, the escapes.
One copy, so a folding bug is fixed once; vcard's 18 test groups cover it.

**The RRULE subset refuses to guess.** FREQ/INTERVAL/BYDAY/COUNT/UNTIL and
EXDATE are expanded; everything else — BYSETPOS, an ordinal BYDAY like `3MO`,
BYMONTHDAY lists — is marked opaque, kept verbatim, re-emitted intact, and the
event shows on its start date alone. Treating `3MO` as every Monday would put an
appointment on four days it is not on. The editor shows such a rule and never
offers it, so a tap cannot turn a rule Aether does not understand into one it
invented.

**Three timing rules in the service.** A reminder more than an hour late does not
fire, so a device switched on after a week does not dump yesterday into the
shade. A live reminder is **updated** rather than re-posted —
`os_notify_update()` changes the body in place — and only when the phrase would
read differently. Several can be live at once, each matched by its reference,
which also carries the day the app opens on. Birthdays are not scheduled at all: they are a question about
the address book, asked at boot and on unlock, with the last day shown kept in
NVS; because the lock screen is optional, the day-change tick is the second way
in.

**Storage.** Settings › Storage shows the internal partition's usage, the item
counts, and a prune (default one month, count first, and an event that still
repeats is never deleted however long ago it started). 512 contacts and 512
events occupy about 330 KB, more than the 320 KiB partition, which alarms and
Meshtastic state share: the record limits are per app, and a write that does
not fit is refused, keeps the previous file and is reported as no space
(`os_store_low()` remembers a write that failed with `ENOSPC`).

**Verified on screen** against a seeded .ics: a weekly MO/WE/FR class lands on
the right twelve days of a month; a five-day all-day holiday covers its five days
and stops; the opaque monthly rule shows on its start date alone. Deleting an
event from the day panel takes the file from four VEVENTs to three and redraws
the month. The prune removes a past one-off and keeps a series that still runs.

**Not supported:** CalDAV or sync of any kind, attendees and free/busy,
VTODO/VJOURNAL, attachments, several calendars, per-event time zones, and adding
an event from a scanned code.

---

## 7. The Network app

`app_net` (Network) is a host list for the LAN — address, name, MAC, vendor,
round-trip time, and how the host answered — plus ping, route trace and a port
check against anything, local or not. Protocol limits, name precedence,
cancellation and the simulator workflow are in [NETWORK](apps/NETWORK.md).

**What the fields are worth:**

- *Hostname* is the most valuable field after the address, because
  `192.168.1.35` says nothing. It comes from reverse DNS, mDNS (which names Macs,
  printers and everything domestic) or NetBIOS, in that precedence; SSDP friendly
  names are separate fields.
- *MAC and vendor* are only true for the local segment — anything routed returns
  the router's MAC — and a phone with a randomised MAC has no vendor. The screen
  says so.
- *"Up/down"* is redundant: being in the list IS up. What is worth showing is HOW
  it answered — ARP, ICMP, TCP, mDNS, NetBIOS or SSDP. An ARP answer establishes
  presence; a missing ICMP reply does not establish why it was absent.
- *OS guess* is refused. Real fingerprinting needs crafted packets and a
  signature database of megabytes; the TTL bucket (64 Linux, 128 Windows, 255
  network gear) is a hint defeated by hop count. Same rule as the opaque RRULE
  and the carried Wi-Fi band: no guess in a field that reads like a fact.
- Worth more than an OS guess: **open ports from a short fixed set**, **advertised
  mDNS services** (the device saying what it is instead of us inferring), and
  marking the gateway and ourselves.

`esp_ping` does not expose Time Exceeded replies as hops despite allowing a
configurable TTL, so the route trace matches the quoted probe in raw ICMP replies
instead. `vendor_db_oui()` names a maker from a MAC; `etharp_get_entry()` walks
lwIP's ARP cache.

**No LAN topology.** On one L2 segment there is nothing to draw: everything is one
hop away and the switches are invisible. A route trace IS real topology — a path
is linear and draws itself as a list of hops.

**The active-scan boundary.** A host sweep sends packets to machines that did not
ask, which trips an IDS on any corporate network, unlike the passive radio
scanners. So the sweep covers only the network the device is on, derived from
address and mask with no free-range field, and the app says that Explore sends
ARP requests. IPv6 is out: NDP discovery is a different mechanism and half-doing
it is worse than saying no.

`svc_netscan` owns network work off the LVGL task and `app_net` presents its
snapshots; all tables and large temporary buffers live in PSRAM. **Open:**
on-device naming coverage and latency for the discovery protocols, and
persistent first/last-seen timestamps.
