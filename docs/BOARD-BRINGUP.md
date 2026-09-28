# Bring-up: what to do the day the board arrives

Written against the LILYGO driver at `7d01866` / `cpp_bus_driver 24d8e10`, with
the API surface read rather than remembered. Every item below names what to
measure and what would count as a failure, because a bring-up list whose items
cannot fail is a wish list.

Ordered by *what is unverifiable without hardware and blocks everything else*
first.

---

## 0. What the board answered on day one

The board arrived on 2026-08-17 and booted. Facts, from its own log rather
than from a datasheet:

| | |
|---|---|
| Silicon | **ESP32-P4 rev v1.0** — pre-production. efuse block rev v0.3 |
| MAC | `30:ed:a0:e1:c2:ca` |
| Panel | **RM69A10 AMOLED, 568×1232** — *not* the HI8561 TFT |
| PSRAM | 32 MB, hex (x16), 200 MHz, AP vendor die |
| Radio | SX1262, auto-detected by the driver |
| Gauge | works: 98–99 % on first read |
| microSD | mounts and reads: 500 MB card, 4-bit bus, sector 512 |
| Internal heap after boot | ~198 KiB free, plus the 32 MB PSRAM pool |
| Screen | **lights, and shows the UI** — after the fix below |
| Ethernet | comes up ~13 s in |

**Two of the questions below are answered by that table, and one of them is
answered by being made irrelevant.**

**The panel is an AMOLED, so §1's backlight question does not apply to this
board.** There is no LED string: the panel is the light source and brightness
is a DCS command, which is what `board_set_brightness` already does when
`screen_type()` is not `kHi8561`. The question stays in §1 because a HI8561
variant exists and the code still supports it — but nothing on *this* device
depends on the answer.

*It also produced a bug.* The readiness table asked
`IsHi8561BacklightReady()` unconditionally, so the first boot reported
`missing=backlight` on a device with nothing wrong with it — and
`board_degraded()` feeds Settings › Acerca de, which would have drawn a red
fault row. Fixed; the same boot now reports no missing peripherals at all.

**`Init(kSync)` costs 5180 ms.** §3 listed timing `kAsync` as open and had no
number to compare it against. Now it does, and the number is worse than the
entry implies: **the device shows nothing for the first five seconds**, and the
driver is the whole of it — LVGL is up 0.7 s later. This moves `kAsync` from
"worth timing" to the largest single boot cost we have measured.

### The screen was black, and every instrument said it was fine

Worth writing down because the diagnosis had nothing to hold on to. The driver
reported `InitRm69a10 success`. The DPI callbacks registered `ESP_OK`. Every
DCS write returned true, every DSI transfer completed and signalled
flush-ready, LVGL redrew partial regions on schedule, and the frame buffer held
the right pixels. Four full-screen solid colours pushed straight at the panel
at brightness 255 showed nothing.

`Rm69a10::Init()` ends its sequence with `SLPOUT` and `DISPON` — and *then*
calls `StartTransmit()` to bring the DPI stream up. `DISPON` therefore arrives
with no video behind it, and this panel does not stay on through that. The
sequence also sets brightness to 0 deliberately (the vendor's own comment says
so), so nothing downstream could compensate.

**LILYGO's application was the evidence, for the third time.** `InitDevice()`
waits for the screen and then calls `SetScreenSleep(false)` — `SLPOUT` then
`DISPON`, re-issued with the stream running. That one call was the whole
difference between their firmware lighting this board and ours not.

*The generalisation worth keeping:* every check we had confirmed that **we had
sent the right things**. None of them confirmed that **the panel was emitting**.
The probe that finally split the problem in two — solid colours, before LVGL
draws anything — took ten minutes and should have been the first thing tried.

### Three stack frames larger than the stacks under them

The first boot with a microSD card in the slot was a panic loop:
`Stack protection fault`, task `lvgl`, stack pointer ~12 KB below its bounds.
`reminder_tick()` declares `ical_event_t day[32]`, and `sizeof(ical_event_t)`
is 880 bytes — **a 27.5 KB frame on a 16 KB task**.

It needed the card because it needed *data*: with an empty calendar,
`svc_calendar_on_day()` returns without writing a byte into the array, so
nothing ever touches the overflowed part of the frame. The board had already
run 100 s idle and a 55 s screen-off test without a murmur.

