# Hardware: the boards, measured

> **Facts and measurements, not status.** What works on each board lives in
> [ROADMAP.md](ROADMAP.md). This document is what the hardware turned out to be
> when measured — which is not always what the datasheet or the vendor driver
> said — plus the LILYGO driver's history and the questions still open.
>
> It began as the bring-up checklist written before the board arrived, against
> driver `7d01866`. Every item named what to measure and what would count as a
> failure; the answers are recorded where the questions were.
>
> **V2/AIR inventory audited on 2026-10-09 against local driver `b1e4cea`.**
> §§5d–5e distinguish board definitions and driver initialization from Aether
> app integration. Neither board has been tested here; their tables are source
> evidence, not measurements. Unless a variant is named, the measurements
> below describe the V1 test unit.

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

**Measured again 2026-10-03, and cut to 1434 ms without `kAsync`.** A boot log
with millisecond host timestamps split the 5.2 s: the L76K alone was 2.6 s
(`InitL76k()` opens the UART at 9600, waits out a sentence that never comes —
the module kept last boot's 115200 because the 3V3 rail is never cut — then
retries at 115200), and about 2 s was the driver *printing*: both LILYGO
libraries `printf` every bus configuration and chip ID, 22.8 KB during
`board_init()`, on a 115200-baud console that blocks the writer. So:

- V1's `board_init()` runs the same parts in the same order as
  `InitDrivers(kSync)` itself (`driver_init_v1()`), minus the L76K and minus
  the driver's own 52 MHz card mount (`board_init()` mounted the card again at
  20 MHz straight after, undoing it). At boot the receiver is only put to
  sleep; `board_gps_start()` identifies it on first use, on the gnss task
  (2.5 s, measured), and a failure there reaches `board_degraded()`.
- `CONFIG_LILYGO_DEVICE_DRIVER_LOG_LEVEL_WARNING` and
  `CONFIG_CPP_BUS_DRIVER_LOG_LEVEL_WARNING` in `sdkconfig.defaults`. Set them
  back to INFO to debug a driver.

`app_main()` now returns at 4.5 s instead of 8.9 s. **`kAsync` was not taken**:
it runs every part's init in its own task at once, and the XL9535's
`GpioWrite()` is an unlocked read-modify-write of a port that carries the SD
power, the co-processor enable, the radio reset and the GNSS wake line
together — two tasks writing the same port can lose a bit. It would also leave
every reader of `Is*Ready()` unable to tell "not yet" from "failed". V2 and the
AIR still call `Init(kSync)`; nothing here has been measured on them.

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

**Re-run 2026-09-30**, clean, on V1, V2 and the AIR (the same four frames on
each). Two new ones were moved off the stack: `tick()` in Sub-GHz at
**10,104 bytes** on the LVGL task, five times a second — sixteen
`board_subghz_signal_t` of ~620 bytes each — and Gallery's `scan_task_entry()`
at 4,176 on its 8 KB task, from four 1 KB code results when it asks for one.
Left as before, both LVGL-task-only: `draw_aircraft()` now 4,504 and
`vcard_parse()` 4,392.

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

**Still open:** the V1 power button's GPIO (§5c), which no log can reveal — it
needs a person reading `hardware/` at zoom.

---

## 1. The two questions that could have changed the design — answered

**The antenna switch.** The worry was that the SKY13453 forced LoRa and the
co-processor to share a path, which would have made Meshtastic exclusive with
Remote ID. It does not: it selects between the on-board LoRa antenna and the
MMCX socket (§0, *The SKY13453 answered*). The radio model stands.

**Does screen-off cut the backlight?** Not applicable to this board: it is the
RM69A10 **AMOLED**, where the panel is the light and brightness is a DCS
command. The question remains for the HI8561 TFT variant (the AIR), where the
backlight is a separate PWM and the slider now drives it with LILYGO's quadratic
map and 10 % floor. What is left to measure on the AMOLED is whether panel
sleep saves meaningfully more than blanking (§3).

---

## 2. Airplane mode, now that it reaches the rails

`os_radio_apply()` runs at boot and `rails_follow()` after every change, so the
co-processor rail follows the preference. **Measured on V1, 2026-09-30.**

*How:* with airplane mode on, the SDIO slot was brought up and the C6
enumerated **without** touching its enable line. It did not answer (28 ms).
The control: the same attempt with the rail switched on by hand answered in
34 ms, so the method does tell a live chip from a dead one. Leaving airplane
mode and switching Remote ID on brought the link back in ~1.8 s (the 1.55 s
power cycle in `coproc_start()` plus enumeration), with both ears hearing
again.

What the measurement found, and what changed because of it:

- **The rail was cut under a running link.** `rails_follow()` switched the
  enable line off while svc_scan's task was still polling the bus: ~80
  `sdmmc_io ... 0x107` timeouts over 0.7 s before the task noticed. With a
  network joined it was worse — net_hosted kept polling the dead chip for good
  and the status still said *connected*. Now `os_svc_set_coproc_release()`
  lets the rail go through whoever holds the link: the release asks the
  station and the receiver to stop, and the last one off the link cuts the rail
  in `coproc_stop()`. Measured after: no bus errors in either case, the station
  disassociates cleanly, and the chip does not answer afterwards.
- **A boot in airplane mode powered the C6 for ~2 s**, because the update sync
  (`os_update_boot()`) asked it which image it runs. The sync now waits until a
  co-processor radio is switched on (`os_update_radio_on()`).
- Switching Wi-Fi off alone (Bluetooth still on) left the station associated
  behind a toggle reading off. It is now dropped, and the receiver comes back
  with the BLE ear only.

Cutting that rail still **reboots** the co-processor, so leaving airplane mode
is a cold start: ~1.8 s, short enough not to need the chip's own sleep instead.

---

## 3. What the driver offers that we do not use

This V1 power-policy checklist records the driver calls and the work they led
to. The signatures are in `device/t_display_p4/driver.h`
(`t_display_p4_driver.h` before driver 2.3.0). V2/AIR have different audio and
battery paths; their inventory and integration gaps are in §§5d–5e.

| | State | Why it matters |
|---|---|---|
| Audio | **done on V1** | `SetEs8311OperatingMode()` on all four paths: `kPlayback` when a track starts, `kCapture` when recording, `kSleep` on both stops. Stopping the I2S channel stops the *data* and powers nothing down — the ADC, DAC and analogue bias had been staying on after every track. V2/AIR's ES8389 is initialized by the driver, but has no Aether playback/recording path. |
| IMU | **done** | It follows the screen. It cannot be slept "when no app needs it", because auto-rotate reads the accelerometer from `os_ui` continuously whatever is on screen — but a device in a pocket has nothing to rotate, so `os_power` sleeps it with the display. |
| GNSS | **already correct** | Checked rather than assumed: `board_gps_stop()` calls `l76k->Sleep(true)` and `svc_gnss` already runs a hold-based power policy. Nothing to do. |
| Screen | open | `SetScreenSleep(bool)` — see §1. **On this board the panel is the light**, so there is no LED string left lit behind a black screen; what is left to measure is whether sleep beats off on an AMOLED |
| Power off | **built, untested by button on hardware** | The long-press menu exists (`os_powermenu`), and `board_prepare_power_off()` is called from it. **On V1 the button's GPIO is still unknown** — `OS_POWER_BUTTON_GPIO` is -1 there and the task does not start. V2/AIR use the driver's GPIO 11, active-low (§5c). |
| Boot | **done on V1: 5180 → 1434 ms** | Driver init without the L76K (identified on first use) and without the driver's INFO logging; `app_main()` returns at 4.5 s instead of 8.9 s (2026-10-03) — see §0 |
| Logs | **done for the drivers** | Both LILYGO libraries at WARNING in `sdkconfig.defaults`: their INFO lines were ~2 s of blocking UART at boot. Our own components' levels are unchanged |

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
   the card that backs it. On the current driver's four-bit SDMMC path,
   `disk_status_check_enable` is **true on V1, false on V2 and AIR**: V2
   selects false in its config, and AIR uses the shared `SdCard::MountConfig`
   default. This flag is not evidence that our poll detects removal.
   V2 also declares a detect pin on GPIO 49, which Aether does not use;
   AIR assigns GPIO 49 to KEY and declares no SD detect pin.

   **Deliberately not changed yet.** Which call actually notices — `stat`,
   `opendir`, `statvfs`, or none of them until a read fails — is a property of
   this filesystem on this card, and swapping one unverified call for another
   unverified call is not an improvement, it is a different guess. *Measure with
   a card yanked mid-write, then fix.*
