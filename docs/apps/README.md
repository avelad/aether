# The apps

One entry per app on the Home screen, in registration order — which is also the
order the grid draws them, four to a row.

**This is what each app *is* and what it cannot do.** How to build one is
[APP-PATTERN.md](../APP-PATTERN.md); what is finished and what is not is
[ROADMAP.md](../ROADMAP.md). Nothing here repeats those.

A ⚠️ marks a limitation the user will meet in normal use. Every one of them is
**stated on screen in the app**, not only here: the rule this project settled on
is that a limitation discovered at 06:45 is not acceptable, so the app says it
before it matters.

**Apps with a design document of their own**, in this folder:
[Remote ID](REMOTEID.md), [Meshtastic](MESHTASTIC.md), [NFC](NFC.md),
[Sub-GHz](SUBGHZ.md), [Espectro](ESPECTRO.md) and [Updates](UPDATES.md). The
Bluetooth and Wi-Fi apps share the scanner design in
[SCANNERS.md](../SCANNERS.md); joining a network is [WIFI.md](../WIFI.md).

---

## Home / Launcher

The springboard: clock, date, and a grid of tiles over a colour the user picks.

Tiles can be dragged to rearrange, and the order is stored **by app id, never by
index** — a firmware update that adds an app would otherwise silently reshuffle
everything the user arranged. Unknown ids in the stored list are skipped (an app
was removed); registered apps missing from it are appended (an app was added).

A dimmed tile is an app whose gate is unmet. Tapping it explains why for five
seconds — see [APP-PATTERN.md](../APP-PATTERN.md) § Gates.

## Maps

An offline slippy map from tiles on the microSD, at the standard
`{z}/{x}/{y}` layout so any downloader produces a usable tree. Tiles decode on
the P4's **hardware JPEG decoder** — a screenful is ~18 tiles and software
decoding would not keep up — into an LRU of decoded RGB565 buffers, so panning
re-blits rather than re-decodes.

PNG tiles are drawn too, from `.png` beside `.jpg`, but are not preferred and
never will be: there is no hardware PNG path on this chip, so each costs perhaps
twenty times a JPEG. The downloader still refuses to *fetch* PNG; refusing to
*display* it was a different decision wearing the same justification.

Maps also carries the **Remote ID overlay** — aircraft, their tracks, the
operator and the take-off point — rather than Remote ID growing a second map.
An aircraft inherits the pan, the zoom and the cached tiles that already work.
Tapping a drone selects it; the card names it and leads to its full detail.

⚠️ With Remote ID listening there is no Wi-Fi (one co-processor, one mode), so
online tiles then arrive only over wired Ethernet. This is why the Phase 4
prefetch is a headline feature rather than a nicety.

**OpenStreetMap attribution is mandatory** whenever OSM-derived tiles are on
screen, however they reached the card. Nothing may cover it.

## Compass

Reads the magnetometer. Works with no GPS at all, which is why it sets none of
the gates.

## Level

A spirit level from the accelerometer, in two views: a bubble for a flat
surface, a horizon line for a wall. Tap to zero against whatever the surface
actually is.

⚠️ **The axis signs are assumed, not measured.** Nothing has felt real gravity.
Two conventions are marked with `SIGN CHECK` comments in
[`app_level.c`](../../components/app_level/app_level.c): the bubble rises to the
*high* side, and rolling the case clockwise moves the horizon clockwise. If
either runs backwards on the board, flip the sign **at its labelled site** — not
downstream, where the next person finds two compensating errors.

## GPS Info

Satellites, fix quality, constellations, and the receiver's own state. Needs
GNSS switched on.

## Camera · Gallery · Recorder · Music · Files

The microSD apps. Each needs a card mounted and says so when there is none.

Camera and Recorder are the two whose hardware is least proven: the simulator
deliberately returns *no* frame and *no* microphone rather than faking either,
because a simulator that pretends to have hardware is worse than one that admits
it does not.

## Notes

