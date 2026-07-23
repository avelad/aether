# Four proposed additions — analysis

**Status: analysis only. No code, no decisions taken.** Four features of very
different weight, verified against the code rather than assumed. Ordered small
to large so the shared foundation (a filesystem) is introduced where it belongs.

Summary up front:

| Feature | Weight | Verdict |
|---|---|---|
| Unit converter (in Calculator) | Small | Clean fit, host-testable. Do it. |
| Digital level | Small | Like the compass. Do it. |
| **Alarms** | **Large** | The real project. Pulls in a filesystem and the sleep question. |
| Sensor / GPIO dashboard | Medium–large | Possible, but it is a *developer* tool, not a consumer app. Read §4 before deciding. |

---

## 1. Unit converter — inside the Calculator

A converter is a table of factors and a bit of arithmetic. It shares nothing
with the expression engine except the app, so it is a **second mode of the
Calculator**, reached from a control in its chrome, not a new app.

- Categories: length, mass, temperature, area, volume, speed, data, time. Each
  is a list of units and a factor to a base unit; temperature is the one special
  case (offset, not just a factor — °C/°F/K do not share a zero).
- Two rollers or dropdowns (from / to), a number field, a live result.
- The conversion itself is **pure C with no LVGL and no hardware**, so it drops
  into `test/host/` beside `calc_engine`, `cal_dates` and `chrono`. Factors are
  exactly the kind of constant that is wrong by 3% for a year until a test
  written from an independent source catches it — every factor gets one.

**Cost:** small. The engine is a day with its tests; the UI is rollers and a
label, patterns the Timer and Calendar already use. No new dependency, no
storage, no gating.

**One decision:** does the converter share the Calculator's history and display,
or is it a clean separate screen? Recommendation: separate. Mixing "3 ft in m"
into a list of `sin(30)+2` results helps nobody.

---

## 2. Digital level

A bubble level off the accelerometer. `board_read_accel(x, y, z)` already exists
and the Compass already consumes it, so the plumbing is proven.

- Gravity's direction gives pitch and roll: `atan2` of the axes, exactly the
  Compass's maths on different inputs. A bubble slides on a circular face; the
  numbers show degrees off level on each axis.
- **Calibration is not optional.** No handheld is assembled with the sensor
  perfectly square to the case, so "level" reads a degree or two off out of the
  box. It needs a "set zero on this surface" button that stores the offset — the
  same shape as the Compass's calibration, persisted in NVS.
- Two useful modes: flat (phone face-up, a 2-axis bubble) and edge (phone on its
  side against a wall, a 1-axis inclinometer). iOS switches between them by
  detecting orientation; doing the same is a nicety, not required for v1.

**Cost:** small, and it has no host-testable core worth speaking of — the maths
is three lines. It is almost entirely a hardware-and-drawing app, which means
**the simulator cannot validate it at all**: a fake accelerometer reads "flat"
forever. It is the first app that would be genuinely untestable before the board.

**Not gated on anything.** Works with no card, no GPS, no network.

---

## 3. Alarms — the large one

This is not "a clock app". It is three hard problems wearing a trench coat, and
two of them are foundations the whole OS has been avoiding.

### 3.1 It forces a filesystem — finally

The request says "save to storage", and `partitions.csv` has a **5.81 MB
`storage` SPIFFS partition that has never been mounted**. Grep confirms it:
nothing in the tree touches `spiffs`, `littlefs` or `esp_vfs` except the SD card.
Notes and Calendar were deliberately put on the microSD *specifically to avoid
mounting this* (see NOTES-CALENDAR §1).

Alarms cannot go on the SD, and this is the crux: **an alarm that vanishes when
you pull the card is not an alarm.** The whole value is that it fires
unattended; making it depend on removable media defeats the point. So this task
*is* the "mount the internal filesystem" task that has been deferred three times.

> **The engine choice matters and is not free.** `partitions.csv` labels it
> SPIFFS, but SPIFFS corrupts on a power-loss mid-write, has no real
> directories, and mounts slowly as files accumulate. **LittleFS** is
> power-fail-safe by design — which matters enormously here, because this is a
> battery device with no graceful shutdown, and an alarm store that corrupts is
> worse than useless. LittleFS is a managed component, not in-IDF, and changing
> the partition subtype is a one-line edit. **Recommendation: LittleFS**, and it
> becomes the home for anything internal later (the Meshtastic NodeDB wanted
> exactly this in the partition analysis).

24 alarms at maybe 16 bytes each is 384 bytes. The filesystem is not for size;
it is for *survival across reboots and reflashes*, which NVS could technically do
too — but NVS is 128 KB shared with every setting, and a growing record store is
the wrong shape for it. A file is the right shape. One file, rewritten on each
change (24 records is trivial to rewrite atomically: write `.tmp`, rename).

### 3.2 It forces the headless-service question — but the model exists

"Notify me even when the app is closed" means the counting lives outside the
app. **`svc_timer` is exactly this pattern already** and should be the template:
a FreeRTOS task, an `esp_timer`, and it already calls `os_notify_post()` +
`os_audio_alert_start()` + `os_power_wake()` on expiry. `svc_alarms` is
`svc_timer` with a schedule instead of a single deadline:

- Load the 24 records at boot.
- Compute the next fire time across all enabled alarms and their weekday masks.
- Arm one `esp_timer` for it; on expiry, fire, then recompute the next.
- Recompute also when an alarm is edited, or at midnight (the weekday changed).