2. **Cutting the co-processor while the link holds a bus.** LILYGO bumped
   `esp_hosted` specifically for "SDMMC deinit handling" (`9d05654`). Our
   airplane mode did cut the C6's enable line under a running link — measured
   and fixed 2026-09-30, see §2: the link is now torn down first.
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
does not establish a V1 power-key pin. V2 rearranged the I²C pins (7/8 → 9/10),
added a 3V3 enable on GPIO 12 and moved the touch interrupt, so 11 and 26 on a
V2 say nothing about where they are on a V1. The `-1` default stays on V1.

**AIR shares the same reader on GPIO 11.** Its
[`config.h`](../libraries/lilygo_device_driver/src/device/t_display_p4_air/config.h)
declares BOOT 35, KEY 49 and POWER 11. Since 2026-10-09,
[`os_power.c`](../components/os_power/os_power.c) selects GPIO 11 for both
V2 and AIR. LILYGO's AIR HAL (`lilygobox-espidf` `1bf385b`,
[`power.cpp`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/1bf385bf148764dcbbb540d16a95967ca406ea0c/main/hal/device/t_display_p4_air/power.cpp))
configures a pulled-up input and reads low as pressed. The shared state
machine handles short presses (screen on/off) and long presses (power menu),
including a press held at boot. Its host checks pass; AIR's physical button
behavior remains unverified.

A text search of the PDFs does not find it: their net labels are placed
graphically, so this needs a person reading the sheet at zoom. **Guessing is
worse than waiting**, which is why `OS_POWER_BUTTON_GPIO` remains -1 on V1 and
`os_power_button_start()` logs and returns rather than polling a pin nobody has
confirmed. A wrong pin would open the power menu when a header is touched, and
that does not look like a bug — it looks like a haunted device.

Everything downstream is written so only that constant changes: the state
machine is in `os_pwrbtn.c`, has no hardware in it, and is host-tested through
a bounce, a press held at boot, and the 49.7-day tick wrap.

## 5d. The V2 board, and what is different about it

> The V2 has not been officially released by LILYGO yet. Everything below is
> read from LILYGO's published driver and repositories, not measured.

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

### Board inventory and wiring reference

The following is the current driver's inventory. Sources: the
[V1 config](../libraries/lilygo_device_driver/src/device/t_display_p4/v1/config.h),
[V2 config](../libraries/lilygo_device_driver/src/device/t_display_p4/v2/config.h),
[AIR config](../libraries/lilygo_device_driver/src/device/t_display_p4_air/config.h),
[shared panel/camera config](../libraries/lilygo_device_driver/src/device/t_display_p4/config.h)
and the accessory configs for
[V1](../libraries/lilygo_device_driver/src/device/t_display_p4/v1/keyboard_expansion_config.h)
and [V2](../libraries/lilygo_device_driver/src/device/t_display_p4/v2/keyboard_expansion_config.h).
Detected alternatives are supported board configurations, not a claim that
every unit carries all of them.

