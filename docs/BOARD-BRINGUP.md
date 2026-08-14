# Bring-up: what to do the day the board arrives

Written against the LILYGO driver at `ecba963` / `cpp_bus_driver 24d8e10`, with
the API surface read rather than remembered. Every item below names what to
measure and what would count as a failure, because a bring-up list whose items
cannot fail is a wish list.

Ordered by *what is unverifiable without hardware and blocks everything else*
first.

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
PWM object and we never stop it — `board_set_brightness()` is the only thing
that touches its duty. If the LED string stays lit behind a black panel, the
screen-off timeout saves almost nothing, which is the single largest battery
draw on the device.

*Measure:* current draw with the screen on, after the auto-off timeout, and with
`hi8561_backlight->DisableOutput()` called by hand.
*Fails if* the second and third differ.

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
`t_display_p4_driver.h`.

| | We do | The driver offers | Why it matters |
|---|---|---|---|
| Screen | `SetScreenOff()` | `SetScreenSleep(bool)` | see §1 — off may not be asleep |
| GNSS | always on | `SetL76kSleep(bool)` | airplane mode leaves GNSS running *by design*; nothing sleeps it when the screen is off and no app wants a fix |
| IMU | always on | `SetIcm20948Sleep(bool)` | only Compass and Level read it |
| Audio | I2S enable/disable | `SetEs8311OperatingMode(kSleep/kPlayback/kCapture)` | we stop the I2S channel and leave the ADC, DAC and analogue bias powered after every recording |
| Power off | — | `PrepareForPowerOff()` | `board_prepare_power_off()` exists and **nothing calls it** |
| Boot | `Init(kSync)` | `Init(kAsync)` | serialises every peripheral bring-up; worth timing both |
| Logs | — | runtime log levels (`80e74fc`) | turn the driver's chatter down in a release build without recompiling |

**The audio one is the most likely to be measurable.** A codec left with its
bias on is a constant draw, and the Recorder is exactly the app someone leaves
running.

---

## 4. Two things the update exposed that are worth a second look

**Per-peripheral init status.** The new driver added idempotent deinit and
rollback on a failed init, and every peripheral has an `Is…Ready()`. Our
`board_init()` still treats `Init()` as all-or-nothing and halts the boot. With
the status flags we could boot degraded — no card, no radio — and *say so*,
which is the behaviour `board_info()`'s flags already imply we have.

**Touch gestures.** The rewritten touch API exposes `gesture`, `edge_touch` and
`SetGestureWakeEnabled(bool)`. A double-tap to wake is a real feature on a
device whose only other way in is the power button. It also means the edge-event
case is now visible to us rather than arriving as a phantom touch at (0,0) —
which is exactly what the migration had to guard against, and which nothing in
the simulator can reproduce.

---

## 5. The order to do them in

1. §1's two measurements. Both can invalidate a design decision, and finding
   that out after building on top of it is the expensive path.
2. Airplane mode against a real rail (§2).
3. `PrepareForPowerOff()` on the power button — the smallest item here, and the
   one whose absence risks a corrupt card.
4. The sleep calls in §3, cheapest first, each with a current measurement either
   side. **A power change nobody measured is a power change nobody made.**
