# The apps

Every app on the Home screen, one entry each, in the order a device that has
never been rearranged shows them. Each entry has the same shape:

- **What it does** and **what it does not do** — checked against the code, not
  remembered.
- **Needs** — the gate that hides or dims its tile, and the boards it works on.
- **Status** — a link to its row in the [ROADMAP](../ROADMAP.md), which is the
  only place that says what has been verified on hardware.
- **Design** — its own document, when it has one.

A ⚠️ marks a limitation the user meets in normal use. Every one of them is
**stated on screen in the app**, not only here: a limitation discovered at 06:45
is not acceptable, so the app says it before it matters.

How to build an app is [APP-PATTERN.md](../APP-PATTERN.md); how a screen is laid
out is [UI-DESIGN.md](../UI-DESIGN.md).

**Screenshots** are the simulator's, upright and sideways, in English and on
synthetic data: sample files on the card, the test radio feeds and a
documentation-range network. Camera has one, because it is always held
sideways. `tools/docs/shoot-apps.sh` takes them all again after a UI change.

**Boards.** V1 is the T-Display-P4 with its ES8311 codec, BQ27220 gauge and an
SX1262 or LR2021 LoRa radio. **V2 and the AIR have not been officially released
by LILYGO yet**: Aether builds for both and drives their LoRa radios, PMIC and
audio codecs (ES8389 on V2, ES8390 on the AIR), but neither has run on hardware.
The keyboard accessory fits V1 and V2, not the AIR. Which apps each combination
of board, radio and accessory carries is the table in the
[repository README](../../README.md#apps-by-hardware).

| | App | Needs |
|---|---|---|
| 1 | [Maps](#maps) | microSD; uses GPS if on |
| 2 | [Compass](#compass) | — |
| 3 | [Level](#level) | — |
| 4 | [GPS Info](#gps-info) | GPS on |
| 5 | [Camera](#camera) | microSD |
| 6 | [Gallery](#gallery) | microSD |
| 7 | [Notes](#notes) | microSD |
| 8 | [Contacts](#contacts) | — |
| 9 | [Meshtastic](#meshtastic) | microSD |
| 10 | [Calendar](#calendar) | — |
| 11 | [Calculator](#calculator) | — |
| 12 | [Stopwatch](#stopwatch) | — |
| 13 | [Timer](#timer) | — |
| 14 | [Alarms](#alarms) | — |
| 15 | [Music](#music) | microSD |
| 16 | [Recorder](#recorder) | microSD |
| 17 | [Files](#files) | microSD |
| 18 | [Air traffic](#air-traffic) | — (ADS-B, FLARM, ADS-L and FANET need an LR2021) |
| 19 | [Bluetooth](#bluetooth) | Remote ID or Bluetooth on |
| 20 | [Wi-Fi](#wi-fi) | Remote ID or Wi-Fi on |
| 21 | [Network](#network) | an IP connection |
| 22 | [NFC](#nfc) | keyboard accessory on V1/V2; onboard on AIR |
| AIR | [Infrared](#infrared) | microSD; AIR only |
| 23 | [Sub-GHz](#sub-ghz) | — (the keyboard accessory, or the LoRa chip) |
| 24 | [Espectro](#espectro) | — (the LoRa chip, or the keyboard accessory) |
| 25 | [2048](#2048) | microSD (an external app) |
| 26 | [Cheat sheets](#cheat-sheets) | microSD (an external app) |
| 27 | [Walkie Talkie](#walkie-talkie) | LoRa radio + audio |
| 28 | [wM-Bus](#wm-bus) | microSD (an external app); a radio with wM-Bus |
| 29 | [Sensors](#sensors) | microSD (an external app); a radio with level runs |
| 30 | [Cell Scanner](#cell-scanner) | microSD (an external app); V1, or any board with the LR2021 |
| 31 | [LoRaWAN](#lorawan) | microSD (an external app); a LoRa radio |
| 32 | [Drone Detector](#drone-detector) | microSD (an external app); V1 |
| 33 | [APRS](#aprs) | microSD (an external app); a LoRa radio |
| 34 | [Sky](#sky) | microSD (an external app) |
| 35 | [FM radio](#fm-radio) | microSD (an external app); an LR2021 |
| 36 | [DECT Scanner](#dect-scanner) | microSD (an external app); V1 |
| 37 | [Updates](#updates) | — |
| 38 | [Settings](#settings) | — |
| 39 | [Power](#power) | — |

A dimmed tile is an app whose gate is unmet; tapping it says which switch to go
and find. An app that needs the keyboard accessory is **hidden**, not dimmed,
while the accessory is absent. The Home screen itself is described in
[UI-DESIGN §5](../UI-DESIGN.md#5-home--built).

---

## Maps

![Maps in portrait](../images/apps/maps-portrait.png)
![Maps in landscape](../images/apps/maps-landscape.png)

A slippy map from tiles on the microSD, with everything else the device knows
drawn on top of it.

**What it does**
- Pans and zooms over `{z}/{x}/{y}` JPEG and PNG tiles. Card reads and decoding
  run on the shared background worker, with the P4's hardware codec for baseline
  JPEG, viewport cancellation and batched redraws. An LRU keeps decoded tiles
  and protects the visible ones while neighbouring tiles load. Tile widgets keep
  their grid cells while loading; bitmap descriptors belong to cached tiles.
  Card reads start nearest the centre, and each tile is looked up on the card
  once: a read that finds nothing asks for the download at that moment, and
  the downloader does not look again. A `{z}/{x}` directory found absent
  marks its whole column absent, with no further lookups. While the map is
  open the downloader decodes each tile it saves and hands the pixels over,
  so a download is never read back off the card. Completions repaint in
  80 ms batches.
- Downloads missing tiles when there is a network (Wadamesh by default, or a
  custom URL template), serving the tile on screen first and saving it to the
  microSD for offline use. Downloads take the visible tile nearest the centre
  first. Four run at once from the default source, two from any other, each
  on a connection kept alive between tiles; requests start 50 ms apart. A
  connection idle for 15 s is closed, inside the ~20 s after which TCP
  keepalive would abort it on a link that stopped answering, so a later
  download opens a fresh one instead of failing on a dead socket.
  Settings › Maps manages the source and the cache,
  and optionally downloads two extra rows around every visible edge at the
  same zoom level, after visible requests. This uses more data and card space.
- Two thin distance rulers at the bottom right show m/km and ft/mi, with a
  light outline and no background plate. They adapt independently to the zoom,
  the centre latitude and the fitted world view.
- Pinch to zoom continuously: the map scales with the distance between the
  fingers from the first pixel, and the place between them stays under them.
  Tiles exist at whole levels, so a level is drawn magnified up to 1.66x or
  reduced to 0.78x; past that the next level's tiles take over, with its
  parent level scaled underneath any tile still loading. Past 1.375x the next
  level's tiles under the view are read from the card ahead of the switch,
  centre first and only as many as the tile cache holds beside the view, so
  they are decoded when the level changes. The switch has a
  margin either way, so trembling fingers do not reload tiles. Any scale other
  than 1:1 is composed off the UI task by the P4's PPA (scale and fill) into
  one full-screen picture, on a 1/16 scale grid; markers and rulers follow
  the picture on screen. A picture more than a second late is logged with
  what the compositor was doing, and the map draws with LVGL's scaled tile
  widgets, overlapped by 2 px so no seam shows, until the compositor finishes
  a frame again.
  The + and − buttons go to the next whole level. Two fingers never pan, tap
  or long-press.
- Layers, each switchable: **air traffic** (Remote ID with track, operator and
  take-off point; ADS-B with its trail; ADS-L and FANET from the LR2021),
  **Meshtastic nodes** (up to 2,048), **waypoints**, and one more for each app
  from the card that gave Maps its points
  ([EXTERNAL-APPS §12](EXTERNAL-APPS.md)). That one shows what the app last
  knew, and its row says how many points and how old the newest is; a point's
  card has a button to the app, and Back returns to it when the app opened Maps.
- Aircraft silhouettes show the reported type. Colour shows the traffic source
  or, for ADS-B, the altitude band. A generic ring marks an unclassified target.
  Each silhouette has a white rim inside a soft dark halo, so it stays legible
  on light tiles as well as dark ones.
- Tapping an entity opens a card; the card leads to the aircraft or node detail,
  which offers a way back to the same map view. Overlapping entities offer a
  picker.
- A long press on empty map opens a waypoint location picker.
  Pan and zoom beneath its crosshair, then confirm the location before naming
  and sending the Meshtastic waypoint. Unsent drafts can adjust their location
  without losing their other fields.
- Centres once on the first GPS fix and marks your position. Manual pan or zoom
  retains the chosen area if that first fix arrives later; Locate explicitly
  centres on your position.
- Closing and reopening Maps returns to the same view: position, zoom
  (fractional ones included) and selection. The view is held in memory, so a
  restart starts again from the GPS fix.

**What it does not do**
- Fetch PNG tiles: there is no hardware PNG decoder, so a PNG download is
  refused.
- Route, search places, or show vector data.

⚠️ Without GPS the map works but cannot centre on you; an amber chip says so and
offers to switch GPS on. OpenStreetMap attribution is on screen whenever OSM
tiles are.

**Needs** microSD (`needs_sd`); uses GPS if on (`wants_gps`). All boards.
**Status** [Phases 3–4](../ROADMAP.md#phase-3--gnss-and-offline-maps).

## Compass

![Compass in portrait](../images/apps/compass-portrait.png)
![Compass in landscape](../images/apps/compass-landscape.png)

A tilt-compensated compass.

**What it does**
- Shows heading from the fused motion frame (`svc_motion`: accelerometer,
  gyroscope and magnetometer at 50 Hz, LILYGO's fusion), so the bearing holds
  when the device is tilted.
- Corrects for the display rotation.
- Calibration is a guided tumble in **Settings › Sensors** (also offered in
  first-run setup), stored in NVS.

**What it does not do**
- Declination (it points to magnetic north) or a map-linked bearing to a target.

⚠️ Says "not calibrated" until calibrated, and "no magnetometer" where there is
none.

**Needs** nothing. V1 (both IMU variants), V2 and AIR — axes on V2 and AIR are
LILYGO's table, unmeasured here.
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## Level

![Level in portrait](../images/apps/level-portrait.png)
![Level in landscape](../images/apps/level-landscape.png)

A spirit level.

**What it does**
- Two views chosen by attitude: a **bubble** when lying flat (both axes), a
  **horizon line** when held upright against a surface.
- Tap to zero against the actual surface; tap again to reset.

**What it does not do**
- Measure angles between two surfaces, or log.

The fused gravity is projected onto the screen using the applied display
rotation. Axis checks against real gravity on V1 and checks owed on other
hardware are recorded in the roadmap.

**Needs** nothing ("no accelerometer" where there is none). All boards.
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## GPS Info

![GPS Info in portrait](../images/apps/gpsinfo-portrait.png)
![GPS Info in landscape](../images/apps/gpsinfo-landscape.png)

What the GNSS receiver is doing.

**What it does**
- **Sky**: satellites by azimuth and elevation, per constellation, marked in use
  or in view.
- **Signal**: per-satellite signal strength.
- **Status**: fix (none / 2D / 3D), latitude, longitude, altitude, speed,
  course, HDOP, UTC.
- **Share position** as a `geo:` QR code.

**What it does not do**
- Choose constellations or rate: the receiver runs its own configuration (the
  constellation set is a board strap on V1/V2). The AIR's nRF9151 tracks GPS
  and QZSS only, so its sky view lists fewer satellites.

**Needs** GPS switched on (`needs_gps`). All boards.
**Status** [Phase 3](../ROADMAP.md#phase-3--gnss-and-offline-maps).

## Camera

![Camera, held sideways as it always is](../images/apps/camera-landscape.png)

**What it does**
- Live preview from the MIPI-CSI sensor, rotated by the P4's 2D engine to the
  display's angle.
- Controls down the left side (thumbnail, shutter, QR toggle) on every panel,
  clear of the shell's rail and of the V1 TFT's front-camera hole.
- Shutter: hardware JPEG to `/sdcard/DCIM`. The preview flashes while the photo
  is saved; a pill over the preview confirms it (or says why not) and the
  thumbnail of the last shot, which opens it in Gallery, rings green.
- Reads **QR codes** from the preview, four times a second on its own task, and
  offers what it found in a banner. The QR button turns the scanner off and on
  (off by default; remembered until reboot). Nothing a code says is ever acted on without
  a tap: a Wi-Fi code offers to join, a place opens in Maps, a Meshtastic
  channel offers to join, a contact opens Contacts' editor filled in.

**What it does not do**
- Video, zoom, flash, or settings (exposure, resolution).

**Needs** microSD (`needs_sd`). All boards (OV2710).
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps) · codes:
[C](../ROADMAP.md#c--codes-contacts-and-calendar).

## Gallery

![Gallery in portrait](../images/apps/gallery-portrait.png)
![Gallery in landscape](../images/apps/gallery-landscape.png)

**What it does**
- Browses JPEG/PNG files and folders in a thumbnail mosaic, starting at
  `/sdcard/DCIM` (the card root if it has none), sorted by name or recency.
- Shows a fitted picture with adjacent thumbnails, below in portrait and
  beside it in landscape. Swipe horizontally to change pictures.
- Reads **QR codes** in the current image. The QR action appears only after a
  positive result; it stays hidden during analysis and when there is no code.
  Transparent black QR exports are displayed and scanned over white.
- More (`…`) provides file information and deletion with confirmation. Image
  decoding, fitting, directory reads and QR analysis run outside the UI task,
  with a bounded thumbnail cache. See [Gallery](GALLERY.md) for the design,
  allocation limits and V1 measurements.

**What it does not do**
- Edit, rotate the image, zoom, indexed albums, or video.

**Needs** microSD (`needs_sd`). All boards.
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## Notes

![Notes in portrait](../images/apps/notes-portrait.png)
![Notes in landscape](../images/apps/notes-landscape.png)

Plain-text notes, one `.txt` per note in `/sdcard/notes`, readable on a computer.

**What it does**
- List with the first line and a relative time, and search once there is a note.
- Editor with a real newline key, word count, and a selection mode (long press)
  with copy, cut, paste and undo.
- **Share as a code** (QR), and receives text from a scanned code
  (`os_notes_import`).
- Writes a note only when it changed, whole (`os_save.h`): a power cut leaves the
  previous text or the new one. When the card refuses, it says so and asks before
  leaving.

**What it does not do**
- Formatting, checklists, folders, or sync.
- Edit a note of more than 32,768 characters, or one that is not all text: it
  shows the beginning, says so, and leaves the file alone. The same for a note
  the card cannot read.

⚠️ A note longer than a QR version 20 can hold says so rather than drawing an
unreadable code.

**Needs** microSD (`needs_sd`). All boards.
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## Contacts

![Contacts in portrait](../images/apps/contacts-portrait.png)
![Contacts in landscape](../images/apps/contacts-landscape.png)

An address book that is a real `.vcf` on the internal partition
(`/store/contacts.vcf`), so it survives a missing card and a reflash.

**What it does**
- List with search (names, organisation, every phone and email; accents and
  phone separators ignored), detail, editor.
- Fields: first and last name, organisation, job title, several phones and
  emails with their type, birthday (with or without a year), note. Properties it
  does not model are kept and re-emitted untouched.
- **Card** (toolbar): **export** the whole book as one vCard 3.0 file in the
  root of the card (`aether-contacts-YYYY-MM-DD.vcf`, never overwriting an
  earlier one), and **import** `.vcf` files from the card (vCard 2.1, 3.0,
  4.0), showing new, duplicate and skipped counts **before** anything is
  written.
- **Save a scanned contact**: a MECARD or vCard read by Camera or Gallery opens
  the editor already filled in, saying it came from a code; nothing is kept
  until Save, and a person already in the book (same name and a shared phone
  or email) is flagged with a way to look at them first. Saving lands on the
  new contact.
- **Share as a code** (MECARD QR).
- Birthdays appear in Calendar.

**What it does not do**
- Photos (dropped on import, and the summary counts them), groups, favourites,
  sync, automatic merging of duplicates, calling or messaging.

**Needs** nothing. All boards.
**Status** [C3](../ROADMAP.md#c--codes-contacts-and-calendar).

## Meshtastic

![Meshtastic in portrait](../images/apps/meshtastic-portrait.png)
![Meshtastic in landscape](../images/apps/meshtastic-landscape.png)

A Meshtastic client over LoRa, always `CLIENT_MUTE` (it never relays).

**What it does**
- Conversations: channels and PKC direct messages, with delivery state, retries,
  quoted replies, emoji reactions and per-conversation muting.
- Node list: search, sort, favourites, hops, signal, battery and position;
  node detail with distance, bearing, telemetry (a weather station's
  temperature, humidity and pressure too), "ask who this is" and
  **traceroute**.
- **Waypoints**: a Pins tab, an editor, sending to a channel or sealed to one
  direct chat, locking, expiry, delete for me or for everyone.
- Position and device telemetry broadcasts, within the airtime budget.
- Settings › Meshtastic: identity, regions (`EU_433`, `EU_868`, `EU_866`,
  `EU_N_868` and LR2021-only `LORA_24`), standard modem presets and community
  profiles (including SFNarrow), channels, a manual channel editor,
  **QR join and share**, alerts, location precision, antenna (internal or MMCX
  where available). Presets are filtered by region and radio; `EU_866` is
  receive-only.
- Notifications per channel and per direct chat; the mesh layer in Maps.

**What it does not do**
- MQTT, relaying, remote administration, store-and-forward, range test, canned
  messages, ignored nodes, compressed text — all decided out.
- Regions outside the list above; manual transmit power control (output follows
  the radio and frequency limits).

**Needs** microSD (`needs_sd`; messages and nodes live on it). Radio on **V1**
(SX1262 or LR2021, both verified on air against a stock node), **V2** and the
**AIR** (LR2021, the same backend, untested).
**Status** [Phase 6](../ROADMAP.md#phase-6--meshtastic) · **Design**
[MESHTASTIC.md](MESHTASTIC.md).

## Calendar

![Calendar in portrait](../images/apps/calendar-portrait.png)
![Calendar in landscape](../images/apps/calendar-landscape.png)

**What it does**
- Three levels: years (1900–2100), a year of twelve months, and a month that
  scrolls continuously; the first day of the week follows the locale.
- **Events** in `/store/calendar.ics`: title, place, notes, all-day or timed,
  repeat (daily, weekly, monthly, yearly), and an alert (at the time, 5/15/30
  minutes, 1 hour or 1 day before) that fires with the app closed.
- **Birthdays** from Contacts, marked on the grid.
- A repeat rule it does not understand is kept verbatim, shown as "kept as it
  came", and the event appears on its start date only — never guessed.
- **Card** (at the Years level): **export** every event as one `.ics` in the
  root of the card (`aether-calendar-YYYY-MM-DD.ics`), and **import** `.ics`
  files from the card. The summary before writing says how many are new, how
  many are already here, how many repeat rules will be kept as they came and
  how many events had no date; afterwards the calendar opens on the first
  imported event.
- **Save a scanned event**: a VEVENT read by Camera or Gallery opens the
  editor pre-filled; nothing is saved until Save.

**What it does not do**
- Several calendars, invitations, time zones per event, or sync.

**Needs** nothing. All boards.
**Status** [C4](../ROADMAP.md#c--codes-contacts-and-calendar).

## Calculator

![Calculator in portrait](../images/apps/calculator-portrait.png)
![Calculator in landscape](../images/apps/calculator-landscape.png)

**What it does**
- **Basic**, **Scientific** (with the `2nd` layer and degrees/radians/grads) and
  a **Converter** (angle, area, data, energy, force, fuel, length, mass, power,
  pressure, speed, temperature, time, volume), laid out for each orientation.
- A session history.

**What it does not do**
- Keep history after closing (by design), graphing, or programming.

**Needs** nothing. All boards.
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## Stopwatch

![Stopwatch in portrait](../images/apps/stopwatch-portrait.png)
![Stopwatch in landscape](../images/apps/stopwatch-landscape.png)

**What it does**
- Elapsed time and laps, from a monotonic clock that SNTP or GNSS cannot move.
- The value and laps survive closing and reopening the app.
- A large elapsed readout with smaller hundredths, an explicit running/paused
  state and separate lap-time/total columns. Landscape uses two panes; rotating
  preserves the run and recorded laps. The screen says that leaving pauses it.

**What it does not do**
- Keep counting while the app is closed.

**Needs** nothing. All boards.
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## Timer

![Timer in portrait](../images/apps/timer-portrait.png)
![Timer in landscape](../images/apps/timer-landscape.png)

**What it does**
- A countdown with pause and resume, showing when it ends.
- Large hour/minute/second selectors, five presets in a 3+2 grid and a
  full-width Start button, disabled at zero. Landscape puts the readout and
  controls in separate panes; rotation retains the draft and active deadline.
- An 88 px remaining-time readout (64 px with hours), explicit running/paused
  states and the selected duration. Closing keeps a run counting and a pause
  paused; the screen states both behaviors.
- Keeps counting with the app closed (`svc_timer`). At the end it takes the
  whole screen like an alarm (`os_ring`): it rings through Silent and over a
  playing track, vibrates, keeps the screen on, and counts how long it has
  been ringing (−00:42). **Repeat** runs the same duration again; **Stop**
  puts it away.
- Completion uses its full-screen heading and actions, without adding a
  notification card, badge or notification preference.
- If an alarm goes off at the same time, the alarm comes first; the timer
  waits behind it and rings again once the alarm is answered.

**What it does not do**
- Several timers at once.

**Needs** nothing. All boards; V2/AIR audio paths are built, with hardware
checks owed.
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## Alarms

![Alarms in portrait](../images/apps/alarms-portrait.png)
![Alarms in landscape](../images/apps/alarms-landscape.png)

**What it does**
- Up to 24 alarms, each with a label, days of the week (or once) and vibration.
- Landscape keeps the time and Save in one column and options in the other;
  portrait opens a four/three-day picker with once, weekday and all-day presets.
  Labels have their own keyboard-aware editor, and deletion needs confirmation.
  The next-alarm summary follows enable/disable changes immediately.
- Rings with the app closed and over the lock screen; snooze (nine minutes by
  default) or dismiss. The ringing screen is `os_ring`, shared with the Timer;
  an alarm takes precedence over a ringing timer.
- Ringing does not add a notification card. Reaching the 24-alarm limit shows
  an in-app dialog instead of leaving a notification behind.
- Stored in `/store`, so an alarm survives a missing card; the RTC's hardware
  alarm is armed alongside as a backstop against clock changes.

**What it does not do**
- Ring with the device **switched off**.

⚠️ On screen, in six languages: an alarm rings while the device is powered on;
the screen may be off or locked, the device may not be.

**Needs** nothing. All boards; V2/AIR audio paths are built, with hardware
checks owed.
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## Music

![Music in portrait](../images/apps/music-portrait.png)
![Music in landscape](../images/apps/music-landscape.png)

**What it does**
- Plays **WAV and MP3** from the card (Helix decoder), with ID3v1/v2 titles
  and artists.
- Folder catalog with per-song thumbnails and preserved Back/scroll history;
  directory/tag reads run off the UI task. Queue, shuffle, repeat all / one.
- Full-screen player in both orientations, round controls and visible Stop.
  Embedded JPEG/PNG artwork loads and fits in the shared worker; a folder cover
  is never assigned to a song. PNG alpha is retained. See [Music](MUSIC.md)
  for ownership, limits, tests and V1 performance measurements.
- Keeps playing while you use other apps; a now-playing bar follows you across
  the OS and on the lock screen. A notification tone never interrupts a track.

**What it does not do**
- FLAC, AAC or OGG; playlists files; streaming; Bluetooth audio (the radios are
  BLE only).

**Needs** microSD (`needs_sd`). All boards; V2/AIR audio paths are built, with
hardware checks owed.
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## Recorder

![Recorder in portrait](../images/apps/recorder-portrait.png)
![Recorder in landscape](../images/apps/recorder-landscape.png)

**What it does**
- Records the microphone to 16-bit mono WAV at 16 kHz in `/sdcard/recordings`,
  with a live level meter.
- Plays takes back and deletes them. The accessory keyboard's microphone key
  opens it.

**What it does not do**
- Compressed formats, editing, or recording while music plays (one codec).

**Needs** microSD (`needs_sd`); says "No microphone" where there is none. All
boards; V2/AIR audio paths are built, with hardware checks owed.
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## Files

![Files in portrait](../images/apps/files-portrait.png)
![Files in landscape](../images/apps/files-landscape.png)

**What it does**
- Browses the card's actual folders, with search, one sort selector and Back
  preserving folder/search/scroll history. No preset locations.
- Renames, copies, moves, creates folders and confirms deletion, including
  multiple selection. Background operations support cancellation and never
  replace an existing destination.
- Reads text without an Information action; landscape has an inline preview.
  JPEG/PNG thumbnails and previews use the shared background decoder.
- Opens images in Gallery and songs directly in Music's now-playing view.
  Back from either viewer returns to the original Files folder.

**What it does not do**
- Recursive search, general document editing, or previews of arbitrary binary
  formats. Text previews are limited to 16 KiB and explicitly marked.

**Needs** microSD (`needs_sd`). All boards.
**Design and limits** [FILES](FILES.md).
**Status** [Phase 2](../ROADMAP.md#phase-2--core-apps).

## Air traffic

![Air traffic in portrait](../images/apps/traffic-portrait.png)
![Air traffic in landscape](../images/apps/traffic-landscape.png)

Everything around you that flies and broadcasts where it is, in one list.

**What it does**
- **Remote ID** (ASTM F3411 / EU) from all four technologies — Bluetooth 4
  legacy, Bluetooth 5 Long Range, Wi-Fi Beacon and Wi-Fi NAN — on the
  co-processor, on every board. Aircraft are keyed by **UAS ID**; a detail with
  every group the standard defines; a new aircraft notifies with the app closed.
- On boards with an LR2021, **one of**: **ADS-B** on 1090 MHz (identification,
  position, velocity, squawk, emergency, selected altitude; registration, type
  and airline from the aircraft database, downloaded from
  **Settings › Network › Aircraft**), **FLARM and ADS-L** on 868.2 MHz (one FSK
  receiver hears both), or **FANET** on 868.2 MHz (LoRa). Remote ID runs beside
  any of them.
- **What to listen to**, from the header: the Remote ID switch and, with an
  LR2021, the choice of Nothing, ADS-B, FLARM and ADS-L, or FANET. The same
  controls are in **Settings › Air traffic** and on the control centre's
  **Traffic** tile.
- A list (nearest first, each row tagged with its source), a radar around your
  GNSS position with a stepped radius of 1–400 km (50 km at boot), and a
  **Monitor** of what the receivers hear (counts, rate, signal range, the last
  packets), for field tests.
- Hands an aircraft with a position to Maps, which draws all of them on one
  Air traffic layer.

**What it does not do**
- Listen on 1090 and 868 MHz, or FSK and LoRa, at once: the LR2021 receives one
  of them (measured, [TRAFFIC.md](TRAFFIC.md) §1).
- Decode FLARM positions, which are encrypted: a FLARM is listed by its address
  and signal only.
- Keep the LR2021's choice after a reboot (Nothing at every boot, by decision),
  keep aircraft, log to the card, or forward anywhere. Decode Comm-B registers
  or TIS-B.

⚠️ Remote ID is only broadcast while an aircraft is powered on and nearby; an
empty list does not mean empty airspace. With Remote ID on, the Wi-Fi station
is off (one Wi-Fi MAC). While the LR2021 listens, **Meshtastic is paused**
(said on screen and in the status bar). Indoors only the nearest aircraft are
heard; the internal antenna heard no ADS-B indoors in the first test. No FLARM,
ADS-L or FANET packet has yet been received on air.

**Needs** nothing to open. Remote ID on all boards (C6 on V1, C5 on V2 and the
AIR); the LR2021 choices on the V1 TFT SKU, V2 and the AIR, and absent on V1
with an SX1262.
**Status** [Phase 5](../ROADMAP.md#phase-5--co-processor-remote-id-wi-fi-and-bluetooth),
[K](../ROADMAP.md#k--keyboard-accessory-radios) · **Design**
[TRAFFIC.md](TRAFFIC.md),
[SCANNERS.md](../SCANNERS.md).

## Bluetooth

![Bluetooth in portrait](../images/apps/ble-portrait.png)
![Bluetooth in landscape](../images/apps/ble-landscape.png)

A passive Bluetooth LE scanner.

**What it does**
- Lists devices heard from their advertisements: name, identification (iBeacon,
  Eddystone, Apple Continuity and Find My, Swift Pair, Fast Pair, Tile, Xiaomi,
  Tuya…), smoothed signal and an estimated distance.
- Sorting and filters (connectable, identified, named, near).
- A detail per kind of device: the decoded payload, advertised services (with
  the warning that the list is incomplete), address type and what it means.
- Names the maker from the Bluetooth SIG company id and, for a public address,
  from the IEEE block.
- **Connect and read**, on explicit request, one device: its Device Information
  (model, firmware, hardware, serial) and battery, cached so it is never read
  twice.
- The **unwanted-tracker watch** (`svc_trackers`) flags a tag that has stayed
  with you across a real distance, and notifies.

**What it does not do**
- Pair, write, or subscribe to characteristics; connect to many devices at
  once.
- Classic Bluetooth (the co-processor is BLE only).

⚠️ Distance is an estimate. A tracker that rotates its address every few minutes
is not caught. Connecting is an active step the other device will notice.
Remote ID transmitters are not listed here.

**Needs** Remote ID or Bluetooth on (`needs_radio`). All boards. Vendor names
need the tables downloaded in Settings › Manufacturers, which stores them on the
microSD.
**Status** [Phase 5](../ROADMAP.md#phase-5--co-processor-remote-id-wi-fi-and-bluetooth)
· **Design** [SCANNERS.md](../SCANNERS.md).

## Wi-Fi

![Wi-Fi in portrait](../images/apps/wifi-portrait.png)
![Wi-Fi in landscape](../images/apps/wifi-landscape.png)

A Wi-Fi analyser.

**What it does**
- Four views: **networks** (SSID, BSSID, channel, width, PHY, security, maker),
  **channels** (overlap on a 22 MHz spectral model), **time** (signal over the
  last two minutes) and **rating** (the best channels).
- The bands shown are the ones heard: 2.4 GHz on the C6, 2.4 and 5 GHz on the C5.
- Works from the Remote ID sniffer or from the station, whichever is running.

**What it does not do**
- Join a network — that is Settings › Wi-Fi ([WIFI.md](../WIFI.md)).
- Capture packets, or see 80/160 MHz on a 2.4 GHz-only co-processor.

**Needs** Remote ID or Wi-Fi on (`needs_radio`). All boards.
**Status** [Phase 5](../ROADMAP.md#phase-5--co-processor-remote-id-wi-fi-and-bluetooth)
· **Design** [SCANNERS.md](../SCANNERS.md).

## Network

![Network in portrait](../images/apps/net-portrait.png)
![Network in landscape](../images/apps/net-landscape.png)

Tools for the active Ethernet or Wi-Fi connection.

**What it does**
- **Explore LAN**: ARP requests to the current IPv4 segment (at most a /24);
  devices with address, MAC, maker, gateway and self marked, and round-trip
  time. Automatically looks up discovered hosts through reverse DNS (router,
  then the active connection's DNS), automatic mDNS type enumeration with a
  known-type fallback, and NetBIOS Node Status for hosts still unnamed. mDNS
  starts alongside ARP; name precedence is DNS, mDNS, then NetBIOS. SSDP
  announcements add devices and their separate friendly name, manufacturer
  and model when the device description is available.
  Unanswered lookups keep the IP address. Long names stay on one line and use
  the launcher's circular text scroll, with the IP kept visible below.
- **Services**: enumerated and known mDNS services plus SSDP/UPnP
  announcements, labelled by protocol. Up to 64 entries; a limit notice
  explains when discovery may be incomplete.
- **Ping** with a graph, **Route** (ICMP hops), **Ports** (20 common TCP
  ports), each against an IPv4 address or a name, including `.local`.
  Ports shows the conventional service beside each number: FTP, SSH/SFTP,
  Telnet, DNS, HTTP, HTTPS, SMB, SMTP submission, IPP, FTPS, OpenVPN, PPTP,
  MQTT, RDP, VNC, Jellyfin/Emby, Home Assistant and Plex. A label does not
  identify the actual responding service; VPNs using UDP are outside this
  TCP check.

**What it does not do**
- IPv6, scanning outside the local segment, OS fingerprinting, or LLMNR.

⚠️ A timeout does not prove a host is off or a port closed; Explore sends ARP
requests and mDNS/SSDP queries, and looks up names with DNS/NetBIOS; the
app explains this before a scan.

**Needs** an IP connection (`needs_internet`). Ethernet on V1; Wi-Fi on all
boards.
**Status** [Phase 5](../ROADMAP.md#phase-5--co-processor-remote-id-wi-fi-and-bluetooth)
· **Design and tests** [NETWORK.md](NETWORK.md).

## NFC

![NFC in portrait](../images/apps/nfc-portrait.png)
![NFC in landscape](../images/apps/nfc-landscape.png)

The ST25R3916 on the V1/V2 keyboard accessory or onboard AIR, on Flipper Zero's
ported stack.

**What it does**
- **Detect** NFC-A, B, F, V and ST25TB: identity, with ATQA/SAK for NFC-A.
  Memory dumps cover Type-2, NFC-V and ST25TB; Type-4B supports application reads,
  while other NFC-B and FeliCa discovery provide identity.
- **MIFARE Classic Mini / 1K / 4K**: "Read data" opens sectors with Flipper's dictionary (and a
  `keys.txt` on the card first).
- **Save** to the card (`.nfc`, native Flipper version 4) with an optional custom name; rename and delete
  cards from the library, and act from a read or a saved card:
- **Write** verified data back: Classic Mini/1K/4K blocks marked as read (never trailers
  or block 0), identified Ultralight/NTAG user pages (including I2C variants), matching NFC-V tags,
  and ordinary EEPROM on matching ST25TB models. Each write is read back; partial results are explicit.
- **Emulate** an NFC-A UID, or memory from a complete identified Ultralight/NTAG
  dump, including known secret pages. Classic Mini/1K/4K memory emulation on V1/V2 requires all blocks and
  both keys of each sector; incomplete dumps and AIR use UID emulation.
  Every emulation action uses the plain Emulate label. Reader writes affect
  the emulation session in RAM.
- **Ultralight Read data** covers twelve native models, with optional PWD or 3DES
  credentials and explicit partial results. Write asks for the target key separately.
- **Ultralight C Try dictionary** tests user keys from
  `/sdcard/nfc/mf_ultralight_c_dict_user.nfc`, then Flipper's embedded dictionary.
  The result distinguishes a verified key, an exhausted dictionary and incomplete memory.
- **Read magic cards** shows Magic and the recognized generation on the card;
  inconclusive checks leave the card unlabelled.
- **Clone to magic card** detects Gen1A/1B, Gen2/CUID and Gen4 GTU, then requires a
  separate Clone action. It copies UID, keys and complete memory with verification;
  Gen4 excludes multi-sector I2C images.
- **Recover keys** uses authenticated nested collection and on-device weak-nonce
  solving, then verifies candidate keys against the same card. It needs a working
  key; hard/static-encrypted captures can require an external calculation.
- **Read public content** lists DESFire applications/files and reads free-access
  content, or reads a public Type-4A/B NDEF file. The viewer identifies protected
  files and shows captured versus declared bytes.
- **Read with options** uses a supplied DESFire key (DES, 2K3DES, 3K3DES or AES)
  to read protected files through D40/EV1 sessions, or selects an ISO 7816
  application AID and file ID on NFC-A/B. It can list advertised applications
  from EF.DIR and optionally verify an explicitly encoded PIN on a card with a
  stable activation identifier. Credentials apply to one read and are not saved.
- **Save** validates native metadata and payload geometry; failed saves are reported.

**What it does not do**
- Emulate Classic memory on AIR without a verified transparent TX route.
- FeliCa Lite-S block reading/emulation, NFC-V/SLIX emulation or card-specific
  balance/trip parsers; SLIX-specific native files and authentication.
- Select a hybrid card's protocol, manage dictionary entries on screen, capture
  a reader's PWD or generate model-specific PWDs.
- Persist reader changes from Classic emulation or provide original/modified
  card synchronization workflows.
- Run Darkside or solve hardnested captures on-device.
- Profile-specific ISO 7816 secure messaging or discovery of applications that
  the card does not advertise in EF.DIR.

**Needs** a mounted microSD (`needs_sd`) and the keyboard accessory on V1/V2
(`needs_keyboard`, hidden without it).
AIR uses its onboard I2C reader without the keyboard gate; hardware checks are
still owed.
**Status** [K](../ROADMAP.md#k--keyboard-accessory-radios),
[AIR](../ROADMAP.md#phase-8--t-display-p4-air) · **Design**
[NFC.md](NFC.md).

## Infrared

![Infrared in portrait](../images/apps/infrared-portrait.png)
![Infrared in landscape](../images/apps/infrared-landscape.png)

**AIR only.** Remotes with named buttons and favorites; capture and save decoded
or RAW signals; browse and send multi-button Flipper `.ir` files. Universals is
inside Remotes, with TV/audio/projector/AC libraries from Flipper. Pause the
search, confirm that the appliance responded, and save that code as a button.
The app requires microSD and is excluded from V1/V2 images.

RAW recording retains the latest complete frame and uses 38 kHz / 33% for
captured signals; it cannot measure the original carrier or reconstruct long
inter-frame gaps. Library coverage and AIR reception/transmission remain subject
to hardware verification. [Design and limits](INFRARED.md);
[status](../ROADMAP.md#phase-8--t-display-p4-air).

## Sub-GHz

![Sub-GHz in portrait](../images/apps/subghz-portrait.png)
![Sub-GHz in landscape](../images/apps/subghz-landscape.png)

The CC1101 on the keyboard accessory, on Flipper Zero's ported stack.

**What it does**
- **Listen** on one frequency and decode 23 fixed-code families (Princeton,
  CAME, Nice Flo, Holtek, Linear, Gate TX, Hörmann…); Nice FloR-S is named as a
  rolling code.
- **Record** raw timings, gated on a learned noise floor.
- **Saved**: Flipper's own `.sub` files, so they interchange with a Flipper.
- **Send** a saved signal — raw timings, or a decoded key rebuilt by its
  protocol's encoder.
- **Analyse**: sweeps the band, ranks where a signal is, and hands the channel to
  Listen.
- The antenna path (315 / 434 / 868–915 MHz) follows the frequency by itself;
  it tunes below 300 MHz too, less sensitively.

**What it does not do**
- Decode rolling-code families (Keeloq and the rest need a manufacturer
  keystore this build cannot carry), or replay one — a receiver refuses a code
  it has seen.
- Jam, send a continuous carrier, or brute-force codes.

⚠️ Sending asks first, every time, naming the protocol, frequency and
modulation, and reminds that transmitting is only for equipment you own and in
the permitted band.

**Needs** nothing: the CC1101 when the accessory is there, otherwise the
board's LoRa chip — the LR2021 (receive by slicing its I/Q, transmit on its
OOK modem; SUBGHZ.md §8) or V1's SX1262 (receive by slicing its RSSI on the
P4, transmit by parking the carrier on another band in the gaps; SUBGHZ.md
§8.5). Every board, always on Home. Landscape first.
**Status** [K](../ROADMAP.md#k--keyboard-accessory-radios) · **Design**
[SUBGHZ.md](SUBGHZ.md).

## Espectro

![Espectro in portrait](../images/apps/espectro-portrait.png)
![Espectro in landscape](../images/apps/espectro-landscape.png)

What is using the 2.4 GHz band, from the accessory's nRF24L01, and the sub-GHz
bands, from its CC1101 — or, on boards with an LR2021, from that chip.

**What it does**
- Sweeps channels 0–125 (or the ISM band 0–85) and shows **occupancy**: of the
  recent sweeps, how often each channel was busy.
- **Bars** (what is busy) and a **waterfall** (when it was busy), sharing one
  channel axis and cursor; peak marker.
- Options: range, cadence (fast / balanced / sensitive), window, and an absolute
  (its top stepping 10 → 20 → 50 → 100 %) or automatic colour scale; pause and clear.
- **Sub-GHz on the CC1101** (band chip): 315 (from 281 MHz), 433, 868 and
  915 MHz spans and an extended 281–361 / 378–481 / 749–962 MHz panorama
  with excluded stretches hatched; power in dBm with the last sweep, a held
  maximum and the learned
  floor, in bars or a waterfall.
- **On the LR2021** (V1 TFT SKU, V2, AIR): 2.4 GHz occupancy like the nRF24's
  (a channel is busy above a −64, −72 or −80 dBm threshold), 2.4 GHz in dBm, an unbroken 87.5–1500 MHz
  panorama, 1.5–2.74 GHz, and — without the keyboard — the 315/433/868/915
  spans. Where the keyboard's radios can measure a band they do; borrowing the
  LR2021 pauses Meshtastic, and the telemetry says so.
- **On V1's SX1262** (AMOLED SKU): a 100–1100 MHz panorama in 2.5 MHz steps
  under its widest, 467 kHz filter — a carrier between steps is not seen — and,
  without the keyboard, the 315/433/868/915 spans. Meshtastic pauses the same
  way.
- **Co-processor SDR** (V1): the C6's own receiver, 1850–2700 MHz in dBFS from
  bursts of raw baseband; capture width 40 / 20 / 10 MHz and a range limit
  (ISM, the 2100 or 2600 MHz downlink). Remote ID and Bluetooth pause while it
  runs, and it does not start while the Wi-Fi station is on.
- **Wi-Fi layer**: the 2.4 GHz networks the co-processor has heard, as brackets
  above any 2.4 GHz plot (channel · networks · strongest dBm), and the strongest network
  over the channel being read in the telemetry. BLE's advertising channels are
  marked under the axis.

**What it does not do**
- Measure power on 2.4 GHz with the nRF24: its RPD is one bit per channel
  (above −64 dBm or not), and the screen says so. The CC1101 and the LR2021
  measure it.
- Hear or send Meshtastic while a LoRa-chip band is open.
- 2.4 GHz, occupancy or the zoom on the SX1262: it has no 2.4 GHz and no FFT.
- Decode what it sees.
- Scan for networks: the layer shows only what the table already holds (Remote
  ID's passive survey, or Settings' list), because a station scan transmits.

**Needs** nothing: every board's LoRa chip sweeps, so it is always on Home.
V1, V2 and the AIR.
**Status** [K](../ROADMAP.md#k--keyboard-accessory-radios) · **Design**
[ESPECTRO.md](ESPECTRO.md).

## 2048

![2048 in portrait](../images/apps/2048-portrait.png)
![2048 in landscape](../images/apps/2048-landscape.png)

The sliding-tile number game, and the app SDK's example game.

**What it does**
- A 4 × 4 board played by swiping on it: tiles slide to the edge, equal ones
  merge once per swipe, and each merge adds its value to the score.
- Keeps the best score, says when 2048 is reached (keep going or start again)
  and when no move is left; Undo takes back one move.
- Keeps the game on the card (`/sdcard/appdata/2048/`), so it resumes where it
  was left, after a restart too.

**What it does not do**
- Animate the slide: tiles appear in their new places.
- Take the keyboard accessory's arrow keys.
- Count a slow drag: a swipe is LVGL's gesture, which needs a brisk movement.

**Needs** the card. All boards.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design** [2048.md](2048.md).

## Cheat sheets

Twelve reference sheets for radio, hardware and the field, as an external app.

**What it does**
- NATO alphabet, Morse code, Q code, PMR446 channels, ISM bands by region
  (EU or US), Wi-Fi channels in 2.4, 5 and 6 GHz at 20 to 320 MHz, amateur
  bands (IARU Region 1 or 2) and aviation emergency codes and frequencies.
- ASCII, HTTP status codes and Beaufort force.
- A resistor colour-code calculator (4, 5 and 6 bands), its reverse (type a
  value, see the bands) and the colour table.
- Filters the list by group and keeps favourites on the card
  (`/sdcard/appdata/cheatsheets/`).
- Every label in the six languages; decimal marks follow the language.

**What it does not do**
- Search: the app API has no system keyboard to type into.
- Translate HTTP reason phrases, which are English in the RFCs.
- Show 6 GHz power classes (LPI, VLP, standard power).

**Needs** the card. All boards.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[CHEATSHEETS.md](CHEATSHEETS.md).

## Walkie Talkie

![Walkie Talkie in portrait](../images/apps/walkie-portrait.png)
![Walkie Talkie in landscape](../images/apps/walkie-landscape.png)

Push-to-talk voice on the licence-free PMR446 band, compatible with ordinary
analogue walkie-talkies. Verified on V1 with either radio, against
analogue walkie-talkies.

**What it does**
- 16 channels (446.00625–446.09375 MHz), CTCSS (38 tones), a squelch with a
  monitor, a level meter, a hold-to-talk or tap-to-talk button and a time-out.
- Adopts the code heard on a channel ("Use it").

**What it does not do**
- Scan, VOX, DCS codes (no independently verified vectors), digital dPMR
  channels.
- Hear or send Meshtastic while open: the LoRa radio is lent.
- On an SX1262, sound as clean as on an LR2021 when receiving.

**Needs** the LoRa radio and the audio path (`present`). V1 with either chip, V2
and AIR; V2/AIR radio and audio paths are built, with hardware checks owed.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [K](../ROADMAP.md#k--keyboard-accessory-radios) · **Design**
[WALKIE.md](WALKIE.md).

## wM-Bus

The water, heat, gas and electricity meters around you on 868.95 MHz
(wireless M-Bus T1 and C1), as an external app. It only listens.

**What it does**
- Lists every meter heard: what it measures, maker, number, mode, signal and
  whether it is readable, encrypted, opened with your key or so far heard
  only with errors.
- Shows a meter's readings (OMS records, with the models and flags of 110
  wmbusmeters drivers, or the own layouts of Techem, Apator, BFW, BMETERS,
  Diehl, GWF, Landis+Gyr, Qundis and Zenner), its status flags, its message counter, frame count, interval, layers and last frame.
- Opens AES mode 5, mode 7 (with its CMAC checked) and the ELL's AES-CTR with
  keys from `/sdcard/appdata/wmbus/keys.txt`, and says when a key is wrong.
- Listens with the keyboard's CC1101 (T1 and C1, Meshtastic carries on), the
  SX1262 (T1 and C1) or the LR2021 (one mode, or both in turns), and with the
  CC1101 and the LoRa chip at once if asked.

**What it does not do**
- Type a key on the device or log readings: the app API has no keyboard and
  no wall clock.
- Send anything.

**Needs** the card and a radio with wM-Bus: the LoRa chip on every board, or
the keyboard accessory's CC1101. The LoRa chip pauses Meshtastic while it
listens.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[WMBUS.md](WMBUS.md).

## Sensors

Weather stations and tyre pressure sensors around you on 315, 433.92, 868.3
and 915 MHz, as an external app, the way rtl_433 hears them. It only listens.

**What it does**
- Lists every sensor heard: station or tyre, protocol, number, channel, band,
  temperature, humidity or pressure, and a low battery.
- Shows a sensor's values, their lowest and highest since the app opened with
  a line of every transmission, battery, signal and when it was last heard;
  names it, and pins it so it is listed the next time.
- Decodes with Flipper's Weather Station protocols (26, OOK) and the TPMS
  Reader's (38, FSK and OOK), and lists every burst, decoded or not; saves an
  undecoded one as a Flipper RAW `.sub`.
- Listens with every radio of the board at once, each on its own band:
  the keyboard's CC1101 (OOK and FSK), the LR2021 and V1's SX1262 (OOK), or
  alternating 433.92 and 868.3 MHz.

**What it does not do**
- Log readings over time: the app API has no wall clock.
- Hear FSK tyre sensors without the keyboard's CC1101.
- Send anything.

**Needs** the card and a radio with level runs (`pulses`): the LoRa chip on
every board, or the keyboard accessory's CC1101. The LoRa chip pauses Meshtastic while
it listens.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[SENSORS.md](SENSORS.md).

## Cell Scanner

The 2G cells around you at 900 MHz, the NB-IoT ones at 800 MHz, the network for
meters and trackers, and the 4G and 5G ones between 1850 and 2700 MHz, as an
external app, from what each one broadcasts. It only listens.

**What it does**
- Searches the kinds of cell you choose, among those the board receives, and
  keeps the others with the time they were found.
- Lists the cells by operator with their frequency, width, who shares them and
  their signal.
- Reads a cell on opening it: band, networks, tracking area, cell number,
  physical code, access, whether it offers 5G, reference power and neighbours;
  then follows its signal with a graph of the last minute.
- For a 2G cell, its channels, area, number, code and the beacons it announces.
- For an NB-IoT cell, both its frequencies, where its carrier is against the
  operator's 4G, the levels of coverage and the carriers it announces.
- Draws a cell's neighbours, 2G to 5G and NB-IoT, telling those received here
  from those only announced.
- Shows the spectrum of each band with the cells over it.

**What it does not do**
- Receive 3G, 2G outside 900 MHz, NB-IoT outside 800 MHz, or 4G and 5G below
  1850 or above 2700 MHz: those appear only as neighbours.
- Read TDD cells, or 5G with 30 kHz synchronisation signals.
- Place cells on a map: they do not broadcast where they are.
- Read paging, follow phones, join a network or send anything.

**Needs** the card; for 2G and NB-IoT, a board with the LR2021; for 4G and 5G, a
T-Display-P4 V1, whose ESP32-C6 is their receiver, with the Wi-Fi connection
off (the app has a button for it). Meshtastic, Bluetooth and the Wi-Fi scans
pause while it receives.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[CELLS.md](CELLS.md).

## LoRaWAN

The LoRaWAN devices and networks around you on Europe's 868 MHz band, as an
external app. It only listens.

**What it does**
- Lists every address heard with its network, spreading factor, signal and
  whether it was the network replying or the device sending, and the devices
  asking to join.
- Shows a device's counter, interval, port, how many encrypted bytes, its last
  signals and the network's orders sent in clear.
- Listens to the networks' replies (869.525 MHz), to the devices (868.1, 868.3
  and 868.5 MHz in turns) or to both in turns, and marks what does not look
  like LoRaWAN as doubtful.

**What it does not do**
- Decrypt anything, check who a frame is from, or say which gateway sent it:
  frames do not carry it.
- Hear other channels of a network, or other regions' bands.
- Keep the devices heard after it closes, or send anything.

**Needs** the card and a LoRa radio (`lora`). Meshtastic pauses while it
listens. An external antenna by a window makes the difference.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[LORAWAN.md](LORAWAN.md).

## Drone Detector

The DJI drones around you, by the DroneID they transmit over their video
radio, as an external app. It only listens.

**What it does**
- Lists the drones heard, with their signal, whether they fly and their
  generation of radio, and those of the last 30 minutes that are gone.
- Warns of a possible DJI drone by its video link in 2.4 GHz, before it is
  identified: that there is one, not which, where or how many.
- Shows each one's signal over the last five minutes.
- Settings: that warning, how long and how often it looks for links, and the
  DroneID channel.
- On the older drones (O2, O3): model, height, speed, position, pilot's
  position, the distance between both and the serial number. **O2 checked on
  published recordings, not yet received by the board; O3 not at all.**

**What it does not do**
- Read an O4 or O4+ drone's position, height, model or serial number: they are
  encrypted, and only an identifier of the flight is open.
- Identify at once: the first frame can take more than ten minutes, and finding
  none does not mean that there is none.
- Detect other makers' drones, or say how far one is.
- Receive Remote ID: that is [Air traffic](#air-traffic).
- Keep a history.

**Needs** the card and a T-Display-P4 V1, whose ESP32-C6 is the receiver
(`iq`), with the Wi-Fi connection off: a button in the app does it. Meshtastic,
Bluetooth and the Wi-Fi scans pause while it listens.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[DRONES.md](DRONES.md).

## APRS

The amateur radio stations, weather stations and voice repeaters that
LoRa-APRS announces around you, as an external app. It only listens.

**What it does**
- Lists every station heard, with what it is, its distance and direction, its
  signal, and whether it came straight or through a digipeater.
- Lists the voice repeaters announced, with the frequency to listen on, the
  one to transmit on, the mode, the tone and the range.
- Puts everything with a position on Maps, and goes from a point to its
  station and back.
- Keeps what it heard on the card for 30 days, and deletes it when asked.
- Listens on Europe's channel (433.775 MHz), Poland's or the United Kingdom's.

**What it does not do**
- Send anything, by radio or to the internet, or ask the internet for
  stations.
- Know a repeater that nobody announces over APRS, or check what is announced.
- Listen while it is closed.

**Needs** the card and a LoRa radio (`lora`); the location, for distances.
Meshtastic pauses while it listens. An external antenna by a window makes the
difference.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[APRS.md](APRS.md).

## Sky

The sun, the moon, the planets and what is coming in the sky, for where you
are and any day from 1900 to 2100, as an external app.

**What it does**
- **Sun**: rise, set and the direction of each, twilights, the blue and golden
  hours, the day's length and its height at any minute; and a whole year in
  one drawing.
- **Moon**: phase, distance, rise, highest and set, and the next four phases;
  and a calendar with the moon of each day.
- **Planets**: a map of the sky with Venus, Mars, Jupiter, Saturn and Mercury
  through the night, and between what hours each is seen.
- **Events**: eclipses as seen from here or from another place, the main
  meteor showers with their best hours, seasons, phases and supermoons.
- **Satellites**: when the space station, Tiangong, Hubble and others are seen
  with the naked eye, and when weather and amateur radio satellites pass, with
  their frequencies corrected for the Doppler shift.
- Works without internet but for the satellites' orbits, which it downloads and
  keeps; and with the position typed in when there is no GPS.

**What it does not do**
- Know the weather, or the mountains and buildings on your horizon: the times
  are for a flat one.
- Identify what the board points at.
- Warn when it is closed.

**Needs** the card and the clock set; the location once, or a position typed
in.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[SKY.md](SKY.md).

## FM radio

Broadcast FM, 87.5 to 108 MHz, on the LoRa radio, as an external app.

**What it does**
- Plays a station through the speaker or the headphones, in mono.
- Searches the band and lists what it finds with its signal.
- Shows the name, programme type and text the station sends (RDS).
- Keeps favourites, with the name sent or one of your own.

**What it does not do**
- Record, or go on playing once closed.
- Choose the antenna or the volume: Settings and the control centre do.

**Needs** the card and a board with an LR2021, and in practice an FM antenna on
the external connector: the internal one is far too short. Meshtastic pauses
while it plays; choose the internal antenna again afterwards.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[FM.md](FM.md).

## DECT Scanner

The bases of the cordless phones around you, as an external app. It only
listens.

**What it does**
- Lists the bases heard, home or business, with their channel, their identity
  and their signal, and marks the ones never heard before.
- Follows one with a large signal and its last minute, to walk towards it.
- Shows what a base announces: GAP, authentication, encryption and whether it
  takes a new handset now.
- Shows how strong each of the ten channels is, and the bases on it.
- Keeps the names you give them, on the card.

**What it does not do**
- Say whether a phone is in use, or show numbers or conversations.
- Say who made a base or how far it is.
- Receive the DECT of other regions, or DECT NR+.

**Needs** the card and a T-Display-P4 V1, whose ESP32-C6 is the receiver
(`iq`), with the Wi-Fi connection off: a button in the app does it. Meshtastic,
Bluetooth and the Wi-Fi scans pause while it listens.
**An external app**: installed from its own release onto the microSD
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)), not part of the firmware.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[DECT.md](DECT.md).

## Store

![Store in portrait](../images/apps/store-portrait.png)
![Store in landscape](../images/apps/store-landscape.png)

The published external apps, installed onto the microSD over the network.

**What it does**
- Lists every app in the catalogue with its icon, category, version and
  description; chips filter by category.
- Says per app whether it installs, updates, is installed, or cannot run here,
  and why (a capability the board lacks, a newer API).
- Installs and updates, one after another, with Update all for every update.
  Each package is checked for length, SHA-256 and signature before it replaces
  anything; Home shows the app as soon as it lands.
- Lists the installed apps and uninstalls them, after asking, with or without
  a network; a development folder goes with every file in it.

**What it does not do**
- Install a package signed by a key the firmware does not trust.

**Needs** the card; the catalogue needs an Internet connection. All boards.
**Status** [E](../ROADMAP.md#e--external-apps) · **Design**
[STORE.md](STORE.md).

## Updates

![Updates in portrait](../images/apps/updates-portrait.png)
![Updates in landscape](../images/apps/updates-landscape.png)

The firmware of both chips, from the microSD card.

**What it does**
- Shows what is installed: the system (version, slot, date) and the
  co-processor, and whether it is the one the system carries.
- Lists every firmware file in `/update` and the card root, recognised by its
  **header**, not its name: *System + co-processor*, *Co-processor only*, or
  *Not compatible with this device*.
- Installs with a confirmation that lists its checks; the system can be
  installed keeping the current co-processor. The write happens under a
  full-screen curtain; a system install restarts into the new image and rolls
  back by itself if it does not boot.

**What it does not do**
- Download from the Internet (shown as coming soon).

⚠️ On battery alone it will not write below 50 %; on a cable there is no
minimum.

**Needs** nothing (the card, to find files). All boards.
**Status** [U](../ROADMAP.md#u--firmware-updates) · **Design**
[UPDATES.md](UPDATES.md).

## Settings

![Settings in portrait](../images/apps/settings-portrait.png)
![Settings in landscape](../images/apps/settings-landscape.png)

Five sections, in both orientations: **Connections**, **Display & sound**,
**Security & preferences**, **Location & maps**, **System**.

**What it does**
- **Connections**: airplane mode; Wi-Fi (join, saved networks, the network's
  details); Bluetooth (and connecting a computer or phone to manage the card,
  with the remembered devices: [FILE-SERVICE](../FILE-SERVICE.md)); Remote ID;
  Meshtastic (region, radio profile,
  power and airtime); **Antennas** (V1 only: the LoRa radio's internal or MMCX
  antenna, the apps sharing it on LR2021, and a warning before External -- the
  status bar shows EXT whenever External is chosen); Ethernet; manufacturer
  tables; the ADS-B aircraft database (LR2021 only).
- **Display & sound**: brightness, screen-off timeout, rotation, sound and
  haptics (ringer mode, keypress vibration), notifications (banner, per-app
  permission).
- **Security & preferences**: lock screen and PIN, keyboard (which keyboards,
  the accessory's backlight, LEDs and rotation), language, date and time, Home
  and wallpaper.
- **Location & maps**: GNSS, map tiles (source, cache, download).
- **System**: power and battery (level, draw, voltage, temperature, health,
  power source), sensors (compass calibration), storage (card and internal,
  pruning, and whether a computer on USB must be allowed on the screen before
  it reaches the card: [FILE-SERVICE §1](../FILE-SERVICE.md#1-access)),
  background services, about, factory reset.
- Every control the control centre also owns follows it live.
- Every detail screen, including nested network and database pages, uses 32 px
  horizontal margins and 32/26/20 px typography. Content groups stack in
  portrait and use two columns in landscape. Long labels reflow above controls;
  rotation preserves form drafts. Standard actions have 96 px targets, or
  112 px for primary actions. The control-centre editor separates controls
  from optional blocks.
- Brightness, volume, vibration strength and keyboard backlight include numeric
  percentages. Date and time shows a live format preview. Notification switches
  allow notifications when checked. Language requires Apply and restart.
- About saves the device name explicitly. Maps saves the provider URL and key
  together, validates URL placeholders and shows live download counters. Save
  failures preserve the live configuration. Database and cache deletion asks
  first; completion feedback expires after three seconds.
- Home offers six named background colours in a three-column grid with
  112 px selection targets. Reset order restores the shipped app order.
  A local success message disappears after three seconds; it neither changes
  the action label nor adds a notification. Save errors remain beside the action.
- Lock screen shows whether a PIN is configured. Setting or changing it requires
  two matching six-digit entries. Removing it requires the current PIN in a
  cancellable modal. Password fields stay numeric and private. A failed save
  preserves the active PIN; successful saves clear the drafts.
- GNSS separates positioning from diagnostics. Its switch and receiver state
  follow the service live, distinguishing disabled, standby, searching and a
  recent 2D/3D fix. Restart options explain quick, orbit, cold and factory modes.
  Cancel and Restart stay outside the scrollable options, and factory mode asks
  for a second confirmation. Restart feedback acknowledges the request, not a
  completed satellite acquisition. Opening Settings does not acquire the receiver.
- Factory reset explains that saved settings are erased and initial setup opens
  after restart. Internal files and microSD files are preserved. The action has
  a 112 px target; a shared modal asks for confirmation with separate 96 px
  Cancel and Reset actions, stacked in portrait and side by side in landscape.

**What it does not do**
- Accounts, backup or restore; a factory reset clears settings, never the card.

**Needs** nothing. All boards; the battery screen has no gauge on V2 and the
AIR yet.
**Status** [Phase 1](../ROADMAP.md#phase-1--os-shell).

## Power

![Power in portrait](../images/apps/power-portrait.png)
![Power in landscape](../images/apps/power-landscape.png)

The power menu as a tile, because V1 has no power button.

**What it does**
- **Power off** (a second tap confirms; the card is unmounted first) or
  **restart** (on V2 and the AIR a full power cycle, letting the rails
  discharge). Not offered while a firmware write is running.

**Needs** nothing. All boards.
**Status** [Phase 0](../ROADMAP.md#phase-0--platform-build-and-bring-up).

---

## Two rules these apps are built to

**A limitation belongs on screen, not in this file.** Alarms' "only while
powered on", the tracker watch's rotating-address gap, the scanner's "distance
is an estimate" — each is drawn in the app, in six languages. This document
records them; it is not where the user finds them.

**A control that cannot work is worse than no control.** The screenshot tile
appears only when there is a card to write to. A gated app is dimmed and, when
tapped, says which switch to go and find. An action the device cannot perform is
shown off, with the reason written on the button.