The weekday-repeat is a 7-bit mask per alarm. "Next fire" is: for each enabled
alarm, find the soonest future day whose bit is set at that hour:minute. Pure
arithmetic over the mask and the clock — **host-testable**, and it should be,
because "the Monday alarm at 07:00, evaluated at 07:01 Monday, should fire next
Monday not in one minute" is precisely the off-by-one that ships broken.

### 3.3 The limitation that must be stated plainly 🔴

**The device has no sleep support** — `esp_sleep` appears nowhere in the tree.
So an alarm fires **only while the device is powered on**. If the screen is off
but the CPU is running, fine. If the device is off, the alarm does not fire, and
there is no background wake.

There is a real hardware path out of this, and it is worth recording precisely
because it is so tempting to assume it already works:

> The **PCF8563 RTC has a hardware alarm** — verified in the driver
> (`RunScheduledAlarm`, matching minute/hour/day/weekday). It can pull an
> interrupt line to wake a sleeping chip. **But**: it holds exactly *one* alarm,
> not 24 (it would have to be re-armed to the next one each time), it matches
> weekday-or-date but not a full future date, it is **not exposed in `board.h`**
> (only read/write of the time is), and above all **there is no sleep to wake
> from**. Making alarms work through a power cycle is its own project: sleep
> support, an RTC-alarm HAL, and a wake-reason boot path. Out of scope here, but
> the hardware is capable, so it is a real future, not a dead end.

For v1 the honest promise is: **alarms fire while the device is on**, which for a
handheld that is mostly on is most of the value — but it must be said in the UI,
not discovered.

### 3.4 Scope

- Up to 24 alarms, each: time, weekday mask (0 = one-shot), label, enabled toggle,
  and reuse the ringer (Sound/Vibrate/Silent) and the existing alert tone.
- List through `os_list`. Add/edit screen with time rollers and seven day
  toggles. Delete by swipe, as Notes and Recorder now do.
- A fired alarm raises a full-screen alert (like the Timer's) with snooze and
  dismiss; snooze re-arms for +N minutes.
- Settings: default snooze length. Not SD-gated (it is on internal storage);
  arguably nothing gates it.

**Cost: large, and front-loaded on foundations.** The filesystem mount and its
failure paths, the LittleFS decision, `svc_alarms` with host-tested scheduling,
the fired-alarm UI, snooze. The app on top is modest; the ground it stands on is
the work.

---

## 4. Sensor dashboard (I²C / SPI / UART) + GPIO explorer

The honest answer to "is it possible? does it add value?" is **yes to the first,
mostly no to the second — as a consumer app**. It is a valuable *developer* tool
and a poor *product* feature, and those want different scopes.

### What the hardware and HAL actually allow — checked

- The board's real devices sit on **one I²C bus** behind the XL9535 expander:
  BQ27220 (fuel gauge), PCF8563 (RTC), ES8311 (codec), AW86224 (haptics), the
  XL9535 itself. That is a knowable, fixed list — a "what's on the bus" scan is
  meaningful and safe.
- **SPI and UART have no general devices to enumerate.** SPI1 is the LoRa
  SX1262's (Phase 6) and the display's; UART is the GNSS L76K's. There is nothing
  to "explore" — they are point-to-point links to known parts, not buses of
  discoverable devices. A "SPI/UART dashboard" would be a page listing two fixed
  entries.
- **The HAL exposes no raw bus access and no GPIO.** `board.h` has typed
  functions (`board_rtc_read`, `board_battery_read`, `board_gps_*`), never
  "read I²C register X" or "set GPIO N". The driver keeps every bus private
  (`bus_.xl9535_i2c_bus` and friends are not surfaced). GPIO reaches the outside
  only through the XL9535 for specific named power-enable and reset lines.

So a GPIO **explorer** — toggle pin N, read pin M — is not a small addition. It
means **opening the HAL to raw pin access**, which is exactly what `board/` was
built to *prevent* (ARCHITECTURE: "the OS never hardcodes pins"). And it is
dangerous in a way the other three are not: the P4's GPIOs are wired to specific
functions, and driving one that is an input, or shorting a power-enable, can
**damage the board**. A blind pin toggler on a device with no schematic in front
of the user is a way to brick hardware.

### What would actually add value

Not an explorer — a **read-only hardware self-test**, which is a different, worth
thing:

- I²C scan of the one bus, showing which expected chips answered (a fast "is my
  board healthy" check, and genuinely useful during bring-up — the very phase
  this project is about to enter).
- Live readouts the OS already has typed access to: battery voltage/current/temp
  from the BQ27220, RTC time, accelerometer/magnetometer, GNSS fix and
  satellite count, codec presence.

That is a **diagnostics screen**, and it earns its place — not on the Home grid,
but tucked in **Settings → About**, next to the device name and firmware. It
turns "did the board come up right?" from a serial-log question into a screen,
which is worth a lot in the weeks after hardware arrives.

**Recommendation:** build the read-only diagnostics panel in Settings; do **not**
build a GPIO explorer or SPI/UART "dashboard". The explorer is a bench tool that
belongs to a JTAG/serial workflow, not to the OS, and its downside is a bricked
board. If real GPIO experimentation is ever wanted, it is a separate signed-off
"developer mode", not a tile a user can tap by accident.

---

## Recommended order, if all are approved

1. **Unit converter** — self-contained, host-tested, no foundations. Warm-up.
2. **Digital level** — small, but the first app the simulator genuinely cannot
   validate, so do it when hardware is near.
3. **Diagnostics panel** (the *useful* half of §4) — small, and most valuable
   right as the board arrives.
4. **Alarms** — last, because it is the filesystem project with an app attached,
   and the filesystem is worth doing carefully once, not rushed under an app.

Everything above is unbuilt and, like the rest of this repo, unproven on
hardware.