A frame that only faults once there is data in it will not be found by reading,
so the tree was **measured**: `-Wframe-larger-than=4096`. Two more, both fatal,
neither reachable from any host test — `qr_decode()` at **16,656 bytes** and
`qr_detect()` at 4,360, running on the camera's 4 KB `cam_scan` task and on the
LVGL task from Gallery. The first QR code either app resolved would have taken
the device down. Two frames were left alone after measuring them: `vcard_parse()`
at 4,384 and `draw_aircraft()` at 4,168, both LVGL-task-only, where 16 KB has
room.

**Re-run that build flag after any work that adds buffers.** It is cheap, and
it is the only check here that found bugs nobody had a symptom for.

---

### The GNSS constellation is a hardware pin, not a setting

L76K hardware manual §3.2, pin 18 `SET` (星系设置): **floating selects
BeiDou + GPS, low selects GPS + GLONASS.** This board pulls it low, which is
why the receiver emits `$GPGSV` and `$GLGSV` and no BeiDou — confirmed against
a capture of its own output.

Two things follow, and both correct earlier guesses of mine:

* Our constellation setting was always arguing with a pin. Removing it was
  right for a better reason than the one given at the time.
* **PCAS04 does not persist.** The same manual says so in as many words —
  「掉电不保存」, not saved across power loss. A commit message here previously
  claimed the module remembered mode 7 in its backup domain and that a factory
  reset was needed to take it back. That was wrong: what looked like a
  remembered setting was the pin, all along.

*Still unexplained, and worth writing down rather than dressing up:* GLONASS 70
and 86 have been reported at the same strength, nearly the same position, for
more than a day. Satellites in an 11 h 15 m orbit cannot do that. Nothing in
this manual accounts for it and neither does the parser, which now ages entries
out and rebuilds them from each GSV group. **It is an anomaly with no
explanation yet, not a solved question.**

*What the C/N0 numbers are for:* the signal view now prints dB-Hz beside each
bar. Above roughly 35 a satellite can carry its navigation message; below 30 it
cannot, and a receiver that never demodulates an ephemeris never fixes however
many satellites it lists. GPS reading 25–34 outdoors while GLONASS reads above
35 would say the antenna favours the GLONASS end of the band (1598–1606 MHz)
over GPS (1575.42) — **a reading to take, not a conclusion already drawn.**

### What the first outdoor capture said: the signal is ~10 dB short

`20260819-134130.nmea`, 4 min 40 s outdoors, 2584 sentences, **0 failed
checksums**. It ends the GNSS investigation, and not where any of the software
hypotheses pointed.

Ruled out, by measurement rather than argument:

* **Restarts** — the `MA=CASIC` banner appears exactly **once**. No restart storm.
* **Constellation** — `$GPTXT,…,MO=GB` : GPS + BeiDou, which is what we asked for.
* **The receiver** — `IC=AT6558R-5N-52-1C580901`, `SW=URANUS5,V5.3.0.0`.
* **Antenna detect** — `ANTENNA OK`, once a second, 285 times. That only means
  the detect circuit sees the DC load it expects; it says nothing about whether
  anything is radiating.
* **Our parser** — the oscillation is in the receiver's own output. Consecutive
  `$GPGSV` groups go 03 satellites, 02, 02 with PRNs entering and leaving.

What the capture actually shows:

```
$GPGSV,1,1,03,12,,,27,26,,,29,30,,,31,0*6E     <- elev and azim EMPTY
$GNGGA,114612.000,,,,,0,00,25.5,,,,,,*7B       <- quality 0, 00 sats used
```

Elevation and azimuth are empty in **all 265** reports. GGA never leaves quality
0 with zero satellites used and HDOP pinned at the 25.5 placeholder.

**Median C/N0 27 dB-Hz. GPS peaks at 33, with 0% above 35.** Demodulating the
50 bps navigation message needs roughly 35–40. No demodulation means no
ephemeris, no ephemeris means no almanac, and no almanac means no fix however
many satellites get listed.

**Two observations settle what those listed satellites are.** The capture
reports **PRN 195 at 26–27 dB-Hz** — that is QZSS, regional over Japan and the
Asia-Pacific, and not visible from Spain at all. And it reports **21 distinct
GPS PRNs in five minutes**, where a fixed point sees at most about twelve and
the visible set barely changes over that span. Both are the signature of a
receiver correlating **noise** and reporting the peaks. That is why the list
oscillates: there is nothing stable to report.

**CONFIRMED: it was the antenna.** The RF path, not the software — none of the
parser, the constellation configuration, the restart policy or the driver had
anything to do with any of it.