A plain-text editor over the microSD. Three traps were found by reading LVGL
rather than assuming it:

- ⚠️ **The Enter key had to be built.** `os_input` mapped `LV_SYMBOL_OK` to
  *closing the keyboard*, and no newline key existed in any of the six layouts,
  because every caller before Notes was a single-line field. The bottom-right
  key is now shared: a newline glyph over a multiline field, the tick over a
  single-line one — and the accessory keyboard's Enter makes the same split by
  asking the focused field for its `one_line` flag, never a remembered one. It
  used to read a global written on focus, and the field an opening screen
  auto-focuses sends no focus event: letters went in, Enter did nothing.
- **Dragging already means scrolling.** LVGL selects text by dragging across it;
  on a long note, dragging is also how you scroll. Both cannot be the default,
  so selection is an explicit mode.
- **Character indices are not byte offsets.** LVGL reports selections in
  characters; C string operations need bytes. Our text is UTF-8 and the custom
  font exists precisely for á é í ó ú ñ ü ç ß, so treating one as the other
  slices a character in half and corrupts the file — and only for people who
  type accents, which is five of the six languages. `os_text` is that
  arithmetic, host-tested.

## Calendar

A month grid with the first day of the week following the locale. Events are
parked until there is a reason for them; the grid and the date arithmetic
(`cal_dates`) are host-tested on their own.

## Calculator

Scientific keypad plus a session history, with the **unit converter inside it**
rather than beside it: converting is arithmetic on a number you often just
calculated, and a separate app would mean retyping it.

The engine (`calc_engine`) and the converter tables (`conv_engine`) are pure C
and host-tested. Fonts were the interesting problem — the keypad needs maths
glyphs the UI face does not carry, solved from DejaVu Sans, which LVGL already
vendors with its licence, rather than deepening the licence surface.

## Stopwatch · Timer

⚠️ **The counting does not live in the app.** `lv_tick` stops being trustworthy
the moment the screen sleeps, and an app that is closed is not running at all.
Both read `chrono`, a host-tested monotonic source, and both keep running with
the app shut — `svc_timer` owns the countdown and posts the notification.

⚠️ **The device cannot make a sound of its own.** `os_audio` exposes volume and
the three-state ringer and nothing else: no tone, no beep. The board HAL has
only raw PCM. A timer therefore ends in a notification and a vibration, not a
chime, until somebody writes a tone generator.

## Alarms

The promise, stated exactly, permanently on screen in all six languages:

> **An alarm rings while the device is powered on. The screen may be off or
> locked; the device may not be.**

⚠️ That is the one thing about this feature that will surprise someone, and
discovering it at 06:45 is not acceptable. There is no sleep support anywhere in
this firmware — `esp_sleep` appears nowhere — so there is nothing to wake *from*.

The PCF8563's hardware alarm is armed alongside every scheduled one and its
interrupt is genuinely wired (`PCF8563 INT → XL9535 IO12 → expander INT → P4
GPIO 5`), so the path to a future power-off alarm exists. Today the chip is a
**backstop**: a battery-backed second opinion that survives the system clock
being yanked by SNTP or a GNSS fix.

Alarms is also what forced the internal filesystem. Notes and Calendar were put
on the microSD deliberately to avoid that work; an alarm cannot be, because an
alarm that vanishes when you pull the card is not an alarm. That is why
`os_store` exists, on LittleFS rather than the SPIFFS the partition line named
for two years: this is a battery device with no graceful shutdown, and a store
that cannot survive a power cut is the wrong foundation for something whose
whole job is to still be there tomorrow morning.

## Remote ID

The aircraft broadcasting ASTM F3411 identification around you: a live list, a
detail with every field the standard defines, and the map overlay.

Aircraft are keyed by **UAS ID, not by transmitter address** — a transmitter
that rotates its address mid-flight is one aircraft, not a stream of new ones.
An absent field reads as absent rather than as zero, because 0,0 is a real place
in the Atlantic.