| | V1.0 | **V2.0** | AIR v1.0 |
|---|---|---|---|
| Co-processor | ESP32-**C6** | ESP32-**C5** | ESP32-C5 |
| Charger / battery monitoring | LGS4056HDA + BQ27220 | **AXP517**, Type-C sink, NTC; PD/PPS policy exposed to the app | AXP517, Type-C sink, NTC |
| Audio codec | ES8311 | **ES8389** + NS4150 amp | ES8389 + NS4150 amp |
| Radio | SX1262 (or LR2021), autodetected | **LR2021**, fitted | LR1121 |
| Panel / touch | HI8561 TFT 540×1168 with its touch controller, or RM69A10 AMOLED 568×1232 + GT9895; detected | **same two, detected** | HI8561 TFT 540×1168 with its touch controller |
| Camera profiles | SC2336 / OV2710 / OV5645, selected at build; test unit is OV2710 | Same profiles; Aether selects OV2710, fitted sensor unverified | Same profiles; fitted sensor unverified |
| Camera regulator | SGM38121 | SGM38121 | SGM38121 |
| Keyboard expansion | TCA8418 / XL9555 / CC1101 / nRF24L01 / ST25R3916; SDA 46, SCL 45, INT 48, backlight 47 | **same accessory**, SDA 45, SCL 46, INT 47, backlight 48 | none |
| NFC reader | ST25R3916 on accessory, SPI CS 27 / IRQ 26 | **ST25R3916 on accessory**, SPI CS 28 / IRQ 27 | ST25R3916 onboard, I²C `0x50` / IRQ 13 |
| CC1101 | CS 36, GDO0 25, GDO2 33 | **CS 31, GDO0 30, GDO2 29** | — |
| nRF24L01 | CS 54, CE 53, IRQ 32 | **CS 34, CE 33, IRQ 32** | — |
| RTC | PCF8563 | **none** — the P4's internal one | internal |
| IMU / magnetometer | ICM-20948, **or** QMI8658 + QMC6309 | **BHI260AP + QMC6309** | BHI260AP + QMC6310N |
| Haptics | AW86224 | AW86224 | AW86224; shared Aether vibration API |
| Ethernet | IP101 PHY | **onboard RTL8152B**, GL852G USB hub port 2; Aether backend built, hardware checks owed | no onboard Ethernet declared |
| USB host power API | — | **XL9535 IO10** + AXP517 boost | no API in the current AIR driver |
| GNSS / cellular | L76K (22/23), no cellular | **L76K** (37/38, PPS on 36), no cellular | nRF9151 cellular/GNSS; UART TX 23 / RX 22, RTS 21 / CTS 20 |
| TFT backlight | PT4103 on GPIO 51, ≤ 1 kHz PWM | **SY7200A on GPIO 50**, 20 kHz PWM | SY7200A on GPIO 50, 20 kHz PWM |
| Battery | 1000 mAh nominal | 1000 mAh nominal; onboard/external selector on GPIO 8 | 1000 mAh nominal |
| Keys | BOOT 35; power-key GPIO unknown | **power 11**, BOOT 35 / KEY 26 (volume up/down in LILYGO's app) | power 11, BOOT 35, KEY 49 |
| Front LED | none declared | XL9535 IO12 | XL9535 IO16 |
| 3V3 enable | XL9535 IO0; driver keeps it on | **GPIO 12** | GPIO 12 |
| I²C port 1 (SDA / SCL) | 7 / 8 (LP I²C) | **9 / 10** (LP I²C) | 9 / 10 (hardware I²C) |
| I²C port 2 (SDA / SCL) | 20 / 21 (hardware I²C) | **54 / 53** (hardware I²C) | 54 / 53 (hardware I²C) |
| Infrared | none declared | none declared | TX 28 / RX 29; AIR-only RMT learn/replay app built, hardware unverified |
| External UART selector | none declared | none declared | XL9535 IO11, P4/C5 selection |
| ADL161 signals | none declared | none declared | TRIG IO3 / RESET IO4; peripheral function not established by the driver |

All three use SPI2 SCLK 2 / MOSI 3 / MISO 4. The radio's CS is **24 on V1**
and **7 on V2/AIR**, BUSY is 6 on all three. V1's radio reset/interrupt
signals are on XL9535 IO16/IO17; V2's reset is on IO15 (inverted), power on
IO16 and interrupt on GPIO 5. AIR's LR1121 reset is GPIO 8, power IO5 and
interrupt GPIO 5. These differences belong to the board driver.

The microSD's four-bit SDMMC bus is CLK 43 / CMD 44 / D0 39 / D1 40 / D2 41 /
D3 42 on all three. The co-processor's SDIO bus is CLK 18 / CMD 19 / D0 14 /
D1 15 / D2 16 / D3 17. V2 declares SD detect GPIO 49; AIR uses that pin for
KEY. SD power is active-low on V1 (IO15), active-high on V2 (IO17) and AIR
(IO0). See §5b for removal detection and the per-variant mount flags.

| I²C device | Address | V1 bus | V2 bus | AIR bus |
|---|---|---|---|---|
| XL9535 | `0x20` | port 1 | port 1 | port 1 |
| SGM38121 | `0x28` | port 2 | port 2 | port 2 |
| BQ27220 / PCF8563 | `0x55` / `0x51` | port 1 | — | — |
| AXP517 | `0x34` | — | port 1 | port 1 |
| ES8311 / ES8389 | `0x18` / `0x10` | ES8311, port 2 | ES8389, port 1 | ES8389, port 1 |
| AW86224 | `0x58` | port 2 | port 1 | port 1 |
| HI8561 touch / GT9895 | `0x68` / `0x5D` | port 1 | port 2 | HI8561 touch, port 2 |
| ICM-20948 or QMI8658 + QMC6309 | `0x68` or `0x6A` + `0x7C` | port 2 | — | — |
| BHI260AP | `0x29` | — | port 2, INT 51 | port 2, INT 51 |
| QMC6309 / QMC6310N | `0x7C` / `0x3C` | QMC6309 above | QMC6309, port 2 | QMC6310N, port 1 |
| Onboard ST25R3916 | `0x50` | — | — | port 1, IRQ 13 |

The accessory has its own XL9555 (`0x20`) and TCA8418 (`0x34`) on port 3,
not the onboard devices at the same addresses. Its backlight is an independent
SY7200A at 20 kHz on both V1 and V2.

| I²S signal | V1 ES8311 | V2 ES8389 | AIR ES8389 |
|---|---|---|---|
| ADC data / DAC data | 11 / 10 | 21 / 22 | 33 / 32 |
| BCLK / MCLK / WS | 12 / 13 / 9 | 23 / 13 / 20 | 31 / 30 / 34 |

Both ES8389 drivers expose separate input/output `esp_codec_dev` handles,
with a default 44.1 kHz, 16-bit stereo format. Those are driver defaults, not
evidence of playback or recording in Aether. AIR additionally inverts DAC1's
output polarity for its speaker wiring (`ConfigureEs8389OutputPolarity()`).

**Audio boundary audit (2026-10-09).**

The public abstraction already exists: `board_audio_*()` carries PCM16 stereo
at the requested sample rate, and `board_set_volume()` takes a percentage.
The missing piece is an ES8389 backend behind that interface.

V2/AIR volume-key input and the lateral system panel are built (2026-10-13).
BOOT 35 raises volume; KEY 26 on V2 and KEY 49 on AIR lower it. The controls
and key actions are gated by `board_audio_ready()`, so they remain hidden and
inactive on these boards while the ES8389 backend is absent. Their preference
is saved after five seconds since the last actual change, on a worker outside
LVGL. V1 retains its original audio, Settings and control-centre translation
units; no volume-key code or translations are linked into its image.

| Layer | Responsibility | Codec dependency |
|---|---|---|
| [`board.cpp`](../components/board/board.cpp) and LILYGO's driver | Codec modes, I²S clock, PCM transfers, volume, wake/sleep | All concrete ES8311 calls are here; V2/AIR operations currently return false/zero |
| [`app_music`](../components/app_music/app_music.c) | WAV/MP3 decoding, mono-to-stereo expansion, PSRAM ring, pause/resume | Uses the board API; track sample rate varies |
| [`app_recorder`](../components/app_recorder/app_recorder.c) | Capture/playback tasks, WAV files and level envelope | Uses the board API; 16 kHz, PCM16 stereo |
| [`os_audio`](../components/os_audio/os_audio.c) | Saved volume/ringer policy, 16 kHz tones, notification/alarm arbitration | Uses the board API; comments retain V1 speaker/volume rationale |

This is an adapter change, not a rewrite of those apps. It needs more than a
capability guard: ES8389 uses `esp_codec_dev` input/output handles and volume
percentages, whereas V1 uses direct ES8311/I²S calls and its measured DAC
register/headroom curve. LILYGO's V2 reference `Configure()` closes and reopens
**both** handles at the same rate because they share the clock. The adapter
must preserve PCM framing, exclusive capture/playback ownership, cached
volume, failure cleanup, and sleep/resume rate restoration. AIR's DAC1 polarity
correction and the driver's amplifier sequencing must also survive retuning.
V1's measured 180 ms playback settling and 300 ms capture discard are not
measurements for ES8389.

There are small app-level follow-ups: Music and Recorder ignore some start
failures, and Recorder's `has_mic` gate currently reflects codec initialization
even though V2/AIR have no usable board audio path. Those checks should be
aligned with backend availability and errors when the adapter is implemented.
Playback at 16/44.1/48 kHz, capture, volume/mute, pause/resume, and alarms
interrupting Music need checks on physical V2/AIR hardware.

**NS4150 is the speaker power amplifier.** The codec converts I²S samples to
analog audio; this class-D stage supplies the speaker drive
([manufacturer's datasheet](https://dl.espressif.com/dl/schematics/NS4150B.pdf)).
V2 enables it through XL9535 IO7, AIR through IO17. The driver's
`SetEs8389OperatingMode(kActive/kSleep)` opens/closes the codec handles and
controls that enable; the amplifier is not a separate PCM transport or decoder.

Consequences that are not obvious from the table:

**The reset polarity is inverted.** V2's `xl9535` block says
`kResetAsserted = 1` where V1 says `0`, with the comment that screen, touch,
BHI260AP and LR2021 resets go through an NMOS inverter. Same for the SD power
enable, which is active-high on V2 and active-low on V1. Anything that writes
those pins directly rather than through the driver is wrong on one of the two
boards.

**The accessory's pins are not V1's.** Some are bare numbers in C
files that cannot include the C++ driver header — the CC1101's GDO0
(`flipper_subghz_rx.c`), the NFC IRQ (`flipper_hal_nfc_irq.c`) — and they now
switch on the version, with a `static_assert` in `board_subghz.cpp` /
`board_nfc.cpp` that fails the build if the driver moves them again.

**The accessory's I²C is a hardware port now, on both boards.** Up to 2.3.0 it
was bit-banged, which is why a `SetCc1101RfSwitch` could fail under contention
during an analyser sweep. `f13a77d` moved onboard port 1 to LP I²C and the
keyboard to a hardware port; onboard port 2 remains a hardware port. Measured
on a V1 on 2026-09-23: the accessory
comes up whole on the new bus (XL9555, TCA8418, backlight, CC1101, nRF24,
ST25R3916 all `success`).

**USB host and Ethernet are V2-only in Aether.** The published V2 evaluation
schematic (2026-05-22, pages 2/6) connects an onboard RTL8152B to GL852G
port 2 and Type-A to port 4. Ethernet receives SYS-5V independently of the
Type-A IO10 load gate; there is no native RMII/IP101 path on V2. The reference
is LILYGO's complete `usb_host_service.cpp`, `usb_ethernet_manager.cpp`,
`ethernet_transport.cpp` and V2 `ethernet.cpp` at
[`384a4e6`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/tree/384a4e6905b2d769bb92cf7eee45ac667b207211/main/hal/usb).

Aether selects ECM configuration 2 for VID/PID 0BDA:8152, filters GL852G
05E3:0610 port 2, and uses pinned `iot_usbh_ecm` 0.4.0 / `iot_eth` 1.1.0
with CDC. LILYGO's transport fixes retain USB short-packet termination,
late-client device discovery, explicit CDC port closure and a stable local
MAC derived from the P4 without writing the controller's OTP. The ETH_DEF
netif persists across driver sessions so routing and mDNS cannot retain a
freed pointer. Device presence, link and DHCP are distinct states; no timer
assumes a link and no unknown speed/duplex is reported as measured.

The battery/PD worker is the only runtime writer of USB power settings. It
keeps boost enabled while Ethernet or Type-A needs it, gates IO10 for Type-A
alone, and never changes Type-C's sink role/RBFET for these consumers. The
Type-A preference defaults off; Ethernet retains its existing remembered
preference. Stopping one leaves the other's rail and host reference intact.
Shutdown joins USB clients and host cleanup before stopping the power worker.
Settings exposes Type-A power separately, with cached applied/error status.

Source selection, component-manager conditions, linker wrappers and USB
Kconfig options apply only to V2. V1 retains IP101; AIR retains its existing
power path. Type-A has host infrastructure and power, but this change adds
no MSC/HID class driver. Type-C reverse power and host data remain pending;
IDF 5.5.5 permits host on either P4 controller but only one at a time.

Validation: `bash test/host/run_usb.sh`, `python3 test/host/run_board_battery.py`
and `python3 test/host/run_usb_ui.py --shots /tmp/aether-usb-shots` exercise
power truth tables/failures, production host-task ownership/cleanup, existing
PD wire/deadline tests, USB UI states, pointer operation and translations.
All three P4 variants compile. `check_usb_isolation.py` verifies the compiled
source lists, registry dependency lists and embedded strings: V1/AIR contain
none of the new USB modules. Against builds captured before this integration,
V1 remains 5,399,584 bytes and AIR 5,937,984 bytes (zero size increase).
These establish logic and layout, not V2 electrical behavior. A physical V2
still owes topology/descriptors, DHCP/DNS/traffic, cable transitions, concurrent
Wi-Fi/SD/radios, boost voltage/current, PD charging and power-off tests.

**Battery reporting is built, not measured on hardware.** On V2 and AIR,
`board_init()` runs the driver's synchronous `Init()`, which initializes the
AXP517, selects Type-C sink mode and configures ADC/NTC protection. Both
configs describe a 1000 mAh pack and a 10 kΩ/B3950 NTC with 50 µA bias.
Since 2026-10-14, `board_battery_read()` reports SOC, SOH, pack voltage/current,
V × I power, cycle count and NTC pack temperature through a one-second worker
cache. The first boot read primes it before LVGL starts; later UI reads never
touch I2C. Three failed polls invalidate the cache without inventing cable-only
power; failed boot initialization is retried every five seconds. Shutdown joins
the worker before the driver releases the PMU bus.

The implementation follows LILYGO's complete V2/AIR battery providers at
[`c16d7df`, V2](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/c16d7df9a0303a2e90e39d24fdf6255c5109f680/main/hal/device/t_display_p4/v2/battery.cpp)
and [AIR](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/c16d7df9a0303a2e90e39d24fdf6255c5109f680/main/hal/device/t_display_p4_air/battery.cpp).
VBUS stays external at ChargeDone; Aether marks that state full, with charging
false. The later [LILYGO charge filter at `384a4e6`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/384a4e6905b2d769bb92cf7eee45ac667b207211/main/hal/device/common/axp517_charge_filter.h)
also applies: net discharge overrides active charging, the ±30 mA dead zone
retains stable state, and display SOC 100% alone does not prove termination.
Unlike V1's gauge die temperature, this temperature is the pack's NTC.

Capacity is **estimated**, not a measured mAh register: nominal × valid SOH,
then × SOC for remaining charge. Missing/zero SOH stays unknown in the health
field and uses nominal capacity for the estimate, as LILYGO does. Time uses
that capacity and direction-matching net current outside the ±30 mA dead zone;
an idle cable has no countdown.
The driver's raw gauge time registers have no documented units and are unused.
V2's EX_VBAT selector suppresses capacity/time estimates because the nominal
1000 mAh describes only the internal pack. Optional failed readings retain
unknown sentinels. Host tests exercise both targets' production reader, worker,
states, estimates, failures, recovery and shutdown. Pack/cable transitions,
ADC accuracy, NTC and selector behavior still need V2/AIR hardware checks;
charging/PD policy is built as described below, with its hardware checks owed.

V2 also exposes `battery_info().default_pd_config`: up to 12 V / 2 A, a
12 V preference, PPS enabled but not preferred, and 512 mA charging. This is
a policy for an application-owned `Axp517Sink`, **not a negotiated contract**.
Since 2026-10-14 Aether polls that sink every 2 ms from the battery worker.
Battery/NTC sampling remains at 1 Hz and is deferred during negotiation or
voltage settling, so it cannot consume the PD sender's 30 ms response window.
The controller applies LILYGO's `ChargeProfile` (4.2 V, 512 mA runtime/suspend/
shutdown, 128 mA precharge, 64 mA termination); existing board-specific NTC
protection stays enabled. A profile setup failure sets zero charge current
without disabling the system buck and retries after five seconds.

V2's Sink uses the declared board profile: 12 V / 2 A input maximum, fixed
power preferred over equivalent PPS, 100 ms enable debounce and battery
presence required. Only actual PMIC VBUS matching the contract permits the
negotiated input limits; PPS renews every five seconds. Failure restores the
profile's fallback input/charge limits and requests withdrawal by hard reset.
It waits for detach/replug before restarting negotiation. Shutdown disables
the sink before joining the worker and releasing the PMU bus; autonomous
charging/NTC settings persist. Contract establishment is logged on the worker,
not the UI. Host tests feed fixed PDO/PPS APDO and control-message wire words
into the production vendored Sink and check selection, rejection, deadlines,
voltage settling, renewal, failure fallback and shutdown. Worker tests use
one continuous thread and verify the 2 ms/1 Hz split. None verifies a physical
charger or the PMU ADC; those checks remain owed.

`IsExternalBatterySelected()` reads GPIO 8
low as selection of EX_VBAT; it does not detect whether a pack is connected.
AIR has the NTC configuration, but its board API does not expose V2's default
PD profile or external-battery selector. AIR therefore applies the charging
profile while retaining its initialized 5 V input path; V2's 12 V/PPS limits
are not transferred to AIR without board ratings.

**V2 shares the existing V1 LR2021 backend**, enabled 2026-10-09 in
[`board.cpp`](../components/board/board.cpp). `BOARD_HAS_MESH_LORA` includes
V1/V2; SX1262-specific branches remain V1-only. V2 uses `InitLr2021()` and
`SetLr2021OperatingMode()` for its own CS, power, reset and interrupt wiring.
Configuration, sub-GHz PA tables, RX/TX, airtime, RX watchdog and radio/bus
locking are shared. This Meshtastic path uses the LF radio; it does not add
2.4 GHz LoRa. LILYGO's V2 and AIR radio providers both declare
`supports_external_antenna = false`: Settings shows the on-board/MMCX selector
only on V1, and V2 accepts only the internal route. V2 has no recorded LR2021
on-air test here.

**V1 LR2021 on air, 2026-10-19** (TFT + LR2021 unit, USB serial 5C84308131,
internal antenna, against the stock T-Deck `!0f18702b` on the same desk):
`board: LoRa: LR2021`, tuned to SFNarrow at 869 617 981 Hz, BW 62.5 kHz, SF7,
CR 4/5, 22 dBm. The T-Deck received our NodeInfo and channel text at
-36..-38 dBm, SNR 12.5; we received its channel text at -35 dBm, SNR 13.5.
Direct messages were acknowledged both ways by the target itself: ours to the
T-Deck in 0.26 s; the T-Deck's to us (PKC, `pkiEncrypted`) acknowledged after
one retransmission. On LongFast (869.525 MHz, SF11) it also decoded six packets
from the real mesh at -102 dBm, SNR 8.75, none malformed. Not measured: conducted
power (no instrument), range, and the 2.4 GHz path (no 2.4 GHz LoRa peer). AIR's LR1121 is a different chip with its own backend (built
2026-10-12, not tried on air); it shares only the policy above it.

**What Aether wires on V2**, audited 2026-10-09: the keyboard expansion
(keyboard, backlight, LEDs, NFC, sub-GHz, 2.4 GHz scan), the AMOLED/TFT choice,
microSD, haptics, LR2021 LoRa, BHI260AP motion and QMC6309 compass, the
shared L76K path, the C5 link and the power key on GPIO 11. The camera uses
shared code, but
V2's `sdkconfig.defaults` explicitly calls its OV2710 supply profile a guess;
the fitted sensor and power rails still need verification. The driver's
camera metadata selects a profile at build time rather than identifying the
sensor on a physical V2. The declared L76K PPS pin is not used by Aether.

**Pending Aether integration:** ES8389 playback/recording, OTG and USB
Ethernet. A ready codec flag may advertise a microphone, but `board_audio_ready()` and the audio operations still take
their unsupported branch on V2/AIR; no app audio path follows from that flag.

**There is no V2 board here.** Everything in this section is read off the
driver's own `config.h` and LILYGO's two repositories. The V1 half was
measured on the test unit; the alternate V1 TFT, LR2021 and QMI8658 + QMC6309
configurations still owe their own checks. Nothing on V2 has been measured.

One convergence worth noting rather than acting on: example commit `75c104a`
(2026-09-15) changed those examples to "continue after board initialization
errors". That is the policy `board_init()` here has had since the first boot —
a failed `Init()` logs and carries on, and only a missing panel is fatal — so
there is nothing to adopt, just a second opinion that it was the right call.

## 5e. The AIR board, and its onboard peripherals

> The AIR has not been officially released by LILYGO yet. Everything below is
> read from LILYGO's published driver and repositories, not measured.

AIR uses `TDisplayP4AirDriver`, a separate class from V1/V2. Source evidence:
its [header](../libraries/lilygo_device_driver/src/device/t_display_p4_air/driver.h),
[implementation](../libraries/lilygo_device_driver/src/device/t_display_p4_air/driver.cpp)
and config linked in §5d. **No AIR has run Aether here.** ROADMAP Phase 8 owns
the status; the inventory and the following distinctions are read from the
driver and Aether's complete relevant functions.

**AIR does not carry V1's Ethernet controller (2026-10-14).** Its
[`svc_net` build](../components/svc_net/CMakeLists.txt) selects
[`net_air.c`](../components/svc_net/net_air.c), which reports wired Ethernet
unavailable and forwards the merged connection status to hosted Wi-Fi. The
IP101 PHY, ESP32 EMAC and their GPIO/DMA paths are excluded at link time,
rather than retained behind `board_eth_reset()` returning false at runtime.
V1 keeps `svc_net.c`; V2 keeps its USB Ethernet backend. The host check is
`bash test/host/run_air_net.sh`; verify the AIR ELF has no
`esp_eth_mac_new_esp32`, `esp_eth_phy_new_ip101` or `emac_esp32_*` symbols.
This does not remove the common 802.3/lwIP interface used by hosted Wi-Fi.
With all other production sources unchanged, the AIR image falls from
5,942,288 to 5,872,000 bytes: 70,288 bytes (68.6 KiB) saved, with 419,456 bytes
(409.6 KiB) free in each 6 MiB application slot. These are image sizes,
including segment alignment, rather than a sum of archive estimates.

**The screen is a fixed HI8561 TFT, not an AMOLED option.** It is 540×1168
with its own touch controller (`0x68`) and a separate SY7200A backlight on
GPIO 50 at 20 kHz. BHI260AP shares port 2 with touch and the SGM38121 camera
regulator; QMC6310N is on port 1, unlike V2's QMC6309. Aether has the TFT,
camera, microSD and motion paths, but panel operation, the fitted camera
sensor/profile and motion axes remain unverified.

**NFC is onboard even without the keyboard.** `CreateDrivers()` constructs
an ST25R3916 on port 1 I²C at `0x50`, IRQ GPIO 13. `InitSt25r3916()` and its
readiness/deinit APIs exist, but `InitDrivers()` does not call NFC init and
Aether does not request it either. Our `board_nfc` and Flipper HAL currently
target the V1/V2 accessory's SPI transport; the NFC app requires the keyboard
and is excluded from AIR. AIR needs its I²C transport and app capability
integration before those NFC workflows can be claimed on this board.

**The nRF9151 is the cellular/GNSS module.** Its power enable is XL9535 IO1;
the driver constructs UART1 at a default 115200 baud with TX 23 / RX 22 and
RTS 21 / CTS 20. `InitNrf9151()` powers it and calls the underlying
[AT driver](../libraries/cpp_bus_driver/src/chip/uart/nrf9151.h), which checks
the model with `AT+CGMM` and exposes version queries and `SendCommand()`.
It is an explicit initialization API, absent from `InitDrivers()`.

**Aether drives the nRF9151 as the AIR's GNSS** (built 2026-10-13, never run).
`board_gps_*` powers it on first use from the gnss task and sends LILYGO's
sequence from `lilygobox-espidf` `t_display_p4_air/gps.cpp`: `AT+CFUN=0`,
`AT%XSYSTEMMODE=0,0,1,0`, `AT+CFUN=31`, NMEA notifications on,
`AT#XGNSS=1,0,1` (continuous, 1 Hz, no cloud assistance). Stop sends
`AT#XGNSS=0` and `AT+CFUN=0`, then cuts power. A hot, warm or cold restart is
`AT#XGNSSDEL` with mask `0`, `0x001` or `0x57f` (Nordic's Serial Modem
reference); factory is the same as cold, because every start re-sends the
whole configuration. Cellular is not integrated. LILYGO makes GNSS and
cellular mutually exclusive.

What is read off sources rather than measured:

- **The module runs LILYGO's build of Nordic's Serial Modem.** Upstream has
  `#XGNSS`, `#XGNSSDEL` and `#XGNSSPOS`, but no NMEA on the AT UART. LILYGO's
  one published fork
  ([T-Display-K230-nRF9151](https://github.com/Xinyuan-LilyGO/T-Display-K230-nRF9151),
  `serial_modem_k230/patches/`) adds it, writing each sentence as
  `#XGNSSNMEA: <sentence>` and naming the switch `AT#XNMEA=1`. LILYGO's AIR app
  sends `AT#XGNSSNMEA=1` instead, so the AIR firmware is not that published
  build. Aether tries `#XNMEA` first and then `#XGNSSNMEA`. If both are refused,
  GNSS is reported as degraded.
- **NMEA shares the UART with AT replies.** `board_nrf9151_nmea.c` passes on
  only whole sentences: prefixed or bare lines that start with `$`. An AT
  command reads the UART up to its `OK`, so the filter drops its partial line
  after each one. Host-tested against the producer's format
  (`test/host/test_nrf9151_nmea.c`).
- **GPS and QZSS only.** Nordic specifies no other constellation for the
  nRF9151. GSV/GSA arrive only if the firmware was built with
  `SM_GNSS_OUTPUT_NMEA_SATELLITES` (the K230 build is).
- **No LNA configuration is sent.** Nordic notes that `AT%XMAGPIO`/`AT%XCOEX0`
  may be needed, depending on the hardware. LILYGO sends neither.

The first check on a real AIR is a capture of this UART, to confirm the
command name and the notification format.

**AW86224 uses the shared Aether haptics API.** The default driver sequence
initializes it and loads the `12k_041230_235` RAM waveform library. Since
2026-10-09, `BOARD_HAS_AW86224` includes AIR: `board_haptic_available()` checks
driver readiness, and `board_haptic_play()` uses the same sequence 1 and
loop/gain policy as V1/V2. Key feedback and notification vibration follow
the existing haptics settings and ringer policy. AIR's actuator feel and
notification behavior still need a physical check.

**Infrared has a reference implementation outside the board driver.** The
board config declares TX 28 / RX 29. LILYGO's
[`infrared.cpp`](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/blob/c16d7df9a0303a2e90e39d24fdf6255c5109f680/main/hal/device/t_display_p4_air/infrared.cpp)
(whole file audited 2026-10-13) creates P4 RMT RX/TX channels at 1 MHz timing
resolution and transmits with a 38 kHz carrier, 33% duty cycle and active-high
polarity. It sends standard NEC frames with eight-bit address/command and
decodes normal and repeat frames. Reception is re-armed by the status reader.
The file does not identify the physical emitter or receiver, but it supplies
a concrete reference for implementing NEC support; their missing model names
do not establish an implementation blocker. Since 2026-10-14 Aether has an
AIR-only RMT/Flipper learn/replay path, RAW frame capture and SD-backed universal
libraries. The RX DMA buffer is aligned internal memory; long TX durations are
split at the 15-bit field limit. RAW captures use the default carrier because
the receiver supplies an envelope, not carrier measurements. Physical AIR
checks are still owed. See [INFRARED](apps/INFRARED.md).

**Other declarations do not establish an Aether feature.** The driver declares
ADL161 TRIG/RESET on IO3/IO4 and parks them low during initialization and shutdown;
those signal names do not establish what the attached peripheral does.
`SetUartTarget()` selects the external UART between P4 and C5 through IO11;
`SetLedEnabled()` controls the front LED on IO16. Since 2026-10-14, the front
LED uses the shared notification reminder policy (ARCHITECTURE §6), with
physical polarity, visibility and current still unverified. The UART selector
has no user-facing policy. POWER 11 has the shared reader (§5c); BOOT 35 and
KEY 49 have the volume controls, hidden until an audio backend is available.

### V2 and AIR XL9535 control maps

The names below retain the driver's IO numbering (IO0–IO7, IO10–IO17).
An em dash means no assignment in that board's config, not a measured spare
pin. Do not reuse one board's expander bit on the other.

| XL9535 pin | V2 | AIR |
|---|---|---|
| IO0 | L76K reset | SD power |
| IO1 | L76K wake | nRF9151 power |
| IO2 | — | BHI260AP reset |
| IO3 | — | ADL161 trigger |
| IO4 | C5 BOOT | ADL161 reset |
| IO5 | C5 enable | LR1121 power |
| IO6 | Screen reset | — |
| IO7 | NS4150 amp enable | — |
| IO10 | Type-A USB host power | — |
| IO11 | Touch reset | External UART P4/C5 selector |
| IO12 | Front LED | C5 enable |
| IO13 | — | Touch reset |
| IO14 | BHI260AP reset | Screen reset |
| IO15 | LR2021 reset | C5 BOOT |
| IO16 | LR2021 power | Front LED |
| IO17 | SD power | NS4150 amp enable |

**Power control is built; power behavior is not measured.** AIR's driver
initializes AXP517 and ES8389, as described in §5d, and initializes the LR1121
before leaving it asleep. Aether's battery reader is built (§5d), but audio is
pending; its LR1121 has a Meshtastic backend, not yet run on hardware. It does
use the C5 rail/link controls, and shutdown isolates
GPIOs before cutting peripheral 3V3 on GPIO 12. Restart uses the same 5 s
timed deep sleep as V2, with the OTA exceptions described in §7. AIR declares
no external RTC or onboard Ethernet in this driver and has no keyboard
expansion; that does not remove its onboard NFC or nRF9151.

## 6. Open measurements

1. ~~**Airplane mode against the real rail**~~ — measured 2026-09-30, §2.
2. **The V1 power button's GPIO** (§5c), then `board_prepare_power_off()`
   behind it — the item whose absence risks a corrupt card.
3. ~~**Power budget**~~ — battery side measured 2026-10-01 (§6.1). Still owed:
   Wi-Fi associated, Ethernet with a link, brightness levels, GNSS, and the
   draw on the USB side (charger included).

### 6.1 Power budget, battery side (V1, 2026-10-01)

No USB meter here, and macOS reports only what a port is *allocated*
(`UsbPowerSinkAllocation`), not what it delivers. The board's own BQ27220 does
measure: on battery alone, `Current()` and `Voltage()` are the system's draw.
A temporary probe stepped through the states by itself with the USB cable
unplugged (20 s to settle, then 40 one-second samples each; the spread within a
window was 1–3 mA). Pack ~3.85 V, brightness 100 %, the lock screen showing.
`Current()` agrees with the pack: SoC fell 8 % of 1000 mAh in 13.5 min at a mean
~400 mA.

| State | mA | W | vs. its baseline |
|---|---:|---:|---|
| Screen off, everything off | 164 | 0.63 | the floor |
| Screen on, everything off | 366 | 1.43 | screen ≈ +200 mA |
| + Ethernet driver on, no cable | 365 | 1.43 | ≈ 0 |
| + Meshtastic receiving (SX1262) | 371 | 1.45 | +5 |
| + Bluetooth (co-processor, BLE ear) | 445 | 1.72 | +79 |
| + Remote ID (both ears) | 455 | 1.76 | +89 |
| + Wi-Fi on, not associated (survey) | 460 | 1.77 | +94 |
| Remote ID + Meshtastic + Ethernet, screen on | 468 | 1.79 | |
| Remote ID + Meshtastic + Ethernet, screen off | 258 | 0.99 | |

What it says:

- **The floor is 164 mA with the screen dark and every radio off** — about 6 h
  on the 1000 mAh pack. Part of it was the video stream: screen-off only put
  the panel to sleep, and the P4 went on sending it 60 frames a second (see
  *Stopping the stream* below, 2026-10-19).
- **The co-processor costs ~80–95 mA whatever it listens with**: one radio
  receiving is the cost, so BLE alone is nearly as dear as Remote ID's two ears.
  Its rail off (airplane, or no C6 toggle) is the saving.
- LoRa receive and an idle Ethernet driver are nearly free.
- The default kit in a pocket (Remote ID + Meshtastic, screen off) is 258 mA:
  **about 3.9 h**.
- AveragePower() read about a tenth of this; Settings now shows V × I
  (`board_battery_read()`).

On the cable afterwards the gauge read correctly: charging at ~138 mA at a
reported 100 % (4.16 V, the end of the taper), and Settings' power, now V × I,
578 mW. **Open:** once, just after a full power cycle (battery switch off and on,
USB attached), the board reported *no battery* for a while with the switch on —
the pack carried under 40 mA for more than 5 s below 95 %, which is what
`gauge_read()` takes for a disconnected pack. Not reproduced; cause unknown.

Not measured: Wi-Fi associated (the saved network was out of range, `NO_AP_FOUND`),
Ethernet with a link (no cable), brightness levels, GNSS, and the USB side.

**Stopping the stream, and why the CPU clock stays at 360 MHz (V1, 2026-10-19).**
Screen-off now deletes the DPI panel and the DSI bus once the panel is in
SLPIN, and rebuilds them on wake (8–9 ms, measured) before the lock screen is
drawn; the panel keeps its registers, so no init sequence is replayed. Same
method as above (probe on battery, USB unplugged, 15 s settle, 30 samples),
the two states alternated twice in one run, mesh receiving, brightness as the
user left it:

| State | mA |
|---|---:|
| Screen on (lock screen) | 157 |
| Screen off, stream running under a sleeping panel (before) | 142, 135 |
| Screen off, stream stopped (now) | 119, 118 |
| Screen on again after the wake | 157 |

About **17 mA, 13 %** of the screen-off draw. The first "before" window
spread 118–173 mA; the second (134–139) is the clean one. The draw after the
wake matching the first screen-on window is the evidence the panel really
lights again. Verified on the RM69A10 AMOLED only; the HI8561 TFT (and so
AIR) keeps the stream running until it is tried.

**Frequency scaling was tried and reverted.** With the DPI panel gone its
`ESP_PM_CPU_FREQ_MAX` lock goes too, so `CONFIG_PM_ENABLE` with a lower floor
could take hold — and it hung the board. Below the PSRAM's 200 MHz, IDF 5.5.5
retunes the MSPI to 20 MHz on every switch (`clk_utils.c`,
`mspi_timing_change_speed_mode_cache_safe`: stall the other core, freeze the
cache), and drivers switch the clock every time they take and drop their own
locks. Within seconds to minutes a switch deadlocked: an interrupt-watchdog
panic in `esp_ipc_isr_release_other_cpu` under `do_switch`, or a hardware
watchdog reset (`HP_SYS_HP_WDT_RESET`) with no panic at all. It happened with
a 180 MHz floor as well as 90 and 40, so on this board there is no lower
frequency that avoids the retune. Measured before it failed, with the stream
stopped: 143 mA at a held 360 MHz in that run's radio state (no clean
lower-clock figure survived).

**A side effect of the battery switch:** with the switch on, an EN reset over
the CH343 brought the P4 up in download mode (`boot:0x307`) every time, from
`idf.py monitor`, esptool and a hand-driven RTS pulse alike; a cold boot (USB
out, switch off, USB in) booted normally. Unconfirmed guess: the strapping
pin GPIO 35 is also RMII TXD1, and the Ethernet PHY stays powered across an
EN reset.
4. **AMOLED sleep versus blank** (§3).
5. **microSD removal detection** with a card pulled mid-write (§5b).
6. §5's list from LILYGO's application, in order: power-off charging first.
7. **V2 and AIR**: the inventories and integration gaps in §§5d–5e. On a
   first board, verify display/touch, card insertion/removal, camera/profile,
   motion axes, C5 link/update, haptics, power-key short/long presses and
   restart/power-off. V2 also needs its
   accessory checked; the missing battery/audio/radio paths and AIR's
   cellular/BOOT/KEY need integration before functional checks. AIR's NFC
   and nRF9151 GNSS are built: capture the modem's UART first (§5e).

---

## 7. The LILYGO driver: pin history

### The driver: pinned to a `main` commit, vendored as submodules

**Now at `b1e4cea`** (2026-09-28), with `cpp_bus_driver` at `acf1ba2` — again
the exact pair LILYGO's own `lilygobox-espidf` pins. All three P4 targets build.

- **`b1e4cea` moved a decision into the application.** `DeinitPower()` on V2
  and the AIR no longer drops the peripherals' 3.3 V enable; the new
  `SetPower3v3Enabled()` does, and the caller is expected to isolate the
  GPIOs first — a rail cut with signal lines still driven back-powers the
  chips, and an I2C part can come back locked. `board_prepare_power_off()`
  now does both, the way LILYGO's `cdc2c29` does. Without it the rail would
  have stayed up through our deep sleep. Unmeasured on either board.
- **Restart is a power cycle on V2 and the AIR**, adopted from LILYGO's
  `cdc2c29`: `board_restart()` shuts the drivers down, isolates the GPIOs,
  cuts 3V3 and deep-sleeps 5 s on a timer so the parts discharge — a warm
  reset never took their power away, and LILYGO saw chips come back locked.
  An image pending OTA verification or a switched boot partition still gets
  `esp_restart()`, so the bootloader's rollback is not bypassed. The power
  menu, the language change and the factory reset all go through it.
  Unmeasured on V2 and the AIR.
- **V1 shuts its drivers down before `esp_restart()`** (2026-09-30). V1 cannot
  cut its 3V3, and a bare warm reset was measured to hang **1 in 12** boots:
  the DSI host's read of the panel ID (`panel_io_dbi_rx_param()`) waits for
  ever, the task watchdog fires each period and the screen stays dark until the
  reset button. The panel and its reset line are on the XL9535, which a P4
  reset does not touch. With `board_prepare_power_off()` first — screen
  deinitialised, reset held low — **47 of 47** restarts came up.
- `acf1ba2` only changes HI8561 gesture logging.

**Before that, `96bf067`** (2026-09-23), with `cpp_bus_driver` `83f8871`.
V1 flashed on it and booted clean (one ROM banner, no missing peripheral, the
ICM-20948 detected, the whole keyboard accessory up on its new bus). What the
eight commits since `00e4138` changed:

- **`f13a77d`, breaking.** `status()` → `chip_status()`; the per-chip
  `IsPt4103Ready`, `IsSy7200aReady`, `IsHi8561TouchReady`, `InitSx1262`,
  `IsSx1262Ready` went private behind `IsScreenBacklightReady`, `IsTouchReady`,
  `InitRadio` + `radio_type()`. The keyboard's backlight became its own
  `keyboard_sy7200a` — **on V2 the old name, `sy7200a`, is the screen's**, so
  the rename is not cosmetic. And the keyboard expansion is now shared between
  V1 and V2 (Phase 9).
- **V1's buses moved.** Onboard I²C port 1 is on LP I²C now; port 2 remains
  hardware I²C. The accessory is on a hardware port instead of bit-banged —
  the bus the sub-GHz antenna switch used to lose transactions on.
- **`96bf067`: V1 autodetects its IMU**, ICM-20948 or QMI8658 + QMC6309, and
  `board_read_accel` / `board_read_mag` now follow `imu_type()`. The second
  variant's axes are **not verified**: the compass frame was only ever measured
  on the ICM-20948.
- `9d8e0d7` … `0193cd0` and `cpp_bus_driver` `83f8871`: the AXP517 rewrite
  (PD/PPS sink, NTC, 64 mA termination). Aether invokes its board-driver
  initialization on V2/AIR; battery reporting was added on 2026-10-14, while
  charging policy and V2 PD/PPS servicing are also built (§5d), with hardware
  verification owed.
- `lewisxhe/sensorlib` 0.4.1 is now pulled in for V1 as well (the QMI8658 and
  QMC6309 come from it), and `bhi2xy_sensorapi_cpp_bus_driver` for V2.
- The AIR spiffs-include bug is **still present** at `96bf067` and at `b1e4cea`; the patch stays.

**Before that, 2.3.0** (`00e4138`, 2026-09-15), with `cpp_bus_driver` 2.3.0
(`ea846e9`) and the three bridge libraries at 1.1.0. What that bump cost,
since "update the submodules" understates it:

- **Header renames.** `lilygo_device_driver_library.h` → `lilygo_device_driver.h`,
  and the per-device headers moved under `device/<board>/`. Three files here.
- **`Es8311::SetClockReconfig` → `ReconfigureClock`.** A rename, but the
  compiler helpfully suggests `SetClockCoeff`, which is *half* of it — the
  codec's dividers without the I2S peripheral's clock. Taking the suggestion
  compiles, links, and plays audio at the wrong speed. There is now a comment
  at the call site saying so.
- **PCF8563 rewritten** around the datasheet. `CheckClockIntegrityFlag()` is
  gone and unmourned: it returned true when integrity was *good*, which is the
  opposite of what its name says, and this repository had already been bitten
  by that. `GetTime()` now returns the VL flag alongside the time, from the
  same burst read. `TimeAlarm` → `Alarm`, and arming is two calls because
  `SetAlarm()` deliberately restores the previous interrupt-enable rather than
  setting it.
- **An upstream bug.** `t_display_p4_air/driver.cpp` at 2.3.0 uses
  `SpiffsConfig` / `InitSpiffs()` without including the header 2.3.0 moved
  them into, so **the AIR target does not compile as published**. One line,
  carried in `tools/patches/`.
- **Two local patches were found only because the bump refused to check out
  over a dirty submodule** — including the OV2710 alternate-address detect
  that is the reason the camera works at all. Both are now tracked in
  `tools/patches/` with a README, which is what should have existed before.
  (The OV2710 one was dropped on 2026-10-01: measured, the sensor answers at
  `0x36` and nothing is at `0x30`; see `tools/patches/README.md`.)

The `compatibility_2_x.h` shim upstream ships absorbs the `*Guide` → `*Base`
and `HardwareI2c1` → `HardwareI2c` renames. It is documented as going away in
3.0.0, so that is a bill deferred, not paid.

**`00e4138` (2026-09-15), taken on top**, adds shared USB-host/Ethernet
helpers. It carries one more breaking change that cost this repository
nothing only because nothing here calls it: `SetUsbHostPowerEnabled()` is now
**V2-only** on `TDisplayP4Driver` — V1's implementation was deleted outright,
and the AIR's became a no-op returning true at that historical revision.
The AIR API is absent at the current `b1e4cea` pin (§5d).
On V2 the pin also moved, from
`kUsbPhyPowerEn` (XL9535 IO13) to `kUsbHostPowerEn` (IO10), with a new
`InitUsbHostPower()` beside it. Anything that later wants USB-host power has
to ask per board; the historical AIR return value established no host-power
control.

It does **not** add a dependency: `idf_component.yml` is unchanged between
`978365b` and `00e4138`, so the `iot_usbh_ecm` / `iot_eth` components the
commit message mentions are the example repository's, not the driver's.

The AIR spiffs-include bug is **still present** at `00e4138`; the patch stays.

Previously pinned to
[`2a039bd`](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/commit/2a039bda881b8ec07b15ae3d6b39134af4b5a65e)
(`main`, 2026-08-07, version 2.1.1), vendored under `libraries/` as a git
submodule together with the four libraries it needs. History below, because the
reasoning matters and one conclusion in it was wrong.

A `git:` dependency takes any ref in `version:` — tag, branch or SHA — so a
commit could always have been pinned if it were fetchable. It was not, and the
reason is one line of the driver's own `idf_component.yml`:

```yaml
usp_cpp_bus_driver:
  path: "../usp_cpp_bus_driver"
```

A **local sibling path**, not a registry name and not a git URL — so the
component manager has nowhere to look. Verified rather than assumed:
`usp_cpp_bus_driver` is 404 on GitHub under Xinyuan-LilyGO and 404 on the
Espressif registry, as are `stsw-st25rfal002_cpp_bus_driver` and
`bhi2xy_sensorapi_cpp_bus_driver`. And it is not only an AIR problem: that
first one is matched for `T_DISPLAY_P4`, our base target.

**The ask, tracked in [issue #1](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/issues/1),
has been answered — and the answer is no, with a workable alternative.**

LilyGO [replied on 2026-08-07](https://github.com/Xinyuan-LilyGO/lilygo_device_driver/issues/1#issuecomment-5210931002).
They confirm the driver cannot be consumed as a standalone `git:` dependency,
and they **will not** publish the supporting libraries to the Espressif
registry. That is deliberate, not an oversight: several are hardware-specific
bridge components released in lockstep with the driver, and keeping them as
submodules is how they pin compatible revisions together.

**Two things in our own analysis above need correcting.** The 404s were real
but the conclusion drawn from them was too strong: the libraries are not
unpublished, they are published **under the `Llgok` account** rather than
under `Xinyuan-LilyGO`, which is the only place we looked. Verified:

| Repository | | |
|---|---|---|
| [`Llgok/cpp_bus_driver`](https://github.com/Llgok/cpp_bus_driver) | public | GPL-3.0 |
| [`Llgok/usp_cpp_bus_driver`](https://github.com/Llgok/usp_cpp_bus_driver) | public | GPL-3.0 |
| [`Llgok/stsw-st25rfal002_cpp_bus_driver`](https://github.com/Llgok/stsw-st25rfal002_cpp_bus_driver) | public | GPL-3.0 |
| [`Llgok/bhi2xy_sensorapi_cpp_bus_driver`](https://github.com/Llgok/bhi2xy_sensorapi_cpp_bus_driver) | public | GPL-3.0 |

**All four are GPL-3.0, so vendoring them alongside this repo is clean.**

**The supported route is git submodules in a sibling layout**, demonstrated by
[`lilygo_device_driver_example`](https://github.com/Xinyuan-LilyGO/lilygo_device_driver_example):
every library sits under `libraries/` as a sibling, so the driver's own
`path: "../usp_cpp_bus_driver"` resolves, and `main/idf_component.yml` points
at the driver with `override_path`. Pinning a commit is then a `git -C
libraries/lilygo_device_driver checkout <sha>` — which is how `2a039bd` above
is pinned.

**What this changes for us:**

- **The pin is achievable.** Everything in the table below becomes reachable —
  including `SetEsp32c6PowerEnabled` for a real airplane mode and
  `SetScreenSleep` for the panel half of screen-off.
- **The AIR target stops being blocked.** The note further up says AIR is
  deferred to Phase 8 "gated on the public driver". The deps are public and
  GPL-3.0; that gate can go. The `board/` AIR path is already written.
- **The cost is the clone.** Building stops being `git clone && idf.py build`
  and becomes `git clone --recursive`, with a `libraries/` tree and four
  submodules to keep in step. That is a real change for anyone building this
  and belongs in the README before it belongs in the build.

**Not done yet — this is a decision, not a chore.** Weigh the power APIs and
AIR against pinning ourselves to four submodules under a personal account.

### What 66 commits of `main` would buy us

Worth knowing, because most of it is power and we have nowhere else to get it.
v2.1.0 offers `SetSleep(SleepLevel, bool)` and little else; the target commit
has a per-peripheral surface:

| New API | What it is for here |
|---|---|
| `SetEsp32c6PowerEnabled(bool)` | **Airplane mode that actually cuts the co-processor**, rather than only telling it to stop |
| `SetScreenSleep(bool)` | The panel half of screen-off, which `board_screen_off()` currently does with the backlight alone |
| `SetRadioPowerState`, `SetAudioPowerEnabled`, `SetCameraPowerEnabled`, `SetEthernetPowerEnabled`, `SetSdPowerEnabled`, `SetUsbHostPowerEnabled` | Per-subsystem rails. Wider than this table originally claimed |
| `SetL76kSleep`, `SetIcm20948Sleep` | GNSS and IMU, both of which we already power on demand |
| `SetEs8311PowerState` | The audio codec, idle most of the time |
| `SetSx1262/Lr2021/Cc1101/Nrf24l01PowerState` | Per-radio, for Phase 6 and the keyboard accessory |
| `IsBq27220Ready()`, `IsXl9535Ready()`, … | Presence probes for chips we currently assume are there |
| `Deinit*` / per-peripheral `Init*` | Bring a thing down and back without a reboot |

**One measured number worth copying out before it is lost:** commit `a8220bc`
says `kUsbPhyPowerEn` must be left permanently ON on the ESP32-P4 or the board
draws **an extra 20 mA**. That is a vendor measurement nobody derives from a
schematic.

**It touched `board/` and only `board/`**, as predicted. What actually broke
was not the renames listed here but the `cpp_bus_driver` 2.2.0 rewrite:
`xyzFloat` became `Icm20948::Vector3`, `getMagValues`/`getGValues` became
`ReadMagnetometer`/`ReadAcceleration`, and `Xl95x5::Value` was dropped for a
plain level. Nine errors, all in `board.cpp`.

One thing improved in passing: the old accessors returned `void` and could not
distinguish a live reading from a dead bus, so a failed transfer surfaced as
(0,0,0) — a valid-looking "north" and a valid-looking "flat". The 2.2.0 calls
return `bool` and `board_read_mag`/`board_read_accel` now propagate it, plus
the magnetometer's `overflow` flag, which the datasheet says invalidates the
sample.

**Not wired yet, deliberately:** `SetEsp32c6PowerEnabled` into airplane mode
and `SetScreenSleep` into `board_screen_off`. Both are one line, and both cut
power to something that has to come back. That needs a board on a desk, not a
compiler — Phase 8.

**What it costs.** Cloning is `--recursive` (the driver has nested submodules
of its own, via `usp_cpp_bus_driver` → `Lora-net/usp`), and five pinned
submodules now have to be moved in step. Four of the five are under a personal
account, `Llgok`. All GPL-3.0.

---

## 8. Board variants: the V1/V2 Kconfig trap

**The trap, and why it is written down here.** V1 and V2 are the *same* Kconfig
device — `CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4` is set for both — separated
only by a second choice, `DEVICE_VERSION_V1` / `_V2`, defaulting to V1. They
also share one C++ class, `TDisplayP4Driver`, whose members are `#if`-d on that
macro. So a V1-shaped call fails at the member, late and one file at a time, and
a V2 build that loses its `SDKCONFIG_DEFAULTS` does not fail, it silently
produces a V1 binary.

`board.cpp` splits three ways (`BOARD_IS_BASE` / `BOARD_IS_V2` /
`BOARD_IS_AIR`) with `BOARD_HAS_*` macros where boards genuinely overlap — now
including `BOARD_HAS_KBD_EXPANSION` and `BOARD_HAS_PANEL_CHOICE` for V1 + V2.
The accessory's files (`board_nfc`, `board_subghz`, `board_nrf_scan` and the two
Flipper SPI bridges) test for any T-Display-P4. The pins that differ and that C
files carry as bare numbers (GDO0 25/30, NFC IRQ 26/27) switch on the version
and are `static_assert`ed against the driver's.

LoRa's shared backend uses `BOARD_HAS_MESH_LORA` (V1/V2), while SX1262-only
code keeps `BOARD_IS_BASE`. Settings derives `SETTINGS_HAS_ANTENNA_SELECTOR`
from Kconfig: Settings › Antennas (`settings_antenna.c`) and the status bar's
EXT compile only on V1.
The simulator retains both layouts and selects visibility from its board fixture.
`BOARD_HAS_AW86224` now covers all three boards, enabling AIR's existing
driver playback API without changes to the haptics policy. ROADMAP Phases
8–9 distinguish integration status from unavailable hardware; an excluded
code path does not establish a missing physical peripheral.

---

## 9. Power and battery, measured

### The battery screen is alive, and says what it costs

**On the board.** It was drawn once on entry and then sat there, showing a figure from thirty seconds ago about a thing that moves. Every value is now a label rewritten on a one-second timer, and the gauge answers far more than a percentage: draw (mA), power, voltage, temperature, and capacity now against capacity when new. The draw is the one that earns its place — switching a radio on moves it by a couple of hundred milliamps, and no other screen on this device can say what a feature costs. MEASURED against the pack: 4.10 V, 39.7 °C, 970 of 1 000 mAh. The current reads 0 on a cable at 97 %, which is what a terminated charge looks like; **left: watch it on battery**. The direction comes from the status flags rather than the sign of the register — TI's datasheet and cpp_bus_driver's header disagree about which way is discharge, so the reading is a magnitude and the flags say the rest

### The status bar tells charging from plugged-in

**Battery, charging and full-on-cable seen on two V1s; the switch-off fix is measured and flashed but not yet looked at, and the charge-terminated-at-95 % rule is inferred.** It was one battery outline, always drawn full, with the state in its colour, and charging and "full on a cable" were the same blue. Now the glyph says where the power comes from: bars for the level on battery (green / amber < 35 % / red < 15 %), a bolt while charging, a green plug when full on a cable, and a blue plug with no percentage when the battery is not connected. TWO GAUGE FACTS UNDER IT, both measured or read, not assumed: BatteryStatus() [DSG] is clear in CHARGE *and* in RELAX (TI SLUUBD4A §1.1.11), so `charging` now needs ≥ 40 mA — a magnitude, so the disputed sign stays out of it; and **the battery switch is invisible to BATTPRES** — switched off with USB in, BATTPRES stays set, SOC freezes and 0–9 mA flows (560 mA the moment it is switched back on). A cable in, nothing going in and below 95 % is therefore reported as "battery disconnected" after 5 s; at or above 95 % it is a finished charge, because the LGS4056H terminates before the gauge sets FC (seen idle at 97 %). CHGINH is not used: the gauge runs on its INTERNAL temperature, which is its own die heating under charge (38→46 °C in 30 s), and the charger ignored the flag at 45 °C. The Settings "Temperatura" row is that die, not the cell. Settings → Power & battery gains a Power source row and a "External only · Battery disconnected" screen. **Left: the keyboard's 2×21700 pack is on hold** — the keyboard carries no gauge, charger or ADC tap, and whether it feeds VBUS or VBAT decides if a configurable capacity means anything; asked upstream in [Xinyuan-LilyGO/T-Display-P4#32](https://github.com/Xinyuan-LilyGO/T-Display-P4/issues/32). V2/AIR (AXP517) battery reporting was added on 2026-10-14 (§5d); its hardware checks remain owed.