Worth keeping in view for how much it cost: this was chased for days through
the parser, the constellation IDs, PCAS commands, a factory reset and a
normalisation that got reverted, all of it argued from a satellite list on a
screen. One capture of the actual sentences ended it. **The wire was available
the whole time.**

The capture was taken with a throwaway recorder in Settings › GNSS that wrote
`/sdcard/gnss/*.nmea`, plus a `tools/nmea-report.py` to read it back. Both were
removed once they had done their job — they were an instrument, not a feature,
and the reasoning above is what they were for. Bring them back from
`9acd94a` if a GNSS question ever needs the wire again.

### Why not ESP-IDF's `nmea_parser`

`examples/peripherals/uart/nmea0183_parser` was considered and rejected on the
code, not on preference. In `parse_gsv`:

```c
index = 4 * (esp_gps->sat_num - 1) + item_num / 4;
```

The slot depends only on the message number **within its own GSV group**, with
no constellation dimension anywhere. `$GBGSV,3,1,…` therefore overwrites the
slots `$GPGSV,2,1,…` has just filled, and `sats_in_view` keeps whichever group
arrived last — an oscillating list beside a count that does not match it, which
is the exact defect this receiver was reported with. Beyond that: `num` is
`uint8_t`, so BeiDou's 401–437 block truncates (401 → 145); the array holds 16
where three constellations routinely exceed it; it installs and owns the UART
(`uart_driver_install`, its own task) that LILYGO's driver already owns along
with the wake sequencing; and it is an example, not a registered component —
no `idf_component.yml`, behaviour gated by the example's own `Kconfig.projbuild`
— so adopting it means maintaining a vendored copy regardless.

The deciding argument is simpler than any of those. GSV arrives here with
elevation and azimuth **empty**, which is a receiver with no almanac. No parser
can invent those fields, so no parser swap can fix it.

---

### The SKY13453 answered: it picks an antenna, not a radio

**§1's antenna question is closed, and the guess in it was wrong.** ARCHITECTURE
§2 and the assumption table in Phase 7 both asked whether this switch forces
LoRa and the co-processor to share a path, with "Meshtastic becomes exclusive
with Remote ID" as the cost if it did. It does not. VCTL picks between two LoRa
antennas: RF1 soldered to the board, and RF2 on the MMCX socket.

Found in `ALLFATHER-BV/wadamesh`, another firmware for this board, which drives
it through the same XL9535 pin we have (`IO_RF_SWITCH = 1`, our
`kSky13453Vctl`) and states the polarity plainly: **high is the on-board
antenna, low is the socket.** Their code also carries the bug they found by
getting it wrong — a per-transmit toggle that "reads as send on the on-board
antenna, listen on the external one", which is not a PA hazard but guarantees a
weak outbound signal whenever an external antenna is fitted.

*Measured here rather than taken on trust.* Alternating the two once a minute
for eight minutes, so both saw the same sky, and logging the sender with each
packet — because a median across mixed senders compares populations, not
antennas. Only one node was heard by both with a usable sample, `!f6973ca4` at
26 packets internal and 18 external, and on it **the external antenna is 4 dB
stronger** (-31 vs -35 dBm). One node is one node; what the experiment settles
firmly is that moving VCTL changes what we hear, so it is the antenna switch and
the polarity is as documented.

Our driver writes VCTL **high** once at init and never touches it again, so
every build before this one listened on the on-board antenna whatever was
screwed to the socket.

*The rule that follows is a safety rule, not a preference.* On-board is
selected again every time the radio comes up, because transmitting into an empty
socket damages a PA and a device that remembered "external" would do exactly
that the first time somebody unscrewed the antenna. External is a session
choice, in Settings › Meshtastic, and it dies with the session. And whichever is
chosen serves both directions: one antenna, transmit and receive.

### The GPS issue next door, and what it is not

`wadamesh` issue 268 is a T-Display-P4 that cannot get a GNSS fix. It is closed
with no visible resolution, and **none of it applies here** — worth recording so
nobody chases it again:

* Their symptom is `610 bytes, 10 lines in 1.2 s @ 9600 baud` with **no complete
  `$` sentence**, which is a baud or framing fault. We decode NMEA cleanly and
  always have; our fault was the antenna.
* The `voltage value 0 is out of the recommended range [500, 2700]` in their log
  is the **P4's own internal LDO** — that millivolt range is the chip's — and
  not an antenna bias. An earlier reading of this as active-antenna power was a
  guess with nothing behind it.