A new aircraft raises a notification with the app closed.

⚠️ Aircraft live in RAM and are gone at reboot, deliberately — see
[ROADMAP.md](../ROADMAP.md) Phase 5 for why the persistent log was rejected.

Remote ID transmitters are deliberately **absent from the Bluetooth and Wi-Fi
scanners**: a drone 60 m up is not a gadget in a Bluetooth list, and the same
advertisement must not be counted twice.

## Bluetooth

A passive BLE scanner. Every device it lists came from an advertisement it
overheard; it transmits nothing unless you explicitly switch active scanning on,
and the setting says what that costs (it emits a `SCAN_REQ`).

It identifies thirteen kinds from the advertisement alone — iBeacon, the four
Eddystone frames, Apple Continuity and Find My, Swift Pair, Fast Pair, Tile,
Xiaomi, Tuya — and estimates distance from signal strength.

⚠️ **Distance is an estimate**, from a log-distance model over a smoothed RSSI.
It is a shape, not a measurement.

It names the **maker** two ways where it can, and they answer different
questions: the Bluetooth SIG company from the manufacturer data is what the
device *says* it is; the IEEE address block is what its address says, which a
device cannot choose. The second is only offered for a public address — a
random or resolvable one belongs to nobody, so naming a vendor for it would be
a fiction.

⚠️ Both need lookup tables that are **not part of the firmware** — about a
megabyte, changing monthly. The device downloads and builds them itself (Settings › Fabricantes); `tools/build-vendor-db.sh` compiles the same builder for the host to fill the simulator. They belong
in `/store`, the LittleFS partition in internal flash — NOT on the microSD, as
this said for a year. Settings › Storage says whether they are there. Without
them the scanners show the address.

Getting them onto a device that is already assembled means rewriting that
partition, which holds alarms, contacts and the mesh config as well. With the
current partition table, read it with `esptool read_flash 0xC30000 0x3D0000`,
add the two files to the image with littlefs-python, and write it back. Read
first, always — the partition is the user's data and the copy is the only way
back. Devices still using the previous table have `storage` at `0xA30000` with
size `0x5D0000`; back up their files before flashing the new table, then create
a new, smaller LittleFS volume and restore the files that fit.

The **unwanted-tracker watch** rides this same scan. It warns when a findable
tag has stayed with you *across a real distance* — not merely for a long time,
because sitting in a café for an hour would qualify every tag in the room. It
needs GNSS for exactly that reason.

⚠️ A tracker that rotates its Bluetooth address every few minutes is not caught
this way. Apple's separated-mode AirTags rotate slowly enough; a detector that
implied otherwise would be worse than none.

## Wi-Fi

A Wi-Fi analyser: the networks in range with signal, channel, width, PHY and
security; channel crowding; a signal-over-time graph; and a rating.

**The band is read, never asserted.** It used to say "This board is 2.4 GHz
only" and explain that 80/160/320 MHz cannot exist here — true of a C6, false of
a C5, and a claim about hardware the app cannot see. It names the bands the
channels it was given fall in, so a co-processor that hears 5 GHz simply
produces 5 GHz channels and the label follows.

The channel model is 22 MHz wide, not 20 — the spectral mask is what overlaps,
not the nominal spacing. A 20 MHz model reports zero overlap at Δ4 and would
happily recommend channel 5 next to a loud access point on 1. A bonded HT40
network occupies 2 × 22 MHz, not 40: modelling it as exactly 40 leaves it
covering 0.95 of its own primary.

Each row also names the access point's maker, from its BSSID's address block —
the same table the Bluetooth scanner uses.

Works off **either** the Remote ID sniffer or a Wi-Fi station scan — both list
networks, so either will do.

## Network

Tools for the active Ethernet or Wi-Fi connection. **Explore LAN** sends ARP
requests only to the current IPv4 segment (at most one /24) and lists detected
devices with MAC, known manufacturer, gateway and ICMP response time. **Services**
looks for common mDNS announcements. **Ping** graphs round-trip times;
**Route** lists ICMP hops; **Ports** checks eight common TCP ports. Ping, Route
and Ports accept an IPv4 address or domain, including `.local` names via mDNS.