* Their GPS wake finding matches ours: XL9535 **IO11 must be HIGH** or the
  module sleeps and the UART goes silent. We raise it through
  `l76k->Sleep(false)`, which is why we get sentences at all.

*What is worth keeping is a disagreement in the pin map.* Theirs and LILYGO's
agree on fourteen of sixteen XL9535 pins and differ on two:

| Pin | wadamesh | LILYGO driver |
|---|---|---|
| IO6 | `IO_5V_EN` | `kAudioPowerEn` |
| IO10 | `IO_VCCA_EN` | `kUsbPhyPowerEn` |

Both maps are reverse-engineered from the same board, one by the vendor. Nothing
here needs the answer today and **nothing in issue 268 settles it** — but if a
power-rail question ever appears, this is the pair to be suspicious of. They
also power-CYCLE the rails at boot (VCCA low; 5 V high/low/high; 3V3
low/high/low, 200 ms apart), which our driver does not, and which nothing we
have measured says we need.

### The GPS issue next door: both its lessons were already true here

`wadamesh` issue 268 is a T-Display-P4 that could not get a GNSS fix. It turns
on two things, and this firmware already does both — worth recording, because
one of them we found the hard way and did not know had a name.

**The baud is 115200, not 9600.** The issue's resolution is a comment: *"GPS fix
obtained when baud is set to 115200. Everything that I had seen posted
previously had indicated that it should be set at 9600."* Their symptom at 9600
was `610 bytes, 10 lines in 1.2 s` with **no complete `$` sentence** — bytes
without framing, which is what a wrong baud looks like. LILYGO's driver tries
`Init()` and falls back to putting both the bus and the module at
`kBr115200Bps`, so we have been at the right rate from the start, which is why
we decode clean NMEA and they did not.

**The GPS wake pin is parked LOW by the driver itself.** `InitL76k()` writes
`kGpsWakeUp` (XL9535 IO11) to 0, and wadamesh's note for the same pin says
plainly that low means "module in sleep -> UART silent -> no GPS detected". Ours
recovers because `board_gps_start()` calls `l76k->Sleep(false)` to raise it —
and this is where the **300 ms settle** in that function comes from: `Sleep(false)`
only raises the pin and returns, and the UART is not valid for a while after. We
arrived at that number by measurement without knowing anyone else had hit the
same wall.

**A guess of mine that the issue does not support**, recorded so it is not
repeated: the `voltage value 0 is out of the recommended range [500, 2700]` in
their log is the **P4's own internal LDO** — that millivolt range is the chip's
— and I read it as active-antenna bias, which it is not. Our GNSS fault was the
antenna, and nothing in issue 268 speaks to it.

*One difference worth keeping.* The two pin maps agree on fourteen of sixteen
XL9535 pins and differ on two:

| Pin | wadamesh | LILYGO driver |
|---|---|---|
| IO6 | `IO_5V_EN` | `kAudioPowerEn` |
| IO10 | `IO_VCCA_EN` | `kUsbPhyPowerEn` |

Both were reverse-engineered from the same board, one of them by the vendor.
Nothing needs the answer today and issue 268 does not settle it — but if a
power-rail question ever appears, this is the pair to be suspicious of. They
also power-CYCLE the rails at boot (VCCA low; 5 V high/low/high; 3V3
low/high/low, 200 ms apart) where our driver does not, and nothing we have
measured says we need to.

---

**Still unanswered, and still blocking:** the power button's GPIO (§5c), which
no log can reveal — it needs a person reading `hardware/` at zoom. And §1's
antenna question, which needs two radios and a known sender.

**New and unexplained:** `board: open /dev/video0 failed`, seen once at 54 s.
The camera is next on the list regardless.

---

## 1. The two questions nothing in this repo can answer

**The antenna switch.** `os_svc.h` has carried this since it was written:
ARCHITECTURE §2 leaves open whether the base board's SKY13453 forces LoRa and
the co-processor to share a path in a way that breaks concurrent receive. Our
whole radio model says Meshtastic excludes nothing. **If that is wrong, the
model needs a third arm and several screens change.**

*Measure:* run Remote ID and Meshtastic together, with a known LoRa sender.
Count packets received on each with the other idle, then with the other active.
*Fails if* either count drops materially.

**Does `board_screen_off(true)` cut the backlight, or only the panel?** We call
`hi8561->SetScreenOff()`, which blanks the display. The backlight is a separate
PWM object and nothing stops it. If the LED string stays lit behind a black
panel, the screen-off timeout saves almost nothing, on the single largest draw
the device has.

*Measure:* current draw with the screen on, after the auto-off timeout, and with
`hi8561_backlight->DisableOutput()` called by hand.
*Fails if* the second and third differ.

> **Half of this one is already answered, and it was a bug.** Both panels answer
> `SetBrightness()` by writing DCS `WRDISBV` — right for an AMOLED, which emits
> its own light, and meaningless on a TFT whose light comes from an LED string
> the panel does not drive. **The brightness slider was writing to the wrong
> chip**, and the backlight sat wherever the boot fade left it: 100 %.
>
> Found by reading LILYGO's own application, `lilygobox-espidf`, which drives
> this panel through the PWM and not through the panel command. It is fixed
> here, with their quadratic map (perceived brightness goes as roughly the
> square root of luminance, so a linear duty wastes the bottom of the slider)
> and their 10 % floor. **Still needs the board to confirm the slider now moves
> anything.**

---

## 2. Airplane mode, now that it reaches the rails

`os_radio_apply()` runs at boot and `rails_follow()` after every change, so the
co-processor rail should follow the preference. **This has only ever been tested
against a stub that records what it was told.**

*Measure:* airplane mode on, then confirm the C6 is unpowered — not merely
quiet. A scope on the rail, or simply that the link does not come back without
a re-init.
*Fails if* the chip answers.

Note the cost the code already documents: cutting that rail **reboots** the
co-processor, so leaving airplane mode is a cold start and the link has to be
brought up again. If that turns out to take long enough to be felt, the
alternative is the co-processor's own sleep rather than its rail — which is what
LoRa already does here, and for the same reason.

---

## 3. What the driver offers that we do not use

Each of these is a call that exists, on a peripheral we already own, that we
never make. None is speculative; the signatures are in
`device/t_display_p4/driver.h` (`t_display_p4_driver.h` before driver 2.3.0).

| | State | Why it matters |
|---|---|---|
| Audio | **done** | `SetEs8311OperatingMode()` on all four paths: `kPlayback` when a track starts, `kCapture` when recording, `kSleep` on both stops. Stopping the I2S channel stops the *data* and powers nothing down — the ADC, DAC and analogue bias had been staying on after every track. |
| IMU | **done** | It follows the screen. It cannot be slept "when no app needs it", because auto-rotate reads the accelerometer from `os_ui` continuously whatever is on screen — but a device in a pocket has nothing to rotate, so `os_power` sleeps it with the display. |
| GNSS | **already correct** | Checked rather than assumed: `board_gps_stop()` calls `l76k->Sleep(true)` and `svc_gnss` already runs a hold-based power policy. Nothing to do. |
| Screen | open | `SetScreenSleep(bool)` — see §1. **On this board the panel is the light**, so there is no LED string left lit behind a black screen; what is left to measure is whether sleep beats off on an AMOLED |
| Power off | **built, untested on hardware** | The long-press menu exists (`os_powermenu`), and `board_prepare_power_off()` is called from it. **The button's GPIO is still unknown** — `OS_POWER_BUTTON_GPIO` is -1 and the task does not start, so on the board this menu is unreachable until somebody reads the pin off `hardware/`. |
| Boot | **measured: 5180 ms** | `Init(kSync)` serialises every peripheral bring-up, and on real hardware that is five seconds of black screen before LVGL even starts. `kAsync` is now the biggest boot win available — see §0 |
| Logs | open | runtime log levels (`80e74fc`) — turn the driver's chatter down in a release build |

*Each of the two done above needs a current measurement either side to be worth
anything. **A power change nobody measured is a power change nobody made.***

---

## 4. Two things the update exposed that are worth a second look

**Per-peripheral init status — done.** `board_init()` used to return `ESP_FAIL`
when the driver's `Init()` did, and `app_main` halts on that: **one sulking
peripheral took the whole device down to a line on a serial console**. On a
board arriving in three days that is the worst possible behaviour — the first
thing you want from new hardware is a screen telling you which part of it did
not come up.

It boots degraded now and names what is missing, in the log at WARN and in
Settings › Acerca de as a red row. **The screen is the one exception**: with no
panel there is nowhere to report anything, so that still refuses.