The launcher requires an IP connection. A timeout means only that a device or
hop did not answer; it does not prove the device is absent or a port is closed.
The simulator shows labelled example data and does not scan the host computer's
network.

## Sub-GHz

The 300–928 MHz radio on the keyboard accessory, so **the app is not on Home
without the keyboard** — the chip is on a board that is not plugged in, which is
not the same as a setting somebody turned off.

Four segments. **Escuchar** listens on one frequency and lists what the
decoders recognise — 23 fixed-code families, Flipper Zero's own, each row
showing the key that protocol found and how many times the parcel repeated.
**Grabar** records the raw timings, which is what the interesting signals need:
most of what a remote sends has no decoder, and a recording replays verbatim
without anyone having understood it. **Guardados** is the microSD — Flipper's
own `.sub` files, so they interchange with a Flipper — one file per signal,
swipe-to-delete. **Analizar** sweeps the band and says where a signal is, and
hands the channel it found to Escuchar.

The frequency chip also names the **antenna path** in circuit (315 / 434 /
868 MHz), because the module filters one band at a time and a frequency on the
wrong path hears nothing. Picking a frequency moves the switch; you are never
asked to do it yourself.

⚠️ **Sending asks first, every time**, naming the protocol, the frequency and
the modulation about to go out. Transmitting is regulated and it is the one
thing in this app a person is answerable for. There is no jammer, no continuous
carrier and no rolling-code brute force here, and there will not be.

⚠️ **Rolling-code remotes are not decoded** (Keeloq, Somfy, Security+ and the
rest): they need a manufacturer keystore this build does not carry. Nice FloR-S
is the exception that is *named* — the app says it is a rolling code and cannot
be replayed, rather than showing nothing. Any of them can still be recorded,
and a recording of a rolling code opens nothing twice, which is the point of a
rolling code.

⚠️ Saved signals are **Aether's own `.asub` format**, not a Flipper `.sub`. The
timings inside are the same convention, so the conversion is small, but the
files do not interchange yet.

## Updates

The firmware of both chips, from the microSD card: what is installed (the
system, its slot and date; the co-processor, and whether it is the one the
system carries), where updates come from (the card; the Internet is shown as
coming soon), and every firmware file in `/update` and the card root.

A file is recognised by its own header, not its name, and is one of three
things: **System + co-processor** (a P4 image, which carries its co-processor),
**Co-processor only**, or **not compatible with this device** — said in exactly
those words, never naming the board it was for. Installing asks first, with the
checks it made; the system can be installed keeping the current co-processor.
Writing raises the same full-screen curtain as every firmware write, and a
system install restarts into the new image, which the bootloader abandons if it
does not start. See [UPDATES.md](UPDATES.md).

⚠️ On battery alone it will not write below 50 %; on a cable there is no
minimum. The confirmation says which applies and why the button is off.

## Settings

Grouped the way a phone groups them: connections first, then the device, then
the sensors, then the dangerous end. Each radio has its own row with its state
beside it and its own screen behind it; airplane mode carries its switch in the
row, because there is nothing behind it to drill into.

Every control here that the control centre also owns follows it live — the shade
opens *over* this screen, so a switch that read its value once would sit there
showing the old position while the tile above said the opposite.

---

## Two rules these apps are built to

**A limitation belongs on screen, not in this file.** Alarms' "only while
powered on", the tracker watch's rotating-address gap, the BLE scanner's
"distance is an estimate" — each is drawn in the app, in six languages. This
document records them; it is not where the user finds them.

**A control that cannot work is worse than no control.** The screenshot tile
appears only when there is a card to write to. The Wi-Fi screen offers no "Join"
button while the co-processor that would do the joining does not exist. A gated
app is dimmed and, when tapped, says which switch to go and find.