`AETHER_SIM_DEGRADED="haptics, GNSS, radio"` makes the row visible in the
simulator — otherwise the only screen that reports a hardware fault would be the
one screen nobody can photograph.

**Touch gestures.** The rewritten touch API exposes `gesture`, `edge_touch` and
`SetGestureWakeEnabled(bool)`. A double-tap to wake is a real feature on a
device whose only other way in is the power button. It also means the edge-event
case is now visible to us rather than arriving as a phantom touch at (0,0) —
which is exactly what the migration had to guard against, and which nothing in
the simulator can reproduce.

---

## 5. What LILYGO's own application does that we do not

`lilygobox-espidf` runs on this driver, and its recent history is a list of
problems we have not hit yet because we have no board. Read as evidence, not as
a shopping list.

**Power-off charging.** `db6d89c` boots into a minimal charging screen when the
device is plugged in while off — five seconds of display at 30 % brightness,
then dark. This is what the driver's new `InitMinimal()` (`7d01866`) exists for:
it brings up the expander, the power path, the regulator and the gauge, and
nothing else. **We have no story for a device that is plugged in while off**, and
right now that state does nothing at all.

**Restart is not power-off.** `6e39211` — a restart must not run the power-off
sequence, because dropping the rails and coming straight back is a slower, more
fragile reboot than `esp_restart()`. Worth knowing before wiring
`board_prepare_power_off()` to anything.

**Double-tap to wake**, with real numbers: `ea92927` uses a 350 ms maximum tap,
550 ms between taps, and a 100 px radius. Our power button is the only way in;
the new touch API exposes both a gesture field and `SetGestureWakeEnabled()`.

**The charging indicator, twice.** `56d657d` and `0c78da4` both fix the same
class of bug on the AIR's AXP517: the charging status went false the moment the
battery reported full, so a device sitting on a cable at 100 % stopped saying
so. **We had the same defect** — `charging` was `!discharging && !full_charged`,
which is literally correct and not what any screen wants. There is now an
`external` field, and Settings uses it; the time estimate no longer counts down
to empty while plugged in.

**Touch failure, both ways.** `9d74c11` made the AIR *tolerate* a failed touch
init; `a07d5da`, later, made it *block startup* on one. Worth knowing that they
changed their minds, before we choose.

## 5b. The microSD, and one bug that was already there

**Removal and re-insertion never worked.** `board_sd_poll()` noticed the card go
away and called `esp_vfs_fat_sdmmc_unmount()` — the legacy global unmount, which
frees the `sdmmc_card_t` the *driver* is still holding in `sd_card_`, and the
driver never hears about it. Two things followed:

- The card's power enable stayed on. `DeinitSdmmc()` is what raises
  `kSdPowerEn`, and we were not calling it.
- **Every retry then failed.** `InitSdmmc()` opens with
  `if (sd_card_ != nullptr && !DeinitSdmmc()) return false;`, so each attempt
  went straight into unmounting a pointer we had already freed — a
  use-after-free on the ordinary path of taking a card out and putting it back.

Fixed: `board_sd_poll()` unmounts through the driver.

**What is still worth doing here**, in order:

1. **Removal is detected by `stat("/sdcard")`**, and a mount point can survive
   the card that backs it. The driver mounts with `disk_status_check_enable =
   true`, so FATFS knows; we are asking the wrong layer.

   **Deliberately not changed yet.** Which call actually notices — `stat`,
   `opendir`, `statvfs`, or none of them until a read fails — is a property of
   this filesystem on this card, and swapping one unverified call for another
   unverified call is not an improvement, it is a different guess. *Measure with
   a card yanked mid-write, then fix.*
2. **Cutting the co-processor while esp-hosted holds a bus.** LILYGO bumped
   `esp_hosted` specifically for "SDMMC deinit handling" (`9d05654`). Our
   airplane mode now cuts the C6's enable line, and when the hosted link exists
   it will have to be torn down *first* — the card is on SDMMC slot 0 and the
   C6 on its own interface, but a host driver left waiting on a chip that
   vanished is the shape of the bug they fixed.
3. **USB mass storage** (`1d4f883`) — they added flash-drive support and made
   the menu survive insertion and removal. Files is the app that would want it.

## 5c. The power button's GPIO

The one number the schematics in `hardware/` have to give up. It is not on the
XL9535 — every pin of that expander is accounted for in
`device/t_display_p4/v1/config.h` (it was `t_display_p4_config.h` before
`lilygo_device_driver` 2.3.0 moved it) and none is a key — so it is a plain
GPIO.

**V2 answers this question for V2 and does not answer it for V1.** The
driver's `device/t_display_p4/v2/config.h` states the pins outright, and
`os_power.c` now uses 11 on a V2 build (unmeasured — no V2 here):

```cpp
namespace button {
inline constexpr int kEsp32p4Boot = 35;
inline constexpr int kKey         = 26;
inline constexpr int kPower       = 11;
}
```

V1's config has only `kEsp32p4Boot = 35` and has not grown the other two, which
is a statement about the V1 board rather than an omission: V2 rearranged the
I²C pins (7/8 → 9/10), added a 3V3 enable on GPIO 12 and moved the touch
interrupt, so 11 and 26 on a V2 say nothing about where they are on a V1. The
`-1` default stays.

A text search of the PDFs does not find it: their net labels are placed
graphically, so this needs a person reading the sheet at zoom. **Guessing is
worse than waiting**, which is why `OS_POWER_BUTTON_GPIO` defaults to -1 and
`os_power_button_start()` logs and returns rather than polling a pin nobody has
confirmed. A wrong pin would open the power menu when a header is touched, and
that does not look like a bug — it looks like a haunted device.

Everything downstream is written so only that constant changes: the state
machine is in `os_pwrbtn.c`, has no hardware in it, and is host-tested through
a bounce, a press held at boot, and the 49.7-day tick wrap.

## 5d. The V2 board, and what is different about it

`lilygo_device_driver` 2.3.0 added a second hardware revision of this board
under the same device choice. It is not a respin — but it is also **much closer
to V1 than 2.3.0 made it look**. That release compiled the keyboard expansion,
the NFC reader and every motion sensor for V1 only, and this section (and the
code) took that as a statement about the hardware. It was a statement about the
driver. The next week of commits filled V2 in:

| Driver commit | What it added for V2 |
|---|---|
| `8ce6b4d` (09-16) | **BHI260AP + QMC6309** on the second I²C bus, BHI reset on XL9535 IO14 |
| `f13a77d` (09-17) | **the keyboard expansion**, shared with V1: keyboard, backlight, three LEDs, CC1101, nRF24L01, ST25R3916 — V2 on its own pins |
| `6dd5c94` / `124e520` | Type-A USB host power held low through init and shutdown |
| `9d8e0d7` / `06c60ee` / `0193cd0` | AXP517 charging, Type-C sink and a PD/PPS policy (12 V / 2 A in, 512 mA charge), 10 kΩ B3950 NTC protection, and an **external-battery selector** read on GPIO 8 |
| `96bf067` (09-23) | not V2: **V1 now autodetects its IMU** — ICM-20948, or QMI8658 + QMC6309 |
| `b1e4cea` (09-28) | the peripherals' 3V3 enable (GPIO 12) is no longer cut by `DeinitPower()`: the app calls `SetPower3v3Enabled(false)` after isolating the GPIOs, which `board_prepare_power_off()` now does; `board_restart()` reuses it for a 5 s power-cycled reboot, as LILYGO's `cdc2c29` does |

LILYGO's own application, `lilygobox-espidf`, agrees: its V2 HAL (`4c28db0`,
`073e41a`, `4eb7249`) enables the keyboard expansion, NFC, CC1101 and nRF24 on
**both** revisions, reads V2's power key and two volume keys, runs OTG on both
USB ports, and drives a USB Ethernet adapter.

| | V1.0 | **V2.0** | AIR |
|---|---|---|---|
| Co-processor | ESP32-**C6** | ESP32-**C5** | ESP32-C5 |
| Charger / gauge | LGS4056HDA + BQ27220 | **AXP517** (both in one), PD sink, NTC | AXP517 |
| Audio codec | ES8311 | **ES8389** + NS4150 amp | ES8389 |
| Radio | SX1262 (or LR2021), autodetected | **LR2021**, fitted | LR1121 |
| Panel | HI8561 TFT or RM69A10 AMOLED, detected | **same two, detected** | HI8561 |
| Keyboard expansion | TCA8418 / XL9555 / CC1101 / nRF24L01 / ST25R3916 | **the same accessory** — I²C 45/46, INT 47, backlight 48 | none |
| NFC reader | ST25R3916 (on the accessory) | **ST25R3916 (on the accessory)** — CS 28, IRQ 27 | ST25R3916 onboard |
| CC1101 | CS 36, GDO0 25, GDO2 33 | **CS 31, GDO0 30, GDO2 29** | — |
| nRF24L01 | CS 54, CE 53, IRQ 32 | **CS 34, CE 33, IRQ 32** | — |
| RTC | PCF8563 | **none** — the P4's internal one | internal |
| IMU / magnetometer | ICM-20948, **or** QMI8658 + QMC6309 | **BHI260AP + QMC6309** | BHI260AP + QMC6310N |
| Ethernet | IP101 PHY | none onboard; USB adapter (RTL8152B) through the Type-A host port | none |
| USB host power | — | **XL9535 IO10** + AXP517 boost | no-op |
| GNSS | L76K (22/23) | **L76K** (37/38, PPS on 36) | behind another part |
| Backlight | PT4103, ≤ 1 kHz PWM | **SY7200A**, 20 kHz PWM | SY7200A |
| Battery | 1000 mAh | 1000 mAh; switch between onboard and external pack, read on GPIO 8 | — |
| Keys | BOOT (35); power key GPIO unknown | **power 11**, BOOT 35 = volume up, KEY 26 = volume down | yes |
| Front LED | — | XL9535 IO12 | — |
| 3V3 enable | on the XL9535 (IO0) | **GPIO 12** | — |
| I²C port 1 | SDA 7 / SCL 8 (LP I²C since `f13a77d`) | **SDA 9 / SCL 10** (LP I²C) | — |

Consequences that are not obvious from the table:

**The reset polarity is inverted.** V2's `xl9535` block says
`kResetAsserted = 1` where V1 says `0`, with the comment that screen, touch,
BHI260AP and LR2021 resets go through an NMOS inverter. Same for the SD power
enable, which is active-high on V2 and active-low on V1. Anything that writes
those pins directly rather than through the driver is wrong on one of the two
boards.

**The accessory's pins are not V1's.** Three of them are bare numbers in C
files that cannot include the C++ driver header — the CC1101's GDO0
(`flipper_subghz_rx.c`), the NFC IRQ (`flipper_hal_nfc_irq.c`) — and they now
switch on the version, with a `static_assert` in `board_subghz.cpp` /
`board_nfc.cpp` that fails the build if the driver moves them again.

**The accessory's I²C is a hardware port now, on both boards.** Up to 2.3.0 it
was bit-banged, which is why a `SetCc1101RfSwitch` could fail under contention
during an analyser sweep. `f13a77d` moved the onboard buses to LP I²C and the
keyboard to a hardware port. Measured on a V1 on 2026-09-23: the accessory
comes up whole on the new bus (XL9555, TCA8418, backlight, CC1101, nRF24,
ST25R3916 all `success`).

**USB host power is V2's alone.** `SetUsbHostPowerEnabled()` exists only on V2
(IO10, plus the AXP517's boost); the AIR's is a no-op that returns true. Nothing
in Aether calls it today. LILYGO's `4eb7249` shows what calling it involves: the
Type-A port and Type-C OTG share the boost and have to be coordinated with the
charger.

**What Aether wires on V2 now**, as of the driver bump to `b1e4cea`: the
keyboard expansion (keyboard, backlight, LEDs, NFC, sub-GHz, 2.4 GHz scan), the
AMOLED/TFT choice, haptics, the BHI260AP accelerometer and QMC6309 compass, and
the power key on GPIO 11. **Not wired**: AXP517 battery and charging, ES8389
audio (both the AIR's holes too), the volume keys, OTG and USB Ethernet.

**There is no V2 board here.** Everything in this section is read off the
driver's own `config.h` and LILYGO's two repositories. The V1 half was
measured; nothing on V2 has been.

One convergence worth noting rather than acting on: example commit `75c104a`
(2026-09-15) changed those examples to "continue after board initialization
errors". That is the policy `board_init()` here has had since the first boot —
a failed `Init()` logs and carries on, and only a missing panel is fatal — so
there is nothing to adopt, just a second opinion that it was the right call.

## 6. The order to do them in

1. §1's two measurements. Both can invalidate a design decision, and finding
   that out after building on top of it is the expensive path.
2. Airplane mode against a real rail (§2).
3. `board_prepare_power_off()` on the power button — the smallest item here, and the
   one whose absence risks a corrupt card.
4. ~~The sleep calls in §3~~ — audio and the IMU are done, GNSS was already
   right. What remains there is the screen, which §1 has to answer first.
5. Then §5's list, in the order it is written: power-off charging is the one
   with a user-visible hole behind it.
